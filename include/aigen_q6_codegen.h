#ifndef AIGEN_Q6_CODEGEN_H
#define AIGEN_Q6_CODEGEN_H
#include "aigen_q6.h"
#include <llvm-c/Core.h>
/* Each module defines q6_aggregate; staged additionally defines q6_decode.
 * Caller owns context/module. Both loops use an unsigned exclusive row bound. */
LLVMModuleRef aigen_q6_codegen(const aigen_q6_plan *, int staged,
                             LLVMContextRef, const char **error);
#endif
