#pragma once

#include "../ir/ir.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <vector>

class IRControlFlow{
public:
    static constexpr auto noBlock = std::numeric_limits<std::size_t>::max();

    struct Node{
        std::vector<std::size_t> predecessors;
        std::vector<std::size_t> successors;
        std::vector<std::size_t> dominanceFrontier;
        std::size_t immediateDominator = noBlock;
    };

    std::vector<Node> nodes;
    std::vector<std::size_t> reversePostorder;

    explicit IRControlFlow(const IRFunction &function) : nodes(function.blocks.size()){
        std::unordered_map<const IRBasicBlock *, std::size_t> indices;
        for(std::size_t block = 0; block < nodes.size(); ++block){
            indices.emplace(function.blocks[block].get(), block);
        }
        for(std::size_t block = 0; block < nodes.size(); ++block){
            const auto &instructions = function.blocks[block]->instructions;
            if(instructions.empty()) throw std::logic_error("IR block has no terminator");
            const auto &terminator = instructions.back();
            if(terminator.opcode != IROpcode::Br) continue;
            for(const auto *destination : terminator.destination){
                const auto successor = indices.at(destination);
                // 保留平行边。LLVM 的 phi 要为每条前驱边提供输入。
                nodes[block].successors.push_back(successor);
                nodes[successor].predecessors.push_back(block);
            }
        }
        if(nodes.empty()) return;
        findReversePostorder();
        findDominators();
        findFrontiers();
    }

    bool reachable(std::size_t block) const{
        return nodes[block].immediateDominator != noBlock;
    }

private:
    void findReversePostorder(){
        std::vector<bool> visited(nodes.size());
        std::vector<std::size_t> nextSuccessor(nodes.size());
        std::vector<std::size_t> stack{0};
        visited[0] = true;
        while(!stack.empty()){
            const auto block = stack.back();
            auto &next = nextSuccessor[block];
            if(next == nodes[block].successors.size()){
                reversePostorder.push_back(block);
                stack.pop_back();
                continue;
            }
            const auto successor = nodes[block].successors[next++];
            if(!visited[successor]){
                visited[successor] = true;
                stack.push_back(successor);
            }
        }
        std::reverse(reversePostorder.begin(), reversePostorder.end());
    }

    void findDominators(){
        std::vector<std::size_t> order(nodes.size());
        for(std::size_t index = 0; index < reversePostorder.size(); ++index){
            order[reversePostorder[index]] = index;
        }
        const auto intersect = [&](std::size_t lhs, std::size_t rhs){
            while(lhs != rhs){
                while(order[lhs] > order[rhs]) lhs = nodes[lhs].immediateDominator;
                while(order[rhs] > order[lhs]) rhs = nodes[rhs].immediateDominator;
            }
            return lhs;
        };

        nodes[0].immediateDominator = 0;
        bool changed;
        do{
            changed = false;
            for(std::size_t index = 1; index < reversePostorder.size(); ++index){
                auto &node = nodes[reversePostorder[index]];
                auto dominator = noBlock;
                for(const auto predecessor : node.predecessors){
                    if(reachable(predecessor)){
                        dominator = dominator == noBlock ? predecessor : intersect(dominator, predecessor);
                    }
                }
                if(dominator != node.immediateDominator){
                    node.immediateDominator = dominator;
                    changed = true;
                }
            }
        } while(changed);
    }

    void findFrontiers(){
        for(const auto block : reversePostorder){
            const auto &node = nodes[block];
            if(node.predecessors.size() < 2) continue;
            for(auto predecessor : node.predecessors){
                if(!reachable(predecessor)) continue;
                while(predecessor != node.immediateDominator){
                    auto &frontier = nodes[predecessor].dominanceFrontier;
                    if(frontier.empty() || frontier.back() != block) frontier.push_back(block);
                    predecessor = nodes[predecessor].immediateDominator;
                }
            }
        }
    }
};
