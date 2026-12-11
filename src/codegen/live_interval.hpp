#pragma once

#include "machine_liveness.hpp"

#include <algorithm>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

struct LiveInterval{
    std::size_t start;
    std::size_t end; // 包含此位置。
    bool crossesCall = false;
    std::bitset<32> callClobbers = {};
};

// 按 vreg ID 索引。未出现在 MIR 中的 vreg 没有区间。
inline std::vector<std::optional<LiveInterval>> buildLiveIntervals(const MachineFunction &function,
    const std::vector<MachineCFGBlock> &cfg, const std::vector<MachineBlockLiveness> &liveness){
    using Role = RegisterRole;
    std::vector<std::optional<LiveInterval>> intervals(function.nextVirtualReg);
    const auto includePosition = [&](std::uint32_t id, std::size_t position) -> LiveInterval &{
        auto &interval = intervals[id];
        if(!interval) return interval.emplace(LiveInterval{position, position});
        interval->start = std::min(interval->start, position);
        interval->end = std::max(interval->end, position);
        return *interval;
    };

    std::size_t blockStart = 0;
    for(std::size_t index = 0; index < cfg.size(); ++index){
        const auto &instructions = cfg[index].block->instructions;
        // 每条指令占两个位置，偶数位置读取 Use，紧接的奇数位置写入 Def。
        const auto blockEnd = blockStart + 2 * instructions.size();
        for(const auto id : liveness[index].liveIn) includePosition(id, blockStart);
        auto live = liveness[index].liveOut;
        for(const auto id : live) includePosition(id, blockEnd - 1);

        auto usePosition = blockEnd;
        for(auto instruction = instructions.rbegin(); instruction != instructions.rend(); ++instruction){
            usePosition -= 2;
            const auto defPosition = usePosition + 1;
            // 倒扫时先移除定义，再加入读取。无后续读取的定义也会占用写入位置。
            for(const auto &operand : instruction->operands){
                const auto *reg = std::get_if<VirtualReg>(&operand);
                if(reg && reg->role == Role::Def){
                    includePosition(reg->id, defPosition);
                    live.erase(reg->id);
                }
            }

            // 此刻 live 中的值需要跨过调用，实参读取和返回值写入位于 Call 两侧。
            if(instruction->opcode == MachineOpcode::Call){
                std::bitset<32> clobbers;
                for(const auto &operand : instruction->operands){
                    const auto *reg = std::get_if<PhysicalReg>(&operand);
                    if(reg && reg->role == Role::Def) clobbers.set(reg->id);
                }
                for(const auto id : live){
                    auto &interval = includePosition(id, defPosition);
                    interval.crossesCall = true;
                    interval.callClobbers |= clobbers;
                }
            }

            for(const auto &operand : instruction->operands){
                const auto *reg = std::get_if<VirtualReg>(&operand);
                if(reg && reg->role == Role::Use){
                    includePosition(reg->id, usePosition);
                    live.insert(reg->id);
                }
            }
        }
        blockStart = blockEnd;
    }
    return intervals;
}
