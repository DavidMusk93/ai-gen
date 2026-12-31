/* Internal state shared by the reference runner and the JIT lane. */
#ifndef AIGEN_REL_EXEC_H
#define AIGEN_REL_EXEC_H

#include "aigen_rel.h"
#include "aigen_raw.h"

#define AIGEN_REL_LIKE_MAX_SEGMENTS 8u
#define AIGEN_REL_LIKE_FALLBACK 1u
#define AIGEN_REL_LIKE_ANCHORED_START 2u
#define AIGEN_REL_LIKE_ANCHORED_END 4u
#define AIGEN_REL_LIKE_EXACT 8u

typedef struct {
  uint32_t flags;
  uint32_t segment_count;
  uint32_t offset[AIGEN_REL_LIKE_MAX_SEGMENTS];
  uint32_t length[AIGEN_REL_LIKE_MAX_SEGMENTS];
} aigen_rel_like_program;

/* Host helpers shared by reference evaluation and the LLVM lane. */
int64_t aigen_rel_date_year(int64_t days);
void aigen_rel_like_compile_pattern(const char *pattern, uint32_t pattern_length,
                                    aigen_rel_like_program *program);
int64_t aigen_rel_like_program_bytes(const char *text, uint32_t text_length,
                                     const char *pattern, uint32_t pattern_length,
                                     const aigen_rel_like_program *program);
int64_t aigen_rel_like_bytes(const char *text, uint32_t text_length,
                             const char *pattern, uint32_t pattern_length);
int32_t aigen_rel_key_equal(const char *left, uint32_t left_length,
                            const char *right, uint32_t right_length);
uint64_t aigen_rel_filter_like_rows(const char *base,
                                    const aigen_raw_slice *slices,
                                    uint64_t rows, const uint64_t *input_sel,
                                    const char *pattern,
                                    uint32_t pattern_length,
                                    const aigen_rel_like_program *program,
                                    int negate, uint64_t *output_sel);

typedef struct {
  const aigen_rel_plan *plan;
  aigen_raw_table *raw[AIGEN_REL_MAX_NODES];
  aigen_rel_table table[AIGEN_REL_MAX_NODES];
  uint8_t table_owned[AIGEN_REL_MAX_NODES];
} aigen_rel_state;

int aigen_rel_state_create(const aigen_rel_plan *plan, aigen_rel_state **out,
                           char *error, size_t capacity);
void aigen_rel_state_destroy(aigen_rel_state *state);

int aigen_rel_state_scan(aigen_rel_state *state, uint32_t node, char *error,
                         size_t capacity);
int aigen_rel_state_scan_skip(aigen_rel_state *state, uint32_t node,
                              uint64_t skip_mask, char *error,
                              size_t capacity);
int aigen_rel_join_host_only(const aigen_rel_plan *plan, uint32_t node_index);
int aigen_rel_join_host_build(const aigen_rel_plan *plan, uint32_t node_index,
                              int swap);
int aigen_rel_join_host_probe_supported(const aigen_rel_plan *plan,
                                         uint32_t node_index);
int aigen_rel_group_host_only(const aigen_rel_plan *plan, uint32_t node_index);
int aigen_rel_filter_short_circuit(const aigen_rel_plan *plan,
                                   uint32_t node_index);
int aigen_rel_build_raw_columns(const aigen_rel_node *scan_spec,
                                aigen_raw_column *columns);
int aigen_rel_state_alloc(aigen_rel_state *state, uint32_t node,
                          uint64_t capacity, const char *const *bases,
                          char *error, size_t error_capacity);
int aigen_rel_table_alloc(aigen_rel_table *table, const aigen_rel_type *types,
                          uint32_t column_count, uint64_t capacity,
                          const char *const *bases, char *error,
                          size_t error_capacity);
void aigen_rel_table_release(aigen_rel_table *table, uint32_t column_count);
void aigen_rel_table_release_selection(aigen_rel_table *table);
void *aigen_rel_buffer_alloc(size_t bytes, int *mapped);
void *aigen_rel_buffer_calloc(size_t bytes, int *mapped);
void aigen_rel_buffer_free(void *pointer, size_t bytes, int mapped);
size_t aigen_rel_type_width(aigen_rel_type type);
uint64_t aigen_rel_next_power_of_two(uint64_t value);

/* Copies one typed cell between columns of the same type. */
void aigen_rel_copy_cell(aigen_rel_type type, const void *source,
                         uint64_t source_row, void *target, uint64_t target_row);

#endif
