#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "aigen_raw.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__linux__) && defined(__GNUC__) && !defined(__clang__)
#include <pthread.h>
#define RAW_EAGER_PARALLEL 1
#endif

#if defined(__SSE2__)
#include <emmintrin.h>
#endif

#define AIGEN_RAW_FIELD_LIMIT AIGEN_RAW_MAX_COLUMNS
#define AIGEN_RAW_HUGEPAGE_BYTES (2u << 20)
#ifndef MADV_HUGEPAGE
#define MADV_HUGEPAGE 14
#endif
#ifndef MADV_DONTDUMP
#define MADV_DONTDUMP 16
#endif
#if defined(__GNUC__) || defined(__clang__)
#define RAW_ALWAYS_INLINE __attribute__((always_inline)) inline
#else
#define RAW_ALWAYS_INLINE inline
#endif
/* GCC hot-loop tuning: raw tile parsing and deferred column decoding benefit
 * from unrolling; Clang/Fil-C keep their own pipeline and ignore this. */
#if defined(__GNUC__) && !defined(__clang__)
#define RAW_HOT_OPT __attribute__((optimize("O3", "unroll-loops")))
#else
#define RAW_HOT_OPT
#endif
#if defined(__GNUC__) || defined(__clang__)
#define RAW_HOT_ALIGN __attribute__((aligned(128)))
#else
#define RAW_HOT_ALIGN
#endif

#if defined(__x86_64__) && defined(__GNUC__) && !defined(__clang__)
#if __GNUC__ >= 12
#define RAW_MULTIVERSION __attribute__((target_clones("default", "arch=x86-64-v3")))
#else
#define RAW_MULTIVERSION __attribute__((target_clones("default", "bmi")))
#endif
#else
#define RAW_MULTIVERSION
#endif

struct aigen_raw_table {
  aigen_raw_column *columns;
  size_t column_count;
  uint64_t rows;
  uint64_t capacity;
  uint64_t bytes;
  uint32_t field_count;
  void **values;
  unsigned char *column_mapped;
  const char *base;
  unsigned char *owned;
  int mapped;
};

static void set_error(char *error, size_t capacity, const char *message) {
  if (capacity && error)
    snprintf(error, capacity, "%s", message);
}

static RAW_ALWAYS_INLINE int days_from_civil(int year, unsigned month,
                                             unsigned day) {
  static const unsigned short month_start[12] = {
      306, 337, 0,  31,  61,  92,
      122, 153, 184, 214, 245, 275};
  static const int civil_year_start[400] = {
      0, 365, 730, 1095, 1461, 1826, 2191, 2556, 2922, 3287,
      3652, 4017, 4383, 4748, 5113, 5478, 5844, 6209, 6574, 6939,
      7305, 7670, 8035, 8400, 8766, 9131, 9496, 9861, 10227, 10592,
      10957, 11322, 11688, 12053, 12418, 12783, 13149, 13514, 13879, 14244,
      14610, 14975, 15340, 15705, 16071, 16436, 16801, 17166, 17532, 17897,
      18262, 18627, 18993, 19358, 19723, 20088, 20454, 20819, 21184, 21549,
      21915, 22280, 22645, 23010, 23376, 23741, 24106, 24471, 24837, 25202,
      25567, 25932, 26298, 26663, 27028, 27393, 27759, 28124, 28489, 28854,
      29220, 29585, 29950, 30315, 30681, 31046, 31411, 31776, 32142, 32507,
      32872, 33237, 33603, 33968, 34333, 34698, 35064, 35429, 35794, 36159,
      36524, 36889, 37254, 37619, 37985, 38350, 38715, 39080, 39446, 39811,
      40176, 40541, 40907, 41272, 41637, 42002, 42368, 42733, 43098, 43463,
      43829, 44194, 44559, 44924, 45290, 45655, 46020, 46385, 46751, 47116,
      47481, 47846, 48212, 48577, 48942, 49307, 49673, 50038, 50403, 50768,
      51134, 51499, 51864, 52229, 52595, 52960, 53325, 53690, 54056, 54421,
      54786, 55151, 55517, 55882, 56247, 56612, 56978, 57343, 57708, 58073,
      58439, 58804, 59169, 59534, 59900, 60265, 60630, 60995, 61361, 61726,
      62091, 62456, 62822, 63187, 63552, 63917, 64283, 64648, 65013, 65378,
      65744, 66109, 66474, 66839, 67205, 67570, 67935, 68300, 68666, 69031,
      69396, 69761, 70127, 70492, 70857, 71222, 71588, 71953, 72318, 72683,
      73048, 73413, 73778, 74143, 74509, 74874, 75239, 75604, 75970, 76335,
      76700, 77065, 77431, 77796, 78161, 78526, 78892, 79257, 79622, 79987,
      80353, 80718, 81083, 81448, 81814, 82179, 82544, 82909, 83275, 83640,
      84005, 84370, 84736, 85101, 85466, 85831, 86197, 86562, 86927, 87292,
      87658, 88023, 88388, 88753, 89119, 89484, 89849, 90214, 90580, 90945,
      91310, 91675, 92041, 92406, 92771, 93136, 93502, 93867, 94232, 94597,
      94963, 95328, 95693, 96058, 96424, 96789, 97154, 97519, 97885, 98250,
      98615, 98980, 99346, 99711, 100076, 100441, 100807, 101172, 101537, 101902,
      102268, 102633, 102998, 103363, 103729, 104094, 104459, 104824, 105190, 105555,
      105920, 106285, 106651, 107016, 107381, 107746, 108112, 108477, 108842, 109207,
      109572, 109937, 110302, 110667, 111033, 111398, 111763, 112128, 112494, 112859,
      113224, 113589, 113955, 114320, 114685, 115050, 115416, 115781, 116146, 116511,
      116877, 117242, 117607, 117972, 118338, 118703, 119068, 119433, 119799, 120164,
      120529, 120894, 121260, 121625, 121990, 122355, 122721, 123086, 123451, 123816,
      124182, 124547, 124912, 125277, 125643, 126008, 126373, 126738, 127104, 127469,
      127834, 128199, 128565, 128930, 129295, 129660, 130026, 130391, 130756, 131121,
      131487, 131852, 132217, 132582, 132948, 133313, 133678, 134043, 134409, 134774,
      135139, 135504, 135870, 136235, 136600, 136965, 137331, 137696, 138061, 138426,
      138792, 139157, 139522, 139887, 140253, 140618, 140983, 141348, 141714, 142079,
      142444, 142809, 143175, 143540, 143905, 144270, 144636, 145001, 145366, 145731,
  };
  int adjusted = year - (month <= 2 ? 1 : 0);
  int era = -1;
  unsigned yoe = 399u;
  if (adjusted >= 0) {
    unsigned value = (unsigned)adjusted;
    unsigned quotient = (unsigned)(((uint64_t)value * 10737419ull) >> 32);
    era = (int)quotient;
    yoe = value - quotient * 400u;
  }
  int doy = (int)month_start[month - 1u] + (int)day - 1;
  return era * 146097 + civil_year_start[yoe] + doy - 719468;
}

static RAW_ALWAYS_INLINE uint32_t raw_load_le32(const char *p) {
  return (uint32_t)(unsigned char)p[0] |
         ((uint32_t)(unsigned char)p[1] << 8) |
         ((uint32_t)(unsigned char)p[2] << 16) |
         ((uint32_t)(unsigned char)p[3] << 24);
}

static RAW_ALWAYS_INLINE uint32_t raw_load_le16(const char *p) {
  return (uint32_t)(unsigned char)p[0] |
         ((uint32_t)(unsigned char)p[1] << 8);
}

static RAW_ALWAYS_INLINE int raw_digits4(uint32_t word) {
  return (word & 0xF0F0F0F0u) == 0x30303030u &&
         ((word + 0x06060606u) & 0xF0F0F0F0u) == 0x30303030u;
}

static RAW_ALWAYS_INLINE int raw_digits2(uint32_t word) {
  return (word & 0xF0F0u) == 0x3030u &&
         ((word + 0x0606u) & 0xF0F0u) == 0x3030u;
}

static RAW_ALWAYS_INLINE uint32_t raw_value4(uint32_t word) {
  return (word & 0xFu) * 1000u + ((word >> 8) & 0xFu) * 100u +
         ((word >> 16) & 0xFu) * 10u + ((word >> 24) & 0xFu);
}

static RAW_ALWAYS_INLINE uint32_t raw_value2(uint32_t word) {
  return (word & 0xFu) * 10u + ((word >> 8) & 0xFu);
}

/* Zero-byte digit padding for left-aligned 1..8 digit fields. */
static const uint64_t raw_digit_pad[9] = {
    0x3030303030303030ULL, 0x0030303030303030ULL,
    0x0000303030303030ULL, 0x0000003030303030ULL,
    0x0000000030303030ULL, 0x0000000000303030ULL,
    0x0000000000003030ULL, 0x0000000000000030ULL,
    0x0000000000000000ULL};

/* Validate and convert eight left-aligned ASCII digit bytes. SSE2 validates
 * all bytes with one unsigned range test and evaluates the eight-digit value
 * with three pmaddwd stages; non-SSE2 hosts keep the SWAR polynomial. */
static RAW_ALWAYS_INLINE int raw_convert_digits8(uint64_t aligned,
                                                 uint64_t *out) {
#if defined(__SSE2__)
  __m128i packed = _mm_cvtsi64_si128((long long)aligned);
  __m128i digits = _mm_sub_epi8(packed, _mm_set1_epi8(0x30));
  __m128i clamped = _mm_min_epu8(digits, _mm_set1_epi8(9));
  if ((_mm_movemask_epi8(_mm_cmpeq_epi8(digits, clamped)) & 0xFF) != 0xFF)
    return 0;
  __m128i words = _mm_unpacklo_epi8(digits, _mm_setzero_si128());
  __m128i pairs = _mm_madd_epi16(words, _mm_set1_epi32(0x0001000A));
  __m128i quads = _mm_madd_epi16(
      _mm_packs_epi32(pairs, _mm_setzero_si128()),
      _mm_set1_epi32(0x00010064));
  __m128i value = _mm_madd_epi16(
      _mm_packs_epi32(quads, _mm_setzero_si128()),
      _mm_set1_epi32(0x00012710));
  *out = (uint64_t)(uint32_t)_mm_cvtsi128_si32(value);
  return 1;
#else
  const uint64_t high = 0xF0F0F0F0F0F0F0F0ULL;
  const uint64_t ascii = 0x3030303030303030ULL;
  if ((aligned & high) != ascii ||
      ((aligned + 0x0606060606060606ULL) & high) != ascii)
    return 0;
  uint64_t x = aligned & 0x0F0F0F0F0F0F0F0FULL;
  uint64_t y = (x * 10u + (x >> 8)) & 0x00FF00FF00FF00FFULL;
  uint64_t z = (y * 100u + (y >> 16)) & 0x0000FFFF0000FFFFULL;
  *out = (z & 0xFFFFULL) * 10000ULL + (z >> 32);
  return 1;
#endif
}

static RAW_ALWAYS_INLINE const char *raw_safe_end(const char *base,
                                                  uint64_t bytes) {
  return bytes >= 8u ? base + (bytes - 8u) : NULL;
}

/* Fast path for 1..8 ASCII digits: load eight mapped bytes, align the field
 * to the high bytes, pad low bytes with '0', then validate and convert all
 * eight bytes in one pass. Callers fall back to the exact scalar grammar for
 * signs, wider fields, near-EOF loads and malformed input. */
static RAW_ALWAYS_INLINE int raw_prepare_short_digits(const char *p,
                                                     size_t length,
                                                     const char *safe_end,
                                                     uint64_t *aligned) {
  if (length == 0 || length > 8u)
    return 0;
  if ((uintptr_t)p > (uintptr_t)safe_end)
    return 0;
  uint64_t word = 0;
  memcpy(&word, p, sizeof(word));
  *aligned = (word << ((8u - length) * 8u)) | raw_digit_pad[length];
  return 1;
}

static RAW_ALWAYS_INLINE int raw_parse_short_digits(const char *p,
                                                    size_t length,
                                                    const char *safe_end,
                                                    uint64_t *out) {
  uint64_t aligned = 0;
  if (!raw_prepare_short_digits(p, length, safe_end, &aligned))
    return 0;
  return raw_convert_digits8(aligned, out);
}

/* Whole-digit masks and left-alignment shifts for 4..8 byte DECIMAL(15,2)
 * fields; the dot sits at index length-3 and is removed with one byte shift. */
static const uint64_t raw_dec2_low_mask[9] = {
    0, 0, 0, 0, 0xFFULL, 0xFFFFULL, 0xFFFFFFULL, 0xFFFFFFFFULL,
    0xFFFFFFFFFFULL};
static const uint32_t raw_dec2_shift[9] = {0, 0, 0, 0, 40, 32, 24, 16, 8};

/* Fast path for positive DECIMAL(15,2) fields: 4..8 byte fields remove the
 * dot, align whole+fraction digits to one eight-digit word and convert them
 * in a single pass; wider, signed and malformed fields use the exact scalar
 * fallback in raw_parse_dec2_slow. */
static RAW_ALWAYS_INLINE int raw_prepare_dec2_aligned(const char *start,
                                                       const char *end,
                                                       const char *safe_end,
                                                       uint64_t *aligned_out) {
  size_t length = (size_t)(end - start);
  if ((length - 4u) > 4u || start[length - 3u] != '.' ||
      (uintptr_t)start > (uintptr_t)safe_end)
    return 0;
  uint64_t word = 0;
  memcpy(&word, start, sizeof(word));
  uint64_t low = raw_dec2_low_mask[length];
  uint64_t shifted = (word & low) | ((word >> 8) & ~low);
  *aligned_out =
      (shifted << raw_dec2_shift[length]) | raw_digit_pad[length - 1u];
  return 1;
}

static RAW_ALWAYS_INLINE int raw_parse_dec2_fast(const char *start,
                                                const char *end,
                                                const char *safe_end,
                                                int64_t *out) {
  uint64_t aligned = 0;
  if (!raw_prepare_dec2_aligned(start, end, safe_end, &aligned))
    return 0;
  uint64_t value = 0;
  if (!raw_convert_digits8(aligned, &value))
    return 0;
  *out = (int64_t)value;
  return 1;
}

/* Convert two already dot-stripped and padded eight-byte digit words in one
 * SSE2 validation pass; packed pairs share all three multiply-add stages. */
static RAW_ALWAYS_INLINE int raw_convert_digits8_pair(uint64_t aligned0,
                                                      uint64_t aligned1,
                                                      uint64_t *out0,
                                                      uint64_t *out1) {
#if defined(__SSE2__)
  __m128i packed =
      _mm_set_epi64x((long long)aligned1, (long long)aligned0);
  __m128i digits = _mm_sub_epi8(packed, _mm_set1_epi8(0x30));
  __m128i clamped = _mm_min_epu8(digits, _mm_set1_epi8(9));
  if ((_mm_movemask_epi8(_mm_cmpeq_epi8(digits, clamped)) & 0xFFFF) != 0xFFFF)
    return 0;
  __m128i zero = _mm_setzero_si128();
  __m128i low = _mm_unpacklo_epi8(digits, zero);
  __m128i high = _mm_unpackhi_epi8(digits, zero);
  __m128i pairs_low =
      _mm_madd_epi16(low, _mm_set1_epi32(0x0001000A));
  __m128i pairs_high =
      _mm_madd_epi16(high, _mm_set1_epi32(0x0001000A));
  __m128i quads = _mm_madd_epi16(_mm_packs_epi32(pairs_low, pairs_high),
                                 _mm_set1_epi32(0x00010064));
  __m128i values = _mm_madd_epi16(_mm_packs_epi32(quads, zero),
                                  _mm_set1_epi32(0x00012710));
  uint64_t pair = (uint64_t)_mm_cvtsi128_si64(values);
  *out0 = (uint32_t)pair;
  *out1 = (uint32_t)(pair >> 32);
  return 1;
#else
  return raw_convert_digits8(aligned0, out0) &&
         raw_convert_digits8(aligned1, out1);
#endif
}

static RAW_ALWAYS_INLINE int raw_parse_unsigned(const char *p,
                                                const char *limit,
                                                uint64_t *out) {
  size_t length = (size_t)(limit - p);
  uint64_t value = 0;
  size_t index = 0;
  while (index + 4u <= length) {
    uint32_t word = raw_load_le32(p + index);
    if (!raw_digits4(word))
      return 0;
    value = value * 10000u + raw_value4(word);
    index += 4u;
  }
  size_t remaining = length - index;
  if (remaining == 2u) {
    uint32_t word = raw_load_le16(p + index);
    if (!raw_digits2(word))
      return 0;
    value = value * 100u + raw_value2(word);
    *out = value;
    return 1;
  }
  if (remaining == 3u) {
    uint32_t word = raw_load_le16(p + index);
    if (!raw_digits2(word))
      return 0;
    unsigned digit = (unsigned char)p[index + 2u] - '0';
    if (digit > 9u)
      return 0;
    value = value * 1000u + raw_value2(word) * 10u + digit;
    *out = value;
    return 1;
  }
  while (index < length) {
    unsigned digit = (unsigned char)p[index] - '0';
    if (digit > 9u)
      return 0;
    value = value * 10u + digit;
    index++;
  }
  *out = value;
  return 1;
}

static RAW_ALWAYS_INLINE int parse_i32_field(const char **cursor,
                                             const char *limit, int32_t *out) {
  const char *p = *cursor;
  if (p == limit)
    return 0;
  size_t length = (size_t)(limit - p);
  if (length <= 9u) {
    uint64_t value = 0;
    if (raw_parse_unsigned(p, limit, &value) && value <= (uint64_t)INT32_MAX) {
      *out = (int32_t)value;
      *cursor = limit;
      return 1;
    }
  }
  int negative = 0;
  if (*p == '-') {
    negative = 1;
    p++;
  }
  if (p == limit)
    return 0;
  uint64_t magnitude = 0;
  int any_digit = 0;
  while (p < limit && *p == '0') {
    any_digit = 1;
    p++;
  }
  const char *digits = p;
  while (p < limit) {
    unsigned ch = (unsigned char)*p;
    if (ch < '0' || ch > '9')
      break;
    magnitude = magnitude * 10u + (ch - '0');
    p++;
  }
  size_t digit_count = (size_t)(p - digits);
  if (digit_count != 0)
    any_digit = 1;
  if (!any_digit || digit_count > 10u)
    return 0;
  const uint64_t bound =
      negative ? (uint64_t)INT32_MAX + 1u : (uint64_t)INT32_MAX;
  if (magnitude > bound)
    return 0;
  *out = negative
             ? (magnitude == (uint64_t)INT32_MAX + 1u
                    ? INT32_MIN
                    : (int32_t)(-(int64_t)magnitude))
             : (int32_t)magnitude;
  *cursor = p;
  return 1;
}

static RAW_ALWAYS_INLINE int parse_i64_field(const char **cursor,
                                             const char *limit, int64_t *out) {
  const char *p = *cursor;
  if (p == limit)
    return 0;
  size_t length = (size_t)(limit - p);
  if (length <= 18u) {
    uint64_t value = 0;
    if (raw_parse_unsigned(p, limit, &value)) {
      *out = (int64_t)value;
      *cursor = limit;
      return 1;
    }
  }
  int negative = 0;
  if (*p == '-') {
    negative = 1;
    p++;
  } else if (*p == '+') {
    p++;
  }
  if (p == limit)
    return 0;
  uint64_t magnitude = 0;
  int any_digit = 0;
  while (p < limit && *p == '0') {
    any_digit = 1;
    p++;
  }
  const char *digits = p;
  while (p < limit) {
    unsigned ch = (unsigned char)*p;
    if (ch < '0' || ch > '9')
      break;
    magnitude = magnitude * 10u + (ch - '0');
    p++;
  }
  size_t digit_count = (size_t)(p - digits);
  if (digit_count != 0)
    any_digit = 1;
  if (!any_digit || digit_count > 19u)
    return 0;
  const uint64_t bound =
      negative ? (uint64_t)INT64_MAX + 1u : (uint64_t)INT64_MAX;
  if (magnitude > bound)
    return 0;
  if (negative) {
    *out = magnitude == (uint64_t)INT64_MAX + 1u ? INT64_MIN
                                                 : -(int64_t)magnitude;
  } else {
    *out = (int64_t)magnitude;
  }
  *cursor = p;
  return 1;
}

static RAW_ALWAYS_INLINE int parse_dec2_field(const char **cursor,
                                              const char *limit,
                                              int64_t *out) {
  const char *p = *cursor;
  if (p == limit)
    return 0;
  size_t length = (size_t)(limit - p);
  if (length >= 4u && length <= 21u && p[length - 3u] == '.' &&
      (unsigned char)p[0] >= '0' && (unsigned char)p[0] <= '9') {
    uint32_t fraction_word = raw_load_le16(limit - 2);
    if (raw_digits2(fraction_word)) {
      uint64_t whole = 0;
      if (!raw_parse_unsigned(p, limit - 3, &whole))
        return 0;
      static const uint64_t max_whole = 92233720368547758ull;
      if (whole > max_whole)
        return 0;
      uint64_t fraction = raw_value2(fraction_word);
      if (whole == max_whole && fraction > 7u)
        return 0;
      *out = (int64_t)(whole * 100u + fraction);
      *cursor = limit;
      return 1;
    }
  }
  if (length <= 18u && (unsigned char)p[0] >= '0' &&
      (unsigned char)p[0] <= '9') {
    uint64_t whole = 0;
    if (raw_parse_unsigned(p, limit, &whole)) {
      static const uint64_t max_whole = 92233720368547758ull;
      if (whole > max_whole)
        return 0;
      *out = (int64_t)(whole * 100u);
      *cursor = limit;
      return 1;
    }
  }
  int negative = 0;
  if (*p == '-') {
    negative = 1;
    p++;
  } else if (*p == '+') {
    p++;
  }
  if (p == limit)
    return 0;
  uint64_t whole = 0;
  int any_whole = 0;
  while (p < limit && *p == '0') {
    any_whole = 1;
    p++;
  }
  const char *digits = p;
  while (p < limit) {
    unsigned ch = (unsigned char)*p;
    if (ch < '0' || ch > '9')
      break;
    whole = whole * 10u + (ch - '0');
    p++;
  }
  size_t digit_count = (size_t)(p - digits);
  if (digit_count != 0)
    any_whole = 1;
  if (!any_whole || digit_count > 19u)
    return 0;
  uint64_t fraction = 0;
  if (p < limit && *p == '.') {
    p++;
    if (p >= limit || *p < '0' || *p > '9')
      return 0;
    fraction = (uint64_t)(*p - '0');
    p++;
    if (p < limit && *p >= '0' && *p <= '9') {
      fraction = fraction * 10u + (uint64_t)(*p - '0');
      p++;
    } else {
      fraction *= 10u;
    }
  }
  static const uint64_t max_whole = 92233720368547758ull;
  if (whole > max_whole)
    return 0;
  if (whole == max_whole && fraction > (negative ? 8ull : 7ull))
    return 0;
  uint64_t magnitude = whole * 100u + fraction;
  if (negative) {
    *out = magnitude == (uint64_t)INT64_MAX + 1u ? INT64_MIN
                                                 : -(int64_t)magnitude;
  } else {
    *out = (int64_t)magnitude;
  }
  *cursor = p;
  return 1;
}

/* Keep rare wide, signed and malformed fallbacks out of the inlined tile
 * store and decode loops while preserving the exact scalar grammar. */
static __attribute__((noinline)) int raw_parse_i32_slow(const char *start,
                                                        const char *end,
                                                        int32_t *out) {
  const char *cursor = start;
  return parse_i32_field(&cursor, end, out) && cursor == end;
}

static __attribute__((noinline)) int raw_parse_i64_slow(const char *start,
                                                        const char *end,
                                                        int64_t *out) {
  const char *cursor = start;
  return parse_i64_field(&cursor, end, out) && cursor == end;
}

static __attribute__((noinline)) int raw_parse_dec2_slow(const char *start,
                                                         const char *end,
                                                         int64_t *out) {
  const char *cursor = start;
  return parse_dec2_field(&cursor, end, out) && cursor == end;
}

static const int raw_civil_month_days[201 * 12] = {
      -25567, -25536, -25508, -25477, -25447, -25416, -25386, -25355, -25324, -25294, -25263, -25233,
      -25202, -25171, -25143, -25112, -25082, -25051, -25021, -24990, -24959, -24929, -24898, -24868,
      -24837, -24806, -24778, -24747, -24717, -24686, -24656, -24625, -24594, -24564, -24533, -24503,
      -24472, -24441, -24413, -24382, -24352, -24321, -24291, -24260, -24229, -24199, -24168, -24138,
      -24107, -24076, -24047, -24016, -23986, -23955, -23925, -23894, -23863, -23833, -23802, -23772,
      -23741, -23710, -23682, -23651, -23621, -23590, -23560, -23529, -23498, -23468, -23437, -23407,
      -23376, -23345, -23317, -23286, -23256, -23225, -23195, -23164, -23133, -23103, -23072, -23042,
      -23011, -22980, -22952, -22921, -22891, -22860, -22830, -22799, -22768, -22738, -22707, -22677,
      -22646, -22615, -22586, -22555, -22525, -22494, -22464, -22433, -22402, -22372, -22341, -22311,
      -22280, -22249, -22221, -22190, -22160, -22129, -22099, -22068, -22037, -22007, -21976, -21946,
      -21915, -21884, -21856, -21825, -21795, -21764, -21734, -21703, -21672, -21642, -21611, -21581,
      -21550, -21519, -21491, -21460, -21430, -21399, -21369, -21338, -21307, -21277, -21246, -21216,
      -21185, -21154, -21125, -21094, -21064, -21033, -21003, -20972, -20941, -20911, -20880, -20850,
      -20819, -20788, -20760, -20729, -20699, -20668, -20638, -20607, -20576, -20546, -20515, -20485,
      -20454, -20423, -20395, -20364, -20334, -20303, -20273, -20242, -20211, -20181, -20150, -20120,
      -20089, -20058, -20030, -19999, -19969, -19938, -19908, -19877, -19846, -19816, -19785, -19755,
      -19724, -19693, -19664, -19633, -19603, -19572, -19542, -19511, -19480, -19450, -19419, -19389,
      -19358, -19327, -19299, -19268, -19238, -19207, -19177, -19146, -19115, -19085, -19054, -19024,
      -18993, -18962, -18934, -18903, -18873, -18842, -18812, -18781, -18750, -18720, -18689, -18659,
      -18628, -18597, -18569, -18538, -18508, -18477, -18447, -18416, -18385, -18355, -18324, -18294,
      -18263, -18232, -18203, -18172, -18142, -18111, -18081, -18050, -18019, -17989, -17958, -17928,
      -17897, -17866, -17838, -17807, -17777, -17746, -17716, -17685, -17654, -17624, -17593, -17563,
      -17532, -17501, -17473, -17442, -17412, -17381, -17351, -17320, -17289, -17259, -17228, -17198,
      -17167, -17136, -17108, -17077, -17047, -17016, -16986, -16955, -16924, -16894, -16863, -16833,
      -16802, -16771, -16742, -16711, -16681, -16650, -16620, -16589, -16558, -16528, -16497, -16467,
      -16436, -16405, -16377, -16346, -16316, -16285, -16255, -16224, -16193, -16163, -16132, -16102,
      -16071, -16040, -16012, -15981, -15951, -15920, -15890, -15859, -15828, -15798, -15767, -15737,
      -15706, -15675, -15647, -15616, -15586, -15555, -15525, -15494, -15463, -15433, -15402, -15372,
      -15341, -15310, -15281, -15250, -15220, -15189, -15159, -15128, -15097, -15067, -15036, -15006,
      -14975, -14944, -14916, -14885, -14855, -14824, -14794, -14763, -14732, -14702, -14671, -14641,
      -14610, -14579, -14551, -14520, -14490, -14459, -14429, -14398, -14367, -14337, -14306, -14276,
      -14245, -14214, -14186, -14155, -14125, -14094, -14064, -14033, -14002, -13972, -13941, -13911,
      -13880, -13849, -13820, -13789, -13759, -13728, -13698, -13667, -13636, -13606, -13575, -13545,
      -13514, -13483, -13455, -13424, -13394, -13363, -13333, -13302, -13271, -13241, -13210, -13180,
      -13149, -13118, -13090, -13059, -13029, -12998, -12968, -12937, -12906, -12876, -12845, -12815,
      -12784, -12753, -12725, -12694, -12664, -12633, -12603, -12572, -12541, -12511, -12480, -12450,
      -12419, -12388, -12359, -12328, -12298, -12267, -12237, -12206, -12175, -12145, -12114, -12084,
      -12053, -12022, -11994, -11963, -11933, -11902, -11872, -11841, -11810, -11780, -11749, -11719,
      -11688, -11657, -11629, -11598, -11568, -11537, -11507, -11476, -11445, -11415, -11384, -11354,
      -11323, -11292, -11264, -11233, -11203, -11172, -11142, -11111, -11080, -11050, -11019, -10989,
      -10958, -10927, -10898, -10867, -10837, -10806, -10776, -10745, -10714, -10684, -10653, -10623,
      -10592, -10561, -10533, -10502, -10472, -10441, -10411, -10380, -10349, -10319, -10288, -10258,
      -10227, -10196, -10168, -10137, -10107, -10076, -10046, -10015, -9984, -9954, -9923, -9893,
      -9862, -9831, -9803, -9772, -9742, -9711, -9681, -9650, -9619, -9589, -9558, -9528,
      -9497, -9466, -9437, -9406, -9376, -9345, -9315, -9284, -9253, -9223, -9192, -9162,
      -9131, -9100, -9072, -9041, -9011, -8980, -8950, -8919, -8888, -8858, -8827, -8797,
      -8766, -8735, -8707, -8676, -8646, -8615, -8585, -8554, -8523, -8493, -8462, -8432,
      -8401, -8370, -8342, -8311, -8281, -8250, -8220, -8189, -8158, -8128, -8097, -8067,
      -8036, -8005, -7976, -7945, -7915, -7884, -7854, -7823, -7792, -7762, -7731, -7701,
      -7670, -7639, -7611, -7580, -7550, -7519, -7489, -7458, -7427, -7397, -7366, -7336,
      -7305, -7274, -7246, -7215, -7185, -7154, -7124, -7093, -7062, -7032, -7001, -6971,
      -6940, -6909, -6881, -6850, -6820, -6789, -6759, -6728, -6697, -6667, -6636, -6606,
      -6575, -6544, -6515, -6484, -6454, -6423, -6393, -6362, -6331, -6301, -6270, -6240,
      -6209, -6178, -6150, -6119, -6089, -6058, -6028, -5997, -5966, -5936, -5905, -5875,
      -5844, -5813, -5785, -5754, -5724, -5693, -5663, -5632, -5601, -5571, -5540, -5510,
      -5479, -5448, -5420, -5389, -5359, -5328, -5298, -5267, -5236, -5206, -5175, -5145,
      -5114, -5083, -5054, -5023, -4993, -4962, -4932, -4901, -4870, -4840, -4809, -4779,
      -4748, -4717, -4689, -4658, -4628, -4597, -4567, -4536, -4505, -4475, -4444, -4414,
      -4383, -4352, -4324, -4293, -4263, -4232, -4202, -4171, -4140, -4110, -4079, -4049,
      -4018, -3987, -3959, -3928, -3898, -3867, -3837, -3806, -3775, -3745, -3714, -3684,
      -3653, -3622, -3593, -3562, -3532, -3501, -3471, -3440, -3409, -3379, -3348, -3318,
      -3287, -3256, -3228, -3197, -3167, -3136, -3106, -3075, -3044, -3014, -2983, -2953,
      -2922, -2891, -2863, -2832, -2802, -2771, -2741, -2710, -2679, -2649, -2618, -2588,
      -2557, -2526, -2498, -2467, -2437, -2406, -2376, -2345, -2314, -2284, -2253, -2223,
      -2192, -2161, -2132, -2101, -2071, -2040, -2010, -1979, -1948, -1918, -1887, -1857,
      -1826, -1795, -1767, -1736, -1706, -1675, -1645, -1614, -1583, -1553, -1522, -1492,
      -1461, -1430, -1402, -1371, -1341, -1310, -1280, -1249, -1218, -1188, -1157, -1127,
      -1096, -1065, -1037, -1006, -976, -945, -915, -884, -853, -823, -792, -762,
      -731, -700, -671, -640, -610, -579, -549, -518, -487, -457, -426, -396,
      -365, -334, -306, -275, -245, -214, -184, -153, -122, -92, -61, -31,
      0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334,
      365, 396, 424, 455, 485, 516, 546, 577, 608, 638, 669, 699,
      730, 761, 790, 821, 851, 882, 912, 943, 974, 1004, 1035, 1065,
      1096, 1127, 1155, 1186, 1216, 1247, 1277, 1308, 1339, 1369, 1400, 1430,
      1461, 1492, 1520, 1551, 1581, 1612, 1642, 1673, 1704, 1734, 1765, 1795,
      1826, 1857, 1885, 1916, 1946, 1977, 2007, 2038, 2069, 2099, 2130, 2160,
      2191, 2222, 2251, 2282, 2312, 2343, 2373, 2404, 2435, 2465, 2496, 2526,
      2557, 2588, 2616, 2647, 2677, 2708, 2738, 2769, 2800, 2830, 2861, 2891,
      2922, 2953, 2981, 3012, 3042, 3073, 3103, 3134, 3165, 3195, 3226, 3256,
      3287, 3318, 3346, 3377, 3407, 3438, 3468, 3499, 3530, 3560, 3591, 3621,
      3652, 3683, 3712, 3743, 3773, 3804, 3834, 3865, 3896, 3926, 3957, 3987,
      4018, 4049, 4077, 4108, 4138, 4169, 4199, 4230, 4261, 4291, 4322, 4352,
      4383, 4414, 4442, 4473, 4503, 4534, 4564, 4595, 4626, 4656, 4687, 4717,
      4748, 4779, 4807, 4838, 4868, 4899, 4929, 4960, 4991, 5021, 5052, 5082,
      5113, 5144, 5173, 5204, 5234, 5265, 5295, 5326, 5357, 5387, 5418, 5448,
      5479, 5510, 5538, 5569, 5599, 5630, 5660, 5691, 5722, 5752, 5783, 5813,
      5844, 5875, 5903, 5934, 5964, 5995, 6025, 6056, 6087, 6117, 6148, 6178,
      6209, 6240, 6268, 6299, 6329, 6360, 6390, 6421, 6452, 6482, 6513, 6543,
      6574, 6605, 6634, 6665, 6695, 6726, 6756, 6787, 6818, 6848, 6879, 6909,
      6940, 6971, 6999, 7030, 7060, 7091, 7121, 7152, 7183, 7213, 7244, 7274,
      7305, 7336, 7364, 7395, 7425, 7456, 7486, 7517, 7548, 7578, 7609, 7639,
      7670, 7701, 7729, 7760, 7790, 7821, 7851, 7882, 7913, 7943, 7974, 8004,
      8035, 8066, 8095, 8126, 8156, 8187, 8217, 8248, 8279, 8309, 8340, 8370,
      8401, 8432, 8460, 8491, 8521, 8552, 8582, 8613, 8644, 8674, 8705, 8735,
      8766, 8797, 8825, 8856, 8886, 8917, 8947, 8978, 9009, 9039, 9070, 9100,
      9131, 9162, 9190, 9221, 9251, 9282, 9312, 9343, 9374, 9404, 9435, 9465,
      9496, 9527, 9556, 9587, 9617, 9648, 9678, 9709, 9740, 9770, 9801, 9831,
      9862, 9893, 9921, 9952, 9982, 10013, 10043, 10074, 10105, 10135, 10166, 10196,
      10227, 10258, 10286, 10317, 10347, 10378, 10408, 10439, 10470, 10500, 10531, 10561,
      10592, 10623, 10651, 10682, 10712, 10743, 10773, 10804, 10835, 10865, 10896, 10926,
      10957, 10988, 11017, 11048, 11078, 11109, 11139, 11170, 11201, 11231, 11262, 11292,
      11323, 11354, 11382, 11413, 11443, 11474, 11504, 11535, 11566, 11596, 11627, 11657,
      11688, 11719, 11747, 11778, 11808, 11839, 11869, 11900, 11931, 11961, 11992, 12022,
      12053, 12084, 12112, 12143, 12173, 12204, 12234, 12265, 12296, 12326, 12357, 12387,
      12418, 12449, 12478, 12509, 12539, 12570, 12600, 12631, 12662, 12692, 12723, 12753,
      12784, 12815, 12843, 12874, 12904, 12935, 12965, 12996, 13027, 13057, 13088, 13118,
      13149, 13180, 13208, 13239, 13269, 13300, 13330, 13361, 13392, 13422, 13453, 13483,
      13514, 13545, 13573, 13604, 13634, 13665, 13695, 13726, 13757, 13787, 13818, 13848,
      13879, 13910, 13939, 13970, 14000, 14031, 14061, 14092, 14123, 14153, 14184, 14214,
      14245, 14276, 14304, 14335, 14365, 14396, 14426, 14457, 14488, 14518, 14549, 14579,
      14610, 14641, 14669, 14700, 14730, 14761, 14791, 14822, 14853, 14883, 14914, 14944,
      14975, 15006, 15034, 15065, 15095, 15126, 15156, 15187, 15218, 15248, 15279, 15309,
      15340, 15371, 15400, 15431, 15461, 15492, 15522, 15553, 15584, 15614, 15645, 15675,
      15706, 15737, 15765, 15796, 15826, 15857, 15887, 15918, 15949, 15979, 16010, 16040,
      16071, 16102, 16130, 16161, 16191, 16222, 16252, 16283, 16314, 16344, 16375, 16405,
      16436, 16467, 16495, 16526, 16556, 16587, 16617, 16648, 16679, 16709, 16740, 16770,
      16801, 16832, 16861, 16892, 16922, 16953, 16983, 17014, 17045, 17075, 17106, 17136,
      17167, 17198, 17226, 17257, 17287, 17318, 17348, 17379, 17410, 17440, 17471, 17501,
      17532, 17563, 17591, 17622, 17652, 17683, 17713, 17744, 17775, 17805, 17836, 17866,
      17897, 17928, 17956, 17987, 18017, 18048, 18078, 18109, 18140, 18170, 18201, 18231,
      18262, 18293, 18322, 18353, 18383, 18414, 18444, 18475, 18506, 18536, 18567, 18597,
      18628, 18659, 18687, 18718, 18748, 18779, 18809, 18840, 18871, 18901, 18932, 18962,
      18993, 19024, 19052, 19083, 19113, 19144, 19174, 19205, 19236, 19266, 19297, 19327,
      19358, 19389, 19417, 19448, 19478, 19509, 19539, 19570, 19601, 19631, 19662, 19692,
      19723, 19754, 19783, 19814, 19844, 19875, 19905, 19936, 19967, 19997, 20028, 20058,
      20089, 20120, 20148, 20179, 20209, 20240, 20270, 20301, 20332, 20362, 20393, 20423,
      20454, 20485, 20513, 20544, 20574, 20605, 20635, 20666, 20697, 20727, 20758, 20788,
      20819, 20850, 20878, 20909, 20939, 20970, 21000, 21031, 21062, 21092, 21123, 21153,
      21184, 21215, 21244, 21275, 21305, 21336, 21366, 21397, 21428, 21458, 21489, 21519,
      21550, 21581, 21609, 21640, 21670, 21701, 21731, 21762, 21793, 21823, 21854, 21884,
      21915, 21946, 21974, 22005, 22035, 22066, 22096, 22127, 22158, 22188, 22219, 22249,
      22280, 22311, 22339, 22370, 22400, 22431, 22461, 22492, 22523, 22553, 22584, 22614,
      22645, 22676, 22705, 22736, 22766, 22797, 22827, 22858, 22889, 22919, 22950, 22980,
      23011, 23042, 23070, 23101, 23131, 23162, 23192, 23223, 23254, 23284, 23315, 23345,
      23376, 23407, 23435, 23466, 23496, 23527, 23557, 23588, 23619, 23649, 23680, 23710,
      23741, 23772, 23800, 23831, 23861, 23892, 23922, 23953, 23984, 24014, 24045, 24075,
      24106, 24137, 24166, 24197, 24227, 24258, 24288, 24319, 24350, 24380, 24411, 24441,
      24472, 24503, 24531, 24562, 24592, 24623, 24653, 24684, 24715, 24745, 24776, 24806,
      24837, 24868, 24896, 24927, 24957, 24988, 25018, 25049, 25080, 25110, 25141, 25171,
      25202, 25233, 25261, 25292, 25322, 25353, 25383, 25414, 25445, 25475, 25506, 25536,
      25567, 25598, 25627, 25658, 25688, 25719, 25749, 25780, 25811, 25841, 25872, 25902,
      25933, 25964, 25992, 26023, 26053, 26084, 26114, 26145, 26176, 26206, 26237, 26267,
      26298, 26329, 26357, 26388, 26418, 26449, 26479, 26510, 26541, 26571, 26602, 26632,
      26663, 26694, 26722, 26753, 26783, 26814, 26844, 26875, 26906, 26936, 26967, 26997,
      27028, 27059, 27088, 27119, 27149, 27180, 27210, 27241, 27272, 27302, 27333, 27363,
      27394, 27425, 27453, 27484, 27514, 27545, 27575, 27606, 27637, 27667, 27698, 27728,
      27759, 27790, 27818, 27849, 27879, 27910, 27940, 27971, 28002, 28032, 28063, 28093,
      28124, 28155, 28183, 28214, 28244, 28275, 28305, 28336, 28367, 28397, 28428, 28458,
      28489, 28520, 28549, 28580, 28610, 28641, 28671, 28702, 28733, 28763, 28794, 28824,
      28855, 28886, 28914, 28945, 28975, 29006, 29036, 29067, 29098, 29128, 29159, 29189,
      29220, 29251, 29279, 29310, 29340, 29371, 29401, 29432, 29463, 29493, 29524, 29554,
      29585, 29616, 29644, 29675, 29705, 29736, 29766, 29797, 29828, 29858, 29889, 29919,
      29950, 29981, 30010, 30041, 30071, 30102, 30132, 30163, 30194, 30224, 30255, 30285,
      30316, 30347, 30375, 30406, 30436, 30467, 30497, 30528, 30559, 30589, 30620, 30650,
      30681, 30712, 30740, 30771, 30801, 30832, 30862, 30893, 30924, 30954, 30985, 31015,
      31046, 31077, 31105, 31136, 31166, 31197, 31227, 31258, 31289, 31319, 31350, 31380,
      31411, 31442, 31471, 31502, 31532, 31563, 31593, 31624, 31655, 31685, 31716, 31746,
      31777, 31808, 31836, 31867, 31897, 31928, 31958, 31989, 32020, 32050, 32081, 32111,
      32142, 32173, 32201, 32232, 32262, 32293, 32323, 32354, 32385, 32415, 32446, 32476,
      32507, 32538, 32566, 32597, 32627, 32658, 32688, 32719, 32750, 32780, 32811, 32841,
      32872, 32903, 32932, 32963, 32993, 33024, 33054, 33085, 33116, 33146, 33177, 33207,
      33238, 33269, 33297, 33328, 33358, 33389, 33419, 33450, 33481, 33511, 33542, 33572,
      33603, 33634, 33662, 33693, 33723, 33754, 33784, 33815, 33846, 33876, 33907, 33937,
      33968, 33999, 34027, 34058, 34088, 34119, 34149, 34180, 34211, 34241, 34272, 34302,
      34333, 34364, 34393, 34424, 34454, 34485, 34515, 34546, 34577, 34607, 34638, 34668,
      34699, 34730, 34758, 34789, 34819, 34850, 34880, 34911, 34942, 34972, 35003, 35033,
      35064, 35095, 35123, 35154, 35184, 35215, 35245, 35276, 35307, 35337, 35368, 35398,
      35429, 35460, 35488, 35519, 35549, 35580, 35610, 35641, 35672, 35702, 35733, 35763,
      35794, 35825, 35854, 35885, 35915, 35946, 35976, 36007, 36038, 36068, 36099, 36129,
      36160, 36191, 36219, 36250, 36280, 36311, 36341, 36372, 36403, 36433, 36464, 36494,
      36525, 36556, 36584, 36615, 36645, 36676, 36706, 36737, 36768, 36798, 36829, 36859,
      36890, 36921, 36949, 36980, 37010, 37041, 37071, 37102, 37133, 37163, 37194, 37224,
      37255, 37286, 37315, 37346, 37376, 37407, 37437, 37468, 37499, 37529, 37560, 37590,
      37621, 37652, 37680, 37711, 37741, 37772, 37802, 37833, 37864, 37894, 37925, 37955,
      37986, 38017, 38045, 38076, 38106, 38137, 38167, 38198, 38229, 38259, 38290, 38320,
      38351, 38382, 38410, 38441, 38471, 38502, 38532, 38563, 38594, 38624, 38655, 38685,
      38716, 38747, 38776, 38807, 38837, 38868, 38898, 38929, 38960, 38990, 39021, 39051,
      39082, 39113, 39141, 39172, 39202, 39233, 39263, 39294, 39325, 39355, 39386, 39416,
      39447, 39478, 39506, 39537, 39567, 39598, 39628, 39659, 39690, 39720, 39751, 39781,
      39812, 39843, 39871, 39902, 39932, 39963, 39993, 40024, 40055, 40085, 40116, 40146,
      40177, 40208, 40237, 40268, 40298, 40329, 40359, 40390, 40421, 40451, 40482, 40512,
      40543, 40574, 40602, 40633, 40663, 40694, 40724, 40755, 40786, 40816, 40847, 40877,
      40908, 40939, 40967, 40998, 41028, 41059, 41089, 41120, 41151, 41181, 41212, 41242,
      41273, 41304, 41332, 41363, 41393, 41424, 41454, 41485, 41516, 41546, 41577, 41607,
      41638, 41669, 41698, 41729, 41759, 41790, 41820, 41851, 41882, 41912, 41943, 41973,
      42004, 42035, 42063, 42094, 42124, 42155, 42185, 42216, 42247, 42277, 42308, 42338,
      42369, 42400, 42428, 42459, 42489, 42520, 42550, 42581, 42612, 42642, 42673, 42703,
      42734, 42765, 42793, 42824, 42854, 42885, 42915, 42946, 42977, 43007, 43038, 43068,
      43099, 43130, 43159, 43190, 43220, 43251, 43281, 43312, 43343, 43373, 43404, 43434,
      43465, 43496, 43524, 43555, 43585, 43616, 43646, 43677, 43708, 43738, 43769, 43799,
      43830, 43861, 43889, 43920, 43950, 43981, 44011, 44042, 44073, 44103, 44134, 44164,
      44195, 44226, 44254, 44285, 44315, 44346, 44376, 44407, 44438, 44468, 44499, 44529,
      44560, 44591, 44620, 44651, 44681, 44712, 44742, 44773, 44804, 44834, 44865, 44895,
      44926, 44957, 44985, 45016, 45046, 45077, 45107, 45138, 45169, 45199, 45230, 45260,
      45291, 45322, 45350, 45381, 45411, 45442, 45472, 45503, 45534, 45564, 45595, 45625,
      45656, 45687, 45715, 45746, 45776, 45807, 45837, 45868, 45899, 45929, 45960, 45990,
      46021, 46052, 46081, 46112, 46142, 46173, 46203, 46234, 46265, 46295, 46326, 46356,
      46387, 46418, 46446, 46477, 46507, 46538, 46568, 46599, 46630, 46660, 46691, 46721,
      46752, 46783, 46811, 46842, 46872, 46903, 46933, 46964, 46995, 47025, 47056, 47086,
      47117, 47148, 47176, 47207, 47237, 47268, 47298, 47329, 47360, 47390, 47421, 47451,
      47482, 47513, 47541, 47572, 47602, 47633, 47663, 47694, 47725, 47755, 47786, 47816,
};

/* Exact ten-byte YYYY-MM-DD date parser: two-byte ASCII digit lookup rejects
 * non-digits while decoding year, month and day in one table pass, then reuses
 * the civil-day table for 1900..2100 and days_from_civil otherwise. */
static uint8_t raw_date_pair_lut[65536];

__attribute__((constructor)) static void raw_date_pair_lut_init(void) {
  memset(raw_date_pair_lut, 0xFF, sizeof raw_date_pair_lut);
  for (unsigned first = 0; first < 10u; ++first)
    for (unsigned second = 0; second < 10u; ++second) {
      uint16_t word = (uint16_t)(('0' + first) | (('0' + second) << 8));
      raw_date_pair_lut[word] = (uint8_t)(first * 10u + second);
    }
}

static RAW_ALWAYS_INLINE int raw_parse_date_fast(const char *p, size_t length,
                                                 int32_t *out) {
  if (length != 10u || p[4] != '-' || p[7] != '-')
    return 0;
  unsigned year_hi = raw_date_pair_lut[(uint16_t)raw_load_le16(p)];
  unsigned year_lo = raw_date_pair_lut[(uint16_t)raw_load_le16(p + 2)];
  unsigned month = raw_date_pair_lut[(uint16_t)raw_load_le16(p + 5)];
  unsigned day = raw_date_pair_lut[(uint16_t)raw_load_le16(p + 8)];
  if (((year_hi | year_lo | month | day) & 0x80u) != 0)
    return 0;
  unsigned year = year_hi * 100u + year_lo;
  if (month < 1u || month > 12u || day < 1u || day > 31u)
    return 0;
  if (year >= 1900u && year <= 2100u) {
    unsigned index = (year - 1900u) * 12u + month - 1u;
    *out = raw_civil_month_days[index] + (int)day - 1;
  } else {
    *out = days_from_civil((int)year, month, day);
  }
  return 1;
}

static RAW_ALWAYS_INLINE int raw_parse_date_pair_fast(const char *p0,
                                                       const char *p1,
                                                       int32_t *out0,
                                                       int32_t *out1) {
  return raw_parse_date_fast(p0, 10u, out0) &&
         raw_parse_date_fast(p1, 10u, out1);
}

static RAW_ALWAYS_INLINE int parse_date_field(const char **cursor,
                                              const char *limit,
                                              int32_t *out) {
  const char *p = *cursor;
  if ((size_t)(limit - p) < 10u || p[4] != '-' || p[7] != '-')
    return 0;
  uint32_t year_word = raw_load_le32(p);
  uint32_t month_word = raw_load_le16(p + 5);
  uint32_t day_word = raw_load_le16(p + 8);
  if (!raw_digits4(year_word) || !raw_digits2(month_word) ||
      !raw_digits2(day_word))
    return 0;
  unsigned year = raw_value4(year_word);
  unsigned month = raw_value2(month_word);
  unsigned day = raw_value2(day_word);
  if (month < 1u || month > 12u || day < 1u || day > 31u)
    return 0;
  if (year >= 1900u && year <= 2100u) {
    unsigned index = (year - 1900u) * 12u + month - 1u;
    *out = raw_civil_month_days[index] + (int)day - 1;
  } else {
    *out = days_from_civil((int)year, month, day);
  }
  *cursor = p + 10;
  return 1;
}

static int parse_f64(const char *start, const char *end, double *out) {
  size_t length = (size_t)(end - start);
  if (length == 0 || length >= 128u)
    return 0;
  char copy[128];
  memcpy(copy, start, length);
  copy[length] = '\0';
  char *parse_end = NULL;
  errno = 0;
  double value = strtod(copy, &parse_end);
  if (errno != 0 || parse_end != copy + length)
    return 0;
  *out = value;
  return 1;
}

int aigen_raw_parse_scalar(aigen_raw_type type, const char *text,
                           uint32_t length, int64_t *out) {
  if (!text || !out)
    return 0;
  const char *cursor = text;
  const char *limit = text + length;
  switch (type) {
  case AIGEN_RAW_I32: {
    int32_t value = 0;
    if (!parse_i32_field(&cursor, limit, &value) || cursor != limit)
      return 0;
    *out = (int64_t)value;
    return 1;
  }
  case AIGEN_RAW_I64: {
    int64_t value = 0;
    if (!parse_i64_field(&cursor, limit, &value) || cursor != limit)
      return 0;
    *out = value;
    return 1;
  }
  case AIGEN_RAW_DEC2: {
    int64_t value = 0;
    if (!parse_dec2_field(&cursor, limit, &value) || cursor != limit)
      return 0;
    *out = value;
    return 1;
  }
  case AIGEN_RAW_DATE: {
    int32_t value = 0;
    if (!parse_date_field(&cursor, limit, &value) || cursor != limit)
      return 0;
    *out = (int64_t)value;
    return 1;
  }
  case AIGEN_RAW_F64:
  case AIGEN_RAW_STR:
    return 0;
  }
  return 0;
}

static RAW_ALWAYS_INLINE int raw_runtime_i32(const char *text,
                                             uint32_t length,
                                             int64_t *out) {
  if (length == 0 || length > 8)
    return aigen_raw_parse_scalar(AIGEN_RAW_I32, text, length, out);
  uint64_t word = 0;
  memcpy(&word, text, sizeof(word));
  uint64_t aligned =
      (word << ((8u - length) * 8u)) | raw_digit_pad[length];
  uint64_t value = 0;
  if (!raw_convert_digits8(aligned, &value))
    return aigen_raw_parse_scalar(AIGEN_RAW_I32, text, length, out);
  *out = (int64_t)value;
  return 1;
}

static RAW_ALWAYS_INLINE int raw_runtime_text_keep(
    const aigen_raw_filter *filter, const char *text, uint32_t length) {
  int64_t key = 0;
  if (raw_runtime_i32(text, length, &key)) {
    if (key < filter->runtime_min || key > filter->runtime_max)
      return 0;
    uint64_t offset = (uint64_t)(key - filter->runtime_min);
    if (!((filter->runtime_bits[offset >> 6] >> (offset & 63u)) & 1ull))
      return 0;
  }
  return 1;
}

static RAW_ALWAYS_INLINE int raw_runtime_slice_keep(
    const aigen_raw_filter *filter, const char *base,
    const aigen_raw_slice *slice) {
  uint64_t packed = 0;
  memcpy(&packed, slice, sizeof(packed));
  return raw_runtime_text_keep(filter,
                               base + (packed & AIGEN_RAW_SLICE_MAX_OFFSET),
                               (uint32_t)(packed >> 40));
}

static RAW_ALWAYS_INLINE int raw_filter_parse_numeric(uint8_t type,
                                                      const char *start,
                                                      const char *limit,
                                                      int64_t *value_out) {
  const char *cursor = start;
  switch ((aigen_raw_type)type) {
  case AIGEN_RAW_DATE: {
    int32_t parsed = 0;
    int valid =
        raw_parse_date_fast(start, (uint32_t)(limit - start), &parsed);
    *value_out = parsed;
    return valid;
  }
  case AIGEN_RAW_I32: {
    int32_t parsed = 0;
    int valid = parse_i32_field(&cursor, limit, &parsed) && cursor == limit;
    *value_out = parsed;
    return valid;
  }
  case AIGEN_RAW_I64: {
    int64_t parsed = 0;
    int valid = parse_i64_field(&cursor, limit, &parsed) && cursor == limit;
    *value_out = parsed;
    return valid;
  }
  case AIGEN_RAW_DEC2: {
    int64_t parsed = 0;
    int valid = parse_dec2_field(&cursor, limit, &parsed) && cursor == limit;
    *value_out = parsed;
    return valid;
  }
  default:
    return 0;
  }
}

static RAW_ALWAYS_INLINE int raw_filter_numeric_compare(int64_t value,
                                                        uint8_t op,
                                                        int64_t constant) {
  switch ((aigen_raw_filter_op)op) {
  case AIGEN_RAW_FILTER_EQ:
    return value == constant;
  case AIGEN_RAW_FILTER_NE:
    return value != constant;
  case AIGEN_RAW_FILTER_LT:
    return value < constant;
  case AIGEN_RAW_FILTER_LE:
    return value <= constant;
  case AIGEN_RAW_FILTER_GT:
    return value > constant;
  case AIGEN_RAW_FILTER_GE:
    return value >= constant;
  default:
    return 1;
  }
}

static RAW_ALWAYS_INLINE int raw_filter_field_text_keep(
    const aigen_raw_filter *filter, const char *start, uint32_t length,
    uint32_t leaf_mask, uint8_t type) {
  int64_t value = 0;
  if (!raw_filter_parse_numeric(type, start, start + length, &value))
    return 1;
  while (leaf_mask != 0) {
    unsigned index = (unsigned)__builtin_ctz(leaf_mask);
    leaf_mask &= leaf_mask - 1u;
    const aigen_raw_filter_leaf *leaf = &filter->leaf[index];
    if (!raw_filter_numeric_compare(value, leaf->op, leaf->constant))
      return 0;
  }
  return 1;
}

typedef struct {
  uint8_t kind;
  uint8_t type;
  uint8_t op;
  uint8_t single_index;
  int64_t low;
  int64_t high;
  uint32_t leaf_mask;
} raw_filter_field_check;

static RAW_ALWAYS_INLINE int raw_filter_check_keep(
    const raw_filter_field_check *check, const aigen_raw_filter *filter,
    const char *start, uint32_t length) {
  if (check->kind == 1 || check->kind == 3) {
    int64_t value = 0;
    if (!raw_filter_parse_numeric(check->type, start, start + length, &value))
      return 1;
    if (check->kind == 1)
      return raw_filter_numeric_compare(value, check->op, check->low);
    return value >= check->low && value <= check->high;
  }
  return raw_filter_field_text_keep(filter, start, length, check->leaf_mask,
                                    check->type);
}

static RAW_ALWAYS_INLINE int raw_filter_keep(const aigen_raw_filter *filter,
                                             const char *base,
                                             const aigen_raw_slice *row_slices) {
  if (filter->runtime_active &&
      !raw_runtime_slice_keep(filter, base,
                              &row_slices[filter->runtime_column]))
    return 0;
  int32_t cached_column = -1;
  int64_t cached_value = 0;
  int cached_valid = 0;
  for (uint32_t index = 0; index < filter->leaf_count; ++index) {
    const aigen_raw_filter_leaf *leaf = &filter->leaf[index];
    if ((int32_t)leaf->column != cached_column) {
      const aigen_raw_slice slice = row_slices[leaf->column];
      const char *start = base + slice.offset;
      const char *limit = start + slice.length;
      const char *cursor = start;
      int64_t value = 0;
      int valid = 0;
      switch ((aigen_raw_type)leaf->type) {
      case AIGEN_RAW_DATE: {
        int32_t parsed = 0;
        valid = raw_parse_date_fast(start, slice.length, &parsed);
        value = parsed;
        break;
      }
      case AIGEN_RAW_I32: {
        int32_t parsed = 0;
        valid = parse_i32_field(&cursor, limit, &parsed) && cursor == limit;
        value = parsed;
        break;
      }
      case AIGEN_RAW_I64: {
        int64_t parsed = 0;
        valid = parse_i64_field(&cursor, limit, &parsed) && cursor == limit;
        value = parsed;
        break;
      }
      case AIGEN_RAW_DEC2: {
        int64_t parsed = 0;
        valid = parse_dec2_field(&cursor, limit, &parsed) && cursor == limit;
        value = parsed;
        break;
      }
      default:
        valid = 0;
        break;
      }
      cached_column = (int32_t)leaf->column;
      cached_value = value;
      cached_valid = valid;
    }
    if (!cached_valid)
      continue;
    int keep = 0;
    switch ((aigen_raw_filter_op)leaf->op) {
    case AIGEN_RAW_FILTER_EQ:
      keep = cached_value == leaf->constant;
      break;
    case AIGEN_RAW_FILTER_NE:
      keep = cached_value != leaf->constant;
      break;
    case AIGEN_RAW_FILTER_LT:
      keep = cached_value < leaf->constant;
      break;
    case AIGEN_RAW_FILTER_LE:
      keep = cached_value <= leaf->constant;
      break;
    case AIGEN_RAW_FILTER_GT:
      keep = cached_value > leaf->constant;
      break;
    case AIGEN_RAW_FILTER_GE:
      keep = cached_value >= leaf->constant;
      break;
    }
    if (!keep)
      return 0;
  }
  return 1;
}

/* Internal field type sentinel for skipped or compact-lazy raw fields. */
#define RAW_FIELD_SKIP 0xFFu

typedef struct {
  aigen_raw_table *table;
  const char *path;
  char *error;
  size_t error_capacity;
  uint32_t field_count;
  uint32_t field;
  uint64_t line;
  uint64_t line_base;
  const char *field_start;
  int32_t field_column[AIGEN_RAW_FIELD_LIMIT];
  uint8_t field_type[AIGEN_RAW_FIELD_LIMIT];
  void *field_target[AIGEN_RAW_FIELD_LIMIT];
} RawParser;

static int raw_field_error(RawParser *parser, uint32_t field, uint64_t row,
                           const char *expected) {
  int32_t column = parser->field_column[field];
  if (parser->error && parser->error_capacity && column >= 0)
    snprintf(parser->error, parser->error_capacity,
             "raw source: %s line %llu column %s is not %s", parser->path,
             (unsigned long long)(parser->line_base + row + 1),
             parser->table->columns[column].name, expected);
  return 0;
}

static RAW_ALWAYS_INLINE int raw_store_field(RawParser *parser,
                                             const char *base,
                                             const char *safe_end,
                                             uint32_t field, uint64_t row,
                                             const char *start, const char *end,
                                             int strip_cr) {
  if (strip_cr && end > start && end[-1] == '\r')
    end--;
  uint8_t raw_type = parser->field_type[field];
  if (raw_type == RAW_FIELD_SKIP)
    return 1;
  void *target = parser->field_target[field];
  if (raw_type == AIGEN_RAW_DEC2) {
    int64_t fast = 0;
    if (raw_parse_dec2_fast(start, end, safe_end, &fast)) {
      ((int64_t *)target)[row] = fast;
      return 1;
    }
    int64_t value = 0;
    if (!raw_parse_dec2_slow(start, end, &value))
      return raw_field_error(parser, field, row, "numeric");
    ((int64_t *)target)[row] = value;
    return 1;
  }
  if (raw_type == AIGEN_RAW_I32) {
    uint64_t fast = 0;
    if (raw_parse_short_digits(start, (size_t)(end - start), safe_end,
                               &fast)) {
      ((int32_t *)target)[row] = (int32_t)fast;
      return 1;
    }
    int32_t value = 0;
    if (!raw_parse_i32_slow(start, end, &value))
      return raw_field_error(parser, field, row, "i32");
    ((int32_t *)target)[row] = value;
    return 1;
  }
  if (raw_type == AIGEN_RAW_STR) {
    aigen_raw_slice *slices = target;
    slices[row] = aigen_raw_slice_make(
        (uint64_t)(start - base), (uint32_t)(end - start));
    return 1;
  }
  if (raw_type == AIGEN_RAW_DATE) {
    int32_t value = 0;
    if (!raw_parse_date_fast(start, (size_t)(end - start), &value))
      return raw_field_error(parser, field, row, "date");
    ((int32_t *)target)[row] = value;
    return 1;
  }
  if (raw_type == AIGEN_RAW_I64) {
    uint64_t fast = 0;
    if (raw_parse_short_digits(start, (size_t)(end - start), safe_end,
                               &fast)) {
      ((int64_t *)target)[row] = (int64_t)fast;
      return 1;
    }
    int64_t value = 0;
    if (!raw_parse_i64_slow(start, end, &value))
      return raw_field_error(parser, field, row, "numeric");
    ((int64_t *)target)[row] = value;
    return 1;
  }
  if (raw_type == AIGEN_RAW_F64) {
    double value = 0.0;
    if (!parse_f64(start, end, &value))
      return raw_field_error(parser, field, row, "f64");
    ((double *)target)[row] = value;
    return 1;
  }
  return 0;
}

static inline uint32_t delimiter_mask16(const unsigned char *data) {
#if defined(__SSE2__)
  __m128i bytes = _mm_loadu_si128((const __m128i *)data);
  __m128i tabs = _mm_cmpeq_epi8(bytes, _mm_set1_epi8('\t'));
  __m128i lines = _mm_cmpeq_epi8(bytes, _mm_set1_epi8('\n'));
  return (uint32_t)_mm_movemask_epi8(_mm_or_si128(tabs, lines));
#else
  uint32_t mask = 0;
  for (unsigned index = 0; index < 16u; ++index) {
    unsigned char value = data[index];
    if (value == '\t' || value == '\n')
      mask |= 1u << index;
  }
  return mask;
#endif
}

static inline uint32_t raw_line_mask16(const unsigned char *data) {
#if defined(__SSE2__)
  __m128i bytes = _mm_loadu_si128((const __m128i *)data);
  return (uint32_t)_mm_movemask_epi8(
      _mm_cmpeq_epi8(bytes, _mm_set1_epi8('\n')));
#else
  uint32_t mask = 0;
  for (unsigned index = 0; index < 16u; ++index)
    if (data[index] == '\n')
      mask |= 1u << index;
  return mask;
#endif
}

typedef struct {
  uint32_t masks;
  uint32_t lines;
} raw_delimiter_pair;

static inline raw_delimiter_pair delimiter_pair16(const unsigned char *data) {
  raw_delimiter_pair result;
#if defined(__SSE2__)
  __m128i bytes = _mm_loadu_si128((const __m128i *)data);
  __m128i tabs = _mm_cmpeq_epi8(bytes, _mm_set1_epi8('\t'));
  __m128i lines = _mm_cmpeq_epi8(bytes, _mm_set1_epi8('\n'));
  result.lines = (uint32_t)_mm_movemask_epi8(lines);
  result.masks = (uint32_t)_mm_movemask_epi8(_mm_or_si128(tabs, lines));
#else
  uint32_t masks = 0;
  uint32_t lines = 0;
  for (unsigned index = 0; index < 16u; ++index) {
    unsigned char value = data[index];
    if (value == '\n') {
      lines |= 1u << index;
      masks |= 1u << index;
    } else if (value == '\t') {
      masks |= 1u << index;
    }
  }
  result.masks = masks;
  result.lines = lines;
#endif
  return result;
}



static RAW_ALWAYS_INLINE const char *raw_row_find_newline(
    const char *row_start, const char *file_end) {
  const char *cursor = row_start;
#if defined(__SSE2__)
  while ((size_t)(file_end - cursor) >= 16u) {
    __m128i bytes = _mm_loadu_si128((const __m128i *)cursor);
    __m128i lines = _mm_cmpeq_epi8(bytes, _mm_set1_epi8('\n'));
    uint32_t mask = (uint32_t)_mm_movemask_epi8(lines);
    if (mask != 0)
      return cursor + __builtin_ctz(mask);
    cursor += 16u;
  }
#endif
  while (cursor < file_end) {
    if (*cursor == '\n')
      return cursor;
    cursor++;
  }
  return file_end;
}

static RAW_ALWAYS_INLINE uint32_t raw_popcount64(uint64_t value) {
  value = value - ((value >> 1) & UINT64_C(0x5555555555555555));
  value = (value & UINT64_C(0x3333333333333333)) +
          ((value >> 2) & UINT64_C(0x3333333333333333));
  value = (value + (value >> 4)) & UINT64_C(0x0F0F0F0F0F0F0F0F);
  return (uint32_t)((value * UINT64_C(0x0101010101010101)) >> 56);
}

#if defined(__x86_64__) && defined(__GNUC__) && !defined(__clang__)
#define RAW_HAVE_PDEP_ASM 1
static RAW_ALWAYS_INLINE uint64_t raw_pdep64(uint64_t mask, uint64_t value) {
  uint64_t result = 0;
  __asm__("pdep %1, %2, %0" : "=r"(result) : "r"(mask), "r"(value));
  return result;
}
#endif

static int row_count_overflows(uint64_t rows, size_t width) {
  return width != 0 && rows > (uint64_t)(SIZE_MAX / width);
}

static size_t type_width(aigen_raw_type type) {
  switch (type) {
  case AIGEN_RAW_I32:
  case AIGEN_RAW_DATE:
    return sizeof(int32_t);
  case AIGEN_RAW_I64:
  case AIGEN_RAW_DEC2:
    return sizeof(int64_t);
  case AIGEN_RAW_F64:
    return sizeof(double);
  case AIGEN_RAW_STR:
    return sizeof(aigen_raw_slice);
  }
  return 0;
}

static int raw_map_file(const char *path, const unsigned char **data,
                        unsigned char **owned, int *mapped, uint64_t *bytes,
                        char *error, size_t error_capacity) {
  *data = NULL;
  *owned = NULL;
  *mapped = 0;
  *bytes = 0;
  int descriptor = open(path, O_RDONLY);
  if (descriptor < 0) {
    if (error && error_capacity)
      snprintf(error, error_capacity, "raw source: cannot open %s: %s", path,
               strerror(errno));
    return 0;
  }
  struct stat status;
  if (fstat(descriptor, &status) != 0 || !S_ISREG(status.st_mode)) {
    close(descriptor);
    set_error(error, error_capacity, "raw source: not a regular file");
    return 0;
  }
  uint64_t total = (uint64_t)status.st_size;
  if (total > AIGEN_RAW_SLICE_MAX_OFFSET) {
    close(descriptor);
    set_error(error, error_capacity, "raw source: file exceeds slice range");
    return 0;
  }
  const unsigned char *mapping_data = NULL;
  unsigned char *copy_data = NULL;
  int is_mapped = 0;
  if (total > 0) {
    size_t page = (size_t)sysconf(_SC_PAGESIZE);
    if (page == 0 || (page & (page - 1u)) != 0)
      page = 4096u;
    if (total <= (uint64_t)(SIZE_MAX - page * 2u)) {
      size_t file_span = ((size_t)total + page - 1u) & ~(page - 1u);
      void *reserve = mmap(NULL, file_span + page, PROT_READ,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
      if (reserve != MAP_FAILED) {
        void *mapping = mmap(reserve, file_span, PROT_READ,
                             MAP_PRIVATE | MAP_FIXED, descriptor, 0);
        if (mapping != MAP_FAILED) {
          mapping_data = mapping;
          is_mapped = 1;
          (void)posix_madvise(mapping, file_span, POSIX_MADV_SEQUENTIAL);
          (void)madvise(mapping, file_span, MADV_DONTDUMP);
        } else {
          (void)munmap(reserve, file_span + page);
        }
      }
    }
    if (!is_mapped) {
      if (total > (uint64_t)(SIZE_MAX - 64u)) {
        close(descriptor);
        set_error(error, error_capacity, "raw source: allocation failed");
        return 0;
      }
      copy_data = malloc((size_t)total + 64u);
      if (!copy_data) {
        close(descriptor);
        set_error(error, error_capacity, "raw source: allocation failed");
        return 0;
      }
      memset(copy_data + (size_t)total, 0, 64u);
      size_t offset = 0;
      while (offset < (size_t)total) {
        ssize_t got = read(descriptor, copy_data + offset,
                           (size_t)total - offset);
        if (got <= 0) {
          if (got < 0 && errno == EINTR)
            continue;
          free(copy_data);
          close(descriptor);
          set_error(error, error_capacity, "raw source: read failed");
          return 0;
        }
        offset += (size_t)got;
      }
      mapping_data = copy_data;
    }
  }
  close(descriptor);
  *data = mapping_data;
  *owned = copy_data;
  *mapped = is_mapped;
  *bytes = total;
  return 1;
}

static size_t raw_mapped_span(uint64_t bytes) {
  size_t page = (size_t)sysconf(_SC_PAGESIZE);
  if (page == 0 || (page & (page - 1u)) != 0)
    page = 4096u;
  if (bytes > (uint64_t)(SIZE_MAX - page * 2u))
    return (size_t)bytes;
  size_t file_span = ((size_t)bytes + page - 1u) & ~(page - 1u);
  return file_span + page;
}

static void raw_unmap_file(const unsigned char *data, unsigned char *owned,
                           uint64_t bytes, int mapped) {
  if (mapped && data)
    (void)munmap((void *)data, raw_mapped_span(bytes));
  free(owned);
}

#if defined(RAW_EAGER_PARALLEL)
static uint64_t raw_count_newlines(const unsigned char *data, size_t length) {
  uint64_t rows = 0;
#if defined(__SSE2__)
  const __m128i newline = _mm_set1_epi8('\n');
  while (length >= 16u) {
    __m128i bytes = _mm_loadu_si128((const __m128i *)data);
    uint32_t mask = (uint32_t)_mm_movemask_epi8(
        _mm_cmpeq_epi8(bytes, newline));
    rows += raw_popcount64(mask);
    data += 16u;
    length -= 16u;
  }
#endif
  while (length != 0) {
    rows += (uint64_t)(*data++ == '\n');
    length--;
  }
  return rows;
}
#endif

enum {
  RAW_EAGER_LAYOUT_GENERIC = 0,
  RAW_EAGER_LAYOUT_I32_I32 = 1,
  RAW_EAGER_LAYOUT_SKIP_I32_STR = 2,
};

static int __attribute__((noinline))
raw_eager_layout_kind(const RawParser *parser) {
  if (parser->field_count == 2u && parser->field_column[0] >= 0 &&
      parser->field_column[1] >= 0 && parser->field_type[0] == AIGEN_RAW_I32 &&
      parser->field_type[1] == AIGEN_RAW_I32)
    return RAW_EAGER_LAYOUT_I32_I32;
  if (parser->field_count == 3u && parser->field_column[0] < 0 &&
      parser->field_type[0] == RAW_FIELD_SKIP &&
      parser->field_column[1] >= 0 &&
      parser->field_type[1] == AIGEN_RAW_I32 &&
      parser->field_column[2] >= 0 &&
      parser->field_type[2] == AIGEN_RAW_STR)
    return RAW_EAGER_LAYOUT_SKIP_I32_STR;
  return RAW_EAGER_LAYOUT_GENERIC;
}

static RAW_ALWAYS_INLINE int raw_eager_store_i32(
    RawParser *parser, uint32_t field, uint64_t row, const char *start,
    const char *end, const char *safe_end, int strip_cr, int32_t *target) {
  if (strip_cr && end > start && end[-1] == '\r')
    end--;
  uint64_t fast = 0;
  if (raw_parse_short_digits(start, (size_t)(end - start), safe_end, &fast)) {
    target[row] = (int32_t)fast;
    return 1;
  }
  int32_t value = 0;
  if (!raw_parse_i32_slow(start, end, &value))
    return raw_field_error(parser, field, row, "i32");
  target[row] = value;
  return 1;
}

static int RAW_HOT_OPT RAW_HOT_ALIGN RAW_MULTIVERSION
raw_parse_eager_i32_i32_range(const RawParser *template_parser,
                              const unsigned char *data,
                              uint64_t total_bytes, uint64_t start,
                              uint64_t end, uint64_t row_base, char *error,
                              size_t error_capacity, uint64_t *rows_out) {
  RawParser parser = *template_parser;
  parser.error = error;
  parser.error_capacity = error_capacity;
  parser.line_base = row_base;
  int32_t *target0 = (int32_t *)parser.field_target[0] + row_base;
  int32_t *target1 = (int32_t *)parser.field_target[1] + row_base;
  const char *base = (const char *)data;
  const char *safe_end = raw_safe_end(base, total_bytes);
  const char *field_start = base + (size_t)start;
  uint32_t field = 0;
  uint64_t line = 0;
  uint64_t pending_aligned = 0;
  const char *pending_start = NULL;
  const char *pending_end = NULL;
  int pending_valid = 0;
#define EAGER32_DELIM(position, delimiter)                                     \
  do {                                                                         \
    const char *field_end = base + (position);                                 \
    if (field == 0) {                                                          \
      if ((delimiter) != '\t')                                                 \
        goto field_count_error;                                                \
      if (raw_prepare_short_digits(field_start,                               \
                                   (size_t)(field_end - field_start),          \
                                   safe_end, &pending_aligned)) {              \
        pending_start = field_start;                                           \
        pending_end = field_end;                                               \
        pending_valid = 1;                                                     \
      } else {                                                                 \
        pending_valid = 0;                                                     \
        if (!raw_eager_store_i32(&parser, 0, line, field_start, field_end,     \
                                 safe_end, 0, target0))                        \
          goto fail;                                                           \
      }                                                                        \
      field = 1;                                                               \
    } else {                                                                   \
      if ((delimiter) != '\n')                                                 \
        goto field_count_error;                                                \
      const char *end1 = field_end;                                            \
      if (end1 > field_start && end1[-1] == '\r')                              \
        end1--;                                                                \
      uint64_t second_aligned = 0;                                             \
      int paired = 0;                                                          \
      if (pending_valid &&                                                     \
          raw_prepare_short_digits(field_start,                               \
                                   (size_t)(end1 - field_start), safe_end,      \
                                   &second_aligned)) {                         \
        uint64_t value0 = 0;                                                   \
        uint64_t value1 = 0;                                                   \
        if (raw_convert_digits8_pair(pending_aligned, second_aligned,          \
                                     &value0, &value1)) {                      \
          target0[line] = (int32_t)value0;                                     \
          target1[line] = (int32_t)value1;                                     \
          paired = 1;                                                          \
        }                                                                      \
      }                                                                        \
      if (!paired) {                                                           \
        if (pending_valid) {                                                   \
          int32_t slow0 = 0;                                                   \
          if (!raw_parse_i32_slow(pending_start, pending_end, &slow0)) {       \
            (void)raw_field_error(&parser, 0, line, "i32");                    \
            goto fail;                                                         \
          }                                                                    \
          target0[line] = slow0;                                               \
        }                                                                      \
        if (pending_valid &&                                                   \
            raw_prepare_short_digits(field_start,                              \
                                     (size_t)(end1 - field_start), safe_end,   \
                                     &second_aligned)) {                       \
          int32_t slow1 = 0;                                                   \
          if (!raw_parse_i32_slow(field_start, end1, &slow1)) {                \
            (void)raw_field_error(&parser, 1, line, "i32");                    \
            goto fail;                                                         \
          }                                                                    \
          target1[line] = slow1;                                               \
        } else if (!raw_eager_store_i32(&parser, 1, line, field_start,         \
                                        field_end, safe_end, 1, target1))      \
          goto fail;                                                           \
      }                                                                        \
      pending_valid = 0;                                                       \
      field = 0;                                                               \
      line++;                                                                  \
    }                                                                          \
    field_start = field_end + 1;                                               \
  } while (0)

  size_t position = (size_t)start;
  size_t length = (size_t)end;
  while (position + 64u <= length) {
    uint64_t mask =
        (uint64_t)delimiter_mask16(data + position) |
        ((uint64_t)delimiter_mask16(data + position + 16u) << 16) |
        ((uint64_t)delimiter_mask16(data + position + 32u) << 32) |
        ((uint64_t)delimiter_mask16(data + position + 48u) << 48);
    while (mask) {
      unsigned bit = (unsigned)__builtin_ctzll(mask);
      EAGER32_DELIM(position + bit, data[position + bit]);
      mask &= mask - 1u;
    }
    position += 64u;
  }
  while (position + 16u <= length) {
    uint32_t mask = delimiter_mask16(data + position);
    while (mask) {
      unsigned bit = (unsigned)__builtin_ctz(mask);
      EAGER32_DELIM(position + bit, data[position + bit]);
      mask &= mask - 1u;
    }
    position += 16u;
  }
  while (position < length) {
    unsigned char delimiter = data[position];
    if (delimiter == '\t' || delimiter == '\n')
      EAGER32_DELIM(position, delimiter);
    position++;
  }
  const char *limit = base + (size_t)end;
  if (field > 0 || field_start < limit) {
    if (field + 1u != 2u)
      goto field_count_error;
    if (pending_valid) {
      int32_t slow0 = 0;
      if (!raw_parse_i32_slow(pending_start, pending_end, &slow0)) {
        (void)raw_field_error(&parser, 0, line, "i32");
        goto fail;
      }
      target0[line] = slow0;
    }
    if (!raw_eager_store_i32(&parser, 1, line, field_start, limit, safe_end, 1,
                             target1))
      goto fail;
    line++;
  }
#undef EAGER32_DELIM
  *rows_out = line;
  return 1;

field_count_error:
  if (error && error_capacity)
    snprintf(error, error_capacity,
             "raw source: %s line %llu has wrong field count", parser.path,
             (unsigned long long)(row_base + line + 1));
  return 0;
fail:
  return 0;
}

static int RAW_HOT_OPT RAW_HOT_ALIGN RAW_MULTIVERSION
raw_parse_eager_skip_i32_str_range(const RawParser *template_parser,
                                   const unsigned char *data,
                                   uint64_t total_bytes, uint64_t start,
                                   uint64_t end, uint64_t row_base,
                                   char *error, size_t error_capacity,
                                   uint64_t *rows_out) {
  RawParser parser = *template_parser;
  parser.error = error;
  parser.error_capacity = error_capacity;
  parser.line_base = row_base;
  int32_t *target1 = (int32_t *)parser.field_target[1] + row_base;
  aigen_raw_slice *target2 =
      (aigen_raw_slice *)parser.field_target[2] + row_base;
  const char *base = (const char *)data;
  const char *safe_end = raw_safe_end(base, total_bytes);
  const char *field_start = base + (size_t)start;
  uint32_t field = 0;
  uint64_t line = 0;

#define EAGERSKIP_DELIM(position, delimiter)                                   \
  do {                                                                         \
    const char *field_end = base + (position);                                 \
    if (field == 0) {                                                          \
      if ((delimiter) != '\t')                                                 \
        goto field_count_error;                                                \
      field = 1;                                                               \
    } else if (field == 1) {                                                   \
      if ((delimiter) != '\t')                                                 \
        goto field_count_error;                                                \
      if (!raw_eager_store_i32(&parser, 1, line, field_start, field_end,       \
                               safe_end, 0, target1))                          \
        goto fail;                                                             \
      field = 2;                                                               \
    } else {                                                                   \
      if ((delimiter) != '\n')                                                 \
        goto field_count_error;                                                \
      const char *slice_end = field_end;                                       \
      if (slice_end > field_start && slice_end[-1] == '\r')                    \
        slice_end--;                                                           \
      target2[line] =                                                          \
          aigen_raw_slice_make((uint64_t)(field_start - base),                 \
                               (uint32_t)(slice_end - field_start));           \
      field = 0;                                                               \
      line++;                                                                  \
    }                                                                          \
    field_start = field_end + 1;                                               \
  } while (0)

  size_t position = (size_t)start;
  size_t length = (size_t)end;
  while (position + 64u <= length) {
    uint64_t mask =
        (uint64_t)delimiter_mask16(data + position) |
        ((uint64_t)delimiter_mask16(data + position + 16u) << 16) |
        ((uint64_t)delimiter_mask16(data + position + 32u) << 32) |
        ((uint64_t)delimiter_mask16(data + position + 48u) << 48);
    while (mask) {
      unsigned bit = (unsigned)__builtin_ctzll(mask);
      EAGERSKIP_DELIM(position + bit, data[position + bit]);
      mask &= mask - 1u;
    }
    position += 64u;
  }
  while (position + 16u <= length) {
    uint32_t mask = delimiter_mask16(data + position);
    while (mask) {
      unsigned bit = (unsigned)__builtin_ctz(mask);
      EAGERSKIP_DELIM(position + bit, data[position + bit]);
      mask &= mask - 1u;
    }
    position += 16u;
  }
  while (position < length) {
    unsigned char delimiter = data[position];
    if (delimiter == '\t' || delimiter == '\n')
      EAGERSKIP_DELIM(position, delimiter);
    position++;
  }
  const char *limit = base + (size_t)end;
  if (field > 0 || field_start < limit) {
    if (field + 1u != 3u)
      goto field_count_error;
    const char *slice_end = limit;
    if (slice_end > field_start && slice_end[-1] == '\r')
      slice_end--;
    target2[line] =
        aigen_raw_slice_make((uint64_t)(field_start - base),
                             (uint32_t)(slice_end - field_start));
    line++;
  }
#undef EAGERSKIP_DELIM
  *rows_out = line;
  return 1;

field_count_error:
  if (error && error_capacity)
    snprintf(error, error_capacity,
             "raw source: %s line %llu has wrong field count", parser.path,
             (unsigned long long)(row_base + line + 1));
  return 0;
fail:
  return 0;
}

static int RAW_HOT_OPT RAW_HOT_ALIGN RAW_MULTIVERSION
raw_parse_eager_range(const RawParser *template_parser,
                                 const unsigned char *data,
                                 uint64_t total_bytes, uint64_t start,
                                 uint64_t end, uint64_t row_base, char *error,
                                 size_t error_capacity, uint64_t *rows_out) {
  int layout = raw_eager_layout_kind(template_parser);
  if (layout == RAW_EAGER_LAYOUT_I32_I32)
    return raw_parse_eager_i32_i32_range(template_parser, data, total_bytes,
                                         start, end, row_base, error,
                                         error_capacity, rows_out);
  if (layout == RAW_EAGER_LAYOUT_SKIP_I32_STR)
    return raw_parse_eager_skip_i32_str_range(
        template_parser, data, total_bytes, start, end, row_base, error,
        error_capacity, rows_out);
  RawParser parser = *template_parser;
  parser.error = error;
  parser.error_capacity = error_capacity;
  parser.line_base = row_base;
  for (uint32_t field_index = 0; field_index < parser.field_count;
       ++field_index) {
    int32_t column = parser.field_column[field_index];
    if (column >= 0 && parser.field_target[field_index]) {
      size_t width = type_width(parser.table->columns[column].type);
      parser.field_target[field_index] =
          (unsigned char *)parser.field_target[field_index] +
          (size_t)(row_base * (uint64_t)width);
    }
  }
  const char *base = (const char *)data;
  const char *safe_end = raw_safe_end(base, total_bytes);
  uint32_t field = 0;
  const uint32_t field_count = parser.field_count;
  uint64_t line = 0;
  const char *field_start = base + (size_t)start;

#define RAW_PARSE_DELIMITER(position, delimiter)                               \
  do {                                                                         \
    const char *field_end = base + (position);                                 \
    if (field + 1u < field_count) {                                            \
      if ((delimiter) != '\t')                                                 \
        goto field_count_error;                                                \
      if (!raw_store_field(&parser, base, safe_end, field, line, field_start,  \
                           field_end, 0))                                      \
        goto fail;                                                             \
      field++;                                                                 \
    } else {                                                                   \
      if ((delimiter) != '\n')                                                 \
        goto field_count_error;                                                \
      if (!raw_store_field(&parser, base, safe_end, field, line, field_start,  \
                           field_end, 1))                                      \
        goto fail;                                                             \
      field = 0;                                                               \
      line++;                                                                  \
    }                                                                          \
    field_start = field_end + 1;                                               \
  } while (0)

  size_t position = (size_t)start;
  size_t length = (size_t)end;
  while (position + 64u <= length) {
    uint64_t mask =
        (uint64_t)delimiter_mask16(data + position) |
        ((uint64_t)delimiter_mask16(data + position + 16u) << 16) |
        ((uint64_t)delimiter_mask16(data + position + 32u) << 32) |
        ((uint64_t)delimiter_mask16(data + position + 48u) << 48);
    while (mask) {
      unsigned bit = (unsigned)__builtin_ctzll(mask);
      RAW_PARSE_DELIMITER(position + bit, data[position + bit]);
      mask &= mask - 1u;
    }
    position += 64u;
  }
  while (position + 16u <= length) {
    uint32_t mask = delimiter_mask16(data + position);
    while (mask) {
      unsigned bit = (unsigned)__builtin_ctz(mask);
      RAW_PARSE_DELIMITER(position + bit, data[position + bit]);
      mask &= mask - 1u;
    }
    position += 16u;
  }
  while (position < length) {
    unsigned char delimiter = data[position];
    if (delimiter == '\t' || delimiter == '\n')
      RAW_PARSE_DELIMITER(position, delimiter);
    position++;
  }
  const char *limit = base + (size_t)end;
  if (field > 0 || field_start < limit) {
    if (field + 1u != field_count)
      goto field_count_error;
    if (!raw_store_field(&parser, base, safe_end, field, line, field_start,
                         limit, 1))
      goto fail;
    line++;
  }
#undef RAW_PARSE_DELIMITER
  *rows_out = line;
  return 1;

field_count_error:
  if (error && error_capacity)
    snprintf(error, error_capacity,
             "raw source: %s line %llu has wrong field count", parser.path,
             (unsigned long long)(row_base + line + 1));
  return 0;
fail:
  return 0;
}

#if defined(RAW_EAGER_PARALLEL)
typedef struct {
  const RawParser *parser;
  const unsigned char *data;
  uint64_t total_bytes;
  uint64_t start;
  uint64_t end;
  uint64_t row_base;
  uint64_t rows;
  char error[512];
  int ok;
} raw_parallel_chunk;

static void *raw_parallel_worker(void *argument) {
  raw_parallel_chunk *chunk = (raw_parallel_chunk *)argument;
  chunk->ok = raw_parse_eager_range(
      chunk->parser, chunk->data, chunk->total_bytes, chunk->start, chunk->end,
      chunk->row_base, chunk->error, sizeof(chunk->error), &chunk->rows);
  return NULL;
}
#endif

#if defined(RAW_EAGER_PARALLEL)
static uint32_t raw_eager_thread_setting(void) {
  const char *threads_text = getenv("AIGEN_RAW_THREADS");
  if (!threads_text || !threads_text[0])
    return 1u;
  char *threads_end = NULL;
  long parsed = strtol(threads_text, &threads_end, 10);
  if (threads_end != threads_text && *threads_end == '\0' && parsed > 1 &&
      parsed <= 8)
    return (uint32_t)parsed;
  return 1u;
}
#endif

static int RAW_HOT_OPT RAW_HOT_ALIGN RAW_MULTIVERSION raw_open_impl(const char *path, const aigen_raw_column *columns,
                         size_t column_count, uint32_t field_count,
                         uint64_t skip_mask, aigen_raw_table **out,
                         char *error, size_t error_capacity) {
  if (out)
    *out = NULL;
  if (!path || !columns || column_count == 0 || column_count > AIGEN_RAW_FIELD_LIMIT ||
      field_count == 0 || field_count > AIGEN_RAW_FIELD_LIMIT || !out) {
    set_error(error, error_capacity, "raw source: invalid arguments");
    return 0;
  }
  if (column_count < 64u && (skip_mask >> column_count) != 0) {
    set_error(error, error_capacity, "raw source: invalid skip column mask");
    return 0;
  }
  int32_t field_map[AIGEN_RAW_FIELD_LIMIT];
  for (uint32_t field = 0; field < field_count; ++field)
    field_map[field] = -1;
  for (size_t column = 0; column < column_count; ++column) {
    if (columns[column].field >= field_count ||
        field_map[columns[column].field] != -1) {
      set_error(error, error_capacity, "raw source: invalid field mapping");
      return 0;
    }
    field_map[columns[column].field] = (int32_t)column;
  }
  for (size_t column = 0; column < column_count; ++column) {
    if ((skip_mask & (1ull << column)) != 0)
      field_map[columns[column].field] = -1;
  }

  const unsigned char *data = NULL;
  unsigned char *owned = NULL;
  int mapped = 0;
  uint64_t bytes = 0;
  if (!raw_map_file(path, &data, &owned, &mapped, &bytes, error,
                    error_capacity))
    return 0;

  aigen_raw_table *table = calloc(1, sizeof(*table));
  if (!table) {
    raw_unmap_file(data, owned, bytes, mapped);
    set_error(error, error_capacity, "raw source: allocation failed");
    return 0;
  }
  table->columns = calloc(column_count, sizeof(*table->columns));
  table->values = calloc(column_count, sizeof(*table->values));
  table->column_mapped = calloc(column_count, 1);
  if (!table->columns || !table->values || !table->column_mapped) {
    raw_unmap_file(data, owned, bytes, mapped);
    table->rows = 0;
    table->bytes = 0;
    aigen_raw_close(table);
    set_error(error, error_capacity, "raw source: allocation failed");
    return 0;
  }
  for (size_t column = 0; column < column_count; ++column)
    table->columns[column] = columns[column];
  table->column_count = column_count;
  table->field_count = field_count;
  table->bytes = bytes;
  table->base = (const char *)data;
  table->owned = owned;
  table->mapped = mapped;

  uint64_t capacity = bytes ? bytes / field_count + 1u : 0;
  table->capacity = capacity;
  if (capacity > 0) {
    for (size_t column = 0; column < column_count; ++column) {
      if ((skip_mask & (1ull << column)) != 0)
        continue;
      size_t width = type_width(table->columns[column].type);
      if (row_count_overflows(capacity, width)) {
        set_error(error, error_capacity, "raw source: table too large");
        goto fail;
      }
      size_t needed = (size_t)(capacity * width);
      void *value = NULL;
      if (needed >= AIGEN_RAW_HUGEPAGE_BYTES) {
        value = mmap(NULL, needed, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (value != MAP_FAILED) {
          table->column_mapped[column] = 1;
          (void)madvise(value, needed, MADV_HUGEPAGE);
        } else {
          value = NULL;
        }
      }
      if (!value)
        value = malloc(needed);
      if (!value) {
        set_error(error, error_capacity, "raw source: allocation failed");
        goto fail;
      }
      table->values[column] = value;
    }
  }
  if (bytes == 0) {
    *out = table;
    return 1;
  }

  RawParser parser;
  memset(&parser, 0, sizeof(parser));
  parser.table = table;
  parser.path = path;
  parser.error = error;
  parser.error_capacity = error_capacity;
  parser.field_count = field_count;
  parser.field_start = (const char *)data;
  for (uint32_t field = 0; field < field_count; ++field) {
    int32_t column = field_map[field];
    parser.field_column[field] = column;
    if (column >= 0) {
      parser.field_type[field] = table->columns[column].type;
      parser.field_target[field] = table->values[column];
    } else {
      parser.field_type[field] = RAW_FIELD_SKIP;
      parser.field_target[field] = NULL;
    }
  }

#if defined(RAW_EAGER_PARALLEL)
  uint32_t eager_threads = raw_eager_thread_setting();
  if (eager_threads > 1u && bytes >= (UINT64_C(1) << 20)) {
    long cpu_count = sysconf(_SC_NPROCESSORS_ONLN);
    uint32_t target_chunks = eager_threads;
    if (cpu_count > 0 && target_chunks > (uint32_t)cpu_count)
      target_chunks = (uint32_t)cpu_count;
    if (target_chunks > 8u)
      target_chunks = 8u;
    uint64_t size_chunks = bytes / (UINT64_C(256) << 10);
    if (size_chunks < target_chunks)
      target_chunks = size_chunks > 0 ? (uint32_t)size_chunks : 1u;
    if (target_chunks > 1u) {
      uint64_t bounds[9];
      uint32_t points = 0;
      bounds[points++] = 0;
      for (uint32_t index = 1; index < target_chunks; ++index) {
        uint64_t raw = bytes * (uint64_t)index / target_chunks;
        if (raw <= bounds[points - 1])
          continue;
        const unsigned char *newline =
            memchr(data + raw, '\n', (size_t)(bytes - raw));
        uint64_t next = newline ? (uint64_t)(newline - data) + 1u : bytes;
        if (next <= bounds[points - 1])
          continue;
        bounds[points++] = next;
        if (next == bytes)
          break;
      }
      if (bounds[points - 1] < bytes)
        bounds[points++] = bytes;
      uint32_t chunk_count = points - 1u;
      if (chunk_count > 1u) {
        uint64_t row_bases[9];
        row_bases[0] = 0;
        for (uint32_t chunk = 0; chunk < chunk_count; ++chunk) {
          uint64_t start = bounds[chunk];
          uint64_t end = bounds[chunk + 1u];
          uint64_t rows = raw_count_newlines(
              data + start, (size_t)(end - start));
          if (chunk + 1u == chunk_count && end == bytes && end > start &&
              data[end - 1u] != '\n')
            rows++;
          row_bases[chunk + 1u] = row_bases[chunk] + rows;
        }
        raw_parallel_chunk chunks[8];
        pthread_t threads[8];
        int spawned[8] = {0};
        for (uint32_t chunk = 0; chunk < chunk_count; ++chunk) {
          raw_parallel_chunk *item = &chunks[chunk];
          memset(item, 0, sizeof(*item));
          item->parser = &parser;
          item->data = data;
          item->total_bytes = bytes;
          item->start = bounds[chunk];
          item->end = bounds[chunk + 1u];
          item->row_base = row_bases[chunk];
        }
        for (uint32_t chunk = 1; chunk < chunk_count; ++chunk) {
          if (pthread_create(&threads[chunk], NULL, raw_parallel_worker,
                             &chunks[chunk]) == 0)
            spawned[chunk] = 1;
          else
            raw_parallel_worker(&chunks[chunk]);
        }
        raw_parallel_worker(&chunks[0]);
        for (uint32_t chunk = 1; chunk < chunk_count; ++chunk)
          if (spawned[chunk])
            (void)pthread_join(threads[chunk], NULL);
        uint32_t failed = chunk_count;
        for (uint32_t chunk = 0; chunk < chunk_count; ++chunk)
          if (!chunks[chunk].ok) {
            failed = chunk;
            break;
          }
        if (failed != chunk_count) {
          if (error && error_capacity)
            snprintf(error, error_capacity, "%s", chunks[failed].error);
          aigen_raw_close(table);
          return 0;
        }
        table->rows = row_bases[chunk_count];
        *out = table;
        return 1;
      }
    }
  }
#endif

  uint64_t rows = 0;
  if (!raw_parse_eager_range(&parser, data, bytes, 0, bytes, 0, error,
                             error_capacity, &rows)) {
    aigen_raw_close(table);
    return 0;
  }
  table->rows = rows;
  *out = table;
  return 1;
fail:
  aigen_raw_close(table);
  return 0;
}

int aigen_raw_open(const char *path, const aigen_raw_column *columns,
                   size_t column_count, uint32_t field_count,
                   aigen_raw_table **out, char *error, size_t error_capacity) {
  return raw_open_impl(path, columns, column_count, field_count, 0, out, error,
                       error_capacity);
}

int aigen_raw_open_skip(const char *path, const aigen_raw_column *columns,
                        size_t column_count, uint32_t field_count,
                        uint64_t skip_mask, aigen_raw_table **out,
                        char *error, size_t error_capacity) {
  return raw_open_impl(path, columns, column_count, field_count, skip_mask, out,
                       error, error_capacity);
}

struct aigen_raw_tile_reader {
  aigen_raw_table *table;
  RawParser parser;
  char *path;
  const char *field_start;
  const unsigned char *data;
  size_t length;
  size_t cursor;
  size_t chunk_start;
  uint64_t mask;
  uint64_t line_mask;
  uint32_t tile_rows;
  uint64_t total_rows;
  uint64_t row_bound;
  int finished;
  aigen_raw_row_filter_fn row_filter;
  void *row_filter_context;
  int has_filter;
  aigen_raw_filter filter;
  void *values[AIGEN_RAW_MAX_COLUMNS];
  void *value_block;
  unsigned char *value_storage;
  uint64_t *row_offsets_storage;
  uint64_t *row_offsets;
  uint8_t column_field[AIGEN_RAW_MAX_COLUMNS];
  aigen_raw_buffer_provider provider;
  int has_provider;
  int compact_lazy;
  int compact_scan_active;
  int filtered_scan_active;
  int line_scan_active;
};

static int raw_tile_open_impl(const char *path,
                              const aigen_raw_column *columns,
                              size_t column_count, uint32_t field_count,
                              uint32_t tile_rows,
                              const aigen_raw_buffer_provider *provider,
                              aigen_raw_tile_reader **out, char *error,
                              size_t error_capacity) {
  if (out)
    *out = NULL;
  if (!path || !columns || column_count == 0 ||
      column_count > AIGEN_RAW_MAX_COLUMNS || field_count == 0 ||
      field_count > AIGEN_RAW_FIELD_LIMIT || tile_rows == 0 || !out) {
    set_error(error, error_capacity, "raw source: invalid arguments");
    return 0;
  }
  int32_t field_map[AIGEN_RAW_FIELD_LIMIT];
  for (uint32_t field = 0; field < field_count; ++field)
    field_map[field] = -1;
  for (size_t column = 0; column < column_count; ++column) {
    if (columns[column].field >= field_count ||
        field_map[columns[column].field] != -1) {
      set_error(error, error_capacity, "raw source: invalid field mapping");
      return 0;
    }
    field_map[columns[column].field] = (int32_t)column;
    size_t width = type_width(columns[column].type);
    if (width == 0 || row_count_overflows(tile_rows, width)) {
      set_error(error, error_capacity, "raw source: invalid tile");
      return 0;
    }
  }
  aigen_raw_table *table = calloc(1, sizeof(*table));
  if (!table) {
    set_error(error, error_capacity, "raw source: allocation failed");
    return 0;
  }
  table->columns = calloc(column_count, sizeof(*table->columns));
  if (!table->columns) {
    aigen_raw_close(table);
    set_error(error, error_capacity, "raw source: allocation failed");
    return 0;
  }
  for (size_t column = 0; column < column_count; ++column)
    table->columns[column] = columns[column];
  table->column_count = column_count;
  table->field_count = field_count;
  const unsigned char *data = NULL;
  unsigned char *owned = NULL;
  int mapped = 0;
  uint64_t bytes = 0;
  if (!raw_map_file(path, &data, &owned, &mapped, &bytes, error,
                    error_capacity)) {
    aigen_raw_close(table);
    return 0;
  }
  table->base = (const char *)data;
  table->bytes = bytes;
  table->owned = owned;
  table->mapped = mapped;

  aigen_raw_tile_reader *reader = calloc(1, sizeof(*reader));
  if (!reader) {
    aigen_raw_close(table);
    set_error(error, error_capacity, "raw source: allocation failed");
    return 0;
  }
  reader->table = table;
  if (provider && provider->acquire && provider->release) {
    reader->provider = *provider;
    reader->has_provider = 1;
  }
  reader->data = data;
  reader->length = (size_t)bytes;
  reader->tile_rows = tile_rows;
  reader->row_bound = bytes ? bytes / field_count + 1u : 0;
  size_t path_length = strlen(path) + 1u;
  reader->path = malloc(path_length);
  if (!reader->path) {
    aigen_raw_tile_close(reader);
    set_error(error, error_capacity, "raw source: allocation failed");
    return 0;
  }
  memcpy(reader->path, path, path_length);
  size_t offsets[AIGEN_RAW_MAX_COLUMNS] = {0};
  size_t total = 0;
  for (size_t column = 0; column < column_count; ++column) {
    size_t width = type_width(columns[column].type);
    if (width < sizeof(aigen_raw_slice))
      width = sizeof(aigen_raw_slice);
    size_t needed = (size_t)tile_rows * width;
    if (needed > SIZE_MAX - total - 128u) {
      aigen_raw_tile_close(reader);
      set_error(error, error_capacity, "raw source: allocation failed");
      return 0;
    }
    offsets[column] = total;
    total += (needed + 63u) & ~(size_t)63u;
    total += 64u * (column + 1u);
  }
  size_t row_offset_bytes = (size_t)tile_rows * sizeof(uint64_t);
  size_t row_offset_start = total;
  if (row_offset_bytes > SIZE_MAX - total - 128u) {
    aigen_raw_tile_close(reader);
    set_error(error, error_capacity, "raw source: allocation failed");
    return 0;
  }
  total += (row_offset_bytes + 63u) & ~(size_t)63u;
  void *block = reader->has_provider
                    ? reader->provider.acquire(reader->provider.context,
                                               total + 64u, error,
                                               error_capacity)
                    : malloc(total + 64u);
  if (!block) {
    aigen_raw_tile_close(reader);
    if (!error || !error_capacity || !error[0])
      set_error(error, error_capacity, "raw source: allocation failed");
    return 0;
  }
  reader->value_block = block;
  reader->value_storage =
      (unsigned char *)(((uintptr_t)block + 63u) & ~(uintptr_t)63u);
  for (size_t column = 0; column < column_count; ++column)
    reader->values[column] = reader->value_storage + offsets[column];
  reader->row_offsets_storage =
      (uint64_t *)(reader->value_storage + row_offset_start);
  reader->field_start = (const char *)data;
  RawParser *parser = &reader->parser;
  parser->table = table;
  parser->path = reader->path;
  parser->field_count = field_count;
  for (uint32_t field = 0; field < field_count; ++field) {
    int32_t column = field_map[field];
    parser->field_column[field] = column;
    if (column >= 0) {
      parser->field_type[field] = table->columns[column].type;
      parser->field_target[field] = reader->values[column];
      reader->column_field[column] = (uint8_t)field;
    } else {
      parser->field_type[field] = RAW_FIELD_SKIP;
      parser->field_target[field] = NULL;
    }
  }
  *out = reader;
  return 1;
}

int aigen_raw_tile_open(const char *path, const aigen_raw_column *columns,
                        size_t column_count, uint32_t field_count,
                        uint32_t tile_rows, aigen_raw_tile_reader **out,
                        char *error, size_t error_capacity) {
  return raw_tile_open_impl(path, columns, column_count, field_count, tile_rows,
                            NULL, out, error, error_capacity);
}

int aigen_raw_tile_open_provider(
    const char *path, const aigen_raw_column *columns, size_t column_count,
    uint32_t field_count, uint32_t tile_rows,
    const aigen_raw_buffer_provider *provider,
    aigen_raw_tile_reader **out, char *error, size_t error_capacity) {
  return raw_tile_open_impl(path, columns, column_count, field_count, tile_rows,
                            provider, out, error, error_capacity);
}

enum {
  RAW_TILE_FILTERED_GENERIC = 0,
  RAW_TILE_FILTERED_DATE_DEC3 = 1,
};

static int __attribute__((noinline))
raw_tile_filtered_layout_kind(const RawParser *parser,
                              const raw_filter_field_check *checks,
                              int static_filter_ready) {
  if (!static_filter_ready || parser->field_count != 4u)
    return RAW_TILE_FILTERED_GENERIC;
  for (uint32_t field = 0; field < 4u; ++field)
    if (parser->field_column[field] < 0)
      return RAW_TILE_FILTERED_GENERIC;
  if (parser->field_type[0] != AIGEN_RAW_DATE ||
      parser->field_type[1] != AIGEN_RAW_DEC2 ||
      parser->field_type[2] != AIGEN_RAW_DEC2 ||
      parser->field_type[3] != AIGEN_RAW_DEC2)
    return RAW_TILE_FILTERED_GENERIC;
  static const uint8_t expected[4] = {AIGEN_RAW_DATE, AIGEN_RAW_DEC2,
                                      AIGEN_RAW_DEC2, AIGEN_RAW_DEC2};
  for (uint32_t field = 0; field < 4u; ++field) {
    const raw_filter_field_check *check = &checks[field];
    if ((check->kind != 0u && check->kind != 1u && check->kind != 3u) ||
        (check->kind != 0u && check->type != expected[field]))
      return RAW_TILE_FILTERED_GENERIC;
  }
  return RAW_TILE_FILTERED_DATE_DEC3;
}

static RAW_ALWAYS_INLINE int raw_filtered_dec2_keep(
    const raw_filter_field_check *check, const char *start, const char *end,
    const char *safe_end) {
  if (check->kind == 0u)
    return 1;
  int64_t value = 0;
  if (!raw_parse_dec2_fast(start, end, safe_end, &value) &&
      !raw_parse_dec2_slow(start, end, &value))
    return 1;
  if (check->kind == 1u)
    return raw_filter_numeric_compare(value, check->op, check->low);
  return value >= check->low && value <= check->high;
}

static int RAW_HOT_OPT RAW_HOT_ALIGN RAW_MULTIVERSION
raw_tile_next_filtered_date_dec3(aigen_raw_tile_reader *reader,
                                 aigen_raw_tile *tile,
                                 const raw_filter_field_check *checks,
                                 char *error, size_t error_capacity) {
  RawParser *parser = &reader->parser;
  parser->error = error;
  parser->error_capacity = error_capacity;
  parser->line_base = 0;
  aigen_raw_slice *target0 = parser->field_target[0];
  aigen_raw_slice *target1 = parser->field_target[1];
  aigen_raw_slice *target2 = parser->field_target[2];
  aigen_raw_slice *target3 = parser->field_target[3];
  const unsigned char *data = reader->data;
  const size_t length = reader->length;
  const char *base = (const char *)data;
  const char *safe_end = raw_safe_end(base, (uint64_t)length);
  const char *field_start = reader->field_start;
  uint64_t mask = reader->mask;
  uint64_t line_mask = reader->line_mask;
  size_t chunk_start = reader->chunk_start;
  size_t cursor = reader->cursor;
  uint64_t total_rows = reader->total_rows;
  const uint64_t tile_rows = reader->tile_rows;
  uint64_t rows = 0;
  uint64_t row_tabs = 0;
  const uint8_t kind0 = checks[0].kind;
  const int64_t low0 = checks[0].low;
  const int64_t high0 = checks[0].high;
  if (!reader->filtered_scan_active) {
    uint64_t combined = mask;
    line_mask = 0;
    mask = 0;
    while (combined != 0) {
      unsigned bit = (unsigned)__builtin_ctzll(combined);
      combined &= combined - 1u;
      if (data[chunk_start + bit] == '\t')
        mask |= UINT64_C(1) << bit;
      else
        line_mask |= UINT64_C(1) << bit;
    }
    reader->filtered_scan_active = 1;
  }

  for (;;) {
    while (line_mask != 0) {
      unsigned bit = (unsigned)__builtin_ctzll(line_mask);
      uint64_t bit_value = UINT64_C(1) << bit;
      uint64_t below = bit_value - 1u;
      line_mask ^= bit_value;
      row_tabs += (uint32_t)__builtin_popcountll(mask & below);
      mask &= ~below;
      const char *row_end = base + chunk_start + bit;
      const char *row_start = field_start;
      if (row_tabs != 3u)
        goto field_count_error;
      const char *tab1 = row_start + 10;
      if (row_end - row_start < 11 || tab1[0] != '	') {
        const char *scan = row_start;
        while (scan < row_end && *scan != '	')
          scan++;
        tab1 = scan;
      }
      int keep = 1;
      if (kind0 != 0u) {
        int32_t value = 0;
        if (raw_parse_date_fast(row_start, (size_t)(tab1 - row_start),
                                &value)) {
          if (kind0 == 1u)
            keep = raw_filter_numeric_compare(value, checks[0].op, low0);
          else
            keep = value >= low0 && value <= high0;
        }
      }
      if (keep) {
        const char *tab2 = tab1 + 1;
        while (*tab2 != '\t')
          tab2++;
        const char *tab3 = tab2 + 1;
        while (*tab3 != '\t')
          tab3++;
        if (!raw_filtered_dec2_keep(&checks[1], tab1 + 1, tab2, safe_end))
          keep = 0;
        if (keep &&
            !raw_filtered_dec2_keep(&checks[2], tab2 + 1, tab3, safe_end))
          keep = 0;
        const char *value_end = row_end;
        if (value_end > tab3 + 1 && value_end[-1] == '\r')
          value_end--;
        if (keep && !raw_filtered_dec2_keep(&checks[3], tab3 + 1, value_end,
                                            safe_end))
          keep = 0;
        if (keep) {
          target0[rows] = aigen_raw_slice_make(
              (uint64_t)(row_start - base),
              (uint32_t)(tab1 - row_start));
          target1[rows] = aigen_raw_slice_make(
              (uint64_t)(tab1 + 1 - base),
              (uint32_t)(tab2 - (tab1 + 1)));
          target2[rows] = aigen_raw_slice_make(
              (uint64_t)(tab2 + 1 - base),
              (uint32_t)(tab3 - (tab2 + 1)));
          target3[rows] = aigen_raw_slice_make(
              (uint64_t)(tab3 + 1 - base),
              (uint32_t)(value_end - (tab3 + 1)));
          rows++;
        }
      }
      total_rows++;
      field_start = row_end + 1;
      row_tabs = 0;
      if (rows == tile_rows)
        goto yield_tile;
    }
    row_tabs += (uint32_t)__builtin_popcountll(mask);
    mask = 0;
    if (cursor + 64u <= length) {
      const unsigned char *block = data + cursor;
      raw_delimiter_pair pair0 = delimiter_pair16(block);
      raw_delimiter_pair pair1 = delimiter_pair16(block + 16u);
      raw_delimiter_pair pair2 = delimiter_pair16(block + 32u);
      raw_delimiter_pair pair3 = delimiter_pair16(block + 48u);
      chunk_start = cursor;
      line_mask = (uint64_t)pair0.lines | ((uint64_t)pair1.lines << 16) |
                  ((uint64_t)pair2.lines << 32) |
                  ((uint64_t)pair3.lines << 48);
      uint64_t tabs = (uint64_t)(pair0.masks ^ pair0.lines) |
                      ((uint64_t)(pair1.masks ^ pair1.lines) << 16) |
                      ((uint64_t)(pair2.masks ^ pair2.lines) << 32) |
                      ((uint64_t)(pair3.masks ^ pair3.lines) << 48);
      mask = tabs;
      cursor += 64u;
      continue;
    }
    if (cursor + 16u <= length) {
      raw_delimiter_pair pair = delimiter_pair16(data + cursor);
      chunk_start = cursor;
      mask = (uint64_t)(pair.masks ^ pair.lines);
      line_mask = pair.lines;
      cursor += 16u;
      continue;
    }
    if (cursor < length) {
      size_t tail_start = cursor;
      uint64_t tail_tabs = 0;
      uint64_t tail_lines = 0;
      while (cursor < length) {
        unsigned char byte = data[cursor];
        uint64_t tail_bit = UINT64_C(1) << (cursor - tail_start);
        if (byte == '\t')
          tail_tabs |= tail_bit;
        else if (byte == '\n')
          tail_lines |= tail_bit;
        cursor++;
      }
      chunk_start = tail_start;
      mask = tail_tabs;
      line_mask = tail_lines;
      if (mask != 0 || line_mask != 0)
        continue;
    }
    reader->finished = 1;
    const char *limit = base + length;
    if (row_tabs != 0 || field_start < limit) {
      if (row_tabs != 3u)
        goto field_count_error;
      const char *row_start = field_start;
      const char *tab1 = row_start + 10;
      if (limit - row_start < 11 || tab1[0] != '	') {
        const char *scan = row_start;
        while (scan < limit && *scan != '	')
          scan++;
        tab1 = scan;
      }
      int keep = 1;
      if (kind0 != 0u) {
        int32_t value = 0;
        if (raw_parse_date_fast(row_start, (size_t)(tab1 - row_start),
                                &value)) {
          if (kind0 == 1u)
            keep = raw_filter_numeric_compare(value, checks[0].op, low0);
          else
            keep = value >= low0 && value <= high0;
        }
      }
      if (keep) {
        const char *tab2 = tab1 + 1;
        while (*tab2 != '\t')
          tab2++;
        const char *tab3 = tab2 + 1;
        while (*tab3 != '\t')
          tab3++;
        if (!raw_filtered_dec2_keep(&checks[1], tab1 + 1, tab2, safe_end))
          keep = 0;
        if (keep &&
            !raw_filtered_dec2_keep(&checks[2], tab2 + 1, tab3, safe_end))
          keep = 0;
        const char *value_end = limit;
        if (value_end > tab3 + 1 && value_end[-1] == '\r')
          value_end--;
        if (keep) {
          target0[rows] = aigen_raw_slice_make(
              (uint64_t)(row_start - base),
              (uint32_t)(tab1 - row_start));
          target1[rows] = aigen_raw_slice_make(
              (uint64_t)(tab1 + 1 - base),
              (uint32_t)(tab2 - (tab1 + 1)));
          target2[rows] = aigen_raw_slice_make(
              (uint64_t)(tab2 + 1 - base),
              (uint32_t)(tab3 - (tab2 + 1)));
          target3[rows] = aigen_raw_slice_make(
              (uint64_t)(tab3 + 1 - base),
              (uint32_t)(value_end - (tab3 + 1)));
          rows++;
        }
      }
      total_rows++;
      field_start = limit;
    }
    if (rows > 0)
      goto yield_tile;
    reader->mask = mask;
    reader->line_mask = line_mask;
    reader->chunk_start = chunk_start;
    reader->cursor = cursor;
    reader->total_rows = total_rows;
    reader->field_start = field_start;
    return 0;
  }

yield_tile:
  reader->mask = mask;
  reader->line_mask = line_mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  tile->rows = rows;
  tile->base = (const char *)data;
  tile->data = (const void *const *)reader->values;
  tile->bytes = length;
  return 1;

field_count_error:
  reader->mask = mask;
  reader->line_mask = line_mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  if (error && error_capacity)
    snprintf(error, error_capacity,
             "raw source: %s line %llu has wrong field count", reader->path,
             (unsigned long long)(total_rows + 1));
  return -1;
}

static int RAW_HOT_ALIGN RAW_MULTIVERSION aigen_raw_tile_next_filtered(
    aigen_raw_tile_reader *reader, aigen_raw_tile *tile, char *error,
                                        size_t error_capacity) {
  RawParser *parser = &reader->parser;
  parser->error = error;
  parser->error_capacity = error_capacity;
  parser->line_base = 0;
  uint32_t field_count = parser->field_count;
  uint32_t column_count =
      reader->table ? (uint32_t)reader->table->column_count : 0u;
  const unsigned char *data = reader->data;
  const size_t length = reader->length;
  aigen_raw_slice row_slices[AIGEN_RAW_FIELD_LIMIT];
  memset(row_slices, 0, sizeof(row_slices));
  uint32_t field = 0;
  const char *field_start = reader->field_start;
  uint64_t rows = 0;
  /* Keep the scan hot state in locals: field stores go through void * column
   * targets, so reader fields would otherwise be reloaded per delimiter. */
  uint64_t mask = reader->mask;
  size_t chunk_start = reader->chunk_start;
  size_t cursor = reader->cursor;
  uint64_t total_rows = reader->total_rows;
  const uint64_t tile_rows = reader->tile_rows;
  const int has_filter = reader->has_filter;
  const int runtime_active = has_filter && reader->filter.runtime_active;
  const int runtime_field =
      runtime_active ? (int)reader->column_field[reader->filter.runtime_column]
                     : -1;
  raw_filter_field_check field_checks[AIGEN_RAW_FIELD_LIMIT];
  memset(field_checks, 0, sizeof(field_checks));
  int static_filter_ready = has_filter && !runtime_active;
  if (has_filter) {
    for (uint32_t index = 0; index < reader->filter.leaf_count; ++index) {
      const aigen_raw_filter_leaf *leaf = &reader->filter.leaf[index];
      uint32_t mapped =
          leaf->column < column_count ? reader->column_field[leaf->column]
                                      : field_count;
      if (mapped < field_count) {
        field_checks[mapped].leaf_mask |= UINT32_C(1) << index;
        field_checks[mapped].type = leaf->type;
      } else {
        static_filter_ready = 0;
      }
    }
    for (uint32_t mapped = 0; mapped < field_count; ++mapped) {
      raw_filter_field_check *check = &field_checks[mapped];
      uint32_t mask = check->leaf_mask;
      if (mask == 0)
        continue;
      if ((mask & (mask - 1u)) == 0) {
        unsigned index = (unsigned)__builtin_ctz(mask);
        const aigen_raw_filter_leaf *leaf = &reader->filter.leaf[index];
        check->kind = 1;
        check->op = leaf->op;
        check->low = leaf->constant;
        continue;
      }
      int ok = __builtin_popcount(mask) == 2;
      int64_t low = INT64_MIN;
      int64_t high = INT64_MAX;
      uint32_t remaining = mask;
      while (ok && remaining != 0) {
        unsigned index = (unsigned)__builtin_ctz(remaining);
        remaining &= remaining - 1u;
        const aigen_raw_filter_leaf *leaf = &reader->filter.leaf[index];
        if (leaf->type != check->type) {
          ok = 0;
          break;
        }
        switch ((aigen_raw_filter_op)leaf->op) {
        case AIGEN_RAW_FILTER_EQ:
          if (leaf->constant > low)
            low = leaf->constant;
          if (leaf->constant < high)
            high = leaf->constant;
          break;
        case AIGEN_RAW_FILTER_GE:
          if (leaf->constant > low)
            low = leaf->constant;
          break;
        case AIGEN_RAW_FILTER_GT:
          if (leaf->constant == INT64_MAX)
            ok = 0;
          else if (leaf->constant + 1 > low)
            low = leaf->constant + 1;
          break;
        case AIGEN_RAW_FILTER_LE:
          if (leaf->constant < high)
            high = leaf->constant;
          break;
        case AIGEN_RAW_FILTER_LT:
          if (leaf->constant == INT64_MIN)
            ok = 0;
          else if (leaf->constant - 1 < high)
            high = leaf->constant - 1;
          break;
        default:
          ok = 0;
          break;
        }
      }
      if (ok) {
        check->kind = 3;
        check->low = low;
        check->high = high;
      } else {
        check->kind = 5;
      }
    }
  }
  if (static_filter_ready &&
      raw_tile_filtered_layout_kind(parser, field_checks,
                                    static_filter_ready) ==
          RAW_TILE_FILTERED_DATE_DEC3)
    return raw_tile_next_filtered_date_dec3(reader, tile, field_checks, error,
                                             error_capacity);
  int early_reject = 0;
  aigen_raw_row_filter_fn row_filter = reader->row_filter;
  void *row_filter_context = reader->row_filter_context;

#define FILTER_STORE_SLICE(field_index, start, end, strip_cr)                   \
  do {                                                                         \
    const char *slice_start = (start);                                         \
    const char *slice_end = (end);                                             \
    if ((strip_cr) && slice_end > slice_start && slice_end[-1] == '\r')        \
      slice_end--;                                                             \
    int32_t mapped = parser->field_column[(field_index)];                      \
    if (mapped >= 0 && !early_reject) {                                        \
      row_slices[mapped] = aigen_raw_slice_make(                             \
          (uint64_t)(slice_start - (const char *)data),                      \
          (uint32_t)(slice_end - slice_start));                              \
    }                                                                          \
  } while (0)

#define FILTER_FINISH_ROW()                                                    \
  do {                                                                         \
    int kept = early_reject                                                     \
                   ? 0                                                         \
                   : has_filter                                                \
                         ? (static_filter_ready                                    \
                                ? 1                                            \
                                : raw_filter_keep(&reader->filter,             \
                                                  (const char *)data,          \
                                                  row_slices))                 \
                         : row_filter(row_filter_context, (const char *)data,  \
                                      row_slices);                             \
    total_rows++;                                                              \
    if (kept) {                                                                \
      for (uint32_t copy = 0; copy < column_count; ++copy) {                   \
        if (reader->values[copy])                                              \
          ((aigen_raw_slice *)reader->values[copy])[rows] = row_slices[copy];  \
      }                                                                        \
      rows++;                                                                  \
    }                                                                          \
    early_reject = 0;                                                          \
  } while (0)

#define FILTER_REJECT_ROW()                                                    \
  {                                                                            \
    early_reject = 1;                                                          \
    uint32_t next_field = field + 1u;                                          \
    int finished = 0;                                                          \
    for (;;) {                                                                 \
      if (mask == 0) {                                                         \
        if (cursor + 64u <= length) {                                          \
          const unsigned char *block = data + cursor;                          \
          chunk_start = cursor;                                                \
          mask =                                                               \
              (uint64_t)delimiter_mask16(block) |                              \
              ((uint64_t)delimiter_mask16(block + 16u) << 16) |                \
              ((uint64_t)delimiter_mask16(block + 32u) << 32) |                \
              ((uint64_t)delimiter_mask16(block + 48u) << 48);                 \
          cursor += 64u;                                                       \
          continue;                                                            \
        }                                                                      \
        break;                                                                 \
      }                                                                        \
      unsigned next_bit = (unsigned)__builtin_ctzll(mask);                     \
      mask &= mask - 1u;                                                       \
      unsigned char next_delimiter = data[chunk_start + next_bit];             \
      if (next_field + 1u < field_count) {                                     \
        if (next_delimiter != '\t')                                            \
          goto filtered_field_count_error;                                     \
        next_field++;                                                          \
        continue;                                                              \
      }                                                                        \
      if (next_delimiter != '\n')                                              \
        goto filtered_field_count_error;                                       \
      field = 0;                                                               \
      field_start = (const char *)data + chunk_start + next_bit + 1;           \
      FILTER_FINISH_ROW();                                                     \
      finished = 1;                                                            \
      break;                                                                   \
    }                                                                          \
    if (finished)                                                              \
      continue;                                                                \
    field = next_field;                                                        \
    field_start = field_end + 1;                                               \
    continue;                                                                  \
  }

#define FILTER_SYNC_STATE()                                                    \
  do {                                                                         \
    reader->mask = mask;                                                       \
    reader->chunk_start = chunk_start;                                         \
    reader->cursor = cursor;                                                   \
    reader->total_rows = total_rows;                                           \
    reader->field_start = field_start;                                         \
  } while (0)

  for (;;) {
    if (mask != 0) {
      while (mask != 0) {
        unsigned bit = (unsigned)__builtin_ctzll(mask);
        mask &= mask - 1u;
        size_t position = chunk_start + bit;
        const char *field_end = (const char *)data + position;
        unsigned char delimiter = data[position];
        if (field + 1u < field_count) {
          if (delimiter != '\t')
            goto filtered_field_count_error;
          if (!early_reject) {
            if (runtime_active && field == (uint32_t)runtime_field &&
                !raw_runtime_text_keep(
                    &reader->filter, field_start,
                    (uint32_t)(field_end - field_start)))
              FILTER_REJECT_ROW();
            if (field_checks[field].kind != 0 &&
                !raw_filter_check_keep(&field_checks[field], &reader->filter,
                                       field_start,
                                       (uint32_t)(field_end - field_start)))
              FILTER_REJECT_ROW();
            FILTER_STORE_SLICE(field, field_start, field_end, 0);
          }
          field++;
          field_start = field_end + 1;
        } else {
          if (delimiter != '\n')
            goto filtered_field_count_error;
          if (!early_reject) {
            const char *value_end = field_end;
            if (value_end > field_start && value_end[-1] == '\r')
              value_end--;
            uint32_t value_length = (uint32_t)(value_end - field_start);
            if (runtime_active && field == (uint32_t)runtime_field &&
                !raw_runtime_text_keep(&reader->filter, field_start,
                                       value_length))
              early_reject = 1;
            if (!early_reject && field_checks[field].kind != 0 &&
                !raw_filter_check_keep(&field_checks[field], &reader->filter,
                                       field_start, value_length))
              early_reject = 1;
            if (!early_reject)
              FILTER_STORE_SLICE(field, field_start, field_end, 1);
          }
          field = 0;
          field_start = field_end + 1;
          FILTER_FINISH_ROW();
          if (rows == tile_rows) {
            FILTER_SYNC_STATE();
            tile->rows = rows;
            tile->base = (const char *)data;
            tile->data = (const void *const *)reader->values;
            tile->bytes = reader->length;
            return 1;
          }
        }
      }
      continue;
    }
    if (cursor + 64u <= length) {
      const unsigned char *block = data + cursor;
      chunk_start = cursor;
      mask =
          (uint64_t)delimiter_mask16(block) |
          ((uint64_t)delimiter_mask16(block + 16u) << 16) |
          ((uint64_t)delimiter_mask16(block + 32u) << 32) |
          ((uint64_t)delimiter_mask16(block + 48u) << 48);
      cursor += 64u;
      continue;
    }
    if (cursor + 16u <= length) {
      chunk_start = cursor;
      mask = delimiter_mask16(data + cursor);
      cursor += 16u;
      continue;
    }
    if (cursor < length) {
      size_t tail_start = cursor;
      uint64_t tail_mask = 0;
      while (cursor < length) {
        unsigned char byte = data[cursor];
        if (byte == '\t' || byte == '\n')
          tail_mask |= 1ull << (cursor - tail_start);
        cursor++;
      }
      chunk_start = tail_start;
      mask = tail_mask;
      if (tail_mask != 0)
        continue;
    }
    reader->finished = 1;
    const char *limit = (const char *)data + length;
    if (field > 0 || field_start < limit) {
      if (field + 1u != field_count)
        goto filtered_field_count_error;
      FILTER_STORE_SLICE(field, field_start, limit, 1);
      FILTER_FINISH_ROW();
    }
    if (rows > 0) {
      FILTER_SYNC_STATE();
      tile->rows = rows;
      tile->base = (const char *)data;
      tile->data = (const void *const *)reader->values;
      tile->bytes = reader->length;
      return 1;
    }
    FILTER_SYNC_STATE();
    return 0;
  }
#undef FILTER_SYNC_STATE
#undef FILTER_REJECT_ROW
#undef FILTER_FINISH_ROW
#undef FILTER_STORE_SLICE

filtered_field_count_error:
  reader->mask = mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  if (error && error_capacity)
    snprintf(error, error_capacity,
             "raw source: %s line %llu has wrong field count", reader->path,
             (unsigned long long)(total_rows + 1));
  return -1;
}

static int raw_compact_string_fields(const RawParser *parser,
                                     uint32_t field_count) {
  for (uint32_t index = 0; index < field_count; ++index) {
    uint8_t type = parser->field_type[index];
    if (type != RAW_FIELD_SKIP && type != AIGEN_RAW_STR)
      return 0;
  }
  return 1;
}

static int RAW_HOT_OPT RAW_HOT_ALIGN RAW_MULTIVERSION
raw_tile_next_compact_slices(aigen_raw_tile_reader *reader,
                             aigen_raw_tile *tile, char *error,
                             size_t error_capacity) {
  RawParser *parser = &reader->parser;
  parser->error = error;
  parser->error_capacity = error_capacity;
  parser->line_base = reader->total_rows;
  uint32_t field = 0;
  const char *field_start = reader->field_start;
  const char *row_start = field_start;
  uint64_t rows = 0;
  const uint32_t field_count = parser->field_count;
  const unsigned char *data = reader->data;
  const size_t length = reader->length;
  uint64_t *row_offsets = reader->row_offsets;
  const uint64_t tile_rows = reader->tile_rows;
  const char *base = (const char *)data;
  uint64_t total_rows = reader->total_rows;
  uint64_t mask = 0;
  uint64_t line_mask = 0;
  size_t chunk_start = 0;
  size_t cursor = 0;
  if (reader->compact_scan_active) {
    mask = reader->mask;
    line_mask = reader->line_mask;
    chunk_start = reader->chunk_start;
    cursor = reader->cursor;
  } else {
    size_t offset = (size_t)(field_start - base);
    if (offset > length)
      offset = length;
    cursor = offset;
    reader->compact_scan_active = 1;
  }
  uint32_t skip_runs[AIGEN_RAW_FIELD_LIMIT];
  uint32_t skip_count = 0;
  for (uint32_t index = field_count; index-- > 0;) {
    if (parser->field_type[index] == RAW_FIELD_SKIP)
      skip_count++;
    else
      skip_count = 0;
    skip_runs[index] = skip_count;
  }
#if defined(RAW_HAVE_PDEP_ASM)
  int use_pdep = __builtin_cpu_supports("bmi2") ? 1 : 0;
#else
  int use_pdep = 0;
#endif
  uint32_t chunk_left = (uint32_t)__builtin_popcountll(mask);

#define COMPACT_STORE_SLICE(position, delimiter)                              \
  do {                                                                        \
    const char *compact_end = base + (position);                              \
    if (field + 1u < field_count) {                                           \
      if ((delimiter) != '\t')                                                \
        goto compact_field_error;                                             \
      aigen_raw_slice *compact_target =                                       \
          (aigen_raw_slice *)parser->field_target[field];                     \
      compact_target[rows] = aigen_raw_slice_make(                            \
          (uint64_t)(field_start - base),                                     \
          (uint32_t)(compact_end - field_start));                             \
      field++;                                                                \
      field_start = compact_end + 1;                                          \
    } else {                                                                  \
      if ((delimiter) != '\n')                                                \
        goto compact_field_error;                                             \
      if (compact_end > field_start && compact_end[-1] == '\r')               \
        compact_end--;                                                        \
      aigen_raw_slice *compact_target =                                       \
          (aigen_raw_slice *)parser->field_target[field];                     \
      compact_target[rows] = aigen_raw_slice_make(                            \
          (uint64_t)(field_start - base),                                     \
          (uint32_t)(compact_end - field_start));                             \
      if (row_offsets)                                                        \
        row_offsets[rows] = (uint64_t)(row_start - base);                     \
      field = 0;                                                              \
      rows++;                                                                 \
      total_rows++;                                                           \
      field_start = base + (position) + 1;                                    \
      row_start = field_start;                                                \
      if (rows == tile_rows)                                                  \
        goto compact_yield;                                                   \
    }                                                                         \
  } while (0)

  for (;;) {
    if (mask != 0) {
      while (mask != 0) {
        uint32_t run = skip_runs[field];
        if (run != 0) {
          uint32_t take = run < chunk_left ? run : chunk_left;
          if (take == 0)
            goto compact_field_error;
          uint64_t value =
              take >= 64u ? ~UINT64_C(0) : ((UINT64_C(1) << take) - 1u);
          uint64_t selected = 0;
#if defined(RAW_HAVE_PDEP_ASM)
          if (use_pdep) {
            selected = raw_pdep64(mask, value);
          } else
#endif
          {
            uint64_t remaining_mask = mask;
            for (uint32_t index = 0; index < take; ++index) {
              uint64_t bit =
                  remaining_mask & (UINT64_C(0) - remaining_mask);
              selected |= bit;
              remaining_mask ^= bit;
            }
          }
          uint64_t after = mask ^ selected;
          unsigned last = 63u - (unsigned)__builtin_clzll(selected);
          if (take < run) {
            if ((selected & line_mask) != 0)
              goto compact_field_error;
            mask = after;
            chunk_left -= take;
            field += take;
            field_start = base + chunk_start + last + 1;
            continue;
          }
          if (field + run == field_count) {
            if ((selected & line_mask) != (UINT64_C(1) << last))
              goto compact_field_error;
            mask = after;
            chunk_left -= take;
            if (row_offsets)
              row_offsets[rows] = (uint64_t)(row_start - base);
            field = 0;
            rows++;
            total_rows++;
            field_start = base + chunk_start + last + 1;
            row_start = field_start;
            if (rows == tile_rows)
              goto compact_yield;
            continue;
          }
          if ((selected & line_mask) != 0)
            goto compact_field_error;
          mask = after;
          chunk_left -= take;
          field += run;
          field_start = base + chunk_start + last + 1;
          continue;
        }
        unsigned bit = (unsigned)__builtin_ctzll(mask);
        mask &= mask - 1u;
        chunk_left--;
        size_t position = chunk_start + bit;
        COMPACT_STORE_SLICE(position, data[position]);
      }
      continue;
    }
    if (cursor + 64u <= length) {
      const unsigned char *block = data + cursor;
      raw_delimiter_pair pair0 = delimiter_pair16(block);
      raw_delimiter_pair pair1 = delimiter_pair16(block + 16u);
      raw_delimiter_pair pair2 = delimiter_pair16(block + 32u);
      raw_delimiter_pair pair3 = delimiter_pair16(block + 48u);
      chunk_start = cursor;
      mask = (uint64_t)pair0.masks | ((uint64_t)pair1.masks << 16) |
             ((uint64_t)pair2.masks << 32) |
             ((uint64_t)pair3.masks << 48);
      line_mask = (uint64_t)pair0.lines | ((uint64_t)pair1.lines << 16) |
                  ((uint64_t)pair2.lines << 32) |
                  ((uint64_t)pair3.lines << 48);
      chunk_left = (uint32_t)__builtin_popcountll(mask);
      cursor += 64u;
      continue;
    }
    if (cursor + 16u <= length) {
      raw_delimiter_pair pair = delimiter_pair16(data + cursor);
      chunk_start = cursor;
      mask = pair.masks;
      line_mask = pair.lines;
      chunk_left = (uint32_t)__builtin_popcountll(mask);
      cursor += 16u;
      continue;
    }
    if (cursor < length) {
      size_t tail_start = cursor;
      uint64_t tail_mask = 0;
      uint64_t tail_lines = 0;
      while (cursor < length) {
        unsigned char byte = data[cursor];
        if (byte == '\t') {
          tail_mask |= 1ull << (cursor - tail_start);
        } else if (byte == '\n') {
          tail_mask |= 1ull << (cursor - tail_start);
          tail_lines |= 1ull << (cursor - tail_start);
        }
        cursor++;
      }
      chunk_start = tail_start;
      mask = tail_mask;
      line_mask = tail_lines;
      chunk_left = (uint32_t)__builtin_popcountll(mask);
      if (tail_mask != 0)
        continue;
    }
    reader->finished = 1;
    const char *limit = base + length;
    if (field > 0 || field_start < limit) {
      if (field + 1u != field_count)
        goto compact_field_error;
      if (parser->field_type[field] != RAW_FIELD_SKIP) {
        const char *compact_end = limit;
        if (compact_end > field_start && compact_end[-1] == '\r')
          compact_end--;
        aigen_raw_slice *compact_target =
            (aigen_raw_slice *)parser->field_target[field];
        compact_target[rows] = aigen_raw_slice_make(
            (uint64_t)(field_start - base),
            (uint32_t)(compact_end - field_start));
      }
      if (row_offsets)
        row_offsets[rows] = (uint64_t)(row_start - base);
      rows++;
      total_rows++;
    }
    if (rows > 0)
      goto compact_yield;
    reader->mask = 0;
    reader->line_mask = 0;
    reader->chunk_start = chunk_start;
    reader->cursor = cursor;
    reader->total_rows = total_rows;
    reader->field_start = field_start;
    return 0;
  }
#undef COMPACT_STORE_SLICE

compact_yield:
  reader->mask = mask;
  reader->line_mask = line_mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  tile->rows = rows;
  tile->base = (const char *)reader->data;
  tile->data = (const void *const *)reader->values;
  tile->bytes = length;
  if (reader->compact_lazy && row_offsets) {
    tile->compact_lazy = 1;
    tile->field_count = field_count;
    tile->row_offsets = reader->row_offsets;
    tile->column_field = reader->column_field;
  }
  return 1;

compact_field_error:
  reader->mask = mask;
  reader->line_mask = line_mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  if (error && error_capacity)
    snprintf(error, error_capacity,
             "raw source: %s line %llu has wrong field count", reader->path,
             (unsigned long long)(total_rows + 1));
  return -1;
}

static RAW_ALWAYS_INLINE void raw_compact_last_date_bounds(
    const char *row_start, const char *row_end, const char **start_out,
    const char **end_out) {
  const char *date_end = row_end;
  if (date_end > row_start && date_end[-1] == '\r')
    date_end--;
  const char *date_start = NULL;
  if ((size_t)(date_end - row_start) >= 11u && date_end[-11] == '\t') {
    date_start = date_end - 10;
  } else {
    const char *scan = date_end;
    while (scan > row_start && scan[-1] != '\t')
      scan--;
    date_start = scan;
  }
  *start_out = date_start;
  *end_out = date_end;
}

static int RAW_HOT_OPT RAW_HOT_ALIGN RAW_MULTIVERSION
raw_tile_next_compact_single_date_last(aigen_raw_tile_reader *reader,
                                       aigen_raw_tile *tile, char *error,
                                       size_t error_capacity) {
  RawParser *parser = &reader->parser;
  parser->error = error;
  parser->error_capacity = error_capacity;
  parser->line_base = reader->total_rows;
  const uint32_t field_count = parser->field_count;
  const uint32_t active_field = field_count - 1u;
  const uint32_t tab_count = field_count - 1u;
  int32_t *target = parser->field_target[active_field];
  const unsigned char *data = reader->data;
  const size_t length = reader->length;
  const char *base = (const char *)data;
  const char *field_start = reader->field_start;
  uint64_t *row_offsets = reader->row_offsets;
  const uint64_t tile_rows = reader->tile_rows;
  uint64_t rows = 0;
  uint64_t total_rows = reader->total_rows;
  uint64_t mask = reader->mask;
  uint64_t line_mask = reader->line_mask;
  size_t chunk_start = reader->chunk_start;
  size_t cursor = reader->cursor;
  uint64_t row_tabs = 0;

  for (;;) {
    while (line_mask != 0) {
      unsigned bit = (unsigned)__builtin_ctzll(line_mask);
      uint64_t bit_value = UINT64_C(1) << bit;
      uint64_t below = bit_value - 1u;
      line_mask ^= bit_value;
      row_tabs += (uint32_t)__builtin_popcountll(mask & below);
      mask &= ~below;
      const char *row_end = base + chunk_start + bit;
      const char *row_start = field_start;
      if (row_tabs != tab_count)
        goto field_count_error;
      const char *date_start = NULL;
      const char *date_end = NULL;
      raw_compact_last_date_bounds(row_start, row_end, &date_start,
                                   &date_end);
      int32_t value = 0;
      if (!raw_parse_date_fast(date_start,
                               (size_t)(date_end - date_start), &value)) {
        (void)raw_field_error(parser, active_field, rows, "date");
        goto parse_error;
      }
      target[rows] = value;
      row_offsets[rows] = (uint64_t)(row_start - base);
      rows++;
      total_rows++;
      field_start = row_end + 1;
      row_tabs = 0;
      if (rows == tile_rows)
        goto yield_tile;
    }
    row_tabs += (uint32_t)__builtin_popcountll(mask);
    mask = 0;
    if (cursor + 64u <= length) {
      const unsigned char *block = data + cursor;
      raw_delimiter_pair pair0 = delimiter_pair16(block);
      raw_delimiter_pair pair1 = delimiter_pair16(block + 16u);
      raw_delimiter_pair pair2 = delimiter_pair16(block + 32u);
      raw_delimiter_pair pair3 = delimiter_pair16(block + 48u);
      chunk_start = cursor;
      line_mask = (uint64_t)pair0.lines | ((uint64_t)pair1.lines << 16) |
                  ((uint64_t)pair2.lines << 32) |
                  ((uint64_t)pair3.lines << 48);
      mask = (uint64_t)(pair0.masks ^ pair0.lines) |
             ((uint64_t)(pair1.masks ^ pair1.lines) << 16) |
             ((uint64_t)(pair2.masks ^ pair2.lines) << 32) |
             ((uint64_t)(pair3.masks ^ pair3.lines) << 48);
      cursor += 64u;
      continue;
    }
    if (cursor + 16u <= length) {
      raw_delimiter_pair pair = delimiter_pair16(data + cursor);
      chunk_start = cursor;
      mask = (uint64_t)(pair.masks ^ pair.lines);
      line_mask = pair.lines;
      cursor += 16u;
      continue;
    }
    if (cursor < length) {
      size_t tail_start = cursor;
      uint64_t tail_tabs = 0;
      uint64_t tail_lines = 0;
      while (cursor < length) {
        unsigned char byte = data[cursor];
        uint64_t tail_bit = UINT64_C(1) << (cursor - tail_start);
        if (byte == '\t')
          tail_tabs |= tail_bit;
        else if (byte == '\n')
          tail_lines |= tail_bit;
        cursor++;
      }
      chunk_start = tail_start;
      mask = tail_tabs;
      line_mask = tail_lines;
      if (mask != 0 || line_mask != 0)
        continue;
    }
    reader->finished = 1;
    const char *limit = base + length;
    if (row_tabs != 0u || field_start < limit) {
      if (row_tabs != tab_count)
        goto field_count_error;
      const char *row_start = field_start;
      const char *date_start = NULL;
      const char *date_end = NULL;
      raw_compact_last_date_bounds(row_start, limit, &date_start,
                                   &date_end);
      int32_t value = 0;
      if (!raw_parse_date_fast(date_start,
                               (size_t)(date_end - date_start), &value)) {
        (void)raw_field_error(parser, active_field, rows, "date");
        goto parse_error;
      }
      target[rows] = value;
      row_offsets[rows] = (uint64_t)(row_start - base);
      rows++;
      total_rows++;
    }
    if (rows > 0)
      goto yield_tile;
    reader->mask = 0;
    reader->line_mask = 0;
    reader->chunk_start = chunk_start;
    reader->cursor = cursor;
    reader->total_rows = total_rows;
    reader->field_start = field_start;
    return 0;
  }

yield_tile:
  reader->mask = mask;
  reader->line_mask = line_mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  tile->rows = rows;
  tile->base = (const char *)reader->data;
  tile->data = (const void *const *)reader->values;
  tile->bytes = length;
  tile->compact_lazy = 1;
  tile->field_count = field_count;
  tile->row_offsets = reader->row_offsets;
  tile->column_field = reader->column_field;
  return 1;

parse_error:
  return -1;

field_count_error:
  reader->mask = mask;
  reader->line_mask = line_mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  if (error && error_capacity)
    snprintf(error, error_capacity,
             "raw source: %s line %llu has wrong field count", reader->path,
             (unsigned long long)(total_rows + 1));
  return -1;
}

static int RAW_HOT_OPT RAW_HOT_ALIGN RAW_MULTIVERSION
raw_tile_next_compact_single_date(aigen_raw_tile_reader *reader,
                                  aigen_raw_tile *tile, char *error,
                                  size_t error_capacity) {
  RawParser *parser = &reader->parser;
  parser->error = error;
  parser->error_capacity = error_capacity;
  parser->line_base = reader->total_rows;
  const uint32_t field_count = parser->field_count;
  uint32_t active_field = 0;
  for (uint32_t field = 0; field < field_count; ++field)
    if (parser->field_column[field] >= 0) {
      active_field = field;
      break;
    }
  int32_t *target = parser->field_target[active_field];
  const unsigned char *data = reader->data;
  const size_t length = reader->length;
  const char *base = (const char *)data;
  const char *field_start = reader->field_start;
  const char *row_start = field_start;
  uint64_t *row_offsets = reader->row_offsets;
  const uint64_t tile_rows = reader->tile_rows;
  uint32_t field = 0;
  uint64_t rows = 0;
  uint64_t mask = reader->mask;
  size_t chunk_start = reader->chunk_start;
  size_t cursor = reader->cursor;
  uint64_t total_rows = reader->total_rows;

#define SINGLE_DATE_STORE(END_POINTER, STRIP_CR)                               \
  do {                                                                         \
    const char *date_end = (END_POINTER);                                      \
    if ((STRIP_CR) && date_end > field_start && date_end[-1] == '\r')          \
      date_end--;                                                              \
    int32_t value = 0;                                                         \
    if (!raw_parse_date_fast(field_start, (size_t)(date_end - field_start),    \
                             &value)) {                                        \
      (void)raw_field_error(parser, active_field, rows, "date");               \
      goto parse_error;                                                        \
    }                                                                          \
    target[rows] = value;                                                      \
  } while (0)

  for (;;) {
    if (mask != 0) {
      while (mask != 0) {
        unsigned bit = (unsigned)__builtin_ctzll(mask);
        mask &= mask - 1u;
        size_t position = chunk_start + bit;
        const char *field_end = base + position;
        unsigned char delimiter = data[position];
        if (field == active_field) {
          if (field + 1u < field_count) {
            if (delimiter != '\t')
              goto field_count_error;
            SINGLE_DATE_STORE(field_end, 0);
            field++;
            field_start = field_end + 1;
          } else {
            if (delimiter != '\n')
              goto field_count_error;
            SINGLE_DATE_STORE(field_end, 1);
            row_offsets[rows] = (uint64_t)(row_start - base);
            field = 0;
            rows++;
            total_rows++;
            field_start = field_end + 1;
            row_start = field_start;
            if (rows == tile_rows)
              goto yield_tile;
          }
        } else if (field + 1u < field_count) {
          if (delimiter != '\t')
            goto field_count_error;
          field++;
          field_start = field_end + 1;
        } else {
          if (delimiter != '\n')
            goto field_count_error;
          row_offsets[rows] = (uint64_t)(row_start - base);
          field = 0;
          rows++;
          total_rows++;
          field_start = field_end + 1;
          row_start = field_start;
          if (rows == tile_rows)
            goto yield_tile;
        }
      }
      continue;
    }
    if (cursor + 64u <= length) {
      const unsigned char *block = data + cursor;
      chunk_start = cursor;
      mask =
          (uint64_t)delimiter_mask16(block) |
          ((uint64_t)delimiter_mask16(block + 16u) << 16) |
          ((uint64_t)delimiter_mask16(block + 32u) << 32) |
          ((uint64_t)delimiter_mask16(block + 48u) << 48);
      cursor += 64u;
      continue;
    }
    if (cursor + 16u <= length) {
      chunk_start = cursor;
      mask = delimiter_mask16(data + cursor);
      cursor += 16u;
      continue;
    }
    if (cursor < length) {
      size_t tail_start = cursor;
      uint64_t tail_mask = 0;
      while (cursor < length) {
        unsigned char byte = data[cursor];
        if (byte == '\t' || byte == '\n')
          tail_mask |= 1ull << (cursor - tail_start);
        cursor++;
      }
      chunk_start = tail_start;
      mask = tail_mask;
      if (tail_mask != 0)
        continue;
    }
    reader->finished = 1;
    const char *limit = base + length;
    if (field > 0 || field_start < limit) {
      if (field + 1u != field_count)
        goto field_count_error;
      if (field == active_field)
        SINGLE_DATE_STORE(limit, 1);
      row_offsets[rows] = (uint64_t)(row_start - base);
      rows++;
      total_rows++;
    }
    if (rows > 0)
      goto yield_tile;
    reader->mask = 0;
    reader->chunk_start = chunk_start;
    reader->cursor = cursor;
    reader->total_rows = total_rows;
    reader->field_start = field_start;
    return 0;
  }
#undef SINGLE_DATE_STORE

yield_tile:
  reader->mask = mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  tile->rows = rows;
  tile->base = (const char *)reader->data;
  tile->data = (const void *const *)reader->values;
  tile->bytes = length;
  tile->compact_lazy = 1;
  tile->field_count = field_count;
  tile->row_offsets = reader->row_offsets;
  tile->column_field = reader->column_field;
  return 1;

parse_error:
  return -1;

field_count_error:
  reader->mask = mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  if (error && error_capacity)
    snprintf(error, error_capacity,
             "raw source: %s line %llu has wrong field count", reader->path,
             (unsigned long long)(total_rows + 1));
  return -1;
}

static int RAW_HOT_OPT RAW_HOT_ALIGN RAW_MULTIVERSION
raw_tile_next_compact_skip_str_date3(aigen_raw_tile_reader *reader,
                                     aigen_raw_tile *tile, char *error,
                                     size_t error_capacity) {
  RawParser *parser = &reader->parser;
  parser->error = error;
  parser->error_capacity = error_capacity;
  parser->line_base = reader->total_rows;
  aigen_raw_slice *target1 = parser->field_target[1];
  int32_t *target2 = parser->field_target[2];
  int32_t *target3 = parser->field_target[3];
  int32_t *target4 = parser->field_target[4];
  const unsigned char *data = reader->data;
  const size_t length = reader->length;
  const char *base = (const char *)data;
  const char *field_start = reader->field_start;
  const char *row_start = field_start;
  uint64_t *row_offsets = reader->row_offsets;
  uint32_t field = 0;
  uint64_t rows = 0;
  uint64_t mask = reader->mask;
  size_t chunk_start = reader->chunk_start;
  size_t cursor = reader->cursor;
  uint64_t total_rows = reader->total_rows;
  const uint64_t tile_rows = reader->tile_rows;

#define MIXSD_DATE(TARGET, END_POINTER, STRIP_CR)                              \
  do {                                                                         \
    const char *date_end = (END_POINTER);                                      \
    if ((STRIP_CR) && date_end > field_start && date_end[-1] == '\r')          \
      date_end--;                                                              \
    int32_t value = 0;                                                         \
    if (!raw_parse_date_fast(field_start, (size_t)(date_end - field_start),    \
                             &value))                                          \
      goto parse_error;                                                        \
    (TARGET)[rows] = value;                                                    \
  } while (0)

  for (;;) {
    if (mask != 0) {
      while (mask != 0) {
        unsigned bit = (unsigned)__builtin_ctzll(mask);
        mask &= mask - 1u;
        size_t position = chunk_start + bit;
        const char *field_end = base + position;
        unsigned char delimiter = data[position];
        if (field == 0) {
          if (delimiter != '\t')
            goto field_count_error;
          field = 1;
          field_start = field_end + 1;
        } else if (field == 1) {
          if (delimiter != '\t')
            goto field_count_error;
          target1[rows] =
              aigen_raw_slice_make((uint64_t)(field_start - base),
                                   (uint32_t)(field_end - field_start));
          field = 2;
          field_start = field_end + 1;
        } else if (field == 2) {
          if (delimiter != '\t')
            goto field_count_error;
          MIXSD_DATE(target2, field_end, 0);
          field = 3;
          field_start = field_end + 1;
        } else if (field == 3) {
          if (delimiter != '\t')
            goto field_count_error;
          MIXSD_DATE(target3, field_end, 0);
          field = 4;
          field_start = field_end + 1;
        } else {
          if (delimiter != '\n')
            goto field_count_error;
          MIXSD_DATE(target4, field_end, 1);
          row_offsets[rows] = (uint64_t)(row_start - base);
          field = 0;
          rows++;
          total_rows++;
          row_start = field_end + 1;
          field_start = row_start;
          if (rows == tile_rows)
            goto yield_tile;
        }
      }
      continue;
    }
    if (cursor + 64u <= length) {
      const unsigned char *block = data + cursor;
      chunk_start = cursor;
      mask =
          (uint64_t)delimiter_mask16(block) |
          ((uint64_t)delimiter_mask16(block + 16u) << 16) |
          ((uint64_t)delimiter_mask16(block + 32u) << 32) |
          ((uint64_t)delimiter_mask16(block + 48u) << 48);
      cursor += 64u;
      continue;
    }
    if (cursor + 16u <= length) {
      chunk_start = cursor;
      mask = delimiter_mask16(data + cursor);
      cursor += 16u;
      continue;
    }
    if (cursor < length) {
      size_t tail_start = cursor;
      uint64_t tail_mask = 0;
      while (cursor < length) {
        unsigned char byte = data[cursor];
        if (byte == '\t' || byte == '\n')
          tail_mask |= 1ull << (cursor - tail_start);
        cursor++;
      }
      chunk_start = tail_start;
      mask = tail_mask;
      if (tail_mask != 0)
        continue;
    }
    reader->finished = 1;
    const char *limit = base + length;
    if (field > 0 || field_start < limit) {
      if (field + 1u != 5u)
        goto field_count_error;
      if (field == 4)
        MIXSD_DATE(target4, limit, 1);
      row_offsets[rows] = (uint64_t)(row_start - base);
      rows++;
      total_rows++;
    }
    if (rows > 0)
      goto yield_tile;
    reader->mask = 0;
    reader->chunk_start = chunk_start;
    reader->cursor = cursor;
    reader->total_rows = total_rows;
    reader->field_start = field_start;
    return 0;
  }
#undef MIXSD_DATE

yield_tile:
  reader->mask = mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  tile->rows = rows;
  tile->base = (const char *)reader->data;
  tile->data = (const void *const *)reader->values;
  tile->bytes = length;
  tile->compact_lazy = 1;
  tile->field_count = 5;
  tile->row_offsets = reader->row_offsets;
  tile->column_field = reader->column_field;
  return 1;

parse_error:
  if (!raw_field_error(parser, field, rows, "date"))
    return -1;
  return -1;

field_count_error:
  reader->mask = mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  if (error && error_capacity)
    snprintf(error, error_capacity,
             "raw source: %s line %llu has wrong field count", reader->path,
             (unsigned long long)(total_rows + 1));
  return -1;
}

static __attribute__((noinline)) int raw_compact_skip_date_str_row_slow(
    RawParser *parser, const char *base, const char *row_start,
    const char *row_end, uint64_t row) {
  uint32_t positions[2] = {0, 0};
  uint32_t found = 0;
  for (const char *scan = row_start; scan < row_end; ++scan) {
    if (*scan != '\t')
      continue;
    if (found == 2u)
      return 0;
    positions[found++] = (uint32_t)(scan - row_start);
  }
  if (found != 2u)
    return 0;
  int32_t *target_date = parser->field_target[1];
  aigen_raw_slice *target_str = parser->field_target[2];
  const char *p1 = row_start + positions[0] + 1u;
  const char *e1 = row_start + positions[1];
  const char *p2 = e1 + 1;
  const char *e2 = row_end;
  if (e2 > p2 && e2[-1] == '\r')
    e2--;
  int32_t value = 0;
  if (!raw_parse_date_fast(p1, (size_t)(e1 - p1), &value)) {
    (void)raw_field_error(parser, 1, row, "date");
    return -1;
  }
  target_date[row] = value;
  target_str[row] = aigen_raw_slice_make(
      (uint64_t)(p2 - base), (uint32_t)(e2 - p2));
  return 1;
}

static int RAW_HOT_OPT RAW_HOT_ALIGN RAW_MULTIVERSION
raw_tile_next_compact_skip_date_str(aigen_raw_tile_reader *reader,
                                    aigen_raw_tile *tile, char *error,
                                    size_t error_capacity) {
  RawParser *parser = &reader->parser;
  parser->error = error;
  parser->error_capacity = error_capacity;
  int32_t *target_date = parser->field_target[1];
  aigen_raw_slice *target_str = parser->field_target[2];
  const unsigned char *data = reader->data;
  const size_t length = reader->length;
  const char *base = (const char *)data;
  const char *file_end = base + length;
  const char *field_start = reader->field_start;
  uint64_t *row_offsets = reader->row_offsets;
  uint64_t rows = 0;
  uint64_t total_rows = reader->total_rows;
  const uint64_t tile_rows = reader->tile_rows;
  uint64_t mask = reader->mask;
  uint64_t line_mask = reader->line_mask;
  size_t chunk_start = reader->chunk_start;
  size_t cursor = reader->cursor;
  if (!reader->compact_scan_active) {
    size_t start_offset = (size_t)(field_start - base);
    if (start_offset > length)
      start_offset = length;
    mask = 0;
    line_mask = 0;
    chunk_start = 0;
    cursor = start_offset;
    reader->compact_scan_active = 1;
  }
  uint64_t row_tabs = 0;
  const char *first_tab = NULL;
  parser->line_base = total_rows;

  for (;;) {
    while (line_mask != 0) {
      unsigned bit = (unsigned)__builtin_ctzll(line_mask);
      uint64_t bit_value = UINT64_C(1) << bit;
      uint64_t below = bit_value - 1u;
      line_mask ^= bit_value;
      uint64_t row_bits = mask & below;
      uint32_t tabs = row_tabs + (uint32_t)__builtin_popcountll(row_bits);
      mask &= ~below;
      const char *row_end = base + chunk_start + bit;
      const char *row_start = field_start;
      if (tabs != 2u)
        goto field_count_error;
      const char *tab0 = first_tab;
      if (tab0 == NULL) {
        unsigned first = (unsigned)__builtin_ctzll(row_bits);
        tab0 = base + chunk_start + first;
      }
      int handled = 0;
      const char *p1 = tab0 + 1u;
      const char *e1 = p1 + 10u;
      if (e1 < row_end && *e1 == '\t') {
        int32_t value = 0;
        if (raw_parse_date_fast(p1, 10u, &value)) {
          const char *p2 = e1 + 1u;
          const char *e2 = row_end;
          if (e2 > p2 && e2[-1] == '\r')
            e2--;
          target_date[rows] = value;
          target_str[rows] = aigen_raw_slice_make(
              (uint64_t)(p2 - base), (uint32_t)(e2 - p2));
          row_offsets[rows] = (uint64_t)(row_start - base);
          handled = 1;
        }
      }
      if (!handled) {
        int parsed = raw_compact_skip_date_str_row_slow(
            parser, base, row_start, row_end, rows);
        if (parsed == 0)
          goto field_count_error;
        if (parsed < 0)
          return -1;
        row_offsets[rows] = (uint64_t)(row_start - base);
      }
      rows++;
      total_rows++;
      row_tabs = 0;
      first_tab = NULL;
      field_start = row_end + 1;
      if (rows == tile_rows)
        goto yield_tile;
    }
    if (mask != 0) {
      if (first_tab == NULL) {
        unsigned first = (unsigned)__builtin_ctzll(mask);
        first_tab = base + chunk_start + first;
      }
      row_tabs += (uint64_t)__builtin_popcountll(mask);
      mask = 0;
    }
    if (cursor + 64u <= length) {
      const unsigned char *block = data + cursor;
      raw_delimiter_pair pair0 = delimiter_pair16(block);
      raw_delimiter_pair pair1 = delimiter_pair16(block + 16u);
      raw_delimiter_pair pair2 = delimiter_pair16(block + 32u);
      raw_delimiter_pair pair3 = delimiter_pair16(block + 48u);
      chunk_start = cursor;
      line_mask = (uint64_t)pair0.lines | ((uint64_t)pair1.lines << 16) |
                  ((uint64_t)pair2.lines << 32) |
                  ((uint64_t)pair3.lines << 48);
      mask = (uint64_t)(pair0.masks ^ pair0.lines) |
             ((uint64_t)(pair1.masks ^ pair1.lines) << 16) |
             ((uint64_t)(pair2.masks ^ pair2.lines) << 32) |
             ((uint64_t)(pair3.masks ^ pair3.lines) << 48);
      cursor += 64u;
      continue;
    }
    if (cursor + 16u <= length) {
      raw_delimiter_pair pair = delimiter_pair16(data + cursor);
      chunk_start = cursor;
      mask = (uint64_t)(pair.masks ^ pair.lines);
      line_mask = pair.lines;
      cursor += 16u;
      continue;
    }
    if (cursor < length) {
      size_t tail_start = cursor;
      uint64_t tail_tabs = 0;
      uint64_t tail_lines = 0;
      while (cursor < length) {
        unsigned char byte = data[cursor];
        uint64_t tail_bit = UINT64_C(1) << (cursor - tail_start);
        if (byte == '\t')
          tail_tabs |= tail_bit;
        else if (byte == '\n')
          tail_lines |= tail_bit;
        cursor++;
      }
      chunk_start = tail_start;
      mask = tail_tabs;
      line_mask = tail_lines;
      if (mask != 0 || line_mask != 0)
        continue;
    }
    reader->finished = 1;
    const char *limit = file_end;
    if (row_tabs != 0 || first_tab != NULL || field_start < limit) {
      if (row_tabs != 2u)
        goto field_count_error;
      const char *row_start = field_start;
      const char *row_end = limit;
      int handled = 0;
      if (first_tab != NULL) {
        const char *p1 = first_tab + 1u;
        const char *e1 = p1 + 10u;
        if (e1 < row_end && *e1 == '\t') {
          int32_t value = 0;
          if (raw_parse_date_fast(p1, 10u, &value)) {
            const char *p2 = e1 + 1u;
            const char *e2 = row_end;
            if (e2 > p2 && e2[-1] == '\r')
              e2--;
            target_date[rows] = value;
            target_str[rows] = aigen_raw_slice_make(
                (uint64_t)(p2 - base), (uint32_t)(e2 - p2));
            row_offsets[rows] = (uint64_t)(row_start - base);
            handled = 1;
          }
        }
      }
      if (!handled) {
        int parsed = raw_compact_skip_date_str_row_slow(
            parser, base, row_start, row_end, rows);
        if (parsed == 0)
          goto field_count_error;
        if (parsed < 0)
          return -1;
        row_offsets[rows] = (uint64_t)(row_start - base);
      }
      rows++;
      total_rows++;
      field_start = limit;
    }
    if (rows > 0)
      goto yield_tile;
    reader->mask = 0;
    reader->line_mask = 0;
    reader->chunk_start = chunk_start;
    reader->cursor = cursor;
    reader->total_rows = total_rows;
    reader->field_start = field_start;
    return 0;
  }

yield_tile:
  reader->mask = mask;
  reader->line_mask = line_mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  tile->rows = rows;
  tile->base = base;
  tile->data = (const void *const *)reader->values;
  tile->bytes = length;
  tile->compact_lazy = 1;
  tile->field_count = 3;
  tile->row_offsets = reader->row_offsets;
  tile->column_field = reader->column_field;
  return 1;

field_count_error:
  reader->mask = mask;
  reader->line_mask = line_mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  if (error && error_capacity)
    snprintf(error, error_capacity,
             "raw source: %s line %llu has wrong field count", reader->path,
             (unsigned long long)(total_rows + 1));
  return -1;
}

enum {
  RAW_TILE_LAYOUT_GENERIC = 0,
  RAW_TILE_LAYOUT_I32_I32_DATE_DATE = 1,
  RAW_TILE_LAYOUT_DATE_STR_STR_DEC4 = 2,
  RAW_TILE_LAYOUT_COMPACT_SKIP_STR_STR_I32 = 3,
  RAW_TILE_LAYOUT_COMPACT_SKIP_DATE = 4,
  RAW_TILE_LAYOUT_COMPACT_SINGLE_DATE = 5,
  RAW_TILE_LAYOUT_COMPACT_SKIP_STR_DATE3 = 6,
  RAW_TILE_LAYOUT_COMPACT_SKIP_DATE_STR = 7,
};

static int __attribute__((noinline))
raw_tile_layout_kind(const RawParser *parser, int compact_lazy,
                     const uint64_t *row_offsets) {
  if (compact_lazy && row_offsets) {
    if (parser->field_count == 4u && parser->field_column[0] < 0 &&
        parser->field_column[1] >= 0 && parser->field_column[2] >= 0 &&
        parser->field_column[3] >= 0 &&
        parser->field_type[1] == AIGEN_RAW_STR &&
        parser->field_type[2] == AIGEN_RAW_STR &&
        parser->field_type[3] == AIGEN_RAW_I32)
      return RAW_TILE_LAYOUT_COMPACT_SKIP_STR_STR_I32;
    if (parser->field_count == 2u && parser->field_column[0] < 0 &&
        parser->field_column[1] >= 0 &&
        parser->field_type[1] == AIGEN_RAW_DATE)
      return RAW_TILE_LAYOUT_COMPACT_SKIP_DATE;
    if (parser->field_count == 5u && parser->field_column[0] < 0 &&
        parser->field_column[1] >= 0 &&
        parser->field_column[2] >= 0 &&
        parser->field_column[3] >= 0 &&
        parser->field_column[4] >= 0 &&
        parser->field_type[1] == AIGEN_RAW_STR &&
        parser->field_type[2] == AIGEN_RAW_DATE &&
        parser->field_type[3] == AIGEN_RAW_DATE &&
        parser->field_type[4] == AIGEN_RAW_DATE)
      return RAW_TILE_LAYOUT_COMPACT_SKIP_STR_DATE3;
    if (parser->field_count == 3u && parser->field_column[0] < 0 &&
        parser->field_column[1] >= 0 && parser->field_column[2] >= 0 &&
        parser->field_type[1] == AIGEN_RAW_DATE &&
        parser->field_type[2] == AIGEN_RAW_STR)
      return RAW_TILE_LAYOUT_COMPACT_SKIP_DATE_STR;
    uint32_t active_fields = 0;
    uint32_t active_field = 0;
    for (uint32_t field = 0; field < parser->field_count; ++field) {
      if (parser->field_column[field] >= 0) {
        active_fields++;
        active_field = field;
        if (parser->field_type[field] != AIGEN_RAW_DATE)
          return RAW_TILE_LAYOUT_GENERIC;
      }
    }
    if (parser->field_count >= 2u && active_fields == 1u &&
        parser->field_column[active_field] >= 0)
      return RAW_TILE_LAYOUT_COMPACT_SINGLE_DATE;
    return RAW_TILE_LAYOUT_GENERIC;
  }
  if (compact_lazy || row_offsets)
    return RAW_TILE_LAYOUT_GENERIC;
  for (uint32_t field = 0; field < parser->field_count; ++field)
    if (parser->field_column[field] < 0)
      return RAW_TILE_LAYOUT_GENERIC;
  if (parser->field_count == 4u &&
      parser->field_type[0] == AIGEN_RAW_I32 &&
      parser->field_type[1] == AIGEN_RAW_I32 &&
      parser->field_type[2] == AIGEN_RAW_DATE &&
      parser->field_type[3] == AIGEN_RAW_DATE)
    return RAW_TILE_LAYOUT_I32_I32_DATE_DATE;
  if (parser->field_count == 7u &&
      parser->field_type[0] == AIGEN_RAW_DATE &&
      parser->field_type[1] == AIGEN_RAW_STR &&
      parser->field_type[2] == AIGEN_RAW_STR &&
      parser->field_type[3] == AIGEN_RAW_DEC2 &&
      parser->field_type[4] == AIGEN_RAW_DEC2 &&
      parser->field_type[5] == AIGEN_RAW_DEC2 &&
      parser->field_type[6] == AIGEN_RAW_DEC2)
    return RAW_TILE_LAYOUT_DATE_STR_STR_DEC4;
  return RAW_TILE_LAYOUT_GENERIC;
}

static int RAW_HOT_OPT RAW_HOT_ALIGN RAW_MULTIVERSION
raw_tile_next_compact_skip_str_str_i32(aigen_raw_tile_reader *reader,
                                       aigen_raw_tile *tile, char *error,
                                       size_t error_capacity) {
  RawParser *parser = &reader->parser;
  parser->error = error;
  parser->error_capacity = error_capacity;
  parser->line_base = reader->total_rows;
  aigen_raw_slice *target1 = parser->field_target[1];
  aigen_raw_slice *target2 = parser->field_target[2];
  int32_t *target3 = parser->field_target[3];
  const unsigned char *data = reader->data;
  const size_t length = reader->length;
  const char *base = (const char *)data;
  const char *safe_end = raw_safe_end(base, (uint64_t)length);
  uint64_t *row_offsets = reader->row_offsets;
  const char *field_start = reader->field_start;
  const char *row_start = field_start;
  uint32_t field = 0;
  uint64_t rows = 0;
  uint64_t mask = reader->mask;
  size_t chunk_start = reader->chunk_start;
  size_t cursor = reader->cursor;
  uint64_t total_rows = reader->total_rows;
  const uint64_t tile_rows = reader->tile_rows;

#define MIXSTR_DELIM(position, delimiter)                                      \
  do {                                                                         \
    const char *field_end = base + (position);                                 \
    if (field == 0) {                                                          \
      if ((delimiter) != '\t')                                                 \
        goto field_count_error;                                                \
      field = 1;                                                               \
    } else if (field == 1) {                                                   \
      if ((delimiter) != '\t')                                                 \
        goto field_count_error;                                                \
      target1[rows] =                                                          \
          aigen_raw_slice_make((uint64_t)(field_start - base),                 \
                               (uint32_t)(field_end - field_start));           \
      field = 2;                                                               \
    } else if (field == 2) {                                                   \
      if ((delimiter) != '\t')                                                 \
        goto field_count_error;                                                \
      target2[rows] =                                                          \
          aigen_raw_slice_make((uint64_t)(field_start - base),                 \
                               (uint32_t)(field_end - field_start));           \
      field = 3;                                                               \
    } else {                                                                   \
      if ((delimiter) != '\n')                                                 \
        goto field_count_error;                                                \
      if (!raw_eager_store_i32(parser, 3, rows, field_start, field_end,        \
                               safe_end, 1, target3))                          \
        goto fail;                                                             \
      row_offsets[rows] = (uint64_t)(row_start - base);                        \
      field = 0;                                                               \
      rows++;                                                                  \
      total_rows++;                                                            \
      row_start = field_end + 1; field_start = row_start; \
      if (rows == tile_rows)                                                   \
        goto yield_tile;                                                       \
    }                                                                          \
    field_start = field_end + 1;                                               \
  } while (0)

  for (;;) {
    if (mask != 0) {
      while (mask != 0) {
        unsigned bit = (unsigned)__builtin_ctzll(mask);
        mask &= mask - 1u;
        size_t position = chunk_start + bit;
        MIXSTR_DELIM(position, data[position]);
      }
      continue;
    }
    if (cursor + 64u <= length) {
      const unsigned char *block = data + cursor;
      chunk_start = cursor;
      mask =
          (uint64_t)delimiter_mask16(block) |
          ((uint64_t)delimiter_mask16(block + 16u) << 16) |
          ((uint64_t)delimiter_mask16(block + 32u) << 32) |
          ((uint64_t)delimiter_mask16(block + 48u) << 48);
      cursor += 64u;
      continue;
    }
    if (cursor + 16u <= length) {
      chunk_start = cursor;
      mask = delimiter_mask16(data + cursor);
      cursor += 16u;
      continue;
    }
    if (cursor < length) {
      size_t tail_start = cursor;
      uint64_t tail_mask = 0;
      while (cursor < length) {
        unsigned char byte = data[cursor];
        if (byte == '\t' || byte == '\n')
          tail_mask |= 1ull << (cursor - tail_start);
        cursor++;
      }
      chunk_start = tail_start;
      mask = tail_mask;
      if (tail_mask != 0)
        continue;
    }
    reader->finished = 1;
    {
      const char *limit = (const char *)data + length;
      if (field > 0 || field_start < limit) {
        if (field + 1u != 4u)
          goto field_count_error;
        if (!raw_eager_store_i32(parser, 3, rows, field_start, limit, safe_end,
                                 1, target3))
          goto fail;
        row_offsets[rows] = (uint64_t)(row_start - base);
        rows++;
        total_rows++;
      }
    }
    if (rows > 0)
      goto yield_tile;
    reader->mask = 0;
    reader->chunk_start = chunk_start;
    reader->cursor = cursor;
    reader->total_rows = total_rows;
    reader->field_start = field_start;
    return 0;
  }
#undef MIXSTR_DELIM

yield_tile:
  reader->mask = mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  tile->rows = rows;
  tile->base = (const char *)reader->data;
  tile->data = (const void *const *)reader->values;
  tile->bytes = length;
  if (reader->compact_lazy && row_offsets) {
    tile->compact_lazy = 1;
    tile->field_count = 4u;
    tile->row_offsets = reader->row_offsets;
    tile->column_field = reader->column_field;
  }
  return 1;

field_count_error:
  reader->mask = mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  if (error && error_capacity)
    snprintf(error, error_capacity,
             "raw source: %s line %llu has wrong field count", reader->path,
             (unsigned long long)(total_rows + 1));
  return -1;
fail:
  return -1;
}

static int RAW_HOT_OPT RAW_HOT_ALIGN RAW_MULTIVERSION
raw_tile_next_compact_skip_date(aigen_raw_tile_reader *reader,
                                aigen_raw_tile *tile, char *error,
                                size_t error_capacity) {
  RawParser *parser = &reader->parser;
  parser->error = error;
  parser->error_capacity = error_capacity;
  parser->line_base = reader->total_rows;
  int32_t *target1 = parser->field_target[1];
  const unsigned char *data = reader->data;
  const size_t length = reader->length;
  const char *base = (const char *)data;
  const char *field_start = reader->field_start;
  const char *row_start = field_start;
  uint64_t *row_offsets = reader->row_offsets;
  uint32_t field = 0;
  uint64_t rows = 0;
  uint64_t mask = reader->mask;
  size_t chunk_start = reader->chunk_start;
  size_t cursor = reader->cursor;
  uint64_t total_rows = reader->total_rows;
  const uint64_t tile_rows = reader->tile_rows;

#define MIXDATE_DELIM(position, delimiter)                                     \
  do {                                                                         \
    const char *field_end = base + (position);                                 \
    if (field == 0) {                                                          \
      if ((delimiter) != '\t')                                                 \
        goto field_count_error;                                                \
      field = 1;                                                               \
    } else {                                                                   \
      if ((delimiter) != '\n')                                                 \
        goto field_count_error;                                                \
      const char *date_end = field_end;                                        \
      if (date_end > field_start && date_end[-1] == '\r')                      \
        date_end--;                                                            \
      int32_t value = 0;                                                       \
      if (!raw_parse_date_fast(field_start,                                    \
                               (size_t)(date_end - field_start), &value))      \
        goto parse_error;                                                      \
      target1[rows] = value;                                                   \
      row_offsets[rows] = (uint64_t)(row_start - base);                        \
      field = 0;                                                               \
      rows++;                                                                  \
      total_rows++;                                                           \
      row_start = field_end + 1; field_start = row_start; \
      if (rows == tile_rows)                                                   \
        goto yield_tile;                                                       \
    }                                                                          \
    field_start = field_end + 1;                                               \
  } while (0)

  for (;;) {
    if (mask != 0) {
      while (mask != 0) {
        unsigned bit = (unsigned)__builtin_ctzll(mask);
        mask &= mask - 1u;
        size_t position = chunk_start + bit;
        MIXDATE_DELIM(position, data[position]);
      }
      continue;
    }
    if (cursor + 64u <= length) {
      const unsigned char *block = data + cursor;
      chunk_start = cursor;
      mask =
          (uint64_t)delimiter_mask16(block) |
          ((uint64_t)delimiter_mask16(block + 16u) << 16) |
          ((uint64_t)delimiter_mask16(block + 32u) << 32) |
          ((uint64_t)delimiter_mask16(block + 48u) << 48);
      cursor += 64u;
      continue;
    }
    if (cursor + 16u <= length) {
      chunk_start = cursor;
      mask = delimiter_mask16(data + cursor);
      cursor += 16u;
      continue;
    }
    if (cursor < length) {
      size_t tail_start = cursor;
      uint64_t tail_mask = 0;
      while (cursor < length) {
        unsigned char byte = data[cursor];
        if (byte == '\t' || byte == '\n')
          tail_mask |= 1ull << (cursor - tail_start);
        cursor++;
      }
      chunk_start = tail_start;
      mask = tail_mask;
      if (tail_mask != 0)
        continue;
    }
    reader->finished = 1;
    {
      const char *limit = (const char *)data + length;
      if (field > 0 || field_start < limit) {
        if (field + 1u != 2u)
          goto field_count_error;
        const char *date_end = limit;
        if (date_end > field_start && date_end[-1] == '\r')
          date_end--;
        int32_t value = 0;
        if (!raw_parse_date_fast(field_start,
                                 (size_t)(date_end - field_start), &value))
          goto parse_error;
        target1[rows] = value;
        row_offsets[rows] = (uint64_t)(row_start - base);
        rows++;
        total_rows++;
      }
    }
    if (rows > 0)
      goto yield_tile;
    reader->mask = 0;
    reader->chunk_start = chunk_start;
    reader->cursor = cursor;
    reader->total_rows = total_rows;
    reader->field_start = field_start;
    return 0;
  }
#undef MIXDATE_DELIM

yield_tile:
  reader->mask = mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  tile->rows = rows;
  tile->base = (const char *)reader->data;
  tile->data = (const void *const *)reader->values;
  tile->bytes = length;
  if (reader->compact_lazy && row_offsets) {
    tile->compact_lazy = 1;
    tile->field_count = 2u;
    tile->row_offsets = reader->row_offsets;
    tile->column_field = reader->column_field;
  }
  return 1;

parse_error:
  if (!raw_field_error(parser, 1, rows, "date"))
    return -1;
  return -1;

field_count_error:
  reader->mask = mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  if (error && error_capacity)
    snprintf(error, error_capacity,
             "raw source: %s line %llu has wrong field count", reader->path,
             (unsigned long long)(total_rows + 1));
  return -1;
}

static int RAW_HOT_OPT RAW_HOT_ALIGN RAW_MULTIVERSION
raw_tile_next_i32_i32_date_date(aigen_raw_tile_reader *reader,
                                aigen_raw_tile *tile, char *error,
                                size_t error_capacity) {
  RawParser *parser = &reader->parser;
  parser->error = error;
  parser->error_capacity = error_capacity;
  parser->line_base = reader->total_rows;
  int32_t *target0 = parser->field_target[0];
  int32_t *target1 = parser->field_target[1];
  int32_t *target2 = parser->field_target[2];
  int32_t *target3 = parser->field_target[3];
  const unsigned char *data = reader->data;
  const size_t length = reader->length;
  const char *base = (const char *)data;
  const uint64_t bytes = (uint64_t)length;
  const char *safe_end = raw_safe_end(base, bytes);
  const char *field_start = reader->field_start;
  uint32_t field = 0;
  uint64_t rows = 0;
  uint64_t mask = reader->mask;
  size_t chunk_start = reader->chunk_start;
  size_t cursor = reader->cursor;
  uint64_t total_rows = reader->total_rows;
  const uint64_t tile_rows = reader->tile_rows;
  uint64_t pending_aligned = 0;
  const char *pending_start = NULL;
  const char *pending_end = NULL;
  int pending_valid = 0;
  const char *pending_date_start = NULL;
  const char *pending_date_end = NULL;
  int pending_date_valid = 0;

#define NUMDATE_STORE_I32(TARGET, INDEX)                                      \
  do {                                                                        \
    uint64_t fast = 0;                                                        \
    if (raw_parse_short_digits(field_start,                                   \
                               (size_t)(field_end - field_start), safe_end,   \
                               &fast)) {                                      \
      (TARGET)[(INDEX)] = (int32_t)fast;                                      \
    } else {                                                                  \
      const char *cursor_field = field_start;                                 \
      int32_t value = 0;                                                      \
      if (!parse_i32_field(&cursor_field, field_end, &value) ||               \
          cursor_field != field_end)                                          \
        goto parse_error;                                                     \
      (TARGET)[(INDEX)] = value;                                              \
    }                                                                         \
  } while (0)

#define NUMDATE_STORE_DATE(TARGET, INDEX, END_POINTER)                        \
  do {                                                                        \
    const char *date_end = (END_POINTER);                                     \
    if (date_end > field_start && date_end[-1] == '\r')                       \
      date_end--;                                                             \
    int32_t value = 0;                                                        \
    if (!raw_parse_date_fast(field_start, (size_t)(date_end - field_start),   \
                             &value))                                         \
      goto parse_error;                                                       \
    (TARGET)[(INDEX)] = value;                                                \
  } while (0)

  for (;;) {
    if (mask != 0) {
      while (mask != 0) {
        unsigned bit = (unsigned)__builtin_ctzll(mask);
        mask &= mask - 1u;
        size_t position = chunk_start + bit;
        const char *field_end = base + position;
        unsigned char delimiter = data[position];
        if (field == 0u) {
          if (delimiter != '\t')
            goto field_count_error;
          if (raw_prepare_short_digits(field_start,
                                       (size_t)(field_end - field_start),
                                       safe_end, &pending_aligned)) {
            pending_start = field_start;
            pending_end = field_end;
            pending_valid = 1;
          } else {
            pending_valid = 0;
            NUMDATE_STORE_I32(target0, rows);
          }
          field = 1;
          field_start = field_end + 1;
        } else if (field == 1u) {
          if (delimiter != '\t')
            goto field_count_error;
          uint64_t second_aligned = 0;
          int paired = 0;
          if (pending_valid &&
              raw_prepare_short_digits(field_start,
                                       (size_t)(field_end - field_start),
                                       safe_end, &second_aligned)) {
            uint64_t value0 = 0;
            uint64_t value1 = 0;
            if (raw_convert_digits8_pair(pending_aligned, second_aligned,
                                         &value0, &value1)) {
              target0[rows] = (int32_t)value0;
              target1[rows] = (int32_t)value1;
              paired = 1;
            }
          }
          if (!paired) {
            if (pending_valid) {
              int32_t slow0 = 0;
              if (!raw_parse_i32_slow(pending_start, pending_end, &slow0)) {
                field = 0;
                goto parse_error;
              }
              target0[rows] = slow0;
            }
            if (pending_valid &&
                raw_prepare_short_digits(field_start,
                                         (size_t)(field_end - field_start),
                                         safe_end, &second_aligned)) {
              int32_t slow1 = 0;
              if (!raw_parse_i32_slow(field_start, field_end, &slow1)) {
                field = 1;
                goto parse_error;
              }
              target1[rows] = slow1;
            } else {
              NUMDATE_STORE_I32(target1, rows);
            }
          }
          pending_valid = 0;
          field = 2;
          field_start = field_end + 1;
        } else if (field == 2u) {
          if (delimiter != '\t')
            goto field_count_error;
          const char *end2 = field_end;
          if (end2 > field_start && end2[-1] == '\r')
            end2--;
          pending_date_start = field_start;
          pending_date_end = end2;
          pending_date_valid = 1;
          field = 3;
          field_start = field_end + 1;
        } else {
          if (delimiter != '\n') {
            if (pending_date_valid) {
              int32_t value2 = 0;
              if (!raw_parse_date_fast(
                      pending_date_start,
                      (size_t)(pending_date_end - pending_date_start),
                      &value2)) {
                field = 2;
                goto parse_error;
              }
              target2[rows] = value2;
              pending_date_valid = 0;
            }
            goto field_count_error;
          }
          const char *end3 = field_end;
          if (end3 > field_start && end3[-1] == '\r')
            end3--;
          int paired = 0;
          if (pending_date_valid &&
              (size_t)(pending_date_end - pending_date_start) == 10u &&
              (size_t)(end3 - field_start) == 10u) {
            int32_t value2 = 0;
            int32_t value3 = 0;
            if (raw_parse_date_pair_fast(pending_date_start, field_start,
                                         &value2, &value3)) {
              target2[rows] = value2;
              target3[rows] = value3;
              paired = 1;
            }
          }
          if (!paired) {
            if (pending_date_valid) {
              int32_t value2 = 0;
              if (!raw_parse_date_fast(
                      pending_date_start,
                      (size_t)(pending_date_end - pending_date_start),
                      &value2)) {
                field = 2;
                goto parse_error;
              }
              target2[rows] = value2;
            }
            int32_t value3 = 0;
            if (!raw_parse_date_fast(field_start,
                                     (size_t)(end3 - field_start), &value3)) {
              field = 3;
              goto parse_error;
            }
            target3[rows] = value3;
          }
          pending_date_valid = 0;
          field = 0;
          rows++;
          total_rows++;
          field_start = field_end + 1;
          if (rows == tile_rows)
            goto yield_tile;
        }
      }
      continue;
    }
    if (cursor + 64u <= length) {
      const unsigned char *block = data + cursor;
      chunk_start = cursor;
      mask =
          (uint64_t)delimiter_mask16(block) |
          ((uint64_t)delimiter_mask16(block + 16u) << 16) |
          ((uint64_t)delimiter_mask16(block + 32u) << 32) |
          ((uint64_t)delimiter_mask16(block + 48u) << 48);
      cursor += 64u;
      continue;
    }
    if (cursor + 16u <= length) {
      chunk_start = cursor;
      mask = delimiter_mask16(data + cursor);
      cursor += 16u;
      continue;
    }
    if (cursor < length) {
      size_t tail_start = cursor;
      uint64_t tail_mask = 0;
      while (cursor < length) {
        unsigned char byte = data[cursor];
        if (byte == '\t' || byte == '\n')
          tail_mask |= 1ull << (cursor - tail_start);
        cursor++;
      }
      chunk_start = tail_start;
      mask = tail_mask;
      if (tail_mask != 0)
        continue;
    }
    reader->finished = 1;
    {
      const char *limit = (const char *)data + length;
      if (field > 0 || field_start < limit) {
        if (field + 1u != 4u)
          goto field_count_error;
        if (pending_date_valid) {
          int32_t value2 = 0;
          if (!raw_parse_date_fast(
                  pending_date_start,
                  (size_t)(pending_date_end - pending_date_start),
                  &value2)) {
            field = 2;
            goto parse_error;
          }
          target2[rows] = value2;
          pending_date_valid = 0;
        }
        NUMDATE_STORE_DATE(target3, rows, limit);
        rows++;
        total_rows++;
      }
    }
    if (rows > 0)
      goto yield_tile;
    reader->mask = 0;
    reader->chunk_start = chunk_start;
    reader->cursor = cursor;
    reader->total_rows = total_rows;
    reader->field_start = field_start;
    return 0;
  }
#undef NUMDATE_STORE_I32
#undef NUMDATE_STORE_DATE

yield_tile:
  reader->mask = mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  tile->rows = rows;
  tile->base = (const char *)reader->data;
  tile->data = (const void *const *)reader->values;
  tile->bytes = length;
  return 1;

parse_error:
  {
    uint32_t bad_field = field;
    const char *bad = (bad_field < 2u) ? "i32" : "date";
    if (!raw_field_error(parser, bad_field, rows, bad))
      return -1;
  }
  return -1;

field_count_error:
  reader->mask = mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  if (error && error_capacity)
    snprintf(error, error_capacity,
             "raw source: %s line %llu has wrong field count", reader->path,
             (unsigned long long)(total_rows + 1));
  return -1;
}

/* Scan one row starting at row_start until its newline or file_end,
 * collecting tab offsets relative to row_start. Returns the newline pointer
 * (or file_end when the final row has no newline); *status becomes 0 when
 * the row does not contain exactly tab_count tabs. */


static __attribute__((noinline)) int raw_dec2_pair_slow(
    RawParser *parser, uint32_t field0, uint32_t field1, uint64_t row,
    const char *start0, const char *end0, const char *start1,
    const char *end1, int64_t *out0, int64_t *out1) {
  if (!raw_parse_dec2_slow(start0, end0, out0)) {
    (void)raw_field_error(parser, field0, row, "numeric");
    return 0;
  }
  if (!raw_parse_dec2_slow(start1, end1, out1)) {
    (void)raw_field_error(parser, field1, row, "numeric");
    return 0;
  }
  return 1;
}

static RAW_ALWAYS_INLINE int raw_prepare_dec2_len(const char *start,
                                                   uint32_t length,
                                                   const char *safe_end,
                                                   uint64_t *aligned_out) {
  if (length - 4u > 4u || start[length - 3u] != '.' ||
      (uintptr_t)start > (uintptr_t)safe_end)
    return 0;
  uint64_t word = 0;
  memcpy(&word, start, sizeof(word));
  uint64_t low = raw_dec2_low_mask[length];
  uint64_t shifted = (word & low) | ((word >> 8) & ~low);
  *aligned_out =
      (shifted << raw_dec2_shift[length]) | raw_digit_pad[length - 1u];
  return 1;
}

static __attribute__((noinline)) int raw_date_str_str_dec4_row_slow(
    RawParser *parser, const char *base, const char *safe_end,
    const char *row_start, const char *row_end, uint64_t row) {
  uint32_t positions[7];
  uint32_t found = 0;
  for (const char *scan = row_start; scan < row_end; ++scan) {
    if (*scan != '\t')
      continue;
    if (found == 6u)
      return 0;
    positions[found++] = (uint32_t)(scan - row_start);
  }
  if (found != 6u)
    return 0;
  int32_t *target0 = parser->field_target[0];
  aigen_raw_slice *target1 = parser->field_target[1];
  aigen_raw_slice *target2 = parser->field_target[2];
  int64_t *target3 = parser->field_target[3];
  int64_t *target4 = parser->field_target[4];
  int64_t *target5 = parser->field_target[5];
  int64_t *target6 = parser->field_target[6];
  const char *p0 = row_start;
  const char *e0 = row_start + positions[0];
  const char *p1 = e0 + 1;
  const char *e1 = row_start + positions[1];
  const char *p2 = e1 + 1;
  const char *e2 = row_start + positions[2];
  const char *p3 = e2 + 1;
  const char *e3 = row_start + positions[3];
  const char *p4 = e3 + 1;
  const char *e4 = row_start + positions[4];
  const char *p5 = e4 + 1;
  const char *e5 = row_start + positions[5];
  const char *p6 = e5 + 1;
  const char *e6 = row_end;
  if (e6 > p6 && e6[-1] == '\r')
    e6--;
  int32_t date = 0;
  if (!raw_parse_date_fast(p0, (size_t)(e0 - p0), &date)) {
    (void)raw_field_error(parser, 0, row, "date");
    return -1;
  }
  target0[row] = date;
  target1[row] = aigen_raw_slice_make((uint64_t)(p1 - base),
                                      (uint32_t)(e1 - p1));
  target2[row] = aigen_raw_slice_make((uint64_t)(p2 - base),
                                      (uint32_t)(e2 - p2));
  uint64_t aligned3 = 0;
  uint64_t aligned4 = 0;
  uint64_t value3 = 0;
  uint64_t value4 = 0;
  int64_t slow3 = 0;
  int64_t slow4 = 0;
  if (raw_prepare_dec2_aligned(p3, e3, safe_end, &aligned3) &&
      raw_prepare_dec2_aligned(p4, e4, safe_end, &aligned4) &&
      raw_convert_digits8_pair(aligned3, aligned4, &value3, &value4)) {
    target3[row] = (int64_t)value3;
    target4[row] = (int64_t)value4;
  } else {
    if (!raw_dec2_pair_slow(parser, 3, 4, row, p3, e3, p4, e4, &slow3,
                            &slow4))
      return -1;
    target3[row] = slow3;
    target4[row] = slow4;
  }
  uint64_t aligned5 = 0;
  uint64_t aligned6 = 0;
  uint64_t value5 = 0;
  uint64_t value6 = 0;
  int64_t slow5 = 0;
  int64_t slow6 = 0;
  if (raw_prepare_dec2_aligned(p5, e5, safe_end, &aligned5) &&
      raw_prepare_dec2_aligned(p6, e6, safe_end, &aligned6) &&
      raw_convert_digits8_pair(aligned5, aligned6, &value5, &value6)) {
    target5[row] = (int64_t)value5;
    target6[row] = (int64_t)value6;
  } else {
    if (!raw_dec2_pair_slow(parser, 5, 6, row, p5, e5, p6, e6, &slow5,
                            &slow6))
      return -1;
    target5[row] = slow5;
    target6[row] = slow6;
  }
  return 1;
}

static const uint8_t raw_date_str_str_dec4_widths[64][2] = {
    [37] = {4, 7}, [38] = {4, 8}, [39] = {5, 8}, [40] = {5, 9}};

static int RAW_HOT_OPT RAW_HOT_ALIGN RAW_MULTIVERSION
raw_tile_next_date_str_str_dec4(aigen_raw_tile_reader *reader,
                                aigen_raw_tile *tile, char *error,
                                size_t error_capacity) {
  RawParser *parser = &reader->parser;
  parser->error = error;
  parser->error_capacity = error_capacity;
  int32_t *target0 = parser->field_target[0];
  aigen_raw_slice *target1 = parser->field_target[1];
  aigen_raw_slice *target2 = parser->field_target[2];
  int64_t *target3 = parser->field_target[3];
  int64_t *target4 = parser->field_target[4];
  int64_t *target5 = parser->field_target[5];
  int64_t *target6 = parser->field_target[6];
  const unsigned char *data = reader->data;
  const size_t length = reader->length;
  const char *base = (const char *)data;
  const char *file_end = base + length;
  const char *safe_end = raw_safe_end(base, (uint64_t)length);
  const char *field_start = reader->field_start;
  uint64_t total_rows = reader->total_rows;
  const uint64_t tile_rows = reader->tile_rows;
  uint64_t rows = 0;
  uint64_t line_mask = reader->line_mask;
  size_t chunk_start = reader->chunk_start;
  size_t cursor = reader->cursor;
  if (!reader->line_scan_active) {
    size_t offset = (size_t)(field_start - base);
    if (offset > length)
      offset = length;
    line_mask = 0;
    chunk_start = offset;
    cursor = offset;
    reader->line_scan_active = 1;
  }
  parser->line_base = total_rows;
  for (;;) {
    const char *row_end = NULL;
    if (line_mask == 0) {
      if (cursor + 64u <= length) {
        const unsigned char *block = data + cursor;
        chunk_start = cursor;
        line_mask = (uint64_t)raw_line_mask16(block) |
                    ((uint64_t)raw_line_mask16(block + 16u) << 16) |
                    ((uint64_t)raw_line_mask16(block + 32u) << 32) |
                    ((uint64_t)raw_line_mask16(block + 48u) << 48);
        cursor += 64u;
        if (line_mask == 0)
          continue;
      } else if (cursor + 16u <= length) {
        chunk_start = cursor;
        line_mask = raw_line_mask16(data + cursor);
        cursor += 16u;
        if (line_mask == 0)
          continue;
      } else if (cursor < length) {
        size_t tail_start = cursor;
        uint64_t tail_mask = 0;
        while (cursor < length) {
          if (data[cursor] == '\n')
            tail_mask |= UINT64_C(1) << (cursor - tail_start);
          cursor++;
        }
        chunk_start = tail_start;
        line_mask = tail_mask;
        if (line_mask == 0)
          continue;
      } else {
        if (field_start >= file_end)
          break;
        row_end = file_end;
      }
    }
    if (row_end == NULL) {
      unsigned bit = (unsigned)__builtin_ctzll(line_mask);
      line_mask &= line_mask - 1u;
      row_end = base + chunk_start + bit;
    }
    const char *row_start = field_start;
    uint64_t row_length = (uint64_t)(row_end - row_start);
    uint32_t qty_len = 0;
    uint32_t price_len = 0;
    if (row_length < 64u) {
      qty_len = raw_date_str_str_dec4_widths[row_length][0];
      price_len = raw_date_str_str_dec4_widths[row_length][1];
    }
    int shape = qty_len != 0;
    uint32_t tab_qty = 15u + qty_len;
    uint32_t price_start = tab_qty + 1u;
    uint32_t tab_price = price_start + price_len;
    uint32_t tab_discount = tab_price + 5u;
    uint32_t discount_start = tab_price + 1u;
    uint32_t tax_start = tab_discount + 1u;
    shape &= row_start[10] == '\t';
    shape &= row_start[12] == '\t';
    shape &= row_start[14] == '\t';
    shape &= row_start[tab_qty] == '\t';
    shape &= row_start[tab_price] == '\t';
    shape &= row_start[tab_discount] == '\t';
    if (shape) {
      int32_t date = 0;
      if (!raw_parse_date_fast(row_start, 10u, &date)) {
        (void)raw_field_error(parser, 0, rows, "date");
        return -1;
      }
      target0[rows] = date;
      target1[rows] = aigen_raw_slice_make(
          (uint64_t)(row_start + 11u - base), 1u);
      target2[rows] = aigen_raw_slice_make(
          (uint64_t)(row_start + 13u - base), 1u);
      const char *p3 = row_start + 15u;
      const char *e3 = row_start + tab_qty;
      const char *p4 = row_start + price_start;
      const char *e4 = row_start + tab_price;
      uint64_t aligned3 = 0;
      uint64_t aligned4 = 0;
      uint64_t value3 = 0;
      uint64_t value4 = 0;
      int64_t slow3 = 0;
      int64_t slow4 = 0;
      if (raw_prepare_dec2_len(p3, qty_len, safe_end, &aligned3) &&
          raw_prepare_dec2_len(p4, price_len, safe_end, &aligned4) &&
          raw_convert_digits8_pair(aligned3, aligned4, &value3, &value4)) {
        target3[rows] = (int64_t)value3;
        target4[rows] = (int64_t)value4;
      } else {
        if (!raw_dec2_pair_slow(parser, 3, 4, rows, p3, e3, p4, e4, &slow3,
                                &slow4))
          return -1;
        target3[rows] = slow3;
        target4[rows] = slow4;
      }
      const char *p5 = row_start + discount_start;
      const char *e5 = row_start + tab_discount;
      const char *p6 = row_start + tax_start;
      const char *e6 = row_end;
      uint64_t aligned5 = 0;
      uint64_t aligned6 = 0;
      uint64_t value5 = 0;
      uint64_t value6 = 0;
      int64_t slow5 = 0;
      int64_t slow6 = 0;
      if (raw_prepare_dec2_len(p5, 4u, safe_end, &aligned5) &&
          raw_prepare_dec2_len(p6, 4u, safe_end, &aligned6) &&
          raw_convert_digits8_pair(aligned5, aligned6, &value5, &value6)) {
        target5[rows] = (int64_t)value5;
        target6[rows] = (int64_t)value6;
      } else {
        if (!raw_dec2_pair_slow(parser, 5, 6, rows, p5, e5, p6, e6, &slow5,
                                &slow6))
          return -1;
        target5[rows] = slow5;
        target6[rows] = slow6;
      }
    } else {
      int parsed = raw_date_str_str_dec4_row_slow(
          parser, base, safe_end, row_start, row_end, rows);
      if (parsed == 0)
        goto field_count_error;
      if (parsed < 0)
        return -1;
    }
    rows++;
    total_rows++;
    if (row_end < file_end)
      field_start = row_end + 1;
    else
      field_start = file_end;
    if (rows == tile_rows)
      break;
  }
  reader->field_start = field_start;
  reader->total_rows = total_rows;
  reader->mask = 0;
  reader->line_mask = line_mask;
  reader->cursor = cursor;
  reader->chunk_start = chunk_start;
  if (field_start >= file_end) {
    reader->finished = 1;
    if (rows == 0)
      return 0;
  }
  tile->rows = rows;
  tile->base = base;
  tile->data = (const void *const *)reader->values;
  tile->bytes = length;
  return rows == 0 ? 0 : 1;

field_count_error:
  reader->field_start = field_start;
  reader->total_rows = total_rows;
  if (error && error_capacity)
    snprintf(error, error_capacity,
             "raw source: %s line %llu has wrong field count", reader->path,
             (unsigned long long)(total_rows + 1));
  return -1;
}

int RAW_HOT_OPT RAW_HOT_ALIGN RAW_MULTIVERSION aigen_raw_tile_next(aigen_raw_tile_reader *reader,
                                    aigen_raw_tile *tile, char *error,
                                    size_t error_capacity) {
  if (!reader || !tile) {
    set_error(error, error_capacity, "raw source: invalid arguments");
    return -1;
  }
  tile->rows = 0;
  tile->base = NULL;
  tile->data = NULL;
  tile->bytes = 0;
  tile->compact_lazy = 0;
  tile->field_count = 0;
  tile->row_offsets = NULL;
  tile->column_field = NULL;
  if (reader->finished)
    return 0;
  if (reader->length == 0) {
    reader->finished = 1;
    return 0;
  }
  if (reader->row_filter || reader->has_filter)
    return aigen_raw_tile_next_filtered(reader, tile, error, error_capacity);
  RawParser *parser = &reader->parser;
  if (reader->compact_lazy &&
      raw_compact_string_fields(parser, parser->field_count))
    return raw_tile_next_compact_slices(reader, tile, error, error_capacity);
  int layout = raw_tile_layout_kind(parser, reader->compact_lazy,
                                    reader->row_offsets);
  if (layout == RAW_TILE_LAYOUT_I32_I32_DATE_DATE)
    return raw_tile_next_i32_i32_date_date(reader, tile, error,
                                           error_capacity);
  if (layout == RAW_TILE_LAYOUT_DATE_STR_STR_DEC4)
    return raw_tile_next_date_str_str_dec4(reader, tile, error,
                                           error_capacity);
  if (layout == RAW_TILE_LAYOUT_COMPACT_SKIP_STR_STR_I32)
    return raw_tile_next_compact_skip_str_str_i32(reader, tile, error,
                                                   error_capacity);
  if (layout == RAW_TILE_LAYOUT_COMPACT_SKIP_DATE)
    return raw_tile_next_compact_skip_date(reader, tile, error,
                                           error_capacity);
  if (layout == RAW_TILE_LAYOUT_COMPACT_SINGLE_DATE) {
    uint32_t active_field = 0;
    for (uint32_t field = 0; field < parser->field_count; ++field)
      if (parser->field_column[field] >= 0) {
        active_field = field;
        break;
      }
    if (active_field + 1u == parser->field_count)
      return raw_tile_next_compact_single_date_last(reader, tile, error,
                                                    error_capacity);
    return raw_tile_next_compact_single_date(reader, tile, error,
                                             error_capacity);
  }
  if (layout == RAW_TILE_LAYOUT_COMPACT_SKIP_STR_DATE3)
    return raw_tile_next_compact_skip_str_date3(reader, tile, error,
                                                error_capacity);
  if (layout == RAW_TILE_LAYOUT_COMPACT_SKIP_DATE_STR)
    return raw_tile_next_compact_skip_date_str(reader, tile, error,
                                               error_capacity);
  parser->error = error;
  parser->error_capacity = error_capacity;
  parser->line_base = reader->total_rows;
  uint32_t field = 0;
  const char *field_start = reader->field_start;
  const char *row_start = field_start;
  uint64_t rows = 0;
  const uint32_t field_count = parser->field_count;
  const unsigned char *data = reader->data;
  const size_t length = reader->length;
  /* Keep the scan hot state in locals: field stores go through void * column
   * targets, so reader fields would otherwise be reloaded per delimiter. */
  uint64_t mask = reader->mask;
  size_t chunk_start = reader->chunk_start;
  size_t cursor = reader->cursor;
  uint64_t total_rows = reader->total_rows;
  uint64_t *row_offsets = reader->row_offsets;
  const uint64_t tile_rows = reader->tile_rows;
  const char *base = (const char *)data;
  const uint64_t bytes = (uint64_t)length;
  const char *safe_end = raw_safe_end(base, bytes);

#define TILE_STORE_DELIMITER(position, delimiter)                             \
  do {                                                                        \
    const char *field_end = base + (position);                                \
    if (field + 1u < field_count) {                                           \
      if ((delimiter) != '\t')                                                \
        goto field_count_error;                                               \
      if (!raw_store_field(parser, base, safe_end, field, rows, field_start,  \
                           field_end, 0))                                     \
        goto fail;                                                            \
      field++;                                                                \
      field_start = field_end + 1;                                            \
    } else {                                                                  \
      if ((delimiter) != '\n')                                                \
        goto field_count_error;                                               \
      if (!raw_store_field(parser, base, safe_end, field, rows, field_start,  \
                           field_end, 1))                                     \
        goto fail;                                                            \
      if (row_offsets)                                                        \
        row_offsets[rows] =                                                   \
            (uint64_t)(row_start - (const char *)data);                       \
      field = 0;                                                              \
      rows++;                                                                 \
      total_rows++;                                                           \
      field_start = field_end + 1;                                            \
      row_start = field_start;                                                \
      if (rows == tile_rows)                                                  \
        goto yield_tile;                                                      \
    }                                                                         \
  } while (0)

  for (;;) {
    if (mask != 0) {
      while (mask != 0) {
        unsigned bit = (unsigned)__builtin_ctzll(mask);
        mask &= mask - 1u;
        size_t position = chunk_start + bit;
        TILE_STORE_DELIMITER(position, data[position]);
      }
      continue;
    }
    if (cursor + 64u <= length) {
      const unsigned char *block = data + cursor;
      chunk_start = cursor;
      mask =
          (uint64_t)delimiter_mask16(block) |
          ((uint64_t)delimiter_mask16(block + 16u) << 16) |
          ((uint64_t)delimiter_mask16(block + 32u) << 32) |
          ((uint64_t)delimiter_mask16(block + 48u) << 48);
      cursor += 64u;
      continue;
    }
    if (cursor + 16u <= length) {
      chunk_start = cursor;
      mask = delimiter_mask16(data + cursor);
      cursor += 16u;
      continue;
    }
    if (cursor < length) {
      size_t tail_start = cursor;
      uint64_t tail_mask = 0;
      while (cursor < length) {
        unsigned char byte = data[cursor];
        if (byte == '\t' || byte == '\n')
          tail_mask |= 1ull << (cursor - tail_start);
        cursor++;
      }
      chunk_start = tail_start;
      mask = tail_mask;
      if (tail_mask != 0)
        continue;
    }
    reader->finished = 1;
    const char *limit = (const char *)data + length;
    if (field > 0 || field_start < limit) {
      if (field + 1u != field_count)
        goto field_count_error;
      if (!raw_store_field(parser, base, safe_end, field, rows, field_start,
                           limit, 1))
        goto fail;
      if (row_offsets)
        row_offsets[rows] = (uint64_t)(row_start - (const char *)data);
      rows++;
      total_rows++;
    }
    if (rows > 0)
      goto yield_tile;
    reader->mask = 0;
    reader->chunk_start = chunk_start;
    reader->cursor = cursor;
    reader->total_rows = total_rows;
    reader->field_start = field_start;
    return 0;
  }
#undef TILE_STORE_DELIMITER

yield_tile:
  reader->mask = mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  tile->rows = rows;
  tile->base = (const char *)reader->data;
  tile->data = (const void *const *)reader->values;
  tile->bytes = length;
  if (reader->compact_lazy && row_offsets) {
    tile->compact_lazy = 1;
    tile->field_count = field_count;
    tile->row_offsets = reader->row_offsets;
    tile->column_field = reader->column_field;
  }
  return 1;

field_count_error:
  reader->mask = mask;
  reader->chunk_start = chunk_start;
  reader->cursor = cursor;
  reader->total_rows = total_rows;
  reader->field_start = field_start;
  if (error && error_capacity)
    snprintf(error, error_capacity,
             "raw source: %s line %llu has wrong field count", reader->path,
             (unsigned long long)(total_rows + 1));
  return -1;
fail:
  return -1;
}

uint64_t aigen_raw_tile_row_bound(const aigen_raw_tile_reader *reader) {
  return reader ? reader->row_bound : 0;
}

uint64_t aigen_raw_tile_bytes(const aigen_raw_tile_reader *reader) {
  return reader ? (uint64_t)reader->length : 0;
}

uint64_t aigen_raw_tile_consumed_bytes(const aigen_raw_tile_reader *reader) {
  if (!reader || !reader->data || !reader->field_start)
    return 0;
  const char *cursor = reader->field_start;
  const char *base = (const char *)reader->data;
  if (cursor < base || cursor > base + reader->length)
    return 0;
  return (uint64_t)(cursor - base);
}

int aigen_raw_tile_set_row_filter(aigen_raw_tile_reader *reader,
                                  aigen_raw_row_filter_fn filter,
                                  void *context, char *error,
                                  size_t error_capacity) {
  if (!reader || !filter) {
    set_error(error, error_capacity, "raw source: invalid arguments");
    return 0;
  }
  reader->row_filter = filter;
  reader->row_filter_context = context;
  reader->has_filter = 0;
  return 1;
}

int aigen_raw_tile_set_filter(aigen_raw_tile_reader *reader,
                              const aigen_raw_filter *filter, char *error,
                              size_t error_capacity) {
  if (!reader || !filter || filter->leaf_count > AIGEN_RAW_FILTER_MAX_LEAVES) {
    set_error(error, error_capacity, "raw source: invalid filter");
    return 0;
  }
  reader->filter = *filter;
  reader->has_filter = 1;
  reader->row_filter = NULL;
  reader->row_filter_context = NULL;
  return 1;
}

uint64_t aigen_raw_tile_input_rows(const aigen_raw_tile_reader *reader) {
  return reader ? reader->total_rows : 0;
}

int aigen_raw_tile_set_lazy(aigen_raw_tile_reader *reader, uint64_t lazy_mask,
                            char *error, size_t error_capacity) {
  if (!reader) {
    set_error(error, error_capacity, "raw source: invalid arguments");
    return 0;
  }
  uint32_t column_count = reader->table ? (uint32_t)reader->table->column_count
                                        : 0u;
  if (column_count < 64u && (lazy_mask >> column_count) != 0) {
    set_error(error, error_capacity, "raw source: invalid lazy column mask");
    return 0;
  }
  /* Deferred columns reuse the STR slice path so eager field parsing keeps
   * the original hot loop; selected rows decode slices after filtering. */
  RawParser *parser = &reader->parser;
  for (uint32_t field = 0; field < parser->field_count; ++field) {
    int32_t column = parser->field_column[field];
    if (column < 0)
      continue;
    if ((lazy_mask & (1ull << (uint32_t)column)) != 0)
      parser->field_type[field] = AIGEN_RAW_STR;
    else
      parser->field_type[field] = reader->table->columns[column].type;
  }
  return 1;
}

int aigen_raw_tile_set_lazy_compact(aigen_raw_tile_reader *reader,
                                     uint64_t lazy_mask, char *error,
                                     size_t error_capacity) {
  if (!reader) {
    set_error(error, error_capacity, "raw source: invalid arguments");
    return 0;
  }
  uint32_t column_count = reader->table ? (uint32_t)reader->table->column_count
                                        : 0u;
  if (column_count < 64u && (lazy_mask >> column_count) != 0) {
    set_error(error, error_capacity, "raw source: invalid lazy column mask");
    return 0;
  }
  if (lazy_mask != 0 && !reader->row_offsets)
    reader->row_offsets = reader->row_offsets_storage;
  RawParser *parser = &reader->parser;
  for (uint32_t field = 0; field < parser->field_count; ++field) {
    int32_t column = parser->field_column[field];
    if (column >= 0 && (lazy_mask & (1ull << (uint32_t)column)) != 0) {
      parser->field_column[field] = -1;
      parser->field_type[field] = RAW_FIELD_SKIP;
    }
  }
  reader->compact_lazy = lazy_mask != 0 ? 1 : 0;
  reader->compact_scan_active = 0;
  return 1;
}

int aigen_raw_tile_skip_columns(aigen_raw_tile_reader *reader,
                                uint64_t skip_mask, char *error,
                                size_t error_capacity) {
  if (!reader) {
    set_error(error, error_capacity, "raw source: invalid arguments");
    return 0;
  }
  uint32_t column_count = reader->table ? (uint32_t)reader->table->column_count
                                        : 0u;
  if (column_count < 64u && (skip_mask >> column_count) != 0) {
    set_error(error, error_capacity, "raw source: invalid skip column mask");
    return 0;
  }
  RawParser *parser = &reader->parser;
  for (uint32_t field = 0; field < parser->field_count; ++field) {
    int32_t column = parser->field_column[field];
    if (column >= 0 && (skip_mask & (1ull << (uint32_t)column)) != 0) {
      parser->field_column[field] = -1;
      parser->field_type[field] = RAW_FIELD_SKIP;
    }
  }
  return 1;
}

static int raw_lazy_decode_error(char *error, size_t error_capacity,
                                 uint32_t column, uint64_t row,
                                 const char *expected) {
  if (error && error_capacity)
    snprintf(error, error_capacity,
             "raw source: lazy column %u row %llu is not %s", column,
             (unsigned long long)(row + 1u), expected);
  return 0;
}

static RAW_ALWAYS_INLINE int raw_decode_value(
    const aigen_raw_tile *tile, uint32_t column, uint64_t row,
    aigen_raw_type type, const char *start, const char *limit, void *target,
    uint64_t target_index, char *error, size_t error_capacity) {
  switch (type) {
  case AIGEN_RAW_STR: {
    aigen_raw_slice *slices = (aigen_raw_slice *)target;
    slices[target_index] = aigen_raw_slice_make(
        (uint64_t)(start - tile->base), (uint32_t)(limit - start));
    return 1;
  }
  case AIGEN_RAW_DEC2: {
    int64_t fast = 0;
    if (raw_parse_dec2_fast(start, limit,
                            raw_safe_end(tile->base, tile->bytes), &fast)) {
      ((int64_t *)target)[target_index] = fast;
      return 1;
    }
    int64_t value = 0;
    if (!raw_parse_dec2_slow(start, limit, &value))
      return raw_lazy_decode_error(error, error_capacity, column, row,
                                   "numeric");
    ((int64_t *)target)[target_index] = value;
    return 1;
  }
  case AIGEN_RAW_I32: {
    uint64_t fast = 0;
    if (raw_parse_short_digits(start, (size_t)(limit - start),
                               raw_safe_end(tile->base, tile->bytes),
                               &fast)) {
      ((int32_t *)target)[target_index] = (int32_t)fast;
      return 1;
    }
    int32_t value = 0;
    if (!raw_parse_i32_slow(start, limit, &value))
      return raw_lazy_decode_error(error, error_capacity, column, row, "i32");
    ((int32_t *)target)[target_index] = value;
    return 1;
  }
  case AIGEN_RAW_DATE: {
    int32_t value = 0;
    if (!raw_parse_date_fast(start, (size_t)(limit - start), &value))
      return raw_lazy_decode_error(error, error_capacity, column, row,
                                   "date");
    ((int32_t *)target)[target_index] = value;
    return 1;
  }
  case AIGEN_RAW_I64: {
    uint64_t fast = 0;
    if (raw_parse_short_digits(start, (size_t)(limit - start),
                               raw_safe_end(tile->base, tile->bytes),
                               &fast)) {
      ((int64_t *)target)[target_index] = (int64_t)fast;
      return 1;
    }
    int64_t value = 0;
    if (!raw_parse_i64_slow(start, limit, &value))
      return raw_lazy_decode_error(error, error_capacity, column, row,
                                   "numeric");
    ((int64_t *)target)[target_index] = value;
    return 1;
  }
  case AIGEN_RAW_F64: {
    double value = 0.0;
    if (!parse_f64(start, limit, &value))
      return raw_lazy_decode_error(error, error_capacity, column, row, "f64");
    ((double *)target)[target_index] = value;
    return 1;
  }
  }
  return 0;
}

int aigen_raw_tile_decode_selected(
    const aigen_raw_tile *tile, uint32_t column, aigen_raw_type type,
                                   const uint64_t *selected, uint64_t count,
                                   void *target, int sparse, char *error,
                                   size_t error_capacity) {
  if (!tile || !tile->data || !tile->base || !target ||
      column >= AIGEN_RAW_MAX_COLUMNS) {
    set_error(error, error_capacity, "raw source: invalid decode arguments");
    return 0;
  }
  if (count == 0)
    return 1;
  int compact = tile->compact_lazy != 0 && tile->row_offsets != NULL &&
                tile->column_field != NULL;
  if (!compact) {
    const aigen_raw_slice *slices = tile->data[column];
    if (!slices) {
      set_error(error, error_capacity, "raw source: deferred column missing");
      return 0;
    }
    for (uint64_t index = 0; index < count; ++index) {
      uint64_t row = selected ? selected[index] : index;
      if (row >= tile->rows) {
        set_error(error, error_capacity, "raw source: decode row out of range");
        return 0;
      }
      uint64_t target_index = (sparse && selected) ? row : index;
      const char *start = tile->base + slices[row].offset;
      const char *limit = start + slices[row].length;
      switch (type) {
      case AIGEN_RAW_STR:
        ((aigen_raw_slice *)target)[target_index] = slices[row];
        continue;
      case AIGEN_RAW_DEC2: {
        int64_t fast = 0;
        if (raw_parse_dec2_fast(start, limit,
                                raw_safe_end(tile->base, tile->bytes),
                                &fast)) {
          ((int64_t *)target)[target_index] = fast;
          continue;
        }
        int64_t value = 0;
        if (!raw_parse_dec2_slow(start, limit, &value))
          return raw_lazy_decode_error(error, error_capacity, column, row,
                                       "numeric");
        ((int64_t *)target)[target_index] = value;
        continue;
      }
      case AIGEN_RAW_I32: {
        uint64_t fast = 0;
        if (raw_parse_short_digits(start, (size_t)(limit - start),
                                   raw_safe_end(tile->base, tile->bytes),
                                   &fast)) {
          ((int32_t *)target)[target_index] = (int32_t)fast;
          continue;
        }
        int32_t value = 0;
        if (!raw_parse_i32_slow(start, limit, &value))
          return raw_lazy_decode_error(error, error_capacity, column, row,
                                       "i32");
        ((int32_t *)target)[target_index] = value;
        continue;
      }
      case AIGEN_RAW_DATE: {
        int32_t value = 0;
        if (!raw_parse_date_fast(start, (size_t)(limit - start), &value))
          return raw_lazy_decode_error(error, error_capacity, column, row,
                                       "date");
        ((int32_t *)target)[target_index] = value;
        continue;
      }
      case AIGEN_RAW_I64: {
        uint64_t fast = 0;
        if (raw_parse_short_digits(start, (size_t)(limit - start),
                                   raw_safe_end(tile->base, tile->bytes),
                                   &fast)) {
          ((int64_t *)target)[target_index] = (int64_t)fast;
          continue;
        }
        int64_t value = 0;
        if (!raw_parse_i64_slow(start, limit, &value))
          return raw_lazy_decode_error(error, error_capacity, column, row,
                                       "numeric");
        ((int64_t *)target)[target_index] = value;
        continue;
      }
      case AIGEN_RAW_F64: {
        double value = 0.0;
        if (!parse_f64(start, limit, &value))
          return raw_lazy_decode_error(error, error_capacity, column, row,
                                       "f64");
        ((double *)target)[target_index] = value;
        continue;
      }
      }
    }
    return 1;
  }
  uint32_t target_field = tile->column_field[column];
  if (target_field >= tile->field_count) {
    set_error(error, error_capacity, "raw source: deferred column missing");
    return 0;
  }
  const char *file_end = tile->base + tile->bytes;
  for (uint64_t index = 0; index < count; ++index) {
    uint64_t row = selected ? selected[index] : index;
    if (row >= tile->rows) {
      set_error(error, error_capacity, "raw source: decode row out of range");
      return 0;
    }
    uint64_t target_index = (sparse && selected) ? row : index;
    const char *point = tile->base + tile->row_offsets[row];
    for (uint32_t field = 0; field < target_field; ++field) {
      while (point < file_end && *point != '\t' && *point != '\n')
        point++;
      if (point >= file_end || *point != '\t') {
        set_error(error, error_capacity,
                  "raw source: compact lazy field missing");
        return 0;
      }
      point++;
    }
    const char *tail = point;
    while (tail < file_end && *tail != '\t' && *tail != '\n')
      tail++;
    if (target_field + 1u == tile->field_count && tail > point &&
        tail[-1] == '\r')
      tail--;
    if (!raw_decode_value(tile, column, row, type, point, tail, target,
                          target_index, error, error_capacity))
      return 0;
  }
  return 1;
}

/* Compact lazy decoding for the common leading I32/I32 pair followed by
 * two DEC2 columns. The four field ends come from the same 16-byte delimiter
 * masks as the generic decoder, but digit pairs share one SSE2 validation
 * and multiply-add pass; signed, wide or malformed fields fall back to the
 * exact scalar decoder. */
static RAW_HOT_OPT RAW_HOT_ALIGN int raw_decode_compact_i32_i32_dec2_dec2(
    const aigen_raw_tile *tile, const uint64_t *selected, uint64_t count,
    const aigen_raw_decode_target *targets, int sparse, int strip_last,
    char *error, size_t error_capacity) {
  const char *base = tile->base;
  const char *file_end = base + tile->bytes;
  const char *safe_end = raw_safe_end(base, tile->bytes);
  int32_t *target0 = (int32_t *)targets[0].target;
  int32_t *target1 = (int32_t *)targets[1].target;
  int64_t *target2 = (int64_t *)targets[2].target;
  int64_t *target3 = (int64_t *)targets[3].target;
  for (uint64_t index = 0; index < count; ++index) {
    uint64_t row = selected ? selected[index] : index;
    if (row >= tile->rows) {
      set_error(error, error_capacity, "raw source: decode row out of range");
      return 0;
    }
    if (index + 2u < count) {
      uint64_t ahead_row = selected ? selected[index + 2u] : index + 2u;
      if (ahead_row < tile->rows)
        __builtin_prefetch(base + tile->row_offsets[ahead_row], 0, 3);
    }
    uint64_t target_index = (sparse && selected) ? row : index;
    const char *row_start = base + tile->row_offsets[row];
    const char *cursor = row_start;
    uint32_t positions[4];
    uint32_t found = 0;
#if defined(__SSE2__)
    if ((size_t)(file_end - row_start) >= 32u) {
      uint32_t m0 = delimiter_mask16((const unsigned char *)row_start);
      uint32_t m1 =
          delimiter_mask16((const unsigned char *)row_start + 16u);
      uint64_t m = (uint64_t)m0 | ((uint64_t)m1 << 16);
      uint64_t after0 = m & (m - 1u);
      if (after0 != 0) {
        uint64_t after1 = after0 & (after0 - 1u);
        if (after1 != 0) {
          uint64_t after2 = after1 & (after1 - 1u);
          if (after2 != 0) {
            unsigned b0 = (unsigned)__builtin_ctzll(m);
            unsigned b1 = (unsigned)__builtin_ctzll(after0);
            unsigned b2 = (unsigned)__builtin_ctzll(after1);
            unsigned b3 = (unsigned)__builtin_ctzll(after2);
            const char *d0 = row_start + b0;
            const char *d1 = row_start + b1;
            const char *d2 = row_start + b2;
            if (*d0 != '\n' && *d1 != '\n' && *d2 != '\n') {
              positions[0] = b0;
              positions[1] = b1;
              positions[2] = b2;
              positions[3] = b3;
              found = 4u;
            }
          }
        }
      }
    }
#endif
    while (found < 4u) {
      if ((size_t)(file_end - cursor) >= 16u) {
#if defined(__SSE2__)
        uint32_t mask = delimiter_mask16((const unsigned char *)cursor);
        while (mask != 0 && found < 4u) {
          unsigned bit = (unsigned)__builtin_ctz(mask);
          mask &= mask - 1u;
          const char *delimiter = cursor + bit;
          if (*delimiter == '\n' && found < 3u) {
            set_error(error, error_capacity,
                      "raw source: compact lazy field missing");
            return 0;
          }
          positions[found++] =
              (uint32_t)(delimiter - row_start);
        }
        if (found >= 4u)
          break;
        cursor += 16u;
        continue;
#endif
      }
      while (cursor < file_end && found < 4u) {
        unsigned char byte = (unsigned char)*cursor;
        if (byte == '\t' || byte == '\n') {
          if (byte == '\n' && found < 3u) {
            set_error(error, error_capacity,
                      "raw source: compact lazy field missing");
            return 0;
          }
          positions[found++] = (uint32_t)(cursor - row_start);
        }
        cursor++;
      }
      if (found == 3u && strip_last && cursor == file_end)
        positions[found++] = (uint32_t)(cursor - row_start);
      if (found < 4u) {
        set_error(error, error_capacity,
                  "raw source: compact lazy field missing");
        return 0;
      }
    }
    const char *end0 = row_start + positions[0];
    const char *end1 = row_start + positions[1];
    const char *end2 = row_start + positions[2];
    const char *end3 = row_start + positions[3];
    const char *start0 = row_start;
    const char *start1 = end0 + 1;
    const char *start2 = end1 + 1;
    const char *start3 = end2 + 1;
    if (strip_last && end3 > start3 && end3[-1] == '\r')
      end3--;
    uint64_t aligned0 = 0;
    uint64_t aligned1 = 0;
    uint64_t value0 = 0;
    uint64_t value1 = 0;
    if (raw_prepare_short_digits(start0, (size_t)(end0 - start0), safe_end,
                                 &aligned0) &&
        raw_prepare_short_digits(start1, (size_t)(end1 - start1), safe_end,
                                 &aligned1) &&
        raw_convert_digits8_pair(aligned0, aligned1, &value0, &value1)) {
      target0[target_index] = (int32_t)value0;
      target1[target_index] = (int32_t)value1;
    } else {
      if (!raw_decode_value(tile, targets[0].column, row, targets[0].type,
                            start0, end0, targets[0].target, target_index,
                            error, error_capacity))
        return 0;
      if (!raw_decode_value(tile, targets[1].column, row, targets[1].type,
                            start1, end1, targets[1].target, target_index,
                            error, error_capacity))
        return 0;
    }
    uint64_t dec_aligned0 = 0;
    uint64_t dec_aligned1 = 0;
    if (raw_prepare_dec2_aligned(start2, end2, safe_end, &dec_aligned0) &&
        raw_prepare_dec2_aligned(start3, end3, safe_end, &dec_aligned1) &&
        raw_convert_digits8_pair(dec_aligned0, dec_aligned1, &value0,
                                 &value1)) {
      target2[target_index] = (int64_t)value0;
      target3[target_index] = (int64_t)value1;
    } else {
      if (!raw_decode_value(tile, targets[2].column, row, targets[2].type,
                            start2, end2, targets[2].target, target_index,
                            error, error_capacity))
        return 0;
      if (!raw_decode_value(tile, targets[3].column, row, targets[3].type,
                            start3, end3, targets[3].target, target_index,
                            error, error_capacity))
        return 0;
    }
  }
  return 1;
}

/* Compact lazy decoding for an I32/I32 prefix and one DEC2 column after a
 * skipped active field (for example shipdate between suppkey and quantity). */
static RAW_HOT_OPT RAW_HOT_ALIGN int raw_decode_compact_i32_i32_skip_dec2(
    const aigen_raw_tile *tile, const uint64_t *selected, uint64_t count,
    const aigen_raw_decode_target *targets, int sparse, int strip_last,
    char *error, size_t error_capacity) {
  const char *base = tile->base;
  const char *file_end = base + tile->bytes;
  const char *safe_end = raw_safe_end(base, tile->bytes);
  int32_t *target0 = (int32_t *)targets[0].target;
  int32_t *target1 = (int32_t *)targets[1].target;
  int64_t *target2 = (int64_t *)targets[2].target;
  for (uint64_t index = 0; index < count; ++index) {
    uint64_t row = selected ? selected[index] : index;
    if (row >= tile->rows) {
      set_error(error, error_capacity, "raw source: decode row out of range");
      return 0;
    }
    if (index + 2u < count) {
      uint64_t ahead_row = selected ? selected[index + 2u] : index + 2u;
      if (ahead_row < tile->rows)
        __builtin_prefetch(base + tile->row_offsets[ahead_row], 0, 3);
    }
    uint64_t target_index = (sparse && selected) ? row : index;
    const char *row_start = base + tile->row_offsets[row];
    const char *cursor = row_start;
    uint32_t positions[4];
    uint32_t found = 0;
#if defined(__SSE2__)
    if ((size_t)(file_end - row_start) >= 32u) {
      uint32_t m0 = delimiter_mask16((const unsigned char *)row_start);
      uint32_t m1 =
          delimiter_mask16((const unsigned char *)row_start + 16u);
      uint64_t m = (uint64_t)m0 | ((uint64_t)m1 << 16);
      uint64_t after0 = m & (m - 1u);
      if (after0 != 0) {
        uint64_t after1 = after0 & (after0 - 1u);
        if (after1 != 0) {
          uint64_t after2 = after1 & (after1 - 1u);
          if (after2 != 0) {
            unsigned b0 = (unsigned)__builtin_ctzll(m);
            unsigned b1 = (unsigned)__builtin_ctzll(after0);
            unsigned b2 = (unsigned)__builtin_ctzll(after1);
            unsigned b3 = (unsigned)__builtin_ctzll(after2);
            const char *d0 = row_start + b0;
            const char *d1 = row_start + b1;
            const char *d2 = row_start + b2;
            if (*d0 != '\n' && *d1 != '\n' && *d2 != '\n') {
              positions[0] = b0;
              positions[1] = b1;
              positions[2] = b2;
              positions[3] = b3;
              found = 4u;
            }
          }
        }
      }
    }
#endif
    while (found < 4u) {
      if ((size_t)(file_end - cursor) >= 16u) {
#if defined(__SSE2__)
        uint32_t mask = delimiter_mask16((const unsigned char *)cursor);
        while (mask != 0 && found < 4u) {
          unsigned bit = (unsigned)__builtin_ctz(mask);
          mask &= mask - 1u;
          const char *delimiter = cursor + bit;
          if (*delimiter == '\n' && found < 3u) {
            set_error(error, error_capacity,
                      "raw source: compact lazy field missing");
            return 0;
          }
          positions[found++] = (uint32_t)(delimiter - row_start);
        }
        if (found >= 4u)
          break;
        cursor += 16u;
        continue;
#endif
      }
      while (cursor < file_end && found < 4u) {
        unsigned char byte = (unsigned char)*cursor;
        if (byte == '\t' || byte == '\n') {
          if (byte == '\n' && found < 3u) {
            set_error(error, error_capacity,
                      "raw source: compact lazy field missing");
            return 0;
          }
          positions[found++] = (uint32_t)(cursor - row_start);
        }
        cursor++;
      }
      if (found == 3u && strip_last && cursor == file_end)
        positions[found++] = (uint32_t)(cursor - row_start);
      if (found < 4u) {
        set_error(error, error_capacity,
                  "raw source: compact lazy field missing");
        return 0;
      }
    }
    const char *end0 = row_start + positions[0];
    const char *end1 = row_start + positions[1];
    const char *end3 = row_start + positions[3];
    const char *start0 = row_start;
    const char *start1 = end0 + 1;
    const char *start3 = row_start + positions[2] + 1;
    if (strip_last && end3 > start3 && end3[-1] == '\r')
      end3--;
    uint64_t aligned0 = 0;
    uint64_t aligned1 = 0;
    uint64_t value0 = 0;
    uint64_t value1 = 0;
    if (raw_prepare_short_digits(start0, (size_t)(end0 - start0), safe_end,
                                 &aligned0) &&
        raw_prepare_short_digits(start1, (size_t)(end1 - start1), safe_end,
                                 &aligned1) &&
        raw_convert_digits8_pair(aligned0, aligned1, &value0, &value1)) {
      target0[target_index] = (int32_t)value0;
      target1[target_index] = (int32_t)value1;
    } else {
      if (!raw_decode_value(tile, targets[0].column, row, targets[0].type,
                            start0, end0, targets[0].target, target_index,
                            error, error_capacity))
        return 0;
      if (!raw_decode_value(tile, targets[1].column, row, targets[1].type,
                            start1, end1, targets[1].target, target_index,
                            error, error_capacity))
        return 0;
    }
    uint64_t dec_value = 0;
    if (raw_parse_dec2_fast(start3, end3, safe_end, (int64_t *)&dec_value)) {
      target2[target_index] = (int64_t)dec_value;
    } else if (!raw_decode_value(tile, targets[2].column, row,
                                 targets[2].type, start3, end3,
                                 targets[2].target, target_index, error,
                                 error_capacity)) {
      return 0;
    }
  }
  return 1;
}

int aigen_raw_tile_decode_selected_multi(
    const aigen_raw_tile *tile, const uint64_t *selected, uint64_t count,
    const aigen_raw_decode_target *targets, uint32_t target_count, int sparse,
    char *error, size_t error_capacity) {
  if (!tile || !tile->data || !tile->base || !targets ||
      target_count > AIGEN_RAW_MAX_COLUMNS || target_count == 0) {
    set_error(error, error_capacity, "raw source: invalid decode arguments");
    return 0;
  }
  if (count == 0)
    return 1;
  int compact = tile->compact_lazy != 0 && tile->row_offsets != NULL &&
                tile->column_field != NULL;
  if (!compact) {
    for (uint32_t t = 0; t < target_count; ++t) {
      if (!aigen_raw_tile_decode_selected(
              tile, targets[t].column, targets[t].type, selected, count,
              targets[t].target, sparse, error, error_capacity))
        return 0;
    }
    return 1;
  }
  int field_target[AIGEN_RAW_FIELD_LIMIT];
  for (uint32_t field = 0; field < AIGEN_RAW_FIELD_LIMIT; ++field)
    field_target[field] = -1;
  int duplicate = 0;
  for (uint32_t t = 0; t < target_count; ++t) {
    if (targets[t].column >= AIGEN_RAW_MAX_COLUMNS || !targets[t].target) {
      set_error(error, error_capacity, "raw source: invalid decode arguments");
      return 0;
    }
    uint32_t field = tile->column_field[targets[t].column];
    if (field >= tile->field_count) {
      set_error(error, error_capacity, "raw source: deferred column missing");
      return 0;
    }
    if (field_target[field] >= 0)
      duplicate = 1;
    else
      field_target[field] = (int)t;
  }
  if (duplicate) {
    for (uint32_t t = 0; t < target_count; ++t) {
      if (!aigen_raw_tile_decode_selected(
              tile, targets[t].column, targets[t].type, selected, count,
              targets[t].target, sparse, error, error_capacity))
        return 0;
    }
    return 1;
  }
  uint32_t max_target_field = 0;
  for (uint32_t field = 0; field < tile->field_count; ++field)
    if (field_target[field] >= 0 && field > max_target_field)
      max_target_field = field;
  if (max_target_field == 3u && tile->field_count >= 4u &&
      targets[0].type == AIGEN_RAW_I32 &&
      targets[1].type == AIGEN_RAW_I32) {
    int strip_last = tile->field_count == 4u;
    if (target_count == 4u && field_target[0] == 0 &&
        field_target[1] == 1 && field_target[2] == 2 &&
        field_target[3] == 3 && targets[2].type == AIGEN_RAW_DEC2 &&
        targets[3].type == AIGEN_RAW_DEC2)
      return raw_decode_compact_i32_i32_dec2_dec2(
          tile, selected, count, targets, sparse, strip_last, error,
          error_capacity);
    if (target_count == 3u && field_target[0] == 0 &&
        field_target[1] == 1 && field_target[2] < 0 &&
        field_target[3] == 2 && targets[2].type == AIGEN_RAW_DEC2)
      return raw_decode_compact_i32_i32_skip_dec2(
          tile, selected, count, targets, sparse, strip_last, error,
          error_capacity);
  }
  const char *file_end = tile->base + tile->bytes;
  for (uint64_t index = 0; index < count; ++index) {
    uint64_t row = selected ? selected[index] : index;
    if (row >= tile->rows) {
      set_error(error, error_capacity, "raw source: decode row out of range");
      return 0;
    }
    if (index + 2u < count) {
      uint64_t ahead_row = selected ? selected[index + 2u] : index + 2u;
      if (ahead_row < tile->rows)
        __builtin_prefetch(tile->base + tile->row_offsets[ahead_row], 0, 3);
    }
    uint64_t target_index = (sparse && selected) ? row : index;
    const char *field_start = tile->base + tile->row_offsets[row];
    uint32_t field = 0;
    const char *cursor = field_start;
    while (field <= max_target_field) {
      if ((size_t)(file_end - cursor) >= 16u) {
#if defined(__SSE2__)
        uint32_t mask = delimiter_mask16((const unsigned char *)cursor);
        while (mask && field <= max_target_field) {
          unsigned bit = (unsigned)__builtin_ctz(mask);
          const char *delim = cursor + bit;
          int target = field_target[field];
          if (target >= 0) {
            const char *limit = delim;
            if (field + 1u == tile->field_count && limit > field_start &&
                limit[-1] == '\r')
              limit--;
            if (!raw_decode_value(tile, targets[target].column, row,
                                  targets[target].type, field_start, limit,
                                  targets[target].target, target_index, error,
                                  error_capacity))
              return 0;
          }
          field++;
          if (*delim == '\n') {
            if (field <= max_target_field) {
              set_error(error, error_capacity,
                        "raw source: compact lazy field missing");
              return 0;
            }
            break;
          }
          field_start = delim + 1;
          mask &= mask - 1u;
        }
        if (field > max_target_field)
          break;
        cursor += 16u;
        continue;
#else
#endif
      }
      /* Scalar fallback near file end or non-SSE2 hosts. */
      const char *field_end = field_start;
      while (field_end < file_end && *field_end != '\t' && *field_end != '\n')
        field_end++;
      int target = field_target[field];
      if (target >= 0) {
        const char *limit = field_end;
        if (field + 1u == tile->field_count && limit > field_start &&
            limit[-1] == '\r')
          limit--;
        if (!raw_decode_value(tile, targets[target].column, row,
                              targets[target].type, field_start, limit,
                              targets[target].target, target_index, error,
                              error_capacity))
          return 0;
      }
      field++;
      if (field > max_target_field)
        break;
      if (field_end >= file_end || *field_end != '\t') {
        set_error(error, error_capacity,
                  "raw source: compact lazy field missing");
        return 0;
      }
      field_start = field_end + 1;
      cursor = field_start;
    }
  }
  return 1;
}

aigen_raw_table *aigen_raw_tile_take_table(aigen_raw_tile_reader *reader) {
  if (!reader)
    return NULL;
  aigen_raw_table *table = reader->table;
  if (table)
    table->rows = reader->total_rows;
  reader->table = NULL;
  return table;
}

void aigen_raw_tile_close(aigen_raw_tile_reader *reader) {
  if (!reader)
    return;
  if (reader->has_provider) {
    if (reader->value_block)
      reader->provider.release(reader->provider.context, reader->value_block);
  } else {
    free(reader->value_block);
  }
  if (reader->table)
    aigen_raw_close(reader->table);
  free(reader->path);
  free(reader);
}

void aigen_raw_close(aigen_raw_table *table) {
  if (!table)
    return;
  if (table->values) {
    for (size_t column = 0; column < table->column_count; ++column) {
      if (table->column_mapped && table->column_mapped[column]) {
        size_t width = type_width(table->columns[column].type);
        (void)munmap(table->values[column],
                     (size_t)(table->capacity * width));
      } else {
        free(table->values[column]);
      }
    }
    free(table->values);
  }
  free(table->column_mapped);
  free(table->columns);
  if (table->mapped && table->base && table->bytes > 0)
    munmap((void *)table->base, raw_mapped_span(table->bytes));
  free(table->owned);
  free(table);
}

uint64_t aigen_raw_rows(const aigen_raw_table *table) {
  return table ? table->rows : 0;
}

uint64_t aigen_raw_bytes(const aigen_raw_table *table) {
  return table ? table->bytes : 0;
}

const char *aigen_raw_base(const aigen_raw_table *table) {
  return table ? table->base : NULL;
}

aigen_raw_type aigen_raw_type_of(const aigen_raw_table *table, size_t column) {
  if (!table || column >= table->column_count)
    return AIGEN_RAW_I32;
  return table->columns[column].type;
}

const void *aigen_raw_data(const aigen_raw_table *table, size_t column) {
  if (!table || column >= table->column_count)
    return NULL;
  return table->values[column];
}

const char *aigen_raw_name(const aigen_raw_table *table, size_t column) {
  if (!table || column >= table->column_count)
    return NULL;
  return table->columns[column].name;
}

static const void *typed_data(const aigen_raw_table *table, size_t column,
                              aigen_raw_type type) {
  if (!table || column >= table->column_count ||
      table->columns[column].type != type)
    return NULL;
  return table->values[column];
}

const int32_t *aigen_raw_i32(const aigen_raw_table *table, size_t column) {
  return typed_data(table, column, AIGEN_RAW_I32);
}

const int32_t *aigen_raw_date(const aigen_raw_table *table, size_t column) {
  return typed_data(table, column, AIGEN_RAW_DATE);
}

const int64_t *aigen_raw_i64(const aigen_raw_table *table, size_t column) {
  return typed_data(table, column, AIGEN_RAW_I64);
}

const int64_t *aigen_raw_dec2(const aigen_raw_table *table, size_t column) {
  return typed_data(table, column, AIGEN_RAW_DEC2);
}

const double *aigen_raw_f64(const aigen_raw_table *table, size_t column) {
  return typed_data(table, column, AIGEN_RAW_F64);
}

const aigen_raw_slice *aigen_raw_slices(const aigen_raw_table *table,
                                        size_t column) {
  return typed_data(table, column, AIGEN_RAW_STR);
}

const char *aigen_raw_text(const aigen_raw_table *table, size_t column,
                           uint64_t row, size_t *length) {
  const aigen_raw_slice *slices = aigen_raw_slices(table, column);
  if (!slices || row >= table->rows) {
    if (length)
      *length = 0;
    return NULL;
  }
  if (length)
    *length = slices[row].length;
  return table->base + slices[row].offset;
}
