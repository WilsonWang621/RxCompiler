#pragma once

#include "ir_cfg.hpp"

#include <cstddef>
#include <unordered_map>
#include <unordered_set>
#include <utility>

class LICM{
private:
    using Op = IROpcode;
    using Fields = std::unordered_map<std::string, IRType>;

    // 即使循环体一次也不执行，提前求值也必须安全。
    static bool canSpeculate(const IRInstruction &instruction, const Fields &fields){
        switch(instruction.opcode){
            case Op::GetElementPtr: return fields.count(instruction.result->name);
            case Op::Load:{
                const auto entry = fields.find(instruction.operands[0].name);
                return entry != fields.end() && instruction.result->type == entry->second;
            }
            case Op::Add: case Op::Sub: case Op::Mul:
            case Op::And: case Op::Or: case Op::Xor:
            case Op::ICmp: case Op::ZExt:
                return true;
            case Op::Shl: case Op::LShr: case Op::AShr:{
                const auto &amount = instruction.operands[1];
                return instruction.result->type == IRType::I32 && amount.name.empty() && amount.bits < 32;
            }
            case Op::SDiv: case Op::SRem: case Op::UDiv: case Op::URem:{
                const auto &divisor = instruction.operands[1];
                if(divisor.type != IRType::I32 || !divisor.name.empty() || divisor.bits == 0) return false;
                // 有符号除法和取余还需排除 INT_MIN / -1。
                return instruction.opcode == Op::UDiv || instruction.opcode == Op::URem || divisor.bits != UINT32_MAX;
            }
            default: return false;
        }
    }

    // 只对入口块中完整初始化的局部结构体考虑标量字段，不跟踪数组、间接指针或嵌套地址。
    static Fields stableFields(const IRFunction &function, const IRControlFlow &cfg,
                               std::size_t header, const std::vector<bool> &inside){
        std::unordered_map<std::string, const IRStruct *> slots;
        std::unordered_set<std::string> initialized;
        for(const auto &instruction : function.blocks.front()->instructions){
            if(instruction.opcode == Op::Alloca && instruction.allocatedType.structure()){
                slots.emplace(instruction.result->name, instruction.allocatedType.structure());
            }
            if(instruction.opcode == Op::Store){
                const auto &name = instruction.operands[1].name;
                const auto slot = slots.find(name);
                if(slot != slots.end() && instruction.operands[0].type.structure() == slot->second){
                    initialized.insert(name);
                }
            }
        }
        if(initialized.empty()) return {};

        // 只需检查能到达本次循环的块。循环结束后才逃逸的地址不会产生别名。
        std::vector<bool> seen(cfg.nodes.size());
        seen[header] = true;
        std::vector<std::size_t> work{header};
        std::unordered_map<std::string, std::string> owners;
        Fields fields;
        for(std::size_t index = 0; index < work.size(); ++index){
            const auto block = work[index];
            for(const auto predecessor : cfg.nodes[block].predecessors){
                if(seen[predecessor] || !cfg.reachable(predecessor)) continue;
                seen[predecessor] = true;
                work.push_back(predecessor);
            }
            for(const auto &instruction : function.blocks[block]->instructions){
                if(instruction.opcode != Op::GetElementPtr || !instruction.structure) continue;
                const auto &name = instruction.operands[0].name;
                if(!initialized.count(name) || slots.at(name) != instruction.structure) continue;
                const auto &type = instruction.structure->fields.at(instruction.fieldIndex);
                if(type != IRType::I1 && type != IRType::I32 && type != IRType::Ptr) continue;
                owners.emplace(instruction.result->name, name);
                fields.emplace(instruction.result->name, type);
            }
        }
        // 循环内写入、传址、保存指针或其他未分析的使用均淘汰整个对象。
        for(const auto block : work){
            for(const auto &instruction : function.blocks[block]->instructions){
                if(instruction.opcode == Op::Load) continue;
                if(instruction.opcode == Op::GetElementPtr && fields.count(instruction.result->name)) continue;
                for(std::size_t index = 0; index < instruction.operands.size(); ++index){
                    if(instruction.opcode == Op::Store && index == 1 && !inside[block]) continue;
                    const auto &name = instruction.operands[index].name;
                    const auto field = owners.find(name);
                    initialized.erase(field == owners.end() ? name : field->second);
                }
            }
        }
        for(const auto &[name, owner] : owners){
            if(!initialized.count(owner)) fields.erase(name);
        }
        return fields;
    }

    static std::vector<bool> loopBlocks(const IRControlFlow &cfg, std::size_t header, std::size_t preheader){
        // 从所有回边逆向收集自然循环，遇到已标记的循环头停止。
        std::vector<bool> inside(cfg.nodes.size());
        inside[header] = true;
        std::vector<std::size_t> work{header};
        for(std::size_t index = 0; index < work.size(); ++index){
            for(const auto predecessor : cfg.nodes[work[index]].predecessors){
                if(predecessor == preheader || inside[predecessor] || !cfg.reachable(predecessor)) continue;
                inside[predecessor] = true;
                work.push_back(predecessor);
            }
        }
        return inside;
    }

    static void hoist(IRFunction &function, const IRControlFlow &cfg, std::size_t header, std::size_t preheader){
        const auto &instructions = function.blocks[header]->instructions;
        // 用循环头的 phi 数量估计寄存器压力。RV32 分配器可复用 a0–a7 和 t4–t6。
        constexpr std::ptrdiff_t maxHeaderPhis = 11;
        if(std::count_if(instructions.begin(), instructions.end(), [](const IRInstruction &instruction){
            return instruction.opcode == Op::Phi;
        }) > maxHeaderPhis) return;
        const auto inside = loopBlocks(cfg, header, preheader);
        const auto fields = stableFields(function, cfg, header, inside);
        std::unordered_set<std::string> local;
        for(const auto block : cfg.reversePostorder){
            if(!inside[block]) continue;
            for(const auto &instruction : function.blocks[block]->instructions){
                if(instruction.result) local.insert(instruction.result->name);
            }
        }

        // SSA 的非 phi 使用在逆后序中晚于定义，外提后立刻解除后继指令对该值的依赖。
        auto &target = function.blocks[preheader]->instructions;
        const auto invariant = [&](const IRValue &operand){ return !local.count(operand.name); };
        for(const auto block : cfg.reversePostorder){
            if(!inside[block]) continue;
            auto &instructions = function.blocks[block]->instructions;
            auto out = instructions.begin();
            for(auto it = instructions.begin(); it != instructions.end(); ++it){
                if(canSpeculate(*it, fields) && std::all_of(it->operands.begin(), it->operands.end(), invariant)){
                    local.erase(it->result->name);
                    target.insert(target.end() - 1, std::move(*it));
                }
                else{
                    if(out != it) *out = std::move(*it);
                    ++out;
                }
            }
            instructions.erase(out, instructions.end());
        }
    }

public:
    void run(IRFunction &function) const{
        const IRControlFlow cfg(function);
        // 先处理内层，外提到内层前置块的指令仍然可以继续移到外层。
        for(auto it = cfg.reversePostorder.rbegin(); it != cfg.reversePostorder.rend(); ++it){
            const auto header = *it;
            const auto &node = cfg.nodes[header];
            const auto &frontier = node.dominanceFrontier;
            if(header == 0 || std::find(frontier.begin(), frontier.end(), header) == frontier.end()) continue;
            // 只使用已有的、唯一后继为循环头的直接支配块，保持 CFG 和 phi 输入不变。
            const auto preheader = node.immediateDominator;
            const auto &successors = cfg.nodes[preheader].successors;
            if(successors.size() == 1 && successors.front() == header){
                hoist(function, cfg, header, preheader);
            }
        }
    }
};
