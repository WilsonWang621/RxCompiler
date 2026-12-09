#pragma once

#include "live_interval.hpp"
#include "machine_cfg.hpp"
#include "machine_liveness.hpp"
#include "machine_ir.hpp"

#include <cstddef>
#include <optional>
#include <stdexcept>
#include <utility>

class RegisterAllocator{ // 分配物理寄存器或栈位置  ——spill all strategy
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

        // 当前把有活跃区间的 vreg 都分配到独立栈槽。
        const auto firstSlot = function.stackObjects.size();
        std::vector<FrameIndex> spillSlots(intervals.size());
        std::size_t spillCount = 0;
        for(std::size_t id = 0; id < intervals.size(); ++id){
            if(intervals[id]){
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
