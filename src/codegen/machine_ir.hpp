#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <variant>

struct MachineBasicBlock;

enum class MachineOpcode{
    Li, Add, Sub, Mul, Div, Slt, Jump, BrCond, Ret, Lw, Sw, Addi, Copy, FrameAddr, Call,
    Divu, Rem, Remu, And, Or, Xor, Sll, Srl, Sra, Sltu, Sltiu, Xori, Lbu, Sb,
    BranchNonzero, FarBranch, LongBranch, LongJump
};

// t3 保留给寄存器分配后的栈地址和跳转展开。
inline constexpr std::uint8_t codegenScratchRegister = 28;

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

    std::int64_t signedValue() const{
        constexpr std::int64_t signBit = std::int64_t{1} << 31;
        const auto value = static_cast<std::int64_t>(bits);
        return value < signBit ? value : value - 2 * signBit;
    }

    bool fitsSigned12() const{
        const auto value = signedValue();
        return value >= -2048 && value <= 2047;
    }
};

struct BlockRef{  // 指向 跳到当前函数里的哪个基本块
    const MachineBasicBlock *block;
};

struct FrameIndex{  //访问当前栈帧里的哪个栈对象
    std::uint32_t id;
};

struct IncomingStackArg{
    std::size_t index; // 调用者传入的栈参数，从第 9 个参数开始编号为 0。
};

struct OutgoingStackArg{
    std::size_t index; // 传给被调用者的栈参数，从第 9 个参数开始编号为 0。
};

struct SymbolRef{  //MIR 中通过名字引用汇编符号的操作数 eg.保存call的目标函数名
    std::string name;
};

using MachineOperand = std::variant<VirtualReg, PhysicalReg, Immediate, BlockRef, FrameIndex, SymbolRef,
                                    IncomingStackArg, OutgoingStackArg>;

struct MachineStackObj{
    std::uint64_t size; //这块空间占多少字节
    std::uint32_t alignment; //块空间起始地址必须满足的对齐要求
};

struct MachineInstruction{
    MachineOpcode opcode;
    // Call: SymbolRef, 可选标量结果 vreg Def, 按序排列的 vreg Use。
    // 聚合返回区地址是第一个 vreg Use。
    // 调用约定降低后，符号后的操作数记录物理实参寄存器和调用破坏。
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

    // 按调用顺序保存 vreg 编号，聚合返回区地址在最前。
    // 由 CallingConvention 建立入口定义。
    std::vector<std::uint32_t> parameterRegs;
    std::vector<MachineStackObj> stackObjects;
    std::uint32_t nextVirtualReg = 0;
    std::size_t maxOutgoingStackArgs = 0; // 本函数各调用点所需栈实参槽数的最大值。

    std::uint32_t createVirtualReg(){
        return nextVirtualReg++;
    }
};

struct MachineModule{
    std::vector<std::unique_ptr<MachineFunction>> functions;
};

inline std::string codegenInstructionContext(const std::string &function, const std::string &block,
                                             int opcode){
    return function + " / " + block + " / opcode " + std::to_string(opcode) + ": ";
}
