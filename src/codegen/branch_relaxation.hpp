#pragma once

#include "machine_ir.hpp"

#include <stdexcept>
#include <unordered_map>
#include <utility>

class BranchRelaxation{
private:
    using Op = MachineOpcode;

    static int maxSize(Op opcode){
        // Clang 和 REIMU 可以收缩伪指令。按最大展开计算能保守地判断跳转范围。
        switch(opcode){
            case Op::Li:
            case Op::Call:
            case Op::FarBranch:
                return 8;
            case Op::LongJump:
                return 12; // lla + jalr
            case Op::LongBranch:
                return 16; // beq + lla + jalr
            default:
                return 4;
        }
    }

    static bool fitsDisplacement(std::int64_t distance, std::int64_t limit){
        return distance >= -limit && distance < limit && distance % 4 == 0;
    }

public:
    void apply(MachineFunction &function) const{
        constexpr auto branchLimit = 4096;
        constexpr auto jumpLimit = 1048576;
        for(auto &block : function.blocks){
            auto &instructions = block->instructions;
            for(std::size_t index = 0; index < instructions.size(); ++index){
                auto &instruction = instructions[index];
                if(instruction.opcode != Op::BrCond) continue;
                if(instruction.operands.size() != 3){
                    throw std::logic_error(codegenInstructionContext(function.name, block->name,
                        static_cast<int>(instruction.opcode)) + "invalid conditional branch operand count");
                }
                MachineInstruction falseJump{Op::Jump, {std::move(instruction.operands.back())}};
                instruction.operands.pop_back();
                instruction.opcode = Op::BranchNonzero;
                instructions.insert(instructions.begin() + index + 1, std::move(falseJump));
                ++index;
            }
        }

        std::unordered_map<const MachineBasicBlock *, std::int64_t> offsets;
        offsets.reserve(function.blocks.size());
        bool expanded;
        do{
            std::int64_t position = 0;
            for(const auto &block : function.blocks){
                offsets[block.get()] = position;
                for(const auto &instruction : block->instructions){
                    position += maxSize(instruction.opcode);
                }
            }

            expanded = false;
            for(auto &block : function.blocks){
                position = offsets.at(block.get());
                for(auto &instruction : block->instructions){
                    const auto opcode = instruction.opcode;
                    const auto instructionPosition = position;
                    position += maxSize(opcode);
                    if(opcode != Op::Jump && opcode != Op::BranchNonzero && opcode != Op::FarBranch) continue;

                    const auto conditional = opcode != Op::Jump;
                    const auto *target = instruction.operands.size() == (conditional ? 2u : 1u)
                        ? std::get_if<BlockRef>(&instruction.operands.back()) : nullptr;
                    const auto destination = target ? offsets.find(target->block) : offsets.end();
                    if(destination == offsets.end()){
                        throw std::logic_error(codegenInstructionContext(function.name, block->name,
                            static_cast<int>(opcode)) + "invalid branch target");
                    }
                    const auto distance = destination->second - instructionPosition;
                    if(opcode == Op::BranchNonzero && !fitsDisplacement(distance, branchLimit)){
                        // 反向短分支跳过真边的长跳转，落到原来的假边跳转。
                        instruction.opcode = Op::FarBranch;
                    }
                    else if(opcode == Op::FarBranch && !fitsDisplacement(distance - 4, jumpLimit)){
                        instruction.opcode = Op::LongBranch;
                    }
                    else if(opcode == Op::Jump && !fitsDisplacement(distance, jumpLimit)){
                        instruction.opcode = Op::LongJump;
                    }
                    expanded |= instruction.opcode != opcode;
                }
            }
        }while(expanded);
    }
};
