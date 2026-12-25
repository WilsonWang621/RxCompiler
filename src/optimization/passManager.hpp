#pragma once

#include "../ir/module.hpp"
#include "mem2reg.hpp"
#include "sccp.hpp"
#include "licm.hpp"

class PassManager{
public:
    void run(IRModule &module) const{
        const Mem2Reg mem2reg;
        for(const auto &function : module.functions()){
            if(function->isDeclaration) continue;
            mem2reg.run(*function);
            SCCP::run(*function);
            LICM{}.run(*function);
        }
    }
};
