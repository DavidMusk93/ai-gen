/* Host scalar filter kernels: tight typed loops for flat numeric predicates
 * and row-kernel LIKE filters, with exact typed comparison semantics. */
#ifndef AIGEN_REL_HOST_H
#define AIGEN_REL_HOST_H

#include "aigen_rel.h"
#include "aigen_rel_exec.h"

typedef enum {
  AIGEN_REL_HOST_CMP_EQ = 0,
  AIGEN_REL_HOST_CMP_NE,
  AIGEN_REL_HOST_CMP_LT,
  AIGEN_REL_HOST_CMP_LE,
  AIGEN_REL_HOST_CMP_GT,
  AIGEN_REL_HOST_CMP_GE
} aigen_rel_host_cmp;

typedef struct {
  uint32_t column;
  uint32_t other_column;
  aigen_rel_host_cmp cmp;
  uint8_t right_is_column;
  uint8_t left_wide;
  uint8_t right_wide;
  uint8_t reserved;
  int64_t constant;
} aigen_rel_host_leaf;

typedef enum {
  AIGEN_REL_HOST_FILTER_NONE = 0,
  AIGEN_REL_HOST_FILTER_COMPARE,
  AIGEN_REL_HOST_FILTER_LIKE,
  AIGEN_REL_HOST_FILTER_STR_CMP,
  AIGEN_REL_HOST_FILTER_RANGE,
  AIGEN_REL_HOST_FILTER_CONJUNCTION,
  AIGEN_REL_HOST_FILTER_PREFIX,
  AIGEN_REL_HOST_FILTER_EXPR,
  AIGEN_REL_HOST_FILTER_DNF
} aigen_rel_host_filter_kind;

#define AIGEN_REL_HOST_EXPR_MAX_OPS 128u

typedef enum {
  AIGEN_REL_HOST_EXPR_I32 = 0,
  AIGEN_REL_HOST_EXPR_I64,
  AIGEN_REL_HOST_EXPR_CONST_I64,
  AIGEN_REL_HOST_EXPR_ADD,
  AIGEN_REL_HOST_EXPR_SUB,
  AIGEN_REL_HOST_EXPR_MUL,
  AIGEN_REL_HOST_EXPR_EQ,
  AIGEN_REL_HOST_EXPR_NE,
  AIGEN_REL_HOST_EXPR_LT,
  AIGEN_REL_HOST_EXPR_LE,
  AIGEN_REL_HOST_EXPR_GT,
  AIGEN_REL_HOST_EXPR_GE,
  AIGEN_REL_HOST_EXPR_AND,
  AIGEN_REL_HOST_EXPR_OR,
  AIGEN_REL_HOST_EXPR_NOT
} aigen_rel_host_expr_op_kind;

typedef struct {
  uint8_t kind;
  uint8_t reserved[3];
  uint32_t column;
  int64_t constant;
} aigen_rel_host_expr_op;

#define AIGEN_REL_HOST_CONJ_MAX_NUMERIC 8u
#define AIGEN_REL_HOST_CONJ_MAX_STRINGS 4u
#define AIGEN_REL_HOST_CONJ_MAX_LITERALS 8u

typedef struct {
  uint32_t column;
  uint32_t other_column;
  aigen_rel_host_cmp cmp;
  uint8_t right_is_column;
  uint8_t left_wide;
  uint8_t right_wide;
  uint8_t reserved;
  int64_t constant;
} aigen_rel_host_conj_leaf;

typedef struct {
  uint32_t column;
  uint32_t literal_count;
  const char *text[AIGEN_REL_HOST_CONJ_MAX_LITERALS];
  uint32_t length[AIGEN_REL_HOST_CONJ_MAX_LITERALS];
  uint32_t head4[AIGEN_REL_HOST_CONJ_MAX_LITERALS];
} aigen_rel_host_conj_string;

typedef enum {
  AIGEN_REL_HOST_STR_EQ = 0,
  AIGEN_REL_HOST_STR_NE,
  AIGEN_REL_HOST_STR_STARTS,
  AIGEN_REL_HOST_STR_ENDS
} aigen_rel_host_str_op;

typedef struct {
  uint32_t column;
  uint32_t left_wide;
  uint32_t lower_inclusive;
  uint32_t upper_inclusive;
  int64_t lower_bound;
  int64_t upper_bound;
} aigen_rel_host_range;

#define AIGEN_REL_HOST_DNF_MAX_BRANCHES 4u
#define AIGEN_REL_HOST_DNF_MAX_NUMERIC 4u
#define AIGEN_REL_HOST_DNF_MAX_STRINGS 4u
#define AIGEN_REL_HOST_DNF_MAX_LIKES 2u

typedef struct {
  uint32_t column;
  uint32_t value_count;
  uint8_t wide;
  uint8_t has_bits;
  int64_t bit_base;
  uint64_t bits;
  int64_t values[AIGEN_REL_HOST_CONJ_MAX_LITERALS];
} aigen_rel_host_dnf_in;

typedef struct {
  uint32_t column;
  uint32_t literal_count;
  const char *text[AIGEN_REL_HOST_CONJ_MAX_LITERALS];
  uint32_t length[AIGEN_REL_HOST_CONJ_MAX_LITERALS];
  uint32_t head4[AIGEN_REL_HOST_CONJ_MAX_LITERALS];
  uint8_t negate;
} aigen_rel_host_dnf_string;

typedef struct {
  uint32_t column;
  uint32_t negate;
  uint32_t prefix_length;
  const char *pattern;
  uint32_t pattern_length;
  aigen_rel_like_program program;
} aigen_rel_host_dnf_like;

typedef struct {
  uint32_t in_count;
  aigen_rel_host_dnf_in in[AIGEN_REL_HOST_DNF_MAX_NUMERIC];
  uint32_t numeric_count;
  aigen_rel_host_conj_leaf numeric[AIGEN_REL_HOST_DNF_MAX_NUMERIC];
  uint32_t string_count;
  aigen_rel_host_dnf_string strings[AIGEN_REL_HOST_DNF_MAX_STRINGS];
  uint32_t like_count;
  aigen_rel_host_dnf_like likes[AIGEN_REL_HOST_DNF_MAX_LIKES];
} aigen_rel_host_dnf_branch;

typedef struct {
  aigen_rel_host_filter_kind kind;
  aigen_rel_host_leaf leaf;
  aigen_rel_host_range range;
  uint32_t like_column;
  uint32_t like_negate;
  const char *like_pattern;
  uint32_t like_pattern_length;
  aigen_rel_like_program like_program;
  uint32_t str_column;
  uint32_t str_op;
  uint32_t str_negate;
  const char *str_text;
  uint32_t str_length;
  uint32_t conj_numeric_count;
  aigen_rel_host_conj_leaf conj_numeric[AIGEN_REL_HOST_CONJ_MAX_NUMERIC];
  uint32_t conj_string_count;
  aigen_rel_host_conj_string conj_string[AIGEN_REL_HOST_CONJ_MAX_STRINGS];
  uint32_t prefix_column;
  uint32_t prefix_count;
  uint32_t prefix_length[AIGEN_REL_HOST_CONJ_MAX_LITERALS];
  uint32_t prefix_head4[AIGEN_REL_HOST_CONJ_MAX_LITERALS];
  const char *prefix_text[AIGEN_REL_HOST_CONJ_MAX_LITERALS];
  uint32_t expr_count;
  aigen_rel_host_expr_op expr[AIGEN_REL_HOST_EXPR_MAX_OPS];
  uint32_t dnf_branch_count;
  aigen_rel_host_dnf_branch dnf[AIGEN_REL_HOST_DNF_MAX_BRANCHES];
} aigen_rel_host_filter;

typedef enum {
  AIGEN_REL_HOST_PROJECT_COLUMN = 0,
  AIGEN_REL_HOST_PROJECT_CONST_I64,
  AIGEN_REL_HOST_PROJECT_SUBSTR,
  AIGEN_REL_HOST_PROJECT_NUMERIC
} aigen_rel_host_project_kind;

typedef struct {
  uint8_t kind;
  uint8_t wide;
  uint8_t f64;
  uint8_t is_string;
  uint32_t column;
  uint32_t expr_index;
  uint32_t start;
  uint32_t length;
  int64_t constant;
} aigen_rel_host_project_expr;

typedef struct {
  uint32_t count;
  aigen_rel_host_project_expr expr[AIGEN_REL_MAX_COLUMNS];
} aigen_rel_host_project;

int aigen_rel_host_filter_compile(const aigen_rel_plan *plan,
                                  uint32_t node_index,
                                  aigen_rel_host_filter *filter);
int aigen_rel_host_filter_vector_compare(const aigen_rel_host_filter *filter);
void aigen_rel_host_filter_apply(const aigen_rel_host_filter *filter,
                                 uint64_t rows,
                                 const void *const *columns,
                                 const char *const *bases,
                                 const uint64_t *input_sel,
                                 uint64_t *output_sel,
                                 uint64_t *out_rows);
int aigen_rel_host_project_compile(const aigen_rel_plan *plan,
                                   uint32_t node_index,
                                   aigen_rel_host_project *project);
void aigen_rel_host_project_apply(const aigen_rel_plan *plan,
                                  const aigen_rel_host_project *project,
                                  uint32_t node_index, uint64_t rows,
                                  const void *const *in_col,
                                  const char *const *in_base,
                                  const uint64_t *in_sel,
                                  void *const *out_col,
                                  const char *const *out_base);

#endif
