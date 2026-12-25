#include "aigen_parquet.h"
#include "aigen_parquet_plan.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------------- */
/* Thrift compact protocol reader over a bounded byte range.                 */

typedef struct {
  const unsigned char *p;
  const unsigned char *end;
  unsigned depth;
  int failed;
} parquet_cursor;

static int pc_fail(parquet_cursor *c) {
  c->failed = 1;
  return 0;
}

static int pc_byte(parquet_cursor *c, unsigned char *out) {
  if (c->p >= c->end)
    return pc_fail(c);
  *out = *c->p++;
  return 1;
}

static int pc_varint(parquet_cursor *c, uint64_t *out) {
  uint64_t value = 0;
  unsigned shift = 0;
  for (unsigned i = 0; i < 10; ++i) {
    unsigned char b;
    if (!pc_byte(c, &b))
      return 0;
    if (shift >= 64)
      return pc_fail(c);
    value |= (uint64_t)(b & 0x7fu) << shift;
    if (!(b & 0x80u)) {
      *out = value;
      return 1;
    }
    shift += 7;
  }
  return pc_fail(c);
}

static int pc_zigzag(parquet_cursor *c, int64_t *out) {
  uint64_t raw;
  if (!pc_varint(c, &raw))
    return 0;
  *out = (int64_t)(raw >> 1) ^ -(int64_t)(raw & 1u);
  return 1;
}

static int pc_int32(parquet_cursor *c, int32_t *out) {
  int64_t value;
  if (!pc_zigzag(c, &value))
    return 0;
  if (value < INT32_MIN || value > INT32_MAX)
    return pc_fail(c);
  *out = (int32_t)value;
  return 1;
}

static int pc_binary(parquet_cursor *c, const unsigned char **ptr,
                     uint32_t *len) {
  uint64_t n;
  if (!pc_varint(c, &n))
    return 0;
  if (n > (uint64_t)(c->end - c->p))
    return pc_fail(c);
  *ptr = c->p;
  *len = (uint32_t)n;
  c->p += n;
  return 1;
}

static int pc_list_header(parquet_cursor *c, uint32_t *count,
                          unsigned *element_type) {
  unsigned char b;
  if (!pc_byte(c, &b))
    return 0;
  uint32_t n = b >> 4;
  if (n == 15) {
    uint64_t v;
    if (!pc_varint(c, &v) || v > (1u << 20))
      return pc_fail(c);
    n = (uint32_t)v;
  }
  unsigned type = b & 0xfu;
  if (type == 0 || type > 12)
    return pc_fail(c);
  *count = n;
  *element_type = type;
  return 1;
}

static int pc_skip(parquet_cursor *c, unsigned type);

static int pc_skip_struct(parquet_cursor *c) {
  if (c->depth >= 32)
    return pc_fail(c);
  c->depth++;
  int64_t last = 0;
  for (;;) {
    unsigned char b;
    if (!pc_byte(c, &b))
      return 0;
    if (b == 0) {
      c->depth--;
      return 1;
    }
    unsigned delta = b >> 4;
    unsigned ftype = b & 0xfu;
    if (ftype == 0 || ftype > 12)
      return pc_fail(c);
    int64_t fid;
    if (delta == 0) {
      if (!pc_zigzag(c, &fid))
        return 0;
    } else {
      fid = last + delta;
    }
    if (fid <= 0 || fid > INT32_MAX)
      return pc_fail(c);
    last = fid;
    if (!pc_skip(c, ftype))
      return 0;
  }
}

static int pc_skip(parquet_cursor *c, unsigned type) {
  switch (type) {
  case 1:
  case 2:
    return 1;
  case 3: {
    unsigned char ignored;
    return pc_byte(c, &ignored);
  }
  case 4:
  case 5:
  case 6: {
    uint64_t ignored;
    return pc_varint(c, &ignored);
  }
  case 7:
    if ((size_t)(c->end - c->p) < 8)
      return pc_fail(c);
    c->p += 8;
    return 1;
  case 8: {
    const unsigned char *ignored;
    uint32_t len;
    return pc_binary(c, &ignored, &len);
  }
  case 9:
  case 10: {
    uint32_t count;
    unsigned etype;
    if (!pc_list_header(c, &count, &etype))
      return 0;
    for (uint32_t i = 0; i < count; ++i)
      if (!pc_skip(c, etype))
        return 0;
    return 1;
  }
  case 11: {
    uint64_t count;
    if (!pc_varint(c, &count) || count > (1u << 20))
      return pc_fail(c);
    if (!count)
      return 1;
    unsigned char kv;
    if (!pc_byte(c, &kv))
      return 0;
    unsigned kt = kv >> 4;
    unsigned vt = kv & 0xfu;
    if (kt == 0 || kt > 12 || vt == 0 || vt > 12)
      return pc_fail(c);
    for (uint64_t i = 0; i < count; ++i)
      if (!pc_skip(c, kt) || !pc_skip(c, vt))
        return 0;
    return 1;
  }
  case 12:
    return pc_skip_struct(c);
  default:
    return pc_fail(c);
  }
}

static int pc_field(parquet_cursor *c, int64_t *last, int *fid,
                    unsigned *type) {
  unsigned char b;
  if (!pc_byte(c, &b))
    return 0;
  if (b == 0)
    return 2;
  unsigned delta = b >> 4;
  *type = b & 0xfu;
  if (*type == 0 || *type > 12)
    return pc_fail(c);
  int64_t value;
  if (delta == 0) {
    if (!pc_zigzag(c, &value))
      return 0;
  } else {
    value = *last + (int64_t)delta;
  }
  if (value <= 0 || value > INT32_MAX)
    return pc_fail(c);
  *last = value;
  *fid = (int)value;
  return 1;
}

static int pc_copy_name(parquet_cursor *c, char name[AIGEN_PARQUET_COLUMN_NAME],
                        uint32_t *len_out) {
  const unsigned char *raw;
  uint32_t len;
  if (!pc_binary(c, &raw, &len))
    return 0;
  if (!len || len >= AIGEN_PARQUET_COLUMN_NAME)
    return pc_fail(c);
  for (uint32_t i = 0; i < len; ++i)
    if (!raw[i])
      return pc_fail(c);
  memcpy(name, raw, len);
  name[len] = '\0';
  if (len_out)
    *len_out = len;
  return 1;
}

/* ------------------------------------------------------------------------- */
/* Metadata model and footer parser.                                         */

typedef struct {
  uint32_t type;
  uint32_t codec;
  uint32_t encoding;
  uint32_t dict_present;
  uint32_t dict_values;
  uint32_t data_values;
  uint32_t dict_pages;
  uint32_t data_pages;
  uint32_t dict_encoding;
  uint64_t num_values;
  uint64_t compressed_bytes;
  uint64_t uncompressed_bytes;
  const unsigned char *dict_body;
  uint32_t dict_body_len;
  uint32_t dict_uncompressed;
  const unsigned char *data_body;
  uint32_t data_body_len;
  uint32_t data_uncompressed;
  uint64_t data_offset;
  uint64_t dict_offset;
  int has_dict_offset;
} parquet_chunk;

typedef struct {
  uint64_t rows;
  parquet_chunk chunk[AIGEN_PARQUET_MAX_COLUMNS];
} parquet_row_group;

struct aigen_parquet {
  unsigned char *file;
  size_t size;
  uint64_t rows;
  uint32_t row_groups;
  uint32_t columns;
  char root_name[AIGEN_PARQUET_COLUMN_NAME];
  char column_name[AIGEN_PARQUET_MAX_COLUMNS][AIGEN_PARQUET_COLUMN_NAME];
  uint32_t column_type[AIGEN_PARQUET_MAX_COLUMNS];
  parquet_row_group *rg;
};

typedef struct {
  char name[AIGEN_PARQUET_COLUMN_NAME];
  uint32_t type;
  int has_type;
  uint32_t repetition;
  int has_repetition;
  uint32_t children;
  int has_children;
} schema_element;

static int parse_schema_element(parquet_cursor *c, schema_element *out) {
  memset(out, 0, sizeof *out);
  int64_t last = 0;
  for (;;) {
    int fid;
    unsigned type;
    int rc = pc_field(c, &last, &fid, &type);
    if (rc == 0)
      return 0;
    if (rc == 2)
      return 1;
    if (fid == 1) {
      int32_t v;
      if (!pc_int32(c, &v) || v < 0 || v > 7)
        return pc_fail(c);
      out->type = (uint32_t)v;
      out->has_type = 1;
    } else if (fid == 3) {
      int32_t v;
      if (!pc_int32(c, &v) || v < 0 || v > 2)
        return pc_fail(c);
      out->repetition = (uint32_t)v;
      out->has_repetition = 1;
    } else if (fid == 4) {
      if (!pc_copy_name(c, out->name, NULL))
        return 0;
    } else if (fid == 5) {
      int32_t v;
      if (!pc_int32(c, &v) || v < 0)
        return pc_fail(c);
      out->children = (uint32_t)v;
      out->has_children = 1;
    } else if (!pc_skip(c, type)) {
      return 0;
    }
  }
}

typedef struct {
  uint32_t type;
  int has_type;
  uint32_t codec;
  int has_codec;
  uint32_t encoding;
  uint32_t dict_encoding;
  int has_dict;
  uint32_t dict_values;
  uint64_t num_values;
  int has_num_values;
  uint64_t total_uncompressed;
  uint64_t total_compressed;
  uint64_t data_offset;
  int has_data_offset;
  uint64_t dict_offset;
  int has_dict_offset;
  char path[AIGEN_PARQUET_COLUMN_NAME];
} column_meta;

static int parse_column_meta(parquet_cursor *c, column_meta *out) {
  memset(out, 0, sizeof *out);
  int64_t last = 0;
  for (;;) {
    int fid;
    unsigned type;
    int rc = pc_field(c, &last, &fid, &type);
    if (rc == 0)
      return 0;
    if (rc == 2)
      return 1;
    if (fid == 1) {
      int32_t v;
      if (!pc_int32(c, &v) || v < 0 || v > 7)
        return pc_fail(c);
      out->type = (uint32_t)v;
      out->has_type = 1;
    } else if (fid == 2) {
      uint32_t n;
      unsigned etype;
      if (!pc_list_header(c, &n, &etype) ||
          (etype != 4 && etype != 5 && etype != 6))
        return pc_fail(c);
      for (uint32_t i = 0; i < n; ++i) {
        uint64_t ignored;
        if (!pc_varint(c, &ignored))
          return 0;
      }
    } else if (fid == 3) {
      uint32_t n;
      unsigned etype;
      if (!pc_list_header(c, &n, &etype) || etype != 8 || !n || n > 2)
        return pc_fail(c);
      for (uint32_t i = 0; i < n; ++i)
        if (!pc_copy_name(c, out->path, NULL))
          return 0;
    } else if (fid == 4) {
      int32_t v;
      if (!pc_int32(c, &v) || v < 0 || v > 7)
        return pc_fail(c);
      out->codec = (uint32_t)v;
      out->has_codec = 1;
    } else if (fid == 5) {
      int64_t v;
      if (!pc_zigzag(c, &v) || v < 0)
        return pc_fail(c);
      out->num_values = (uint64_t)v;
      out->has_num_values = 1;
    } else if (fid == 6) {
      int64_t v;
      if (!pc_zigzag(c, &v) || v < 0)
        return pc_fail(c);
      out->total_uncompressed = (uint64_t)v;
    } else if (fid == 7) {
      int64_t v;
      if (!pc_zigzag(c, &v) || v < 0)
        return pc_fail(c);
      out->total_compressed = (uint64_t)v;
    } else if (fid == 9) {
      int64_t v;
      if (!pc_zigzag(c, &v) || v < 0)
        return pc_fail(c);
      out->data_offset = (uint64_t)v;
      out->has_data_offset = 1;
    } else if (fid == 11) {
      int64_t v;
      if (!pc_zigzag(c, &v) || v < 0)
        return pc_fail(c);
      out->dict_offset = (uint64_t)v;
      out->has_dict_offset = 1;
    } else if (!pc_skip(c, type)) {
      return 0;
    }
  }
}

static int parse_column_chunk(parquet_cursor *c, column_meta *out,
                              int *external) {
  memset(out, 0, sizeof *out);
  *external = 0;
  int have_meta = 0;
  int64_t last = 0;
  for (;;) {
    int fid;
    unsigned type;
    int rc = pc_field(c, &last, &fid, &type);
    if (rc == 0)
      return 0;
    if (rc == 2)
      return have_meta;
    if (fid == 1) {
      const unsigned char *raw;
      uint32_t len;
      if (!pc_binary(c, &raw, &len))
        return 0;
      if (len)
        *external = 1;
    } else if (fid == 3) {
      if (type != 12 || !parse_column_meta(c, out))
        return pc_fail(c);
      have_meta = 1;
    } else if (!pc_skip(c, type)) {
      return 0;
    }
  }
}

typedef struct {
  uint32_t type;
  uint32_t uncompressed;
  uint32_t compressed;
  uint32_t data_values;
  uint32_t data_encoding;
  uint32_t data_def_encoding;
  uint32_t data_rep_encoding;
  uint32_t dict_values;
  uint32_t dict_encoding;
} page_header;

static int parse_page_header(parquet_cursor *c, page_header *out) {
  memset(out, 0, sizeof *out);
  int have_type = 0, have_sizes = 0, have_data = 0, have_dict = 0;
  int64_t last = 0;
  for (;;) {
    int fid;
    unsigned type;
    int rc = pc_field(c, &last, &fid, &type);
    if (rc == 0)
      return 0;
    if (rc == 2)
      return have_type && have_sizes;
    if (fid == 1) {
      int32_t v;
      if (!pc_int32(c, &v) || v < 0 || v > 3)
        return pc_fail(c);
      out->type = (uint32_t)v;
      have_type = 1;
    } else if (fid == 2 || fid == 3) {
      int32_t v;
      if (!pc_int32(c, &v) || v < 0)
        return pc_fail(c);
      if (fid == 2)
        out->uncompressed = (uint32_t)v;
      else
        out->compressed = (uint32_t)v;
      have_sizes = 1;
    } else if (fid == 5 && type == 12) {
      int64_t inner_last = 0;
      for (;;) {
        int inner_fid;
        unsigned inner_type;
        int status = pc_field(c, &inner_last, &inner_fid, &inner_type);
        if (status == 0)
          return 0;
        if (status == 2)
          break;
        if (inner_fid == 1 || inner_fid == 2 || inner_fid == 3 ||
            inner_fid == 4) {
          int32_t v;
          if (!pc_int32(c, &v) || v < 0)
            return pc_fail(c);
          if (inner_fid == 1)
            out->data_values = (uint32_t)v;
          else if (inner_fid == 2)
            out->data_encoding = (uint32_t)v;
          else if (inner_fid == 3)
            out->data_def_encoding = (uint32_t)v;
          else
            out->data_rep_encoding = (uint32_t)v;
        } else if (!pc_skip(c, inner_type)) {
          return 0;
        }
      }
      have_data = 1;
    } else if (fid == 7 && type == 12) {
      int64_t inner_last = 0;
      for (;;) {
        int inner_fid;
        unsigned inner_type;
        int status = pc_field(c, &inner_last, &inner_fid, &inner_type);
        if (status == 0)
          return 0;
        if (status == 2)
          break;
        if (inner_fid == 1 || inner_fid == 2) {
          int32_t v;
          if (!pc_int32(c, &v) || v < 0)
            return pc_fail(c);
          if (inner_fid == 1)
            out->dict_values = (uint32_t)v;
          else
            out->dict_encoding = (uint32_t)v;
        } else if (!pc_skip(c, inner_type)) {
          return 0;
        }
      }
      have_dict = 1;
    } else if (!pc_skip(c, type)) {
      return 0;
    }
    (void)have_data;
    (void)have_dict;
  }
}

static int parse_footer(aigen_parquet *pq, char *error, size_t cap) {
  if (pq->size < 12 || memcmp(pq->file, "PAR1", 4) ||
      memcmp(pq->file + pq->size - 4, "PAR1", 4)) {
    snprintf(error, cap, "parquet: missing PAR1 magic");
    return 0;
  }
  uint32_t footer_len = (uint32_t)pq->file[pq->size - 8] |
                        ((uint32_t)pq->file[pq->size - 7] << 8) |
                        ((uint32_t)pq->file[pq->size - 6] << 16) |
                        ((uint32_t)pq->file[pq->size - 5] << 24);
  if (!footer_len || footer_len > pq->size - 12) {
    snprintf(error, cap, "parquet: invalid footer length");
    return 0;
  }
  parquet_cursor c = {pq->file + pq->size - 8 - footer_len,
                      pq->file + pq->size - 8, 0, 0};
  int have_version = 0, have_schema = 0, have_rows = 0, have_groups = 0;
  uint64_t declared_rows = 0;
  int64_t last = 0;
  for (;;) {
    int fid;
    unsigned type;
    int rc = pc_field(&c, &last, &fid, &type);
    if (rc == 0)
      break;
    if (rc == 2) {
      have_version = have_version && have_schema && have_rows && have_groups;
      break;
    }
    if (fid == 1) {
      int32_t v;
      if (!pc_int32(&c, &v) || v < 1 || v > 2) {
        snprintf(error, cap, "parquet: unsupported footer version");
        return 0;
      }
      have_version = 1;
    } else if (fid == 2) {
      uint32_t count;
      unsigned etype;
      if (!pc_list_header(&c, &count, &etype) || etype != 12 || count < 2 ||
          count > AIGEN_PARQUET_MAX_COLUMNS + 1) {
        snprintf(error, cap, "parquet: unsupported schema list");
        return 0;
      }
      schema_element root;
      if (!parse_schema_element(&c, &root)) {
        snprintf(error, cap, "parquet: invalid root schema element");
        return 0;
      }
      if (root.has_type || !root.has_children) {
        snprintf(error, cap, "parquet: root schema is not a group");
        return 0;
      }
      if (root.children != count - 1 || count - 1 > AIGEN_PARQUET_MAX_COLUMNS) {
        snprintf(error, cap, "parquet: unsupported nested schema");
        return 0;
      }
      memcpy(pq->root_name, root.name, sizeof pq->root_name);
      pq->columns = count - 1;
      for (uint32_t i = 0; i < pq->columns; ++i) {
        schema_element leaf;
        if (!parse_schema_element(&c, &leaf)) {
          snprintf(error, cap, "parquet: invalid leaf schema element");
          return 0;
        }
        if (!leaf.has_type || !leaf.has_repetition || leaf.repetition != 0 ||
            (leaf.has_children && leaf.children) || !leaf.name[0]) {
          snprintf(error, cap,
                   "parquet: only flat required columns are supported");
          return 0;
        }
        memcpy(pq->column_name[i], leaf.name, sizeof pq->column_name[i]);
        pq->column_type[i] = leaf.type;
      }
      have_schema = 1;
    } else if (fid == 3) {
      int64_t v;
      if (!pc_zigzag(&c, &v) || v < 0) {
        snprintf(error, cap, "parquet: invalid row count");
        return 0;
      }
      declared_rows = (uint64_t)v;
      have_rows = 1;
    } else if (fid == 4) {
      uint32_t count;
      unsigned etype;
      if (!have_schema) {
        snprintf(error, cap, "parquet: row groups precede schema");
        return 0;
      }
      if (!pc_list_header(&c, &count, &etype) || etype != 12 || !count ||
          count > AIGEN_PARQUET_MAX_ROW_GROUPS) {
        snprintf(error, cap, "parquet: unsupported row group list");
        return 0;
      }
      pq->rg = calloc(count, sizeof *pq->rg);
      if (!pq->rg) {
        snprintf(error, cap, "parquet: allocation failed");
        return 0;
      }
      pq->row_groups = count;
      uint64_t rows_sum = 0;
      for (uint32_t g = 0; g < count; ++g) {
        parquet_row_group *rg = &pq->rg[g];
        int have_cols = 0, have_rg_rows = 0;
        int64_t rg_last = 0;
        for (;;) {
          int inner_fid;
          unsigned inner_type;
          int status = pc_field(&c, &rg_last, &inner_fid, &inner_type);
          if (status == 0) {
            snprintf(error, cap, "parquet: truncated row group");
            return 0;
          }
          if (status == 2)
            break;
          if (inner_fid == 1) {
            uint32_t ncols;
            unsigned ctype;
            if (!pc_list_header(&c, &ncols, &ctype) || ctype != 12 ||
                ncols != pq->columns) {
              snprintf(error, cap, "parquet: column chunk count mismatch");
              return 0;
            }
            for (uint32_t ci = 0; ci < ncols; ++ci) {
              column_meta meta;
              int external = 0;
              if (!parse_column_chunk(&c, &meta, &external)) {
                snprintf(error, cap, "parquet: invalid column chunk metadata");
                return 0;
              }
              if (external || !meta.has_type || !meta.has_codec ||
                  !meta.has_num_values || !meta.has_data_offset ||
                  !meta.path[0]) {
                snprintf(error, cap, "parquet: unsupported column chunk");
                return 0;
              }
              if (strcmp(meta.path, pq->column_name[ci])) {
                snprintf(error, cap, "parquet: column path mismatch");
                return 0;
              }
              if (meta.type != pq->column_type[ci]) {
                snprintf(error, cap, "parquet: column type mismatch");
                return 0;
              }
              parquet_chunk *chunk = &rg->chunk[ci];
              chunk->type = meta.type;
              chunk->codec = meta.codec;
              chunk->dict_present = 0;
              chunk->dict_encoding = meta.dict_encoding;
              chunk->encoding = meta.encoding;
              chunk->num_values = meta.num_values;
              chunk->compressed_bytes = meta.total_compressed;
              chunk->uncompressed_bytes = meta.total_uncompressed;
              chunk->data_body = NULL;
              chunk->dict_body = NULL;
              chunk->data_offset = meta.data_offset;
              chunk->dict_offset = meta.dict_offset;
              chunk->has_dict_offset = meta.has_dict_offset;
            }
            have_cols = 1;
          } else if (inner_fid == 3) {
            int64_t v;
            if (!pc_zigzag(&c, &v) || v < 0) {
              snprintf(error, cap, "parquet: invalid row group row count");
              return 0;
            }
            rg->rows = (uint64_t)v;
            have_rg_rows = 1;
          } else if (!pc_skip(&c, inner_type)) {
            snprintf(error, cap, "parquet: invalid row group field");
            return 0;
          }
        }
        if (!have_cols || !have_rg_rows || !rg->rows) {
          snprintf(error, cap, "parquet: incomplete row group");
          return 0;
        }
        for (uint32_t ci = 0; ci < pq->columns; ++ci)
          if (rg->chunk[ci].num_values != rg->rows) {
            snprintf(error, cap, "parquet: chunk value count mismatch");
            return 0;
          }
        rows_sum += rg->rows;
      }
      if (rows_sum != declared_rows) {
        snprintf(error, cap, "parquet: row group sum mismatch");
        return 0;
      }
      have_groups = 1;
    } else if (!pc_skip(&c, type)) {
      break;
    }
  }
  if (c.failed || !have_version || !have_schema || !have_rows || !have_groups) {
    snprintf(error, cap, "parquet: invalid footer metadata");
    return 0;
  }
  pq->rows = declared_rows;
  return 1;
}

/* ------------------------------------------------------------------------- */
/* Snappy raw block decompression (Parquet page codec 1).                    */

static int snappy_decompress(const unsigned char *src, size_t src_len,
                             unsigned char *dst, size_t dst_len, char *error,
                             size_t cap) {
  size_t ipos = 0;
  uint64_t announced = 0;
  unsigned shift = 0;
  int complete = 0;
  for (unsigned i = 0; i < 5 && ipos < src_len; ++i) {
    unsigned char b = src[ipos++];
    announced |= (uint64_t)(b & 0x7fu) << shift;
    if (!(b & 0x80u)) {
      complete = 1;
      break;
    }
    shift += 7;
  }
  if (!complete || announced != dst_len) {
    snprintf(error, cap, "parquet: snappy length mismatch");
    return 0;
  }
  size_t opos = 0;
  while (ipos < src_len) {
    unsigned char tag = src[ipos++];
    unsigned kind = tag & 3u;
    size_t len = 0;
    size_t offset = 0;
    if (kind == 0) {
      len = tag >> 2;
      if (len < 60) {
        len += 1;
      } else {
        unsigned extra = (unsigned)len - 59;
        if (extra > 4 || src_len - ipos < extra) {
          snprintf(error, cap, "parquet: truncated snappy literal");
          return 0;
        }
        uint64_t n = 0;
        for (unsigned i = 0; i < extra; ++i)
          n |= (uint64_t)src[ipos + i] << (8 * i);
        ipos += extra;
        if (n > SIZE_MAX - 1) {
          snprintf(error, cap, "parquet: snappy literal overflow");
          return 0;
        }
        len = (size_t)n + 1;
      }
      if (len > src_len - ipos || len > dst_len - opos) {
        snprintf(error, cap, "parquet: snappy literal out of bounds");
        return 0;
      }
      if (len <= 8 && src_len - ipos >= 8 && dst_len - opos >= 8) {
        uint64_t word;
        memcpy(&word, src + ipos, 8);
        memcpy(dst + opos, &word, 8);
      } else if (len <= 16 && src_len - ipos >= 16 && dst_len - opos >= 16) {
        uint64_t first, second;
        memcpy(&first, src + ipos, 8);
        memcpy(&second, src + ipos + 8, 8);
        memcpy(dst + opos, &first, 8);
        memcpy(dst + opos + 8, &second, 8);
      } else {
        memcpy(dst + opos, src + ipos, len);
      }
      ipos += len;
      opos += len;
    } else {
      if (kind == 1) {
        if (ipos >= src_len) {
          snprintf(error, cap, "parquet: truncated snappy copy1");
          return 0;
        }
        offset = (size_t)((tag & 0xe0u) << 3) | src[ipos++];
        len = 4 + ((tag >> 2) & 7u);
      } else if (kind == 2) {
        if (src_len - ipos < 2) {
          snprintf(error, cap, "parquet: truncated snappy copy2");
          return 0;
        }
        offset = (size_t)src[ipos] | ((size_t)src[ipos + 1] << 8);
        ipos += 2;
        len = 1 + (tag >> 2);
      } else {
        if (src_len - ipos < 4) {
          snprintf(error, cap, "parquet: truncated snappy copy4");
          return 0;
        }
        offset = (size_t)src[ipos] | ((size_t)src[ipos + 1] << 8) |
                 ((size_t)src[ipos + 2] << 16) |
                 ((size_t)src[ipos + 3] << 24);
        ipos += 4;
        len = 1 + (tag >> 2);
      }
      if (!offset || offset > opos || len > dst_len - opos) {
        snprintf(error, cap, "parquet: snappy copy out of bounds");
        return 0;
      }
      unsigned char *out = dst + opos;
      if (offset >= 8 && len <= 8 && dst_len - opos >= 8) {
        uint64_t word;
        memcpy(&word, out - offset, 8);
        memcpy(out, &word, 8);
        opos += len;
      } else if (offset >= 16 && len <= 16 && dst_len - opos >= 16) {
        uint64_t first, second;
        memcpy(&first, out - offset, 8);
        memcpy(&second, out - offset + 8, 8);
        memcpy(out, &first, 8);
        memcpy(out + 8, &second, 8);
        opos += len;
      } else {
        if (offset >= 8) {
          while (len >= 8) {
            uint64_t word;
            memcpy(&word, out - offset, 8);
            memcpy(out, &word, 8);
            out += 8;
            len -= 8;
          }
        }
        while (len--) {
          *out = *(out - offset);
          out++;
        }
        opos = (size_t)(out - dst);
      }
    }
  }
  if (opos != dst_len) {
    snprintf(error, cap, "parquet: snappy short output");
    return 0;
  }
  return 1;
}

static int lz4_decompress_block(const unsigned char *src, size_t src_len,
                                unsigned char *dst, size_t dst_len,
                                char *error, size_t cap) {
  size_t ip = 0, op = 0;
  while (ip < src_len) {
    unsigned char token = src[ip++];
    size_t literal_length = token >> 4;
    if (literal_length == 15u) {
      unsigned char byte;
      do {
        if (ip >= src_len || literal_length > dst_len - op) {
          if (error && cap)
            snprintf(error, cap, "parquet: lz4 literal length overflow");
          return 0;
        }
        byte = src[ip++];
        literal_length += byte;
      } while (byte == 255);
    }
    if (literal_length > src_len - ip || literal_length > dst_len - op) {
      if (error && cap)
        snprintf(error, cap, "parquet: lz4 literals out of bounds");
      return 0;
    }
    if (literal_length) {
      memcpy(dst + op, src + ip, literal_length);
      ip += literal_length;
      op += literal_length;
    }
    if (ip >= src_len)
      break;
    if (src_len - ip < 2) {
      if (error && cap)
        snprintf(error, cap, "parquet: lz4 truncated offset");
      return 0;
    }
    size_t offset = (size_t)src[ip] | ((size_t)src[ip + 1] << 8);
    ip += 2;
    if (!offset || offset > op) {
      if (error && cap)
        snprintf(error, cap, "parquet: lz4 offset out of range");
      return 0;
    }
    size_t match_length = token & 15u;
    if (match_length == 15u) {
      unsigned char byte;
      do {
        if (ip >= src_len || match_length > dst_len - op) {
          if (error && cap)
            snprintf(error, cap, "parquet: lz4 match length overflow");
          return 0;
        }
        byte = src[ip++];
        match_length += byte;
      } while (byte == 255);
    }
    match_length += 4;
    if (match_length > dst_len - op) {
      if (error && cap)
        snprintf(error, cap, "parquet: lz4 match out of bounds");
      return 0;
    }
    if (offset >= match_length) {
      memcpy(dst + op, dst + op - offset, match_length);
    } else {
      for (size_t index = 0; index < match_length; ++index)
        dst[op + index] = dst[op + index - offset];
    }
    op += match_length;
  }
  if (op != dst_len) {
    if (error && cap)
      snprintf(error, cap, "parquet: lz4 short output");
    return 0;
  }
  return 1;
}

/* Trusted fast path for admitted Snappy pages: admission runs the checked
 * decoder over the same immutable bytes, so the hot path skips per-tag bounds
 * branches, uses 16-byte overcopy into padded scratch/file buffers, and keeps
 * one final output/input coverage check. */
static int snappy_decompress_fast(const unsigned char *src, size_t src_len,
                                  unsigned char *dst, size_t dst_len) {
  size_t ipos = 0;
  uint64_t announced = 0;
  unsigned shift = 0;
  for (unsigned i = 0; i < 5; ++i) {
    unsigned char b = src[ipos++];
    announced |= (uint64_t)(b & 0x7fu) << shift;
    if (!(b & 0x80u))
      break;
    shift += 7;
  }
  if (announced != dst_len)
    return 0;
  size_t opos = 0;
  while (ipos < src_len) {
    unsigned char tag = src[ipos++];
    unsigned kind = tag & 3u;
    if (kind == 0) {
      size_t len = tag >> 2;
      if (len < 60) {
        len += 1;
      } else {
        unsigned extra = (unsigned)len - 59;
        uint64_t n = 0;
        for (unsigned i = 0; i < extra; ++i)
          n |= (uint64_t)src[ipos + i] << (8 * i);
        ipos += extra;
        len = (size_t)n + 1;
      }
      if (len <= 16) {
        uint64_t first, second;
        memcpy(&first, src + ipos, 8);
        memcpy(&second, src + ipos + 8, 8);
        memcpy(dst + opos, &first, 8);
        memcpy(dst + opos + 8, &second, 8);
      } else {
        memcpy(dst + opos, src + ipos, len);
      }
      ipos += len;
      opos += len;
    } else {
      size_t len, offset;
      if (kind == 1) {
        offset = (size_t)((tag & 0xe0u) << 3) | src[ipos++];
        len = 4 + ((tag >> 2) & 7u);
      } else if (kind == 2) {
        offset = (size_t)src[ipos] | ((size_t)src[ipos + 1] << 8);
        ipos += 2;
        len = 1 + (tag >> 2);
      } else {
        offset = (size_t)src[ipos] | ((size_t)src[ipos + 1] << 8) |
                 ((size_t)src[ipos + 2] << 16) |
                 ((size_t)src[ipos + 3] << 24);
        ipos += 4;
        len = 1 + (tag >> 2);
      }
      unsigned char *out = dst + opos;
      if (offset >= 16) {
        size_t left = len;
        while (left > 16) {
          uint64_t first, second;
          memcpy(&first, out - offset, 8);
          memcpy(&second, out - offset + 8, 8);
          memcpy(out, &first, 8);
          memcpy(out + 8, &second, 8);
          out += 16;
          left -= 16;
        }
        uint64_t first, second;
        memcpy(&first, out - offset, 8);
        memcpy(&second, out - offset + 8, 8);
        memcpy(out, &first, 8);
        memcpy(out + 8, &second, 8);
      } else if (offset >= 8) {
        size_t left = len;
        unsigned char *cursor = out;
        while (left >= 8) {
          uint64_t word;
          memcpy(&word, cursor - offset, 8);
          memcpy(cursor, &word, 8);
          cursor += 8;
          left -= 8;
        }
        while (left--) {
          *cursor = *(cursor - offset);
          cursor++;
        }
      } else {
        for (size_t i = 0; i < len; ++i)
          out[i] = out[i - (ptrdiff_t)offset];
      }
      opos += len;
    }
  }
  return opos == dst_len && ipos == src_len;
}

/* ------------------------------------------------------------------------- */
/* Compact-domain conversion and RLE/bit-packed hybrid decoding.             */

static int compact_int32(int32_t value, uint32_t max, uint32_t *out) {
  if (value < 0 || (uint64_t)value > max)
    return 0;
  *out = (uint32_t)value;
  return 1;
}

static int compact_double(double value, double scale, uint32_t max,
                          uint32_t *out) {
  if (!(value >= 0.0))
    return 0;
  double scaled = value * scale;
  if (!(scaled >= 0.0) || scaled > (double)max + 0.5)
    return 0;
  uint64_t k = (uint64_t)(scaled + 0.5);
  if (k > max)
    return 0;
  if ((double)k / scale != value)
    return 0;
  *out = (uint32_t)k;
  return 1;
}

static int read_le32(const unsigned char *p, uint32_t *out) {
  *out = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
  return 1;
}

static int rle_varint(const unsigned char *src, size_t len, size_t *pos,
                      uint64_t *out) {
  uint64_t value = 0;
  unsigned shift = 0;
  for (unsigned i = 0; i < 10; ++i) {
    if (*pos >= len)
      return 0;
    unsigned char b = src[(*pos)++];
    if (shift >= 64)
      return 0;
    value |= (uint64_t)(b & 0x7fu) << shift;
    if (!(b & 0x80u)) {
      *out = value;
      return 1;
    }
    shift += 7;
  }
  return 0;
}

static int rle_decode_indices(const unsigned char *src, size_t len,
                              uint32_t count, uint32_t dict_values,
                              uint32_t *out, char *error, size_t cap) {
  if (!len) {
    snprintf(error, cap, "parquet: empty dictionary page stream");
    return 0;
  }
  unsigned bit_width = src[0];
  if (bit_width > 32) {
    snprintf(error, cap, "parquet: dictionary bit width above 32");
    return 0;
  }
  if (!bit_width) {
    if (!dict_values) {
      snprintf(error, cap, "parquet: empty dictionary with zero bit width");
      return 0;
    }
    memset(out, 0, (size_t)count * sizeof *out);
    return 1;
  }
  uint64_t mask = bit_width == 32 ? UINT64_MAX : ((UINT64_C(1) << bit_width) - 1);
  size_t pos = 1;
  uint32_t produced = 0;
  while (produced < count) {
    uint64_t header;
    if (!rle_varint(src, len, &pos, &header)) {
      snprintf(error, cap, "parquet: truncated RLE run header");
      return 0;
    }
    if (!(header & 1u)) {
      uint64_t run = header >> 1;
      if (!run) {
        snprintf(error, cap, "parquet: zero-length RLE run");
        return 0;
      }
      unsigned width = (bit_width + 7) / 8;
      if (len - pos < width) {
        snprintf(error, cap, "parquet: truncated RLE run value");
        return 0;
      }
      uint32_t value = 0;
      for (unsigned i = 0; i < width; ++i)
        value |= (uint32_t)src[pos + i] << (8 * i);
      pos += width;
      if ((uint64_t)value & ~mask) {
        snprintf(error, cap, "parquet: RLE value exceeds bit width");
        return 0;
      }
      if (value >= dict_values) {
        snprintf(error, cap, "parquet: dictionary index out of range");
        return 0;
      }
      if (run > count - produced) {
        snprintf(error, cap, "parquet: RLE run exceeds page values");
        return 0;
      }
      for (uint64_t i = 0; i < run; ++i)
        out[produced++] = value;
    } else {
      uint64_t groups = header >> 1;
      if (!groups) {
        snprintf(error, cap, "parquet: zero-length bit-packed run");
        return 0;
      }
      uint64_t total = groups * 8;
      uint64_t bytes = groups * bit_width;
      if (bytes > len - pos) {
        snprintf(error, cap, "parquet: truncated bit-packed run");
        return 0;
      }
      const unsigned char *run = src + pos;
      size_t run_bytes = (size_t)bytes;
      size_t byte_pos = 0;
      uint64_t acc = 0;
      unsigned bits = 0;
      uint64_t take = total;
      if (take > count - produced)
        take = count - produced;
      for (uint64_t i = 0; i < take; ++i) {
        if (bits < bit_width) {
          if (run_bytes - byte_pos >= 4) {
            uint32_t word;
            memcpy(&word, run + byte_pos, 4);
            acc |= (uint64_t)word << bits;
            byte_pos += 4;
            bits += 32;
          } else {
            while (bits < bit_width) {
              if (byte_pos >= run_bytes) {
                snprintf(error, cap, "parquet: bit-packed stream underrun");
                return 0;
              }
              acc |= (uint64_t)run[byte_pos++] << bits;
              bits += 8;
            }
          }
        }
        uint32_t value = (uint32_t)(acc & mask);
        acc >>= bit_width;
        bits -= bit_width;
        if (value >= dict_values) {
          snprintf(error, cap, "parquet: dictionary index out of range");
          return 0;
        }
        out[produced++] = value;
      }
      pos += run_bytes;
    }
  }
  if (pos != len) {
    snprintf(error, cap, "parquet: trailing bytes in dictionary stream");
    return 0;
  }
  return 1;
}

/* ------------------------------------------------------------------------- */
/* Page header parsing and open.                                             */

static int parse_chunk_pages(aigen_parquet *pq, parquet_row_group *rg,
                             uint32_t ci, char *error, size_t cap) {
  parquet_chunk *chunk = &rg->chunk[ci];
  if (chunk->codec > 7) {
    snprintf(error, cap, "parquet: invalid codec");
    return 0;
  }
  uint64_t start = chunk->has_dict_offset && chunk->dict_offset < chunk->data_offset
                       ? chunk->dict_offset
                       : chunk->data_offset;
  uint64_t total = chunk->compressed_bytes;
  if (start > pq->size || total > pq->size - start) {
    snprintf(error, cap, "parquet: column chunk outside file");
    return 0;
  }
  uint64_t offset = start;
  uint64_t end = start + total;
  uint32_t data_count = 0;
  while (offset < end) {
    parquet_cursor c = {pq->file + offset, pq->file + end, 0, 0};
    page_header header;
    if (!parse_page_header(&c, &header)) {
      snprintf(error, cap, "parquet: invalid page header");
      return 0;
    }
    uint64_t header_len = (uint64_t)(c.p - (pq->file + offset));
    if (header_len >= end - offset ||
        header.compressed > end - offset - header_len) {
      snprintf(error, cap, "parquet: page size outside column chunk");
      return 0;
    }
    const unsigned char *body = c.p;
    if (header.type == 2) {
      if (chunk->dict_present && chunk->dict_body) {
        snprintf(error, cap, "parquet: duplicate dictionary page");
        return 0;
      }
      if (header.dict_encoding != AIGEN_PARQUET_ENCODING_PLAIN ||
          !header.dict_values || header.uncompressed > (64u << 20)) {
        snprintf(error, cap, "parquet: unsupported dictionary page");
        return 0;
      }
      chunk->dict_present = 1;
      chunk->dict_encoding = header.dict_encoding;
      chunk->dict_values = header.dict_values;
      chunk->dict_body = body;
      chunk->dict_body_len = header.compressed;
      chunk->dict_uncompressed = header.uncompressed;
      chunk->dict_pages = 1;
    } else if (header.type == 0) {
      if (header.data_encoding != AIGEN_PARQUET_ENCODING_PLAIN &&
          header.data_encoding != AIGEN_PARQUET_ENCODING_PLAIN_DICTIONARY &&
          header.data_encoding != AIGEN_PARQUET_ENCODING_RLE_DICTIONARY) {
        snprintf(error, cap, "parquet: unsupported data page encoding");
        return 0;
      }
      if ((header.data_def_encoding != 3 && header.data_def_encoding != 4) ||
          (header.data_rep_encoding != 3 && header.data_rep_encoding != 4) ||
          !header.data_values || header.uncompressed > (64u << 20)) {
        snprintf(error, cap, "parquet: unsupported data page header");
        return 0;
      }
      if (data_count) {
        snprintf(error, cap, "parquet: multi-page column chunk unsupported");
        return 0;
      }
      chunk->encoding = header.data_encoding;
      chunk->data_values = header.data_values;
      chunk->data_body = body;
      chunk->data_body_len = header.compressed;
      chunk->data_uncompressed = header.uncompressed;
      chunk->data_pages = 1;
      data_count++;
    } else {
      snprintf(error, cap, "parquet: unsupported page type");
      return 0;
    }
    offset += header_len + header.compressed;
  }
  if (!data_count || offset != end) {
    snprintf(error, cap, "parquet: column chunk page coverage mismatch");
    return 0;
  }
  if ((chunk->encoding == AIGEN_PARQUET_ENCODING_PLAIN_DICTIONARY ||
       chunk->encoding == AIGEN_PARQUET_ENCODING_RLE_DICTIONARY) &&
      (!chunk->dict_present || !chunk->dict_body)) {
    snprintf(error, cap, "parquet: dictionary data page without dictionary");
    return 0;
  }
  if (chunk->data_values != chunk->num_values) {
    snprintf(error, cap, "parquet: data page value count mismatch");
    return 0;
  }
  return 1;
}

int aigen_parquet_open(const char *path, aigen_parquet **out, char *error,
                       size_t cap) {
  if (!path || !out) {
    snprintf(error, cap, "parquet: invalid arguments");
    return 0;
  }
  *out = NULL;
  FILE *f = fopen(path, "rb");
  if (!f) {
    snprintf(error, cap, "parquet: cannot open input");
    return 0;
  }
  if (fseek(f, 0, SEEK_END) || ftell(f) < 12) {
    snprintf(error, cap, "parquet: input too small");
    fclose(f);
    return 0;
  }
  long length = ftell(f);
  if (fseek(f, 0, SEEK_SET)) {
    snprintf(error, cap, "parquet: cannot rewind input");
    fclose(f);
    return 0;
  }
  aigen_parquet *pq = calloc(1, sizeof *pq);
  if (!pq) {
    snprintf(error, cap, "parquet: allocation failed");
    fclose(f);
    return 0;
  }
  pq->size = (size_t)length;
  if (pq->size > SIZE_MAX - 32) {
    snprintf(error, cap, "parquet: input too large");
    free(pq);
    fclose(f);
    return 0;
  }
  pq->file = malloc(pq->size + 32);
  if (!pq->file) {
    snprintf(error, cap, "parquet: allocation failed");
    free(pq);
    fclose(f);
    return 0;
  }
  memset(pq->file + pq->size, 0, 32);
  if (fread(pq->file, 1, pq->size, f) != pq->size) {
    snprintf(error, cap, "parquet: short read");
    free(pq->file);
    free(pq);
    fclose(f);
    return 0;
  }
  fclose(f);
  if (!parse_footer(pq, error, cap)) {
    aigen_parquet_close(pq);
    return 0;
  }
  for (uint32_t g = 0; g < pq->row_groups; ++g)
    for (uint32_t ci = 0; ci < pq->columns; ++ci)
      if (!parse_chunk_pages(pq, &pq->rg[g], ci, error, cap)) {
        aigen_parquet_close(pq);
        return 0;
      }
  *out = pq;
  return 1;
}

void aigen_parquet_close(aigen_parquet *pq) {
  if (!pq)
    return;
  free(pq->rg);
  free(pq->file);
  free(pq);
}

aigen_parquet_q6_plan aigen_parquet_q6_plan_default(void) {
  aigen_parquet_q6_plan plan = {8766, 9131, 24, 5, 7};
  return plan;
}

const char *aigen_parquet_strategy_name(aigen_parquet_strategy strategy) {
  switch (strategy) {
  case AIGEN_PARQUET_STRATEGY_FUSED_DICT:
    return "fused_dict";
  case AIGEN_PARQUET_STRATEGY_EAGER_COMPACT:
    return "eager_compact";
  default:
    return "none";
  }
}

/* ------------------------------------------------------------------------- */
/* Feature probe.                                                            */

static int find_column(const aigen_parquet *pq, const char *name) {
  for (uint32_t i = 0; i < pq->columns; ++i)
    if (!strcmp(pq->column_name[i], name))
      return (int)i;
  return -1;
}

static int column_supported(const aigen_parquet *pq, uint32_t ci) {
  for (uint32_t g = 0; g < pq->row_groups; ++g) {
    const parquet_chunk *chunk = &pq->rg[g].chunk[ci];
    if (chunk->codec != AIGEN_PARQUET_CODEC_UNCOMPRESSED &&
        chunk->codec != AIGEN_PARQUET_CODEC_SNAPPY &&
        chunk->codec != AIGEN_PARQUET_CODEC_LZ4_RAW)
      return 0;
    if (chunk->encoding != AIGEN_PARQUET_ENCODING_PLAIN &&
        chunk->encoding != AIGEN_PARQUET_ENCODING_PLAIN_DICTIONARY &&
        chunk->encoding != AIGEN_PARQUET_ENCODING_RLE_DICTIONARY)
      return 0;
    if (chunk->data_pages != 1)
      return 0;
  }
  return 1;
}

int aigen_parquet_probe(const aigen_parquet *pq, aigen_parquet_features *out,
                        char *error, size_t cap) {
  if (!pq || !out) {
    snprintf(error, cap, "parquet: invalid probe arguments");
    return 0;
  }
  memset(out, 0, sizeof *out);
  out->rows = pq->rows;
  out->row_groups = pq->row_groups;
  out->columns = pq->columns;
  for (uint32_t ci = 0; ci < pq->columns; ++ci) {
    aigen_parquet_column_feature *f = &out->column[ci];
    memcpy(f->name, pq->column_name[ci], sizeof f->name);
    f->type = pq->column_type[ci];
    f->codec = pq->rg[0].chunk[ci].codec;
    int all_dict = 1, all_plain = 1;
    for (uint32_t g = 0; g < pq->row_groups; ++g) {
      const parquet_chunk *chunk = &pq->rg[g].chunk[ci];
      f->values += chunk->num_values;
      f->compressed_bytes += chunk->compressed_bytes;
      f->uncompressed_bytes += chunk->uncompressed_bytes;
      if (chunk->data_pages > f->data_pages)
        f->data_pages = chunk->data_pages;
      if (chunk->dict_pages > f->dict_pages)
        f->dict_pages = chunk->dict_pages;
      if (chunk->dict_values > f->max_dict_values)
        f->max_dict_values = chunk->dict_values;
      int is_dict = chunk->encoding == AIGEN_PARQUET_ENCODING_PLAIN_DICTIONARY ||
                    chunk->encoding == AIGEN_PARQUET_ENCODING_RLE_DICTIONARY;
      if (!is_dict || !chunk->dict_present || !chunk->dict_values)
        all_dict = 0;
      if (chunk->encoding != AIGEN_PARQUET_ENCODING_PLAIN)
        all_plain = 0;
    }
    f->dictionary_encoded = all_dict;
    f->plain_encoded = all_plain;
  }
  int ship = find_column(pq, "l_shipdate");
  int qty = find_column(pq, "l_quantity");
  int disc = find_column(pq, "l_discount");
  int price = find_column(pq, "l_extendedprice");
  if (ship < 0 || qty < 0 || disc < 0 || price < 0) {
    out->recommended = AIGEN_PARQUET_STRATEGY_NONE;
    snprintf(out->reason, sizeof out->reason, "Q6 columns are missing");
    return 1;
  }
  if (pq->column_type[ship] != AIGEN_PARQUET_TYPE_INT32 ||
      pq->column_type[qty] != AIGEN_PARQUET_TYPE_DOUBLE ||
      pq->column_type[disc] != AIGEN_PARQUET_TYPE_DOUBLE ||
      pq->column_type[price] != AIGEN_PARQUET_TYPE_DOUBLE) {
    out->recommended = AIGEN_PARQUET_STRATEGY_NONE;
    snprintf(out->reason, sizeof out->reason, "Q6 column types are unsupported");
    return 1;
  }
  uint32_t cols[4] = {(uint32_t)ship, (uint32_t)qty, (uint32_t)disc,
                      (uint32_t)price};
  for (unsigned i = 0; i < 4; ++i)
    if (!column_supported(pq, cols[i])) {
      out->recommended = AIGEN_PARQUET_STRATEGY_NONE;
      snprintf(out->reason, sizeof out->reason,
               "unsupported codec, encoding or page layout");
      return 1;
    }
  aigen_parquet_column_feature *fs = &out->column[ship];
  aigen_parquet_column_feature *fq = &out->column[qty];
  aigen_parquet_column_feature *fd = &out->column[disc];
  aigen_parquet_column_feature *fp = &out->column[price];
  if (fs->dictionary_encoded && fq->dictionary_encoded &&
      fd->dictionary_encoded && fp->plain_encoded &&
      fs->max_dict_values <= 65536 && fq->max_dict_values <= 65536 &&
      fd->max_dict_values <= 65536) {
    out->recommended = AIGEN_PARQUET_STRATEGY_FUSED_DICT;
    snprintf(out->reason, sizeof out->reason,
             "dictionary predicates (max %u/%u/%u) with plain double price",
             fs->max_dict_values, fq->max_dict_values, fd->max_dict_values);
    return 1;
  }
  out->recommended = AIGEN_PARQUET_STRATEGY_EAGER_COMPACT;
  snprintf(out->reason, sizeof out->reason,
           "non-dictionary predicate or price encoding selects eager compact");
  return 1;
}

/* ------------------------------------------------------------------------- */
/* Prepared read plans and decoding.                                         */

typedef struct {
  uint32_t type;
  uint32_t codec;
  uint32_t encoding;
  uint32_t dict_values;
  uint32_t bit_width;
  uint64_t rows;
  const unsigned char *data_body;
  uint32_t data_body_len;
  uint32_t data_uncompressed;
  aigen_parquet_decode_plan plan;
  uint16_t *ship_dict;
  uint8_t *qty_dict;
  uint8_t *disc_dict;
  uint32_t *price_dict;
  uint8_t *ship_mask;
  uint8_t *qty_mask;
  uint8_t *disc_mask;
  uint8_t *disc_weight;
  uint8_t *disc_feature;
} parquet_prep_col;

typedef struct {
  uint64_t rows;
  parquet_prep_col col[4];
  int skip;
} parquet_prep_rg;

struct aigen_parquet_prepared {
  const aigen_parquet *pq;
  aigen_parquet_q6_plan plan;
  aigen_parquet_strategy strategy;
  uint32_t row_groups;
  parquet_prep_rg *rg;
  uint32_t max_rows;
  size_t max_uncompressed;
  unsigned char *scratch;
  uint32_t *idx[3];
  uint8_t *feature[3];
  uint32_t index_bytes[3];
  uint64_t width_masks[3];
};

void aigen_parquet_prepared_close(aigen_parquet_prepared *prep) {
  if (!prep)
    return;
  if (prep->rg) {
    for (uint32_t g = 0; g < prep->row_groups; ++g) {
      for (unsigned k = 0; k < 4; ++k) {
        parquet_prep_col *col = &prep->rg[g].col[k];
        aigen_parquet_plan_free(&col->plan);
        free(col->ship_dict);
        free(col->qty_dict);
        free(col->disc_dict);
        free(col->price_dict);
        free(col->ship_mask);
        free(col->qty_mask);
        free(col->disc_mask);
        free(col->disc_weight);
        free(col->disc_feature);
      }
    }
  }
  free(prep->rg);
  free(prep->scratch);
  for (unsigned i = 0; i < 3; ++i) {
    free(prep->idx[i]);
    free(prep->feature[i]);
  }
  free(prep);
}

aigen_parquet_strategy
aigen_parquet_prepared_strategy(const aigen_parquet_prepared *prep) {
  return prep ? prep->strategy : AIGEN_PARQUET_STRATEGY_NONE;
}

static int decompress_data(const parquet_prep_col *col, unsigned char *scratch,
                           char *error, size_t cap);

static int decompress_dict(const parquet_chunk *chunk, unsigned char *scratch,
                           char *error, size_t cap) {
  if (chunk->codec == AIGEN_PARQUET_CODEC_UNCOMPRESSED) {
    if (chunk->dict_body_len != chunk->dict_uncompressed) {
      snprintf(error, cap, "parquet: uncompressed dictionary length mismatch");
      return 0;
    }
    memcpy(scratch, chunk->dict_body, chunk->dict_uncompressed);
    return 1;
  }
  if (chunk->codec == AIGEN_PARQUET_CODEC_SNAPPY)
    return snappy_decompress(chunk->dict_body, chunk->dict_body_len, scratch,
                             chunk->dict_uncompressed, error, cap);
  if (chunk->codec == AIGEN_PARQUET_CODEC_LZ4_RAW)
    return lz4_decompress_block(chunk->dict_body, chunk->dict_body_len,
                                scratch, chunk->dict_uncompressed, error, cap);
  snprintf(error, cap, "parquet: unsupported dictionary codec");
  return 0;
}

static void *xcalloc(size_t count, size_t size) {
  if (!count || !size)
    return calloc(1, 1);
  return calloc(count, size);
}

static int prepare_column_dict(aigen_parquet_prepared *prep,
                               parquet_prep_rg *rg_rg, unsigned k,
                               const parquet_chunk *chunk,
                               parquet_prep_col *col, char *error,
                               size_t cap) {
  uint32_t n = chunk->dict_values;
  if (!n || chunk->dict_uncompressed > prep->max_uncompressed ||
      chunk->dict_uncompressed > (64u << 20)) {
    snprintf(error, cap, "parquet: dictionary page size invalid");
    return 0;
  }
  if (!decompress_dict(chunk, prep->scratch, error, cap))
    return 0;
  size_t elem = k == 0 ? 4 : 8;
  if ((uint64_t)chunk->dict_uncompressed != (uint64_t)n * elem) {
    snprintf(error, cap, "parquet: dictionary plain size mismatch");
    return 0;
  }
  col->dict_values = n;
  if (k == 0) {
    col->ship_dict = xcalloc(n, sizeof *col->ship_dict);
    col->ship_mask = xcalloc(n, 1);
    if (!col->ship_dict || !col->ship_mask) {
      snprintf(error, cap, "parquet: dictionary allocation failed");
      return 0;
    }
  } else if (k == 1) {
    col->qty_dict = xcalloc(n, sizeof *col->qty_dict);
    col->qty_mask = xcalloc(n, 1);
    if (!col->qty_dict || !col->qty_mask) {
      snprintf(error, cap, "parquet: dictionary allocation failed");
      return 0;
    }
  } else if (k == 2) {
    col->disc_dict = xcalloc(n, sizeof *col->disc_dict);
    col->disc_mask = xcalloc(n, 1);
    col->disc_weight = xcalloc(n, 1);
    col->disc_feature = xcalloc(n, 1);
    if (!col->disc_dict || !col->disc_mask || !col->disc_weight ||
        !col->disc_feature) {
      snprintf(error, cap, "parquet: dictionary allocation failed");
      return 0;
    }
  } else {
    col->price_dict = xcalloc(n, sizeof *col->price_dict);
    if (!col->price_dict) {
      snprintf(error, cap, "parquet: dictionary allocation failed");
      return 0;
    }
  }
  int any = 0;
  for (uint32_t i = 0; i < n; ++i) {
    uint32_t value = 0;
    if (k == 0) {
      uint32_t raw;
      read_le32(prep->scratch + (size_t)i * 4, &raw);
      if (!compact_int32((int32_t)raw, 65535, &value)) {
        snprintf(error, cap, "parquet: shipdate outside compact domain");
        return 0;
      }
      col->ship_dict[i] = (uint16_t)value;
      int pass = value >= prep->plan.ship_lo &&
                 value < prep->plan.ship_hi;
      col->ship_mask[i] = pass ? 0xffu : 0u;
      any |= pass;
    } else {
      double raw;
      memcpy(&raw, prep->scratch + (size_t)i * 8, sizeof raw);
      if (k == 1) {
        if (!compact_double(raw, 1.0, 255, &value)) {
          snprintf(error, cap, "parquet: quantity outside compact domain");
          return 0;
        }
        col->qty_dict[i] = (uint8_t)value;
        int pass = value < prep->plan.quantity_lt;
        col->qty_mask[i] = pass ? 0xffu : 0u;
        any |= pass;
      } else if (k == 2) {
        if (!compact_double(raw, 100.0, 100, &value)) {
          snprintf(error, cap, "parquet: discount outside compact domain");
          return 0;
        }
        col->disc_dict[i] = (uint8_t)value;
        col->disc_weight[i] = (uint8_t)value;
        int pass = value >= prep->plan.discount_lo &&
                   value <= prep->plan.discount_hi;
        col->disc_mask[i] = (uint8_t)pass;
        col->disc_feature[i] = pass ? (uint8_t)value : 0u;
        any |= pass;
      } else if (!compact_double(raw, 100.0, UINT32_MAX, &value)) {
        snprintf(error, cap, "parquet: price outside compact domain");
        return 0;
      } else {
        col->price_dict[i] = value;
      }
    }
  }
  if (k < 3 && !any)
    rg_rg->skip = 1;
  return 1;
}

static int validate_plain_values(const aigen_parquet_prepared *prep,
                                 unsigned k, const parquet_prep_col *col,
                                 uint64_t *max_price, char *error,
                                 size_t cap) {
  size_t elem = k == 0 ? 4 : 8;
  if ((uint64_t)col->data_uncompressed != col->rows * elem) {
    snprintf(error, cap, "parquet: plain page size mismatch");
    return 0;
  }
  if (k == 0) {
    for (uint64_t i = 0; i < col->rows; ++i) {
      uint32_t raw;
      read_le32(prep->scratch + (size_t)i * 4, &raw);
      uint32_t value;
      if (!compact_int32((int32_t)raw, 65535, &value)) {
        snprintf(error, cap, "parquet: shipdate outside compact domain");
        return 0;
      }
    }
  } else {
    for (uint64_t i = 0; i < col->rows; ++i) {
      double raw;
      memcpy(&raw, prep->scratch + (size_t)i * 8, sizeof raw);
      uint32_t value;
      uint32_t max = k == 1 ? 255u : (k == 2 ? 100u : UINT32_MAX);
      double scale = k == 1 ? 1.0 : 100.0;
      if (!compact_double(raw, scale, max, &value)) {
        snprintf(error, cap, "parquet: value outside compact domain");
        return 0;
      }
      if (k == 3 && value > *max_price)
        *max_price = value;
    }
  }
  return 1;
}

int aigen_parquet_prepare_read(const aigen_parquet *pq,
                               const aigen_parquet_q6_plan *plan,
                               aigen_parquet_strategy strategy,
                               aigen_parquet_prepared **out, char *error,
                               size_t cap) {
  if (!pq || !plan || !out ||
      (strategy != AIGEN_PARQUET_STRATEGY_FUSED_DICT &&
       strategy != AIGEN_PARQUET_STRATEGY_EAGER_COMPACT)) {
    snprintf(error, cap, "parquet: invalid prepare request");
    return 0;
  }
  *out = NULL;
  int ci[4] = {find_column(pq, "l_shipdate"),
               find_column(pq, "l_quantity"),
               find_column(pq, "l_discount"),
               find_column(pq, "l_extendedprice")};
  if (ci[0] < 0 || ci[1] < 0 || ci[2] < 0 || ci[3] < 0) {
    snprintf(error, cap, "parquet: Q6 columns missing");
    return 0;
  }
  if (pq->column_type[ci[0]] != AIGEN_PARQUET_TYPE_INT32 ||
      pq->column_type[ci[1]] != AIGEN_PARQUET_TYPE_DOUBLE ||
      pq->column_type[ci[2]] != AIGEN_PARQUET_TYPE_DOUBLE ||
      pq->column_type[ci[3]] != AIGEN_PARQUET_TYPE_DOUBLE) {
    snprintf(error, cap, "parquet: Q6 column type mismatch");
    return 0;
  }
  aigen_parquet_prepared *prep = calloc(1, sizeof *prep);
  if (!prep) {
    snprintf(error, cap, "parquet: allocation failed");
    return 0;
  }
  prep->pq = pq;
  prep->plan = *plan;
  prep->strategy = strategy;
  prep->row_groups = pq->row_groups;
  prep->rg = calloc(pq->row_groups, sizeof *prep->rg);
  if (!prep->rg) {
    snprintf(error, cap, "parquet: allocation failed");
    aigen_parquet_prepared_close(prep);
    return 0;
  }
  for (uint32_t g = 0; g < pq->row_groups; ++g) {
    parquet_row_group *rg = &pq->rg[g];
    if (rg->rows > prep->max_rows)
      prep->max_rows = (uint32_t)rg->rows;
    for (unsigned k = 0; k < 4; ++k) {
      const parquet_chunk *chunk = &rg->chunk[ci[k]];
      if (chunk->data_pages != 1 || chunk->data_uncompressed > (64u << 20)) {
        snprintf(error, cap, "parquet: unsupported data page layout");
        goto fail;
      }
      if (chunk->data_uncompressed > prep->max_uncompressed)
        prep->max_uncompressed = chunk->data_uncompressed;
      if (chunk->dict_present &&
          chunk->dict_uncompressed > prep->max_uncompressed)
        prep->max_uncompressed = chunk->dict_uncompressed;
    }
  }
  if (!prep->max_rows || !prep->max_uncompressed) {
    snprintf(error, cap, "parquet: empty input");
    goto fail;
  }
  prep->scratch = malloc(prep->max_uncompressed + 32);
  if (!prep->scratch) {
    snprintf(error, cap, "parquet: scratch allocation failed");
    goto fail;
  }
  memset(prep->scratch + prep->max_uncompressed, 0, 32);
  for (unsigned i = 0; i < 3; ++i) {
    prep->idx[i] = xcalloc(prep->max_rows, sizeof *prep->idx[i]);
    if (!prep->idx[i]) {
      snprintf(error, cap, "parquet: index allocation failed");
      goto fail;
    }
    if (strategy == AIGEN_PARQUET_STRATEGY_FUSED_DICT) {
      prep->feature[i] = calloc(prep->max_rows, 1);
      if (!prep->feature[i]) {
        snprintf(error, cap, "parquet: feature allocation failed");
        goto fail;
      }
    }
  }
  uint64_t max_price = 0;
  uint32_t max_dict[3] = {0, 0, 0};
  uint64_t width_masks[3] = {0, 0, 0};
  for (uint32_t g = 0; g < pq->row_groups; ++g) {
    parquet_row_group *rg = &pq->rg[g];
    parquet_prep_rg *prg = &prep->rg[g];
    prg->rows = rg->rows;
    for (unsigned k = 0; k < 4; ++k) {
      const parquet_chunk *chunk = &rg->chunk[ci[k]];
      parquet_prep_col *col = &prg->col[k];
      if (chunk->codec != AIGEN_PARQUET_CODEC_UNCOMPRESSED &&
          chunk->codec != AIGEN_PARQUET_CODEC_SNAPPY &&
          chunk->codec != AIGEN_PARQUET_CODEC_LZ4_RAW) {
        snprintf(error, cap, "parquet: unsupported codec");
        goto fail;
      }
      if (chunk->encoding != AIGEN_PARQUET_ENCODING_PLAIN &&
          chunk->encoding != AIGEN_PARQUET_ENCODING_PLAIN_DICTIONARY &&
          chunk->encoding != AIGEN_PARQUET_ENCODING_RLE_DICTIONARY) {
        snprintf(error, cap, "parquet: unsupported encoding");
        goto fail;
      }
      int is_dict = chunk->encoding == AIGEN_PARQUET_ENCODING_PLAIN_DICTIONARY ||
                    chunk->encoding == AIGEN_PARQUET_ENCODING_RLE_DICTIONARY;
      if (is_dict && !chunk->dict_present) {
        snprintf(error, cap, "parquet: dictionary page missing");
        goto fail;
      }
      col->type = chunk->type;
      col->codec = chunk->codec;
      col->encoding = chunk->encoding;
      col->rows = rg->rows;
      col->data_body = chunk->data_body;
      col->data_body_len = chunk->data_body_len;
      col->data_uncompressed = chunk->data_uncompressed;
      if (is_dict) {
        if (!prepare_column_dict(prep, prg, k, chunk, col, error, cap))
          goto fail;
        if (!decompress_data(col, prep->scratch, error, cap))
          goto fail;
        if (!col->data_uncompressed) {
          snprintf(error, cap, "parquet: empty dictionary data page");
          goto fail;
        }
        col->bit_width = prep->scratch[0];
        if (col->bit_width > 32) {
          snprintf(error, cap, "parquet: dictionary bit width above 32");
          goto fail;
        }
        if (!rle_decode_indices(prep->scratch, col->data_uncompressed,
                                (uint32_t)col->rows, col->dict_values,
                                prep->idx[0], error, cap))
          goto fail;
        if (strategy == AIGEN_PARQUET_STRATEGY_FUSED_DICT &&
            chunk->codec == AIGEN_PARQUET_CODEC_SNAPPY) {
          int planned = aigen_parquet_plan_build_snappy(
              col->data_body, col->data_body_len, col->data_uncompressed,
              &col->plan, error, cap);
          if (planned < 0)
            goto fail;
        }
        if (k < 3) {
          if (col->dict_values > max_dict[k])
            max_dict[k] = col->dict_values;
          if (col->bit_width >= 1 && col->bit_width <= 16)
            width_masks[k] |= UINT64_C(1) << col->bit_width;
        }
      } else if (k == 3 || strategy == AIGEN_PARQUET_STRATEGY_EAGER_COMPACT) {
        if (!decompress_data(col, prep->scratch, error, cap))
          goto fail;
        if (!validate_plain_values(prep, k, col, &max_price, error, cap))
          goto fail;
        if (strategy == AIGEN_PARQUET_STRATEGY_FUSED_DICT && k == 3 &&
            chunk->codec == AIGEN_PARQUET_CODEC_SNAPPY) {
          int planned = aigen_parquet_plan_build_snappy(
              col->data_body, col->data_body_len, col->data_uncompressed,
              &col->plan, error, cap);
          if (planned < 0)
            goto fail;
        }
      }
    }
    if (strategy == AIGEN_PARQUET_STRATEGY_FUSED_DICT) {
      for (unsigned k = 0; k < 3; ++k)
        if (prg->col[k].encoding == AIGEN_PARQUET_ENCODING_PLAIN) {
          snprintf(error, cap, "parquet: fused strategy needs dictionary predicates");
          goto fail;
        }
      if (prg->col[3].encoding != AIGEN_PARQUET_ENCODING_PLAIN) {
        snprintf(error, cap, "parquet: fused strategy needs plain price");
        goto fail;
      }
    }
  }
  for (unsigned k = 0; k < 3; ++k) {
    uint32_t bytes = 4;
    if (max_dict[k] && max_dict[k] <= 256)
      bytes = 1;
    else if (max_dict[k] && max_dict[k] <= 65536)
      bytes = 2;
    prep->index_bytes[k] = bytes;
    prep->width_masks[k] = width_masks[k];
  }
  if (strategy == AIGEN_PARQUET_STRATEGY_FUSED_DICT && max_price) {
    uint32_t max_weight = 0;
    for (uint32_t g = 0; g < pq->row_groups; ++g) {
      const parquet_prep_col *col = &prep->rg[g].col[2];
      if (!col->disc_weight)
        continue;
      for (uint32_t i = 0; i < col->dict_values; ++i)
        if (col->disc_weight[i] > max_weight)
          max_weight = col->disc_weight[i];
    }
    uint64_t per_row = (uint64_t)max_price * (uint64_t)max_weight;
    if (per_row && pq->rows > UINT64_MAX / per_row) {
      snprintf(error, cap, "parquet: fused sum admission overflow");
      goto fail;
    }
  }
  *out = prep;
  return 1;
fail:
  aigen_parquet_prepared_close(prep);
  return 0;
}

static int decompress_data(const parquet_prep_col *col, unsigned char *scratch,
                           char *error, size_t cap) {
  if (col->codec == AIGEN_PARQUET_CODEC_UNCOMPRESSED) {
    if (col->data_body_len != col->data_uncompressed) {
      snprintf(error, cap, "parquet: uncompressed page length mismatch");
      return 0;
    }
    memcpy(scratch, col->data_body, col->data_uncompressed);
    return 1;
  }
  if (col->codec == AIGEN_PARQUET_CODEC_LZ4_RAW)
    return lz4_decompress_block(col->data_body, col->data_body_len, scratch,
                                col->data_uncompressed, error, cap);
  return snappy_decompress(col->data_body, col->data_body_len, scratch,
                           col->data_uncompressed, error, cap);
}

static int decode_indices(const parquet_prep_col *col, const unsigned char *raw,
                          uint32_t *indices, char *error, size_t cap) {
  if (!col->data_uncompressed) {
    snprintf(error, cap, "parquet: empty dictionary data page");
    return 0;
  }
  return rle_decode_indices(raw, col->data_uncompressed, (uint32_t)col->rows,
                            col->dict_values, indices, error, cap);
}

int aigen_parquet_decode_compact(aigen_parquet_prepared *prep, void *shipdate,
                                 void *quantity, void *discount, void *price,
                                 char *error, size_t cap) {
  if (!prep || !shipdate || !quantity || !discount || !price) {
    snprintf(error, cap, "parquet: invalid decode arguments");
    return 0;
  }
  uint16_t *ship_out = shipdate;
  uint8_t *qty_out = quantity;
  uint8_t *disc_out = discount;
  uint32_t *price_out = price;
  uint64_t base = 0;
  for (uint32_t g = 0; g < prep->row_groups; ++g) {
    parquet_prep_rg *prg = &prep->rg[g];
    for (unsigned k = 0; k < 4; ++k) {
      parquet_prep_col *col = &prg->col[k];
      if (!decompress_data(col, prep->scratch, error, cap))
        return 0;
      if (col->encoding == AIGEN_PARQUET_ENCODING_PLAIN) {
        if (k == 0) {
          for (uint64_t i = 0; i < col->rows; ++i) {
            uint32_t raw;
            read_le32(prep->scratch + (size_t)i * 4, &raw);
            uint32_t value;
            if (!compact_int32((int32_t)raw, 65535, &value)) {
              snprintf(error, cap, "parquet: shipdate outside compact domain");
              return 0;
            }
            ship_out[base + i] = (uint16_t)value;
          }
        } else {
          for (uint64_t i = 0; i < col->rows; ++i) {
            double raw;
            memcpy(&raw, prep->scratch + (size_t)i * 8, sizeof raw);
            uint32_t value;
            uint32_t max = k == 1 ? 255u : (k == 2 ? 100u : UINT32_MAX);
            double scale = k == 1 ? 1.0 : 100.0;
            if (!compact_double(raw, scale, max, &value)) {
              snprintf(error, cap, "parquet: value outside compact domain");
              return 0;
            }
            if (k == 1)
              qty_out[base + i] = (uint8_t)value;
            else if (k == 2)
              disc_out[base + i] = (uint8_t)value;
            else
              price_out[base + i] = value;
          }
        }
      } else {
        if (!decode_indices(col, prep->scratch, prep->idx[0], error, cap))
          return 0;
        for (uint64_t i = 0; i < col->rows; ++i) {
          uint32_t index = prep->idx[0][i];
          if (k == 0)
            ship_out[base + i] = col->ship_dict[index];
          else if (k == 1)
            qty_out[base + i] = col->qty_dict[index];
          else if (k == 2)
            disc_out[base + i] = col->disc_dict[index];
          else
            price_out[base + i] = col->price_dict[index];
        }
      }
    }
    base += prg->rows;
  }
  return 1;
}

static int decompress_data_fast(const parquet_prep_col *col,
                                unsigned char *scratch) {
  if (col->codec == AIGEN_PARQUET_CODEC_UNCOMPRESSED) {
    memcpy(scratch, col->data_body, col->data_uncompressed);
    return 1;
  }
  if (col->plan.kind != AIGEN_PARQUET_PLAN_NONE)
    return aigen_parquet_plan_run(&col->plan, col->data_body, scratch);
  if (col->codec == AIGEN_PARQUET_CODEC_SNAPPY)
    return snappy_decompress_fast(col->data_body, col->data_body_len, scratch,
                                  col->data_uncompressed);
  if (col->codec == AIGEN_PARQUET_CODEC_LZ4_RAW)
    return lz4_decompress_block(col->data_body, col->data_body_len, scratch,
                                col->data_uncompressed, NULL, 0);
  return 0;
}

void aigen_parquet_prepared_decode_info(const aigen_parquet_prepared *prep,
                                        uint32_t index_bytes[3],
                                        uint64_t width_masks[3]) {
  for (unsigned k = 0; k < 3; ++k) {
    index_bytes[k] = prep ? prep->index_bytes[k] : 4;
    width_masks[k] = prep ? prep->width_masks[k] : 0;
  }
}

void aigen_parquet_prepared_plan_info(const aigen_parquet_prepared *prep,
                                      uint64_t *plans, uint64_t *ops,
                                      uint64_t *bytes) {
  uint64_t plan_count = 0, op_count = 0;
  if (prep) {
    for (uint32_t g = 0; g < prep->row_groups; ++g)
      for (unsigned k = 0; k < 4; ++k) {
        const aigen_parquet_decode_plan *plan = &prep->rg[g].col[k].plan;
        if (plan->kind != AIGEN_PARQUET_PLAN_NONE) {
          plan_count++;
          op_count += plan->count;
        }
      }
  }
  if (plans)
    *plans = plan_count;
  if (ops)
    *ops = op_count;
  if (bytes)
    *bytes = op_count * 4;
}


int aigen_parquet_scan_fused_features(
    aigen_parquet_prepared *prep,
    const aigen_parquet_q6_feature_kernels *kernels,
    aigen_parquet_result *result, char *error, size_t cap) {
  if (!prep || !kernels || !kernels->scan || !kernels->decode_map ||
      !result) {
    snprintf(error, cap, "parquet: invalid feature scan arguments");
    return 0;
  }
  if (prep->strategy != AIGEN_PARQUET_STRATEGY_FUSED_DICT) {
    snprintf(error, cap, "parquet: prepared plan is not fused");
    return 0;
  }
  aigen_parquet_result total = {0, 0};
  for (uint32_t g = 0; g < prep->row_groups; ++g) {
    parquet_prep_rg *prg = &prep->rg[g];
    if (prg->skip)
      continue;
    for (unsigned k = 0; k < 3; ++k) {
      parquet_prep_col *col = &prg->col[k];
      if (!decompress_data_fast(col, prep->scratch)) {
        snprintf(error, cap, "parquet: validated page decode failed");
        return 0;
      }
      const uint8_t *map =
          k == 0 ? col->ship_mask
                 : (k == 1 ? col->qty_mask : col->disc_feature);
      if (!map || !prep->feature[k]) {
        snprintf(error, cap, "parquet: missing feature map");
        return 0;
      }
      uint32_t width = col->bit_width;
      if (width == 0) {
        memset(prep->feature[k], map[0], (size_t)prg->rows);
      } else if (width <= 16 && kernels->decode_map->column[k][width]) {
        kernels->decode_map->column[k][width](
            prep->scratch, (uint32_t)prg->rows, prep->feature[k], map);
      } else if (width > 16 && prep->index_bytes[k] == 4) {
        if (!rle_decode_indices(prep->scratch, col->data_uncompressed,
                                (uint32_t)col->rows, col->dict_values,
                                prep->idx[k], error, cap))
          return 0;
        for (uint64_t i = 0; i < prg->rows; ++i)
          prep->feature[k][i] = map[prep->idx[k][i]];
      } else {
        snprintf(error, cap, "parquet: missing mapped decode for width %u",
                 width);
        return 0;
      }
    }
    parquet_prep_col *price = &prg->col[3];
    if (price->encoding != AIGEN_PARQUET_ENCODING_PLAIN) {
      snprintf(error, cap, "parquet: fused narrow scan needs plain price");
      return 0;
    }
    if (!decompress_data_fast(price, prep->scratch)) {
      snprintf(error, cap, "parquet: validated price decode failed");
      return 0;
    }
    aigen_parquet_q6_feature_batch batch;
    batch.rows = prg->rows;
    batch.ship_feature = prep->feature[0];
    batch.qty_feature = prep->feature[1];
    batch.disc_feature = prep->feature[2];
    batch.price = (const double *)(const void *)prep->scratch;
    kernels->scan(&batch, &total);
  }
  *result = total;
  return 1;
}

int aigen_parquet_scan_fused_narrow(
    aigen_parquet_prepared *prep, aigen_parquet_q6_narrow_fn kernel,
    const aigen_parquet_decode_table *decode, aigen_parquet_result *result,
    char *error, size_t cap) {
  if (!prep || !kernel || !decode || !result) {
    snprintf(error, cap, "parquet: invalid narrow scan arguments");
    return 0;
  }
  if (prep->strategy != AIGEN_PARQUET_STRATEGY_FUSED_DICT) {
    snprintf(error, cap, "parquet: prepared plan is not fused");
    return 0;
  }
  aigen_parquet_result total = {0, 0};
  for (uint32_t g = 0; g < prep->row_groups; ++g) {
    parquet_prep_rg *prg = &prep->rg[g];
    if (prg->skip)
      continue;
    for (unsigned k = 0; k < 3; ++k) {
      parquet_prep_col *col = &prg->col[k];
      if (!decompress_data_fast(col, prep->scratch)) {
        snprintf(error, cap, "parquet: validated page decode failed");
        return 0;
      }
      uint32_t width = col->bit_width;
      if (width == 0) {
        memset(prep->idx[k], 0, (size_t)prg->rows * prep->index_bytes[k]);
      } else if (width <= 16 && decode->column[k][width]) {
        decode->column[k][width](prep->scratch, (uint32_t)prg->rows,
                                 prep->idx[k]);
      } else if (width > 16 && prep->index_bytes[k] == 4) {
        if (!rle_decode_indices(prep->scratch, col->data_uncompressed,
                                (uint32_t)col->rows, col->dict_values,
                                prep->idx[k], error, cap))
          return 0;
      } else {
        snprintf(error, cap, "parquet: missing JIT decode for width %u", width);
        return 0;
      }
    }
    if (prg->col[3].encoding != AIGEN_PARQUET_ENCODING_PLAIN) {
      snprintf(error, cap, "parquet: fused narrow scan needs plain price");
      return 0;
    }
    if (!decompress_data_fast(&prg->col[3], prep->scratch)) {
      snprintf(error, cap, "parquet: validated price decode failed");
      return 0;
    }
    aigen_parquet_q6_narrow_batch batch;
    batch.rows = prg->rows;
    batch.ship_idx = prep->idx[0];
    batch.ship_mask = prg->col[0].ship_mask;
    batch.qty_idx = prep->idx[1];
    batch.qty_mask = prg->col[1].qty_mask;
    batch.disc_idx = prep->idx[2];
    batch.disc_mask = prg->col[2].disc_mask;
    batch.disc_weight = prg->col[2].disc_weight;
    batch.price = (const double *)(const void *)prep->scratch;
    if (!batch.ship_mask || !batch.qty_mask || !batch.disc_mask ||
        !batch.disc_weight) {
      snprintf(error, cap, "parquet: missing fused dictionary mask");
      return 0;
    }
    kernel(&batch, &total);
  }
  *result = total;
  return 1;
}

int aigen_parquet_scan_fused(aigen_parquet_prepared *prep,
                             aigen_parquet_q6_fn kernel,
                             aigen_parquet_result *result, char *error,
                             size_t cap) {
  if (!prep || !kernel || !result) {
    snprintf(error, cap, "parquet: invalid fused scan arguments");
    return 0;
  }
  if (prep->strategy != AIGEN_PARQUET_STRATEGY_FUSED_DICT) {
    snprintf(error, cap, "parquet: prepared plan is not fused");
    return 0;
  }
  aigen_parquet_result total = {0, 0};
  for (uint32_t g = 0; g < prep->row_groups; ++g) {
    parquet_prep_rg *prg = &prep->rg[g];
    if (prg->skip)
      continue;
    for (unsigned k = 0; k < 3; ++k) {
      parquet_prep_col *col = &prg->col[k];
      if (!decompress_data_fast(col, prep->scratch)) {
        snprintf(error, cap, "parquet: validated page decode failed");
        return 0;
      }
      if (!decode_indices(col, prep->scratch, prep->idx[k], error, cap))
        return 0;
    }
    parquet_prep_col *price = &prg->col[3];
    if (!decompress_data_fast(price, prep->scratch)) {
      snprintf(error, cap, "parquet: validated price decode failed");
      return 0;
    }
    aigen_parquet_q6_batch batch;
    batch.rows = prg->rows;
    batch.ship_idx = prep->idx[0];
    batch.ship_mask = prg->col[0].ship_mask;
    batch.qty_idx = prep->idx[1];
    batch.qty_mask = prg->col[1].qty_mask;
    batch.disc_idx = prep->idx[2];
    batch.disc_mask = prg->col[2].disc_mask;
    batch.disc_weight = prg->col[2].disc_weight;
    batch.price = (const double *)(const void *)prep->scratch;
    if (!batch.ship_mask || !batch.qty_mask || !batch.disc_mask ||
        !batch.disc_weight) {
      snprintf(error, cap, "parquet: missing fused dictionary mask");
      return 0;
    }
    kernel(&batch, &total);
  }
  *result = total;
  return 1;
}
