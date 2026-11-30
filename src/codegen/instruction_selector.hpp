//Translate the IR operation into the machine instructions of the target ISA
#pragma once

#include "../ir/module.hpp"
#include "machine_ir.hpp"

#include <stdexcept>
#include <unordered_map>
#include <utility>

class InstructionSelector{ // 将现有 IR 转换成机器 IR，保留调用和 phi 等待降低的操作。
private:
    static void selectFunction(const IRFunction &ir, MachineFunction &machine){
        machine.name = ir.name;
        machine.isInternal = ir.isInternal;

        std::unordered_map<const IRBasicBlock *, MachineBasicBlock *> blockMap;
        std::unordered_map<std::string, std::uint32_t> valueMap;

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

        for(const auto &irBlock : ir.blocks){
            auto &block = *blockMap.at(irBlock.get());

            const auto emit = [&](MachineOpcode opcode, std::vector<MachineOperand> operands){
                block.instructions.push_back({opcode, std::move(operands)});
            };

            const auto use = [&](const IRValue &value) -> VirtualReg{
                if(!value.name.empty()){
                    return {valueMap.at(value.name), RegisterRole::Use};
                }

                const auto id = machine.createVirtualReg();
                emit(MachineOpcode::Li,
                     {VirtualReg{id, RegisterRole::Def}, Immediate{value.bits}});
                return {id, RegisterRole::Use};
            };

            for(const auto &instruction : irBlock->instructions){
                const auto emitBinary = [&](MachineOpcode opcode){
                    const auto dst = VirtualReg{
                        valueMap.at(instruction.result.value().name),
                        RegisterRole::Def
                    };
                    const auto lhs = use(instruction.operands.at(0));
                    const auto rhs = use(instruction.operands.at(1));
                    emit(opcode, {dst, lhs, rhs});
                };

                switch(instruction.opcode){
                    case IROpcode::Add:
                        emitBinary(MachineOpcode::Add);
                        break;
                    case IROpcode::Sub:
                        emitBinary(MachineOpcode::Sub);
                        break;
                    case IROpcode::ICmp:
                        if(instruction.predicate != IRComparePredicate::Slt){
                            throw std::runtime_error("unsupported ICmp predicate");
                        }
                        emitBinary(MachineOpcode::Slt);
                        break;
                    case IROpcode::Br:{
                        const auto target = BlockRef{
                            blockMap.at(instruction.destination.at(0))
                        };
                        if(instruction.operands.empty()){
                            emit(MachineOpcode::Jump, {target});
                        }
                        else{
                            const auto condition = use(instruction.operands.at(0));
                            const auto falseTarget = BlockRef{
                                blockMap.at(instruction.destination.at(1))
                            };
                            emit(MachineOpcode::BrCond,
                                 {condition, target, falseTarget});
                        }
                        break;
                    }
                    case IROpcode::Ret:
                        if(instruction.operands.empty()){
                            emit(MachineOpcode::Ret, {});
                        }
                        else{
                            emit(MachineOpcode::Ret,
                                 {use(instruction.operands.front())});
                        }
                        break;
                    default:
                        throw std::runtime_error(
                            "unsupported IR opcode: " + std::to_string(static_cast<int>(instruction.opcode)));
                }
            }
        }
    }

public:
    MachineModule select(const IRModule &ir) const{
        MachineModule machine;
        for(const auto &irFunction : ir.functions()){
            if(irFunction->isDeclaration) continue;

            auto function = std::make_unique<MachineFunction>();
            selectFunction(*irFunction, *function);
            machine.functions.push_back(std::move(function));
        }
        return machine;
    }
};
