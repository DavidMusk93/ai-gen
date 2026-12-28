/* Bounded, immutable unsigned SoA -> integer DAG -> grouped sums -> strict
 * means. All hot row work and finalization are generated IR; C only schedules
 * batches. Admission uses actual data ranges and rejects overflow before
 * compilation. */
#ifndef AIGEN_FLOW_H
#define AIGEN_FLOW_H
#include <stddef.h>
#include <stdint.h>

#define AIGEN_FLOW_COLUMNS 7u
#define AIGEN_FLOW_NODES 24u
#define AIGEN_FLOW_SUMS 8u
#define AIGEN_FLOW_GROUPS 8u
#define AIGEN_FLOW_MEANS 4u
#define AIGEN_FLOW_BATCH 2048u
#define AIGEN_FLOW_VECTOR_LANES 8u

typedef enum {
  FLOW_CONST,
  FLOW_COLUMN,
  FLOW_ADD,
  FLOW_SUB,
  FLOW_MUL
} aigen_flow_op;
typedef enum { FLOW_LT, FLOW_LE, FLOW_GE } aigen_flow_cmp;
typedef enum {
  FLOW_DIRECT,
  FLOW_MASKED,
  FLOW_PACKED,
  FLOW_VECTOR,
  FLOW_VECTOR_BASE,
  FLOW_VECTOR_PACK,
  FLOW_VECTOR_MASK8,
  FLOW_VECTOR_UNROLL,
  FLOW_VECTOR_MUL32,
  FLOW_VECTOR_SINGLEPACK
} aigen_flow_strategy;
typedef enum {
  FLOW_ALLOC_AUTO,
  FLOW_ALLOC_FREAD_ALIGN64,
  FLOW_ALLOC_MMAP_READONLY,
  FLOW_ALLOC_MMAP_STAGING_ALIGN64,
  FLOW_ALLOC_FREAD_HUGEPAGE,
  FLOW_ALLOC_MMAP_STAGING_HUGEPAGE,
  FLOW_ALLOC_BUDDY
} aigen_flow_allocator;
typedef struct {
  aigen_flow_op op;
  unsigned a, b;
  uint64_t value;
} aigen_flow_node;
typedef struct {
  unsigned node;
  aigen_flow_cmp cmp;
  uint64_t bound;
} aigen_flow_pred;
typedef struct {
  unsigned sum, count;
  uint64_t scale;
} aigen_flow_mean;
typedef struct {
  unsigned nodes, predicates, sums, group_columns, groups, means;
  aigen_flow_node node[AIGEN_FLOW_NODES];
  aigen_flow_pred predicate[8];
  unsigned sum[AIGEN_FLOW_SUMS], group_column[2], group_domain[2];
  aigen_flow_mean mean[AIGEN_FLOW_MEANS];
} aigen_flow_plan;
typedef struct {
  uint64_t min, max;
} aigen_flow_range;
typedef struct {
  uint64_t rows;
  const void *column[AIGEN_FLOW_COLUMNS];
  aigen_flow_range range[AIGEN_FLOW_COLUMNS];
  void *allocation;
  void *allocation_owner;
  size_t allocation_bytes;
  unsigned allocator;
} aigen_flow_data;
/* Optional in-memory column layout for callers that already hold wider
 * columns (for example full-chain DEC2 int64 arrays). A NULL layout keeps the
 * canonical AIGEN_FLOW1 widths and domains. */
typedef struct {
  unsigned char width[AIGEN_FLOW_COLUMNS];
  uint64_t domain_max[AIGEN_FLOW_COLUMNS];
} aigen_flow_layout;
typedef struct {
  uint64_t sum[AIGEN_FLOW_GROUPS][AIGEN_FLOW_SUMS];
  double mean[AIGEN_FLOW_GROUPS][AIGEN_FLOW_MEANS];
} aigen_flow_result;
typedef struct {
  uint64_t rows;
  const void *input[8];
  /* Packed eight-lane vectors address each group's sum row as one vector. */
  _Alignas(64) aigen_flow_result result;
} aigen_flow_io;
typedef void (*aigen_flow_fn)(aigen_flow_io *);

extern const unsigned aigen_flow_width[AIGEN_FLOW_COLUMNS];
extern const uint64_t aigen_flow_domain_max[AIGEN_FLOW_COLUMNS];
uint64_t aigen_flow_value(const aigen_flow_data *, unsigned column,
                          uint64_t row);
int aigen_flow_measure(aigen_flow_data *, char *, size_t);
const char *aigen_flow_allocator_name(aigen_flow_allocator);
int aigen_flow_allocator_parse(const char *, aigen_flow_allocator *);
int aigen_flow_load_mode(const char *, aigen_flow_data *, aigen_flow_allocator,
                         char *, size_t);
int aigen_flow_load(const char *, aigen_flow_data *, char *, size_t);
void aigen_flow_close(aigen_flow_data *);
int aigen_flow_admit(const aigen_flow_plan *, const aigen_flow_data *, char *,
                     size_t);
int aigen_flow_admit_layout(const aigen_flow_plan *, const aigen_flow_data *,
                            const aigen_flow_layout *, char *, size_t);
aigen_flow_plan aigen_flow_q1(void);
aigen_flow_plan aigen_flow_q6(void);
aigen_flow_plan aigen_flow_q14(void);
aigen_flow_result aigen_flow_reference(const aigen_flow_data *,
                                       const aigen_flow_plan *);
/* Requires the same immutable admitted data/plan used to prepare the lane. */
aigen_flow_result aigen_flow_run(const aigen_flow_data *,
                                 aigen_flow_fn aggregate,
                                 aigen_flow_fn finalize);
aigen_flow_result aigen_flow_run_layout(const aigen_flow_data *,
                                        const aigen_flow_layout *,
                                        aigen_flow_fn aggregate,
                                        aigen_flow_fn finalize);
#endif
