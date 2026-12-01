#pragma once

#include "machine_ir.hpp"

#include <stdexcept>

class CallingConvention{ // 安排参数和返回值位置，记录调用破坏和保存的寄存器。
public:
    void lower(MachineFunction &function) const{
        using Op = MachineOpcode;
        using Role = RegisterRole;

        if(function.parameterRegs.size() > 8){
            throw std::runtime_error("stack arguments are not implemented");
        }

        for(auto &block : function.blocks){
            auto &instructions = block->instructions;
            if(instructions.empty() || instructions.back().opcode != Op::Ret || instructions.back().operands.empty()){ 
                continue;
            }

            const auto value = instructions.back().operands.at(0);
            instructions.back().operands.clear();
            instructions.insert(instructions.end() - 1, MachineInstruction{Op::Copy, {PhysicalReg{10, Role::Def}, value}});
        }

        if(function.parameterRegs.empty()) return;

        auto entry = std::make_unique<MachineBasicBlock>();
        entry->name = "arguments";
        for(std::size_t i = 0; i < function.parameterRegs.size(); ++i){
            const auto argReg = static_cast<std::uint8_t>(10 + i);
            entry->instructions.push_back({Op::Copy, {
                VirtualReg{function.parameterRegs[i], Role::Def},
                PhysicalReg{argReg, Role::Use}
            }});
        }
        entry->instructions.push_back({Op::Jump, {BlockRef{function.blocks.front().get()}}});
        function.blocks.insert(function.blocks.begin(), std::move(entry));
    }
};
