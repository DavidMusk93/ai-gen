/* Code generation entry point: build the kernel module for a plan.
 *
 * The caller owns the LLVM context and the returned module: dispose both after
 * the module has been compiled. The generator allocates nothing else and holds
 * no state between calls.
 */
#ifndef AIGEN_CODEGEN_H
#define AIGEN_CODEGEN_H

#include <llvm-c/Core.h>

#include "aigen.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Returns a module defining `void aigen_kernel(aigen_kernel_io*)`, or NULL with
 * `*error` set to a static string. The plan must have been validated with
 * aigen_plan_validate against the same dataset. */
LLVMModuleRef aigen_codegen_build(const aigen_plan *plan,
                                  const aigen_column_layout *layout,
                                  LLVMContextRef context, const char **error);

#ifdef __cplusplus
}
#endif

#endif /* AIGEN_CODEGEN_H */
