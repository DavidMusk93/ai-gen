#include "aigen_flow_codegen.h"
#include "jitkit_ir.h"
#include <limits.h>
#include <stddef.h>
#include <stdio.h>

typedef struct {
  LLVMContextRef c;
  LLVMModuleRef m;
  LLVMBuilderRef b;
  unsigned width[AIGEN_FLOW_COLUMNS];
  LLVMValueRef io, column[AIGEN_FLOW_COLUMNS];
} FlowGenerator;
static LLVMTypeRef it(FlowGenerator *g, unsigned bits) {
  return LLVMIntTypeInContext(g->c, bits);
}
static LLVMValueRef ci(FlowGenerator *g, uint64_t v) {
  return LLVMConstInt(it(g, 64), v, 0);
}
static LLVMValueRef field(FlowGenerator *g, size_t offset, LLVMTypeRef type) {
  LLVMValueRef ix = ci(g, offset);
  LLVMValueRef p = LLVMBuildInBoundsGEP2(g->b, it(g, 8), g->io, &ix, 1, "");
  return LLVMBuildBitCast(g->b, p, LLVMPointerType(type, 0), "");
}
static LLVMValueRef load_field(FlowGenerator *g, size_t offset,
                               LLVMTypeRef type) {
  return LLVMBuildLoad2(g->b, type, field(g, offset, type), "");
}
static LLVMValueRef column_value(FlowGenerator *g, unsigned c,
                                 LLVMValueRef row) {
  LLVMTypeRef t = it(g, g->width[c] * 8);
  LLVMValueRef p =
      LLVMBuildBitCast(g->b, g->column[c], LLVMPointerType(t, 0), "");
  p = LLVMBuildInBoundsGEP2(g->b, t, p, &row, 1, "");
  LLVMValueRef v = LLVMBuildLoad2(g->b, t, p, "encoded.column");
  LLVMSetAlignment(v, g->width[c]);
  if (g->width[c] == 8)
    return v;
  return LLVMBuildZExt(g->b, v, it(g, 64), "");
}
static void expressions(FlowGenerator *g, const aigen_flow_plan *p,
                        LLVMValueRef row, LLVMValueRef *v, LLVMValueRef *cols) {
  for (unsigned i = 0; i < p->nodes; ++i) {
    aigen_flow_node n = p->node[i];
    switch (n.op) {
    case FLOW_CONST:
      v[i] = ci(g, n.value);
      break;
    case FLOW_COLUMN:
      if (!cols[n.a])
        cols[n.a] = column_value(g, n.a, row);
      v[i] = cols[n.a];
      break;
    case FLOW_ADD:
      v[i] = LLVMBuildAdd(g->b, v[n.a], v[n.b], "expr.add");
      break;
    case FLOW_SUB:
      v[i] = LLVMBuildSub(g->b, v[n.a], v[n.b], "expr.sub");
      break;
    case FLOW_MUL:
      v[i] = LLVMBuildMul(g->b, v[n.a], v[n.b], "expr.mul");
      break;
    }
  }
}
static LLVMValueRef predicate(FlowGenerator *g, const aigen_flow_plan *p,
                              LLVMValueRef *v) {
  LLVMValueRef ok = LLVMConstInt(it(g, 1), 1, 0);
  const LLVMIntPredicate comparisons[] = {LLVMIntULT, LLVMIntULE, LLVMIntUGE};
  for (unsigned i = 0; i < p->predicates; ++i) {
    aigen_flow_pred q = p->predicate[i];
    LLVMValueRef test = LLVMBuildICmp(g->b, comparisons[q.cmp], v[q.node],
                                      ci(g, q.bound), "eligible");
    ok = LLVMBuildAnd(g->b, ok, test, "");
  }
  return ok;
}
static LLVMValueRef group_index(FlowGenerator *g, const aigen_flow_plan *p,
                                LLVMValueRef row, LLVMValueRef *cols) {
  LLVMValueRef index = ci(g, 0);
  for (unsigned i = 0; i < p->group_columns; ++i) {
    unsigned c = p->group_column[i];
    if (!cols[c])
      cols[c] = column_value(g, c, row);
    if (!i)
      index = cols[c];
    else
      index = LLVMBuildAdd(
          g->b,
          LLVMBuildMul(g->b, index, ci(g, p->group_domain[i]), "group.stride"),
          cols[c], "group.index");
  }
  return index;
}
static LLVMValueRef sum_pointer(FlowGenerator *g, LLVMValueRef group,
                                unsigned sum) {
  LLVMValueRef index =
      LLVMBuildAdd(g->b, LLVMBuildMul(g->b, group, ci(g, AIGEN_FLOW_SUMS), ""),
                   ci(g, sum), "");
  LLVMValueRef base = field(g, offsetof(aigen_flow_io, result.sum), it(g, 64));
  return LLVMBuildInBoundsGEP2(g->b, it(g, 64), base, &index, 1, "accumulator");
}
static LLVMValueRef packed_pointer(FlowGenerator *g, LLVMValueRef group,
                                   unsigned offset, LLVMTypeRef vec) {
  LLVMValueRef index =
      LLVMBuildMul(g->b, group, ci(g, AIGEN_FLOW_SUMS), "packed.index");
  if (offset)
    index = LLVMBuildAdd(g->b, index, ci(g, offset), "packed.offset");
  LLVMValueRef base = field(g, offsetof(aigen_flow_io, result.sum), it(g, 64));
  LLVMValueRef p = LLVMBuildInBoundsGEP2(g->b, it(g, 64), base, &index, 1,
                                         "packed.accumulator");
  return LLVMBuildBitCast(g->b, p, LLVMPointerType(vec, 0), "");
}
static LLVMValueRef splat_bool(FlowGenerator *g, LLVMValueRef ok,
                               unsigned width) {
  LLVMTypeRef mt = LLVMVectorType(it(g, 1), width);
  LLVMValueRef lane =
      LLVMBuildInsertElement(g->b, LLVMConstNull(mt), ok, ci(g, 0), "");
  LLVMValueRef indices[8];
  for (unsigned i = 0; i < width; ++i)
    indices[i] = LLVMConstInt(it(g, 32), 0, 0);
  return LLVMBuildShuffleVector(g->b, lane, LLVMGetUndef(mt),
                                LLVMConstVector(indices, width), "packed.ok");
}
static LLVMValueRef function(FlowGenerator *g, const char *name) {
  LLVMTypeRef ptr = LLVMPointerType(it(g, 8), 0);
  LLVMTypeRef ft = LLVMFunctionType(LLVMVoidTypeInContext(g->c), &ptr, 1, 0);
  LLVMValueRef f = LLVMAddFunction(g->m, name, ft);
  g->io = LLVMGetParam(f, 0);
  return f;
}

static void aggregate(FlowGenerator *g, const aigen_flow_plan *p,
                      const aigen_flow_data *d, aigen_flow_strategy strategy);

static LLVMTypeRef vector64(FlowGenerator *g) {
  return LLVMVectorType(it(g, 64), AIGEN_FLOW_VECTOR_LANES);
}
static LLVMValueRef splat64(FlowGenerator *g, uint64_t value) {
  LLVMValueRef lanes[AIGEN_FLOW_VECTOR_LANES];
  for (unsigned i = 0; i < AIGEN_FLOW_VECTOR_LANES; ++i)
    lanes[i] = ci(g, value);
  return LLVMConstVector(lanes, AIGEN_FLOW_VECTOR_LANES);
}
static LLVMValueRef splat_mask(FlowGenerator *g, int value) {
  LLVMValueRef lane = LLVMConstInt(it(g, 1), value ? 1 : 0, 0);
  LLVMValueRef lanes[AIGEN_FLOW_VECTOR_LANES];
  for (unsigned i = 0; i < AIGEN_FLOW_VECTOR_LANES; ++i)
    lanes[i] = lane;
  return LLVMConstVector(lanes, AIGEN_FLOW_VECTOR_LANES);
}
static LLVMValueRef column_vector(FlowGenerator *g, unsigned c,
                                  LLVMValueRef row) {
  unsigned bytes = g->width[c];
  LLVMTypeRef lane = it(g, bytes * 8);
  LLVMTypeRef vt = LLVMVectorType(lane, AIGEN_FLOW_VECTOR_LANES);
  LLVMValueRef offset = LLVMBuildMul(g->b, row, ci(g, bytes), "vector.byte");
  LLVMValueRef p =
      LLVMBuildInBoundsGEP2(g->b, it(g, 8), g->column[c], &offset, 1, "");
  p = LLVMBuildBitCast(g->b, p, LLVMPointerType(vt, 0), "");
  LLVMValueRef v = LLVMBuildLoad2(g->b, vt, p, "vector.column");
  LLVMSetAlignment(v, bytes);
  if (bytes == 8)
    return v;
  return LLVMBuildZExt(g->b, v, vector64(g), "");
}
static void mark_node(const aigen_flow_plan *p, unsigned node, unsigned *need) {
  if (need[node])
    return;
  need[node] = 1;
  aigen_flow_node n = p->node[node];
  if (n.op == FLOW_ADD || n.op == FLOW_SUB || n.op == FLOW_MUL) {
    mark_node(p, n.a, need);
    mark_node(p, n.b, need);
  }
}
static LLVMValueRef vector_multiply(FlowGenerator *g, LLVMValueRef a,
                                    LLVMValueRef b, int narrow) {
  if (!narrow)
    return LLVMBuildMul(g->b, a, b, "expr.mul");
  LLVMTypeRef v32 = LLVMVectorType(it(g, 32), AIGEN_FLOW_VECTOR_LANES);
  LLVMValueRef left = LLVMBuildTrunc(g->b, a, v32, "expr.mul32.left");
  LLVMValueRef right = LLVMBuildTrunc(g->b, b, v32, "expr.mul32.right");
  LLVMValueRef product = LLVMBuildMul(g->b, left, right, "expr.mul32");
  return LLVMBuildZExt(g->b, product, vector64(g), "expr.mul32.wide");
}
static void vector_expressions(FlowGenerator *g, const aigen_flow_plan *p,
                               LLVMValueRef row, LLVMValueRef *v,
                               LLVMValueRef *cols, const unsigned *need,
                               const uint64_t *node_hi, int narrow_mul) {
  for (unsigned i = 0; i < p->nodes; ++i) {
    if (!need[i])
      continue;
    aigen_flow_node n = p->node[i];
    switch (n.op) {
    case FLOW_CONST:
      v[i] = splat64(g, n.value);
      break;
    case FLOW_COLUMN:
      if (!cols[n.a])
        cols[n.a] = column_vector(g, n.a, row);
      v[i] = cols[n.a];
      break;
    case FLOW_ADD:
      v[i] = LLVMBuildAdd(g->b, v[n.a], v[n.b], "expr.add");
      break;
    case FLOW_SUB:
      v[i] = LLVMBuildSub(g->b, v[n.a], v[n.b], "expr.sub");
      break;
    case FLOW_MUL:
      v[i] = vector_multiply(g, v[n.a], v[n.b],
                             narrow_mul && node_hi && node_hi[i] <= UINT32_MAX);
      break;
    }
  }
}
static LLVMValueRef vector_predicate(FlowGenerator *g, const aigen_flow_plan *p,
                                     LLVMValueRef *v) {
  LLVMValueRef ok = NULL;
  const LLVMIntPredicate comparisons[] = {LLVMIntULT, LLVMIntULE, LLVMIntUGE};
  for (unsigned i = 0; i < p->predicates; ++i) {
    aigen_flow_pred q = p->predicate[i];
    LLVMValueRef test = LLVMBuildICmp(g->b, comparisons[q.cmp], v[q.node],
                                      splat64(g, q.bound), "eligible.vector");
    ok = ok ? LLVMBuildAnd(g->b, ok, test, "") : test;
  }
  return ok ? ok : splat_mask(g, 1);
}
static LLVMValueRef vector_group_index(FlowGenerator *g,
                                       const aigen_flow_plan *p,
                                       LLVMValueRef row, LLVMValueRef *cols) {
  LLVMValueRef index = splat64(g, 0);
  for (unsigned i = 0; i < p->group_columns; ++i) {
    unsigned c = p->group_column[i];
    if (!cols[c])
      cols[c] = column_vector(g, c, row);
    if (!i)
      index = cols[c];
    else
      index =
          LLVMBuildAdd(g->b,
                       LLVMBuildMul(g->b, index, splat64(g, p->group_domain[i]),
                                    "group.stride"),
                       cols[c], "group.index");
  }
  return index;
}
static LLVMValueRef vector_reduce(FlowGenerator *g, LLVMValueRef vec) {
  LLVMValueRef sum = LLVMBuildExtractElement(g->b, vec, ci(g, 0), "");
  for (unsigned i = 1; i < AIGEN_FLOW_VECTOR_LANES; ++i)
    sum = LLVMBuildAdd(g->b, sum,
                       LLVMBuildExtractElement(g->b, vec, ci(g, i), ""),
                       "vector.reduce");
  return sum;
}

static unsigned collect_groups(const aigen_flow_plan *p,
                               const aigen_flow_data *d,
                               const unsigned *width, unsigned *groups) {
  unsigned mask = 0;
  if (p->group_columns == 2 && width[p->group_column[0]] == 1 &&
      width[p->group_column[1]] == 1) {
    const uint8_t *a = d->column[p->group_column[0]];
    const uint8_t *b = d->column[p->group_column[1]];
    unsigned dom = p->group_domain[1];
    for (uint64_t r = 0; r < d->rows; ++r)
      mask |= 1u << (a[r] * dom + b[r]);
  } else {
    for (uint64_t r = 0; r < d->rows; ++r) {
      unsigned group = 0;
      for (unsigned i = 0; i < p->group_columns; ++i)
        group = group * p->group_domain[i] +
                (unsigned)aigen_flow_value(d, p->group_column[i], r);
      mask |= 1u << group;
    }
  }
  if (p->group_columns == 0 && d->rows)
    mask = 1;
  unsigned count = 0;
  for (unsigned group = 0; group < p->groups; ++group)
    if (mask & (1u << group))
      groups[count++] = group;
  return count;
}

static int vector_strategy(aigen_flow_strategy strategy) {
  return strategy == FLOW_VECTOR || strategy == FLOW_VECTOR_BASE ||
         strategy == FLOW_VECTOR_PACK || strategy == FLOW_VECTOR_MASK8 ||
         strategy == FLOW_VECTOR_UNROLL || strategy == FLOW_VECTOR_MUL32 ||
         strategy == FLOW_VECTOR_SINGLEPACK;
}

static LLVMValueRef splat8(FlowGenerator *g, unsigned value) {
  LLVMTypeRef t = it(g, 8);
  LLVMValueRef lanes[8];
  for (unsigned i = 0; i < 8; ++i)
    lanes[i] = LLVMConstInt(t, value, 0);
  return LLVMConstVector(lanes, 8);
}

static LLVMValueRef column_vector8(FlowGenerator *g, unsigned c,
                                   LLVMValueRef row) {
  LLVMTypeRef vt = LLVMVectorType(it(g, 8), 8);
  LLVMValueRef p =
      LLVMBuildInBoundsGEP2(g->b, it(g, 8), g->column[c], &row, 1, "");
  p = LLVMBuildBitCast(g->b, p, LLVMPointerType(vt, 0), "");
  LLVMValueRef v = LLVMBuildLoad2(g->b, vt, p, "vector.group8");
  LLVMSetAlignment(v, 1);
  return v;
}

static int vector_mask8_ok(const aigen_flow_plan *p, const unsigned *width) {
  if (!p->group_columns || p->group_columns > 2 || p->groups > 256)
    return 0;
  for (unsigned i = 0; i < p->group_columns; ++i)
    if (width[p->group_column[i]] != 1)
      return 0;
  return 1;
}

static LLVMValueRef vector_group_index8(FlowGenerator *g,
                                        const aigen_flow_plan *p,
                                        LLVMValueRef row) {
  LLVMValueRef index = splat8(g, 0);
  for (unsigned i = 0; i < p->group_columns; ++i) {
    LLVMValueRef v = column_vector8(g, p->group_column[i], row);
    if (!i) {
      index = v;
    } else {
      unsigned domain = p->group_domain[i];
      LLVMValueRef scaled;
      if ((domain & (domain - 1)) == 0) {
        unsigned shift = 0;
        while ((1u << shift) < domain)
          ++shift;
        scaled = LLVMBuildShl(g->b, index, splat8(g, shift), "group.stride8");
      } else {
        scaled = LLVMBuildMul(g->b, index, splat8(g, domain), "group.stride8");
      }
      index = LLVMBuildAdd(g->b, scaled, v, "group.index8");
    }
  }
  return index;
}

static int flow_node_ranges(const aigen_flow_plan *p, const aigen_flow_data *d,
                            uint64_t lo[AIGEN_FLOW_NODES],
                            uint64_t hi[AIGEN_FLOW_NODES]) {
  for (unsigned i = 0; i < p->nodes; ++i) {
    aigen_flow_node n = p->node[i];
    switch (n.op) {
    case FLOW_CONST:
      lo[i] = hi[i] = n.value;
      break;
    case FLOW_COLUMN:
      if (n.a >= AIGEN_FLOW_COLUMNS)
        return 0;
      lo[i] = d->range[n.a].min;
      hi[i] = d->range[n.a].max;
      break;
    case FLOW_ADD:
      lo[i] = lo[n.a] + lo[n.b];
      hi[i] = hi[n.a] + hi[n.b];
      break;
    case FLOW_SUB:
      lo[i] = lo[n.a] - hi[n.b];
      hi[i] = hi[n.a] - lo[n.b];
      break;
    case FLOW_MUL:
      lo[i] = lo[n.a] * lo[n.b];
      hi[i] = hi[n.a] * hi[n.b];
      break;
    }
  }
  return 1;
}

static int vector_sum_fits_u32(const aigen_flow_plan *p,
                               const aigen_flow_data *d, unsigned index,
                               const uint64_t hi[AIGEN_FLOW_NODES],
                               int batch_bound) {
  uint64_t maximum = hi[p->sum[index]];
  if (maximum > UINT32_MAX)
    return 0;
  uint64_t rows = d->rows;
  if (batch_bound) {
    if (rows > AIGEN_FLOW_BATCH)
      rows = AIGEN_FLOW_BATCH;
    rows = (rows + AIGEN_FLOW_VECTOR_LANES - 1) / AIGEN_FLOW_VECTOR_LANES;
  }
  if (maximum && rows > UINT32_MAX / maximum)
    return 0;
  return 1;
}

#define FLOW_VECTOR_SINGLE UINT_MAX
typedef struct {
  unsigned low, high;
} FlowVectorAtom;

static unsigned vector_atoms(const aigen_flow_plan *p, const aigen_flow_data *d,
                             unsigned base, unsigned width,
                             const uint64_t hi[AIGEN_FLOW_NODES], int pack,
                             int multipack, FlowVectorAtom *atoms) {
  int fits[8] = {0};
  int used[8] = {0};
  unsigned count = 0;
  if (pack) {
    for (unsigned i = 0; i < width; ++i)
      fits[i] = vector_sum_fits_u32(p, d, base + i, hi, multipack);
    if (multipack) {
      for (unsigned i = 0; i < width; ++i) {
        if (!fits[i] || used[i] ||
            p->node[p->sum[base + i]].op != FLOW_CONST)
          continue;
        for (unsigned j = 0; j < width; ++j) {
          if (j != i && fits[j] && !used[j]) {
            atoms[count++] = (FlowVectorAtom){j, i};
            used[i] = used[j] = 1;
            break;
          }
        }
      }
      for (unsigned i = 0; i < width; ++i) {
        if (!fits[i] || used[i])
          continue;
        for (unsigned j = i + 1; j < width; ++j) {
          if (fits[j] && !used[j]) {
            atoms[count++] = (FlowVectorAtom){i, j};
            used[i] = used[j] = 1;
            break;
          }
        }
      }
    } else {
      int high = -1, low = -1;
      for (unsigned i = 0; i < width; ++i) {
        if (!fits[i] || p->node[p->sum[base + i]].op != FLOW_CONST)
          continue;
        for (unsigned j = 0; j < width; ++j) {
          if (j != i && fits[j]) {
            high = (int)i;
            low = (int)j;
            break;
          }
        }
        if (high >= 0)
          break;
      }
      if (high < 0) {
        for (unsigned i = 0; i < width && high < 0; ++i) {
          if (!fits[i])
            continue;
          for (unsigned j = i + 1; j < width; ++j) {
            if (fits[j]) {
              low = (int)i;
              high = (int)j;
              break;
            }
          }
        }
      }
      if (high >= 0) {
        atoms[count++] = (FlowVectorAtom){(unsigned)low, (unsigned)high};
        used[low] = used[high] = 1;
      }
    }
  }
  for (unsigned i = 0; i < width; ++i)
    if (!used[i])
      atoms[count++] = (FlowVectorAtom){i, FLOW_VECTOR_SINGLE};
  return count;
}

static void add_sum_value(FlowGenerator *g, unsigned group, unsigned sum,
                          LLVMValueRef value) {
  LLVMValueRef dest = sum_pointer(g, ci(g, group), sum);
  LLVMValueRef old = LLVMBuildLoad2(g->b, it(g, 64), dest, "");
  LLVMBuildStore(g->b, LLVMBuildAdd(g->b, old, value, "vector.result"), dest);
}

static void aggregate_vector(FlowGenerator *g, const aigen_flow_plan *p,
                             const aigen_flow_data *d,
                             aigen_flow_strategy strategy) {
  int dynamic = strategy == FLOW_VECTOR;
  int singlepack = strategy == FLOW_VECTOR_SINGLEPACK;
  int multipack = dynamic;
  int enable_pack =
      strategy == FLOW_VECTOR_PACK || dynamic || singlepack;
  int enable_mask8 = strategy == FLOW_VECTOR_MASK8;
  int enable_unroll = strategy == FLOW_VECTOR_UNROLL;
  int enable_mul32 =
      strategy == FLOW_VECTOR_MUL32 || dynamic || singlepack;
  int use_mask8 = enable_mask8 && vector_mask8_ok(p, g->width);
  uint64_t node_lo[AIGEN_FLOW_NODES], node_hi[AIGEN_FLOW_NODES];
  int ranges_ok = flow_node_ranges(p, d, node_lo, node_hi);
  LLVMValueRef f = function(g, "flow_aggregate"), zero = ci(g, 0);
  LLVMTypeRef ptr = LLVMPointerType(it(g, 8), 0);
  LLVMPositionBuilderAtEnd(g->b,
                           LLVMAppendBasicBlockInContext(g->c, f, "entry"));
  LLVMValueRef n = load_field(g, offsetof(aigen_flow_io, rows), it(g, 64));
  for (unsigned c = 0; c < AIGEN_FLOW_COLUMNS; ++c)
    g->column[c] =
        load_field(g, offsetof(aigen_flow_io, input) + c * sizeof(void *), ptr);
  LLVMValueRef zero_vec = LLVMConstNull(vector64(g));
  LLVMValueRef vector_full = NULL;
  unsigned groups[8] = {0};
  unsigned ngroups = collect_groups(p, d, g->width, groups);
  if (ngroups) {
    unsigned chunk = 24 / ngroups;
    if (chunk < 1)
      chunk = 1;
    if (chunk > p->sums)
      chunk = p->sums;
    unsigned chunk_count = (p->sums + chunk - 1) / chunk;
    for (unsigned base = 0; base < p->sums; base += chunk) {
      unsigned width = p->sums - base < chunk ? p->sums - base : chunk;
      FlowVectorAtom atoms[8];
      unsigned atom_count =
          vector_atoms(p, d, base, width, node_hi,
                       enable_pack && ranges_ok, multipack, atoms);
      unsigned unit = ngroups * atom_count;
      unsigned unroll = 1;
      if (enable_unroll && unit && chunk_count == 1) {
        unroll = 24 / unit;
        if (unroll > 4)
          unroll = 4;
        if (unroll < 1)
          unroll = 1;
      }
      unsigned step = AIGEN_FLOW_VECTOR_LANES * unroll;
      unsigned need[AIGEN_FLOW_NODES] = {0};
      for (unsigned s = 0; s < width; ++s)
        mark_node(p, p->sum[base + s], need);
      for (unsigned i = 0; i < p->predicates; ++i)
        mark_node(p, p->predicate[i].node, need);
      LLVMValueRef vector_groups =
          LLVMBuildUDiv(g->b, n, ci(g, step), "vector.groups");
      LLVMValueRef full =
          LLVMBuildMul(g->b, vector_groups, ci(g, step), "vector.count");
      vector_full = full;
      LLVMBasicBlockRef pre = LLVMGetInsertBlock(g->b);
      LLVMBasicBlockRef vloop =
          LLVMAppendBasicBlockInContext(g->c, f, "vector.loop");
      LLVMBasicBlockRef vdone =
          LLVMAppendBasicBlockInContext(g->c, f, "vector.done");
      LLVMBuildCondBr(g->b,
                      LLVMBuildICmp(g->b, LLVMIntNE, full, zero, "vector.any"),
                      vloop, vdone);
      LLVMPositionBuilderAtEnd(g->b, vloop);
      LLVMValueRef row = LLVMBuildPhi(g->b, it(g, 64), "row.index");
      LLVMAddIncoming(row, &zero, &pre, 1);
      LLVMValueRef accum[4][8][8] = {{{0}}}, next_accum[4][8][8] = {{{0}}};
      for (unsigned u = 0; u < unroll; ++u)
        for (unsigned gi = 0; gi < ngroups; ++gi)
          for (unsigned a = 0; a < atom_count; ++a) {
            accum[u][gi][a] = LLVMBuildPhi(g->b, vector64(g), "vector.sum");
            LLVMAddIncoming(accum[u][gi][a], &zero_vec, &pre, 1);
          }
      for (unsigned u = 0; u < unroll; ++u) {
        LLVMValueRef row_u =
            u ? LLVMBuildAdd(g->b, row, ci(g, u * AIGEN_FLOW_VECTOR_LANES),
                             "row.unroll")
              : row;
        LLVMValueRef v[AIGEN_FLOW_NODES] = {0}, cols[AIGEN_FLOW_COLUMNS] = {0};
        vector_expressions(g, p, row_u, v, cols, need,
                           ranges_ok ? node_hi : NULL, enable_mul32);
        LLVMValueRef ok = vector_predicate(g, p, v);
        LLVMValueRef index = NULL, index8 = NULL;
        if (ngroups > 1) {
          if (use_mask8)
            index8 = vector_group_index8(g, p, row_u);
          else
            index = vector_group_index(g, p, row_u, cols);
        }
        for (unsigned gi = 0; gi < ngroups; ++gi) {
          unsigned group = groups[gi];
          LLVMValueRef active;
          if (ngroups == 1) {
            active = ok;
          } else if (use_mask8) {
            LLVMValueRef same = LLVMBuildICmp(
                g->b, LLVMIntEQ, index8, splat8(g, group), "vector.group8");
            active =
                LLVMBuildAnd(g->b, ok, same,
                             gi == 0 ? "vector.active" : "vector.group.active");
          } else {
            LLVMValueRef same = LLVMBuildICmp(
                g->b, LLVMIntEQ, index, splat64(g, group), "vector.group");
            active =
                LLVMBuildAnd(g->b, ok, same,
                             gi == 0 ? "vector.active" : "vector.group.active");
          }
          for (unsigned a = 0; a < atom_count; ++a) {
            FlowVectorAtom atom = atoms[a];
            LLVMValueRef atom_value;
            if (atom.high == FLOW_VECTOR_SINGLE) {
              atom_value = v[p->sum[base + atom.low]];
            } else {
              LLVMValueRef lo = v[p->sum[base + atom.low]];
              LLVMValueRef hi_value = v[p->sum[base + atom.high]];
              LLVMValueRef shifted = LLVMBuildShl(
                  g->b, hi_value, splat64(g, 32), "vector.pack.hi");
              atom_value = LLVMBuildOr(g->b, shifted, lo, "vector.pack");
            }
            next_accum[u][gi][a] =
                jitkit_ir_masked_add(g->b, active, accum[u][gi][a], atom_value);
            LLVMAddIncoming(accum[u][gi][a], &next_accum[u][gi][a], &vloop, 1);
          }
        }
      }
      LLVMValueRef next = LLVMBuildAdd(g->b, row, ci(g, step), "row.step");
      LLVMAddIncoming(row, &next, &vloop, 1);
      LLVMBuildCondBr(g->b, LLVMBuildICmp(g->b, LLVMIntULT, next, full, ""),
                      vloop, vdone);
      LLVMPositionBuilderAtEnd(g->b, vdone);
      LLVMValueRef final[4][8][8] = {{{0}}};
      for (unsigned u = 0; u < unroll; ++u)
        for (unsigned gi = 0; gi < ngroups; ++gi)
          for (unsigned a = 0; a < atom_count; ++a) {
            final[u][gi][a] = LLVMBuildPhi(g->b, vector64(g), "vector.final");
            LLVMAddIncoming(final[u][gi][a], &zero_vec, &pre, 1);
            LLVMAddIncoming(final[u][gi][a], &next_accum[u][gi][a], &vloop, 1);
          }
      for (unsigned gi = 0; gi < ngroups; ++gi)
        for (unsigned a = 0; a < atom_count; ++a) {
          LLVMValueRef combined = final[0][gi][a];
          for (unsigned u = 1; u < unroll; ++u)
            combined =
                LLVMBuildAdd(g->b, combined, final[u][gi][a], "vector.sum");
          FlowVectorAtom atom = atoms[a];
          if (atom.high == FLOW_VECTOR_SINGLE) {
            LLVMValueRef reduced = vector_reduce(g, combined);
            add_sum_value(g, groups[gi], base + atom.low, reduced);
          } else if (multipack) {
            LLVMValueRef lo_vec = LLVMBuildAnd(
                g->b, combined, splat64(g, UINT32_MAX), "vector.pack.lo");
            LLVMValueRef hi_vec = LLVMBuildLShr(
                g->b, combined, splat64(g, 32), "vector.pack.hi");
            LLVMValueRef lo = vector_reduce(g, lo_vec);
            LLVMValueRef hi_value = vector_reduce(g, hi_vec);
            add_sum_value(g, groups[gi], base + atom.low, lo);
            add_sum_value(g, groups[gi], base + atom.high, hi_value);
          } else {
            LLVMValueRef reduced = vector_reduce(g, combined);
            LLVMValueRef lo =
                LLVMBuildAnd(g->b, reduced, ci(g, UINT32_MAX), "vector.pack.lo");
            LLVMValueRef hi_value =
                LLVMBuildLShr(g->b, reduced, ci(g, 32), "vector.pack.hi");
            add_sum_value(g, groups[gi], base + atom.low, lo);
            add_sum_value(g, groups[gi], base + atom.high, hi_value);
          }
        }
    }
  }
  if (!vector_full) {
    LLVMValueRef vector_groups =
        LLVMBuildUDiv(g->b, n, ci(g, AIGEN_FLOW_VECTOR_LANES), "vector.groups");
    vector_full = LLVMBuildMul(g->b, vector_groups,
                               ci(g, AIGEN_FLOW_VECTOR_LANES), "vector.count");
  }
  LLVMBasicBlockRef tpre = LLVMGetInsertBlock(g->b);
  LLVMBasicBlockRef tloop = LLVMAppendBasicBlockInContext(g->c, f, "tail.loop");
  LLVMBasicBlockRef tdone = LLVMAppendBasicBlockInContext(g->c, f, "tail.done");
  LLVMBuildCondBr(g->b,
                  LLVMBuildICmp(g->b, LLVMIntULT, vector_full, n, "tail.any"),
                  tloop, tdone);
  LLVMPositionBuilderAtEnd(g->b, tloop);
  LLVMValueRef tail = LLVMBuildPhi(g->b, it(g, 64), "tail.index");
  LLVMAddIncoming(tail, &vector_full, &tpre, 1);
  LLVMValueRef tv[AIGEN_FLOW_NODES], tcols[AIGEN_FLOW_COLUMNS] = {0};
  expressions(g, p, tail, tv, tcols);
  LLVMValueRef tok = predicate(g, p, tv);
  LLVMValueRef tindex = group_index(g, p, tail, tcols);
  for (unsigned s = 0; s < p->sums; ++s) {
    LLVMValueRef dest = sum_pointer(g, tindex, s);
    LLVMValueRef old = LLVMBuildLoad2(g->b, it(g, 64), dest, "old.sum");
    LLVMValueRef add =
        LLVMBuildSelect(g->b, tok, tv[p->sum[s]], zero, "selected.atom");
    LLVMBuildStore(g->b, LLVMBuildAdd(g->b, old, add, "next.sum"), dest);
  }
  LLVMValueRef tnext = LLVMBuildAdd(g->b, tail, ci(g, 1), "tail.next");
  LLVMAddIncoming(tail, &tnext, &tloop, 1);
  LLVMBuildCondBr(g->b, LLVMBuildICmp(g->b, LLVMIntULT, tnext, n, ""), tloop,
                  tdone);
  LLVMPositionBuilderAtEnd(g->b, tdone);
  LLVMBuildRetVoid(g->b);
}

static void aggregate(FlowGenerator *g, const aigen_flow_plan *p,
                      const aigen_flow_data *d, aigen_flow_strategy strategy) {
  if (vector_strategy(strategy)) {
    aggregate_vector(g, p, d, strategy);
    return;
  }
  LLVMValueRef f = function(g, "flow_aggregate"), zero = ci(g, 0);
  LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(g->c, f, "entry");
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(g->c, f, "row");
  LLVMBasicBlockRef done = LLVMAppendBasicBlockInContext(g->c, f, "done");
  LLVMPositionBuilderAtEnd(g->b, entry);
  LLVMValueRef n = load_field(g, offsetof(aigen_flow_io, rows), it(g, 64));
  LLVMTypeRef ptr = LLVMPointerType(it(g, 8), 0);
  for (unsigned c = 0; c < AIGEN_FLOW_COLUMNS; ++c)
    g->column[c] =
        load_field(g, offsetof(aigen_flow_io, input) + c * sizeof(void *), ptr);
  LLVMValueRef initial[8][8] = {{0}}, accum[8][8] = {{0}},
               next_accum[8][8] = {{0}};
  if (strategy == FLOW_MASKED)
    for (unsigned group = 0; group < p->groups; ++group)
      for (unsigned s = 0; s < p->sums; ++s)
        initial[group][s] = LLVMBuildLoad2(
            g->b, it(g, 64), sum_pointer(g, ci(g, group), s), "initial");
  LLVMBuildCondBr(g->b, LLVMBuildICmp(g->b, LLVMIntNE, n, zero, ""), loop,
                  done);
  LLVMPositionBuilderAtEnd(g->b, loop);
  LLVMValueRef row = LLVMBuildPhi(g->b, it(g, 64), "row.index");
  LLVMAddIncoming(row, &zero, &entry, 1);
  if (strategy == FLOW_MASKED)
    for (unsigned group = 0; group < p->groups; ++group)
      for (unsigned s = 0; s < p->sums; ++s) {
        accum[group][s] = LLVMBuildPhi(g->b, it(g, 64), "group.sum");
        LLVMAddIncoming(accum[group][s], &initial[group][s], &entry, 1);
      }
  LLVMValueRef v[AIGEN_FLOW_NODES], cols[AIGEN_FLOW_COLUMNS] = {0};
  expressions(g, p, row, v, cols);
  LLVMValueRef ok = predicate(g, p, v), index = group_index(g, p, row, cols);
  if (strategy == FLOW_DIRECT)
    for (unsigned s = 0; s < p->sums; ++s) {
      LLVMValueRef dest = sum_pointer(g, index, s);
      LLVMValueRef old = LLVMBuildLoad2(g->b, it(g, 64), dest, "old.sum");
      LLVMValueRef add =
          LLVMBuildSelect(g->b, ok, v[p->sum[s]], zero, "selected.atom");
      LLVMBuildStore(g->b, LLVMBuildAdd(g->b, old, add, "next.sum"), dest);
    }
  if (strategy == FLOW_PACKED)
    for (unsigned base = 0; base < p->sums;) {
      unsigned remaining = p->sums - base;
      unsigned width = remaining >= 4 ? 4 : (remaining >= 2 ? 2 : 1);
      if (width == 1) {
        LLVMValueRef dest = sum_pointer(g, index, base);
        LLVMValueRef old = LLVMBuildLoad2(g->b, it(g, 64), dest, "packed.old");
        LLVMValueRef add =
            LLVMBuildSelect(g->b, ok, v[p->sum[base]], zero, "selected.atom");
        LLVMBuildStore(g->b, LLVMBuildAdd(g->b, old, add, "packed.sum"), dest);
      } else {
        LLVMTypeRef vec = LLVMVectorType(it(g, 64), width);
        LLVMValueRef atoms = LLVMConstNull(vec);
        for (unsigned lane = 0; lane < width; ++lane) {
          unsigned s = base + lane;
          LLVMValueRef atom = s < p->sums ? v[p->sum[s]] : zero;
          const char *name =
              s == 0 ? "packed.lane"
                     : (s + 1 == p->sums ? "packed.atoms" : "packed.atom");
          atoms = LLVMBuildInsertElement(g->b, atoms, atom, ci(g, lane), name);
        }
        LLVMValueRef selected =
            LLVMBuildSelect(g->b, splat_bool(g, ok, width), atoms,
                            LLVMConstNull(vec), "packed.selected");
        LLVMValueRef dest = packed_pointer(g, index, base, vec);
        LLVMValueRef old = LLVMBuildLoad2(g->b, vec, dest, "packed.old");
        LLVMSetAlignment(old, 8);
        LLVMValueRef sum = LLVMBuildAdd(g->b, old, selected, "packed.sum");
        LLVMValueRef store = LLVMBuildStore(g->b, sum, dest);
        LLVMSetAlignment(store, 8);
      }
      base += width;
    }
  if (strategy == FLOW_MASKED)
    for (unsigned group = 0; group < p->groups; ++group) {
      LLVMValueRef mask = LLVMBuildAnd(
          g->b, ok,
          LLVMBuildICmp(g->b, LLVMIntEQ, index, ci(g, group), "group.mask"),
          "");
      for (unsigned s = 0; s < p->sums; ++s) {
        LLVMValueRef add =
            LLVMBuildSelect(g->b, mask, v[p->sum[s]], zero, "selected.atom");
        next_accum[group][s] =
            LLVMBuildAdd(g->b, accum[group][s], add, "next.sum");
        LLVMAddIncoming(accum[group][s], &next_accum[group][s], &loop, 1);
      }
    }
  LLVMValueRef next = LLVMBuildAdd(g->b, row, ci(g, 1), "row.next");
  LLVMAddIncoming(row, &next, &loop, 1);
  LLVMBuildCondBr(g->b, LLVMBuildICmp(g->b, LLVMIntULT, next, n, ""), loop,
                  done);
  LLVMPositionBuilderAtEnd(g->b, done);
  /* All PHIs precede stores: otherwise LLVM rejects the second group. */
  LLVMValueRef final[8][8] = {{0}};
  if (strategy == FLOW_MASKED)
    for (unsigned group = 0; group < p->groups; ++group)
      for (unsigned s = 0; s < p->sums; ++s) {
        final[group][s] = LLVMBuildPhi(g->b, it(g, 64), "final.sum");
        LLVMAddIncoming(final[group][s], &initial[group][s], &entry, 1);
        LLVMAddIncoming(final[group][s], &next_accum[group][s], &loop, 1);
      }
  if (strategy == FLOW_MASKED)
    for (unsigned group = 0; group < p->groups; ++group)
      for (unsigned s = 0; s < p->sums; ++s)
        LLVMBuildStore(g->b, final[group][s], sum_pointer(g, ci(g, group), s));
  LLVMBuildRetVoid(g->b);
}

static void finalize(FlowGenerator *g, const aigen_flow_plan *p) {
  LLVMValueRef f = function(g, "flow_finalize");
  LLVMPositionBuilderAtEnd(g->b,
                           LLVMAppendBasicBlockInContext(g->c, f, "entry"));
  LLVMTypeRef fp = LLVMDoubleTypeInContext(g->c);
  for (unsigned group = 0; group < p->groups; ++group)
    for (unsigned i = 0; i < p->means; ++i) {
      aigen_flow_mean m = p->mean[i];
      LLVMValueRef sum = LLVMBuildLoad2(
          g->b, it(g, 64), sum_pointer(g, ci(g, group), m.sum), "");
      LLVMValueRef count = LLVMBuildLoad2(
          g->b, it(g, 64), sum_pointer(g, ci(g, group), m.count), "");
      LLVMValueRef present =
          LLVMBuildICmp(g->b, LLVMIntNE, count, ci(g, 0), "present");
      LLVMValueRef safe =
          LLVMBuildSelect(g->b, present, count, ci(g, 1), "safe.count");
      LLVMValueRef mean =
          LLVMBuildFDiv(g->b, LLVMBuildUIToFP(g->b, sum, fp, ""),
                        LLVMBuildUIToFP(g->b, safe, fp, ""), "mean.count");
      mean = LLVMBuildFDiv(g->b, mean, LLVMConstReal(fp, (double)m.scale),
                           "mean.scale");
      mean = LLVMBuildSelect(g->b, present, mean, LLVMConstReal(fp, 0), "mean");
      size_t offset = offsetof(aigen_flow_io, result.mean) +
                      (group * AIGEN_FLOW_MEANS + i) * sizeof(double);
      LLVMBuildStore(g->b, mean, field(g, offset, fp));
    }
  LLVMBuildRetVoid(g->b);
}
LLVMModuleRef aigen_flow_codegen_layout(
    const aigen_flow_plan *p, const aigen_flow_data *d,
    const aigen_flow_layout *layout, aigen_flow_strategy strategy,
    LLVMContextRef c, char *error, size_t cap) {
  if (!aigen_flow_admit_layout(p, d, layout, error, cap))
    return NULL;
  if (strategy != FLOW_DIRECT && strategy != FLOW_MASKED &&
      strategy != FLOW_PACKED && !vector_strategy(strategy)) {
    snprintf(error, cap, "flow codegen: invalid accumulator strategy");
    return NULL;
  }
  FlowGenerator g = {0};
  g.c = c;
  for (unsigned column = 0; column < AIGEN_FLOW_COLUMNS; ++column)
    g.width[column] = layout ? layout->width[column]
                             : aigen_flow_width[column];
  g.m = LLVMModuleCreateWithNameInContext("flow_pipeline", c);
  g.b = LLVMCreateBuilderInContext(c);
  aggregate(&g, p, d, strategy);
  finalize(&g, p);
  LLVMDisposeBuilder(g.b);
  return g.m;
}

LLVMModuleRef aigen_flow_codegen(const aigen_flow_plan *p,
                                 const aigen_flow_data *d,
                                 aigen_flow_strategy strategy, LLVMContextRef c,
                                 char *error, size_t cap) {
  return aigen_flow_codegen_layout(p, d, NULL, strategy, c, error, cap);
}
