/* Plan-driven relational full-chain engine: raw typed scans, filters, hash
 * joins, grouped aggregates, top-N and a streaming TSV sink. */
#ifndef AIGEN_REL_H
#define AIGEN_REL_H

#include <stddef.h>
#include <stdint.h>

#include "aigen_raw.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AIGEN_REL_MAX_COLUMNS 16u
#define AIGEN_REL_MAX_KEYS 4u
#define AIGEN_REL_MAX_GROUP_KEYS 4u
#define AIGEN_REL_MAX_AGGS 8u
#define AIGEN_REL_MAX_EXPRS 512u
#define AIGEN_REL_MAX_NODES 32u
#define AIGEN_REL_MAX_SORT_KEYS 4u
#define AIGEN_REL_INVALID ((uint32_t)0xffffffffu)

typedef enum {
  AIGEN_REL_TYPE_I32 = 0,
  AIGEN_REL_TYPE_I64 = 1,
  AIGEN_REL_TYPE_F64 = 2,
  AIGEN_REL_TYPE_DATE = 3,
  AIGEN_REL_TYPE_DEC2 = 4,
  AIGEN_REL_TYPE_STR = 5,
  AIGEN_REL_TYPE_DEC4 = 6,
  AIGEN_REL_TYPE_DEC6 = 7
} aigen_rel_type;

typedef struct {
  uint64_t rows;
  uint32_t column_count;
  aigen_rel_type types[AIGEN_REL_MAX_COLUMNS];
  void *data[AIGEN_REL_MAX_COLUMNS];
  const char *base[AIGEN_REL_MAX_COLUMNS];
  /* Optional physical-row map for filter outputs that share upstream
   * columns without copying them. NULL means columns are dense. */
  uint64_t *selection;
  uint64_t capacity;
  uint64_t selection_capacity;
  uint8_t column_mapped[AIGEN_REL_MAX_COLUMNS];
  uint8_t selection_mapped;
} aigen_rel_table;

typedef enum {
  AIGEN_REL_EXPR_COLUMN = 0,
  AIGEN_REL_EXPR_CONST_I64,
  AIGEN_REL_EXPR_CONST_STR,
  AIGEN_REL_EXPR_ADD,
  AIGEN_REL_EXPR_SUB,
  AIGEN_REL_EXPR_MUL,
  AIGEN_REL_EXPR_DIV_F64,
  AIGEN_REL_EXPR_EQ,
  AIGEN_REL_EXPR_NE,
  AIGEN_REL_EXPR_LT,
  AIGEN_REL_EXPR_LE,
  AIGEN_REL_EXPR_GT,
  AIGEN_REL_EXPR_GE,
  AIGEN_REL_EXPR_AND,
  AIGEN_REL_EXPR_OR,
  AIGEN_REL_EXPR_NOT,
  AIGEN_REL_EXPR_STR_STARTS,
  AIGEN_REL_EXPR_STR_ENDS,
  AIGEN_REL_EXPR_DATE_YEAR,
  AIGEN_REL_EXPR_STR_LIKE,
  AIGEN_REL_EXPR_STR_SUBSTR
} aigen_rel_expr_kind;

typedef struct {
  aigen_rel_expr_kind kind;
  uint32_t left;
  uint32_t right;
  uint32_t column;
  int64_t value;
  const char *text;
  uint32_t text_length;
} aigen_rel_expr;

typedef enum {
  AIGEN_REL_JOIN_INNER = 0,
  AIGEN_REL_JOIN_SEMI = 1,
  AIGEN_REL_JOIN_ANTI = 2,
  AIGEN_REL_JOIN_LEFT = 3
} aigen_rel_join_kind;

typedef enum {
  AIGEN_REL_AGG_COUNT = 0,
  AIGEN_REL_AGG_SUM = 1,
  AIGEN_REL_AGG_MIN = 2,
  AIGEN_REL_AGG_MAX = 3
} aigen_rel_agg_kind;

typedef enum {
  AIGEN_REL_NODE_SCAN = 0,
  AIGEN_REL_NODE_FILTER,
  AIGEN_REL_NODE_PROJECT,
  AIGEN_REL_NODE_JOIN,
  AIGEN_REL_NODE_GROUP,
  AIGEN_REL_NODE_TOPN
} aigen_rel_node_kind;

typedef struct {
  aigen_rel_node_kind kind;
  uint32_t out_count;
  aigen_rel_type out_types[AIGEN_REL_MAX_COLUMNS];
  const char *out_names[AIGEN_REL_MAX_COLUMNS];
  union {
    struct {
      const char *path;
      const char *table_name;
      uint32_t field_count;
      uint32_t column_count;
      struct {
        const char *name;
        aigen_rel_type type;
        uint32_t field;
      } columns[AIGEN_REL_MAX_COLUMNS];
    } scan;
    struct {
      uint32_t input;
      uint32_t predicate;
    } filter;
    struct {
      uint32_t input;
      uint32_t count;
      uint32_t expr[AIGEN_REL_MAX_COLUMNS];
    } project;
    struct {
      aigen_rel_join_kind kind;
      uint32_t left;
      uint32_t right;
      uint32_t left_key[AIGEN_REL_MAX_KEYS];
      uint32_t right_key[AIGEN_REL_MAX_KEYS];
      uint32_t key_count;
      uint32_t map_count;
      uint8_t out_side[AIGEN_REL_MAX_COLUMNS];
      uint16_t out_column[AIGEN_REL_MAX_COLUMNS];
    } join;
    struct {
      uint32_t input;
      uint32_t group_key[AIGEN_REL_MAX_GROUP_KEYS];
      uint32_t group_count;
      struct {
        aigen_rel_agg_kind kind;
        uint32_t expr;
        const char *name;
        /* Zero selects the default type; DEC2/DEC4/DEC6 select exact scale
         * atoms for SUM outputs. */
        aigen_rel_type result_type;
      } aggregate[AIGEN_REL_MAX_AGGS];
      uint32_t aggregate_count;
    } group;
    struct {
      uint32_t input;
      uint32_t key_column[AIGEN_REL_MAX_SORT_KEYS];
      uint8_t descending[AIGEN_REL_MAX_SORT_KEYS];
      uint32_t key_count;
      uint32_t limit;
    } topn;
  } u;
} aigen_rel_node;

typedef struct {
  aigen_rel_expr expr[AIGEN_REL_MAX_EXPRS];
  uint32_t expr_count;
  aigen_rel_node node[AIGEN_REL_MAX_NODES];
  uint32_t node_count;
  uint32_t root;
} aigen_rel_plan;

typedef struct {
  void *state;
  const aigen_rel_table *table;
} aigen_rel_result;

/* Plan construction helpers. */
uint32_t aigen_rel_expr_column(aigen_rel_plan *plan, uint32_t column);
uint32_t aigen_rel_expr_const_i64(aigen_rel_plan *plan, int64_t value);
uint32_t aigen_rel_expr_const_str(aigen_rel_plan *plan, const char *text,
                                  uint32_t length);
uint32_t aigen_rel_expr_binary(aigen_rel_plan *plan, aigen_rel_expr_kind kind,
                               uint32_t left, uint32_t right);
uint32_t aigen_rel_expr_unary(aigen_rel_plan *plan, aigen_rel_expr_kind kind,
                              uint32_t child);
uint32_t aigen_rel_expr_substr(aigen_rel_plan *plan, uint32_t child,
                               int64_t start, uint32_t length);

/* Validates node ordering, schemas, expression types and operator admission,
 * filling derived output schemas. */
int aigen_rel_finalize(aigen_rel_plan *plan, char *error, size_t capacity);

/* Generic row-at-a-time oracle for the same plan and raw inputs. */
int aigen_rel_run_reference(const aigen_rel_plan *plan,
                            aigen_rel_result *result, char *error,
                            size_t capacity);
void aigen_rel_result_free(aigen_rel_result *result);

uint64_t aigen_rel_digest(const aigen_rel_table *table);
int aigen_rel_write_table(const aigen_rel_table *table, const char *path,
                          char *error, size_t capacity);

/* Shared table top-N used by both engines. */
int aigen_rel_apply_topn(const aigen_rel_node *node,
                         const aigen_rel_table *input, aigen_rel_table *output,
                         char *error, size_t capacity);

#ifdef __cplusplus
}
#endif

#endif
