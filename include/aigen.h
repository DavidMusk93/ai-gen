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

/* ---------------------------------------------------------------- dataset */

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

const aigen_column *aigen_dataset_column(const aigen_dataset *dataset,
                                         const char *name);
const void *aigen_column_bytes(const aigen_dataset *dataset,
                               const aigen_column *column);

/* Per-block bounds for one column, built at load time: the manifest a columnar
 * engine ships with the data. `mins`/`maxs` are element_size * block_count bytes
 * cast to the column's type. Free with aigen_block_bounds_free. */
typedef struct {
  void *mins;
  void *maxs;
  size_t block_count;
  size_t block_size;
} aigen_block_bounds;

int aigen_dataset_block_bounds(const aigen_dataset *dataset,
                               const aigen_column *column, size_t block_size,
                               aigen_block_bounds *out);
void aigen_block_bounds_free(aigen_block_bounds *bounds);

/* ---------------------------------------------------------------- the plan */

typedef enum {
  AIGEN_CMP_LE = 1,
  AIGEN_CMP_LT = 2,
  AIGEN_CMP_GE = 3,
  AIGEN_CMP_GT = 4,
  AIGEN_CMP_EQ = 5
} aigen_comparison;

typedef enum {
  AIGEN_AGG_SUM = 1,
  AIGEN_AGG_COUNT = 2,
  AIGEN_AGG_AVG = 3
} aigen_aggregate_kind;

/* A small expression tree over dataset columns, so a plan can say
 * `sum(price * (1 - discount))` without the generator learning SQL. */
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
  /* Optional conditional gate on a build carried i32 column: the aggregate
   * value is added only when carried[gate_column] <gate_op> gate_value.
   * Supported for AIGEN_AGG_SUM with carried_count > 0. */
  const char *gate_column;
  aigen_comparison gate_op;
  int64_t gate_value;
} aigen_aggregate;

/* A group key is an i8 column plus the byte values it may take. The position of
 * a value in `values` is its code, so the group index is
 * code[0] + domain[0] * code[1] + ... A key with value_count == 0 declares an
 * *open* domain, which the hash strategies handle by packing and probing. */
typedef struct {
  const char *column;
  const char *values;
  size_t value_count;
} aigen_group_key;

/* One predicate on one column. Integer columns compare against `value_int`,
 * f64 columns against `value_f64`; keeping both explicit means a plan cannot
 * silently compare a double as a truncated integer. */
typedef struct {
  const char *column;
  aigen_comparison op;
  int64_t value_int;
  double value_f64;
  /* Optional same-table right-hand column for a column-to-column comparison.
   * When set, value_int/value_f64 are ignored. */
  const char *right_column;
} aigen_predicate;

/* Code generation strategies. Each is a candidate the auto-bench measures. */
typedef enum {
  AIGEN_STRATEGY_SCALAR = 1,
  AIGEN_STRATEGY_BRANCHLESS = 2,
  AIGEN_STRATEGY_UNROLL4 = 3,
  AIGEN_STRATEGY_MASKED_SIMD = 4,
  AIGEN_STRATEGY_PREFILTER = 5,
  AIGEN_STRATEGY_PIPELINED = 6,
  AIGEN_STRATEGY_VEC4 = 7,
  AIGEN_STRATEGY_HASH_GROUP = 8,
  AIGEN_STRATEGY_HASH_VEC4 = 9,
  /* Two operator stages inside one kernel: a block-local accumulator (small
   * enough to stay in L1) is merged into the global table once per block. The
   * measured cost split says accumulation is the dominant term, and this is the
   * change that reduces how often the global table is touched. */
  AIGEN_STRATEGY_LOCAL_PARTIAL = 10
} aigen_strategy;

const char *aigen_strategy_name(aigen_strategy strategy);
/* True for the open-domain strategies: they group by packed key, so results are
 * canonicalised by key rather than by declared index. */
int aigen_strategy_is_hash(aigen_strategy strategy);
int aigen_strategy_parse(const char *name, aigen_strategy *out);

/* A plan: predicates, group keys and aggregates. All predicates are conjunctive;
 * a plan with no group keys produces one group (a plain aggregate). */
typedef struct {
  aigen_predicate predicates[AIGEN_MAX_PREDICATES];
  size_t predicate_count;
  aigen_group_key group_keys[AIGEN_MAX_GROUP_KEYS];
  size_t group_key_count;
  aigen_aggregate aggregates[AIGEN_MAX_AGGREGATES];
  size_t aggregate_count;
  /* Declared size of the group domain (closed) or of the hash table (open). */
  uint32_t group_capacity;
  /* Emit a block-level prune in front of the row loop: a block whose bounds
   * cannot satisfy a predicate is skipped without touching its rows. */
  int block_skip;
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

/* Column order the generated kernel receives: predicates first (in plan order),
 * then group keys and aggregate columns in first-use order. */
typedef struct {
  const aigen_column *columns[AIGEN_MAX_COLUMNS];
  size_t count;
  size_t predicate_count;
} aigen_column_layout;

/* Fraction of blocks whose [min,max] can satisfy one predicate. This is the
 * quantity that decides whether block pruning can pay: a predicate with uniform
 * values passes every block, and an AND with such a predicate leaves nothing to
 * skip. */
typedef struct {
  size_t blocks;
  size_t blocks_may_match;
} aigen_block_selectivity;

int aigen_block_selectivity_of(const aigen_dataset *dataset,
                               const aigen_column *column,
                               const aigen_predicate *predicate,
                               size_t block_size,
                               aigen_block_selectivity *out);

/* Validate a plan against a dataset and produce the column layout. */
aigen_status aigen_plan_validate(const aigen_plan *plan,
                                 const aigen_dataset *dataset,
                                 aigen_column_layout *layout, char *err,
                                 size_t errlen);

/* Map one row's declared key bytes to its group index, or UINT32_MAX when a key
 * value is outside the domain. */
uint32_t aigen_group_index(const aigen_plan *plan, const unsigned char *bytes);

/* Pack open-domain key bytes into a table key (0 is reserved as "empty"). */
uint32_t aigen_key_pack(const aigen_plan *plan, const unsigned char *bytes);

/* ------------------------------------------------------------- reference */

/* Plain C aggregator over the same plan and dataset: the oracle the generated
 * kernel must match before any timer starts. */
aigen_status aigen_reference_run(const aigen_plan *plan,
                                 const aigen_dataset *dataset,
                                 aigen_result *out, char *err, size_t errlen);

/* Do two results agree? Group set, keys and counts must match exactly; sums are
 * compared with a relative tolerance because a vectorized summation is allowed
 * to reassociate. */
int aigen_result_close(const aigen_result *a, const aigen_result *b,
                       double relative_tolerance);

/* FNV-1a 64 over the result's canonical byte form. */
uint64_t aigen_result_digest(const aigen_result *result);

const char *aigen_aggregate_name(aigen_aggregate_kind kind);
const char *aigen_comparison_name(aigen_comparison op);
const char *aigen_expr_name(aigen_expr_kind kind);

#ifdef __cplusplus
}
#endif

#endif /* AIGEN_H */
