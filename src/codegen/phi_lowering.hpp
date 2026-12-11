#pragma once

#include "../ir/ir.hpp"
#include "machine_ir.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <utility>

class PhiLowering{
public:
    using BlockMap = std::unordered_map<const IRBasicBlock *, MachineBasicBlock *>;
    using ValueMap = std::unordered_map<std::string, std::uint32_t>;

private:
    using Op = MachineOpcode;
    using Role = RegisterRole;

    struct Copy{
        std::uint32_t destination;
        std::variant<std::uint32_t, Immediate> source;
    };

    static void emitCopies(std::vector<Copy> &copies, MachineBasicBlock &block, MachineFunction &function){
        while(!copies.empty()){
            std::unordered_set<std::uint32_t> sources;
            for(const auto &copy : copies){
                if(const auto *source = std::get_if<std::uint32_t>(&copy.source)) sources.insert(*source);
            }
            // 只有旧值已无后续用途时，才能覆盖这个目的寄存器。
            const auto ready = std::find_if(copies.begin(), copies.end(), [&](const auto &copy){
                return sources.count(copy.destination) == 0;
            });
            if(ready == copies.end()){
                const auto oldValue = copies.front().destination;
                const auto temporary = function.createVirtualReg();
                block.instructions.push_back({Op::Copy, {VirtualReg{temporary, Role::Def}, VirtualReg{oldValue, Role::Use}}});
                for(auto &copy : copies){
                    auto *source = std::get_if<std::uint32_t>(&copy.source);
                    if(source && *source == oldValue) *source = temporary;
                }
                continue;
            }

            const VirtualReg destination{ready->destination, Role::Def};
            if(const auto *source = std::get_if<std::uint32_t>(&ready->source)){
                block.instructions.push_back({Op::Copy, {destination, VirtualReg{*source, Role::Use}}});
            }
            else{
                block.instructions.push_back({Op::Li, {destination, std::get<Immediate>(ready->source)}});
            }
            copies.erase(ready);
        }
    }

public:
    void lower(const IRFunction &ir, MachineFunction &machine, const BlockMap &blocks, const ValueMap &values) const{
        std::unordered_map<MachineBasicBlock *, std::vector<std::unique_ptr<MachineBasicBlock>>> splitBlocks;
        for(const auto &irBlock : ir.blocks){
            std::unordered_map<const IRBasicBlock *, std::vector<Copy>> edgeCopies;
            for(const auto &phi : irBlock->instructions){
                if(phi.opcode != IROpcode::Phi) break;
                const auto destination = values.at(phi.result.value().name);
                std::unordered_set<const IRBasicBlock *> seen;
                for(std::size_t index = 0; index < phi.operands.size(); ++index){
                    const auto *predecessor = phi.phiPredecessors.at(index);
                    if(!seen.insert(predecessor).second) continue;
                    const auto &incoming = phi.operands[index];
                    if(incoming.name.empty()){
                        edgeCopies[predecessor].push_back({destination, Immediate{incoming.bits}});
                    }
                    else{
                        const auto source = values.at(incoming.name);
                        if(source != destination) edgeCopies[predecessor].push_back({destination, source});
                    }
                }
            }
            if(edgeCopies.empty()) continue;

            const auto *target = blocks.at(irBlock.get());
            // 以 IR 中的前驱顺序生成边块。平行边共享同一组拷贝。
            for(const auto *predecessor : irBlock->instructions.front().phiPredecessors){
                auto entry = edgeCopies.find(predecessor);
                if(entry == edgeCopies.end()) continue;
                auto *source = blocks.at(predecessor);
                auto &terminator = source->instructions.back();
                const bool conditional = terminator.opcode == Op::BrCond;
                if(!conditional || std::get<BlockRef>(terminator.operands[1]).block ==
                                   std::get<BlockRef>(terminator.operands[2]).block){
                    auto branch = std::move(terminator);
                    source->instructions.pop_back();
                    emitCopies(entry->second, *source, machine);
                    source->instructions.push_back(std::move(branch));
                }
                else{
                    auto edge = std::make_unique<MachineBasicBlock>();
                    edge->name = source->name + ".to." + target->name;
                    for(std::size_t index = 1; index < terminator.operands.size(); ++index){
                        auto &branch = std::get<BlockRef>(terminator.operands[index]);
                        if(branch.block == target) branch.block = edge.get();
                    }
                    emitCopies(entry->second, *edge, machine);
                    edge->instructions.push_back({Op::Jump, {BlockRef{target}}});
                    splitBlocks[source].push_back(std::move(edge));
                }
                edgeCopies.erase(entry);
            }
        }
        if(splitBlocks.empty()) return;

        std::vector<std::unique_ptr<MachineBasicBlock>> ordered;
        for(auto &block : machine.blocks){
            const auto entry = splitBlocks.find(block.get());
            ordered.push_back(std::move(block));
            if(entry == splitBlocks.end()) continue;
            for(auto &edge : entry->second) ordered.push_back(std::move(edge));
        }
        machine.blocks = std::move(ordered);
    }
};
