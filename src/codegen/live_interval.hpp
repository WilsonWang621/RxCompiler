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
    std::bitset<32> fixedRegisters = {}; // 形参、实参和返回值占用的物理寄存器。
    std::size_t accesses = 0;
    std::size_t definitions = 0;
    const MachineInstruction *rematerialize = nullptr; // 指向改写前的唯一可重算定义。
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

        // 调用约定把形参读取、实参准备、结果搬运分别放在单个块内。
        // 倒扫时同步跟踪尚未读取的参数寄存器，避免传参时提前覆盖。
        std::bitset<32> fixed;
        auto usePosition = blockEnd;
        for(auto instruction = instructions.rbegin(); instruction != instructions.rend(); ++instruction){
            usePosition -= 2;
            const auto defPosition = usePosition + 1;
            std::bitset<32> clobbers;
            for(const auto &operand : instruction->operands){
                const auto *reg = std::get_if<PhysicalReg>(&operand);
                if(reg && reg->role == Role::Def) clobbers.set(reg->id);
            }

            // 写虚拟寄存器时须避开仍要使用的物理值，包括还没取出的入口形参。
            for(const auto &operand : instruction->operands){
                const auto *reg = std::get_if<VirtualReg>(&operand);
                if(reg && reg->role == Role::Def){
                    auto &interval = includePosition(reg->id, defPosition);
                    interval.fixedRegisters |= fixed | clobbers;
                    ++interval.accesses;
                    // φ 降低后同一 vreg 可能有多个定义，不能任取一个来重算。
                    const auto op = instruction->opcode;
                    ++interval.definitions;
                    const bool canRepeat = op == MachineOpcode::FrameAddr || op == MachineOpcode::Li;
                    interval.rematerialize = interval.definitions == 1 && canRepeat ? &*instruction : nullptr;
                    live.erase(reg->id);
                }
            }

            // 跨过实参写入或 Call 的虚拟值不能分配到被破坏的寄存器。
            if(clobbers.any()){
                for(const auto id : live){
                    auto &interval = *intervals[id];
                    if(instruction->opcode == MachineOpcode::Call){
                        interval.crossesCall = true;
                        interval.callClobbers |= clobbers;
                    }
                    else interval.fixedRegisters |= clobbers;
                }
                fixed &= ~clobbers;
            }
            for(const auto &operand : instruction->operands){
                if(const auto *reg = std::get_if<VirtualReg>(&operand); reg && reg->role == Role::Use){
                    ++includePosition(reg->id, usePosition).accesses;
                    live.insert(reg->id);
                }
                if(const auto *reg = std::get_if<PhysicalReg>(&operand); reg && reg->role == Role::Use){
                    fixed.set(reg->id);
                }
            }
        }
        blockStart = blockEnd;
    }
    return intervals;
}
