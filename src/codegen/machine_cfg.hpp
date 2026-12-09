#pragma once

#include "machine_ir.hpp"

#include <algorithm>
#include <cstddef>
#include <stdexcept>
#include <unordered_map>
#include <vector>

struct MachineCFGBlock{
    // 基本块由 MachineFunction 持有，前驱和后继存的是它们在 cfg 中的下标。
    MachineBasicBlock *block;
    std::vector<std::size_t> successors;
    std::vector<std::size_t> predecessors;
};

inline std::vector<MachineCFGBlock> buildMachineCFG(MachineFunction &function){
    using Op = MachineOpcode;
    std::unordered_map<const MachineBasicBlock *, std::size_t> blockIndices;
    std::vector<MachineCFGBlock> cfg;
    blockIndices.reserve(function.blocks.size());
    cfg.reserve(function.blocks.size());
    // 先给所有块编号，连边时就能查到任何跳转目标的下标。
    for(const auto &block : function.blocks){
        blockIndices.emplace(block.get(), cfg.size());
        cfg.push_back({block.get(), {}, {}});
    }

    // 此时后继由块尾的显式终结指令决定，块的排列顺序用于编号。
    for(std::size_t index = 0; index < cfg.size(); ++index){
        auto &node = cfg[index];
        const auto &block = *node.block;
        if(block.instructions.empty()){
            throw std::logic_error(function.name + " / " + block.name + ": empty machine block");
        }

        const auto &terminator = block.instructions.back();
        const auto addSuccessor = [&](std::size_t operandIndex){
            const auto *target = std::get_if<BlockRef>(&terminator.operands.at(operandIndex));
            const auto entry = target ? blockIndices.find(target->block) : blockIndices.end();
            if(entry == blockIndices.end()){
                throw std::logic_error(codegenInstructionContext(function.name, block.name,
                    static_cast<int>(terminator.opcode)) + "invalid machine branch target");
            }
            const auto successor = entry->second;
            // 真、假分支可指向同一块。每条边只登记一次，并同时写入两端。
            if(std::find(node.successors.begin(), node.successors.end(), successor) == node.successors.end()){
                node.successors.push_back(successor);
                cfg[successor].predecessors.push_back(index);
            }
        };

        // Jump 的操作数是 [目标]，BrCond 的操作数是 [条件, 真目标, 假目标]。
        switch(terminator.opcode){
            case Op::Jump:
                addSuccessor(0);
                break;
            case Op::BrCond:
                addSuccessor(1);
                addSuccessor(2);
                break;
            case Op::Ret:
                break;
            default:
                throw std::logic_error(codegenInstructionContext(function.name, block.name,
                    static_cast<int>(terminator.opcode)) + "expected a machine terminator");
        }
    }
    return cfg;
}
