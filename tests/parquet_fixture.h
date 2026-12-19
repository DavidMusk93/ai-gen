#ifndef PARQUET_FIXTURE_H
#define PARQUET_FIXTURE_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PCHECK(x)                                                              \
  do {                                                                         \
    if (!(x)) {                                                                \
      fprintf(stderr, "parquet fixture failed line %d: %s\n", __LINE__, #x);   \
      exit(1);                                                                 \
    }                                                                          \
  } while (0)

typedef struct {
  unsigned char *data;
  size_t len;
  size_t cap;
} fixture_buf;

static void fb_reserve(fixture_buf *b, size_t extra) {
  if (b->len + extra <= b->cap)
    return;
  size_t cap = b->cap ? b->cap : 256;
  while (cap < b->len + extra)
    cap *= 2;
  b->data = realloc(b->data, cap);
  PCHECK(b->data);
  b->cap = cap;
}

static void fb_byte(fixture_buf *b, unsigned char v) {
  fb_reserve(b, 1);
  b->data[b->len++] = v;
}

static void fb_bytes(fixture_buf *b, const void *src, size_t n) {
  fb_reserve(b, n);
  memcpy(b->data + b->len, src, n);
  b->len += n;
}

static void fb_varint(fixture_buf *b, uint64_t v) {
  while (v >= 0x80) {
    fb_byte(b, (unsigned char)((v & 0x7fu) | 0x80u));
    v >>= 7;
  }
  fb_byte(b, (unsigned char)v);
}

static void fb_zigzag(fixture_buf *b, int64_t v) {
  uint64_t raw = ((uint64_t)v << 1) ^ (uint64_t)(v >> 63);
  fb_varint(b, raw);
}

static void fb_field(fixture_buf *b, int *last, int fid, unsigned type) {
  int delta = fid - *last;
  if (delta > 0 && delta < 16) {
    fb_byte(b, (unsigned char)(((unsigned)delta << 4) | type));
  } else {
    fb_byte(b, (unsigned char)type);
    fb_zigzag(b, fid);
  }
  *last = fid;
}

static void fb_list_header(fixture_buf *b, uint32_t count, unsigned type) {
  if (count < 15) {
    fb_byte(b, (unsigned char)((count << 4) | type));
  } else {
    fb_byte(b, (unsigned char)(0xf0u | type));
    fb_varint(b, count);
  }
}

static void fb_binary(fixture_buf *b, const void *src, uint32_t n) {
  fb_varint(b, n);
  fb_bytes(b, src, n);
}

static void fb_end(fixture_buf *b) { fb_byte(b, 0); }

static void fixture_snappy_store(fixture_buf *out, const unsigned char *src,
                                 size_t len) {
  fb_varint(out, len);
  size_t pos = 0;
  while (pos < len) {
    size_t chunk = len - pos;
    if (chunk > 60)
      chunk = 60;
    fb_byte(out, (unsigned char)((chunk - 1) << 2));
    fb_bytes(out, src + pos, chunk);
    pos += chunk;
  }
}

typedef struct {
  uint32_t rows;
  uint32_t codec;
  int dict_ship;
  int dict_qty;
  int dict_price;
  int dict_disc;
  const int32_t *ship;
  const double *qty;
  const double *price;
  const double *disc;
} fixture_spec;

typedef struct {
  uint32_t type;
  uint32_t encoding;
  uint32_t dict_values;
  uint32_t data_offset;
  uint32_t dict_offset;
  int has_dict;
  uint64_t total_compressed;
  uint64_t total_uncompressed;
} fixture_chunk;

static void fixture_page_header(fixture_buf *out, unsigned type,
                                uint32_t uncompressed, uint32_t compressed,
                                uint32_t values, uint32_t encoding,
                                int dictionary) {
  int last = 0;
  fb_field(out, &last, 1, 5);
  fb_zigzag(out, type);
  fb_field(out, &last, 2, 5);
  fb_zigzag(out, uncompressed);
  fb_field(out, &last, 3, 5);
  fb_zigzag(out, compressed);
  int inner = 0;
  if (dictionary) {
    fb_field(out, &last, 7, 12);
    fb_field(out, &inner, 1, 5);
    fb_zigzag(out, values);
    fb_field(out, &inner, 2, 5);
    fb_zigzag(out, encoding);
    fb_end(out);
  } else {
    fb_field(out, &last, 5, 12);
    fb_field(out, &inner, 1, 5);
    fb_zigzag(out, values);
    fb_field(out, &inner, 2, 5);
    fb_zigzag(out, encoding);
    fb_field(out, &inner, 3, 5);
    fb_zigzag(out, 3);
    fb_field(out, &inner, 4, 5);
    fb_zigzag(out, 3);
    fb_end(out);
  }
  fb_end(out);
}

static void fixture_compress(const fixture_spec *spec,
                             const unsigned char *raw, size_t raw_len,
                             fixture_buf *out) {
  if (spec->codec == 1) {
    fixture_snappy_store(out, raw, raw_len);
  } else {
    fb_bytes(out, raw, raw_len);
  }
}

static int fixture_write_chunk(const fixture_spec *spec, fixture_buf *file,
                               unsigned ci, const void *values,
                               fixture_chunk *chunk) {
  memset(chunk, 0, sizeof *chunk);
  chunk->type = ci == 0 ? 1u : 5u;
  size_t elem = ci == 0 ? 4 : 8;
  uint32_t rows = spec->rows;
  int dict = ci == 0 ? spec->dict_ship
                     : (ci == 1 ? spec->dict_qty
                                : (ci == 2 ? spec->dict_price : spec->dict_disc));
  uint32_t *indices = NULL;
  uint32_t dict_n = 0;
  fixture_buf dict_raw = {0};
  if (dict) {
    indices = malloc(rows * sizeof *indices);
    PCHECK(indices);
    for (uint32_t r = 0; r < rows; ++r) {
      const unsigned char *value = (const unsigned char *)values + r * elem;
      uint32_t found = dict_n;
      for (uint32_t d = 0; d < dict_n; ++d)
        if (!memcmp(dict_raw.data + (size_t)d * elem, value, elem)) {
          found = d;
          break;
        }
      if (found == dict_n) {
        fb_bytes(&dict_raw, value, elem);
        dict_n++;
      }
      indices[r] = found;
    }
    fixture_buf header = {0};
    fixture_buf body = {0};
    fixture_compress(spec, dict_raw.data, dict_raw.len, &body);
    fixture_page_header(&header, 2, (uint32_t)dict_raw.len,
                        (uint32_t)body.len, dict_n, 0, 1);
    chunk->dict_offset = (uint32_t)file->len;
    chunk->has_dict = 1;
    chunk->dict_values = dict_n;
    fb_bytes(file, header.data, header.len);
    fb_bytes(file, body.data, body.len);
    chunk->total_compressed += header.len + body.len;
    chunk->total_uncompressed += dict_raw.len;
    free(header.data);
    free(body.data);
  }
  fixture_buf raw = {0};
  fixture_buf body = {0};
  uint32_t encoding = 0;
  if (dict) {
    unsigned bit_width = 0;
    while ((1u << bit_width) < dict_n)
      bit_width++;
    fb_byte(&raw, (unsigned char)bit_width);
    uint32_t groups = (rows + 7) / 8;
    fb_varint(&raw, ((uint64_t)groups << 1) | 1u);
    unsigned char *packed =
        calloc(groups ? (size_t)groups * (bit_width ? bit_width : 1) : 1, 1);
    PCHECK(packed);
    for (uint32_t g = 0; g < groups; ++g)
      for (unsigned lane = 0; lane < 8; ++lane) {
        uint32_t r = g * 8 + lane;
        uint32_t value = r < rows ? indices[r] : 0;
        uint64_t bit_base = ((uint64_t)g * 8 + lane) * bit_width;
        for (unsigned bit = 0; bit < bit_width; ++bit)
          if ((value >> bit) & 1u)
            packed[(bit_base + bit) / 8] |= (unsigned char)(1u << ((bit_base + bit) % 8));
      }
    fb_bytes(&raw, packed, (size_t)groups * bit_width);
    free(packed);
    encoding = 2;
  } else {
    fb_bytes(&raw, values, (size_t)rows * elem);
    encoding = 0;
  }
  fixture_compress(spec, raw.data, raw.len, &body);
  fixture_buf header = {0};
  fixture_page_header(&header, 0, (uint32_t)raw.len, (uint32_t)body.len, rows,
                      encoding, 0);
  chunk->encoding = encoding;
  chunk->data_offset = (uint32_t)file->len;
  chunk->total_compressed += header.len + body.len;
  chunk->total_uncompressed += raw.len;
  fb_bytes(file, header.data, header.len);
  fb_bytes(file, body.data, body.len);
  free(header.data);
  free(body.data);
  free(raw.data);
  free(dict_raw.data);
  free(indices);
  return 1;
}

static void fixture_write_parquet(const char *path, const fixture_spec *spec) {
  static const char *const names[4] = {"l_shipdate", "l_quantity",
                                       "l_extendedprice", "l_discount"};
  fixture_buf file = {0};
  fb_bytes(&file, "PAR1", 4);
  fixture_chunk chunks[4];
  const void *cols[4] = {spec->ship, spec->qty, spec->price, spec->disc};
  for (unsigned ci = 0; ci < 4; ++ci)
    fixture_write_chunk(spec, &file, ci, cols[ci], &chunks[ci]);
  fixture_buf footer = {0};
  int last = 0;
  fb_field(&footer, &last, 1, 5);
  fb_zigzag(&footer, 1);
  fb_field(&footer, &last, 2, 9);
  fb_list_header(&footer, 5, 12);
  int el = 0;
  fb_field(&footer, &el, 4, 8);
  fb_binary(&footer, "duckdb_schema", 13);
  fb_field(&footer, &el, 5, 5);
  fb_zigzag(&footer, 4);
  fb_end(&footer);
  for (unsigned ci = 0; ci < 4; ++ci) {
    el = 0;
    fb_field(&footer, &el, 1, 5);
    fb_zigzag(&footer, chunks[ci].type);
    fb_field(&footer, &el, 3, 5);
    fb_zigzag(&footer, 0);
    fb_field(&footer, &el, 4, 8);
    fb_binary(&footer, names[ci], (uint32_t)strlen(names[ci]));
    fb_end(&footer);
  }
  fb_field(&footer, &last, 3, 6);
  fb_zigzag(&footer, spec->rows);
  fb_field(&footer, &last, 4, 9);
  fb_list_header(&footer, 1, 12);
  int rg = 0;
  fb_field(&footer, &rg, 1, 9);
  fb_list_header(&footer, 4, 12);
  uint64_t total_compressed = 0;
  for (unsigned ci = 0; ci < 4; ++ci) {
    total_compressed += chunks[ci].total_compressed;
    int cc = 0;
    fb_field(&footer, &cc, 3, 12);
    int md = 0;
    fb_field(&footer, &md, 1, 5);
    fb_zigzag(&footer, chunks[ci].type);
    fb_field(&footer, &md, 2, 9);
    fb_list_header(&footer, chunks[ci].encoding == 2 ? 2 : 1, 5);
    fb_zigzag(&footer, 0);
    if (chunks[ci].encoding == 2)
      fb_zigzag(&footer, 2);
    fb_field(&footer, &md, 3, 9);
    fb_list_header(&footer, 1, 8);
    fb_binary(&footer, names[ci], (uint32_t)strlen(names[ci]));
    fb_field(&footer, &md, 4, 5);
    fb_zigzag(&footer, spec->codec);
    fb_field(&footer, &md, 5, 6);
    fb_zigzag(&footer, spec->rows);
    fb_field(&footer, &md, 6, 6);
    fb_zigzag(&footer, (int64_t)chunks[ci].total_uncompressed);
    fb_field(&footer, &md, 7, 6);
    fb_zigzag(&footer, (int64_t)chunks[ci].total_compressed);
    fb_field(&footer, &md, 9, 6);
    fb_zigzag(&footer, chunks[ci].data_offset);
    if (chunks[ci].has_dict) {
      fb_field(&footer, &md, 11, 6);
      fb_zigzag(&footer, chunks[ci].dict_offset);
    }
    fb_end(&footer);
    fb_end(&footer);
  }
  fb_field(&footer, &rg, 2, 6);
  fb_zigzag(&footer, (int64_t)total_compressed);
  fb_field(&footer, &rg, 3, 6);
  fb_zigzag(&footer, spec->rows);
  fb_end(&footer);
  fb_end(&footer);
  fb_bytes(&file, footer.data, footer.len);
  uint32_t flen = (uint32_t)footer.len;
  unsigned char le[4] = {(unsigned char)flen, (unsigned char)(flen >> 8),
                         (unsigned char)(flen >> 16),
                         (unsigned char)(flen >> 24)};
  fb_bytes(&file, le, 4);
  fb_bytes(&file, "PAR1", 4);
  FILE *f = fopen(path, "wb");
  PCHECK(f);
  PCHECK(fwrite(file.data, 1, file.len, f) == file.len);
  PCHECK(!fclose(f));
  free(footer.data);
  free(file.data);
}

#endif
