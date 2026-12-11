//Translate the IR operation into the machine instructions of the target ISA
#pragma once

#include "../ir/data_layout.hpp"
#include "../ir/module.hpp"
#include "machine_ir.hpp"
#include "phi_lowering.hpp"

#include <limits>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <utility>

class InstructionSelector{ // 将现有 IR 转换成机器 IR。
private:
    using FunctionMap = std::unordered_map<std::string, const IRFunction *>;

    static bool isWordType(const IRType &type){
        return type == IRType::I32 || type == IRType::Ptr;
    }

    static bool isCallValueType(const IRType &type){
        return isWordType(type) || type == IRType::I1;
    }

    static bool isAggregateType(const IRType &type){
        return type.kind() == IRType::Array || type.kind() == IRType::Struct;
    }

    static void selectFunction(const IRFunction &ir, const FunctionMap &functions, MachineFunction &machine){
        // 先为基本块和IR值建立映射
        machine.name = ir.name;
        machine.isInternal = ir.isInternal;

        //IRBasicBlock* → MachineBasicBlock* 每个 IR 块对应一个新建的 MIR 块
        PhiLowering::BlockMap blockMap;
        //IR 值名 → vreg 编号。先登记形参，再登记每条有 result 的指令
        PhiLowering::ValueMap valueMap;

        // 聚合返回区地址占第一个参数位置。聚合形参各占一个地址字。
        std::optional<std::uint32_t> returnAddress;
        if(isAggregateType(ir.returnType)){
            returnAddress = machine.createVirtualReg();
            machine.parameterRegs.push_back(*returnAddress);
        }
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

            const auto allocateStackObject = [&](VirtualReg address, IRStorageLayout layout){
                const FrameIndex slot{static_cast<std::uint32_t>(machine.stackObjects.size())};
                machine.stackObjects.push_back({layout.size, layout.alignment});
                emit(MachineOpcode::FrameAddr, {address, slot});
            };

            const auto use = [&](const IRValue &value) -> VirtualReg{ // 聚合 vreg 保存临时区地址，标量 vreg 保存值。
                if(!value.name.empty()){
                    return {valueMap.at(value.name), RegisterRole::Use};
                }
                if(isAggregateType(value.type)){
                    throw std::runtime_error(ir.name + " / " + block.name + ": unsupported aggregate constant");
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
                    return std::runtime_error(codegenInstructionContext(ir.name, block.name, static_cast<int>(instruction.opcode)) + message);
                };
                const auto copyAggregate = [&](const char *callee, VirtualReg destination, VirtualReg source, std::uint64_t size){
                    if(size == 0) return;
                    if(size > std::numeric_limits<std::uint32_t>::max()){
                        throw selectionError("aggregate copy size exceeds RV32 address range");
                    }
                    const auto bytes = use(IRValue{IRType::I32, "", static_cast<std::uint32_t>(size)});
                    emit(MachineOpcode::Call, {SymbolRef{callee}, destination, source, bytes});
                };
                const auto emitBinary = [&](MachineOpcode opcode){
                    const auto dst = def();
                    const auto lhs = use(instruction.operands.at(0));
                    const auto rhs = use(instruction.operands.at(1));
                    emit(opcode, {dst, lhs, rhs});
                };

                switch(instruction.opcode){
                    case IROpcode::Phi:
                        break; // 全部块选择完后，将 phi 降低为前驱边上的并行拷贝。
                    case IROpcode::Alloca:{
                        if(instruction.allocatedType == IRType::Void){
                            throw selectionError("unsupported alloca type");
                        }
                        allocateStackObject(def(), storageLayout(instruction.allocatedType));
                        break;
                    }
                    case IROpcode::GetElementPtr:{
                        const auto base = use(instruction.operands.at(0));
                        const auto addConstantOffset = [&](std::uint32_t offset){
                            const Immediate immediate{offset};
                            if(immediate.fitsSigned12()){
                                emit(MachineOpcode::Addi, {def(), base, immediate});
                            }
                            else{
                                const auto offsetReg = use(IRValue{IRType::I32, "", offset});
                                emit(MachineOpcode::Add, {def(), base, offsetReg});
                            }
                        };
                        if(instruction.arrayType.kind() == IRType::Array){
                            // Vec 也用数组 GEP，步长只取元素的完整大小。
                            const auto stride = static_cast<std::uint32_t>(storageLayout(instruction.arrayType.elementType()).size);
                            const auto &index = instruction.operands.at(1);
                            if(index.name.empty()){
                                addConstantOffset(index.bits * stride);
                            }
                            else{
                                const auto indexReg = use(index);
                                const auto strideReg = use(IRValue{IRType::I32, "", stride});
                                const auto offsetReg = machine.createVirtualReg();
                                emit(MachineOpcode::Mul, {VirtualReg{offsetReg, RegisterRole::Def}, indexReg, strideReg});
                                emit(MachineOpcode::Add, {def(), base, VirtualReg{offsetReg, RegisterRole::Use}});
                            }
                        }
                        else{
                            if(!instruction.structure || instruction.fieldIndex >= instruction.structure->fields.size()){
                                throw selectionError("invalid struct field address");
                            }
                            addConstantOffset(static_cast<std::uint32_t>(structFieldOffset(*instruction.structure, instruction.fieldIndex)));
                        }
                        break;
                    }
                    case IROpcode::Load:{
                        const auto &type = instruction.result.value().type;
                        if(isAggregateType(type)){
                            const auto layout = storageLayout(type);
                            const auto snapshot = def();
                            allocateStackObject(snapshot, layout);
                            // 私有快照与源对象不重叠，在此处完成取值。
                            copyAggregate("memcpy", VirtualReg{snapshot.id, RegisterRole::Use}, use(instruction.operands.at(0)), layout.size);
                            break;
                        }
                        if(!isWordType(type) && type != IRType::I1){
                            throw selectionError("unsupported load type");
                        }
                        const auto opcode = type == IRType::I1 ? MachineOpcode::Lbu : MachineOpcode::Lw;
                        emit(opcode, {def(), use(instruction.operands.at(0)), Immediate{0}});
                        break;
                    }
                    case IROpcode::Store:{
                        const auto &value = instruction.operands.at(0);
                        if(isAggregateType(value.type)){
                            const auto destination = use(instruction.operands.at(1));
                            copyAggregate("memmove", destination, use(value), storageLayout(value.type).size);
                            break;
                        }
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
                        if(returnAddress){
                            // 返回区由调用者单独分配，写完后直接返回。
                            copyAggregate("memcpy", VirtualReg{*returnAddress, RegisterRole::Use},
                                use(instruction.operands.at(0)), storageLayout(ir.returnType).size);
                            emit(MachineOpcode::Ret, {});
                        }
                        else if(instruction.operands.empty()){
                            emit(MachineOpcode::Ret, {});
                        }
                        else{
                            emit(MachineOpcode::Ret, {use(instruction.operands.front())});
                        }
                        break;
                    case IROpcode::Call:{
                        const auto &callee = *functions.at(instruction.callee);
                        std::vector<MachineOperand> operands{SymbolRef{instruction.callee}};
                        if(instruction.result){
                            const auto &type = instruction.result->type;
                            if(isAggregateType(type) && !callee.isDeclaration){
                                const auto address = def();
                                allocateStackObject(address, storageLayout(type));
                                operands.emplace_back(VirtualReg{address.id, RegisterRole::Use});
                            }
                            else if(isCallValueType(type)){
                                operands.push_back(def());
                            }
                            else{
                                throw selectionError("unsupported call result type: " + instruction.callee);
                            }
                        }
                        for(const auto &argument : instruction.operands){
                            if(isAggregateType(argument.type) && !callee.isDeclaration){
                                // 每个按值实参使用独立副本，即使多个实参来自同一个值。
                                const auto layout = storageLayout(argument.type);
                                const auto id = machine.createVirtualReg();
                                allocateStackObject(VirtualReg{id, RegisterRole::Def}, layout);
                                const VirtualReg address{id, RegisterRole::Use};
                                copyAggregate("memcpy", address, use(argument), layout.size);
                                operands.push_back(address);
                            }
                            else if(isCallValueType(argument.type)){
                                operands.push_back(use(argument));
                            }
                            else{
                                throw selectionError("unsupported call argument type: " + instruction.callee);
                            }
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
        PhiLowering{}.lower(ir, machine, blockMap, valueMap);
    }

public:
    MachineModule select(const IRModule &ir) const{
        FunctionMap functions;
        for(const auto &function : ir.functions()){
            functions.emplace(function->name, function.get());
        }

        MachineModule machine;
        for(const auto &irFunction : ir.functions()){ //外层遍历 IRModule，为每个有函数体的 IR 函数创建一个 MachineFunction
            if(irFunction->isDeclaration) continue;

            auto function = std::make_unique<MachineFunction>();
            selectFunction(*irFunction, functions, *function);
            machine.functions.push_back(std::move(function));
        }
        return machine;
    }
};
