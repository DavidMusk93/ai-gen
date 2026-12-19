#include "aigen_parquet_codegen.h"
#include <stddef.h>
#include <stdio.h>

typedef struct {
  LLVMContextRef c;
  LLVMModuleRef m;
  LLVMBuilderRef b;
} ParquetGenerator;

static LLVMValueRef pq_int(ParquetGenerator *g, unsigned bits, uint64_t value) {
  return LLVMConstInt(LLVMIntTypeInContext(g->c, bits), value, 0);
}

static LLVMValueRef pq_field_ptr(ParquetGenerator *g, LLVMValueRef base,
                                 size_t offset, LLVMTypeRef pointed) {
  LLVMValueRef index = pq_int(g, 64, offset);
  LLVMValueRef raw = LLVMBuildInBoundsGEP2(
      g->b, LLVMInt8TypeInContext(g->c), base, &index, 1, "");
  return LLVMBuildBitCast(g->b, raw, LLVMPointerType(pointed, 0), "");
}

static LLVMValueRef pq_load_field(ParquetGenerator *g, LLVMValueRef base,
                                  size_t offset, LLVMTypeRef type) {
  return LLVMBuildLoad2(g->b, type, pq_field_ptr(g, base, offset, type), "");
}

static LLVMValueRef pq_load_pointer(ParquetGenerator *g, LLVMValueRef base,
                                    size_t offset, LLVMTypeRef element) {
  LLVMTypeRef void_ptr =
      LLVMPointerType(LLVMInt8TypeInContext(g->c), 0);
  LLVMValueRef raw = pq_load_field(g, base, offset, void_ptr);
  return LLVMBuildBitCast(g->b, raw, LLVMPointerType(element, 0), "");
}

static LLVMValueRef pq_indexed(ParquetGenerator *g, LLVMValueRef pointer,
                               LLVMTypeRef type, LLVMValueRef index,
                               const char *name) {
  return LLVMBuildInBoundsGEP2(g->b, type, pointer, &index, 1, name);
}

static LLVMValueRef pq_load(ParquetGenerator *g, LLVMTypeRef type,
                            LLVMValueRef pointer, unsigned align,
                            const char *name) {
  LLVMValueRef value = LLVMBuildLoad2(g->b, type, pointer, name);
  LLVMSetAlignment(value, align);
  return value;
}

LLVMModuleRef aigen_parquet_codegen(LLVMContextRef context, char *error,
                                    size_t cap) {
  ParquetGenerator g = {context, NULL, LLVMCreateBuilderInContext(context)};
  if (!g.b) {
    snprintf(error, cap, "parquet codegen: builder allocation failed");
    return NULL;
  }
  g.m = LLVMModuleCreateWithNameInContext("parquet_q6", context);
  LLVMTypeRef i8 = LLVMInt8TypeInContext(context);
  LLVMTypeRef i32 = LLVMInt32TypeInContext(context);
  LLVMTypeRef i64 = LLVMInt64TypeInContext(context);
  LLVMTypeRef dbl = LLVMDoubleTypeInContext(context);
  LLVMTypeRef i8p = LLVMPointerType(i8, 0);
  LLVMTypeRef ft = LLVMFunctionType(LLVMVoidTypeInContext(context),
                                    (LLVMTypeRef[]){i8p, i8p}, 2, 0);
  LLVMValueRef f = LLVMAddFunction(g.m, "parquet_q6_scan", ft);
  LLVMValueRef batch = LLVMGetParam(f, 0);
  LLVMValueRef result = LLVMGetParam(f, 1);
  LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(context, f, "entry");
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(context, f, "row");
  LLVMBasicBlockRef pass =
      LLVMAppendBasicBlockInContext(context, f, "accumulate");
  LLVMBasicBlockRef next =
      LLVMAppendBasicBlockInContext(context, f, "next");
  LLVMBasicBlockRef done = LLVMAppendBasicBlockInContext(context, f, "done");

  LLVMPositionBuilderAtEnd(g.b, entry);
  LLVMValueRef rows =
      pq_load_field(&g, batch, offsetof(aigen_parquet_q6_batch, rows), i64);
  LLVMValueRef ship_idx = pq_load_pointer(
      &g, batch, offsetof(aigen_parquet_q6_batch, ship_idx), i32);
  LLVMValueRef ship_mask = pq_load_pointer(
      &g, batch, offsetof(aigen_parquet_q6_batch, ship_mask), i8);
  LLVMValueRef qty_idx =
      pq_load_pointer(&g, batch, offsetof(aigen_parquet_q6_batch, qty_idx), i32);
  LLVMValueRef qty_mask = pq_load_pointer(
      &g, batch, offsetof(aigen_parquet_q6_batch, qty_mask), i8);
  LLVMValueRef disc_idx = pq_load_pointer(
      &g, batch, offsetof(aigen_parquet_q6_batch, disc_idx), i32);
  LLVMValueRef disc_mask = pq_load_pointer(
      &g, batch, offsetof(aigen_parquet_q6_batch, disc_mask), i8);
  LLVMValueRef disc_weight = pq_load_pointer(
      &g, batch, offsetof(aigen_parquet_q6_batch, disc_weight), i8);
  LLVMValueRef price =
      pq_load_pointer(&g, batch, offsetof(aigen_parquet_q6_batch, price), dbl);
  LLVMValueRef initial_sum =
      pq_load_field(&g, result, offsetof(aigen_parquet_result, sum), i64);
  LLVMValueRef initial_count =
      pq_load_field(&g, result, offsetof(aigen_parquet_result, count), i64);
  LLVMValueRef zero64 = pq_int(&g, 64, 0);
  LLVMBuildCondBr(g.b, LLVMBuildICmp(g.b, LLVMIntEQ, rows, zero64, ""), done,
                  loop);

  LLVMPositionBuilderAtEnd(g.b, loop);
  LLVMValueRef index = LLVMBuildPhi(g.b, i64, "row.index");
  LLVMValueRef sum = LLVMBuildPhi(g.b, i64, "row.sum");
  LLVMValueRef count = LLVMBuildPhi(g.b, i64, "row.count");
  LLVMAddIncoming(index, &zero64, &entry, 1);
  LLVMAddIncoming(sum, &initial_sum, &entry, 1);
  LLVMAddIncoming(count, &initial_count, &entry, 1);

  LLVMValueRef ship_sel = LLVMBuildZExt(
      g.b, pq_load(&g, i32,
                    pq_indexed(&g, ship_idx, i32, index, "ship.idx.ptr"), 4,
                    "ship.idx"),
      i64, "");
  LLVMValueRef ship_pass = pq_load(
      &g, i8, pq_indexed(&g, ship_mask, i8, ship_sel, "ship.mask.ptr"), 1,
      "ship.mask");
  LLVMValueRef qty_sel = LLVMBuildZExt(
      g.b, pq_load(&g, i32,
                    pq_indexed(&g, qty_idx, i32, index, "qty.idx.ptr"), 4,
                    "qty.idx"),
      i64, "");
  LLVMValueRef qty_pass = pq_load(
      &g, i8, pq_indexed(&g, qty_mask, i8, qty_sel, "qty.mask.ptr"), 1,
      "qty.mask");
  LLVMValueRef disc_sel = LLVMBuildZExt(
      g.b, pq_load(&g, i32,
                    pq_indexed(&g, disc_idx, i32, index, "disc.idx.ptr"), 4,
                    "disc.idx"),
      i64, "");
  LLVMValueRef disc_pass = pq_load(
      &g, i8, pq_indexed(&g, disc_mask, i8, disc_sel, "disc.mask.ptr"), 1,
      "disc.mask");
  LLVMValueRef eligible = LLVMBuildAnd(
      g.b, LLVMBuildAnd(g.b, ship_pass, qty_pass, ""), disc_pass, "");
  LLVMBuildCondBr(
      g.b, LLVMBuildICmp(g.b, LLVMIntNE, eligible, pq_int(&g, 8, 0), ""),
      pass, next);

  LLVMPositionBuilderAtEnd(g.b, pass);
  LLVMValueRef price_value = pq_load(
      &g, dbl, pq_indexed(&g, price, dbl, index, "price.ptr"), 8, "price");
  LLVMValueRef scaled =
      LLVMBuildFAdd(g.b,
                    LLVMBuildFMul(g.b, price_value,
                                  LLVMConstReal(dbl, 100.0), "price.scaled"),
                    LLVMConstReal(dbl, 0.5), "price.round");
  LLVMValueRef cents =
      LLVMBuildFPToSI(g.b, scaled, i64, "price.cents");
  LLVMValueRef weight = LLVMBuildZExt(
      g.b,
      pq_load(&g, i8,
              pq_indexed(&g, disc_weight, i8, disc_sel, "disc.weight.ptr"), 1,
              "disc.weight"),
      i64, "");
  LLVMValueRef atom = LLVMBuildMul(g.b, cents, weight, "revenue.atom");
  LLVMValueRef pass_sum = LLVMBuildAdd(g.b, sum, atom, "pass.sum");
  LLVMValueRef pass_count =
      LLVMBuildAdd(g.b, count, pq_int(&g, 64, 1), "pass.count");
  LLVMBuildBr(g.b, next);

  LLVMPositionBuilderAtEnd(g.b, next);
  LLVMValueRef next_sum = LLVMBuildPhi(g.b, i64, "next.sum");
  LLVMValueRef next_count = LLVMBuildPhi(g.b, i64, "next.count");
  LLVMAddIncoming(next_sum, &sum, &loop, 1);
  LLVMAddIncoming(next_sum, &pass_sum, &pass, 1);
  LLVMAddIncoming(next_count, &count, &loop, 1);
  LLVMAddIncoming(next_count, &pass_count, &pass, 1);
  LLVMValueRef next_index =
      LLVMBuildAdd(g.b, index, pq_int(&g, 64, 1), "row.next");
  LLVMBuildCondBr(g.b,
                  LLVMBuildICmp(g.b, LLVMIntULT, next_index, rows, ""), loop,
                  done);
  LLVMAddIncoming(index, &next_index, &next, 1);
  LLVMAddIncoming(sum, &next_sum, &next, 1);
  LLVMAddIncoming(count, &next_count, &next, 1);

  LLVMPositionBuilderAtEnd(g.b, done);
  LLVMValueRef final_sum = LLVMBuildPhi(g.b, i64, "final.sum");
  LLVMValueRef final_count = LLVMBuildPhi(g.b, i64, "final.count");
  LLVMAddIncoming(final_sum, &initial_sum, &entry, 1);
  LLVMAddIncoming(final_sum, &next_sum, &next, 1);
  LLVMAddIncoming(final_count, &initial_count, &entry, 1);
  LLVMAddIncoming(final_count, &next_count, &next, 1);
  LLVMBuildStore(g.b, final_sum,
                 pq_field_ptr(&g, result, offsetof(aigen_parquet_result, sum),
                              i64));
  LLVMBuildStore(
      g.b, final_count,
      pq_field_ptr(&g, result, offsetof(aigen_parquet_result, count), i64));
  LLVMBuildRetVoid(g.b);
  LLVMDisposeBuilder(g.b);
  return g.m;
}
