#pragma once

#include "machine_cfg.hpp"

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <unordered_set>
#include <utility>
#include <vector>

using LiveRegisters = std::unordered_set<std::uint32_t>;

struct MachineBlockLiveness{
    LiveRegisters liveIn;
    LiveRegisters liveOut;
};

inline std::vector<MachineBlockLiveness> analyzeMachineLiveness(const MachineFunction &function,
                                                               const std::vector<MachineCFGBlock> &cfg){
    using Role = RegisterRole;
    std::vector<LiveRegisters> uses(cfg.size());
    std::vector<LiveRegisters> defs(cfg.size());
    for(std::size_t index = 0; index < cfg.size(); ++index){
        for(const auto &instruction : cfg[index].block->instructions){
            // 块的 use 只收集本块首次定义前的读取。同一指令先读源，再写目的。
            for(const auto &operand : instruction.operands){
                const auto *reg = std::get_if<VirtualReg>(&operand);
                if(!reg) continue;
                if(reg->id >= function.nextVirtualReg){
                    throw std::logic_error("invalid virtual register id");
                }
                if(reg->role == Role::Use && defs[index].count(reg->id) == 0){
                    uses[index].insert(reg->id);
                }
            }
            for(const auto &operand : instruction.operands){
                const auto *reg = std::get_if<VirtualReg>(&operand);
                if(reg && reg->role == Role::Def) defs[index].insert(reg->id);
            }
        }
    }

    std::vector<MachineBlockLiveness> liveness(cfg.size());
    bool changed;
    do{
        changed = false;
        for(std::size_t remaining = cfg.size(); remaining > 0; --remaining){
            const auto index = remaining - 1;
            LiveRegisters liveOut;
            for(const auto successor : cfg[index].successors){
                const auto &successorLiveIn = liveness[successor].liveIn;
                liveOut.insert(successorLiveIn.begin(), successorLiveIn.end());
            }

            auto liveIn = uses[index];
            for(const auto id : liveOut){
                if(defs[index].count(id) == 0) liveIn.insert(id);
            }

            auto &block = liveness[index];
            if(liveIn != block.liveIn || liveOut != block.liveOut){
                changed = true;
                block = {std::move(liveIn), std::move(liveOut)};
            }
        }
    } while(changed);
    return liveness;
}
