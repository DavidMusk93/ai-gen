#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "aigen_rel.h"
#include "aigen_rel_policy.h"
#include "aigen_rel_exec.h"
#include "aigen_tsv_sink.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#if defined(__SSE2__)
#include <emmintrin.h>
#endif
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#include <immintrin.h>
#endif

#ifndef MADV_HUGEPAGE
#define MADV_HUGEPAGE 14
#endif
#define AIGEN_REL_HUGEPAGE_BYTES (2u << 20)

static void set_error(char *error, size_t capacity, const char *message) {
  if (error && capacity)
    snprintf(error, capacity, "%s", message);
}

void *aigen_rel_buffer_alloc(size_t bytes, int *mapped) {
  if (mapped)
    *mapped = 0;
  if (bytes == 0)
    return NULL;
  if (bytes >= AIGEN_REL_HUGEPAGE_BYTES) {
    void *pointer = mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (pointer != MAP_FAILED) {
      (void)madvise(pointer, bytes, MADV_HUGEPAGE);
      if (mapped)
        *mapped = 1;
      return pointer;
    }
  }
  return malloc(bytes);
}

void *aigen_rel_buffer_calloc(size_t bytes, int *mapped) {
  if (mapped)
    *mapped = 0;
  if (bytes == 0)
    return NULL;
  if (bytes >= AIGEN_REL_HUGEPAGE_BYTES) {
    void *pointer = mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (pointer != MAP_FAILED) {
      (void)madvise(pointer, bytes, MADV_HUGEPAGE);
      if (mapped)
        *mapped = 1;
      return pointer;
    }
  }
  return calloc(1, bytes);
}

void aigen_rel_buffer_free(void *pointer, size_t bytes, int mapped) {
  if (!pointer)
    return;
  if (mapped)
    (void)munmap(pointer, bytes);
  else
    free(pointer);
}

int64_t aigen_rel_date_year(int64_t days) {
  int64_t z = days + 719468;
  int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  unsigned doe = (unsigned)(z - era * 146097);
  unsigned yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
  int64_t year = (int64_t)yoe + era * 400;
  unsigned doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
  unsigned mp = (5u * doy + 2u) / 153u;
  int month = (int)mp + (mp < 10u ? 3 : -9);
  return year + (month <= 2 ? 1 : 0);
}

static int64_t like_backtrack(const char *text, uint32_t text_length,
                              const char *pattern, uint32_t pattern_length) {
  uint32_t text_index = 0, pattern_index = 0;
  uint32_t star = UINT32_MAX, match = 0;
  while (text_index < text_length) {
    if (pattern_index < pattern_length &&
        (pattern[pattern_index] == '_' ||
         pattern[pattern_index] == text[text_index])) {
      text_index++;
      pattern_index++;
    } else if (pattern_index < pattern_length &&
               pattern[pattern_index] == '%') {
      star = pattern_index++;
      match = text_index;
    } else if (star != UINT32_MAX) {
      pattern_index = star + 1u;
      text_index = ++match;
    } else {
      return 0;
    }
  }
  while (pattern_index < pattern_length && pattern[pattern_index] == '%')
    pattern_index++;
  return pattern_index == pattern_length;
}

static inline __attribute__((always_inline)) int like_match_literal(const char *candidate,
                                     const char *segment, uint32_t length) {
  uint32_t index = 0;
  while (index + 8u <= length) {
    uint64_t left, right;
    memcpy(&left, candidate + index, sizeof left);
    memcpy(&right, segment + index, sizeof right);
    if (left != right)
      return 0;
    index += 8u;
  }
  if (index + 4u <= length) {
    uint32_t left, right;
    memcpy(&left, candidate + index, sizeof left);
    memcpy(&right, segment + index, sizeof right);
    if (left != right)
      return 0;
    index += 4u;
  }
  if (index + 2u <= length) {
    uint16_t left, right;
    memcpy(&left, candidate + index, sizeof left);
    memcpy(&right, segment + index, sizeof right);
    if (left != right)
      return 0;
    index += 2u;
  }
  return index == length || candidate[index] == segment[index];
}

static const char *like_find_literal_core(const char *cursor, const char *limit,
                                          const char *text_start,
                                          const char *segment, uint32_t length) {
  if (length == 0)
    return cursor;
  if ((size_t)(limit - cursor) < length)
    return NULL;
  const char *search_end = limit - length + 1;
  unsigned char first = (unsigned char)segment[0];
#if defined(__SSE2__)
  __m128i needle = _mm_set1_epi8((char)first);
  while ((size_t)(search_end - cursor) >= 16u) {
    __m128i bytes = _mm_loadu_si128((const __m128i *)cursor);
    uint32_t mask = (uint32_t)_mm_movemask_epi8(
        _mm_cmpeq_epi8(bytes, needle));
    if (length >= 2u) {
      __m128i next_needle = _mm_set1_epi8((char)segment[1]);
      __m128i next_bytes =
          _mm_loadu_si128((const __m128i *)(cursor + 1));
      uint32_t next_mask = (uint32_t)_mm_movemask_epi8(
          _mm_cmpeq_epi8(next_bytes, next_needle));
      mask &= next_mask;
    }
    while (mask) {
      unsigned bit = (unsigned)__builtin_ctz(mask);
      const char *candidate = cursor + bit;
      if (length <= 2u ||
          like_match_literal(candidate + 2, segment + 2, length - 2))
        return candidate;
      mask &= mask - 1u;
    }
    cursor += 16u;
  }
  if (text_start && cursor < search_end &&
      (size_t)(search_end - text_start) >= 16u) {
    const char *tail = search_end - 16;
    __m128i bytes = _mm_loadu_si128((const __m128i *)tail);
    uint32_t mask = (uint32_t)_mm_movemask_epi8(
        _mm_cmpeq_epi8(bytes, needle));
    if (length >= 2u) {
      __m128i next_needle = _mm_set1_epi8((char)segment[1]);
      __m128i next_bytes =
          _mm_loadu_si128((const __m128i *)(tail + 1));
      mask &= (uint32_t)_mm_movemask_epi8(
          _mm_cmpeq_epi8(next_bytes, next_needle));
    }
    size_t min_bit = (size_t)(cursor - tail);
    if (min_bit != 0)
      mask &= ~((1u << min_bit) - 1u);
    while (mask) {
      unsigned bit = (unsigned)__builtin_ctz(mask);
      const char *candidate = tail + bit;
      if (length <= 2u ||
          like_match_literal(candidate + 2, segment + 2, length - 2))
        return candidate;
      mask &= mask - 1u;
    }
    return NULL;
  }
#endif
  while (cursor < search_end) {
    if ((unsigned char)*cursor == first &&
        (length == 1 ||
         like_match_literal(cursor + 1, segment + 1, length - 1)))
      return cursor;
    cursor++;
  }
  return NULL;
}

static const char *like_find_literal(const char *cursor, const char *limit,
                                     const char *segment, uint32_t length) {
  return like_find_literal_core(cursor, limit, NULL, segment, length);
}

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
__attribute__((target("avx2"))) static const char *like_find_literal_avx2(
    const char *cursor, const char *limit, const char *segment,
    uint32_t length) {
  if (length == 0)
    return cursor;
  if ((size_t)(limit - cursor) < length)
    return NULL;
  if (length == 1)
    return like_find_literal(cursor, limit, segment, length);
  const char *search_end = limit - length + 1;
  unsigned char first = (unsigned char)segment[0];
  __m256i needle = _mm256_set1_epi8((char)first);
  __m256i next_needle = _mm256_set1_epi8((char)segment[1]);
  while ((size_t)(search_end - cursor) >= 32u) {
    __m256i bytes = _mm256_loadu_si256((const __m256i *)cursor);
    uint32_t mask = (uint32_t)_mm256_movemask_epi8(
        _mm256_cmpeq_epi8(bytes, needle));
    __m256i next_bytes = _mm256_loadu_si256((const __m256i *)(cursor + 1));
    mask &= (uint32_t)_mm256_movemask_epi8(
        _mm256_cmpeq_epi8(next_bytes, next_needle));
    while (mask) {
      unsigned bit = (unsigned)__builtin_ctz(mask);
      const char *candidate = cursor + bit;
      if (like_match_literal(candidate + 2, segment + 2, length - 2))
        return candidate;
      mask &= mask - 1u;
    }
    cursor += 32u;
  }
  return like_find_literal(cursor, limit, segment, length);
}

static const char *like_find_literal_buffer(const char *cursor,
                                            const char *limit,
                                            const char *segment,
                                            uint32_t length) {
  static int avx2_state = -1;
  if (avx2_state < 0)
    avx2_state = __builtin_cpu_supports("avx2") ? 1 : 0;
  if (avx2_state && length >= 2u)
    return like_find_literal_avx2(cursor, limit, segment, length);
  return like_find_literal(cursor, limit, segment, length);
}
#else
static const char *like_find_literal_buffer(const char *cursor,
                                            const char *limit,
                                            const char *segment,
                                            uint32_t length) {
  return like_find_literal(cursor, limit, segment, length);
}
#endif

void aigen_rel_like_compile_pattern(const char *pattern,
                                    uint32_t pattern_length,
                                    aigen_rel_like_program *program) {
  memset(program, 0, sizeof(*program));
  if (!pattern)
    pattern = "";
  int has_percent = 0;
  for (uint32_t index = 0; index < pattern_length; ++index) {
    if (pattern[index] == '_') {
      program->flags = AIGEN_REL_LIKE_FALLBACK;
      return;
    }
    if (pattern[index] == '%')
      has_percent = 1;
  }
  if (!has_percent) {
    program->flags = AIGEN_REL_LIKE_EXACT;
    if (pattern_length > 0) {
      program->segment_count = 1;
      program->offset[0] = 0;
      program->length[0] = pattern_length;
    }
    return;
  }
  if (pattern_length > 0 && pattern[0] != '%')
    program->flags |= AIGEN_REL_LIKE_ANCHORED_START;
  if (pattern_length > 0 && pattern[pattern_length - 1] != '%')
    program->flags |= AIGEN_REL_LIKE_ANCHORED_END;
  uint32_t pattern_index = 0;
  while (pattern_index < pattern_length) {
    while (pattern_index < pattern_length && pattern[pattern_index] == '%')
      pattern_index++;
    if (pattern_index >= pattern_length)
      break;
    uint32_t segment_start = pattern_index;
    while (pattern_index < pattern_length && pattern[pattern_index] != '%')
      pattern_index++;
    if (program->segment_count >= AIGEN_REL_LIKE_MAX_SEGMENTS) {
      memset(program, 0, sizeof(*program));
      program->flags = AIGEN_REL_LIKE_FALLBACK;
      return;
    }
    uint32_t slot = program->segment_count++;
    program->offset[slot] = segment_start;
    program->length[slot] = pattern_index - segment_start;
  }
}

static inline int64_t like_program_match(const char *text,
                                         uint32_t text_length,
                                         const char *pattern,
                                         uint32_t pattern_length,
                                         const aigen_rel_like_program *program) {
  if (program->flags & AIGEN_REL_LIKE_FALLBACK)
    return like_backtrack(text, text_length, pattern, pattern_length);
  if (program->flags & AIGEN_REL_LIKE_EXACT)
    return text_length == pattern_length &&
           (pattern_length == 0 ||
            memcmp(text, pattern, pattern_length) == 0);
  const char *cursor = text;
  const char *limit = text + text_length;
  for (uint32_t slot = 0; slot < program->segment_count; ++slot) {
    const char *segment = pattern + program->offset[slot];
    uint32_t segment_length = program->length[slot];
    int first = slot == 0;
    int last = slot + 1u == program->segment_count;
    if (first && (program->flags & AIGEN_REL_LIKE_ANCHORED_START)) {
      if ((size_t)(limit - cursor) < segment_length ||
          memcmp(cursor, segment, segment_length) != 0)
        return 0;
      cursor += segment_length;
    } else if (last && (program->flags & AIGEN_REL_LIKE_ANCHORED_END)) {
      if ((size_t)(limit - cursor) < segment_length ||
          memcmp(limit - segment_length, segment, segment_length) != 0)
        return 0;
      cursor = limit;
    } else {
      const char *hit =
          like_find_literal_core(cursor, limit, text, segment, segment_length);
      if (!hit)
        return 0;
      cursor = hit + segment_length;
    }
  }
  return 1;
}

int64_t aigen_rel_like_program_bytes(const char *text, uint32_t text_length,
                                     const char *pattern,
                                     uint32_t pattern_length,
                                     const aigen_rel_like_program *program) {
  return like_program_match(text, text_length, pattern, pattern_length,
                            program);
}

static int like_buffer_route(const char *base,
                             const aigen_raw_slice *slices, uint64_t rows,
                             const char *pattern, uint32_t pattern_length,
                             const aigen_rel_like_program *program,
                             int negate, uint64_t *output_sel,
                             uint64_t *selected_out) {
  if (!base || !slices || rows < 8192 || !program ||
      (program->flags & AIGEN_REL_LIKE_FALLBACK) ||
      (program->flags & AIGEN_REL_LIKE_EXACT) || program->segment_count == 0)
    return 0;
  int has_unanchored = 0;
  for (uint32_t slot = 0; slot < program->segment_count; ++slot) {
    int anchored_start = slot == 0 &&
                         (program->flags & AIGEN_REL_LIKE_ANCHORED_START);
    int anchored_end = slot + 1u == program->segment_count &&
                       (program->flags & AIGEN_REL_LIKE_ANCHORED_END);
    if (!anchored_start && !anchored_end)
      has_unanchored = 1;
  }
  if (!has_unanchored)
    return 0;
  for (uint64_t row = 1; row < rows; ++row) {
    if (slices[row].offset <= slices[row - 1].offset)
      return 0;
  }
  uint64_t sample_rows = rows < 2048 ? rows : 2048;
  uint64_t sample_step = rows / sample_rows;
  if (sample_step == 0)
    sample_step = 1;
  uint32_t best_slot = 0;
  uint64_t best_hits = UINT64_MAX;
  uint32_t best_length = 0;
  for (uint32_t slot = 0; slot < program->segment_count; ++slot) {
    const char *segment = pattern + program->offset[slot];
    uint32_t segment_length = program->length[slot];
    if (segment_length == 0)
      continue;
    uint64_t hits = 0;
    for (uint64_t sample = 0; sample < sample_rows; ++sample) {
      uint64_t row = sample * sample_step;
      if (row >= rows)
        row = rows - 1;
      aigen_raw_slice slice = slices[row];
      if (like_find_literal(base + slice.offset,
                            base + slice.offset + slice.length, segment,
                            segment_length))
        hits++;
    }
    if (hits < best_hits ||
        (hits == best_hits && segment_length > best_length)) {
      best_slot = slot;
      best_hits = hits;
      best_length = segment_length;
    }
  }
  if (best_hits * 4u > sample_rows)
    return 0;
  const char *anchor = pattern + program->offset[best_slot];
  uint32_t anchor_length = program->length[best_slot];
  if (anchor_length == 0)
    return 0;
  uint64_t word_count = (rows + 63u) / 64u;
  if (word_count > (size_t)-1 / sizeof(uint64_t))
    return 0;
  uint64_t *matched = calloc((size_t)word_count, sizeof(uint64_t));
  if (!matched)
    return 0;
  const char *cursor = base + slices[0].offset;
  const char *limit =
      base + slices[rows - 1].offset + slices[rows - 1].length;
  uint64_t row_cursor = 0;
  uint64_t last_candidate = UINT64_MAX;
  while (cursor < limit) {
    const char *hit =
        like_find_literal_buffer(cursor, limit, anchor, anchor_length);
    if (!hit)
      break;
    uint64_t position = (uint64_t)(hit - base);
    while (row_cursor + 1u < rows &&
           slices[row_cursor + 1u].offset <= position)
      row_cursor++;
    aigen_raw_slice slice = slices[row_cursor];
    if (position >= slice.offset &&
        position + anchor_length <= (uint64_t)slice.offset + slice.length &&
        row_cursor != last_candidate) {
      last_candidate = row_cursor;
      if (like_program_match(base + slice.offset, slice.length, pattern,
                             pattern_length, program))
        matched[row_cursor >> 6] |= UINT64_C(1) << (row_cursor & 63u);
    }
    cursor = hit + 1;
  }
  uint64_t count = 0;
  uint64_t words = (rows + 63u) >> 6;
  for (uint64_t word = 0; word < words; ++word) {
    uint64_t bits = matched[word];
    if (negate)
      bits = ~bits;
    uint64_t row_base = word << 6;
    uint64_t remaining = rows - row_base;
    if (remaining < 64u)
      bits &= (UINT64_C(1) << remaining) - 1u;
    if (bits == ~UINT64_C(0)) {
      for (uint64_t index = 0; index < 64u; ++index)
        output_sel[count + index] = row_base + index;
      count += 64u;
      continue;
    }
    while (bits != 0) {
      unsigned bit = (unsigned)__builtin_ctzll(bits);
      output_sel[count++] = row_base + bit;
      bits &= bits - 1u;
    }
  }
  free(matched);
  *selected_out = count;
  return 1;
}

uint64_t aigen_rel_filter_like_rows(const char *base,
                                    const aigen_raw_slice *slices,
                                    uint64_t rows, const uint64_t *input_sel,
                                    const char *pattern,
                                    uint32_t pattern_length,
                                    const aigen_rel_like_program *program,
                                    int negate, uint64_t *output_sel) {
  if (!input_sel) {
    uint64_t selected = 0;
    if (like_buffer_route(base, slices, rows, pattern, pattern_length,
                          program, negate, output_sel, &selected))
      return selected;
  }
  uint64_t count = 0;
  for (uint64_t row = 0; row < rows; ++row) {
    uint64_t physical = input_sel ? input_sel[row] : row;
    aigen_raw_slice slice = slices[physical];
    int matched = (int)like_program_match(base + slice.offset, slice.length,
                                          pattern, pattern_length, program);
    if (negate)
      matched = !matched;
    output_sel[count] = physical;
    count += (uint64_t)(matched != 0);
  }
  return count;
}

int64_t aigen_rel_like_bytes(const char *text, uint32_t text_length,
                             const char *pattern, uint32_t pattern_length) {
  aigen_rel_like_program program;
  aigen_rel_like_compile_pattern(pattern, pattern_length, &program);
  return aigen_rel_like_program_bytes(text, text_length, pattern,
                                      pattern_length, &program);
}

size_t aigen_rel_type_width(aigen_rel_type type) {
  switch (type) {
  case AIGEN_REL_TYPE_I32:
  case AIGEN_REL_TYPE_DATE:
    return sizeof(int32_t);
  case AIGEN_REL_TYPE_I64:
  case AIGEN_REL_TYPE_DEC2:
  case AIGEN_REL_TYPE_DEC4:
  case AIGEN_REL_TYPE_DEC6:
    return sizeof(int64_t);
  case AIGEN_REL_TYPE_F64:
    return sizeof(double);
  case AIGEN_REL_TYPE_STR:
    return sizeof(aigen_raw_slice);
  }
  return 0;
}

static int type_valid(aigen_rel_type type) {
  return type >= AIGEN_REL_TYPE_I32 && type <= AIGEN_REL_TYPE_STR;
}

uint64_t aigen_rel_next_power_of_two(uint64_t value) {
  uint64_t result = 16;
  while (result < value && result <= (UINT64_MAX >> 1))
    result <<= 1;
  return result;
}

void aigen_rel_copy_cell(aigen_rel_type type, const void *source,
                         uint64_t source_row, void *target,
                         uint64_t target_row) {
  switch (type) {
  case AIGEN_REL_TYPE_I32:
  case AIGEN_REL_TYPE_DATE:
    ((int32_t *)target)[target_row] = ((const int32_t *)source)[source_row];
    break;
  case AIGEN_REL_TYPE_I64:
  case AIGEN_REL_TYPE_DEC2:
  case AIGEN_REL_TYPE_DEC4:
  case AIGEN_REL_TYPE_DEC6:
    ((int64_t *)target)[target_row] = ((const int64_t *)source)[source_row];
    break;
  case AIGEN_REL_TYPE_F64:
    ((double *)target)[target_row] = ((const double *)source)[source_row];
    break;
  case AIGEN_REL_TYPE_STR:
    ((aigen_raw_slice *)target)[target_row] =
        ((const aigen_raw_slice *)source)[source_row];
    break;
  }
}

int aigen_rel_table_alloc(aigen_rel_table *table, const aigen_rel_type *types,
                          uint32_t column_count, uint64_t capacity,
                          const char *const *bases, char *error,
                          size_t capacity_error) {
  memset(table, 0, sizeof(*table));
  if (column_count > AIGEN_REL_MAX_COLUMNS)
    return 0;
  table->column_count = column_count;
  table->capacity = capacity;
  for (uint32_t column = 0; column < column_count; ++column) {
    table->types[column] = types[column];
    table->base[column] = bases ? bases[column] : NULL;
    size_t width = aigen_rel_type_width(types[column]);
    if (width == 0) {
      set_error(error, capacity_error, "rel: unknown column type");
      aigen_rel_table_release(table, column_count);
      return 0;
    }
    if (capacity > (uint64_t)(SIZE_MAX / width)) {
      set_error(error, capacity_error, "rel: table allocation overflow");
      aigen_rel_table_release(table, column_count);
      return 0;
    }
    if (capacity > 0) {
      int mapped = 0;
      table->data[column] =
          aigen_rel_buffer_alloc((size_t)(capacity * width), &mapped);
      table->column_mapped[column] = (uint8_t)mapped;
      if (!table->data[column]) {
        set_error(error, capacity_error, "rel: allocation failed");
        aigen_rel_table_release(table, column_count);
        return 0;
      }
    }
  }
  table->rows = 0;
  return 1;
}

void aigen_rel_table_release_selection(aigen_rel_table *table) {
  if (!table)
    return;
  if (table->selection) {
    aigen_rel_buffer_free(
        table->selection,
        (size_t)(table->selection_capacity * sizeof(uint64_t)),
        table->selection_mapped);
    table->selection = NULL;
  }
  table->selection_capacity = 0;
  table->selection_mapped = 0;
}

void aigen_rel_table_release(aigen_rel_table *table, uint32_t column_count) {
  if (!table)
    return;
  for (uint32_t column = 0; column < column_count; ++column) {
    size_t width = aigen_rel_type_width(table->types[column]);
    aigen_rel_buffer_free(table->data[column],
                          (size_t)(table->capacity * width),
                          table->column_mapped[column]);
    table->data[column] = NULL;
    table->column_mapped[column] = 0;
  }
  aigen_rel_table_release_selection(table);
  table->capacity = 0;
  table->rows = 0;
}

/* ------------------------------------------------------------------------- */
/* Expression building and type checks                                       */

uint32_t aigen_rel_expr_column(aigen_rel_plan *plan, uint32_t column) {
  if (!plan || plan->expr_count >= AIGEN_REL_MAX_EXPRS)
    return AIGEN_REL_INVALID;
  uint32_t index = plan->expr_count++;
  memset(&plan->expr[index], 0, sizeof(plan->expr[index]));
  plan->expr[index].kind = AIGEN_REL_EXPR_COLUMN;
  plan->expr[index].column = column;
  plan->expr[index].left = AIGEN_REL_INVALID;
  plan->expr[index].right = AIGEN_REL_INVALID;
  return index;
}

uint32_t aigen_rel_expr_const_i64(aigen_rel_plan *plan, int64_t value) {
  if (!plan || plan->expr_count >= AIGEN_REL_MAX_EXPRS)
    return AIGEN_REL_INVALID;
  uint32_t index = plan->expr_count++;
  memset(&plan->expr[index], 0, sizeof(plan->expr[index]));
  plan->expr[index].kind = AIGEN_REL_EXPR_CONST_I64;
  plan->expr[index].value = value;
  plan->expr[index].left = AIGEN_REL_INVALID;
  plan->expr[index].right = AIGEN_REL_INVALID;
  return index;
}

uint32_t aigen_rel_expr_const_str(aigen_rel_plan *plan, const char *text,
                                  uint32_t length) {
  if (!plan || plan->expr_count >= AIGEN_REL_MAX_EXPRS)
    return AIGEN_REL_INVALID;
  uint32_t index = plan->expr_count++;
  memset(&plan->expr[index], 0, sizeof(plan->expr[index]));
  plan->expr[index].kind = AIGEN_REL_EXPR_CONST_STR;
  plan->expr[index].text = text;
  plan->expr[index].text_length = length;
  plan->expr[index].left = AIGEN_REL_INVALID;
  plan->expr[index].right = AIGEN_REL_INVALID;
  return index;
}

uint32_t aigen_rel_expr_binary(aigen_rel_plan *plan, aigen_rel_expr_kind kind,
                               uint32_t left, uint32_t right) {
  if (!plan || plan->expr_count >= AIGEN_REL_MAX_EXPRS)
    return AIGEN_REL_INVALID;
  uint32_t index = plan->expr_count++;
  memset(&plan->expr[index], 0, sizeof(plan->expr[index]));
  plan->expr[index].kind = kind;
  plan->expr[index].left = left;
  plan->expr[index].right = right;
  return index;
}

uint32_t aigen_rel_expr_unary(aigen_rel_plan *plan, aigen_rel_expr_kind kind,
                              uint32_t child) {
  return aigen_rel_expr_binary(plan, kind, child, AIGEN_REL_INVALID);
}

uint32_t aigen_rel_expr_substr(aigen_rel_plan *plan, uint32_t child,
                               int64_t start, uint32_t length) {
  if (!plan || plan->expr_count >= AIGEN_REL_MAX_EXPRS)
    return AIGEN_REL_INVALID;
  uint32_t index = plan->expr_count++;
  memset(&plan->expr[index], 0, sizeof(plan->expr[index]));
  plan->expr[index].kind = AIGEN_REL_EXPR_STR_SUBSTR;
  plan->expr[index].left = child;
  plan->expr[index].right = AIGEN_REL_INVALID;
  plan->expr[index].value = start;
  plan->expr[index].text_length = length;
  return index;
}

typedef enum {
  REL_KIND_I64 = 0,
  REL_KIND_F64 = 1,
  REL_KIND_STR = 2,
  REL_KIND_BOOL = 3
} rel_value_kind;

typedef struct {
  rel_value_kind kind;
  aigen_rel_type typed;
} rel_expr_info;

static int i64_compatible(rel_value_kind kind) {
  return kind == REL_KIND_I64 || kind == REL_KIND_BOOL;
}

static int expr_info(const aigen_rel_plan *plan, uint32_t index,
                     const aigen_rel_node *schema, int depth,
                     rel_expr_info *out, char *error, size_t capacity) {
  if (!plan || index >= plan->expr_count || depth > 32) {
    set_error(error, capacity, "rel: expression index out of range");
    return 0;
  }
  const aigen_rel_expr *expr = &plan->expr[index];
  rel_expr_info left = {0}, right = {0};
  switch (expr->kind) {
  case AIGEN_REL_EXPR_COLUMN:
    if (expr->column >= schema->out_count) {
      set_error(error, capacity, "rel: expression column out of range");
      return 0;
    }
    out->typed = schema->out_types[expr->column];
    switch (out->typed) {
    case AIGEN_REL_TYPE_I32:
    case AIGEN_REL_TYPE_I64:
    case AIGEN_REL_TYPE_DATE:
    case AIGEN_REL_TYPE_DEC2:
    case AIGEN_REL_TYPE_DEC4:
    case AIGEN_REL_TYPE_DEC6:
      out->kind = REL_KIND_I64;
      break;
    case AIGEN_REL_TYPE_F64:
      out->kind = REL_KIND_F64;
      break;
    case AIGEN_REL_TYPE_STR:
      out->kind = REL_KIND_STR;
      break;
    }
    return 1;
  case AIGEN_REL_EXPR_CONST_I64:
    out->kind = REL_KIND_I64;
    out->typed = AIGEN_REL_TYPE_I64;
    return 1;
  case AIGEN_REL_EXPR_CONST_STR:
    if (!expr->text && expr->text_length != 0) {
      set_error(error, capacity, "rel: null string literal");
      return 0;
    }
    out->kind = REL_KIND_STR;
    out->typed = AIGEN_REL_TYPE_STR;
    return 1;
  case AIGEN_REL_EXPR_ADD:
  case AIGEN_REL_EXPR_SUB:
  case AIGEN_REL_EXPR_MUL:
  case AIGEN_REL_EXPR_DIV_F64:
  case AIGEN_REL_EXPR_EQ:
  case AIGEN_REL_EXPR_NE:
  case AIGEN_REL_EXPR_LT:
  case AIGEN_REL_EXPR_LE:
  case AIGEN_REL_EXPR_GT:
  case AIGEN_REL_EXPR_GE:
  case AIGEN_REL_EXPR_AND:
  case AIGEN_REL_EXPR_OR:
  case AIGEN_REL_EXPR_STR_STARTS:
  case AIGEN_REL_EXPR_STR_ENDS:
    if (expr->left == AIGEN_REL_INVALID || expr->right == AIGEN_REL_INVALID ||
        expr->left >= index || expr->right >= index) {
      set_error(error, capacity, "rel: non-topological expression");
      return 0;
    }
    if (!expr_info(plan, expr->left, schema, depth + 1, &left, error,
                   capacity) ||
        !expr_info(plan, expr->right, schema, depth + 1, &right, error,
                   capacity))
      return 0;
    if (expr->kind == AIGEN_REL_EXPR_ADD || expr->kind == AIGEN_REL_EXPR_SUB ||
        expr->kind == AIGEN_REL_EXPR_MUL) {
      if (!i64_compatible(left.kind) || !i64_compatible(right.kind)) {
        set_error(error, capacity, "rel: arithmetic requires integer operands");
        return 0;
      }
      out->kind = REL_KIND_I64;
      out->typed = AIGEN_REL_TYPE_I64;
      return 1;
    }
    if (expr->kind == AIGEN_REL_EXPR_DIV_F64) {
      if (!i64_compatible(left.kind) || !i64_compatible(right.kind)) {
        set_error(error, capacity, "rel: division requires integer operands");
        return 0;
      }
      out->kind = REL_KIND_F64;
      out->typed = AIGEN_REL_TYPE_F64;
      return 1;
    }
    if (expr->kind == AIGEN_REL_EXPR_STR_STARTS ||
        expr->kind == AIGEN_REL_EXPR_STR_ENDS) {
      if (left.kind != REL_KIND_STR || right.kind != REL_KIND_STR ||
          plan->expr[expr->right].kind != AIGEN_REL_EXPR_CONST_STR) {
        set_error(error, capacity, "rel: string prefix/suffix requires literal");
        return 0;
      }
      out->kind = REL_KIND_BOOL;
      out->typed = AIGEN_REL_TYPE_I64;
      return 1;
    }
    if (expr->kind == AIGEN_REL_EXPR_AND || expr->kind == AIGEN_REL_EXPR_OR) {
      if (left.kind != REL_KIND_BOOL || right.kind != REL_KIND_BOOL) {
        set_error(error, capacity, "rel: boolean operands required");
        return 0;
      }
      out->kind = REL_KIND_BOOL;
      out->typed = AIGEN_REL_TYPE_I64;
      return 1;
    }
    if (left.kind != right.kind) {
      set_error(error, capacity, "rel: comparison type mismatch");
      return 0;
    }
    if (left.kind == REL_KIND_BOOL) {
      set_error(error, capacity, "rel: comparison of boolean values");
      return 0;
    }
    if (left.kind == REL_KIND_STR &&
        expr->kind != AIGEN_REL_EXPR_EQ && expr->kind != AIGEN_REL_EXPR_NE) {
      set_error(error, capacity, "rel: ordered string comparison unsupported");
      return 0;
    }
    out->kind = REL_KIND_BOOL;
    out->typed = AIGEN_REL_TYPE_I64;
    return 1;
  case AIGEN_REL_EXPR_NOT:
    if (expr->left == AIGEN_REL_INVALID || expr->left >= index ||
        !expr_info(plan, expr->left, schema, depth + 1, &left, error,
                   capacity))
      return 0;
    if (left.kind != REL_KIND_BOOL) {
      set_error(error, capacity, "rel: NOT requires boolean operand");
      return 0;
    }
    out->kind = REL_KIND_BOOL;
    out->typed = AIGEN_REL_TYPE_I64;
    return 1;
  case AIGEN_REL_EXPR_DATE_YEAR:
    if (expr->left == AIGEN_REL_INVALID || expr->left >= index ||
        !expr_info(plan, expr->left, schema, depth + 1, &left, error,
                   capacity))
      return 0;
    if (!i64_compatible(left.kind)) {
      set_error(error, capacity, "rel: DATE_YEAR requires date operand");
      return 0;
    }
    out->kind = REL_KIND_I64;
    out->typed = AIGEN_REL_TYPE_I64;
    return 1;
  case AIGEN_REL_EXPR_STR_SUBSTR:
    if (expr->left == AIGEN_REL_INVALID || expr->left >= index ||
        !expr_info(plan, expr->left, schema, depth + 1, &left, error,
                   capacity))
      return 0;
    if (left.kind != REL_KIND_STR || expr->value < 0) {
      set_error(error, capacity,
                "rel: substring requires string operand and offset");
      return 0;
    }
    out->kind = REL_KIND_STR;
    out->typed = AIGEN_REL_TYPE_STR;
    return 1;
  case AIGEN_REL_EXPR_STR_LIKE:
    if (expr->left == AIGEN_REL_INVALID || expr->right == AIGEN_REL_INVALID ||
        expr->left >= index || expr->right >= index) {
      set_error(error, capacity, "rel: non-topological expression");
      return 0;
    }
    if (!expr_info(plan, expr->left, schema, depth + 1, &left, error,
                   capacity) ||
        !expr_info(plan, expr->right, schema, depth + 1, &right, error,
                   capacity))
      return 0;
    if (left.kind != REL_KIND_STR || right.kind != REL_KIND_STR ||
        plan->expr[expr->right].kind != AIGEN_REL_EXPR_CONST_STR) {
      set_error(error, capacity, "rel: LIKE requires literal pattern");
      return 0;
    }
    out->kind = REL_KIND_BOOL;
    out->typed = AIGEN_REL_TYPE_I64;
    return 1;
  }
  set_error(error, capacity, "rel: unknown expression kind");
  return 0;
}

static int check_predicate(const aigen_rel_plan *plan, uint32_t index,
                           const aigen_rel_node *schema, char *error,
                           size_t capacity) {
  rel_expr_info info = {0};
  if (index == AIGEN_REL_INVALID ||
      !expr_info(plan, index, schema, 0, &info, error, capacity))
    return 0;
  if (info.kind != REL_KIND_BOOL) {
    set_error(error, capacity, "rel: predicate must be boolean");
    return 0;
  }
  return 1;
}

static int check_fixed_key(const aigen_rel_plan *plan, uint32_t index,
                           const aigen_rel_node *schema, rel_expr_info *info,
                           char *error, size_t capacity) {
  if (index == AIGEN_REL_INVALID ||
      !expr_info(plan, index, schema, 0, info, error, capacity))
    return 0;
  if (info->kind != REL_KIND_I64) {
    set_error(error, capacity, "rel: key must be a fixed integer expression");
    return 0;
  }
  return 1;
}

#define REL_OPT_MAX_TERMS 8u
#define REL_OPT_MAX_LITS 8u

typedef struct {
  uint32_t lits[REL_OPT_MAX_LITS];
  uint32_t count;
} rel_opt_term;

typedef struct {
  rel_opt_term terms[REL_OPT_MAX_TERMS];
  uint32_t count;
} rel_opt_dnf;

static int rel_opt_build_dnf(const aigen_rel_plan *plan, uint32_t expr_index,
                             rel_opt_dnf *out) {
  memset(out, 0, sizeof(*out));
  const aigen_rel_expr *expr = &plan->expr[expr_index];
  if (expr->kind != AIGEN_REL_EXPR_AND && expr->kind != AIGEN_REL_EXPR_OR) {
    out->count = 1;
    out->terms[0].count = 1;
    out->terms[0].lits[0] = expr_index;
    return 1;
  }
  rel_opt_dnf left, right;
  if (!rel_opt_build_dnf(plan, expr->left, &left) ||
      !rel_opt_build_dnf(plan, expr->right, &right))
    return 0;
  if (expr->kind == AIGEN_REL_EXPR_OR) {
    if (left.count + right.count > REL_OPT_MAX_TERMS)
      return 0;
    for (uint32_t i = 0; i < left.count; ++i)
      out->terms[out->count++] = left.terms[i];
    for (uint32_t i = 0; i < right.count; ++i)
      out->terms[out->count++] = right.terms[i];
    return 1;
  }
  if (left.count * right.count > REL_OPT_MAX_TERMS)
    return 0;
  for (uint32_t a = 0; a < left.count; ++a) {
    for (uint32_t b = 0; b < right.count; ++b) {
      rel_opt_term *term = &out->terms[out->count++];
      uint32_t left_count = left.terms[a].count;
      uint32_t right_count = right.terms[b].count;
      if (left_count + right_count > REL_OPT_MAX_LITS)
        return 0;
      term->count = left_count + right_count;
      for (uint32_t i = 0; i < left_count; ++i)
        term->lits[i] = left.terms[a].lits[i];
      for (uint32_t i = 0; i < right_count; ++i)
        term->lits[left_count + i] = right.terms[b].lits[i];
    }
  }
  return 1;
}

static uint32_t rel_opt_expr_sides(const aigen_rel_plan *plan,
                                   uint32_t expr_index,
                                   const aigen_rel_node *join) {
  const aigen_rel_expr *expr = &plan->expr[expr_index];
  if (expr->kind == AIGEN_REL_EXPR_COLUMN)
    return 1u << join->u.join.out_side[expr->column];
  uint32_t sides = 0;
  if (expr->left != AIGEN_REL_INVALID)
    sides |= rel_opt_expr_sides(plan, expr->left, join);
  if (expr->right != AIGEN_REL_INVALID)
    sides |= rel_opt_expr_sides(plan, expr->right, join);
  return sides;
}

static uint32_t rel_opt_clone_expr(aigen_rel_plan *plan, uint32_t expr_index,
                                   const aigen_rel_node *join, uint32_t side) {
  if (plan->expr_count >= AIGEN_REL_MAX_EXPRS)
    return AIGEN_REL_INVALID;
  aigen_rel_expr copy = plan->expr[expr_index];
  if (copy.kind == AIGEN_REL_EXPR_COLUMN) {
    copy.column = join->u.join.out_column[copy.column];
  } else {
    if (copy.left != AIGEN_REL_INVALID) {
      copy.left = rel_opt_clone_expr(plan, copy.left, join, side);
      if (copy.left == AIGEN_REL_INVALID)
        return AIGEN_REL_INVALID;
    }
    if (copy.right != AIGEN_REL_INVALID) {
      copy.right = rel_opt_clone_expr(plan, copy.right, join, side);
      if (copy.right == AIGEN_REL_INVALID)
        return AIGEN_REL_INVALID;
    }
  }
  if (plan->expr_count >= AIGEN_REL_MAX_EXPRS)
    return AIGEN_REL_INVALID;
  uint32_t index = plan->expr_count++;
  plan->expr[index] = copy;
  return index;
}

static int rel_opt_term_has_side(const aigen_rel_plan *plan,
                                 const rel_opt_term *term,
                                 const aigen_rel_node *join, uint32_t side) {
  for (uint32_t i = 0; i < term->count; ++i)
    if (rel_opt_expr_sides(plan, term->lits[i], join) == (1u << side))
      return 1;
  return 0;
}

static uint32_t rel_opt_build_side(aigen_rel_plan *plan,
                                   const rel_opt_dnf *dnf,
                                   const aigen_rel_node *join, uint32_t side) {
  uint32_t result = AIGEN_REL_INVALID;
  for (uint32_t t = 0; t < dnf->count; ++t) {
    const rel_opt_term *term = &dnf->terms[t];
    uint32_t term_pred = AIGEN_REL_INVALID;
    for (uint32_t i = 0; i < term->count; ++i) {
      if (rel_opt_expr_sides(plan, term->lits[i], join) != (1u << side))
        continue;
      uint32_t cloned = rel_opt_clone_expr(plan, term->lits[i], join, side);
      if (cloned == AIGEN_REL_INVALID)
        return AIGEN_REL_INVALID;
      if (term_pred == AIGEN_REL_INVALID) {
        term_pred = cloned;
      } else {
        term_pred = aigen_rel_expr_binary(plan, AIGEN_REL_EXPR_AND,
                                          term_pred, cloned);
        if (term_pred == AIGEN_REL_INVALID)
          return AIGEN_REL_INVALID;
      }
    }
    if (term_pred == AIGEN_REL_INVALID)
      return AIGEN_REL_INVALID;
    if (result == AIGEN_REL_INVALID) {
      result = term_pred;
    } else {
      result = aigen_rel_expr_binary(plan, AIGEN_REL_EXPR_OR, result,
                                     term_pred);
      if (result == AIGEN_REL_INVALID)
        return AIGEN_REL_INVALID;
    }
  }
  return result;
}

static int rel_opt_has_cross_side_filter(const aigen_rel_plan *plan) {
  for (uint32_t index = 0; index < plan->node_count; ++index) {
    const aigen_rel_node *node = &plan->node[index];
    if (node->kind != AIGEN_REL_NODE_FILTER)
      continue;
    uint32_t input = node->u.filter.input;
    if (input >= plan->node_count ||
        plan->node[input].kind != AIGEN_REL_NODE_JOIN ||
        plan->node[input].u.join.kind != AIGEN_REL_JOIN_INNER)
      continue;
    const aigen_rel_node *join = &plan->node[input];
    rel_opt_dnf dnf;
    if (!rel_opt_build_dnf(plan, node->u.filter.predicate, &dnf))
      continue;
    for (uint32_t t = 0; t < dnf.count; ++t)
      if (rel_opt_term_has_side(plan, &dnf.terms[t], join, 0) &&
          rel_opt_term_has_side(plan, &dnf.terms[t], join, 1))
        return 1;
  }
  return 0;
}

static uint32_t rel_opt_insert_filter(aigen_rel_plan *plan, uint32_t source,
                                      uint32_t predicate, uint8_t *done) {
  uint32_t old_count = plan->node_count;
  uint32_t position = source + 1u;
  memmove(&plan->node[position + 1u], &plan->node[position],
          (size_t)(old_count - position) * sizeof(plan->node[0]));
  if (done)
    memmove(&done[position + 1u], &done[position],
            (size_t)(old_count - position));
  if (plan->root >= position)
    plan->root++;
  for (uint32_t index = 0; index <= old_count; ++index) {
    aigen_rel_node *node = &plan->node[index];
    switch (node->kind) {
    case AIGEN_REL_NODE_FILTER:
      if (node->u.filter.input >= position)
        node->u.filter.input++;
      break;
    case AIGEN_REL_NODE_PROJECT:
      if (node->u.project.input >= position)
        node->u.project.input++;
      break;
    case AIGEN_REL_NODE_JOIN:
      if (node->u.join.left >= position)
        node->u.join.left++;
      if (node->u.join.right >= position)
        node->u.join.right++;
      break;
    case AIGEN_REL_NODE_GROUP:
      if (node->u.group.input >= position)
        node->u.group.input++;
      break;
    case AIGEN_REL_NODE_TOPN:
      if (node->u.topn.input >= position)
        node->u.topn.input++;
      break;
    default:
      break;
    }
  }
  const aigen_rel_node *schema = &plan->node[source];
  aigen_rel_node *filter = &plan->node[position];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = source;
  filter->u.filter.predicate = predicate;
  filter->out_count = schema->out_count;
  for (uint32_t c = 0; c < schema->out_count; ++c) {
    filter->out_types[c] = schema->out_types[c];
    filter->out_names[c] = schema->out_names[c];
  }
  plan->node_count = old_count + 1u;
  if (done)
    done[position] = 0;
  return position;
}

static int rel_opt_push_filter(aigen_rel_plan *plan, uint32_t filter_index,
                               uint8_t *done) {
  aigen_rel_node *filter = &plan->node[filter_index];
  uint32_t join_index = filter->u.filter.input;
  if (join_index >= plan->node_count ||
      plan->node[join_index].kind != AIGEN_REL_NODE_JOIN ||
      plan->node[join_index].u.join.kind != AIGEN_REL_JOIN_INNER)
    return 0;
  rel_opt_dnf dnf;
  if (!rel_opt_build_dnf(plan, filter->u.filter.predicate, &dnf))
    return 0;
  const aigen_rel_node *join = &plan->node[join_index];
  uint32_t left_pred = rel_opt_build_side(plan, &dnf, join, 0);
  uint32_t right_pred = rel_opt_build_side(plan, &dnf, join, 1);
  uint32_t left_source = plan->node[join_index].u.join.left;
  uint32_t right_source = plan->node[join_index].u.join.right;
  if (left_pred != AIGEN_REL_INVALID &&
      plan->node[left_source].kind == AIGEN_REL_NODE_SCAN)
    left_pred = AIGEN_REL_INVALID;
  if (right_pred != AIGEN_REL_INVALID &&
      plan->node[right_source].kind == AIGEN_REL_NODE_SCAN)
    right_pred = AIGEN_REL_INVALID;
  if (left_pred == AIGEN_REL_INVALID && right_pred == AIGEN_REL_INVALID)
    return 0;
  uint32_t added = (left_pred != AIGEN_REL_INVALID ? 1u : 0u) +
                   (right_pred != AIGEN_REL_INVALID ? 1u : 0u);
  if (plan->node_count + added > AIGEN_REL_MAX_NODES)
    return 0;
  uint32_t new_left = AIGEN_REL_INVALID;
  uint32_t new_right = AIGEN_REL_INVALID;
  if (left_pred != AIGEN_REL_INVALID) {
    uint32_t position = left_source + 1u;
    new_left = rel_opt_insert_filter(plan, left_source, left_pred, done);
    if (right_source >= position)
      right_source++;
    if (join_index >= position)
      join_index++;
  }
  if (right_pred != AIGEN_REL_INVALID) {
    uint32_t position = right_source + 1u;
    new_right = rel_opt_insert_filter(plan, right_source, right_pred, done);
    if (new_left != AIGEN_REL_INVALID && new_left >= position)
      new_left++;
    if (join_index >= position)
      join_index++;
  }
  if (new_left != AIGEN_REL_INVALID)
    plan->node[join_index].u.join.left = new_left;
  if (new_right != AIGEN_REL_INVALID)
    plan->node[join_index].u.join.right = new_right;
  return 1;
}

static int rel_opt_pushdown(aigen_rel_plan *plan) {
  if (!rel_opt_has_cross_side_filter(plan))
    return 0;
  uint8_t done[AIGEN_REL_MAX_NODES] = {0};
  int changed_any = 0;
  for (;;) {
    int changed = 0;
    for (uint32_t index = 0; index < plan->node_count; ++index) {
      if (plan->node[index].kind != AIGEN_REL_NODE_FILTER || done[index])
        continue;
      done[index] = 1;
      if (rel_opt_push_filter(plan, index, done)) {
        changed = 1;
        changed_any = 1;
        break;
      }
    }
    if (!changed)
      break;
  }
  return changed_any;
}

static int rel_validate_plan(aigen_rel_plan *plan, char *error,
                             size_t capacity) {
  if (!plan || plan->node_count == 0 ||
      plan->node_count > AIGEN_REL_MAX_NODES ||
      plan->expr_count > AIGEN_REL_MAX_EXPRS || plan->root >= plan->node_count) {
    set_error(error, capacity, "rel: invalid plan shape");
    return 0;
  }
  for (uint32_t index = 0; index < plan->node_count; ++index) {
    aigen_rel_node *node = &plan->node[index];
    switch (node->kind) {
    case AIGEN_REL_NODE_SCAN: {
      if (node->u.scan.column_count == 0 ||
          node->u.scan.column_count > AIGEN_REL_MAX_COLUMNS ||
          node->u.scan.field_count == 0 || node->u.scan.field_count > 64 ||
          !node->u.scan.path) {
        set_error(error, capacity, "rel: invalid scan descriptor");
        return 0;
      }
      for (uint32_t a = 0; a < node->u.scan.column_count; ++a) {
        if (node->u.scan.columns[a].field >= node->u.scan.field_count ||
            !type_valid(node->u.scan.columns[a].type)) {
          set_error(error, capacity, "rel: invalid scan column");
          return 0;
        }
        for (uint32_t b = 0; b < a; ++b)
          if (node->u.scan.columns[b].field ==
              node->u.scan.columns[a].field) {
            set_error(error, capacity, "rel: duplicate scan field mapping");
            return 0;
          }
      }
      node->out_count = node->u.scan.column_count;
      for (uint32_t a = 0; a < node->out_count; ++a) {
        node->out_types[a] = node->u.scan.columns[a].type;
        node->out_names[a] =
            node->u.scan.columns[a].name ? node->u.scan.columns[a].name
                                         : "column";
      }
      break;
    }
    case AIGEN_REL_NODE_FILTER: {
      uint32_t input = node->u.filter.input;
      if (input >= index) {
        set_error(error, capacity, "rel: filter input is not earlier");
        return 0;
      }
      const aigen_rel_node *source = &plan->node[input];
      node->out_count = source->out_count;
      for (uint32_t c = 0; c < node->out_count; ++c) {
        node->out_types[c] = source->out_types[c];
        node->out_names[c] = source->out_names[c];
      }
      if (!check_predicate(plan, node->u.filter.predicate, source, error,
                           capacity))
        return 0;
      break;
    }
    case AIGEN_REL_NODE_PROJECT: {
      uint32_t input = node->u.project.input;
      if (input >= index || node->u.project.count == 0 ||
          node->u.project.count > AIGEN_REL_MAX_COLUMNS) {
        set_error(error, capacity, "rel: invalid project descriptor");
        return 0;
      }
      const aigen_rel_node *source = &plan->node[input];
      node->out_count = node->u.project.count;
      for (uint32_t c = 0; c < node->out_count; ++c) {
        uint32_t expr = node->u.project.expr[c];
        rel_expr_info info = {0};
        if (expr == AIGEN_REL_INVALID ||
            !expr_info(plan, expr, source, 0, &info, error, capacity))
          return 0;
        if (info.kind == REL_KIND_BOOL ||
            (info.kind == REL_KIND_STR &&
             plan->expr[expr].kind != AIGEN_REL_EXPR_COLUMN &&
             plan->expr[expr].kind != AIGEN_REL_EXPR_STR_SUBSTR)) {
          set_error(error, capacity, "rel: unsupported project expression");
          return 0;
        }
        node->out_types[c] = info.typed;
        node->out_names[c] =
            plan->expr[expr].kind == AIGEN_REL_EXPR_COLUMN
                ? source->out_names[plan->expr[expr].column]
                : "expr";
      }
      break;
    }
    case AIGEN_REL_NODE_JOIN: {
      uint32_t left = node->u.join.left, right = node->u.join.right;
      if (left >= index || right >= index || left == right) {
        set_error(error, capacity, "rel: join inputs are not distinct earlier");
        return 0;
      }
      const aigen_rel_node *left_node = &plan->node[left];
      const aigen_rel_node *right_node = &plan->node[right];
      if (node->u.join.kind != AIGEN_REL_JOIN_INNER &&
          node->u.join.kind != AIGEN_REL_JOIN_SEMI &&
          node->u.join.kind != AIGEN_REL_JOIN_ANTI &&
          node->u.join.kind != AIGEN_REL_JOIN_LEFT) {
        set_error(error, capacity, "rel: unknown join kind");
        return 0;
      }
      if (node->u.join.key_count == 0 ||
          node->u.join.key_count > AIGEN_REL_MAX_KEYS) {
        set_error(error, capacity, "rel: join key count invalid");
        return 0;
      }
      for (uint32_t k = 0; k < node->u.join.key_count; ++k) {
        rel_expr_info left_info = {0}, right_info = {0};
        if (!check_fixed_key(plan, node->u.join.left_key[k], left_node,
                             &left_info, error, capacity) ||
            !check_fixed_key(plan, node->u.join.right_key[k], right_node,
                             &right_info, error, capacity))
          return 0;
      }
      if (node->u.join.kind == AIGEN_REL_JOIN_INNER ||
          node->u.join.kind == AIGEN_REL_JOIN_LEFT) {
        if (node->u.join.map_count == 0 ||
            node->u.join.map_count > AIGEN_REL_MAX_COLUMNS) {
          set_error(error, capacity, "rel: join output mapping invalid");
          return 0;
        }
        node->out_count = node->u.join.map_count;
        for (uint32_t c = 0; c < node->out_count; ++c) {
          uint8_t side = node->u.join.out_side[c];
          uint16_t column = node->u.join.out_column[c];
          const aigen_rel_node *source =
              side == 0 ? left_node : (side == 1 ? right_node : NULL);
          if (!source || column >= source->out_count) {
            set_error(error, capacity, "rel: join output column invalid");
            return 0;
          }
          node->out_types[c] = source->out_types[column];
          node->out_names[c] = source->out_names[column];
        }
      } else {
        if (node->u.join.map_count != 0) {
          set_error(error, capacity, "rel: semi/anti join has no output map");
          return 0;
        }
        node->out_count = left_node->out_count;
        for (uint32_t c = 0; c < node->out_count; ++c) {
          node->out_types[c] = left_node->out_types[c];
          node->out_names[c] = left_node->out_names[c];
        }
      }
      break;
    }
    case AIGEN_REL_NODE_GROUP: {
      uint32_t input = node->u.group.input;
      if (input >= index ||
          node->u.group.group_count > AIGEN_REL_MAX_GROUP_KEYS ||
          node->u.group.aggregate_count > AIGEN_REL_MAX_AGGS ||
          node->u.group.group_count + node->u.group.aggregate_count == 0 ||
          node->u.group.group_count + node->u.group.aggregate_count >
              AIGEN_REL_MAX_COLUMNS) {
        set_error(error, capacity, "rel: invalid group descriptor");
        return 0;
      }
      const aigen_rel_node *source = &plan->node[input];
      uint32_t out = 0;
      for (uint32_t k = 0; k < node->u.group.group_count; ++k) {
        uint32_t key = node->u.group.group_key[k];
        rel_expr_info info = {0};
        if (key == AIGEN_REL_INVALID ||
            !expr_info(plan, key, source, 0, &info, error, capacity))
          return 0;
        const aigen_rel_expr *key_expr = &plan->expr[key];
        if (info.kind == REL_KIND_STR) {
          if (key_expr->kind != AIGEN_REL_EXPR_COLUMN &&
              key_expr->kind != AIGEN_REL_EXPR_STR_SUBSTR) {
            set_error(error, capacity,
                      "rel: unsupported string group key expression");
            return 0;
          }
          node->out_types[out] = AIGEN_REL_TYPE_STR;
          node->out_names[out] =
              key_expr->kind == AIGEN_REL_EXPR_COLUMN
                  ? source->out_names[key_expr->column]
                  : "group";
        } else {
          if (info.kind != REL_KIND_I64) {
            set_error(error, capacity,
                      "rel: group key must be fixed integer or string column");
            return 0;
          }
          node->out_types[out] = info.typed;
          node->out_names[out] =
              key_expr->kind == AIGEN_REL_EXPR_COLUMN
                  ? source->out_names[key_expr->column]
                  : "group";
        }
        out++;
      }
      for (uint32_t a = 0; a < node->u.group.aggregate_count; ++a) {
        const aigen_rel_agg_kind kind = node->u.group.aggregate[a].kind;
        uint32_t expr = node->u.group.aggregate[a].expr;
        if (kind < AIGEN_REL_AGG_COUNT || kind > AIGEN_REL_AGG_MAX) {
          set_error(error, capacity, "rel: unknown aggregate kind");
          return 0;
        }
        if (kind == AIGEN_REL_AGG_COUNT) {
          if (expr != AIGEN_REL_INVALID) {
            set_error(error, capacity,
                      "rel: COUNT takes no argument in this plan contract");
            return 0;
          }
          node->out_types[out] = AIGEN_REL_TYPE_I64;
        } else {
          rel_expr_info info = {0};
          if (expr == AIGEN_REL_INVALID ||
              !expr_info(plan, expr, source, 0, &info, error, capacity))
            return 0;
          const aigen_rel_type override =
              node->u.group.aggregate[a].result_type;
          if (kind == AIGEN_REL_AGG_SUM) {
            if (!i64_compatible(info.kind)) {
              set_error(error, capacity,
                        "rel: SUM requires integer or boolean argument");
              return 0;
            }
            if (override == AIGEN_REL_TYPE_DEC2 ||
                override == AIGEN_REL_TYPE_DEC4 ||
                override == AIGEN_REL_TYPE_DEC6)
              node->out_types[out] = override;
            else if (override == 0 || override == AIGEN_REL_TYPE_I64)
              node->out_types[out] = AIGEN_REL_TYPE_I64;
            else {
              set_error(error, capacity,
                        "rel: unsupported SUM result decimal scale");
              return 0;
            }
          } else {
            if (info.kind != REL_KIND_I64 || override != 0) {
              set_error(error, capacity,
                        "rel: MIN/MAX requires fixed integer argument");
              return 0;
            }
            node->out_types[out] = info.typed;
          }
        }
        node->out_names[out] =
            node->u.group.aggregate[a].name ? node->u.group.aggregate[a].name
                                            : "agg";
        out++;
      }
      node->out_count = out;
      break;
    }
    case AIGEN_REL_NODE_TOPN: {
      uint32_t input = node->u.topn.input;
      if (input >= index || node->u.topn.key_count == 0 ||
          node->u.topn.key_count > AIGEN_REL_MAX_SORT_KEYS) {
        set_error(error, capacity, "rel: invalid top-n descriptor");
        return 0;
      }
      const aigen_rel_node *source = &plan->node[input];
      node->out_count = source->out_count;
      for (uint32_t c = 0; c < node->out_count; ++c) {
        node->out_types[c] = source->out_types[c];
        node->out_names[c] = source->out_names[c];
      }
      for (uint32_t k = 0; k < node->u.topn.key_count; ++k) {
        if (node->u.topn.key_column[k] >= source->out_count ||
            node->u.topn.descending[k] > 1) {
          set_error(error, capacity, "rel: invalid top-n key");
          return 0;
        }
      }
      break;
    }
    }
  }
  return 1;
}

int aigen_rel_finalize(aigen_rel_plan *plan, char *error, size_t capacity) {
  if (!rel_validate_plan(plan, error, capacity))
    return 0;
  if (!rel_opt_pushdown(plan))
    return 1;
  return rel_validate_plan(plan, error, capacity);
}

/* ------------------------------------------------------------------------- */
/* Reference oracle                                                          */

typedef struct {
  rel_value_kind kind;
  int64_t i;
  double d;
  const char *ptr;
  uint32_t len;
} rel_ref_value;

static rel_ref_value ref_eval(const aigen_rel_plan *plan, uint32_t index,
                              const aigen_rel_table *table, uint64_t row) {
  const aigen_rel_expr *expr = &plan->expr[index];
  rel_ref_value value = {0};
  switch (expr->kind) {
  case AIGEN_REL_EXPR_COLUMN: {
    uint32_t column = expr->column;
    switch (table->types[column]) {
    case AIGEN_REL_TYPE_I32:
    case AIGEN_REL_TYPE_DATE:
      value.kind = REL_KIND_I64;
      value.i = ((const int32_t *)table->data[column])[row];
      break;
    case AIGEN_REL_TYPE_I64:
    case AIGEN_REL_TYPE_DEC2:
    case AIGEN_REL_TYPE_DEC4:
    case AIGEN_REL_TYPE_DEC6:
      value.kind = REL_KIND_I64;
      value.i = ((const int64_t *)table->data[column])[row];
      break;
    case AIGEN_REL_TYPE_F64:
      value.kind = REL_KIND_F64;
      value.d = ((const double *)table->data[column])[row];
      break;
    case AIGEN_REL_TYPE_STR: {
      const aigen_raw_slice *slice =
          &((const aigen_raw_slice *)table->data[column])[row];
      value.kind = REL_KIND_STR;
      value.ptr = table->base[column] + slice->offset;
      value.len = slice->length;
      break;
    }
    }
    break;
  }
  case AIGEN_REL_EXPR_CONST_I64:
    value.kind = REL_KIND_I64;
    value.i = expr->value;
    break;
  case AIGEN_REL_EXPR_CONST_STR:
    value.kind = REL_KIND_STR;
    value.ptr = expr->text;
    value.len = expr->text_length;
    break;
  case AIGEN_REL_EXPR_ADD:
  case AIGEN_REL_EXPR_SUB:
  case AIGEN_REL_EXPR_MUL: {
    rel_ref_value left = ref_eval(plan, expr->left, table, row);
    rel_ref_value right = ref_eval(plan, expr->right, table, row);
    if (expr->kind == AIGEN_REL_EXPR_ADD)
      value.i = left.i + right.i;
    else if (expr->kind == AIGEN_REL_EXPR_SUB)
      value.i = left.i - right.i;
    else
      value.i = left.i * right.i;
    value.kind = REL_KIND_I64;
    break;
  }
  case AIGEN_REL_EXPR_DIV_F64: {
    rel_ref_value left = ref_eval(plan, expr->left, table, row);
    rel_ref_value right = ref_eval(plan, expr->right, table, row);
    value.kind = REL_KIND_F64;
    value.d = (right.i == 0) ? 0.0 : (double)left.i / (double)right.i;
    break;
  }
  case AIGEN_REL_EXPR_AND:
  case AIGEN_REL_EXPR_OR: {
    rel_ref_value left = ref_eval(plan, expr->left, table, row);
    rel_ref_value right = ref_eval(plan, expr->right, table, row);
    value.kind = REL_KIND_BOOL;
    value.i = expr->kind == AIGEN_REL_EXPR_AND ? (left.i != 0 && right.i != 0)
                                               : (left.i != 0 || right.i != 0);
    break;
  }
  case AIGEN_REL_EXPR_NOT: {
    rel_ref_value child = ref_eval(plan, expr->left, table, row);
    value.kind = REL_KIND_BOOL;
    value.i = !child.i;
    break;
  }
  case AIGEN_REL_EXPR_STR_STARTS:
  case AIGEN_REL_EXPR_STR_ENDS: {
    rel_ref_value left = ref_eval(plan, expr->left, table, row);
    rel_ref_value right = ref_eval(plan, expr->right, table, row);
    value.kind = REL_KIND_BOOL;
    if (left.len < right.len) {
      value.i = 0;
    } else {
      const char *start =
          expr->kind == AIGEN_REL_EXPR_STR_ENDS
              ? left.ptr + (left.len - right.len)
              : left.ptr;
      value.i = right.len == 0 || memcmp(start, right.ptr, right.len) == 0;
    }
    break;
  }
  case AIGEN_REL_EXPR_DATE_YEAR: {
    rel_ref_value child = ref_eval(plan, expr->left, table, row);
    value.kind = REL_KIND_I64;
    value.i = aigen_rel_date_year(child.i);
    break;
  }
  case AIGEN_REL_EXPR_STR_LIKE: {
    rel_ref_value left = ref_eval(plan, expr->left, table, row);
    rel_ref_value right = ref_eval(plan, expr->right, table, row);
    value.kind = REL_KIND_BOOL;
    value.i = aigen_rel_like_bytes(left.ptr, left.len, right.ptr, right.len);
    break;
  }
  case AIGEN_REL_EXPR_STR_SUBSTR: {
    rel_ref_value left = ref_eval(plan, expr->left, table, row);
    uint64_t start = (uint64_t)expr->value;
    if (start > left.len)
      start = left.len;
    uint32_t remaining = left.len - (uint32_t)start;
    uint32_t take = expr->text_length < remaining ? expr->text_length : remaining;
    value.kind = REL_KIND_STR;
    value.ptr = left.ptr + start;
    value.len = take;
    break;
  }
  default: {
    rel_ref_value left = ref_eval(plan, expr->left, table, row);
    rel_ref_value right = ref_eval(plan, expr->right, table, row);
    value.kind = REL_KIND_BOOL;
    int cmp = 0;
    if (left.kind == REL_KIND_STR) {
      size_t common = left.len < right.len ? left.len : right.len;
      cmp = common == 0 ? 0 : memcmp(left.ptr, right.ptr, common);
      if (cmp == 0)
        cmp = left.len < right.len ? -1 : (left.len > right.len ? 1 : 0);
    } else if (left.kind == REL_KIND_F64) {
      cmp = left.d < right.d ? -1 : (left.d > right.d ? 1 : 0);
    } else {
      cmp = left.i < right.i ? -1 : (left.i > right.i ? 1 : 0);
    }
    switch (expr->kind) {
    case AIGEN_REL_EXPR_EQ:
      value.i = cmp == 0;
      break;
    case AIGEN_REL_EXPR_NE:
      value.i = cmp != 0;
      break;
    case AIGEN_REL_EXPR_LT:
      value.i = cmp < 0;
      break;
    case AIGEN_REL_EXPR_LE:
      value.i = cmp <= 0;
      break;
    case AIGEN_REL_EXPR_GT:
      value.i = cmp > 0;
      break;
    default:
      value.i = cmp >= 0;
      break;
    }
    break;
  }
  }
  return value;
}

static int64_t ref_key(const aigen_rel_plan *plan, uint32_t index,
                       const aigen_rel_table *table, uint64_t row) {
  return ref_eval(plan, index, table, row).i;
}

static const char *expr_str_base(const aigen_rel_plan *plan, uint32_t index,
                                 const aigen_rel_table *table) {
  const aigen_rel_expr *expr = &plan->expr[index];
  if (expr->kind == AIGEN_REL_EXPR_COLUMN)
    return table->base[expr->column];
  if (expr->kind == AIGEN_REL_EXPR_STR_SUBSTR)
    return expr_str_base(plan, expr->left, table);
  return NULL;
}

static void store_str_slice_relative(aigen_rel_table *table, uint32_t column,
                                     uint64_t row, const char *base,
                                     const char *ptr, uint32_t length) {
  aigen_raw_slice *slices = (aigen_raw_slice *)table->data[column];
  slices[row] = aigen_raw_slice_make(
      base && ptr ? (uint64_t)(ptr - base) : 0, length);
}

static void store_zero_cell(aigen_rel_type type, aigen_rel_table *table,
                            uint32_t column, uint64_t row) {
  switch (type) {
  case AIGEN_REL_TYPE_I32:
  case AIGEN_REL_TYPE_DATE:
    ((int32_t *)table->data[column])[row] = 0;
    break;
  case AIGEN_REL_TYPE_I64:
  case AIGEN_REL_TYPE_DEC2:
  case AIGEN_REL_TYPE_DEC4:
  case AIGEN_REL_TYPE_DEC6:
    ((int64_t *)table->data[column])[row] = 0;
    break;
  case AIGEN_REL_TYPE_F64:
    ((double *)table->data[column])[row] = 0.0;
    break;
  case AIGEN_REL_TYPE_STR:
    store_str_slice_relative(table, column, row, table->base[column], NULL, 0);
    break;
  }
}

static uint64_t hash_keys(const int64_t *keys, uint32_t count) {
  uint64_t hash = 0xcbf29ce484222325ull;
  for (uint32_t k = 0; k < count; ++k) {
    hash ^= (uint64_t)keys[k];
    hash *= 0x100000001b3ull;
    hash ^= hash >> 29;
  }
  return hash;
}

static int64_t load_as_i64(const aigen_rel_table *table, uint32_t column,
                           uint64_t row) {
  if (table->types[column] == AIGEN_REL_TYPE_I32 ||
      table->types[column] == AIGEN_REL_TYPE_DATE)
    return ((const int32_t *)table->data[column])[row];
  return ((const int64_t *)table->data[column])[row];
}

static void store_from_i64(aigen_rel_table *table, uint32_t column,
                           uint64_t row, int64_t value) {
  if (table->types[column] == AIGEN_REL_TYPE_I32 ||
      table->types[column] == AIGEN_REL_TYPE_DATE)
    ((int32_t *)table->data[column])[row] = (int32_t)value;
  else
    ((int64_t *)table->data[column])[row] = value;
}

static int ref_filter(const aigen_rel_plan *plan, const aigen_rel_node *node,
                      const aigen_rel_table *input, aigen_rel_table *output,
                      char *error, size_t capacity) {
  uint64_t count = 0;
  for (uint64_t row = 0; row < input->rows; ++row)
    if (ref_eval(plan, node->u.filter.predicate, input, row).i)
      count++;
  if (!aigen_rel_table_alloc(output, node->out_types, node->out_count, count,
                             input->base, error, capacity))
    return 0;
  uint64_t target = 0;
  for (uint64_t row = 0; row < input->rows; ++row) {
    if (!ref_eval(plan, node->u.filter.predicate, input, row).i)
      continue;
    for (uint32_t column = 0; column < node->out_count; ++column)
      aigen_rel_copy_cell(input->types[column], input->data[column], row,
                          output->data[column], target);
    target++;
  }
  output->rows = target;
  return 1;
}

static int ref_project(const aigen_rel_plan *plan, const aigen_rel_node *node,
                       const aigen_rel_table *input, aigen_rel_table *output,
                       char *error, size_t capacity) {
  const char *bases[AIGEN_REL_MAX_COLUMNS] = {0};
  for (uint32_t c = 0; c < node->out_count; ++c) {
    uint32_t expr = node->u.project.expr[c];
    if (node->out_types[c] == AIGEN_REL_TYPE_STR)
      bases[c] = expr_str_base(plan, expr, input);
  }
  if (!aigen_rel_table_alloc(output, node->out_types, node->out_count,
                             input->rows, bases, error, capacity))
    return 0;
  for (uint64_t row = 0; row < input->rows; ++row) {
    for (uint32_t c = 0; c < node->out_count; ++c) {
      uint32_t expr = node->u.project.expr[c];
      if (plan->expr[expr].kind == AIGEN_REL_EXPR_COLUMN) {
        uint32_t source = plan->expr[expr].column;
        aigen_rel_copy_cell(input->types[source], input->data[source], row,
                            output->data[c], row);
      } else {
        rel_ref_value value = ref_eval(plan, expr, input, row);
        if (value.kind == REL_KIND_F64)
          ((double *)output->data[c])[row] = value.d;
        else if (value.kind == REL_KIND_STR)
          store_str_slice_relative(output, c, row, bases[c], value.ptr,
                                   value.len);
        else
          store_from_i64(output, c, row, value.i);
      }
    }
  }
  output->rows = input->rows;
  return 1;
}

static int ref_join(const aigen_rel_plan *plan, const aigen_rel_node *node,
                    const aigen_rel_table *left,
                    const aigen_rel_table *right, aigen_rel_table *output,
                    char *error, size_t capacity) {
  const uint32_t key_count = node->u.join.key_count;
  if (right->rows >= UINT32_MAX || left->rows >= UINT32_MAX) {
    set_error(error, capacity, "rel: join row count exceeds i32 slot space");
    return 0;
  }
  uint64_t hash_capacity =
      aigen_rel_next_power_of_two(right->rows * 2u + 1u);
  uint32_t *slots = calloc((size_t)hash_capacity, sizeof(*slots));
  uint32_t *next = right->rows
                       ? malloc((size_t)right->rows * sizeof(*next))
                       : NULL;
  if (!slots || (right->rows && !next)) {
    free(slots);
    free(next);
    set_error(error, capacity, "rel: join scratch allocation failed");
    return 0;
  }
  uint64_t hash_mask = hash_capacity - 1u;
  for (uint64_t row = 0; row < right->rows; ++row) {
    int64_t keys[AIGEN_REL_MAX_KEYS];
    for (uint32_t k = 0; k < key_count; ++k)
      keys[k] = ref_key(plan, node->u.join.right_key[k], right, row);
    uint64_t slot = hash_keys(keys, key_count) & hash_mask;
    next[row] = slots[slot];
    slots[slot] = (uint32_t)row + 1u;
  }
  uint64_t max_chain = 0;
  for (uint64_t slot = 0; slot < hash_capacity; ++slot) {
    uint64_t length = 0;
    uint32_t index = slots[slot];
    while (index != 0) {
      length++;
      index = next[index - 1u];
    }
    if (length > max_chain)
      max_chain = length;
  }
  uint64_t out_capacity = 0;
  if (node->u.join.kind == AIGEN_REL_JOIN_INNER ||
      node->u.join.kind == AIGEN_REL_JOIN_LEFT) {
    uint64_t fanout = max_chain ? max_chain : 1u;
    if (left->rows > UINT64_MAX / fanout) {
      free(slots);
      free(next);
      set_error(error, capacity, "rel: join output overflow");
      return 0;
    }
    out_capacity = left->rows * fanout;
  } else {
    out_capacity = left->rows;
  }
  const char *bases[AIGEN_REL_MAX_COLUMNS] = {0};
  if (node->u.join.kind == AIGEN_REL_JOIN_INNER ||
      node->u.join.kind == AIGEN_REL_JOIN_LEFT) {
    for (uint32_t c = 0; c < node->out_count; ++c) {
      uint32_t side = node->u.join.out_side[c];
      uint32_t source_col = node->u.join.out_column[c];
      const aigen_rel_table *source = side == 0 ? left : right;
      bases[c] = source->base[source_col] ? source->base[source_col] : "";
    }
  } else {
    for (uint32_t c = 0; c < node->out_count; ++c)
      bases[c] = left->base[c];
  }
  if (!aigen_rel_table_alloc(output, node->out_types, node->out_count,
                             out_capacity, bases, error, capacity)) {
    free(slots);
    free(next);
    return 0;
  }
  uint64_t out_row = 0;
  for (uint64_t row = 0; row < left->rows; ++row) {
    int64_t keys[AIGEN_REL_MAX_KEYS];
    for (uint32_t k = 0; k < key_count; ++k)
      keys[k] = ref_key(plan, node->u.join.left_key[k], left, row);
    uint64_t slot = hash_keys(keys, key_count) & hash_mask;
    uint32_t index = slots[slot];
    int matched = 0;
    while (index != 0) {
      uint32_t build_row = index - 1u;
      int equal = 1;
      for (uint32_t k = 0; k < key_count; ++k) {
        if (ref_key(plan, node->u.join.right_key[k], right, build_row) !=
            keys[k]) {
          equal = 0;
          break;
        }
      }
      if (equal) {
        matched = 1;
        if (node->u.join.kind == AIGEN_REL_JOIN_INNER ||
            node->u.join.kind == AIGEN_REL_JOIN_LEFT) {
          for (uint32_t c = 0; c < node->out_count; ++c) {
            uint32_t side = node->u.join.out_side[c];
            uint32_t source_col = node->u.join.out_column[c];
            const aigen_rel_table *source = side == 0 ? left : right;
            uint64_t source_row = side == 0 ? row : build_row;
            aigen_rel_copy_cell(source->types[source_col],
                                source->data[source_col], source_row,
                                output->data[c], out_row);
          }
          out_row++;
        } else {
          break;
        }
      }
      index = next[build_row];
    }
    if (node->u.join.kind == AIGEN_REL_JOIN_LEFT && !matched) {
      for (uint32_t c = 0; c < node->out_count; ++c) {
        uint32_t side = node->u.join.out_side[c];
        uint32_t source_col = node->u.join.out_column[c];
        if (side == 0)
          aigen_rel_copy_cell(left->types[source_col],
                              left->data[source_col], row, output->data[c],
                              out_row);
        else
          store_zero_cell(output->types[c], output, c, out_row);
      }
      out_row++;
    }
    if (node->u.join.kind == AIGEN_REL_JOIN_SEMI ||
        node->u.join.kind == AIGEN_REL_JOIN_ANTI) {
      int emit = node->u.join.kind == AIGEN_REL_JOIN_SEMI ? matched : !matched;
      if (emit) {
        for (uint32_t c = 0; c < node->out_count; ++c)
          aigen_rel_copy_cell(left->types[c], left->data[c], row,
                              output->data[c], out_row);
        out_row++;
      }
    }
  }
  free(slots);
  free(next);
  output->rows = out_row;
  return 1;
}

static uint64_t hash_ref_keys(const rel_ref_value *keys, uint32_t count) {
  uint64_t hash = 0xcbf29ce484222325ull;
  for (uint32_t k = 0; k < count; ++k) {
    if (keys[k].kind == REL_KIND_STR) {
      uint64_t length = keys[k].len;
      hash ^= length;
      hash *= 0x100000001b3ull;
      for (uint32_t index = 0; index < keys[k].len; ++index) {
        hash ^= (unsigned char)keys[k].ptr[index];
        hash *= 0x100000001b3ull;
      }
    } else {
      hash ^= (uint64_t)keys[k].i;
      hash *= 0x100000001b3ull;
    }
    hash ^= hash >> 29;
  }
  return hash;
}

static int ref_group(const aigen_rel_plan *plan, const aigen_rel_node *node,
                     const aigen_rel_table *input, aigen_rel_table *output,
                     char *error, size_t capacity) {
  if (input->rows >= UINT32_MAX) {
    set_error(error, capacity, "rel: group row count exceeds i32 slot space");
    return 0;
  }
  uint64_t hash_capacity =
      aigen_rel_next_power_of_two(input->rows * 2u + 1u);
  uint32_t *slots = calloc((size_t)hash_capacity, sizeof(*slots));
  uint32_t *representative =
      input->rows ? malloc((size_t)input->rows * sizeof(*representative)) : NULL;
  if (!slots || (input->rows && !representative)) {
    free(slots);
    free(representative);
    set_error(error, capacity, "rel: group scratch allocation failed");
    return 0;
  }
  const char *bases[AIGEN_REL_MAX_COLUMNS] = {0};
  for (uint32_t k = 0; k < node->u.group.group_count; ++k) {
    if (node->out_types[k] == AIGEN_REL_TYPE_STR)
      bases[k] = expr_str_base(plan, node->u.group.group_key[k], input);
  }
  if (!aigen_rel_table_alloc(output, node->out_types, node->out_count,
                             input->rows, bases, error, capacity)) {
    free(slots);
    free(representative);
    return 0;
  }
  const uint32_t group_count = node->u.group.group_count;
  uint64_t hash_mask = hash_capacity - 1u;
  uint64_t group_rows = 0;
  for (uint64_t row = 0; row < input->rows; ++row) {
    rel_ref_value keys[AIGEN_REL_MAX_GROUP_KEYS];
    for (uint32_t k = 0; k < group_count; ++k)
      keys[k] = ref_eval(plan, node->u.group.group_key[k], input, row);
    uint64_t slot = hash_ref_keys(keys, group_count) & hash_mask;
    uint32_t gid = 0;
    int found = 0;
    for (;;) {
      uint32_t entry = slots[slot];
      if (entry == 0)
        break;
      uint32_t candidate = entry - 1u;
      uint32_t rep = representative[candidate];
      int equal = 1;
      for (uint32_t k = 0; k < group_count; ++k) {
        rel_ref_value stored =
            ref_eval(plan, node->u.group.group_key[k], input, rep);
        if (keys[k].kind == REL_KIND_STR) {
          if (stored.len != keys[k].len ||
              (stored.len > 0 &&
               memcmp(stored.ptr, keys[k].ptr, stored.len) != 0)) {
            equal = 0;
            break;
          }
        } else if (stored.i != keys[k].i) {
          equal = 0;
          break;
        }
      }
      if (equal) {
        gid = candidate;
        found = 1;
        break;
      }
      slot = (slot + 1u) & hash_mask;
    }
    if (!found) {
      gid = (uint32_t)group_rows++;
      slots[slot] = gid + 1u;
      representative[gid] = (uint32_t)row;
      for (uint32_t k = 0; k < group_count; ++k) {
        if (node->out_types[k] == AIGEN_REL_TYPE_STR)
          store_str_slice_relative(output, k, gid, bases[k], keys[k].ptr,
                                   keys[k].len);
        else
          store_from_i64(output, k, gid, keys[k].i);
      }
      for (uint32_t a = 0; a < node->u.group.aggregate_count; ++a) {
        uint32_t column = group_count + a;
        aigen_rel_agg_kind kind = node->u.group.aggregate[a].kind;
        int64_t neutral = 0;
        if (kind == AIGEN_REL_AGG_MIN)
          neutral = (output->types[column] == AIGEN_REL_TYPE_I32 ||
                     output->types[column] == AIGEN_REL_TYPE_DATE)
                        ? INT32_MAX
                        : INT64_MAX;
        else if (kind == AIGEN_REL_AGG_MAX)
          neutral = (output->types[column] == AIGEN_REL_TYPE_I32 ||
                     output->types[column] == AIGEN_REL_TYPE_DATE)
                        ? INT32_MIN
                        : INT64_MIN;
        store_from_i64(output, column, gid, neutral);
      }
    }
    for (uint32_t a = 0; a < node->u.group.aggregate_count; ++a) {
      uint32_t column = group_count + a;
      aigen_rel_agg_kind kind = node->u.group.aggregate[a].kind;
      uint32_t expr = node->u.group.aggregate[a].expr;
      int64_t current = load_as_i64(output, column, gid);
      if (kind == AIGEN_REL_AGG_COUNT) {
        current++;
      } else {
        int64_t argument = ref_eval(plan, expr, input, row).i;
        if (kind == AIGEN_REL_AGG_SUM)
          current += argument;
        else if (kind == AIGEN_REL_AGG_MIN) {
          if (argument < current)
            current = argument;
        } else if (argument > current) {
          current = argument;
        }
      }
      store_from_i64(output, column, gid, current);
    }
  }
  free(slots);
  free(representative);
  output->rows = group_rows;
  return 1;
}

/* ------------------------------------------------------------------------- */
/* Shared top-N                                                              */

typedef struct {
  const aigen_rel_table *table;
  const aigen_rel_node *node;
} topn_context;

static inline int compare_bytes_fast(const char *left, const char *right,
                                    size_t length) {
  size_t offset = 0;
  while (offset + 8u <= length) {
    uint64_t a;
    uint64_t b;
    memcpy(&a, left + offset, 8);
    memcpy(&b, right + offset, 8);
    if (a != b) {
      uint64_t x = __builtin_bswap64(a);
      uint64_t y = __builtin_bswap64(b);
      return x < y ? -1 : 1;
    }
    offset += 8u;
  }
  if (offset + 4u <= length) {
    uint32_t a;
    uint32_t b;
    memcpy(&a, left + offset, 4);
    memcpy(&b, right + offset, 4);
    if (a != b) {
      uint32_t x = __builtin_bswap32(a);
      uint32_t y = __builtin_bswap32(b);
      return x < y ? -1 : 1;
    }
    offset += 4u;
  }
  if (offset + 2u <= length) {
    uint16_t a;
    uint16_t b;
    memcpy(&a, left + offset, 2);
    memcpy(&b, right + offset, 2);
    if (a != b) {
      uint16_t x = __builtin_bswap16(a);
      uint16_t y = __builtin_bswap16(b);
      return x < y ? -1 : 1;
    }
    offset += 2u;
  }
  if (offset < length && left[offset] != right[offset])
    return (unsigned char)left[offset] < (unsigned char)right[offset] ? -1 : 1;
  return 0;
}

static int compare_cells(aigen_rel_type type, const aigen_rel_table *table,
                         uint32_t column, uint64_t left_row, uint64_t right_row) {
  switch (type) {
  case AIGEN_REL_TYPE_I32:
  case AIGEN_REL_TYPE_DATE: {
    int32_t a = ((const int32_t *)table->data[column])[left_row];
    int32_t b = ((const int32_t *)table->data[column])[right_row];
    return a < b ? -1 : (a > b ? 1 : 0);
  }
  case AIGEN_REL_TYPE_I64:
  case AIGEN_REL_TYPE_DEC2:
  case AIGEN_REL_TYPE_DEC4:
  case AIGEN_REL_TYPE_DEC6: {
    int64_t a = ((const int64_t *)table->data[column])[left_row];
    int64_t b = ((const int64_t *)table->data[column])[right_row];
    return a < b ? -1 : (a > b ? 1 : 0);
  }
  case AIGEN_REL_TYPE_F64: {
    double a = ((const double *)table->data[column])[left_row];
    double b = ((const double *)table->data[column])[right_row];
    return a < b ? -1 : (a > b ? 1 : 0);
  }
  case AIGEN_REL_TYPE_STR: {
    const aigen_raw_slice *slices =
        (const aigen_raw_slice *)table->data[column];
    const aigen_raw_slice *a = &slices[left_row];
    const aigen_raw_slice *b = &slices[right_row];
    size_t common = a->length < b->length ? a->length : b->length;
    int cmp = common ? compare_bytes_fast(table->base[column] + a->offset,
                                          table->base[column] + b->offset,
                                          common)
                     : 0;
    if (cmp != 0)
      return cmp;
    return a->length < b->length ? -1 : (a->length > b->length ? 1 : 0);
  }
  }
  return 0;
}

static int compare_rows(const topn_context *context, uint64_t left_row,
                        uint64_t right_row) {
  const aigen_rel_node *node = context->node;
  for (uint32_t k = 0; k < node->u.topn.key_count; ++k) {
    uint32_t column = node->u.topn.key_column[k];
    int cmp = compare_cells(context->table->types[column], context->table,
                            column, left_row, right_row);
    if (cmp != 0)
      return node->u.topn.descending[k] ? -cmp : cmp;
  }
  return 0;
}

typedef struct {
  uint64_t row;
  uint64_t key[AIGEN_REL_MAX_SORT_KEYS];
} topn_cached_row;

static int topn_cache_type_supported(aigen_rel_type type) {
  return type == AIGEN_REL_TYPE_I32 || type == AIGEN_REL_TYPE_DATE ||
         type == AIGEN_REL_TYPE_I64 || type == AIGEN_REL_TYPE_DEC2 ||
         type == AIGEN_REL_TYPE_DEC4 || type == AIGEN_REL_TYPE_DEC6 ||
         type == AIGEN_REL_TYPE_STR;
}

static uint64_t topn_cache_value(const aigen_rel_table *table, uint32_t column,
                                 uint64_t physical_row) {
  aigen_rel_type type = table->types[column];
  if (type == AIGEN_REL_TYPE_STR) {
    const aigen_raw_slice *slice =
        &((const aigen_raw_slice *)table->data[column])[physical_row];
    const char *text = table->base[column] + slice->offset;
    uint64_t prefix = 0;
    for (uint32_t index = 0; index < 8u; ++index) {
      prefix <<= 8;
      if (index < slice->length)
        prefix |= (unsigned char)text[index];
    }
    return prefix;
  }
  if (type == AIGEN_REL_TYPE_I32 || type == AIGEN_REL_TYPE_DATE)
    return (uint64_t)(int64_t)((const int32_t *)table->data[column])[physical_row];
  return (uint64_t)((const int64_t *)table->data[column])[physical_row];
}

static void topn_radix_sort_cached(const topn_context *context,
                                   topn_cached_row *rows,
                                   topn_cached_row *scratch, uint64_t count) {
  if (count < 2)
    return;
  uint32_t key_count = context->node->u.topn.key_count;
  int64_t min_value[AIGEN_REL_MAX_SORT_KEYS] = {0};
  int64_t max_value[AIGEN_REL_MAX_SORT_KEYS] = {0};
  for (uint32_t k = 0; k < key_count; ++k) {
    min_value[k] = (int64_t)rows[0].key[k];
    max_value[k] = min_value[k];
    for (uint64_t row = 1; row < count; ++row) {
      int64_t value = (int64_t)rows[row].key[k];
      if (value < min_value[k])
        min_value[k] = value;
      if (value > max_value[k])
        max_value[k] = value;
    }
  }
  topn_cached_row *source = rows;
  topn_cached_row *target = scratch;
  for (int32_t k = (int32_t)key_count - 1; k >= 0; --k) {
    uint64_t span = (uint64_t)max_value[k] - (uint64_t)min_value[k];
    if (span == 0)
      continue;
    uint32_t passes = 1;
    for (uint64_t shifted = span >> 8; shifted != 0; shifted >>= 8)
      passes++;
    for (uint64_t pass = 0; pass < passes; ++pass) {
      uint64_t buckets[256] = {0};
      uint32_t shift = (uint32_t)(pass * 8u);
      for (uint64_t row = 0; row < count; ++row) {
        uint64_t offset =
            (uint64_t)source[row].key[k] - (uint64_t)min_value[k];
        if (context->node->u.topn.descending[k])
          offset = span - offset;
        buckets[(offset >> shift) & 255u]++;
      }
      uint64_t offsets[256];
      uint64_t total = 0;
      for (uint32_t bucket = 0; bucket < 256; ++bucket) {
        offsets[bucket] = total;
        total += buckets[bucket];
      }
      for (uint64_t row = 0; row < count; ++row) {
        uint64_t offset =
            (uint64_t)source[row].key[k] - (uint64_t)min_value[k];
        if (context->node->u.topn.descending[k])
          offset = span - offset;
        uint32_t bucket = (uint32_t)((offset >> shift) & 255u);
        target[offsets[bucket]++] = source[row];
      }
      topn_cached_row *swap = source;
      source = target;
      target = swap;
    }
  }
  if (source != rows)
    memcpy(rows, source, (size_t)count * sizeof(*rows));
}

typedef struct {
  const char *text;
  uint32_t length;
  uint32_t rank;
} topn_text_entry;

static uint32_t topn_text_hash(const char *text, uint32_t length) {
  uint64_t hash = 0xcbf29ce484222325ull;
  for (uint32_t index = 0; index < length; ++index) {
    hash ^= (unsigned char)text[index];
    hash *= 0x100000001b3ull;
  }
  return (uint32_t)(hash ^ (hash >> 32));
}

static int topn_text_compare(const topn_text_entry *left,
                             const topn_text_entry *right) {
  uint32_t common = left->length < right->length ? left->length : right->length;
  int cmp = common ? compare_bytes_fast(left->text, right->text, common) : 0;
  if (cmp != 0)
    return cmp;
  return left->length < right->length
             ? -1
             : (left->length > right->length ? 1 : 0);
}

static void topn_sort_text_entries(const topn_text_entry *entries,
                                   uint32_t *order, uint32_t *scratch,
                                   uint32_t count) {
  for (uint64_t width = 1; width < count; width *= 2u) {
    for (uint64_t start = 0; start < count; start += 2u * width) {
      uint64_t middle = start + width < count ? start + width : count;
      uint64_t end = start + 2u * width < count ? start + 2u * width : count;
      uint64_t left = start, right = middle, target = start;
      while (left < middle && right < end) {
        if (topn_text_compare(&entries[order[right]],
                              &entries[order[left]]) < 0)
          scratch[target++] = order[right++];
        else
          scratch[target++] = order[left++];
      }
      while (left < middle)
        scratch[target++] = order[left++];
      while (right < end)
        scratch[target++] = order[right++];
    }
    memcpy(order, scratch, (size_t)count * sizeof(*order));
  }
}

static int topn_rank_string_column(const aigen_rel_table *table,
                                   uint32_t column, uint32_t key_index,
                                   topn_cached_row *cached, uint64_t rows,
                                   char *error, size_t capacity) {
  if (rows == 0)
    return 1;
  uint64_t slots_capacity = aigen_rel_next_power_of_two(rows * 2u + 1u);
  if (slots_capacity > (uint64_t)(SIZE_MAX / sizeof(uint32_t))) {
    set_error(error, capacity, "rel: top-n string rank overflow");
    return 0;
  }
  uint32_t *slots = calloc((size_t)slots_capacity, sizeof(*slots));
  topn_text_entry *entries = malloc((size_t)rows * sizeof(*entries));
  if (!slots || !entries) {
    free(slots);
    free(entries);
    set_error(error, capacity, "rel: top-n string rank allocation failed");
    return 0;
  }
  const aigen_raw_slice *slices =
      (const aigen_raw_slice *)table->data[column];
  const char *base = table->base[column];
  uint64_t hash_mask = slots_capacity - 1u;
  uint32_t unique = 0;
  for (uint64_t row = 0; row < rows; ++row) {
    uint64_t physical = cached[row].row;
    aigen_raw_slice slice = slices[physical];
    const char *text = base + slice.offset;
    uint64_t slot = topn_text_hash(text, slice.length) & hash_mask;
    uint32_t found = UINT32_MAX;
    for (;;) {
      uint32_t entry = slots[slot];
      if (entry == 0)
        break;
      uint32_t candidate = entry - 1u;
      topn_text_entry probe = {text, slice.length, 0};
      if (topn_text_compare(&probe, &entries[candidate]) == 0) {
        found = candidate;
        break;
      }
      slot = (slot + 1u) & hash_mask;
    }
    if (found == UINT32_MAX) {
      found = unique++;
      entries[found].text = text;
      entries[found].length = slice.length;
      entries[found].rank = 0;
      slots[slot] = found + 1u;
    }
    cached[row].key[key_index] = found;
  }
  uint32_t *order = malloc((size_t)unique * sizeof(*order));
  uint32_t *scratch = malloc((size_t)unique * sizeof(*scratch));
  if (!order || !scratch) {
    free(order);
    free(scratch);
    free(slots);
    free(entries);
    set_error(error, capacity, "rel: top-n string rank allocation failed");
    return 0;
  }
  for (uint32_t index = 0; index < unique; ++index)
    order[index] = index;
  topn_sort_text_entries(entries, order, scratch, unique);
  for (uint32_t index = 0; index < unique; ++index)
    entries[order[index]].rank = index;
  for (uint64_t row = 0; row < rows; ++row) {
    uint32_t index = (uint32_t)cached[row].key[key_index];
    cached[row].key[key_index] = entries[index].rank;
  }
  free(order);
  free(scratch);
  free(slots);
  free(entries);
  return 1;
}

static void merge_sort_indices(const topn_context *context, uint64_t *order,
                               uint64_t *scratch, uint64_t count) {
  for (uint64_t width = 1; width < count; width *= 2u) {
    for (uint64_t start = 0; start < count; start += 2u * width) {
      uint64_t middle = start + width < count ? start + width : count;
      uint64_t end = start + 2u * width < count ? start + 2u * width : count;
      uint64_t left = start, right = middle, target = start;
      while (left < middle && right < end) {
        if (compare_rows(context, order[right], order[left]) < 0)
          scratch[target++] = order[right++];
        else
          scratch[target++] = order[left++];
      }
      while (left < middle)
        scratch[target++] = order[left++];
      while (right < end)
        scratch[target++] = order[right++];
    }
    memcpy(order, scratch, (size_t)count * sizeof(*order));
  }
}

static int topn_logical_better(const topn_context *context, uint64_t left,
                               uint64_t right) {
  const aigen_rel_table *table = context->table;
  uint64_t left_physical = table->selection ? table->selection[left] : left;
  uint64_t right_physical = table->selection ? table->selection[right] : right;
  int cmp = compare_rows(context, left_physical, right_physical);
  return cmp < 0 || (cmp == 0 && left < right);
}

static void topn_heap_swap(uint64_t *heap, uint64_t left, uint64_t right) {
  uint64_t value = heap[left];
  heap[left] = heap[right];
  heap[right] = value;
}

static void topn_heap_sift_down(const topn_context *context, uint64_t *heap,
                                uint64_t size, uint64_t index) {
  for (;;) {
    uint64_t left = index * 2u + 1u;
    if (left >= size)
      return;
    uint64_t worst = left;
    uint64_t right = left + 1u;
    if (right < size &&
        topn_logical_better(context, heap[left], heap[right]))
      worst = right;
    if (topn_logical_better(context, heap[worst], heap[index]))
      return;
    topn_heap_swap(heap, index, worst);
    index = worst;
  }
}

static int topn_heap_select(const topn_context *context, uint64_t *heap,
                            uint64_t rows, uint64_t limit) {
  for (uint64_t index = 0; index < limit; ++index)
    heap[index] = index;
  for (uint64_t index = limit / 2u; index > 0; --index)
    topn_heap_sift_down(context, heap, limit, index - 1u);
  for (uint64_t row = limit; row < rows; ++row) {
    if (!topn_logical_better(context, row, heap[0]))
      continue;
    heap[0] = row;
    topn_heap_sift_down(context, heap, limit, 0);
  }
  for (uint64_t end = limit; end > 1u; --end) {
    topn_heap_swap(heap, 0, end - 1u);
    topn_heap_sift_down(context, heap, end - 1u, 0);
  }
  return 1;
}

int aigen_rel_apply_topn(const aigen_rel_node *node,
                         const aigen_rel_table *input, aigen_rel_table *output,
                         char *error, size_t capacity) {
  uint64_t rows = input->rows;
  if (rows == 0 || node->u.topn.limit == 0)
    return aigen_rel_table_alloc(output, input->types, input->column_count, 0,
                                 input->base, error, capacity);
  if (rows > (uint64_t)(SIZE_MAX / sizeof(uint64_t))) {
    set_error(error, capacity, "rel: top-n row count overflow");
    return 0;
  }
  uint64_t emit = rows < node->u.topn.limit ? rows : node->u.topn.limit;
  aigen_rel_topn_mode mode = aigen_rel_policy_topn_mode(
      rows, node->u.topn.limit, node->u.topn.key_count);
  uint64_t *order = NULL;
  uint64_t *scratch = NULL;
  topn_cached_row *cached = NULL;
  topn_cached_row *cached_scratch = NULL;
  if (mode == AIGEN_REL_TOPN_MODE_HEAP) {
    order = malloc((size_t)emit * sizeof(*order));
    if (!order) {
      set_error(error, capacity, "rel: top-n allocation failed");
      return 0;
    }
    topn_context context = {input, node};
    topn_heap_select(&context, order, rows, emit);
  } else {
    int cacheable = 1;
    for (uint32_t k = 0; k < node->u.topn.key_count; ++k) {
      uint32_t column = node->u.topn.key_column[k];
      if (!topn_cache_type_supported(input->types[column])) {
        cacheable = 0;
        break;
      }
    }
    topn_context context = {input, node};
    if (cacheable) {
      cached = malloc((size_t)rows * sizeof(*cached));
      cached_scratch = malloc((size_t)rows * sizeof(*cached_scratch));
      if (!cached || !cached_scratch) {
        free(cached);
        free(cached_scratch);
        set_error(error, capacity, "rel: top-n allocation failed");
        return 0;
      }
      for (uint64_t row = 0; row < rows; ++row) {
        uint64_t physical = input->selection ? input->selection[row] : row;
        cached[row].row = physical;
        for (uint32_t k = 0; k < node->u.topn.key_count; ++k) {
          uint32_t column = node->u.topn.key_column[k];
          if (input->types[column] != AIGEN_REL_TYPE_STR)
            cached[row].key[k] = topn_cache_value(input, column, physical);
        }
      }
      for (uint32_t k = 0; k < node->u.topn.key_count; ++k) {
        uint32_t column = node->u.topn.key_column[k];
        if (input->types[column] != AIGEN_REL_TYPE_STR)
          continue;
        if (!topn_rank_string_column(input, column, k, cached, rows, error,
                                     capacity)) {
          free(cached);
          free(cached_scratch);
          return 0;
        }
      }
      topn_radix_sort_cached(&context, cached, cached_scratch, rows);
    } else {
      order = malloc((size_t)rows * sizeof(*order));
      scratch = malloc((size_t)rows * sizeof(*scratch));
      if (!order || !scratch) {
        free(order);
        free(scratch);
        set_error(error, capacity, "rel: top-n allocation failed");
        return 0;
      }
      for (uint64_t row = 0; row < rows; ++row)
        order[row] = input->selection ? input->selection[row] : row;
      merge_sort_indices(&context, order, scratch, rows);
    }
  }
  int ok = aigen_rel_table_alloc(output, input->types, input->column_count,
                                 emit, input->base, error, capacity);
  if (ok) {
    for (uint64_t target = 0; target < emit; ++target) {
      uint64_t source_row =
          mode == AIGEN_REL_TOPN_MODE_HEAP
              ? (input->selection ? input->selection[order[target]]
                                  : order[target])
              : (cached ? cached[target].row : order[target]);
      for (uint32_t column = 0; column < input->column_count; ++column)
        aigen_rel_copy_cell(input->types[column], input->data[column],
                            source_row, output->data[column], target);
    }
    output->rows = emit;
  }
  free(order);
  free(scratch);
  free(cached);
  free(cached_scratch);
  return ok;
}

/* ------------------------------------------------------------------------- */
/* State, raw scans and reference orchestration                              */

int aigen_rel_state_create(const aigen_rel_plan *plan, aigen_rel_state **out,
                           char *error, size_t capacity) {
  aigen_rel_state *state = calloc(1, sizeof(*state));
  if (!state) {
    set_error(error, capacity, "rel: state allocation failed");
    return 0;
  }
  state->plan = plan;
  *out = state;
  return 1;
}

void aigen_rel_state_destroy(aigen_rel_state *state) {
  if (!state)
    return;
  for (uint32_t node = 0; node < state->plan->node_count; ++node) {
    if (state->table_owned[node])
      aigen_rel_table_release(&state->table[node],
                              state->table[node].column_count);
    else
      aigen_rel_table_release_selection(&state->table[node]);
    if (state->raw[node])
      aigen_raw_close(state->raw[node]);
  }
  free(state);
}

int aigen_rel_build_raw_columns(const aigen_rel_node *spec,
                                aigen_raw_column *columns) {
  if (!spec || spec->kind != AIGEN_REL_NODE_SCAN)
    return 0;
  for (uint32_t c = 0; c < spec->u.scan.column_count; ++c) {
    columns[c].name = spec->u.scan.columns[c].name;
    columns[c].field = spec->u.scan.columns[c].field;
    switch (spec->u.scan.columns[c].type) {
    case AIGEN_REL_TYPE_I32:
      columns[c].type = AIGEN_RAW_I32;
      break;
    case AIGEN_REL_TYPE_I64:
      columns[c].type = AIGEN_RAW_I64;
      break;
    case AIGEN_REL_TYPE_F64:
      columns[c].type = AIGEN_RAW_F64;
      break;
    case AIGEN_REL_TYPE_DATE:
      columns[c].type = AIGEN_RAW_DATE;
      break;
    case AIGEN_REL_TYPE_DEC2:
      columns[c].type = AIGEN_RAW_DEC2;
      break;
    default:
      columns[c].type = AIGEN_RAW_STR;
      break;
    }
  }
  return 1;
}

int aigen_rel_state_scan_skip(aigen_rel_state *state, uint32_t node,
                              uint64_t skip_mask, char *error,
                              size_t capacity) {
  const aigen_rel_node *spec = &state->plan->node[node];
  if (spec->kind != AIGEN_REL_NODE_SCAN) {
    set_error(error, capacity, "rel: scan requested for non-scan node");
    return 0;
  }
  aigen_raw_column columns[AIGEN_REL_MAX_COLUMNS];
  (void)aigen_rel_build_raw_columns(spec, columns);
  aigen_raw_table *raw = NULL;
  if (!aigen_raw_open_skip(spec->u.scan.path, columns,
                           spec->u.scan.column_count,
                           spec->u.scan.field_count, skip_mask, &raw, error,
                           capacity))
    return 0;
  state->raw[node] = raw;
  aigen_rel_table *table = &state->table[node];
  memset(table, 0, sizeof(*table));
  table->rows = aigen_raw_rows(raw);
  table->column_count = spec->u.scan.column_count;
  for (uint32_t c = 0; c < table->column_count; ++c) {
    table->types[c] = spec->out_types[c];
    table->data[c] = (void *)aigen_raw_data(raw, c);
    table->base[c] = aigen_raw_base(raw);
  }
  state->table_owned[node] = 0;
  return 1;
}

int aigen_rel_state_scan(aigen_rel_state *state, uint32_t node, char *error,
                         size_t capacity) {
  return aigen_rel_state_scan_skip(state, node, 0, error, capacity);
}

int aigen_rel_state_alloc(aigen_rel_state *state, uint32_t node,
                          uint64_t capacity, const char *const *bases,
                          char *error, size_t capacity_error) {
  const aigen_rel_node *spec = &state->plan->node[node];
  if (!aigen_rel_table_alloc(&state->table[node], spec->out_types,
                             spec->out_count, capacity, bases, error,
                             capacity_error))
    return 0;
  state->table_owned[node] = 1;
  return 1;
}

int aigen_rel_run_reference(const aigen_rel_plan *plan,
                            aigen_rel_result *result, char *error,
                            size_t capacity) {
  if (result)
    memset(result, 0, sizeof(*result));
  aigen_rel_state *state = NULL;
  if (!aigen_rel_state_create(plan, &state, error, capacity))
    return 0;
  for (uint32_t node_index = 0; node_index < plan->node_count; ++node_index) {
    const aigen_rel_node *node = &plan->node[node_index];
    int ok = 0;
    switch (node->kind) {
    case AIGEN_REL_NODE_SCAN:
      ok = aigen_rel_state_scan(state, node_index, error, capacity);
      break;
    case AIGEN_REL_NODE_FILTER:
      ok = ref_filter(plan, node, &state->table[node->u.filter.input],
                      &state->table[node_index], error, capacity);
      if (ok)
        state->table_owned[node_index] = 1;
      break;
    case AIGEN_REL_NODE_PROJECT:
      ok = ref_project(plan, node, &state->table[node->u.project.input],
                       &state->table[node_index], error, capacity);
      if (ok)
        state->table_owned[node_index] = 1;
      break;
    case AIGEN_REL_NODE_JOIN:
      ok = ref_join(plan, node, &state->table[node->u.join.left],
                    &state->table[node->u.join.right],
                    &state->table[node_index], error, capacity);
      if (ok)
        state->table_owned[node_index] = 1;
      break;
    case AIGEN_REL_NODE_GROUP:
      ok = ref_group(plan, node, &state->table[node->u.group.input],
                     &state->table[node_index], error, capacity);
      if (ok)
        state->table_owned[node_index] = 1;
      break;
    case AIGEN_REL_NODE_TOPN:
      ok = aigen_rel_apply_topn(node, &state->table[node->u.topn.input],
                                &state->table[node_index], error, capacity);
      if (ok)
        state->table_owned[node_index] = 1;
      break;
    }
    if (!ok) {
      aigen_rel_state_destroy(state);
      return 0;
    }
  }
  result->state = state;
  result->table = &state->table[plan->root];
  return 1;
}

void aigen_rel_result_free(aigen_rel_result *result) {
  if (!result)
    return;
  if (result->state)
    aigen_rel_state_destroy((aigen_rel_state *)result->state);
  memset(result, 0, sizeof(*result));
}

/* ------------------------------------------------------------------------- */
/* Digest and sink                                                           */

static uint64_t mix_bytes(uint64_t hash, const void *data, size_t length) {
  const unsigned char *bytes = data;
  for (size_t i = 0; i < length; ++i) {
    hash ^= bytes[i];
    hash *= 0x100000001b3ull;
  }
  return hash;
}

uint64_t aigen_rel_digest(const aigen_rel_table *table) {
  uint64_t hash = 0xcbf29ce484222325ull;
  uint32_t tags = table->column_count;
  hash = mix_bytes(hash, &table->rows, sizeof(table->rows));
  hash = mix_bytes(hash, &tags, sizeof(tags));
  for (uint32_t c = 0; c < table->column_count; ++c) {
    uint8_t tag = (uint8_t)table->types[c];
    hash = mix_bytes(hash, &tag, 1);
  }
  for (uint64_t row = 0; row < table->rows; ++row) {
    uint64_t physical = table->selection ? table->selection[row] : row;
    for (uint32_t c = 0; c < table->column_count; ++c) {
      switch (table->types[c]) {
      case AIGEN_REL_TYPE_I32:
      case AIGEN_REL_TYPE_DATE:
        hash = mix_bytes(hash, &((const int32_t *)table->data[c])[physical],
                         sizeof(int32_t));
        break;
      case AIGEN_REL_TYPE_I64:
      case AIGEN_REL_TYPE_DEC2:
      case AIGEN_REL_TYPE_DEC4:
      case AIGEN_REL_TYPE_DEC6:
        hash = mix_bytes(hash, &((const int64_t *)table->data[c])[physical],
                         sizeof(int64_t));
        break;
      case AIGEN_REL_TYPE_F64:
        hash = mix_bytes(hash, &((const double *)table->data[c])[physical],
                         sizeof(double));
        break;
      case AIGEN_REL_TYPE_STR: {
        const aigen_raw_slice *slice =
            &((const aigen_raw_slice *)table->data[c])[physical];
        uint32_t slice_length = slice->length;
        hash = mix_bytes(hash, &slice_length, sizeof(slice_length));
        hash = mix_bytes(hash, table->base[c] + slice->offset, slice_length);
        break;
      }
      }
    }
  }
  return hash;
}

int aigen_rel_write_table(const aigen_rel_table *table, const char *path,
                          char *error, size_t capacity) {
  aigen_tsv_sink sink;
  if (!aigen_tsv_sink_open(&sink, path, error, capacity))
    return 0;
  int ok = 1;
  for (uint64_t row = 0; row < table->rows && ok; ++row) {
    uint64_t physical = table->selection ? table->selection[row] : row;
    for (uint32_t c = 0; c < table->column_count && ok; ++c) {
      switch (table->types[c]) {
      case AIGEN_REL_TYPE_I32:
        ok = aigen_tsv_sink_i32(&sink,
                                ((const int32_t *)table->data[c])[physical]);
        break;
      case AIGEN_REL_TYPE_I64:
        ok = aigen_tsv_sink_i64(&sink,
                                ((const int64_t *)table->data[c])[physical]);
        break;
      case AIGEN_REL_TYPE_DATE:
        ok = aigen_tsv_sink_date(&sink,
                                 ((const int32_t *)table->data[c])[physical]);
        break;
      case AIGEN_REL_TYPE_DEC2:
        ok = aigen_tsv_sink_dec2(&sink,
                                 ((const int64_t *)table->data[c])[physical]);
        break;
      case AIGEN_REL_TYPE_DEC4:
        ok = aigen_tsv_sink_dec4(&sink,
                                 ((const int64_t *)table->data[c])[physical]);
        break;
      case AIGEN_REL_TYPE_DEC6:
        ok = aigen_tsv_sink_dec6(&sink,
                                 ((const int64_t *)table->data[c])[physical]);
        break;
      case AIGEN_REL_TYPE_F64:
        ok = aigen_tsv_sink_f64(&sink,
                                ((const double *)table->data[c])[physical]);
        break;
      case AIGEN_REL_TYPE_STR: {
        const aigen_raw_slice *slice =
            &((const aigen_raw_slice *)table->data[c])[physical];
        ok = aigen_tsv_sink_str(&sink, table->base[c] + slice->offset,
                                slice->length);
        break;
      }
      }
    }
    if (ok)
      ok = aigen_tsv_sink_end_row(&sink);
  }
  int closed = aigen_tsv_sink_close(&sink, error, capacity);
  return ok && closed;
}
