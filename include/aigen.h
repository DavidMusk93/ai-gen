/* ai-gen: plan-driven code generation for data-flow kernels.
 *
 * A plan says what the query is: which columns, which predicate, which group
 * keys, which aggregate expressions. The generator turns that into an LLVM
 * module, jitkit compiles it, and a benchmark compares the result and the cost
 * against a reference aggregation and against DuckDB.
 *
 * This header is the plan and the dataset contract. It is plain C and does not
 * include LLVM: the plan is data, the generator is a separate translation unit.
 */
#ifndef AIGEN_H
#define AIGEN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  AIGEN_OK = 0,
  AIGEN_INVALID = 1,
  AIGEN_IO_ERROR = 2,
  AIGEN_LAYOUT_ERROR = 3,
  AIGEN_CODEGEN_ERROR = 4,
  AIGEN_JIT_ERROR = 5,
  AIGEN_MISMATCH = 6
} aigen_status;

/* The dataset is an mmap'able columnar file: a header, one descriptor per
 * column, then 64-byte aligned payloads. See docs/dataset-format.md. */
typedef enum {
  AIGEN_TYPE_F64 = 1,
  AIGEN_TYPE_I32 = 2,
  AIGEN_TYPE_I8 = 3
} aigen_column_type;

typedef struct {
  char name[24];
  aigen_column_type type;
  uint32_t element_size;
  uint64_t offset; /* from the start of the file */
  uint64_t bytes;
} aigen_column;

typedef struct {
  void *mapping; /* mmap base, NULL when the dataset was released */
  size_t mapping_bytes;
  uint64_t rows;
  uint32_t column_count;
  aigen_column *columns;
  const char *path;
} aigen_dataset;

#define AIGEN_MAX_COLUMNS 16u
#define AIGEN_MAX_AGGREGATES 8u
#define AIGEN_MAX_GROUP_KEYS 4u
#define AIGEN_MAX_PREDICATES 4u
#define AIGEN_MAX_GROUPS 64u

/* Open a dataset file read-only and validate every descriptor against the file
 * size. The payload is not copied: aigen_column_bytes points into the map. */
aigen_status aigen_dataset_open(const char *path, aigen_dataset *out,
                                char *err, size_t errlen);
void aigen_dataset_close(aigen_dataset *dataset);

/* Locate a column by name. Returns NULL when it is absent. */
const aigen_column *aigen_dataset_column(const aigen_dataset *dataset,
                                         const char *name);
const void *aigen_column_bytes(const aigen_dataset *dataset,
                               const aigen_column *column);

/* ---------------------------------------------------------------- the plan */

typedef enum {
  AIGEN_AGG_SUM = 1,
  AIGEN_AGG_COUNT = 2,
  AIGEN_AGG_AVG = 3
} aigen_aggregate_kind;

/* A small expression tree over dataset columns. It exists so a plan can say
 * `sum(price * (1 - discount))` without the generator learning SQL: the tree
 * is the plan's whole arithmetic surface, and an unsupported node is refused
 * during validation rather than during codegen. */
typedef enum {
  AIGEN_EXPR_COLUMN = 1,
  AIGEN_EXPR_CONST = 2,
  AIGEN_EXPR_ADD = 3,
  AIGEN_EXPR_SUB = 4,
  AIGEN_EXPR_MUL = 5,
  AIGEN_EXPR_DIV = 6
} aigen_expr_kind;

typedef struct aigen_expr {
  aigen_expr_kind kind;
  const char *column; /* AIGEN_EXPR_COLUMN */
  double constant;    /* AIGEN_EXPR_CONST */
  const struct aigen_expr *left;
  const struct aigen_expr *right;
} aigen_expr;

typedef struct {
  aigen_aggregate_kind kind;
  const aigen_expr *value; /* ignored for AIGEN_AGG_COUNT */
} aigen_aggregate;

/* A group key is an i8 column plus the byte values it may take. The position of
 * a value in `values` is its code, so the group index is
 * code[0] + domain[0] * code[1] + ... -- a tight, cache-sized table instead of a
 * 256-way scatter. A row whose key is not in `values` is not a group and is
 * counted in `ungrouped` by the reference aggregator. */
typedef struct {
  const char *column;
  /* Declared domain: the byte values this key may take. NULL with value_count
   * == 0 declares an *open* domain, which requires the hash strategy. */
  const char *values;
  size_t value_count;
} aigen_group_key;

/* Code generation strategies. Each one is a real candidate, not a knob for its
 * own sake: the auto-bench tool compiles them all against the same plan and
 * dataset and the receipt decides which one ships. */
typedef enum {
  /* One row per iteration, branch out of the row on a failed predicate or an
   * out-of-domain key. */
  AIGEN_STRATEGY_SCALAR = 1,
  /* One row per iteration, no branch on row data: predicates and invalid keys
   * are turned into selects that write into a discarded slot. */
  AIGEN_STRATEGY_BRANCHLESS = 2,
  /* Four rows per iteration, branchless accumulation, loop bound guarded so a
   * tail cannot read past the last row. */
  AIGEN_STRATEGY_UNROLL4 = 3,
  /* Four rows per iteration as a vector of group indices, then one masked
   * accumulation per group: no scatter, but the work is proportional to
   * capacity x aggregates per four rows instead of aggregates per row. */
  AIGEN_STRATEGY_MASKED_SIMD = 4,
  /* Two passes per chunk: compact surviving (row, group) pairs into a stack
   * buffer, then accumulate densely with no predicate and no group computation.
   * The 20-25% the branchless strategies spend on discarded rows is the target;
   * at high filter selectivity the compaction itself is the cost. */
  AIGEN_STRATEGY_PREFILTER = 5,
  /* Two accumulator blocks, alternating by row parity, merged at the end. Rows
   * that share a group otherwise form one store-to-load chain; two blocks put
   * two iterations between a store and the load that depends on it. */
  AIGEN_STRATEGY_PIPELINED = 6,
  /* Pack the first four aggregate values of a row into one <4 x double> and
   * update sums[slot][0..3] with a single unaligned load/add/store, then handle
   * any remaining aggregates scalar. Targets the accumulator traffic the cost
   * split says dominates: four RMWs become one. */
  AIGEN_STRATEGY_VEC4 = 7,
  /* Open-domain grouping: the group keys declare no domain, so the kernel packs
   * them into a 32-bit key and linear-probes a table held in the ABI struct.
   * This is the boundary case -- the closed-domain strategies get their speed
   * from knowing the domain at compile time. */
  AIGEN_STRATEGY_HASH_GROUP = 8,
  /* Open-domain grouping with the vector accumulator: identical probing, one
   * <4 x double> RMW for the first four aggregates instead of four scalar ones.
   * Without it, a measured "hashing overhead" is really a missing vec4. */
  AIGEN_STRATEGY_HASH_VEC4 = 9
} aigen_strategy;

const char *aigen_strategy_name(aigen_strategy strategy);
/* True for the open-domain strategies: they group by packed key, so results are
 * canonicalised by key rather than by declared index. */
int aigen_strategy_is_hash(aigen_strategy strategy);
int aigen_strategy_parse(const char *name, aigen_strategy *out);

typedef enum {
  AIGEN_CMP_LE = 1,
  AIGEN_CMP_LT = 2,
  AIGEN_CMP_GE = 3,
  AIGEN_CMP_GT = 4,
  AIGEN_CMP_EQ = 5
} aigen_comparison;

/* One predicate on one column. Integer columns compare against `value_int`,
 * f64 columns against `value_f64`; keeping both fields explicit means the plan
 * cannot silently compare a double as a truncated integer. */
typedef struct {
  const char *column;
  aigen_comparison op;
  int64_t value_int;
  double value_f64;
} aigen_predicate;

/* A plan: predicates, group keys and aggregates. All predicates are conjunctive;
 * a plan with no group keys produces one group (a plain aggregate). */
typedef struct {
  aigen_predicate predicates[AIGEN_MAX_PREDICATES];
  size_t predicate_count;
  aigen_group_key group_keys[AIGEN_MAX_GROUP_KEYS];
  size_t group_key_count;
  aigen_aggregate aggregates[AIGEN_MAX_AGGREGATES];
  size_t aggregate_count;
  /* Declared size of the group domain: code[0] + domain[0] * code[1] + ... must
   * stay below it. A wrong value is a plan error, not a codegen surprise. */
  uint32_t group_capacity;
  /* How the generator lays the row loop out. */
  aigen_strategy strategy;
} aigen_plan;

typedef struct {
  uint32_t group;
  /* Canonical key of the group: the closed-domain index, or the packed key for
   * an open domain. Results are compared and digested in key order. */
  uint32_t key;
  uint64_t count;
  double sums[AIGEN_MAX_AGGREGATES]; /* AVG slots hold the sum; divide by count */
} aigen_group_result;

typedef struct {
  uint64_t grouped_rows;
  uint64_t ungrouped_rows;
  uint32_t group_count;
  aigen_group_result rows[AIGEN_MAX_GROUPS];
} aigen_result;

/* Column order the generated kernel receives: the filter column first, then
 * every column referenced by group keys and aggregate expressions in first-use
 * order. The generator and the harness both take it from here. */
typedef struct {
  const aigen_column *columns[AIGEN_MAX_COLUMNS];
  size_t count;
  /* columns[0 .. predicate_count-1] are the predicate columns, in plan order. */
  size_t predicate_count;
} aigen_column_layout;

/* Validate a plan against a dataset and produce the column layout. */
aigen_status aigen_plan_validate(const aigen_plan *plan,
                                 const aigen_dataset *dataset,
                                 aigen_column_layout *layout, char *err,
                                 size_t errlen);

/* Map one row's key bytes to its group index, or UINT32_MAX when a key value is
 * outside the declared domain. Exposed so the reference aggregator and the
 * generator share one definition. */
uint32_t aigen_group_index(const aigen_plan *plan, const unsigned char *bytes);

/* ------------------------------------------------------------- reference */

/* Plain C aggregator over the same plan and dataset. It is the oracle: the
 * generated kernel must produce the same numbers, and a benchmark that cannot
 * show that is not a measurement. */
aigen_status aigen_reference_run(const aigen_plan *plan,
                                 const aigen_dataset *dataset,
                                 aigen_result *out, char *err, size_t errlen);

/* Do two results agree? Group set and counts must match exactly; sums are
 * compared with a relative tolerance because a vectorized summation is allowed
 * to reassociate -- a bit-identical digest is the wrong gate for that, and
 * requiring it would reject a correct candidate for being written differently. */
int aigen_result_close(const aigen_result *a, const aigen_result *b,
                       double relative_tolerance);

/* FNV-1a 64 over the result's canonical byte form (group_count + per-group
 * count and sums), for cross-engine digests. */
uint64_t aigen_result_digest(const aigen_result *result);

/* Name of an aggregate/expression node, for reports and refusals. */
const char *aigen_aggregate_name(aigen_aggregate_kind kind);
const char *aigen_expr_name(aigen_expr_kind kind);

#ifdef __cplusplus
}
#endif

#endif /* AIGEN_H */
