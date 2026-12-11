#pragma once

#include "ir_cfg.hpp"

#include <map>
#include <unordered_map>
#include <unordered_set>
#include <utility>

class Mem2Reg{
private:
    using Op = IROpcode;
    using Replacements = std::unordered_map<std::string, IRValue>;
    using BlockPhis = std::vector<std::vector<IRInstruction>>;

    struct Access{
        std::size_t block;
        const IRInstruction *instruction;
    };

    struct Slot{
        IRType type;
        bool promotable = true;
        std::vector<Access> accesses = {};
    };

    struct BlockState{
        std::size_t firstAccess = IRControlFlow::noBlock;
        bool defines = false;
        bool liveIn = false;
        std::optional<IRValue> phi;
        std::optional<IRValue> liveOut;
    };

    static bool isDirectAccess(const IRInstruction &instruction, std::size_t operand, IRType type){
        if(instruction.operands[operand].type != IRType::Ptr) return false;
        if(instruction.opcode == Op::Load && operand == 0){
            return instruction.result && instruction.result->type == type;
        }
        return instruction.opcode == Op::Store && operand == 1 && instruction.operands[0].type == type;
    }

    static std::map<std::string, Slot> collectSlots(const IRFunction &function, const IRControlFlow &cfg,
                                                    std::unordered_set<std::string> &names){
        std::map<std::string, Slot> slots;
        for(const auto &instruction : function.blocks.front()->instructions){
            if(instruction.opcode != Op::Alloca) continue;
            const auto type = instruction.allocatedType;
            if(type == IRType::I32 || type == IRType::I1 || type == IRType::Ptr){
                slots.emplace(instruction.result.value().name, Slot{type});
            }
        }
        for(const auto &parameter : function.parameters) names.insert(parameter.name);
        for(std::size_t block = 0; block < function.blocks.size(); ++block){
            names.insert(function.blocks[block]->name);
            for(const auto &instruction : function.blocks[block]->instructions){
                if(instruction.result) names.insert(instruction.result->name);
                for(std::size_t operand = 0; operand < instruction.operands.size(); ++operand){
                    const auto entry = slots.find(instruction.operands[operand].name);
                    if(entry == slots.end() || !entry->second.promotable) continue;
                    auto &slot = entry->second;
                    if(cfg.reachable(block) && isDirectAccess(instruction, operand, slot.type)){
                        slot.accesses.push_back({block, &instruction});
                    }
                    else{
                        slot.promotable = false;
                    }
                }
            }
        }
        return slots;
    }

    static bool findLiveIn(const IRControlFlow &cfg, std::vector<BlockState> &states,
                          std::vector<std::size_t> work){
        // 从本块首次写入前的 load 逆推。活跃值若来自入口，说明有路径尚未写入。
        for(std::size_t index = 0; index < work.size(); ++index){
            const auto block = work[index];
            if(block == 0 || !cfg.reachable(block)) return false;
            for(const auto predecessor : cfg.nodes[block].predecessors){
                auto &state = states[predecessor];
                if(!state.defines && !state.liveIn){
                    state.liveIn = true;
                    work.push_back(predecessor);
                }
            }
        }
        return true;
    }

    static bool promote(const IRFunction &function, const IRControlFlow &cfg, const Slot &slot,
                        BlockPhis &phis, Replacements &replacements, std::unordered_set<std::string> &names,
                        std::size_t &nextPhi){
        std::vector<BlockState> states(cfg.nodes.size());
        std::vector<std::size_t> definitions;
        std::vector<std::size_t> liveIn;
        for(std::size_t index = 0; index < slot.accesses.size(); ++index){
            const auto &access = slot.accesses[index];
            auto &state = states[access.block];
            if(state.firstAccess == IRControlFlow::noBlock) state.firstAccess = index;
            if(access.instruction->opcode == Op::Store){
                if(!state.defines) definitions.push_back(access.block);
                state.defines = true;
            }
            else if(!state.defines && !state.liveIn){
                state.liveIn = true;
                liveIn.push_back(access.block);
            }
        }
        if(!findLiveIn(cfg, states, std::move(liveIn))) return false;

        std::vector<std::size_t> phiBlocks;
        // 迭代求支配边界，只在合流处仍需要槽中旧值时插入 phi。
        for(std::size_t index = 0; index < definitions.size(); ++index){
            for(const auto block : cfg.nodes[definitions[index]].dominanceFrontier){
                auto &state = states[block];
                if(!state.liveIn || state.phi) continue;
                std::string name;
                do{
                    name = "mem2reg." + std::to_string(nextPhi++);
                } while(!names.insert(name).second);
                state.phi = IRValue{slot.type, std::move(name)};
                phiBlocks.push_back(block);
                if(!state.defines) definitions.push_back(block);
            }
        }

        // 直接支配块在逆后序中已处理。回边的 phi 输入留到全部块处理后再填。
        for(const auto block : cfg.reversePostorder){
            auto &state = states[block];
            state.liveOut = state.phi;
            if(!state.liveOut && block != 0){
                state.liveOut = states[cfg.nodes[block].immediateDominator].liveOut;
            }
            for(auto index = state.firstAccess; index < slot.accesses.size() && slot.accesses[index].block == block; ++index){
                const auto &instruction = *slot.accesses[index].instruction;
                if(instruction.opcode == Op::Store) state.liveOut = instruction.operands[0];
                else replacements.emplace(instruction.result.value().name, state.liveOut.value());
            }
        }
        for(const auto block : phiBlocks){
            IRInstruction instruction{Op::Phi, states[block].phi, {}, {}};
            for(const auto predecessor : cfg.nodes[block].predecessors){
                instruction.phiPredecessors.push_back(function.blocks[predecessor].get());
                instruction.operands.push_back(states[predecessor].liveOut.value());
            }
            phis[block].push_back(std::move(instruction));
        }
        return true;
    }

    static void replaceValue(IRValue &operand, Replacements &replacements){
        // 一个槽的 store 可能写入另一个已提升槽的 load。沿替换链找到原始定义。
        auto entry = replacements.find(operand.name);
        if(entry == replacements.end()) return;
        const auto *value = &entry->second;
        for(auto next = replacements.find(value->name); next != replacements.end(); next = replacements.find(value->name)){
            value = &next->second;
        }
        operand = *value;
        while(entry != replacements.end()){
            const auto next = replacements.find(entry->second.name);
            entry->second = operand;
            entry = next;
        }
    }

public:
    void run(IRFunction &function) const{
        if(function.blocks.empty()) return;
        const IRControlFlow cfg(function);
        std::unordered_set<std::string> names;
        const auto slots = collectSlots(function, cfg, names);
        std::unordered_set<std::string> promoted;
        Replacements replacements;
        BlockPhis phis(function.blocks.size());
        std::size_t nextPhi = 0;
        for(const auto &[name, slot] : slots){
            if(slot.promotable && promote(function, cfg, slot, phis, replacements, names, nextPhi)){
                promoted.insert(name);
            }
        }
        if(promoted.empty()) return;

        for(std::size_t block = 0; block < function.blocks.size(); ++block){
            auto &instructions = function.blocks[block]->instructions;
            auto &rewritten = phis[block];
            rewritten.reserve(rewritten.size() + instructions.size());
            for(auto &instruction : instructions){
                if(instruction.opcode == Op::Alloca && promoted.count(instruction.result.value().name)) continue;
                if(instruction.opcode == Op::Store && promoted.count(instruction.operands[1].name)) continue;
                if(instruction.opcode == Op::Load && replacements.count(instruction.result.value().name)) continue;
                rewritten.push_back(std::move(instruction));
            }
            for(auto &instruction : rewritten){
                for(auto &operand : instruction.operands) replaceValue(operand, replacements);
            }
            instructions = std::move(rewritten);
        }
    }
};
