#include "aigen_flow_codegen.h"
#include <stddef.h>
#include <stdio.h>

typedef struct {
  LLVMContextRef c;
  LLVMModuleRef m;
  LLVMBuilderRef b;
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
  LLVMTypeRef t = it(g, aigen_flow_width[c] * 8);
  LLVMValueRef p =
      LLVMBuildBitCast(g->b, g->column[c], LLVMPointerType(t, 0), "");
  p = LLVMBuildInBoundsGEP2(g->b, t, p, &row, 1, "");
  LLVMValueRef v = LLVMBuildLoad2(g->b, t, p, "encoded.column");
  LLVMSetAlignment(v, aigen_flow_width[c]);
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
                      aigen_flow_strategy strategy) {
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
LLVMModuleRef aigen_flow_codegen(const aigen_flow_plan *p,
                                 const aigen_flow_data *d,
                                 aigen_flow_strategy strategy, LLVMContextRef c,
                                 char *error, size_t cap) {
  if (!aigen_flow_admit(p, d, error, cap))
    return NULL;
  if (strategy != FLOW_DIRECT && strategy != FLOW_MASKED &&
      strategy != FLOW_PACKED) {
    snprintf(error, cap, "flow codegen: invalid accumulator strategy");
    return NULL;
  }
  FlowGenerator g = {0};
  g.c = c;
  g.m = LLVMModuleCreateWithNameInContext("flow_pipeline", c);
  g.b = LLVMCreateBuilderInContext(c);
  aggregate(&g, p, strategy);
  finalize(&g, p);
  LLVMDisposeBuilder(g.b);
  return g.m;
}
