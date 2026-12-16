/* The generated kernel's ABI.
 *
 * One pointer in, one struct out. The struct is shared by the harness, the
 * reference aggregator and the generator, so column order and result layout
 * cannot drift: the generator reads the offsets from this struct with
 * `offsetof` instead of re-deriving them from an IR convention.
 */
#ifndef AIGEN_KERNEL_H
#define AIGEN_KERNEL_H

#include <stdint.h>

#include "aigen.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  /* inputs. Predicate thresholds are plan constants baked into the generated
   * code, so the ABI carries only the row count and the column pointers. */
  int64_t rows;
  int64_t column_count;
  const void *columns[AIGEN_MAX_COLUMNS];

  /* outputs */
  uint32_t group_count;
  uint32_t group_capacity;
  /* Open-domain grouping uses this as a 64-slot open-addressing table: keys[]
   * is 0 for an empty slot, sums/counts hold the accumulator. A closed-domain
   * plan leaves it zeroed and uses the arrays by group index. */
  uint32_t keys[AIGEN_MAX_GROUPS];
  double sums[AIGEN_MAX_GROUPS][AIGEN_MAX_AGGREGATES];
  uint64_t counts[AIGEN_MAX_GROUPS];
  uint8_t seen[AIGEN_MAX_GROUPS];
} aigen_kernel_io;

typedef void (*aigen_kernel_fn)(aigen_kernel_io *io);

#ifdef __cplusplus
}
#endif

#endif /* AIGEN_KERNEL_H */
