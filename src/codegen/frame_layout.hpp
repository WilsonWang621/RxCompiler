#pragma once

#include "calling_convention.hpp"
#include "machine_ir.hpp"

#include <bitset>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>

class FrameLayout{
public:
    void apply(MachineFunction &function) const{ //抽象的栈槽编号变成具体的 sp + 偏移
        using Op = MachineOpcode;
        using Role = RegisterRole;
        constexpr std::uint32_t stackAlignment = 16; //标准 RISC‑V ABI 要求栈指针按 16 字节对齐
        constexpr std::uint32_t wordSize = 4;
        constexpr auto maxStackOffset = std::numeric_limits<std::uint32_t>::max();
        constexpr auto maxFrameSize = maxStackOffset / stackAlignment * stackAlignment;
        constexpr std::uint8_t sp = 2; //x2表示stack pointer
        constexpr std::uint8_t ra = 1;
        constexpr auto scratch = codegenScratchRegister;

        // 1. 准备需要放进栈帧的对象
        std::bitset<32> definedRegisters;
        bool hasCall = false;
        for(const auto &block : function.blocks){
            for(const auto &instruction : block->instructions){
                hasCall |= instruction.opcode == Op::Call;
                for(const auto &operand : instruction.operands){
                    const auto *reg = std::get_if<PhysicalReg>(&operand);
                    if(reg && reg->role == Role::Def) definedRegisters.set(reg->id);
                }
            }
        }
        std::vector<std::uint8_t> savedRegisters;
        for(const auto reg : calleeSavedRegisters){
            if(definedRegisters.test(reg)) savedRegisters.push_back(reg);
        }
        if(hasCall) savedRegisters.push_back(ra);
        const auto firstSavedSlot = function.stackObjects.size();
        function.stackObjects.resize(firstSavedSlot + savedRegisters.size(), {wordSize, wordSize});

        const auto alignUp = [](std::uint64_t size, std::uint32_t alignment){
            return (size + alignment - 1) / alignment * alignment;
        };

        //2. 算出每个对象的偏移和整个帧的大小
        std::vector<std::uint32_t> offsets;
        offsets.reserve(function.stackObjects.size());
        if(function.maxOutgoingStackArgs > maxFrameSize / wordSize){
            throw std::runtime_error(function.name + ": stack frame exceeds RV32 address range");
        }
        // 各调用点复用从 0(sp) 开始的出参区，局部对象、spill 槽和保存槽排在后面。
        std::uint64_t size = function.maxOutgoingStackArgs * wordSize;
        for(const auto &object : function.stackObjects){
            if(object.alignment == 0 || object.alignment > stackAlignment || (object.alignment & (object.alignment - 1)) != 0){
                throw std::runtime_error(function.name + ": unsupported stack object alignment");
            }
            size = alignUp(size, object.alignment);
            if(size > maxFrameSize || object.size > maxFrameSize - size){
                throw std::runtime_error(function.name + ": stack frame exceeds RV32 address range");
            }
            offsets.push_back(static_cast<std::uint32_t>(size));
            size += object.size;
        }

        //3. 把栈槽操作数改写成实际的访存地址
        const auto frameSize = static_cast<std::uint32_t>(alignUp(size, stackAlignment));
        const auto addToSp = [](std::vector<MachineInstruction> &instructions, MachineOperand dst, Immediate offset){
            if(offset.fitsSigned12()){
                instructions.push_back({Op::Addi, {dst, PhysicalReg{sp, Role::Use}, offset}});
            }
            else{
                instructions.push_back({Op::Li, {PhysicalReg{scratch, Role::Def}, offset}});
                instructions.push_back({Op::Add, {dst, PhysicalReg{sp, Role::Use}, PhysicalReg{scratch, Role::Use}}});
            }
        };
        const auto accessStack = [&](std::vector<MachineInstruction> &instructions, Op opcode,
                                     MachineOperand value, Immediate offset){
            auto base = sp;
            if(!offset.fitsSigned12()){
                addToSp(instructions, PhysicalReg{scratch, Role::Def}, offset);
                base = scratch;
                offset = Immediate{0};
            }
            instructions.push_back({opcode, {value, PhysicalReg{base, Role::Use}, offset}});
        };
        const auto preserveRegisters = [&](std::vector<MachineInstruction> &instructions, Op opcode, Role role){
            for(std::size_t index = 0; index < savedRegisters.size(); ++index){
                accessStack(instructions, opcode, PhysicalReg{savedRegisters[index], role},
                            Immediate{offsets[firstSavedSlot + index]});
            }
        };
        const auto stackOffset = [&](const MachineInstruction &instruction) -> std::optional<std::uint32_t>{
            const auto opcode = instruction.opcode;
            if(opcode != Op::Lw && opcode != Op::Sw && opcode != Op::Lbu && opcode != Op::Sb
               && opcode != Op::FrameAddr) return std::nullopt;

            const auto &address = instruction.operands.at(1);
            if(const auto *slot = std::get_if<FrameIndex>(&address)){
                // 局部对象和 spill 槽按各自的对齐要求布局，从表中取偏移。
                if(slot->id >= offsets.size()) throw std::logic_error("invalid frame index");
                return offsets[slot->id];
            }
            if(const auto *slot = std::get_if<OutgoingStackArg>(&address)){
                if(opcode != Op::Sw || slot->index >= function.maxOutgoingStackArgs){
                    throw std::logic_error("invalid outgoing stack argument");
                }
                return static_cast<std::uint32_t>(slot->index * wordSize); // 第 9 个实参在 0(sp)。
            }
            if(const auto *slot = std::get_if<IncomingStackArg>(&address)){
                if(opcode != Op::Lw) throw std::logic_error("invalid incoming stack argument");
                if(slot->index > (maxStackOffset - frameSize) / wordSize){
                    throw std::runtime_error("incoming stack argument offset is too large");
                }
                // 加上本函数帧大小回到入口时的 sp，再按槽号访问调用者的出参区。
                return static_cast<std::uint32_t>(frameSize + slot->index * wordSize);
            }
            return std::nullopt;
        };

        for(auto &block : function.blocks){
            auto &instructions = block->instructions;
            std::vector<MachineInstruction> rewritten;
            rewritten.reserve(instructions.size());
            for(auto &instruction : instructions){
                std::optional<std::uint32_t> offset;
                try{
                    offset = stackOffset(instruction);
                }
                catch(const std::exception &error){
                    throw std::runtime_error(codegenInstructionContext(function.name, block->name,
                        static_cast<int>(instruction.opcode)) + error.what());
                }
                if(offset){
                    if(instruction.opcode == Op::FrameAddr){
                        addToSp(rewritten, instruction.operands.front(), Immediate{*offset});
                    }
                    else{
                        accessStack(rewritten, instruction.opcode, instruction.operands.front(), Immediate{*offset});
                    }
                    continue;
                }
                if(frameSize && instruction.opcode == Op::Ret){
                    // 趁 sp 仍指向本帧时恢复寄存器，再释放栈帧。
                    preserveRegisters(rewritten, Op::Lw, Role::Def);
                    addToSp(rewritten, PhysicalReg{sp, Role::Def}, Immediate{frameSize});
                }
                rewritten.push_back(std::move(instruction));
            }
            instructions = std::move(rewritten);
        }

        //4. 插入函数入口和返回路径的栈操作
        if(frameSize && !function.blocks.empty()){
            auto prologue = std::make_unique<MachineBasicBlock>();
            prologue->name = "prologue";
            addToSp(prologue->instructions, PhysicalReg{sp, Role::Def}, Immediate{0u - frameSize});
            preserveRegisters(prologue->instructions, Op::Sw, Role::Use);
            prologue->instructions.push_back({Op::Jump, {BlockRef{function.blocks.front().get()}}});
            function.blocks.insert(function.blocks.begin(), std::move(prologue));
        }
    }
};
