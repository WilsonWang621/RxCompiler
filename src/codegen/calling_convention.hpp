#pragma once

#include "machine_ir.hpp"

#include <algorithm>
#include <array>
#include <utility>

inline constexpr std::array<std::uint8_t, 12> calleeSavedRegisters{8, 9, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27};

class CallingConvention{ // 安排参数和返回值位置，记录调用破坏和保存的寄存器。
private:
    using Op = MachineOpcode;
    using Role = RegisterRole;
    static constexpr std::uint8_t firstArgReg = 10; // a0
    static constexpr std::size_t argRegCount = 8;

    //负责调用者一侧的转换。它接收选择器生成的一条 Call，把它展开成 调用前传参 → 执行调用 → 调用后取结果
    static void lowerCall(const MachineInstruction &instruction, std::vector<MachineInstruction> &lowered,
                          std::size_t &maxOutgoingStackArgs){
        //1. 从操作数中找出目标、结果和实参
        const auto &operands = instruction.operands;
        const auto &callee = std::get<SymbolRef>(operands.at(0));
        std::size_t firstArg = 1;
        const VirtualReg *result = nullptr;
        if(operands.size() > firstArg){
            const auto &reg = std::get<VirtualReg>(operands[firstArg]);
            if(reg.role == Role::Def){
                result = &reg;
                ++firstArg;
            }
        }
        const auto argCount = operands.size() - firstArg;
        if(argCount > argRegCount){
            maxOutgoingStackArgs = std::max(maxOutgoingStackArgs, argCount - argRegCount);
        }
        //2. 前八个实参写入 a0–a7，剩余实参写入出参区。
        MachineInstruction call{Op::Call, {callee}};
        for(std::size_t i = 0; i < argCount; ++i){
            const auto &argument = operands[firstArg + i];
            if(i < argRegCount){
                const auto argReg = static_cast<std::uint8_t>(firstArgReg + i);
                lowered.push_back({Op::Copy, {PhysicalReg{argReg, Role::Def}, argument}});
                call.operands.emplace_back(PhysicalReg{argReg, Role::Use});
            }
            else{
                lowered.push_back({Op::Sw, {argument, OutgoingStackArg{i - argRegCount}}});
            }
        }
        //3. 写入调用破坏，再追加 Call
        // ra, t0–t2, a0–a7, t3–t6。
        constexpr std::uint8_t clobbered[] = {1, 5, 6, 7, 10, 11, 12, 13, 14, 15, 16, 17, 28, 29, 30, 31};
        for(const auto reg : clobbered){
            call.operands.emplace_back(PhysicalReg{reg, Role::Def});
        }
        lowered.push_back(std::move(call));
        //4. 有结果时，从 a0 取回
        if(result){
            lowered.push_back({Op::Copy, {*result, PhysicalReg{firstArgReg, Role::Use}}});
        }
    }

public:
    void lower(MachineFunction &function) const{//遍历整个函数并处理被调用者一侧的入口形参和返回值
        for(auto &block : function.blocks){
            auto &instructions = block->instructions;
            std::vector<MachineInstruction> lowered;
            lowered.reserve(instructions.size());
            for(auto &instruction : instructions){
                if(instruction.opcode == Op::Call){
                    lowerCall(instruction, lowered, function.maxOutgoingStackArgs);
                    continue;
                }
                if(instruction.opcode == Op::Ret && !instruction.operands.empty()){
                    lowered.push_back({Op::Copy, {PhysicalReg{firstArgReg, Role::Def}, instruction.operands.front()}});
                    instruction.operands.clear();
                }
                lowered.push_back(std::move(instruction));
            }
            instructions = std::move(lowered);
        }

        if(function.parameterRegs.empty()) return;

        //给有形参的函数补一个入口块
        auto entry = std::make_unique<MachineBasicBlock>();
        entry->name = "arguments";
        for(std::size_t i = 0; i < function.parameterRegs.size(); ++i){
            const VirtualReg parameter{function.parameterRegs[i], Role::Def};
            if(i < argRegCount){
                const auto argReg = static_cast<std::uint8_t>(firstArgReg + i);
                entry->instructions.push_back({Op::Copy, {parameter, PhysicalReg{argReg, Role::Use}}});
            }
            else{
                entry->instructions.push_back({Op::Lw, {parameter, IncomingStackArg{i - argRegCount}}});
            }
        }
        entry->instructions.push_back({Op::Jump, {BlockRef{function.blocks.front().get()}}});
        function.blocks.insert(function.blocks.begin(), std::move(entry)); //插到块列表的最前面
    }
};
