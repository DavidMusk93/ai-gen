/* Raw-domain predicate programs for tiled scans.
 *
 * A compiled program evaluates predicate leaves directly over raw field
 * slices before typed decoding. Unknown or malformed fields return UNKNOWN so
 * callers keep the row and run the checked typed filter, preserving exact
 * error and query semantics. */
#ifndef AIGEN_REL_RAW_H
#define AIGEN_REL_RAW_H

#include "aigen_rel.h"
#include "aigen_rel_exec.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AIGEN_REL_RAW_MAX_NODES 64u
#define AIGEN_REL_RAW_FLAG_RIGHT_COLUMN 1u
#define AIGEN_REL_RAW_FLAG_DATE_CONST 2u

typedef enum {
  AIGEN_REL_RAW_NODE_LEAF = 0,
  AIGEN_REL_RAW_NODE_AND = 1,
  AIGEN_REL_RAW_NODE_OR = 2,
  AIGEN_REL_RAW_NODE_NOT = 3
} aigen_rel_raw_node_kind;

typedef struct {
  uint8_t kind;
  uint8_t op;
  uint8_t type;
  uint8_t flags;
  int32_t left;
  int32_t right;
  uint32_t text_length;
  const char *text;
  int64_t constant;
  int32_t date_key;
  char date_text[11];
  aigen_rel_like_program like;
} aigen_rel_raw_node;

typedef struct {
  aigen_rel_raw_node node[AIGEN_REL_RAW_MAX_NODES];
  uint32_t node_count;
  int32_t root;
  uint32_t column_mask;
  uint32_t flat_count;
  uint16_t flat_child[AIGEN_REL_RAW_MAX_NODES];
  int flat_all;
  int supported;
  int fast_filter_supported;
  aigen_raw_filter fast_filter;
} aigen_rel_raw_program;

/* Compiles a predicate into a raw-domain program. Returns 1 only when the
 * entire predicate is representable; the caller then keeps typed execution
 * as the exact fallback for UNKNOWN rows. */
int aigen_rel_raw_compile(const aigen_rel_plan *plan,
                          const aigen_rel_node *scan_spec, uint32_t predicate,
                          aigen_rel_raw_program *program);

/* Evaluates the program over selected rows of a lazy (slice) tile and writes
 * row indexes whose result is TRUE or UNKNOWN into output_rows. Returns 0 on
 * invalid arguments or an out-of-range input row. */
int aigen_rel_raw_select(const aigen_rel_raw_program *program,
                         const aigen_rel_node *scan_spec,
                         const aigen_raw_tile *tile,
                         const uint64_t *input_rows, uint64_t input_count,
                         uint64_t *output_rows, uint64_t *output_count,
                         uint64_t *unknown_count);

/* Row-filter context for aigen_raw_tile_set_row_filter. Programs are evaluated
 * in order; a row is kept unless some program is definitely FALSE. */
typedef struct {
  const aigen_rel_raw_program *programs;
  uint32_t program_count;
  const aigen_rel_node *scan_spec;
  uint64_t unknown_rows;
  const aigen_raw_slice *columns;
  const char *base;
  const void *data[AIGEN_REL_MAX_COLUMNS];
  aigen_raw_tile tile;
  uint32_t column_mask;
} aigen_rel_raw_context;

void aigen_rel_raw_context_init(aigen_rel_raw_context *context,
                                const aigen_rel_raw_program *programs,
                                uint32_t program_count,
                                const aigen_rel_node *scan_spec);
int aigen_rel_raw_context_filter(void *context, const char *base,
                                 const aigen_raw_slice *columns);

#ifdef __cplusplus
}
#endif

#endif
