#include "aigen_parquet_plan.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PLAN_LEN_MAX 16u
#define PLAN_LEN_BITS 4u
#define PLAN_KIND_BIT 4u
#define PLAN_PAYLOAD_MAX ((UINT32_C(1) << 27) - 1u)
#define PLAN_LITERAL_MAX 1024u

static int plan_push(uint32_t **ops, size_t *count, size_t *capacity,
                     size_t limit, uint32_t op, char *error, size_t cap) {
  if (*count == limit)
    return 0;
  if (*count == *capacity) {
    size_t next = *capacity ? *capacity * 2 : 1024;
    if (next > limit)
      next = limit;
    uint32_t *grown = realloc(*ops, next * sizeof *grown);
    if (!grown) {
      snprintf(error, cap, "parquet plan: allocation failed");
      return -1;
    }
    *ops = grown;
    *capacity = next;
  }
  (*ops)[(*count)++] = op;
  return 1;
}

int aigen_parquet_plan_build_snappy(const unsigned char *src, size_t src_len,
                                    size_t dst_len,
                                    aigen_parquet_decode_plan *out, char *error,
                                    size_t cap) {
  if (!out)
    return -1;
  memset(out, 0, sizeof *out);
  if (error && cap)
    error[0] = '\0';
  if (!src || !src_len || !dst_len || src_len > PLAN_PAYLOAD_MAX) {
    snprintf(error, cap, "parquet plan: invalid Snappy stream bounds");
    return -1;
  }
  size_t ipos = 0;
  uint64_t announced = 0;
  unsigned shift = 0;
  for (unsigned i = 0; i < 5; ++i) {
    if (ipos >= src_len) {
      snprintf(error, cap, "parquet plan: truncated Snappy length");
      return -1;
    }
    unsigned char b = src[ipos++];
    announced |= (uint64_t)(b & 0x7fu) << shift;
    if (!(b & 0x80u))
      break;
    shift += 7;
  }
  if (announced != dst_len) {
    snprintf(error, cap, "parquet plan: Snappy length mismatch");
    return -1;
  }
  size_t limit = dst_len / 4 + 1024;
  uint32_t *ops = NULL;
  size_t count = 0, capacity = 0;
  uint64_t opos = 0;
  while (ipos < src_len) {
    unsigned char tag = src[ipos++];
    unsigned kind = tag & 3u;
    if (kind == 0) {
      size_t len = tag >> 2;
      if (len < 60) {
        len += 1;
      } else {
        unsigned extra = (unsigned)len - 59;
        if (ipos + extra > src_len) {
          free(ops);
          snprintf(error, cap, "parquet plan: truncated literal length");
          return -1;
        }
        uint64_t n = 0;
        for (unsigned i = 0; i < extra; ++i)
          n |= (uint64_t)src[ipos + i] << (8 * i);
        ipos += extra;
        len = (size_t)n + 1;
      }
      if (ipos > src_len || len > src_len - ipos) {
        free(ops);
        snprintf(error, cap, "parquet plan: literal overruns stream");
        return -1;
      }
      if (len > PLAN_LITERAL_MAX) {
        free(ops);
        return 0;
      }
      size_t data = ipos;
      size_t left = len;
      while (left) {
        size_t take = left > PLAN_LEN_MAX ? PLAN_LEN_MAX : left;
        if (data > PLAN_PAYLOAD_MAX) {
          free(ops);
          return 0;
        }
        uint32_t op = (uint32_t)((take - 1u) | ((uint32_t)data << 5));
        int pushed = plan_push(&ops, &count, &capacity, limit, op, error, cap);
        if (pushed <= 0) {
          free(ops);
          return pushed;
        }
        data += take;
        left -= take;
      }
      ipos += len;
      opos += len;
    } else {
      size_t len, offset;
      if (kind == 1) {
        if (ipos >= src_len) {
          free(ops);
          snprintf(error, cap, "parquet plan: truncated copy1");
          return -1;
        }
        offset = (size_t)((tag & 0xe0u) << 3) | src[ipos++];
        len = 4 + ((tag >> 2) & 7u);
      } else if (kind == 2) {
        if (ipos + 2 > src_len) {
          free(ops);
          snprintf(error, cap, "parquet plan: truncated copy2");
          return -1;
        }
        offset = (size_t)src[ipos] | ((size_t)src[ipos + 1] << 8);
        ipos += 2;
        len = 1 + (tag >> 2);
      } else {
        if (ipos + 4 > src_len) {
          free(ops);
          snprintf(error, cap, "parquet plan: truncated copy4");
          return -1;
        }
        offset = (size_t)src[ipos] | ((size_t)src[ipos + 1] << 8) |
                 ((size_t)src[ipos + 2] << 16) |
                 ((size_t)src[ipos + 3] << 24);
        ipos += 4;
        len = 1 + (tag >> 2);
      }
      if (!offset || offset > opos || offset > PLAN_PAYLOAD_MAX) {
        free(ops);
        if (!offset || offset > opos) {
          snprintf(error, cap, "parquet plan: copy offset out of range");
          return -1;
        }
        return 0;
      }
      if (len > PLAN_LITERAL_MAX) {
        free(ops);
        return 0;
      }
      size_t left = len;
      while (left) {
        size_t take = left > PLAN_LEN_MAX ? PLAN_LEN_MAX : left;
        uint32_t op = (uint32_t)((take - 1u) | (1u << 4) |
                                 ((uint32_t)offset << 5));
        int pushed = plan_push(&ops, &count, &capacity, limit, op, error, cap);
        if (pushed <= 0) {
          free(ops);
          return pushed;
        }
        left -= take;
        opos += take;
      }
    }
  }
  if (ipos != src_len || opos != dst_len) {
    free(ops);
    snprintf(error, cap, "parquet plan: coverage mismatch");
    return -1;
  }
  if (count < dst_len / 8) {
    free(ops);
    return 0;
  }
  out->kind = AIGEN_PARQUET_PLAN_SNAPPY_OPS;
  out->ops = ops;
  out->count = (uint32_t)count;
  out->dst_len = dst_len;
  return 1;
}

int aigen_parquet_plan_run(const aigen_parquet_decode_plan *plan,
                           const unsigned char *src, unsigned char *dst) {
  if (!plan || plan->kind != AIGEN_PARQUET_PLAN_SNAPPY_OPS || !plan->ops ||
      !src || !dst)
    return 0;
  const uint32_t *op = plan->ops;
  const uint32_t *end = op + plan->count;
  unsigned char *out = dst;
  while (op < end) {
    uint32_t d = *op++;
    uint32_t len = (d & 15u) + 1u;
    uint32_t kind = (d >> 4) & 1u;
    uint32_t payload = d >> 5;
    const unsigned char *source =
        kind ? (out - (ptrdiff_t)payload) : (src + payload);
    if (__builtin_expect(kind & (uint32_t)(payload < 16u), 0)) {
      for (uint32_t i = 0; i < len; ++i)
        out[i] = out[i - (ptrdiff_t)payload];
      out += len;
      continue;
    }
    memcpy(out, source, 16);
    out += len;
  }
  return (size_t)(out - dst) == plan->dst_len;
}

void aigen_parquet_plan_free(aigen_parquet_decode_plan *plan) {
  if (!plan)
    return;
  free(plan->ops);
  memset(plan, 0, sizeof *plan);
}
