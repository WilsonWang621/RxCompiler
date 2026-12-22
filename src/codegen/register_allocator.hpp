#pragma once

#include "calling_convention.hpp"
#include "live_interval.hpp"
#include "machine_cfg.hpp"
#include "machine_liveness.hpp"
#include "machine_ir.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

class RegisterAllocator{
private:
    static std::vector<std::optional<std::uint8_t>> assignRegisters(
        const std::vector<std::optional<LiveInterval>> &intervals){
        constexpr std::array<std::uint8_t, 11> callerSaved{10, 11, 12, 13, 14, 15, 16, 17, 29, 30, 31}; // a0–a7, t4–t6
        static_assert(codegenScratchRegister > 17 && codegenScratchRegister < 29);
        std::array<std::optional<std::size_t>, callerSaved.size()> callerActive{};
        std::array<std::optional<std::size_t>, calleeSavedRegisters.size()> calleeActive{};

        std::vector<std::size_t> order;
        order.reserve(intervals.size());
        for(std::size_t id = 0; id < intervals.size(); ++id){
            if(intervals[id]) order.push_back(id);
        }
        std::sort(order.begin(), order.end(), [&](std::size_t lhs, std::size_t rhs){
            return std::pair{intervals[lhs]->start, lhs} < std::pair{intervals[rhs]->start, rhs};
        });

        // 驱逐会让整个区间落栈，按读取次数估计重载代价，代价相同时先驱逐结束更晚的值。
        const auto cheaperToSpill = [&](std::size_t lhs, std::size_t rhs){
            const auto &left = *intervals[lhs];
            const auto &right = *intervals[rhs];
            const auto spillCost = [](const LiveInterval &interval){
                const auto uses = interval.accesses - interval.definitions;
                const auto base = interval.definitions > 1 ? 5.0 : 6.0;
                const auto cost = (uses + base) * (interval.rematerialize ? 0.5 : 1.0);
                // 跨调用区间涉及的固定寄存器越多，保留权重越低。
                if(!interval.crossesCall) return cost;
                return cost * 4 / std::max(1.0, interval.fixedRegisters.count() - 2.0);
            };
            const auto leftCost = spillCost(left);
            const auto rightCost = spillCost(right);
            if(leftCost != rightCost) return leftCost < rightCost;
            return left.end > right.end;
        };

        std::vector<std::optional<std::uint8_t>> assignments(intervals.size());
        for(const auto id : order){
            const auto &current = *intervals[id];
            const auto forbidden = current.callClobbers | current.fixedRegisters;
            std::optional<std::size_t> *slot = nullptr;
            std::uint8_t reg = 0;
            const auto consider = [&](const auto &pool, auto &active){
                for(std::size_t index = 0; index < pool.size(); ++index){
                    if(forbidden.test(pool[index])) continue;
                    auto &occupant = active[index];
                    // 区间包含 end。旧区间结束于当前 start 之前才可回收。
                    if(occupant && intervals[*occupant]->end < current.start) occupant.reset();
                    if(!occupant || cheaperToSpill(*occupant, slot ? **slot : id)){
                        slot = &occupant;
                        reg = pool[index];
                    }
                    if(!occupant) break;
                }
            };
            consider(callerSaved, callerActive);
            // 先复用调用者保存的寄存器，再考虑需要在函数入口和出口保存、恢复的 s0–s11。
            if(!slot || *slot) consider(calleeSavedRegisters, calleeActive);
            if(!slot) continue;
            if(*slot) assignments[**slot].reset();
            assignments[id] = reg;
            *slot = id;
        }
        return assignments;
    }

public:
    void allocate(MachineFunction &function) const{
        using Op = MachineOpcode;
        using Role = RegisterRole;
        constexpr std::uint8_t defRegister = 5; // t0
        constexpr std::uint8_t firstUseRegister = 6; // t1
        constexpr std::uint8_t lastUseRegister = 7; // t2
        static_assert(codegenScratchRegister != defRegister && (codegenScratchRegister < firstUseRegister || codegenScratchRegister > lastUseRegister));

        // 在改写虚拟寄存器前，用 CFG 求活跃集合并构建全函数区间。
        const auto cfg = buildMachineCFG(function);
        const auto liveness = analyzeMachineLiveness(function, cfg);
        const auto intervals = buildLiveIntervals(function, cfg, liveness);
        const auto assignments = assignRegisters(intervals);

        // 扫描完成后，为确定落栈的区间追加独立栈槽。
        const auto firstSlot = function.stackObjects.size();
        std::vector<FrameIndex> spillSlots(intervals.size());
        std::size_t spillCount = 0;
        for(std::size_t id = 0; id < intervals.size(); ++id){
            if(intervals[id] && !assignments[id] && !intervals[id]->rematerialize){
                spillSlots[id] = FrameIndex{static_cast<std::uint32_t>(firstSlot + spillCount)};
                ++spillCount;
            }
        }

        // 外层下标与 CFG 对应，内层暂存各块改写后的完整指令序列。
        std::vector<std::vector<MachineInstruction>> rewrittenBlocks;
        rewrittenBlocks.reserve(cfg.size());

        for(const auto &node : cfg){
            // 遍历原指令时，把改写后的指令及所需的 lw、sw 追加到当前块的新列表。
            auto &rewritten = rewrittenBlocks.emplace_back();
            for(auto instruction : node.block->instructions){
                // 栈地址相对 sp 固定，立即数与栈地址均可在使用处直接重算。
                if(instruction.opcode == Op::Li || instruction.opcode == Op::FrameAddr){
                    const auto *def = std::get_if<VirtualReg>(&instruction.operands.at(0));
                    if(def && !assignments[def->id] && intervals[def->id]->rematerialize) continue;
                }
                std::uint8_t nextUseRegister = firstUseRegister;
                std::optional<FrameIndex> defSlot;

                for(auto &operand : instruction.operands){
                    const auto *reg = std::get_if<VirtualReg>(&operand);
                    if(!reg) continue;

                    if(const auto assigned = assignments[reg->id]){
                        operand = PhysicalReg{*assigned, reg->role};
                        continue;
                    }
                    if(reg->role == Role::Use){
                        if(nextUseRegister > lastUseRegister){
                            throw std::logic_error("too many virtual register uses");
                        }
                        const auto scratch = nextUseRegister++;
                        const PhysicalReg destination{scratch, Role::Def};
                        if(const auto *source = intervals[reg->id]->rematerialize){
                            rewritten.push_back({source->opcode, {destination, source->operands.at(1)}});
                        }
                        else rewritten.push_back({Op::Lw, {destination, spillSlots[reg->id]}});
                        operand = PhysicalReg{scratch, Role::Use};
                    }
                    else{
                        if(defSlot) throw std::logic_error("multiple virtual register definitions");
                        defSlot = spillSlots[reg->id];
                        operand = PhysicalReg{defRegister, Role::Def};
                    }
                }

                if(instruction.opcode == Op::Copy &&
                   std::get<PhysicalReg>(instruction.operands.at(0)).id ==
                   std::get<PhysicalReg>(instruction.operands.at(1)).id) continue;
                rewritten.push_back(std::move(instruction));
                if(defSlot){
                    rewritten.push_back({Op::Sw, {PhysicalReg{defRegister, Role::Use}, *defSlot}});
                }
            }
        }

        function.stackObjects.resize(firstSlot + spillCount, MachineStackObj{4, 4});
        // 所有块改写完且 spill 栈槽就绪后，将新指令列表移回对应的基本块。
        for(std::size_t index = 0; index < cfg.size(); ++index){
            cfg[index].block->instructions = std::move(rewrittenBlocks[index]);
        }
    }
};
