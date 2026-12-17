#include "aigen_q6_codegen.h"
#include <stddef.h>

typedef struct {
  LLVMContextRef c;
  LLVMModuleRef m;
  LLVMBuilderRef b;
  LLVMValueRef io;
} Q6Generator;

static LLVMTypeRef integer(Q6Generator *g, unsigned bits) {
  return LLVMIntTypeInContext(g->c, bits);
}
static LLVMValueRef constant(Q6Generator *g, uint64_t n) {
  return LLVMConstInt(integer(g, 64), n, 0);
}
static LLVMValueRef field(Q6Generator *g, size_t offset, LLVMTypeRef t) {
  LLVMValueRef index = constant(g, offset);
  LLVMValueRef p = LLVMBuildInBoundsGEP2(g->b, integer(g, 8), g->io, &index, 1, "");
  return LLVMBuildBitCast(g->b, p, LLVMPointerType(t, 0), "");
}
static LLVMValueRef load_field(Q6Generator *g, size_t offset, LLVMTypeRef t) {
  return LLVMBuildLoad2(g->b, t, field(g, offset, t), "");
}
static LLVMValueRef element(Q6Generator *g, LLVMValueRef p, unsigned bits,
                            LLVMValueRef row) {
  LLVMTypeRef t = integer(g, bits);
  p = LLVMBuildBitCast(g->b, p, LLVMPointerType(t, 0), "");
  return LLVMBuildInBoundsGEP2(g->b, t, p, &row, 1, "");
}
static LLVMValueRef compare(Q6Generator *g, LLVMIntPredicate pred,
                           LLVMValueRef value, uint32_t bound) {
  return LLVMBuildICmp(g->b, pred, value, constant(g, bound), "");
}

static void emit_loop(Q6Generator *g, const aigen_q6_plan *p, int decode,
                      int staged) {
  const unsigned encoded_bits[4] = {16, 8, 8, 32};
  const unsigned decoded_bits[4] = {32, 32, 64, 64};
  LLVMTypeRef i64 = integer(g, 64), ptr = LLVMPointerType(integer(g, 8), 0);
  LLVMTypeRef ft = LLVMFunctionType(LLVMVoidTypeInContext(g->c), &ptr, 1, 0);
  LLVMValueRef fn = LLVMAddFunction(g->m, decode ? "q6_decode" : "q6_aggregate", ft);
  g->io = LLVMGetParam(fn, 0);
  LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(g->c, fn, "entry");
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(g->c, fn, "row");
  LLVMBasicBlockRef done = LLVMAppendBasicBlockInContext(g->c, fn, "done");
  LLVMPositionBuilderAtEnd(g->b, entry);
  LLVMValueRef n = load_field(g, offsetof(aigen_q6_io, rows), i64);
  LLVMValueRef input[4], output[4], initial[2] = {0};
  for (unsigned c = 0; c < 4; ++c) {
    size_t offset = !decode && staged ? offsetof(aigen_q6_io, decoded) :
                                      offsetof(aigen_q6_io, input);
    input[c] = load_field(g, offset + c * sizeof(void *), ptr);
    if (decode) output[c] = load_field(g, offsetof(aigen_q6_io, decoded) +
                                      c * sizeof(void *), ptr);
  }
  if (!decode) for (unsigned c = 0; c < 2; ++c)
    initial[c] = load_field(g, offsetof(aigen_q6_io, result) + c * sizeof(uint64_t), i64);
  LLVMValueRef zero = constant(g, 0);
  LLVMBuildCondBr(g->b, LLVMBuildICmp(g->b, LLVMIntNE, n, zero, ""), loop, done);
  LLVMPositionBuilderAtEnd(g->b, loop);
  LLVMValueRef row = LLVMBuildPhi(g->b, i64, "index"), sum[2] = {0}, next_sum[2] = {0};
  LLVMAddIncoming(row, &zero, &entry, 1);
  if (!decode) for (unsigned c = 0; c < 2; ++c) {
    sum[c] = LLVMBuildPhi(g->b, i64, c ? "count" : "revenue");
    LLVMAddIncoming(sum[c], &initial[c], &entry, 1);
  }
  LLVMValueRef value[4];
  for (unsigned c = 0; c < 4; ++c) {
    unsigned bits = !decode && staged ? decoded_bits[c] : encoded_bits[c];
    value[c] = LLVMBuildLoad2(g->b, integer(g, bits), element(g, input[c], bits, row), "");
    LLVMSetAlignment(value[c], bits / 8);
    if (decode) {
      LLVMValueRef wide = LLVMBuildZExt(g->b, value[c], integer(g, decoded_bits[c]), "");
      LLVMBuildStore(g->b, wide, element(g, output[c], decoded_bits[c], row));
    } else if (bits < 64) value[c] = LLVMBuildZExt(g->b, value[c], i64, "");
  }
  if (!decode) {
    LLVMValueRef ok = compare(g, LLVMIntUGE, value[0], p->date_lo);
    ok = LLVMBuildAnd(g->b, ok, compare(g, LLVMIntULT, value[0], p->date_hi), "");
    ok = LLVMBuildAnd(g->b, ok, compare(g, LLVMIntULT, value[1], p->quantity_hi), "");
    ok = LLVMBuildAnd(g->b, ok, compare(g, LLVMIntUGE, value[2], p->discount_lo), "");
    ok = LLVMBuildAnd(g->b, ok, compare(g, LLVMIntULE, value[2], p->discount_hi), "");
    LLVMValueRef product = LLVMBuildMul(g->b, value[3], value[2], "decimal_atoms");
    next_sum[0] = LLVMBuildAdd(g->b, sum[0], LLVMBuildSelect(g->b, ok, product, zero, ""), "");
    next_sum[1] = LLVMBuildAdd(g->b, sum[1], LLVMBuildZExt(g->b, ok, i64, ""), "");
    for (unsigned c = 0; c < 2; ++c) LLVMAddIncoming(sum[c], &next_sum[c], &loop, 1);
  }
  LLVMValueRef next = LLVMBuildAdd(g->b, row, constant(g, 1), "next");
  LLVMAddIncoming(row, &next, &loop, 1);
  LLVMBuildCondBr(g->b, LLVMBuildICmp(g->b, LLVMIntULT, next, n, ""), loop, done);
  LLVMPositionBuilderAtEnd(g->b, done);
  LLVMValueRef results[2];
  if (!decode) for (unsigned c = 0; c < 2; ++c) {
    results[c] = LLVMBuildPhi(g->b, i64, "result");
    LLVMAddIncoming(results[c], &initial[c], &entry, 1);
    LLVMAddIncoming(results[c], &next_sum[c], &loop, 1);
  }
  if (!decode) for (unsigned c = 0; c < 2; ++c)
    LLVMBuildStore(g->b, results[c], field(g, offsetof(aigen_q6_io, result) + c * sizeof(uint64_t), i64));
  LLVMBuildRetVoid(g->b);
}

LLVMModuleRef aigen_q6_codegen(const aigen_q6_plan *p, int staged,
                             LLVMContextRef c, const char **error) {
  if (!aigen_q6_admit(p, 0) || (staged != 0 && staged != 1)) {
    *error = "invalid Q6 plan"; return NULL;
  }
  Q6Generator g = {c, LLVMModuleCreateWithNameInContext("q6_pipeline", c),
                   LLVMCreateBuilderInContext(c), NULL};
  if (staged) emit_loop(&g, p, 1, 1);
  emit_loop(&g, p, 0, staged);
  LLVMDisposeBuilder(g.b);
  *error = NULL;
  return g.m;
}
