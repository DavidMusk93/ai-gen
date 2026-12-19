/* Join code generation entry point. */
#ifndef AIGEN_JOIN_CODEGEN_H
#define AIGEN_JOIN_CODEGEN_H

#include <llvm-c/Core.h>

#include <stdint.h>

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

/* Runtime-dispatched 32-row semi membership mask over `keys`, exact against
 * the dense bitset (range-checked, out-of-range lanes return zero). Published
 * as a host symbol for kernels using plan.semi_filter_vec. */
uint64_t aigen_semi_filter_mask32(const int32_t *keys, const uint64_t *bits,
                                  int64_t key_min, uint64_t key_count);

#ifdef __cplusplus
}
#endif

#endif /* AIGEN_JOIN_CODEGEN_H */
