#pragma once

#include "machine_ir.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

class FrameLayout{
public:
    void apply(MachineFunction &function) const{ //抽象的栈槽编号变成具体的 sp + 偏移
        using Op = MachineOpcode;
        using Role = RegisterRole;
        constexpr std::uint32_t stackAlignment = 16; //标准 RISC‑V ABI 要求栈指针按 16 字节对齐
        constexpr std::uint32_t maxFrameSize = 2032; // Largest aligned positive ADDI immediate.
        constexpr std::uint8_t sp = 2; //x2表示stack pointer
        constexpr std::uint8_t ra = 1;

        // 1. 准备需要放进栈帧的对象
        const auto hasCall = std::any_of(function.blocks.begin(), function.blocks.end(), [](const auto &block){
            return std::any_of(block->instructions.begin(), block->instructions.end(), [](const auto &instruction){
                return instruction.opcode == Op::Call;
            });
        });
        if(hasCall) function.stackObjects.push_back({4, 4}); //用于保存 ra
        //第一个 4 是大小，第二个 4 是对齐要求。追加在末尾也让已有的栈槽编号保持有效

        const auto alignUp = [](std::uint64_t size, std::uint32_t alignment){
            return (size + alignment - 1) / alignment * alignment;
        };

        //2. 算出每个对象的偏移和整个帧的大小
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

        //3. 把 FrameIndex 改写成实际的访存地址
        const auto frameSize = static_cast<std::uint32_t>(alignUp(size, stackAlignment));
        const auto adjustSp = [](std::uint32_t bits) -> MachineInstruction{
            return {Op::Addi, {PhysicalReg{sp, Role::Def}, PhysicalReg{sp, Role::Use}, Immediate{bits}}};
        };
        const auto raOffset = hasCall ? offsets.back() : 0;
        const auto accessRa = [raOffset](Op opcode, Role role) -> MachineInstruction{
            return {opcode, {PhysicalReg{ra, role}, PhysicalReg{sp, Role::Use}, Immediate{raOffset}}};
        };
        const auto canUseFrameIndex = [](Op opcode){
            return opcode == Op::Lw || opcode == Op::Sw || opcode == Op::FrameAddr;
        };

        for(const auto &block : function.blocks){
            for(const auto &instruction : block->instructions){
                if(!canUseFrameIndex(instruction.opcode)) continue;
                if(const auto *slot = std::get_if<FrameIndex>(&instruction.operands.at(1))){
                    if(slot->id >= offsets.size()) throw std::logic_error("invalid frame index");
                }
            }
        }

        for(auto &block : function.blocks){
            auto &instructions = block->instructions;
            for(auto &instruction : instructions){
                if(!canUseFrameIndex(instruction.opcode)) continue;
                if(const auto *slot = std::get_if<FrameIndex>(&instruction.operands.at(1))){
                    const auto offset = offsets[slot->id];
                    instruction.operands.push_back(Immediate{offset});
                    instruction.operands[1] = PhysicalReg{sp, Role::Use};
                    if(instruction.opcode == Op::FrameAddr) instruction.opcode = Op::Addi;
                }
            }
            if(frameSize && !instructions.empty() && instructions.back().opcode == Op::Ret){
                if(hasCall) instructions.insert(instructions.end() - 1, accessRa(Op::Lw, Role::Def));
                instructions.insert(instructions.end() - 1, adjustSp(frameSize));
            }
        }

        //4. 插入函数入口和返回路径的栈操作
        if(frameSize && !function.blocks.empty()){
            auto prologue = std::make_unique<MachineBasicBlock>();
            prologue->name = "prologue";
            prologue->instructions.push_back(adjustSp(0u - frameSize));
            if(hasCall) prologue->instructions.push_back(accessRa(Op::Sw, Role::Use));
            prologue->instructions.push_back({Op::Jump, {BlockRef{function.blocks.front().get()}}});
            function.blocks.insert(function.blocks.begin(), std::move(prologue));
        }
    }
};
