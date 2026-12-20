#include "aigen_parquet_write_codegen.h"
#include <stdint.h>
#include <stdio.h>

typedef struct {
  LLVMContextRef c;
  LLVMModuleRef m;
  LLVMBuilderRef b;
} write_generator;

static LLVMValueRef wg_int(write_generator *g, unsigned bits, uint64_t value) {
  return LLVMConstInt(LLVMIntTypeInContext(g->c, bits), value, 0);
}

static LLVMValueRef wg_byte_ptr(write_generator *g, LLVMValueRef base,
                                LLVMValueRef index) {
  return LLVMBuildInBoundsGEP2(g->b, LLVMInt8TypeInContext(g->c), base, &index,
                               1, "");
}

static LLVMValueRef wg_load(write_generator *g, LLVMTypeRef type,
                            LLVMValueRef pointer, unsigned align,
                            const char *name) {
  LLVMValueRef typed = LLVMBuildBitCast(
      g->b, pointer, LLVMPointerType(type, 0), "");
  LLVMValueRef value = LLVMBuildLoad2(g->b, type, typed, name);
  LLVMSetAlignment(value, align);
  return value;
}

static void wg_store(write_generator *g, LLVMValueRef value,
                     LLVMValueRef pointer, unsigned align) {
  LLVMTypeRef type = LLVMTypeOf(value);
  LLVMValueRef typed = LLVMBuildBitCast(
      g->b, pointer, LLVMPointerType(type, 0), "");
  LLVMValueRef store = LLVMBuildStore(g->b, value, typed);
  LLVMSetAlignment(store, align);
}

static void emit_plain_u32(write_generator *g, const char *name, int scale100,
                           char *error, size_t cap) {
  (void)error;
  (void)cap;
  LLVMTypeRef i8 = LLVMInt8TypeInContext(g->c);
  LLVMTypeRef i8p = LLVMPointerType(i8, 0);
  LLVMTypeRef i32 = LLVMInt32TypeInContext(g->c);
  LLVMTypeRef i64 = LLVMInt64TypeInContext(g->c);
  LLVMTypeRef dbl = LLVMDoubleTypeInContext(g->c);
  LLVMTypeRef ft = LLVMFunctionType(LLVMVoidTypeInContext(g->c),
                                    (LLVMTypeRef[]){i8p, i8p, i64}, 3, 0);
  LLVMValueRef f = LLVMAddFunction(g->m, name, ft);
  LLVMValueRef dst = LLVMGetParam(f, 0);
  LLVMValueRef keys = LLVMGetParam(f, 1);
  LLVMValueRef rows = LLVMGetParam(f, 2);
  LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(g->c, f, "entry");
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(g->c, f, "row");
  LLVMBasicBlockRef body = LLVMAppendBasicBlockInContext(g->c, f, "convert");
  LLVMBasicBlockRef done = LLVMAppendBasicBlockInContext(g->c, f, "done");
  LLVMPositionBuilderAtEnd(g->b, entry);
  LLVMBuildBr(g->b, loop);
  LLVMPositionBuilderAtEnd(g->b, loop);
  LLVMValueRef i = LLVMBuildPhi(g->b, i64, "i");
  LLVMValueRef keyp = LLVMBuildPhi(g->b, i8p, "keyp");
  LLVMValueRef dstp = LLVMBuildPhi(g->b, i8p, "dstp");
  LLVMValueRef zero = wg_int(g, 64, 0);
  LLVMAddIncoming(i, &zero, &entry, 1);
  LLVMAddIncoming(keyp, &keys, &entry, 1);
  LLVMAddIncoming(dstp, &dst, &entry, 1);
  LLVMBuildCondBr(g->b, LLVMBuildICmp(g->b, LLVMIntULT, i, rows, ""), body,
                  done);
  LLVMPositionBuilderAtEnd(g->b, body);
  LLVMValueRef key = wg_load(g, i32, keyp, 4, "key");
  LLVMValueRef value = LLVMBuildUIToFP(g->b, key, dbl, "double");
  if (scale100)
    value = LLVMBuildFDiv(g->b, value, LLVMConstReal(dbl, 100.0), "");
  wg_store(g, value, dstp, 1);
  LLVMValueRef next = LLVMBuildAdd(g->b, i, wg_int(g, 64, 1), "");
  LLVMValueRef next_keyp = wg_byte_ptr(g, keyp, wg_int(g, 64, 4));
  LLVMValueRef next_dstp = wg_byte_ptr(g, dstp, wg_int(g, 64, 8));
  LLVMBuildCondBr(g->b, LLVMBuildICmp(g->b, LLVMIntULT, next, rows, ""), loop,
                  done);
  LLVMAddIncoming(i, &next, &body, 1);
  LLVMAddIncoming(keyp, &next_keyp, &body, 1);
  LLVMAddIncoming(dstp, &next_dstp, &body, 1);
  LLVMPositionBuilderAtEnd(g->b, done);
  LLVMBuildRetVoid(g->b);
}

static void emit_plain_u8(write_generator *g, const char *name, int scale100,
                          char *error, size_t cap) {
  (void)error;
  (void)cap;
  LLVMTypeRef i8 = LLVMInt8TypeInContext(g->c);
  LLVMTypeRef i8p = LLVMPointerType(i8, 0);
  LLVMTypeRef i32 = LLVMInt32TypeInContext(g->c);
  LLVMTypeRef i64 = LLVMInt64TypeInContext(g->c);
  LLVMTypeRef dbl = LLVMDoubleTypeInContext(g->c);
  LLVMTypeRef ft = LLVMFunctionType(LLVMVoidTypeInContext(g->c),
                                    (LLVMTypeRef[]){i8p, i8p, i64}, 3, 0);
  LLVMValueRef f = LLVMAddFunction(g->m, name, ft);
  LLVMValueRef dst = LLVMGetParam(f, 0);
  LLVMValueRef keys = LLVMGetParam(f, 1);
  LLVMValueRef rows = LLVMGetParam(f, 2);
  LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(g->c, f, "entry");
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(g->c, f, "row");
  LLVMBasicBlockRef body = LLVMAppendBasicBlockInContext(g->c, f, "convert");
  LLVMBasicBlockRef done = LLVMAppendBasicBlockInContext(g->c, f, "done");
  LLVMPositionBuilderAtEnd(g->b, entry);
  LLVMBuildBr(g->b, loop);
  LLVMPositionBuilderAtEnd(g->b, loop);
  LLVMValueRef i = LLVMBuildPhi(g->b, i64, "i");
  LLVMValueRef keyp = LLVMBuildPhi(g->b, i8p, "keyp");
  LLVMValueRef dstp = LLVMBuildPhi(g->b, i8p, "dstp");
  LLVMValueRef zero = wg_int(g, 64, 0);
  LLVMAddIncoming(i, &zero, &entry, 1);
  LLVMAddIncoming(keyp, &keys, &entry, 1);
  LLVMAddIncoming(dstp, &dst, &entry, 1);
  LLVMBuildCondBr(g->b, LLVMBuildICmp(g->b, LLVMIntULT, i, rows, ""), body,
                  done);
  LLVMPositionBuilderAtEnd(g->b, body);
  LLVMValueRef raw = wg_load(g, i8, keyp, 1, "key");
  LLVMValueRef wide = LLVMBuildZExt(g->b, raw, i32, "");
  LLVMValueRef value = LLVMBuildUIToFP(g->b, wide, dbl, "double");
  if (scale100)
    value = LLVMBuildFDiv(g->b, value, LLVMConstReal(dbl, 100.0), "");
  wg_store(g, value, dstp, 1);
  LLVMValueRef next = LLVMBuildAdd(g->b, i, wg_int(g, 64, 1), "");
  LLVMValueRef next_keyp = wg_byte_ptr(g, keyp, wg_int(g, 64, 1));
  LLVMValueRef next_dstp = wg_byte_ptr(g, dstp, wg_int(g, 64, 8));
  LLVMBuildCondBr(g->b, LLVMBuildICmp(g->b, LLVMIntULT, next, rows, ""), loop,
                  done);
  LLVMAddIncoming(i, &next, &body, 1);
  LLVMAddIncoming(keyp, &next_keyp, &body, 1);
  LLVMAddIncoming(dstp, &next_dstp, &body, 1);
  LLVMPositionBuilderAtEnd(g->b, done);
  LLVMBuildRetVoid(g->b);
}

static void emit_plain_u16_i32(write_generator *g, const char *name,
                               char *error, size_t cap) {
  (void)error;
  (void)cap;
  LLVMTypeRef i8 = LLVMInt8TypeInContext(g->c);
  LLVMTypeRef i16 = LLVMInt16TypeInContext(g->c);
  LLVMTypeRef i32 = LLVMInt32TypeInContext(g->c);
  LLVMTypeRef i64 = LLVMInt64TypeInContext(g->c);
  LLVMTypeRef i8p = LLVMPointerType(i8, 0);
  LLVMTypeRef ft = LLVMFunctionType(LLVMVoidTypeInContext(g->c),
                                    (LLVMTypeRef[]){i8p, i8p, i64}, 3, 0);
  LLVMValueRef f = LLVMAddFunction(g->m, name, ft);
  LLVMValueRef dst = LLVMGetParam(f, 0);
  LLVMValueRef keys = LLVMGetParam(f, 1);
  LLVMValueRef rows = LLVMGetParam(f, 2);
  LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(g->c, f, "entry");
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(g->c, f, "row");
  LLVMBasicBlockRef body = LLVMAppendBasicBlockInContext(g->c, f, "convert");
  LLVMBasicBlockRef done = LLVMAppendBasicBlockInContext(g->c, f, "done");
  LLVMPositionBuilderAtEnd(g->b, entry);
  LLVMBuildBr(g->b, loop);
  LLVMPositionBuilderAtEnd(g->b, loop);
  LLVMValueRef i = LLVMBuildPhi(g->b, i64, "i");
  LLVMValueRef keyp = LLVMBuildPhi(g->b, i8p, "keyp");
  LLVMValueRef dstp = LLVMBuildPhi(g->b, i8p, "dstp");
  LLVMValueRef zero = wg_int(g, 64, 0);
  LLVMAddIncoming(i, &zero, &entry, 1);
  LLVMAddIncoming(keyp, &keys, &entry, 1);
  LLVMAddIncoming(dstp, &dst, &entry, 1);
  LLVMBuildCondBr(g->b, LLVMBuildICmp(g->b, LLVMIntULT, i, rows, ""), body,
                  done);
  LLVMPositionBuilderAtEnd(g->b, body);
  LLVMValueRef raw = wg_load(g, i16, keyp, 1, "key");
  LLVMValueRef wide = LLVMBuildZExt(g->b, raw, i32, "");
  wg_store(g, wide, dstp, 1);
  LLVMValueRef next = LLVMBuildAdd(g->b, i, wg_int(g, 64, 1), "");
  LLVMValueRef next_keyp = wg_byte_ptr(g, keyp, wg_int(g, 64, 2));
  LLVMValueRef next_dstp = wg_byte_ptr(g, dstp, wg_int(g, 64, 4));
  LLVMBuildCondBr(g->b, LLVMBuildICmp(g->b, LLVMIntULT, next, rows, ""), loop,
                  done);
  LLVMAddIncoming(i, &next, &body, 1);
  LLVMAddIncoming(keyp, &next_keyp, &body, 1);
  LLVMAddIncoming(dstp, &next_dstp, &body, 1);
  LLVMPositionBuilderAtEnd(g->b, done);
  LLVMBuildRetVoid(g->b);
}

static void emit_pack(write_generator *g, unsigned width, char *error,
                      size_t cap) {
  (void)error;
  (void)cap;
  LLVMTypeRef i8 = LLVMInt8TypeInContext(g->c);
  LLVMTypeRef i8p = LLVMPointerType(i8, 0);
  LLVMTypeRef i32 = LLVMInt32TypeInContext(g->c);
  LLVMTypeRef i64 = LLVMInt64TypeInContext(g->c);
  char name[48];
  snprintf(name, sizeof name, "parquet_pack_w%u", width);
  LLVMTypeRef ft = LLVMFunctionType(LLVMVoidTypeInContext(g->c),
                                    (LLVMTypeRef[]){i8p, i8p, i64}, 3, 0);
  LLVMValueRef f = LLVMAddFunction(g->m, name, ft);
  LLVMValueRef dst = LLVMGetParam(f, 0);
  LLVMValueRef indices = LLVMGetParam(f, 1);
  LLVMValueRef rows = LLVMGetParam(f, 2);
  LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(g->c, f, "entry");
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(g->c, f, "group");
  LLVMBasicBlockRef body = LLVMAppendBasicBlockInContext(g->c, f, "pack");
  LLVMBasicBlockRef done = LLVMAppendBasicBlockInContext(g->c, f, "done");

  LLVMPositionBuilderAtEnd(g->b, entry);
  LLVMValueRef groups =
      LLVMBuildLShr(g->b,
                    LLVMBuildAdd(g->b, rows, wg_int(g, 64, 7), ""),
                    wg_int(g, 64, 3), "groups");
  LLVMBuildBr(g->b, loop);

  LLVMPositionBuilderAtEnd(g->b, loop);
  LLVMValueRef group = LLVMBuildPhi(g->b, i64, "g");
  LLVMValueRef idxp = LLVMBuildPhi(g->b, i8p, "idxp");
  LLVMValueRef dstp = LLVMBuildPhi(g->b, i8p, "dstp");
  LLVMValueRef zero = wg_int(g, 64, 0);
  LLVMAddIncoming(group, &zero, &entry, 1);
  LLVMAddIncoming(idxp, &indices, &entry, 1);
  LLVMAddIncoming(dstp, &dst, &entry, 1);
  LLVMBuildCondBr(g->b, LLVMBuildICmp(g->b, LLVMIntULT, group, groups, ""),
                  body, done);

  LLVMPositionBuilderAtEnd(g->b, body);
  uint64_t mask = width >= 64 ? UINT64_MAX : ((UINT64_C(1) << width) - 1u);
  LLVMValueRef mask_value = wg_int(g, 64, mask);
  LLVMValueRef acc = wg_int(g, 64, 0);
  unsigned bits = 0, outpos = 0;
  for (unsigned lane = 0; lane < 8; ++lane) {
    LLVMValueRef raw =
        wg_load(g, i32, wg_byte_ptr(g, idxp, wg_int(g, 64, lane * 4u)), 4, "");
    LLVMValueRef value =
        LLVMBuildAnd(g->b, LLVMBuildZExt(g->b, raw, i64, ""), mask_value, "");
    LLVMValueRef shifted = LLVMBuildShl(g->b, value, wg_int(g, 64, bits), "");
    acc = LLVMBuildOr(g->b, acc, shifted, "");
    bits += width;
    while (bits >= 8) {
      LLVMValueRef byte = LLVMBuildTrunc(g->b, acc, i8, "");
      wg_store(g, byte,
               wg_byte_ptr(g, dstp, wg_int(g, 64, outpos)), 1);
      outpos++;
      acc = LLVMBuildLShr(g->b, acc, wg_int(g, 64, 8), "");
      bits -= 8;
    }
  }
  LLVMValueRef next = LLVMBuildAdd(g->b, group, wg_int(g, 64, 1), "");
  LLVMValueRef next_idxp = wg_byte_ptr(g, idxp, wg_int(g, 64, 32));
  LLVMValueRef next_dstp = wg_byte_ptr(g, dstp, wg_int(g, 64, width));
  LLVMBuildCondBr(g->b, LLVMBuildICmp(g->b, LLVMIntULT, next, groups, ""), loop,
                  done);
  LLVMAddIncoming(group, &next, &body, 1);
  LLVMAddIncoming(idxp, &next_idxp, &body, 1);
  LLVMAddIncoming(dstp, &next_dstp, &body, 1);

  LLVMPositionBuilderAtEnd(g->b, done);
  LLVMBuildRetVoid(g->b);
}

LLVMModuleRef aigen_parquet_write_codegen(LLVMContextRef context, char *error,
                                          size_t cap) {
  write_generator g = {context, NULL, LLVMCreateBuilderInContext(context)};
  if (!g.b) {
    snprintf(error, cap, "parquet write codegen: builder allocation failed");
    return NULL;
  }
  g.m = LLVMModuleCreateWithNameInContext("parquet_write", context);
  emit_plain_u32(&g, "parquet_plain_d1", 0, error, cap);
  emit_plain_u32(&g, "parquet_plain_d100", 1, error, cap);
  emit_plain_u8(&g, "parquet_plain_u8_d1", 0, error, cap);
  emit_plain_u8(&g, "parquet_plain_u8_d100", 1, error, cap);
  emit_plain_u16_i32(&g, "parquet_plain_u16_i32", error, cap);
  for (unsigned width = 1; width <= 32; ++width)
    emit_pack(&g, width, error, cap);
  LLVMDisposeBuilder(g.b);
  return g.m;
}
