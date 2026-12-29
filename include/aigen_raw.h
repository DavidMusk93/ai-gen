/* Root-native raw TSV source: exact typed columns, column projection, no
 * per-field allocation, and cached string slices into the mapped file. */
#ifndef AIGEN_RAW_H
#define AIGEN_RAW_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  AIGEN_RAW_I32 = 0,
  AIGEN_RAW_I64 = 1,
  AIGEN_RAW_F64 = 2,
  AIGEN_RAW_DATE = 3,
  AIGEN_RAW_DEC2 = 4,
  AIGEN_RAW_STR = 5
} aigen_raw_type;

typedef struct {
  const char *name;
  aigen_raw_type type;
  /* Zero-based field index in the headerless TSV row. Projection keeps only
   * requested fields in memory while still validating the row field count. */
  uint32_t field;
} aigen_raw_column;

#define AIGEN_RAW_MAX_COLUMNS 64u

#define AIGEN_RAW_SLICE_MAX_OFFSET ((UINT64_C(1) << 40) - 1u)
#define AIGEN_RAW_SLICE_MAX_LENGTH ((UINT32_C(1) << 24) - 1u)

typedef struct {
  uint64_t offset : 40;
  uint64_t length : 24;
} aigen_raw_slice;

static inline aigen_raw_slice aigen_raw_slice_make(uint64_t offset,
                                                   uint32_t length) {
  union {
    uint64_t packed;
    aigen_raw_slice slice;
  } value;
  value.packed = (offset & AIGEN_RAW_SLICE_MAX_OFFSET) |
                 ((uint64_t)(length & AIGEN_RAW_SLICE_MAX_LENGTH) << 40);
  return value.slice;
}

typedef struct aigen_raw_table aigen_raw_table;
typedef struct aigen_raw_tile_reader aigen_raw_tile_reader;

typedef struct {
  uint64_t rows;
  const char *base;
  const void *const *data;
  /* Mapped source length for bounded wide field loads. */
  uint64_t bytes;
  /* Compact lazy mode: row start offsets and column-field mapping replace
   * per-row slices for deferred columns; data[] for those columns is unused. */
  uint32_t compact_lazy;
  uint32_t field_count;
  const uint64_t *row_offsets;
  const uint8_t *column_field;
} aigen_raw_tile;

typedef struct {
  uint32_t column;
  aigen_raw_type type;
  void *target;
} aigen_raw_decode_target;

/* Row-level raw predicate callback: receives one slice per projected column
 * for the current input row and returns nonzero to keep the row. Kept rows are
 * compacted densely into the yielded tile; rejected rows allocate no slices. */
typedef int (*aigen_raw_row_filter_fn)(void *context, const char *base,
                                       const aigen_raw_slice *columns);

#define AIGEN_RAW_FILTER_MAX_LEAVES 32u

typedef enum {
  AIGEN_RAW_FILTER_EQ = 0,
  AIGEN_RAW_FILTER_NE = 1,
  AIGEN_RAW_FILTER_LT = 2,
  AIGEN_RAW_FILTER_LE = 3,
  AIGEN_RAW_FILTER_GT = 4,
  AIGEN_RAW_FILTER_GE = 5
} aigen_raw_filter_op;

typedef struct {
  uint8_t column;
  uint8_t type;
  uint8_t op;
  uint8_t reserved;
  int64_t constant;
} aigen_raw_filter_leaf;

/* Flat conjunction of numeric or date column-vs-constant comparisons,
 * evaluated directly over raw fields during the filtered tile scan. */
typedef struct {
  uint32_t leaf_count;
  aigen_raw_filter_leaf leaf[AIGEN_RAW_FILTER_MAX_LEAVES];
  /* Optional join-key runtime membership bitmap for streaming chain scans. */
  const uint64_t *runtime_bits;
  int64_t runtime_min;
  int64_t runtime_max;
  uint8_t runtime_active;
  uint8_t runtime_column;
} aigen_raw_filter;

int aigen_raw_open(const char *path, const aigen_raw_column *columns,
                   size_t column_count, uint32_t field_count,
                   aigen_raw_table **out, char *error, size_t error_capacity);
/* Projection at the lane boundary: skipped columns keep schema indices but do
 * not allocate values or parse/store their fields. */
int aigen_raw_open_skip(const char *path, const aigen_raw_column *columns,
                        size_t column_count, uint32_t field_count,
                        uint64_t skip_mask, aigen_raw_table **out,
                        char *error, size_t error_capacity);
void aigen_raw_close(aigen_raw_table *table);

/* Streaming tile reader for scan/filter fusion. One call fills reusable
 * column buffers with up to tile_rows rows; base stays mapped until close or
 * until the mapping is taken with aigen_raw_tile_take_table. */
typedef struct {
  void *context;
  void *(*acquire)(void *context, size_t bytes, char *error, size_t cap);
  void (*release)(void *context, void *block);
} aigen_raw_buffer_provider;

int aigen_raw_tile_open(const char *path, const aigen_raw_column *columns,
                        size_t column_count, uint32_t field_count,
                        uint32_t tile_rows, aigen_raw_tile_reader **out,
                        char *error, size_t error_capacity);
/* Same as tile_open, but the single scan buffer comes from the caller-owned
 * provider (for example a reusable buddy pool) and is released through the
 * provider at close. */
int aigen_raw_tile_open_provider(
    const char *path, const aigen_raw_column *columns, size_t column_count,
    uint32_t field_count, uint32_t tile_rows,
    const aigen_raw_buffer_provider *provider,
    aigen_raw_tile_reader **out, char *error, size_t error_capacity);
/* Returns 1 for a tile, 0 at end of file, -1 on a parse error. */
int aigen_raw_tile_next(aigen_raw_tile_reader *reader, aigen_raw_tile *tile,
                        char *error, size_t error_capacity);
uint64_t aigen_raw_tile_row_bound(const aigen_raw_tile_reader *reader);
uint64_t aigen_raw_tile_bytes(const aigen_raw_tile_reader *reader);
uint64_t aigen_raw_tile_consumed_bytes(const aigen_raw_tile_reader *reader);
/* Late materialization: columns selected by lazy_mask store raw field slices in
 * tile.data[column] instead of typed values. Eager fields still validate every
 * row; deferred fields decode and validate only selected rows. */
int aigen_raw_tile_set_lazy(aigen_raw_tile_reader *reader, uint64_t lazy_mask,
                            char *error, size_t error_capacity);
/* Compact lazy mode: deferred columns skip per-row slice stores and only row
 * start offsets are recorded; decode_selected locates those fields from the
 * mapped row bytes when rows are selected. */
int aigen_raw_tile_set_lazy_compact(aigen_raw_tile_reader *reader,
                                     uint64_t lazy_mask, char *error,
                                     size_t error_capacity);
int aigen_raw_tile_skip_columns(aigen_raw_tile_reader *reader,
                                uint64_t skip_mask, char *error,
                                size_t error_capacity);
/* Enables row-filtered tile scanning: every input row is still delimiter and
 * field-count checked, the callback selects rows, and only kept rows are
 * stored as dense slices in the returned tile. */
int aigen_raw_tile_set_row_filter(aigen_raw_tile_reader *reader,
                                  aigen_raw_row_filter_fn filter,
                                  void *context, char *error,
                                  size_t error_capacity);
int aigen_raw_tile_set_filter(aigen_raw_tile_reader *reader,
                              const aigen_raw_filter *filter, char *error,
                              size_t error_capacity);
uint64_t aigen_raw_tile_input_rows(const aigen_raw_tile_reader *reader);
int aigen_raw_tile_decode_selected(const aigen_raw_tile *tile,
                                   uint32_t column, aigen_raw_type type,
                                   const uint64_t *selected, uint64_t count,
                                   void *target, int sparse, char *error,
                                   size_t error_capacity);
/* Decode several deferred columns over one selected-row pass. In compact lazy
 * tiles each selected row is scanned once and every requested field decoded;
 * non-compact tiles fall back to per-column slice decode. */
int aigen_raw_tile_decode_selected_multi(
    const aigen_raw_tile *tile, const uint64_t *selected, uint64_t count,
    const aigen_raw_decode_target *targets, uint32_t target_count, int sparse,
    char *error, size_t error_capacity);
/* Strict single-field parse for raw-domain predicates. Returns 1 and the
 * exact typed value when the bytes match the tile reader's grammar. */
int aigen_raw_parse_scalar(aigen_raw_type type, const char *text,
                           uint32_t length, int64_t *out);
/* Detach the table metadata and file mapping so slices remain valid after the
 * reader is closed; caller owns the returned table and closes it normally. */
aigen_raw_table *aigen_raw_tile_take_table(aigen_raw_tile_reader *reader);
void aigen_raw_tile_close(aigen_raw_tile_reader *reader);

uint64_t aigen_raw_rows(const aigen_raw_table *table);
uint64_t aigen_raw_bytes(const aigen_raw_table *table);
const char *aigen_raw_base(const aigen_raw_table *table);
aigen_raw_type aigen_raw_type_of(const aigen_raw_table *table, size_t column);
const void *aigen_raw_data(const aigen_raw_table *table, size_t column);
const char *aigen_raw_name(const aigen_raw_table *table, size_t column);
const int32_t *aigen_raw_i32(const aigen_raw_table *table, size_t column);
const int32_t *aigen_raw_date(const aigen_raw_table *table, size_t column);
const int64_t *aigen_raw_i64(const aigen_raw_table *table, size_t column);
const int64_t *aigen_raw_dec2(const aigen_raw_table *table, size_t column);
const double *aigen_raw_f64(const aigen_raw_table *table, size_t column);
const aigen_raw_slice *aigen_raw_slices(const aigen_raw_table *table,
                                        size_t column);
const char *aigen_raw_text(const aigen_raw_table *table, size_t column,
                           uint64_t row, size_t *length);

#ifdef __cplusplus
}
#endif

#endif
