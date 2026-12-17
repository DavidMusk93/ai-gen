/* Join code generation entry point. */
#ifndef AIGEN_JOIN_CODEGEN_H
#define AIGEN_JOIN_CODEGEN_H

#include <llvm-c/Core.h>

#include "aigen_join.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Returns a module defining `void aigen_join_kernel(aigen_join_io*)`, or NULL
 * with `*error` set. The plan must have been validated against both datasets. */
LLVMModuleRef aigen_join_codegen_build(const aigen_join_plan *plan,
                                       const aigen_join_layout *layout,
                                       LLVMContextRef context,
                                       const char **error);

#ifdef __cplusplus
}
#endif

#endif /* AIGEN_JOIN_CODEGEN_H */
