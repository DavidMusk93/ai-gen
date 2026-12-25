#include "aigen_parquet_write.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------------- */
/* Compact protocol writer and growable byte buffer.                         */

typedef struct {
  unsigned char *data;
  size_t len;
  size_t cap;
} pwrite_buf;

static int wb_reserve(pwrite_buf *b, size_t extra, char *error, size_t cap) {
  if (b->len <= SIZE_MAX - extra && b->len + extra <= b->cap)
    return 1;
  size_t want = b->cap ? b->cap : 256;
  while (want < b->len + extra) {
    if (want > SIZE_MAX / 2) {
      snprintf(error, cap, "parquet write: buffer overflow");
      return 0;
    }
    want *= 2;
  }
  unsigned char *next = realloc(b->data, want);
  if (!next) {
    snprintf(error, cap, "parquet write: allocation failed");
    return 0;
  }
  b->data = next;
  b->cap = want;
  return 1;
}

static int wb_byte(pwrite_buf *b, unsigned char v, char *error, size_t cap) {
  if (!wb_reserve(b, 1, error, cap))
    return 0;
  b->data[b->len++] = v;
  return 1;
}

static int wb_bytes(pwrite_buf *b, const void *src, size_t n, char *error,
                    size_t cap) {
  if (!wb_reserve(b, n, error, cap))
    return 0;
  if (n)
    memcpy(b->data + b->len, src, n);
  b->len += n;
  return 1;
}

static int wb_varint(pwrite_buf *b, uint64_t v, char *error, size_t cap) {
  while (v >= 0x80) {
    if (!wb_byte(b, (unsigned char)((v & 0x7fu) | 0x80u), error, cap))
      return 0;
    v >>= 7;
  }
  return wb_byte(b, (unsigned char)v, error, cap);
}

static int wb_zigzag(pwrite_buf *b, int64_t v, char *error, size_t cap) {
  uint64_t raw = ((uint64_t)v << 1) ^ (uint64_t)(v >> 63);
  return wb_varint(b, raw, error, cap);
}

static int wb_field(pwrite_buf *b, int *last, int fid, unsigned type,
                    char *error, size_t cap) {
  int delta = fid - *last;
  if (delta > 0 && delta < 16) {
    *last = fid;
    return wb_byte(b, (unsigned char)(((unsigned)delta << 4) | type), error,
                   cap);
  }
  if (!wb_byte(b, (unsigned char)type, error, cap))
    return 0;
  if (!wb_zigzag(b, fid, error, cap))
    return 0;
  *last = fid;
  return 1;
}

static int wb_list_header(pwrite_buf *b, uint32_t count, unsigned type,
                          char *error, size_t cap) {
  if (count < 15)
    return wb_byte(b, (unsigned char)((count << 4) | type), error, cap);
  if (!wb_byte(b, (unsigned char)(0xf0u | type), error, cap))
    return 0;
  return wb_varint(b, count, error, cap);
}

static int wb_binary(pwrite_buf *b, const void *src, uint32_t n, char *error,
                     size_t cap) {
  if (!wb_varint(b, n, error, cap))
    return 0;
  return wb_bytes(b, src, n, error, cap);
}

static int wb_zfield(pwrite_buf *b, int *last, int fid, int64_t v, char *error,
                     size_t cap) {
  if (!wb_field(b, last, fid, 6, error, cap))
    return 0;
  return wb_zigzag(b, v, error, cap);
}

static int wb_ifield(pwrite_buf *b, int *last, int fid, int64_t v, char *error,
                     size_t cap) {
  if (!wb_field(b, last, fid, 5, error, cap))
    return 0;
  return wb_zigzag(b, v, error, cap);
}

/* ------------------------------------------------------------------------- */
/* Snappy raw block compressor with a small hash table and copy1/copy2 tags.  */

static inline __attribute__((always_inline)) unsigned char *
snappy_copy_bytes(unsigned char *dst, const unsigned char *src, size_t len,
                  const unsigned char *input_end) {
  size_t pos = 0;
  while (len - pos >= 16) {
    uint64_t first, second;
    memcpy(&first, src + pos, 8);
    memcpy(&second, src + pos + 8, 8);
    memcpy(dst + pos, &first, 8);
    memcpy(dst + pos + 8, &second, 8);
    pos += 16;
  }
  if (pos < len) {
    if (src + len + 16 <= input_end && len - pos <= 16) {
      uint64_t first, second;
      memcpy(&first, src + pos, 8);
      memcpy(&second, src + pos + 8, 8);
      memcpy(dst + pos, &first, 8);
      memcpy(dst + pos + 8, &second, 8);
    } else {
      memcpy(dst + pos, src + pos, len - pos);
    }
  }
  return dst + len;
}

static inline __attribute__((always_inline)) unsigned char *
snappy_emit_literal_raw(unsigned char *op, const unsigned char *src, size_t len,
                        const unsigned char *input_end) {
  if (!len)
    return op;
  if (len <= 60) {
    *op++ = (unsigned char)((len - 1) << 2);
  } else if (len <= 256) {
    *op++ = (unsigned char)(60u << 2);
    *op++ = (unsigned char)(len - 1);
  } else if (len <= 65536) {
    *op++ = (unsigned char)(61u << 2);
    *op++ = (unsigned char)((len - 1) & 0xffu);
    *op++ = (unsigned char)(((len - 1) >> 8) & 0xffu);
  } else {
    *op++ = (unsigned char)(63u << 2);
    uint32_t v = (uint32_t)(len - 1);
    *op++ = (unsigned char)(v & 0xffu);
    *op++ = (unsigned char)((v >> 8) & 0xffu);
    *op++ = (unsigned char)((v >> 16) & 0xffu);
    *op++ = (unsigned char)((v >> 24) & 0xffu);
  }
  return snappy_copy_bytes(op, src, len, input_end);
}

static size_t snappy_match_len(const unsigned char *a,
                               const unsigned char *b, size_t max_len) {
  size_t match = 4;
  while (match < max_len && a[match] == b[match])
    match++;
  return match;
}

static int snappy_compress_into(const unsigned char *src, size_t len,
                                uint32_t skip_start, unsigned char *out,
                                uint16_t *table, size_t *out_len, char *error,
                                size_t cap) {
  unsigned char *op = out;
  size_t v = len;
  while (v >= 0x80) {
    *op++ = (unsigned char)((v & 0x7fu) | 0x80u);
    v >>= 7;
  }
  *op++ = (unsigned char)v;
  if (!len) {
    *out_len = (size_t)(op - out);
    return 1;
  }
  uint32_t skip_reset =
      skip_start >= AIGEN_PARQUET_WRITE_SNAPPY_SKIP_DEFAULT ? skip_start
                                                            : 32u;
  const size_t block = 65535u;
  for (size_t frag = 0; frag < len; frag += block) {
    size_t frag_len = len - frag < block ? len - frag : block;
    const unsigned char *base = src + frag;
    const unsigned char *ip = base;
    const unsigned char *ient = base + frag_len;
    const unsigned char *lit = ip;
    uint32_t skip = skip_reset;
    memset(table, 0, (1u << 16) * sizeof *table);
    while (ip + 4 <= ient) {
      uint32_t current;
      memcpy(&current, ip, sizeof current);
      uint32_t hash = (current * 2654435761u) >> 16;
      uint16_t candidate_word = table[hash];
      uint16_t pos_word = (uint16_t)((ip - base) + 1);
      table[hash] = pos_word;
      if (candidate_word) {
        const unsigned char *candidate = base + (candidate_word - 1);
        uint32_t previous;
        memcpy(&previous, candidate, sizeof previous);
        if (previous == current) {
          size_t offset = (size_t)(ip - candidate);
          size_t max_len = (size_t)(ient - ip);
          if (max_len > 64)
            max_len = 64;
          size_t match = snappy_match_len(candidate, ip, max_len);
          if (ip > lit)
            op = snappy_emit_literal_raw(op, lit, (size_t)(ip - lit), src + len);
          if (offset < 2048 && match <= 11) {
            *op++ = (unsigned char)((((offset >> 8) & 7u) << 5) |
                                    (((match - 4) & 7u) << 2) | 1u);
            *op++ = (unsigned char)(offset & 0xffu);
          } else {
            *op++ = (unsigned char)((((match - 1) & 63u) << 2) | 2u);
            *op++ = (unsigned char)(offset & 0xffu);
            *op++ = (unsigned char)((offset >> 8) & 0xffu);
          }
          ip += match;
          lit = ip;
          skip = skip_reset;
          continue;
        }
      }
      ip += skip++ >> 5;
    }
    if (lit < ient)
      op = snappy_emit_literal_raw(op, lit, (size_t)(ient - lit), src + len);
  }
  (void)error;
  (void)cap;
  *out_len = (size_t)(op - out);
  return 1;
}

/* ------------------------------------------------------------------------- */
/* Column preparation and page encoding.                                     */

typedef struct {
  char name[32];
  uint32_t type;
  uint32_t codec;
  uint32_t encoding;
  uint32_t dict_values;
  int has_dict;
  uint64_t dict_offset;
  uint64_t data_offset;
  uint64_t total_compressed;
  uint64_t total_uncompressed;
} parquet_write_chunk;

static void write_physical(unsigned column, uint32_t key, unsigned char *dst) {
  if (column == 0) {
    int32_t v = (int32_t)key;
    memcpy(dst, &v, 4);
  } else {
    double v = column == 1 ? (double)key : (double)key / 100.0;
    memcpy(dst, &v, 8);
  }
}

typedef struct {
  uint32_t key;
  int32_t index;
} dict_slot;

static int dictionary_build_u16(const uint16_t *keys, uint32_t rows,
                                uint32_t *unique, uint32_t *unique_count,
                                uint32_t *indices, char *error, size_t cap) {
  int32_t *map = malloc(65536u * sizeof *map);
  if (!map) {
    snprintf(error, cap, "parquet write: dictionary map allocation failed");
    return 0;
  }
  memset(map, 0xff, 65536u * sizeof *map);
  uint32_t count = 0;
  for (uint32_t r = 0; r < rows; ++r) {
    uint32_t key = keys[r];
    int32_t index = map[key];
    if (index < 0) {
      index = (int32_t)count;
      map[key] = index;
      unique[count] = key;
      count++;
    }
    indices[r] = (uint32_t)index;
  }
  free(map);
  *unique_count = count;
  return 1;
}

static int dictionary_build_u8(const uint8_t *keys, uint32_t rows,
                               uint32_t *unique, uint32_t *unique_count,
                               uint32_t *indices, char *error, size_t cap) {
  int32_t map[256];
  for (unsigned i = 0; i < 256; ++i)
    map[i] = -1;
  uint32_t count = 0;
  for (uint32_t r = 0; r < rows; ++r) {
    uint32_t key = keys[r];
    int32_t index = map[key];
    if (index < 0) {
      index = (int32_t)count;
      map[key] = index;
      unique[count] = key;
      count++;
    }
    indices[r] = (uint32_t)index;
  }
  (void)error;
  (void)cap;
  *unique_count = count;
  return 1;
}

static int dictionary_build(const uint32_t *keys, uint32_t rows,
                            uint32_t *unique, uint32_t *unique_count,
                            uint32_t *indices, char *error, size_t cap) {
  size_t slots = 16;
  while (slots < (size_t)rows * 2) {
    if (slots > (1u << 24)) {
      snprintf(error, cap, "parquet write: dictionary too large");
      return 0;
    }
    slots *= 2;
  }
  dict_slot *table = malloc(slots * sizeof *table);
  if (!table) {
    snprintf(error, cap, "parquet write: dictionary allocation failed");
    return 0;
  }
  memset(table, 0xff, slots * sizeof *table);
  uint32_t count = 0;
  for (uint32_t r = 0; r < rows; ++r) {
    uint32_t key = keys[r];
    size_t slot = ((size_t)key * 2654435761u) & (slots - 1);
    for (;;) {
      if (table[slot].index < 0) {
        table[slot].key = key;
        table[slot].index = (int32_t)count;
        unique[count] = key;
        indices[r] = count;
        count++;
        break;
      }
      if (table[slot].key == key) {
        indices[r] = (uint32_t)table[slot].index;
        break;
      }
      slot = (slot + 1) & (slots - 1);
    }
  }
  free(table);
  *unique_count = count;
  return 1;
}

static uint32_t source_key(const void *keys, unsigned key_bytes, uint32_t row) {
  if (key_bytes == 1)
    return ((const uint8_t *)keys)[row];
  if (key_bytes == 2)
    return ((const uint16_t *)keys)[row];
  return ((const uint32_t *)keys)[row];
}

static int encode_plain_body(unsigned column, const void *keys,
                             unsigned key_bytes, uint32_t rows,
                             pwrite_buf *body,
                             const aigen_parquet_write_encoders *encoders,
                             int *jit_used, char *error, size_t cap) {
  size_t width = column == 0 ? 4 : 8;
  *jit_used = 0;
  if (!wb_reserve(body, (size_t)rows * width, error, cap))
    return 0;
  unsigned char *dst = body->data + body->len;
  if (column == 0) {
    if (key_bytes == 2 && encoders && encoders->plain_u16_i32) {
      encoders->plain_u16_i32(dst, keys, rows);
      *jit_used = 1;
    } else {
      for (uint32_t r = 0; r < rows; ++r) {
        int32_t v = (int32_t)source_key(keys, key_bytes, r);
        memcpy(dst + (size_t)r * 4, &v, 4);
      }
    }
  } else if (column == 1 && key_bytes == 4 && encoders &&
             encoders->plain_d1) {
    encoders->plain_d1(dst, keys, rows);
    *jit_used = 1;
  } else if (column == 1 && key_bytes == 1 && encoders &&
             encoders->plain_u8_d1) {
    encoders->plain_u8_d1(dst, keys, rows);
    *jit_used = 1;
  } else if ((column == 2 || column == 3) && key_bytes == 4 && encoders &&
             encoders->plain_d100) {
    encoders->plain_d100(dst, keys, rows);
    *jit_used = 1;
  } else if (column == 3 && key_bytes == 1 && encoders &&
             encoders->plain_u8_d100) {
    encoders->plain_u8_d100(dst, keys, rows);
    *jit_used = 1;
  } else if (column == 1) {
    for (uint32_t r = 0; r < rows; ++r) {
      double v = (double)source_key(keys, key_bytes, r);
      memcpy(dst + (size_t)r * 8, &v, 8);
    }
  } else {
    for (uint32_t r = 0; r < rows; ++r) {
      double v = (double)source_key(keys, key_bytes, r) / 100.0;
      memcpy(dst + (size_t)r * 8, &v, 8);
    }
  }
  body->len += (size_t)rows * width;
  return 1;
}

static int encode_dict_body(unsigned column, const uint32_t *unique,
                            uint32_t dict_count, const uint32_t *indices,
                            uint32_t rows, pwrite_buf *dict_body,
                            pwrite_buf *data_body,
                            const aigen_parquet_write_encoders *encoders,
                            int *jit_used, char *error, size_t cap) {
  size_t width = column == 0 ? 4 : 8;
  *jit_used = 0;
  for (uint32_t i = 0; i < dict_count; ++i) {
    unsigned char raw[8];
    write_physical(column, unique[i], raw);
    if (!wb_bytes(dict_body, raw, width, error, cap))
      return 0;
  }
  unsigned bit_width = 0;
  while ((1u << bit_width) < dict_count)
    bit_width++;
  if (bit_width == 0 || bit_width > 32) {
    snprintf(error, cap, "parquet write: unsupported dictionary bit width");
    return 0;
  }
  uint32_t groups = (rows + 7) / 8;
  if (!wb_byte(data_body, (unsigned char)bit_width, error, cap))
    return 0;
  if (!wb_varint(data_body, ((uint64_t)groups << 1) | 1u, error, cap))
    return 0;
  size_t packed_len = (size_t)groups * bit_width;
  size_t packed_start = data_body->len;
  if (!wb_reserve(data_body, packed_len, error, cap))
    return 0;
  data_body->len += packed_len;
  unsigned char *packed = data_body->data + packed_start;
  if (encoders && encoders->pack[bit_width]) {
    encoders->pack[bit_width](packed, indices, rows);
    *jit_used = 1;
    return 1;
  }
  memset(packed, 0, packed_len);
  for (uint32_t g = 0; g < groups; ++g) {
    unsigned char *dst = packed + (size_t)g * bit_width;
    uint64_t acc = 0;
    unsigned bits = 0;
    for (unsigned lane = 0; lane < 8; ++lane) {
      uint32_t row = g * 8 + lane;
      uint32_t value = indices[row];
      acc |= (uint64_t)value << bits;
      bits += bit_width;
      while (bits >= 8) {
        *dst++ = (unsigned char)(acc & 0xffu);
        acc >>= 8;
        bits -= 8;
      }
    }
  }
  return 1;
}

static int page_header(pwrite_buf *out, unsigned type, uint32_t uncompressed,
                       uint32_t compressed, uint32_t values, uint32_t encoding,
                       int dictionary, char *error, size_t cap) {
  int last = 0;
  if (!wb_ifield(out, &last, 1, type, error, cap) ||
      !wb_ifield(out, &last, 2, uncompressed, error, cap) ||
      !wb_ifield(out, &last, 3, compressed, error, cap))
    return 0;
  int inner = 0;
  if (dictionary) {
    if (!wb_field(out, &last, 7, 12, error, cap) ||
        !wb_ifield(out, &inner, 1, values, error, cap) ||
        !wb_ifield(out, &inner, 2, encoding, error, cap) ||
        !wb_byte(out, 0, error, cap))
      return 0;
  } else {
    if (!wb_field(out, &last, 5, 12, error, cap) ||
        !wb_ifield(out, &inner, 1, values, error, cap) ||
        !wb_ifield(out, &inner, 2, encoding, error, cap) ||
        !wb_ifield(out, &inner, 3, 3, error, cap) ||
        !wb_ifield(out, &inner, 4, 3, error, cap) ||
        !wb_byte(out, 0, error, cap))
      return 0;
  }
  return wb_byte(out, 0, error, cap);
}

typedef struct {
  pwrite_buf dict_raw;
  pwrite_buf data_raw;
  unsigned char *snappy_out;
  size_t snappy_out_cap;
  uint16_t *snappy_table;
  uint32_t *lz4_table;
  uint32_t *unique;
  uint32_t *indices;
} parquet_write_scratch;

static int lz4_compress_into(const unsigned char *src, size_t len,
                             unsigned char *out, uint32_t *table,
                             size_t *out_len, char *error, size_t cap) {
  if (len > 0x7e000000u) {
    snprintf(error, cap, "parquet write: lz4 input too large");
    return 0;
  }
  memset(table, 0, (size_t)(1u << 16) * sizeof *table);
  const unsigned char *ip = src;
  const unsigned char *anchor = src;
  const unsigned char *iend = src + len;
  unsigned char *op = out;
  if (len >= 12u) {
    const unsigned char *mflimit = iend - 12;
    const unsigned char *matchlimit = iend - 5;
    while (ip < mflimit) {
      uint32_t sequence;
      memcpy(&sequence, ip, sizeof sequence);
      uint32_t hash = (sequence * 2654435761u) >> 16;
      uint32_t reference = table[hash];
      table[hash] = (uint32_t)(ip - src) + 1u;
      if (reference == 0) {
        ip++;
        continue;
      }
      const unsigned char *match = src + (reference - 1u);
      size_t offset = (size_t)(ip - match);
      if (offset == 0 || offset > 65535u || memcmp(match, ip, 4) != 0) {
        ip++;
        continue;
      }
      size_t match_length = 4;
      while (ip + match_length < matchlimit &&
             match[match_length] == ip[match_length])
        match_length++;
      size_t literal_length = (size_t)(ip - anchor);
      unsigned char *token = op++;
      if (literal_length >= 15u) {
        *token = (unsigned char)(15u << 4);
        size_t remaining = literal_length - 15u;
        while (remaining >= 255u) {
          *op++ = 255;
          remaining -= 255u;
        }
        *op++ = (unsigned char)remaining;
      } else {
        *token = (unsigned char)(literal_length << 4);
      }
      if (literal_length) {
        memcpy(op, anchor, literal_length);
        op += literal_length;
      }
      *op++ = (unsigned char)(offset & 0xffu);
      *op++ = (unsigned char)(offset >> 8);
      size_t match_extra = match_length - 4u;
      if (match_extra >= 15u) {
        *token |= 15u;
        size_t remaining = match_extra - 15u;
        while (remaining >= 255u) {
          *op++ = 255;
          remaining -= 255u;
        }
        *op++ = (unsigned char)remaining;
      } else {
        *token |= (unsigned char)match_extra;
      }
      ip += match_length;
      anchor = ip;
      if (ip < mflimit) {
        uint32_t tail;
        memcpy(&tail, ip - 2, sizeof tail);
        uint32_t tail_hash = (tail * 2654435761u) >> 16;
        table[tail_hash] = (uint32_t)((ip - 2) - src) + 1u;
      }
    }
  }
  size_t literal_length = (size_t)(iend - anchor);
  unsigned char *token = op++;
  if (literal_length >= 15u) {
    *token = (unsigned char)(15u << 4);
    size_t remaining = literal_length - 15u;
    while (remaining >= 255u) {
      *op++ = 255;
      remaining -= 255u;
    }
    *op++ = (unsigned char)remaining;
  } else {
    *token = (unsigned char)(literal_length << 4);
  }
  if (literal_length) {
    memcpy(op, anchor, literal_length);
    op += literal_length;
  }
  *out_len = (size_t)(op - out);
  return 1;
}

static int compress_body(const unsigned char *raw, size_t raw_len,
                         uint32_t codec, uint32_t snappy_skip,
                         parquet_write_scratch *scratch,
                         const unsigned char **body, size_t *body_len,
                         char *error, size_t cap) {
  if (codec == 0) {
    *body = raw;
    *body_len = raw_len;
    return 1;
  }
  if (raw_len > SIZE_MAX - raw_len / 5 - 64) {
    snprintf(error, cap, "parquet write: compressed input too large");
    return 0;
  }
  size_t need = raw_len + raw_len / 5 + 64;
  if (need > scratch->snappy_out_cap) {
    unsigned char *grown = realloc(scratch->snappy_out, need);
    if (!grown) {
      snprintf(error, cap, "parquet write: output allocation failed");
      return 0;
    }
    scratch->snappy_out = grown;
    scratch->snappy_out_cap = need;
  }
  if (codec == 7u) {
    if (!lz4_compress_into(raw, raw_len, scratch->snappy_out,
                           scratch->lz4_table, body_len, error, cap))
      return 0;
    *body = scratch->snappy_out;
    return 1;
  }
  if (!snappy_compress_into(raw, raw_len, snappy_skip, scratch->snappy_out,
                            scratch->snappy_table, body_len, error, cap))
    return 0;
  *body = scratch->snappy_out;
  return 1;
}

static int write_full_page(FILE *file, uint64_t *pos, pwrite_buf *header,
                           const unsigned char *body, size_t body_len,
                           uint64_t *bytes_written, char *error, size_t cap) {
  if (fwrite(header->data, 1, header->len, file) != header->len ||
      fwrite(body, 1, body_len, file) != body_len) {
    snprintf(error, cap, "parquet write: short page write");
    return 0;
  }
  *pos += header->len + body_len;
  if (bytes_written)
    *bytes_written = header->len + body_len;
  return 1;
}

static int write_chunk(FILE *file, uint64_t *pos, unsigned column,
                       const void *keys, unsigned key_bytes, uint32_t rows,
                       int use_dict, uint32_t codec, uint32_t snappy_skip,
                       parquet_write_scratch *scratch,
                       const aigen_parquet_write_encoders *encoders,
                       uint32_t *jit_pack_chunks, uint32_t *jit_plain_chunks,
                       parquet_write_chunk *chunk, uint64_t *payload,
                       uint32_t *pages, char *error, size_t cap) {
  static const char *const names[4] = {"l_shipdate", "l_quantity",
                                       "l_extendedprice", "l_discount"};
  memset(chunk, 0, sizeof *chunk);
  memcpy(chunk->name, names[column], strlen(names[column]) + 1);
  chunk->type = column == 0 ? 1u : 5u;
  chunk->codec = codec;
  uint32_t *unique = scratch->unique;
  uint32_t *indices = scratch->indices;
  uint32_t unique_count = 0;
  scratch->dict_raw.len = 0;
  scratch->data_raw.len = 0;
  pwrite_buf *dict_raw = &scratch->dict_raw;
  pwrite_buf *data_raw = &scratch->data_raw;
  int ok = 0;
  if (use_dict) {
    int built;
    if (column == 0 && key_bytes == 2)
      built = dictionary_build_u16(keys, rows, unique, &unique_count, indices,
                                   error, cap);
    else if ((column == 1 || column == 3) && key_bytes == 1)
      built = dictionary_build_u8(keys, rows, unique, &unique_count, indices,
                                  error, cap);
    else
      built = dictionary_build(keys, rows, unique, &unique_count, indices,
                               error, cap);
    if (!built)
      goto done;
    memset(indices + rows, 0, 8 * sizeof *indices);
    if (unique_count < 2)
      use_dict = 0;
  }
  int jit_used = 0;
  if (use_dict) {
    if (!encode_dict_body(column, unique, unique_count, indices, rows,
                          dict_raw, data_raw, encoders, &jit_used, error,
                          cap))
      goto done;
    if (jit_used)
      (*jit_pack_chunks)++;
    chunk->encoding = 8;
    chunk->dict_values = unique_count;
    chunk->has_dict = 1;
  } else {
    if (!encode_plain_body(column, keys, key_bytes, rows, data_raw, encoders,
                           &jit_used, error, cap))
      goto done;
    if (jit_used)
      (*jit_plain_chunks)++;
    chunk->encoding = 0;
  }
  if (chunk->has_dict) {
    const unsigned char *body = NULL;
    size_t body_len = 0;
    if (!compress_body(dict_raw->data, dict_raw->len, codec, snappy_skip,
                       scratch, &body, &body_len, error, cap))
      goto done;
    pwrite_buf header = {0};
    if (!page_header(&header, 2, (uint32_t)dict_raw->len, (uint32_t)body_len,
                     unique_count, 0, 1, error, cap)) {
      free(header.data);
      goto done;
    }
    chunk->dict_offset = *pos;
    uint64_t header_len = header.len;
    uint64_t written = 0;
    int wrote = write_full_page(file, pos, &header, body, body_len, &written,
                                error, cap);
    free(header.data);
    if (!wrote)
      goto done;
    chunk->total_compressed += written;
    chunk->total_uncompressed += header_len + dict_raw->len;
    *payload += dict_raw->len;
    (*pages)++;
  }
  {
    const unsigned char *body = NULL;
    size_t body_len = 0;
    if (!compress_body(data_raw->data, data_raw->len, codec, snappy_skip,
                       scratch, &body, &body_len, error, cap))
      goto done;
    pwrite_buf header = {0};
    if (!page_header(&header, 0, (uint32_t)data_raw->len, (uint32_t)body_len,
                     rows, chunk->encoding, 0, error, cap)) {
      free(header.data);
      goto done;
    }
    chunk->data_offset = *pos;
    uint64_t header_len = header.len;
    uint64_t written = 0;
    int wrote = write_full_page(file, pos, &header, body, body_len, &written,
                                error, cap);
    free(header.data);
    if (!wrote)
      goto done;
    chunk->total_compressed += written;
    chunk->total_uncompressed += header_len + data_raw->len;
    *payload += data_raw->len;
    (*pages)++;
  }
  ok = 1;
done:
  return ok;
}

/* ------------------------------------------------------------------------- */
/* Feature probe.                                                            */

static uint32_t count_u8_unique(const uint8_t *values, uint64_t rows) {
  unsigned char seen[256] = {0};
  uint32_t count = 0;
  for (uint64_t i = 0; i < rows; ++i)
    if (!seen[values[i]]) {
      seen[values[i]] = 1;
      count++;
    }
  return count;
}

static uint32_t count_u16_unique(const uint16_t *values, uint64_t rows) {
  unsigned char *seen = calloc(65536, 1);
  if (!seen)
    return 0;
  uint32_t count = 0;
  for (uint64_t i = 0; i < rows; ++i)
    if (!seen[values[i]]) {
      seen[values[i]] = 1;
      count++;
    }
  free(seen);
  return count;
}

static uint32_t sample_u32_unique(const uint32_t *values, uint64_t rows,
                                  uint32_t *sample_rows) {
  if (!rows) {
    *sample_rows = 0;
    return 0;
  }
  uint64_t stride = rows > 65536 ? rows / 65536 : 1;
  uint32_t n = (uint32_t)((rows + stride - 1) / stride);
  if (n > 65536)
    n = 65536;
  size_t slots = 16;
  while (slots < (size_t)n * 2)
    slots *= 2;
  dict_slot *table = malloc(slots * sizeof *table);
  if (!table) {
    *sample_rows = 0;
    return 0;
  }
  memset(table, 0xff, slots * sizeof *table);
  uint32_t unique = 0;
  for (uint64_t i = 0, taken = 0; i < rows && taken < n; i += stride, ++taken) {
    uint32_t key = values[i];
    size_t slot = ((size_t)key * 2654435761u) & (slots - 1);
    for (;;) {
      if (table[slot].index < 0) {
        table[slot].key = key;
        table[slot].index = 0;
        unique++;
        break;
      }
      if (table[slot].key == key)
        break;
      slot = (slot + 1) & (slots - 1);
    }
  }
  free(table);
  *sample_rows = n;
  return unique;
}

int aigen_parquet_probe_write(const aigen_parquet_write_spec *spec,
                              aigen_parquet_write_features *out, char *error,
                              size_t cap) {
  if (!spec || !out || !spec->rows || !spec->shipdate || !spec->quantity ||
      !spec->discount || !spec->price) {
    snprintf(error, cap, "parquet write: invalid probe arguments");
    return 0;
  }
  memset(out, 0, sizeof *out);
  out->ship_unique = count_u16_unique(spec->shipdate, spec->rows);
  out->qty_unique = count_u8_unique(spec->quantity, spec->rows);
  out->disc_unique = count_u8_unique(spec->discount, spec->rows);
  out->price_sample_unique =
      sample_u32_unique(spec->price, spec->rows, &out->price_sample_rows);
  uint32_t mask = 0;
  if (out->ship_unique <= 65536 && (uint64_t)out->ship_unique * 2 <= spec->rows)
    mask |= AIGEN_PARQUET_WRITE_SHIP;
  if ((uint64_t)out->qty_unique * 2 <= spec->rows)
    mask |= AIGEN_PARQUET_WRITE_QTY;
  if ((uint64_t)out->disc_unique * 2 <= spec->rows)
    mask |= AIGEN_PARQUET_WRITE_DISC;
  if (out->price_sample_rows && out->price_sample_unique &&
      (uint64_t)out->price_sample_unique * 2 <= out->price_sample_rows)
    mask |= AIGEN_PARQUET_WRITE_PRICE;
  out->recommended_dictionary_mask = mask;
  out->recommended_snappy_mask = (~mask) & 0xfu;
  snprintf(out->reason, sizeof out->reason,
           "unique ship/qty/disc %u/%u/%u; price sample %u/%u; dict mask 0x%x; "
           "snappy mask 0x%x",
           out->ship_unique, out->qty_unique, out->disc_unique,
           out->price_sample_unique, out->price_sample_rows, mask,
           out->recommended_snappy_mask);
  return 1;
}

/* ------------------------------------------------------------------------- */
/* Footer and top-level writer.                                              */

static int append_schema_leaf(pwrite_buf *footer, const char *name,
                              uint32_t type, char *error, size_t cap) {
  int last = 0;
  if (!wb_ifield(footer, &last, 1, type, error, cap) ||
      !wb_ifield(footer, &last, 3, 0, error, cap) ||
      !wb_field(footer, &last, 4, 8, error, cap) ||
      !wb_binary(footer, name, (uint32_t)strlen(name), error, cap) ||
      !wb_byte(footer, 0, error, cap))
    return 0;
  return 1;
}

static int append_chunk_metadata(pwrite_buf *footer,
                                 const parquet_write_chunk *chunk,
                                 uint64_t values, char *error, size_t cap) {
  int cc = 0;
  if (!wb_zfield(footer, &cc, 2,
                 (int64_t)(chunk->has_dict ? chunk->dict_offset
                                           : chunk->data_offset),
                 error, cap) ||
      !wb_field(footer, &cc, 3, 12, error, cap))
    return 0;
  int md = 0;
  if (!wb_ifield(footer, &md, 1, chunk->type, error, cap))
    return 0;
  if (!wb_field(footer, &md, 2, 9, error, cap))
    return 0;
  if (chunk->has_dict) {
    if (!wb_list_header(footer, 3, 5, error, cap) ||
        !wb_zigzag(footer, 0, error, cap) ||
        !wb_zigzag(footer, 3, error, cap) ||
        !wb_zigzag(footer, 8, error, cap))
      return 0;
  } else if (!wb_list_header(footer, 1, 5, error, cap) ||
             !wb_zigzag(footer, 0, error, cap)) {
    return 0;
  }
  if (!wb_field(footer, &md, 3, 9, error, cap) ||
      !wb_list_header(footer, 1, 8, error, cap) ||
      !wb_binary(footer, chunk->name, (uint32_t)strlen(chunk->name), error,
                 cap))
    return 0;
  if (!wb_ifield(footer, &md, 4, chunk->codec, error, cap) ||
      !wb_zfield(footer, &md, 5, (int64_t)values, error, cap) ||
      !wb_zfield(footer, &md, 6, (int64_t)chunk->total_uncompressed, error,
                 cap) ||
      !wb_zfield(footer, &md, 7, (int64_t)chunk->total_compressed, error,
                 cap) ||
      !wb_zfield(footer, &md, 9, (int64_t)chunk->data_offset, error, cap))
    return 0;
  if (chunk->has_dict &&
      !wb_zfield(footer, &md, 11, (int64_t)chunk->dict_offset, error, cap))
    return 0;
  return wb_byte(footer, 0, error, cap) && wb_byte(footer, 0, error, cap);
}

int aigen_parquet_write_q6_encoders(
    const aigen_parquet_write_spec *spec,
    const aigen_parquet_write_encoders *encoders,
    aigen_parquet_write_stats *stats, char *error, size_t cap) {
  if (!spec || !spec->path || !stats || !spec->rows || !spec->shipdate ||
      !spec->quantity || !spec->discount || !spec->price ||
      (spec->codec != 0 && spec->codec != 1 && spec->codec != 7) ||
      spec->codec_policy > AIGEN_PARQUET_WRITE_CODEC_POLICY_PER_COLUMN ||
      (spec->codec_policy == AIGEN_PARQUET_WRITE_CODEC_POLICY_PER_COLUMN &&
       (spec->snappy_mask & ~0xfu))) {
    snprintf(error, cap, "parquet write: invalid write arguments");
    return 0;
  }
  uint32_t row_group_rows =
      spec->row_group_rows ? spec->row_group_rows : 131072u;
  if (row_group_rows > (1u << 20)) {
    snprintf(error, cap, "parquet write: row group too large");
    return 0;
  }
  uint32_t group_count =
      (uint32_t)((spec->rows + row_group_rows - 1) / row_group_rows);
  if (group_count > 1024) {
    snprintf(error, cap, "parquet write: too many row groups");
    return 0;
  }
  parquet_write_chunk *chunks =
      calloc((size_t)group_count * 4, sizeof *chunks);
  uint32_t *group_rows = calloc(group_count, sizeof *group_rows);
  if (!chunks || !group_rows) {
    snprintf(error, cap, "parquet write: allocation failed");
    free(chunks);
    free(group_rows);
    return 0;
  }
  FILE *file = fopen(spec->path, "wb");
  if (!file) {
    snprintf(error, cap, "parquet write: cannot open output");
    free(chunks);
    free(group_rows);
    return 0;
  }
  if (setvbuf(file, NULL, _IONBF, 0) != 0) {
    snprintf(error, cap, "parquet write: unbuffered stream setup failed");
    goto done;
  }
  parquet_write_scratch scratch = {0};
  scratch.unique = malloc((size_t)row_group_rows * sizeof *scratch.unique);
  scratch.indices =
      malloc(((size_t)row_group_rows + 8) * sizeof *scratch.indices);
  scratch.snappy_table = malloc((1u << 16) * sizeof *scratch.snappy_table);
  scratch.lz4_table = malloc((1u << 16) * sizeof *scratch.lz4_table);
  if (!scratch.unique || !scratch.indices || !scratch.snappy_table ||
      !scratch.lz4_table) {
    snprintf(error, cap, "parquet write: scratch allocation failed");
    goto done;
  }
  int ok = 0;
  uint64_t pos = 4, payload = 0;
  uint32_t pages = 0, dictionary_chunks = 0;
  uint32_t jit_pack_chunks = 0, jit_plain_chunks = 0;
  if (fwrite("PAR1", 1, 4, file) != 4) {
    snprintf(error, cap, "parquet write: short header write");
    goto done;
  }
  for (uint32_t g = 0; g < group_count; ++g) {
    uint64_t start = (uint64_t)g * row_group_rows;
    uint64_t remaining = spec->rows - start;
    uint32_t rows =
        remaining < row_group_rows ? (uint32_t)remaining : row_group_rows;
    group_rows[g] = rows;
    for (unsigned column = 0; column < 4; ++column) {
      const void *column_keys;
      unsigned key_bytes;
      if (column == 0) {
        column_keys = spec->shipdate + start;
        key_bytes = 2;
      } else if (column == 1) {
        column_keys = spec->quantity + start;
        key_bytes = 1;
      } else if (column == 2) {
        column_keys = spec->price + start;
        key_bytes = 4;
      } else {
        column_keys = spec->discount + start;
        key_bytes = 1;
      }
      parquet_write_chunk *chunk = &chunks[(size_t)g * 4 + column];
      int use_dict = (spec->dictionary_mask & (1u << column)) != 0;
      uint32_t column_codec = spec->codec;
      if (spec->codec_policy == AIGEN_PARQUET_WRITE_CODEC_POLICY_PER_COLUMN)
        column_codec = (spec->snappy_mask & (1u << column)) ? spec->codec : 0u;
      uint32_t snappy_skip =
          spec->snappy_skip >= AIGEN_PARQUET_WRITE_SNAPPY_SKIP_DEFAULT
              ? spec->snappy_skip
              : AIGEN_PARQUET_WRITE_SNAPPY_SKIP_DEFAULT;
      if (!write_chunk(file, &pos, column, column_keys, key_bytes, rows,
                       use_dict, column_codec, snappy_skip, &scratch, encoders,
                       &jit_pack_chunks, &jit_plain_chunks, chunk, &payload,
                       &pages, error, cap))
        goto done;
      if (chunk->has_dict)
        dictionary_chunks++;
    }
  }
  pwrite_buf footer = {0};
  int fl = 0;
  if (!wb_ifield(&footer, &fl, 1, 1, error, cap) ||
      !wb_field(&footer, &fl, 2, 9, error, cap) ||
      !wb_list_header(&footer, 5, 12, error, cap))
    goto footer_fail;
  {
    int el = 0;
    if (!wb_field(&footer, &el, 4, 8, error, cap) ||
        !wb_binary(&footer, "ai_gen_schema", 13, error, cap) ||
        !wb_ifield(&footer, &el, 5, 4, error, cap) ||
        !wb_byte(&footer, 0, error, cap) ||
        !append_schema_leaf(&footer, "l_shipdate", 1, error, cap) ||
        !append_schema_leaf(&footer, "l_quantity", 5, error, cap) ||
        !append_schema_leaf(&footer, "l_extendedprice", 5, error, cap) ||
        !append_schema_leaf(&footer, "l_discount", 5, error, cap))
      goto footer_fail;
  }
  if (!wb_zfield(&footer, &fl, 3, (int64_t)spec->rows, error, cap) ||
      !wb_field(&footer, &fl, 4, 9, error, cap) ||
      !wb_list_header(&footer, group_count, 12, error, cap))
    goto footer_fail;
  for (uint32_t g = 0; g < group_count; ++g) {
    int rg = 0;
    uint64_t total_uncompressed = 0;
    if (!wb_field(&footer, &rg, 1, 9, error, cap) ||
        !wb_list_header(&footer, 4, 12, error, cap))
      goto footer_fail;
    for (unsigned column = 0; column < 4; ++column) {
      const parquet_write_chunk *chunk = &chunks[(size_t)g * 4 + column];
      total_uncompressed += chunk->total_uncompressed;
      if (!append_chunk_metadata(&footer, chunk, group_rows[g], error, cap))
        goto footer_fail;
    }
    if (!wb_zfield(&footer, &rg, 2, (int64_t)total_uncompressed, error, cap) ||
        !wb_zfield(&footer, &rg, 3, (int64_t)group_rows[g], error, cap) ||
        !wb_byte(&footer, 0, error, cap))
      goto footer_fail;
  }
  if (!wb_byte(&footer, 0, error, cap) ||
      fwrite(footer.data, 1, footer.len, file) != footer.len) {
    snprintf(error, cap, "parquet write: short footer write");
    goto footer_fail;
  }
  pos += footer.len;
  {
    uint32_t flen = (uint32_t)footer.len;
    unsigned char tail[8] = {(unsigned char)flen, (unsigned char)(flen >> 8),
                             (unsigned char)(flen >> 16),
                             (unsigned char)(flen >> 24), 'P', 'A', 'R', '1'};
    if (fwrite(tail, 1, sizeof tail, file) != sizeof tail) {
      snprintf(error, cap, "parquet write: short tail write");
      goto footer_fail;
    }
    pos += sizeof tail;
  }
  free(footer.data);
  if (fclose(file)) {
    file = NULL;
    snprintf(error, cap, "parquet write: close failed");
    goto done_no_close;
  }
  file = NULL;
  ok = 1;
  stats->bytes = pos;
  stats->payload_bytes = payload;
  stats->row_groups = group_count;
  stats->dictionary_chunks = dictionary_chunks;
  stats->pages = pages;
  stats->codec = spec->codec;
  stats->codec_policy = spec->codec_policy;
  stats->snappy_mask = spec->snappy_mask;
  stats->snappy_skip =
      spec->snappy_skip >= AIGEN_PARQUET_WRITE_SNAPPY_SKIP_DEFAULT
          ? spec->snappy_skip
          : AIGEN_PARQUET_WRITE_SNAPPY_SKIP_DEFAULT;
  stats->jit_pack_chunks = jit_pack_chunks;
  stats->jit_plain_chunks = jit_plain_chunks;
  goto done_no_close;
footer_fail:
  free(footer.data);
done:
  if (file && fclose(file))
    ok = 0;
done_no_close:
  free(scratch.dict_raw.data);
  free(scratch.data_raw.data);
  free(scratch.snappy_out);
  free(scratch.snappy_table);
  free(scratch.lz4_table);
  free(scratch.unique);
  free(scratch.indices);
  free(chunks);
  free(group_rows);
  return ok;
}

int aigen_parquet_write_q6(const aigen_parquet_write_spec *spec,
                           aigen_parquet_write_stats *stats, char *error,
                           size_t cap) {
  return aigen_parquet_write_q6_encoders(spec, NULL, stats, error, cap);
}
