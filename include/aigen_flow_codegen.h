#ifndef AIGEN_FLOW_CODEGEN_H
#define AIGEN_FLOW_CODEGEN_H
#include "aigen_flow.h"
#include <llvm-c/Core.h>
LLVMModuleRef aigen_flow_codegen(const aigen_flow_plan *,
                                 const aigen_flow_data *, aigen_flow_strategy,
                                 LLVMContextRef, char *, size_t);
#endif
