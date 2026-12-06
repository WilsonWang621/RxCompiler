#pragma once

#include "machine_ir.hpp"

#include <cstddef>
#include <ostream>
#include <stdexcept>
#include <unordered_map>

class AsmPrinter{
private:
    using BlockLabels = std::unordered_map<const MachineBasicBlock *, std::string>;

    static unsigned registerId(const MachineOperand &operand){
        const auto *reg = std::get_if<PhysicalReg>(&operand);
        if(!reg || reg->id >= 32) throw std::logic_error("expected an RV32 physical register");
        return reg->id;
    }

    static std::int64_t immediateValue(const MachineOperand &operand){
        const auto *immediate = std::get_if<Immediate>(&operand);
        if(!immediate) throw std::logic_error("expected an RV32 immediate");
        const auto bits = static_cast<std::int64_t>(immediate->bits);
        constexpr std::int64_t signBit = std::int64_t{1} << 31;
        return bits < signBit ? bits : bits - 2 * signBit;
    }

    static const std::string &blockLabel(const MachineOperand &operand, const BlockLabels &labels){
        const auto *ref = std::get_if<BlockRef>(&operand);
        if(!ref) throw std::logic_error("expected a machine basic block target");
        const auto label = labels.find(ref->block);
        if(label == labels.end()) throw std::logic_error("branch target is outside the machine function");
        return label->second;
    }

    static void printBinary(const char *mnemonic, const std::vector<MachineOperand> &operands,
                            std::ostream &out){
        if(operands.size() != 3) throw std::logic_error("invalid machine instruction operand count");
        out << '\t' << mnemonic << " x" << registerId(operands[0])
            << ", x" << registerId(operands[1]) << ", x" << registerId(operands[2]) << '\n';
    }

    static void printInstruction(const MachineInstruction &instruction,
                                 const BlockLabels &labels, std::ostream &out){
        using Op = MachineOpcode;
        const auto &operands = instruction.operands;
        const auto requireOperands = [&](std::size_t count){
            if(operands.size() != count) throw std::logic_error("invalid machine instruction operand count");
        };
        const auto reg = [&](std::size_t index){ return registerId(operands[index]); };
        const auto imm = [&](std::size_t index){ return immediateValue(operands[index]); };
        const auto label = [&](std::size_t index) -> const std::string &{
            return blockLabel(operands[index], labels);
        };
        const auto printMemory = [&](const char *mnemonic){
            requireOperands(3);
            out << '\t' << mnemonic << " x" << reg(0) << ", " << imm(2) << "(x" << reg(1) << ")\n";
        };

        switch(instruction.opcode){
            case Op::Add: printBinary("add", operands, out); break;
            case Op::Sub: printBinary("sub", operands, out); break;
            case Op::Mul: printBinary("mul", operands, out); break;
            case Op::Div: printBinary("div", operands, out); break;
            case Op::Divu: printBinary("divu", operands, out); break;
            case Op::Rem: printBinary("rem", operands, out); break;
            case Op::Remu: printBinary("remu", operands, out); break;
            case Op::And: printBinary("and", operands, out); break;
            case Op::Or: printBinary("or", operands, out); break;
            case Op::Xor: printBinary("xor", operands, out); break;
            case Op::Sll: printBinary("sll", operands, out); break;
            case Op::Srl: printBinary("srl", operands, out); break;
            case Op::Sra: printBinary("sra", operands, out); break;
            case Op::Slt: printBinary("slt", operands, out); break;
            case Op::Sltu: printBinary("sltu", operands, out); break;
            case Op::Li:
                requireOperands(2);
                out << "\tli x" << reg(0) << ", " << imm(1) << '\n';
                break;
            case Op::Copy:
                requireOperands(2);
                out << "\tmv x" << reg(0) << ", x" << reg(1) << '\n';
                break;
            case Op::Addi:
                requireOperands(3);
                out << "\taddi x" << reg(0) << ", x" << reg(1) << ", " << imm(2) << '\n';
                break;
            case Op::Sltiu:
                requireOperands(3);
                out << "\tsltiu x" << reg(0) << ", x" << reg(1) << ", " << imm(2) << '\n';
                break;
            case Op::Xori:
                requireOperands(3);
                out << "\txori x" << reg(0) << ", x" << reg(1) << ", " << imm(2) << '\n';
                break;
            case Op::Lw: printMemory("lw"); break;
            case Op::Sw: printMemory("sw"); break;
            case Op::Lbu: printMemory("lbu"); break;
            case Op::Sb: printMemory("sb"); break;
            case Op::Jump:
                requireOperands(1);
                out << "\tj " << label(0) << '\n';
                break;
            case Op::BrCond:
                requireOperands(3);
                out << "\tbne x" << reg(0) << ", x0, " << label(1)
                    << "\n\tj " << label(2) << '\n';
                break;
            case Op::Call:{
                const auto *symbol = std::get_if<SymbolRef>(&operands.at(0));
                if(!symbol || symbol->name.empty()) throw std::logic_error("expected a direct call symbol");
                for(std::size_t i = 1; i < operands.size(); ++i){
                    registerId(operands[i]);
                }
                out << "\tcall " << symbol->name << '\n';
                break;
            }
            case Op::Ret:
                requireOperands(0);
                out << "\tret\n";
                break;
            default:
                throw std::logic_error("unsupported machine opcode");
        }
    }

public:
    void print(const MachineModule &module, std::ostream &out) const{
        out << "\t.text\n";
        for(std::size_t index = 0; index < module.functions.size(); ++index){
            const auto &function = *module.functions[index];
            BlockLabels labels;
            labels.reserve(function.blocks.size());
            for(std::size_t blockIndex = 0; blockIndex < function.blocks.size(); ++blockIndex){
                labels.emplace(function.blocks[blockIndex].get(),
                    ".LBB" + std::to_string(index) + "_" + std::to_string(blockIndex));
            }

            if(!function.isInternal) out << "\t.globl " << function.name << '\n';
            out << function.name << ":\n";
            for(const auto &block : function.blocks){
                out << labels.at(block.get()) << ":\n";
                for(const auto &instruction : block->instructions){
                    printInstruction(instruction, labels, out);
                }
            }
        }
    }
};
