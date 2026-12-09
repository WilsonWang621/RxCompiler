#pragma once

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
        constexpr std::array<std::uint8_t, 3> registerPool{29, 30, 31}; // t4–t6
        static_assert(codegenScratchRegister < registerPool.front() || codegenScratchRegister > registerPool.back());

        std::vector<std::size_t> order;
        order.reserve(intervals.size());
        for(std::size_t id = 0; id < intervals.size(); ++id){
            if(intervals[id] && !intervals[id]->crossesCall) order.push_back(id);
        }
        std::sort(order.begin(), order.end(), [&](std::size_t lhs, std::size_t rhs){
            return std::pair{intervals[lhs]->start, lhs} < std::pair{intervals[rhs]->start, rhs};
        });

        std::vector<std::optional<std::uint8_t>> assignments(intervals.size());
        // active 和 registerPool 使用相同的下标。空项代表一个已回收的寄存器。
        std::array<std::optional<std::size_t>, registerPool.size()> active{};
        for(const auto id : order){
            const auto &current = *intervals[id];
            for(auto &activeId : active){
                // 区间包含 end。只有旧区间的 end 严格小于当前 start 时才能复用。
                if(activeId && intervals[*activeId]->end < current.start) activeId.reset();
            }

            auto slot = std::find(active.begin(), active.end(), std::nullopt);
            if(slot == active.end()){
                slot = std::max_element(active.begin(), active.end(), [&](const auto &lhs, const auto &rhs){
                    return intervals[*lhs]->end < intervals[*rhs]->end;
                });
                const auto spillId = **slot;
                // 同结束点时保留已有区间。否则让最晚结束的区间整段落栈。
                if(current.end >= intervals[spillId]->end) continue;
                assignments[spillId].reset();
            }

            assignments[id] = registerPool[slot - active.begin()];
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
            if(intervals[id] && !assignments[id]){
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
                std::uint8_t nextUseRegister = firstUseRegister;
                std::optional<FrameIndex> defSlot;

                for(auto &operand : instruction.operands){
                    const auto *reg = std::get_if<VirtualReg>(&operand);
                    if(!reg) continue;

                    if(const auto assigned = assignments[reg->id]){
                        operand = PhysicalReg{*assigned, reg->role};
                        continue;
                    }
                    const auto slot = spillSlots[reg->id];
                    if(reg->role == Role::Use){
                        if(nextUseRegister > lastUseRegister){
                            throw std::logic_error("too many virtual register uses");
                        }
                        const auto scratch = nextUseRegister++;
                        rewritten.push_back({Op::Lw, {PhysicalReg{scratch, Role::Def}, slot}});
                        operand = PhysicalReg{scratch, Role::Use};
                    }
                    else{
                        if(defSlot) throw std::logic_error("multiple virtual register definitions");
                        defSlot = slot;
                        operand = PhysicalReg{defRegister, Role::Def};
                    }
                }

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
