/* Generic relational operator IR generator: plan nodes become LLVM functions
 * over columnar tables through one shared IO ABI. */
#ifndef AIGEN_REL_CODEGEN_H
#define AIGEN_REL_CODEGEN_H

#include <llvm-c/Core.h>

#include "aigen_rel.h"

#define AIGEN_REL_IO_COLUMNS 16u

typedef struct {
  uint64_t in_rows;
  uint64_t out_rows;
  uint64_t build_rows;
  const void *in_col[AIGEN_REL_IO_COLUMNS];
  const char *in_base[AIGEN_REL_IO_COLUMNS];
  void *out_col[AIGEN_REL_IO_COLUMNS];
  const void *build_col[AIGEN_REL_IO_COLUMNS];
  const char *build_base[AIGEN_REL_IO_COLUMNS];
  uint32_t *hash_slots;
  uint32_t *build_next;
  uint64_t hash_mask;
  uint32_t *group_slots;
  uint64_t group_mask;
  uint64_t group_cache;
  uint64_t group_last;
  uint64_t group_domain;
  int64_t group_domain_min;
  const uint64_t *in_sel;
  const uint64_t *build_sel;
  uint64_t *out_sel;
  uint8_t *match_flags;
  const uint64_t *join_filter;
  uint64_t join_filter_word_mask;
} aigen_rel_io;

typedef void (*aigen_rel_kernel_fn)(aigen_rel_io *);

LLVMModuleRef aigen_rel_codegen_join_probe(const aigen_rel_plan *plan,
                                             uint32_t node_index,
                                             LLVMContextRef context,
                                             const char **error);
LLVMModuleRef aigen_rel_codegen(const aigen_rel_plan *plan,
                                LLVMContextRef context, const char **error);
int aigen_rel_join_swap_emit(const aigen_rel_plan *plan,
                             uint32_t node_index);

#endif
