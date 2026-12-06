#pragma once

#include "machine_ir.hpp"

#include <stdexcept>
#include <utility>

class FrameLayout{
public:
    void apply(MachineFunction &function) const{
        using Op = MachineOpcode;
        using Role = RegisterRole;
        constexpr std::uint32_t stackAlignment = 16; //标准 RISC‑V ABI 要求栈指针按 16 字节对齐
        constexpr std::uint32_t maxFrameSize = 2032; // Largest aligned positive ADDI immediate.
        constexpr std::uint8_t sp = 2; //x2表示stack pointer

        const auto alignUp = [](std::uint64_t size, std::uint32_t alignment){
            return (size + alignment - 1) / alignment * alignment;
        };

        std::vector<std::uint32_t> offsets;
        offsets.reserve(function.stackObjects.size());
        std::uint64_t size = 0;
        for(const auto &object : function.stackObjects){
            if(object.alignment == 0 || object.alignment > stackAlignment || (object.alignment & (object.alignment - 1)) != 0){
                throw std::runtime_error("unsupported stack object alignment");
            }
            size = alignUp(size, object.alignment);
            if(size > maxFrameSize || object.size > maxFrameSize - size){
                throw std::runtime_error("stack frame is too large");
            }
            offsets.push_back(static_cast<std::uint32_t>(size));
            size += object.size;
        }

        const auto frameSize = static_cast<std::uint32_t>(alignUp(size, stackAlignment));
        const auto adjustSp = [](std::uint32_t bits) -> MachineInstruction{
            return {Op::Addi, {PhysicalReg{sp, Role::Def}, PhysicalReg{sp, Role::Use}, Immediate{bits}}};
        };

        for(const auto &block : function.blocks){
            for(const auto &instruction : block->instructions){
                if(instruction.opcode != Op::Lw && instruction.opcode != Op::Sw) continue;
                if(const auto *slot = std::get_if<FrameIndex>(&instruction.operands.at(1))){
                    if(slot->id >= offsets.size()) throw std::logic_error("invalid frame index");
                }
            }
        }

        for(auto &block : function.blocks){
            auto &instructions = block->instructions;
            for(auto &instruction : instructions){
                if(instruction.opcode != Op::Lw && instruction.opcode != Op::Sw) continue;
                if(const auto *slot = std::get_if<FrameIndex>(&instruction.operands.at(1))){
                    const auto offset = offsets[slot->id];
                    instruction.operands.push_back(Immediate{offset});
                    instruction.operands[1] = PhysicalReg{sp, Role::Use};
                }
            }
            if(frameSize && !instructions.empty() && instructions.back().opcode == Op::Ret){
                instructions.insert(instructions.end() - 1, adjustSp(frameSize));
            }
        }

        if(frameSize && !function.blocks.empty()){
            auto prologue = std::make_unique<MachineBasicBlock>();
            prologue->name = "prologue";
            prologue->instructions.push_back(adjustSp(0u - frameSize));
            prologue->instructions.push_back({Op::Jump, {BlockRef{function.blocks.front().get()}}});
            function.blocks.insert(function.blocks.begin(), std::move(prologue));
        }
    }
};
