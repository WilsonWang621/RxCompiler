//Translate the IR operation into the machine instructions of the target ISA
#pragma once

#include "../ir/data_layout.hpp"
#include "../ir/module.hpp"
#include "machine_ir.hpp"

#include <stdexcept>
#include <unordered_map>
#include <utility>

class InstructionSelector{ // 将现有 IR 转换成机器 IR。
private:
    static bool isWordType(const IRType &type){
        return type == IRType::I32 || type == IRType::Ptr;
    }

    static bool isCallValueType(const IRType &type){
        return isWordType(type) || type == IRType::I1;
    }

    static void selectFunction(const IRFunction &ir, MachineFunction &machine){ //把一个 IRFunction 转成一个 MachineFunction
        // 先为基本块和IR值建立映射
        machine.name = ir.name;
        machine.isInternal = ir.isInternal;

        //IRBasicBlock* → MachineBasicBlock* 每个 IR 块对应一个新建的 MIR 块
        std::unordered_map<const IRBasicBlock *, MachineBasicBlock *> blockMap;
        //IR 值名 → vreg 编号。先登记形参，再登记每条有 result 的指令
        std::unordered_map<std::string, std::uint32_t> valueMap;

        //形参的编号还会按声明顺序存入 parameterRegs，供 CallingConvention 生成入口处从 a0–a7 到虚拟寄存器的拷贝
        for(const auto &parameter : ir.parameters){
            const auto id = machine.createVirtualReg();
            valueMap.emplace(parameter.name, id);
            machine.parameterRegs.push_back(id);
        }

        for(const auto &irBlock : ir.blocks){
            auto block = std::make_unique<MachineBasicBlock>();
            block->name = irBlock->name;
            blockMap.emplace(irBlock.get(), block.get());
            machine.blocks.push_back(std::move(block));

            for(const auto &instruction : irBlock->instructions){
                if(instruction.result){
                    valueMap.emplace(instruction.result->name, machine.createVirtualReg());
                }
            }
        }

        //第二遍逐条生成 MIR
        for(const auto &irBlock : ir.blocks){
            auto &block = *blockMap.at(irBlock.get());

            const auto emit = [&](MachineOpcode opcode, std::vector<MachineOperand> operands){//把一条指令追加到当前 MIR 块
                block.instructions.push_back({opcode, std::move(operands)});
            };

            const auto use = [&](const IRValue &value) -> VirtualReg{ //把一个 IR 值变成可读取的寄存器操作数
                if(!value.name.empty()){
                    return {valueMap.at(value.name), RegisterRole::Use};
                }

                const auto id = machine.createVirtualReg();
                emit(MachineOpcode::Li, {VirtualReg{id, RegisterRole::Def}, Immediate{value.bits}});
                return {id, RegisterRole::Use};
            };

            for(const auto &instruction : irBlock->instructions){
                const auto def = [&]{ //查当前 IR 指令的结果名，返回带 Def 标记的虚拟寄存器，表示这条指令写入它
                    return VirtualReg{valueMap.at(instruction.result.value().name), RegisterRole::Def};
                };
                const auto selectionError = [&](const std::string &message){
                    return std::runtime_error(codegenInstructionContext(ir.name, block.name,
                        static_cast<int>(instruction.opcode)) + message);
                };
                const auto emitBinary = [&](MachineOpcode opcode){
                    const auto dst = def();
                    const auto lhs = use(instruction.operands.at(0));
                    const auto rhs = use(instruction.operands.at(1));
                    emit(opcode, {dst, lhs, rhs});
                };

                switch(instruction.opcode){
                    case IROpcode::Alloca:{
                        if(!isWordType(instruction.allocatedType) && instruction.allocatedType != IRType::I1){
                            throw selectionError("unsupported alloca type");
                        }
                        const auto layout = storageLayout(instruction.allocatedType);
                        const FrameIndex slot{static_cast<std::uint32_t>(machine.stackObjects.size())};
                        machine.stackObjects.push_back({layout.size, layout.alignment});
                        emit(MachineOpcode::FrameAddr, {def(), slot});
                        break;
                    }
                    case IROpcode::Load:{
                        const auto &type = instruction.result.value().type;
                        if(!isWordType(type) && type != IRType::I1){
                            throw selectionError("unsupported load type");
                        }
                        const auto opcode = type == IRType::I1 ? MachineOpcode::Lbu : MachineOpcode::Lw;
                        emit(opcode, {def(), use(instruction.operands.at(0)), Immediate{0}});
                        break;
                    }
                    case IROpcode::Store:{
                        const auto &value = instruction.operands.at(0);
                        if(!isWordType(value.type) && value.type != IRType::I1){
                            throw selectionError("unsupported store type");
                        }
                        const auto opcode = value.type == IRType::I1 ? MachineOpcode::Sb : MachineOpcode::Sw;
                        emit(opcode, {use(value), use(instruction.operands.at(1)), Immediate{0}});
                        break;
                    }
                    case IROpcode::Add:
                        emitBinary(MachineOpcode::Add);
                        break;
                    case IROpcode::Sub:
                        emitBinary(MachineOpcode::Sub);
                        break;
                    case IROpcode::ICmp:{
                        using Op = MachineOpcode;
                        using Pred = IRComparePredicate;
                        using Role = RegisterRole;

                        const auto dst = def();
                        const auto lhs = use(instruction.operands.at(0));
                        const auto rhs = use(instruction.operands.at(1));
                        const bool isI1 = instruction.operands.at(0).type == IRType::I1;

                        const auto emitLess = [&](Op opcode, VirtualReg left, VirtualReg right, bool invert){
                            if(isI1 && opcode == Op::Slt){
                                // 有符号 i1 中，位模式 1 表示 -1，顺序与寄存器里的 0/1 相反。
                                opcode = Op::Sltu;
                                std::swap(left, right);
                            }
                            if(invert){  // a <= b 等价于 !(b < a)
                                const auto id = machine.createVirtualReg();
                                emit(opcode, {VirtualReg{id, Role::Def}, left, right});
                                emit(Op::Xori, {dst, VirtualReg{id, Role::Use}, Immediate{1}});
                            }
                            else{
                                emit(opcode, {dst, left, right});
                            }
                        };

                        switch(instruction.predicate){
                            case Pred::Slt: emitLess(Op::Slt, lhs, rhs, false); break;
                            case Pred::Sgt: emitLess(Op::Slt, rhs, lhs, false); break;
                            case Pred::Sle: emitLess(Op::Slt, rhs, lhs, true); break;
                            case Pred::Sge: emitLess(Op::Slt, lhs, rhs, true); break;
                            case Pred::Ult: emitLess(Op::Sltu, lhs, rhs, false); break;
                            case Pred::Ugt: emitLess(Op::Sltu, rhs, lhs, false); break;
                            case Pred::Ule: emitLess(Op::Sltu, rhs, lhs, true); break;
                            case Pred::Uge: emitLess(Op::Sltu, lhs, rhs, true); break;
                            case Pred::Eq:
                            case Pred::Ne:{
                                const auto id = machine.createVirtualReg();
                                emit(Op::Xor, {VirtualReg{id, Role::Def}, lhs, rhs});
                                const VirtualReg difference{id, Role::Use};
                                if(instruction.predicate == Pred::Eq){
                                    emit(Op::Sltiu, {dst, difference, Immediate{1}});
                                }
                                else{
                                    emit(Op::Sltu, {dst, PhysicalReg{0, Role::Use}, difference});
                                }
                                break;
                            }
                        }
                        break;
                    }
                    case IROpcode::Br:{
                        const auto target = BlockRef{
                            blockMap.at(instruction.destination.at(0))
                        };
                        if(instruction.operands.empty()){  //无条件跳转
                            emit(MachineOpcode::Jump, {target});
                        }
                        else{
                            const auto condition = use(instruction.operands.at(0));
                            const auto falseTarget = BlockRef{
                                blockMap.at(instruction.destination.at(1))
                            };
                            emit(MachineOpcode::BrCond, {condition, target, falseTarget});
                        }
                        break;
                    }
                    case IROpcode::Ret:
                        if(instruction.operands.empty()){
                            emit(MachineOpcode::Ret, {});
                        }
                        else{
                            emit(MachineOpcode::Ret, {use(instruction.operands.front())});
                        }
                        break;
                    case IROpcode::Call:{ //Call [SymbolRef, 可选结果, 实参...]
                        std::vector<MachineOperand> operands{SymbolRef{instruction.callee}};
                        if(instruction.result){
                            if(!isCallValueType(instruction.result->type)){
                                throw selectionError("unsupported call result type: " + instruction.callee);
                            }
                            operands.push_back(def());
                        }
                        for(const auto &argument : instruction.operands){
                            if(!isCallValueType(argument.type)){
                                throw selectionError("unsupported call argument type: " + instruction.callee);
                            }
                            operands.push_back(use(argument));
                        }
                        emit(MachineOpcode::Call, std::move(operands));
                        break;
                    }
                    case IROpcode::Mul:
                        emitBinary(MachineOpcode::Mul);
                        break;
                    case IROpcode::SDiv:
                        emitBinary(MachineOpcode::Div);
                        break;
                    case IROpcode::UDiv:
                        emitBinary(MachineOpcode::Divu);
                        break;
                    case IROpcode::SRem:
                        emitBinary(MachineOpcode::Rem);
                        break;
                    case IROpcode::URem:
                        emitBinary(MachineOpcode::Remu);
                        break;
                    case IROpcode::And:
                        emitBinary(MachineOpcode::And);
                        break;
                    case IROpcode::Or:
                        emitBinary(MachineOpcode::Or);
                        break;
                    case IROpcode::Xor:
                        emitBinary(MachineOpcode::Xor);
                        break;
                    case IROpcode::Shl:
                        emitBinary(MachineOpcode::Sll);
                        break;
                    case IROpcode::LShr:
                        emitBinary(MachineOpcode::Srl);
                        break;
                    case IROpcode::AShr:
                        emitBinary(MachineOpcode::Sra);
                        break;
                    case IROpcode::ZExt:
                        // i1 在虚拟寄存器中已经用整字的 0 或 1 表示。
                        emit(MachineOpcode::Copy, {def(), use(instruction.operands.at(0))});
                        break;
                    default:
                        throw selectionError("unsupported IR opcode");
                }
            }
        }
    }

public:
    MachineModule select(const IRModule &ir) const{
        MachineModule machine;
        for(const auto &irFunction : ir.functions()){ //外层遍历 IRModule，为每个有函数体的 IR 函数创建一个 MachineFunction
            if(irFunction->isDeclaration) continue;

            auto function = std::make_unique<MachineFunction>();
            selectFunction(*irFunction, *function);
            machine.functions.push_back(std::move(function));
        }
        return machine;
    }
};
