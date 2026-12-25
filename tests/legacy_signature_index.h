/* Block-free row signature search index for raw string columns.
 *
 * The index is an optional superset prefilter learned from a raw TSV file:
 * each row stores a 128-bit Bloom signature of its 4-byte grams. Queries with
 * literal segments of at least five bytes can reject rows that cannot match
 * without touching captured text; candidates are still verified exactly.
 */
#ifndef AIGEN_SEARCH_INDEX_H
#define AIGEN_SEARCH_INDEX_H

#include <stddef.h>
#include <stdint.h>

#define AIGEN_SEARCH_INDEX_MAGIC "AISX0001"
#define AIGEN_SEARCH_INDEX_VERSION 1u
#define AIGEN_SEARCH_INDEX_SIGNATURE_BYTES 16u
#define AIGEN_SEARCH_INDEX_GRAM_BYTES 4u
#define AIGEN_SEARCH_INDEX_MIN_SEGMENT 5u

typedef struct {
  uint64_t lo;
  uint64_t hi;
} aigen_search_signature;

typedef struct legacy_signature_index legacy_signature_index;

int legacy_signature_index_build(const char *raw_path, uint32_t field_index,
                             uint32_t field_count, const char *index_path,
                             uint64_t *rows_out, uint64_t *raw_size_out,
                             char *error, size_t capacity);
int legacy_signature_index_open(const char *index_path, uint64_t expected_rows,
                            uint64_t expected_raw_size,
                            uint32_t expected_field_index,
                            uint32_t expected_field_count,
                            legacy_signature_index **out, char *error,
                            size_t capacity);
void legacy_signature_index_close(legacy_signature_index *index);
uint64_t legacy_signature_index_rows(const legacy_signature_index *index);
const aigen_search_signature *legacy_signature_index_signatures(
    const legacy_signature_index *index);
void legacy_signature_index_segment_mask(const char *segment, uint32_t length,
                                     aigen_search_signature *mask);

#endif
