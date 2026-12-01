#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <variant>

struct MachineBasicBlock;

enum class MachineOpcode{
    Li, Add, Sub, Mul, Div, Slt, Jump, BrCond, Ret, Lw, Sw, Addi, Copy
};

enum class RegisterRole{Def, Use};
struct VirtualReg{
    std::uint32_t id;
    RegisterRole role;
};

struct PhysicalReg{
    std::uint8_t id;
    RegisterRole role;
};

struct Immediate{
    std::uint32_t bits; // RV32 的原始位模式。
};

struct BlockRef{
    const MachineBasicBlock *block;
};

struct FrameIndex{
    std::uint32_t id;
};

struct SymbolRef{
    std::string name;
};

using MachineOperand = std::variant<VirtualReg, PhysicalReg, Immediate, BlockRef, FrameIndex, SymbolRef>;

struct MachineStackObj{
    std::uint64_t size; //这块空间占多少字节
    std::uint32_t alignment; //块空间起始地址必须满足的对齐要求
};

struct MachineInstruction{
    // 后续增加 RV32IM 操作码、寄存器、立即数、符号和栈对象等操作数。
    MachineOpcode opcode;
    std::vector<MachineOperand> operands;
};

struct MachineBasicBlock{
    std::string name;
    std::vector<MachineInstruction> instructions;
};

struct MachineFunction{
    std::string name;
    bool isInternal = false;
    std::vector<std::unique_ptr<MachineBasicBlock>> blocks;

    // 按形参顺序保存 vreg 编号，由 CallingConvention 建立入口定义。
    std::vector<std::uint32_t> parameterRegs;
    std::vector<MachineStackObj> stackObjects;
    std::uint32_t nextVirtualReg = 0;

    std::uint32_t createVirtualReg(){
        return nextVirtualReg++;
    }
};

struct MachineModule{
    std::vector<std::unique_ptr<MachineFunction>> functions;
};
