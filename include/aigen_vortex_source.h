/* Vortex-inspired lightweight columnar source vertical slice for Q6 compact
 * columns: 8K logical blocks with zone maps, frame-of-reference + bit-packed
 * segments, aligned segments, mmap zero-copy reads, block pruning and
 * compressed-domain predicate evaluation with late price decoding. */
#ifndef AIGEN_VORTEX_SOURCE_H
#define AIGEN_VORTEX_SOURCE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AIGEN_VORTEX_COLUMNS 4u
#define AIGEN_VORTEX_DEFAULT_BLOCK_ROWS 8192u

typedef struct {
  uint64_t rows;
  uint32_t blocks;
  uint64_t bytes;
} aigen_vortex_write_stats;

typedef struct {
  uint32_t ship_lo;
  uint32_t ship_hi;
  uint32_t quantity_lt;
  uint32_t discount_lo;
  uint32_t discount_hi;
} aigen_vortex_q6_plan;

typedef struct {
  uint64_t sum;
  uint64_t count;
  uint64_t blocks_total;
  uint64_t blocks_pruned;
  uint64_t rows_scanned;
  uint64_t rows_selected;
} aigen_vortex_result;

typedef struct aigen_vortex_reader aigen_vortex_reader;

aigen_vortex_q6_plan aigen_vortex_q6_plan_default(void);
int aigen_vortex_write_q6(const char *path, uint64_t rows,
                          const uint16_t *shipdate, const uint8_t *quantity,
                          const uint8_t *discount, const uint32_t *price,
                          uint32_t block_rows, aigen_vortex_write_stats *stats,
                          char *error, size_t cap);
int aigen_vortex_open(const char *path, aigen_vortex_reader **out, char *error,
                      size_t cap);
void aigen_vortex_close(aigen_vortex_reader *reader);
int aigen_vortex_scan_q6(aigen_vortex_reader *reader,
                         const aigen_vortex_q6_plan *plan,
                         aigen_vortex_result *result, char *error, size_t cap);
int aigen_vortex_read_q6(const aigen_vortex_reader *reader, uint16_t *shipdate,
                         uint8_t *quantity, uint8_t *discount, uint32_t *price,
                         char *error, size_t cap);

#ifdef __cplusplus
}
#endif

#endif
