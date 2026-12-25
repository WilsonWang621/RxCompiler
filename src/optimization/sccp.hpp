#pragma once

#include "../ir/ir.hpp"

#include <algorithm>
#include <deque>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

class SCCP{
private:
    using Op = IROpcode;
    using Block = const IRBasicBlock *;

    // Unknown 尚未见到可执行的定义。不同常量合流后只会变成 Varying。
    enum Kind{Unknown, Constant, Varying};
    struct Value{
        Kind kind = Unknown;
        std::uint32_t bits = 0;

        bool merge(Value other){
            if(kind == Varying || other.kind == Unknown) return false;
            if(kind == Constant && other.kind == Constant && bits == other.bits) return false;
            *this = kind == Unknown ? other : Value{Varying};
            return true;
        }
    };

    struct Use{
        Block block;
        const IRInstruction *instruction;
    };

    std::unordered_map<std::string, Value> values;
    std::unordered_map<std::string, std::vector<Use>> users;
    std::unordered_map<Block, std::unordered_set<Block>> incoming;
    std::deque<Use> work;

    Value value(const IRValue &operand) const{
        if(operand.name.empty()) return {Constant, operand.bits};
        return values.at(operand.name);
    }

    static bool compare(const IRInstruction &instruction, std::uint32_t lhs, std::uint32_t rhs){
        using Pred = IRComparePredicate;
        // 翻转符号位后按无符号数比较，也适用于有符号 i1。
        const auto sign = instruction.operands[0].type == IRType::I1 ? 1u : 0x80000000u;
        switch(instruction.predicate){
            case Pred::Eq: return lhs == rhs;
            case Pred::Ne: return lhs != rhs;
            case Pred::Sgt: return (lhs ^ sign) > (rhs ^ sign);
            case Pred::Sge: return (lhs ^ sign) >= (rhs ^ sign);
            case Pred::Slt: return (lhs ^ sign) < (rhs ^ sign);
            case Pred::Sle: return (lhs ^ sign) <= (rhs ^ sign);
            case Pred::Ugt: return lhs > rhs;
            case Pred::Uge: return lhs >= rhs;
            case Pred::Ult: return lhs < rhs;
            case Pred::Ule: return lhs <= rhs;
        }
        throw std::logic_error("invalid IR comparison predicate");
    }

    static Value fold(const IRInstruction &instruction, std::uint32_t lhs, std::uint32_t rhs){
        // 无符号运算保留低 32 位，除零、带符号除法溢出和越界移位保留原指令。
        switch(instruction.opcode){
            case Op::Add: return {Constant, lhs + rhs};
            case Op::Sub: return {Constant, lhs - rhs};
            case Op::Mul: return {Constant, lhs * rhs};
            case Op::And: return {Constant, lhs & rhs};
            case Op::Or: return {Constant, lhs | rhs};
            case Op::Xor: return {Constant, lhs ^ rhs};
            case Op::ICmp: return {Constant, compare(instruction, lhs, rhs)};
            case Op::UDiv: case Op::URem:
                if(!rhs) return {Varying};
                return {Constant, instruction.opcode == Op::UDiv ? lhs / rhs : lhs % rhs};
            case Op::SDiv: case Op::SRem:{
                if(!rhs || (lhs == 0x80000000u && rhs == 0xffffffffu)) return {Varying};
                const auto a = (lhs ^ 0x80000000u) - 0x80000000LL;
                const auto b = (rhs ^ 0x80000000u) - 0x80000000LL;
                return {Constant, static_cast<std::uint32_t>(instruction.opcode == Op::SDiv ? a / b : a % b)};
            }
            case Op::Shl: case Op::LShr: case Op::AShr:
                if(rhs >= 32) return {Varying};
                if(instruction.opcode == Op::Shl) return {Constant, lhs << rhs};
                if(instruction.opcode == Op::AShr && (lhs >> 31)) return {Constant, ~(~lhs >> rhs)};
                return {Constant, lhs >> rhs};
            default: return {Varying};
        }
    }

    Value evaluate(Block block, const IRInstruction &instruction) const{
        const auto op = instruction.opcode;
        const auto &operands = instruction.operands;
        const auto &type = instruction.result->type;
        if(type != IRType::I32 && type != IRType::I1) return {Varying};
        if(op == Op::Phi){
            Value result;
            const auto &edges = incoming.at(block);
            for(std::size_t index = 0; index < operands.size(); ++index){
                if(edges.count(instruction.phiPredecessors[index])) result.merge(value(operands[index]));
            }
            return result;
        }
        if(op == Op::ZExt) return value(operands[0]);
        if(op == Op::Call || op == Op::Load || operands.size() != 2) return {Varying};
        const auto lhs = value(operands[0]);
        const auto rhs = value(operands[1]);
        if((op == Op::And || op == Op::Mul) &&
           ((lhs.kind == Constant && !lhs.bits) || (rhs.kind == Constant && !rhs.bits))){
            return {Constant, 0};
        }
        if(lhs.kind == Unknown || rhs.kind == Unknown) return {};
        if(lhs.kind == Varying || rhs.kind == Varying) return {Varying};
        return fold(instruction, lhs.bits, rhs.bits);
    }

    void activate(Block from, Block to){
        auto &edges = incoming[to];
        if(!edges.insert(from).second) return;
        // 后续新边只会直接影响 phi，其余指令沿 SSA 使用链更新。
        for(const auto &instruction : to->instructions){
            if(edges.size() > 1 && instruction.opcode != Op::Phi) break;
            if(instruction.result || instruction.opcode == Op::Br) work.push_back({to, &instruction});
        }
    }

    void visit(Block block, const IRInstruction &instruction){
        if(instruction.opcode == Op::Br){
            const auto &targets = instruction.destination;
            if(targets.front() == targets.back()){
                activate(block, targets.front());
                return;
            }
            const auto condition = value(instruction.operands.front());
            if(condition.kind == Unknown) return;
            if(condition.kind == Varying || condition.bits) activate(block, targets[0]);
            if(condition.kind == Varying || !condition.bits) activate(block, targets[1]);
            return;
        }
        const auto &name = instruction.result->name;
        if(!values.at(name).merge(evaluate(block, instruction))) return;
        for(const auto &use : users[name]){
            if(incoming.count(use.block)) work.push_back(use);
        }
    }

    void prunePhi(Block block, IRInstruction &instruction) const{
        auto &sources = instruction.phiPredecessors;
        auto &operands = instruction.operands;
        const auto &edges = incoming.at(block);
        std::unordered_set<Block> seen;
        std::size_t kept = 0;
        for(std::size_t index = 0; index < sources.size(); ++index){
            // 指向同一块的平行边会折叠为单条边，其 phi 输入相同。
            if(!edges.count(sources[index]) || !seen.insert(sources[index]).second) continue;
            if(kept != index){
                sources[kept] = sources[index];
                operands[kept] = std::move(operands[index]);
            }
            ++kept;
        }
        operands.resize(kept);
        sources.resize(kept);
    }

    void rewrite(IRFunction &function) const{
        for(const auto &block : function.blocks){
            if(!incoming.count(block.get())) continue;
            auto &instructions = block->instructions;
            const auto folded = [&](const IRInstruction &instruction){
                return instruction.result && value(*instruction.result).kind == Constant;
            };
            instructions.erase(std::remove_if(instructions.begin(), instructions.end(), folded), instructions.end());
            for(auto &instruction : instructions){
                if(instruction.opcode == Op::Phi) prunePhi(block.get(), instruction);
                auto &operands = instruction.operands;
                for(auto &operand : operands){
                    if(operand.name.empty()) continue;
                    const auto replacement = value(operand);
                    if(replacement.kind == Constant) operand = {operand.type, "", replacement.bits};
                }
                if(instruction.opcode == Op::Br && !operands.empty()){
                    auto &targets = instruction.destination;
                    if(operands.front().name.empty() || targets[0] == targets[1]){
                        targets = {targets[operands.front().bits ? 0 : 1]};
                        operands.clear();
                    }
                }
            }
        }
        auto &blocks = function.blocks;
        blocks.erase(std::remove_if(blocks.begin(), blocks.end(), [&](const auto &block){
            return !incoming.count(block.get());
        }), blocks.end());
    }

public:
    static void run(IRFunction &function){
        if(function.blocks.empty()) return;
        SCCP pass;
        for(const auto &parameter : function.parameters) pass.values[parameter.name] = {Varying};
        for(const auto &block : function.blocks){
            for(const auto &instruction : block->instructions){
                if(instruction.result) pass.values.try_emplace(instruction.result->name);
                else if(instruction.opcode != Op::Br) continue;
                for(const auto &operand : instruction.operands){
                    if(!operand.name.empty()) pass.users[operand.name].push_back({block.get(), &instruction});
                }
            }
        }
        pass.activate(nullptr, function.blocks.front().get());
        while(!pass.work.empty()){
            const auto use = pass.work.front();
            pass.work.pop_front();
            pass.visit(use.block, *use.instruction);
        }
        // 未决条件不能作为不可达的依据。
        for(const auto &[block, edges] : pass.incoming){
            const auto &end = block->instructions.back();
            if(end.opcode == Op::Br && !end.operands.empty() && pass.value(end.operands.front()).kind == Unknown) return;
        }
        pass.rewrite(function);
    }
};
