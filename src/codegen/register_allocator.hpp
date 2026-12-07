#pragma once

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
        static_assert(codegenScratchRegister != defRegister &&
                      (codegenScratchRegister < firstUseRegister || codegenScratchRegister > lastUseRegister));

        const auto firstSlot = function.stackObjects.size();
        std::vector<std::vector<MachineInstruction>> rewrittenBlocks;
        rewrittenBlocks.reserve(function.blocks.size());

        for(const auto &block : function.blocks){
            auto &rewritten = rewrittenBlocks.emplace_back();
            for(auto instruction : block->instructions){
                std::uint8_t nextUseRegister = firstUseRegister;
                std::optional<FrameIndex> defSlot;

                for(auto &operand : instruction.operands){
                    const auto *reg = std::get_if<VirtualReg>(&operand);
                    if(!reg) continue;

                    if(reg->id >= function.nextVirtualReg){
                        throw std::logic_error("invalid virtual register id");
                    }
                    const FrameIndex slot{static_cast<std::uint32_t>(firstSlot + reg->id)};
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

        function.stackObjects.resize(firstSlot + function.nextVirtualReg, MachineStackObj{4, 4});
        for(std::size_t index = 0; index < function.blocks.size(); ++index){
            function.blocks[index]->instructions = std::move(rewrittenBlocks[index]);
        }
    }
};
