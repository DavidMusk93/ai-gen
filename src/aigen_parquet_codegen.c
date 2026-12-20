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

static LLVMValueRef pq_byte_ptr(ParquetGenerator *g, LLVMValueRef base,
                                LLVMValueRef index) {
  return LLVMBuildInBoundsGEP2(g->b, LLVMInt8TypeInContext(g->c), base, &index,
                               1, "");
}

static LLVMValueRef pq_indexed(ParquetGenerator *g, LLVMValueRef pointer,
                               LLVMTypeRef type, LLVMValueRef index,
                               const char *name) {
  return LLVMBuildInBoundsGEP2(g->b, type, pointer, &index, 1, name);
}

static LLVMValueRef pq_load(ParquetGenerator *g, LLVMTypeRef type,
                            LLVMValueRef pointer, unsigned align,
                            const char *name) {
  LLVMValueRef typed = LLVMBuildBitCast(
      g->b, pointer, LLVMPointerType(type, 0), "");
  LLVMValueRef value = LLVMBuildLoad2(g->b, type, typed, name);
  LLVMSetAlignment(value, align);
  return value;
}

static void pq_store(ParquetGenerator *g, LLVMValueRef value,
                     LLVMValueRef pointer, unsigned align) {
  LLVMTypeRef type = LLVMTypeOf(value);
  LLVMValueRef typed = LLVMBuildBitCast(
      g->b, pointer, LLVMPointerType(type, 0), "");
  LLVMValueRef store = LLVMBuildStore(g->b, value, typed);
  LLVMSetAlignment(store, align);
}

static LLVMValueRef pq_load_i64(ParquetGenerator *g, LLVMValueRef pointer) {
  return pq_load(g, LLVMInt64TypeInContext(g->c), pointer, 1, "bits");
}

static LLVMValueRef pq_extract_lane(ParquetGenerator *g, LLVMValueRef lo,
                                    LLVMValueRef hi, unsigned width,
                                    unsigned lane) {
  LLVMTypeRef i64 = LLVMInt64TypeInContext(g->c);
  unsigned bitpos = lane * width;
  LLVMValueRef raw;
  if (bitpos >= 64) {
    raw = LLVMBuildLShr(g->b, hi, pq_int(g, 64, bitpos - 64), "");
  } else if (bitpos + width <= 64) {
    raw = LLVMBuildLShr(g->b, lo, pq_int(g, 64, bitpos), "");
  } else {
    LLVMValueRef low = LLVMBuildLShr(g->b, lo, pq_int(g, 64, bitpos), "");
    LLVMValueRef high =
        LLVMBuildShl(g->b, hi, pq_int(g, 64, 64 - bitpos), "");
    raw = LLVMBuildOr(g->b, low, high, "");
  }
  (void)i64;
  uint64_t mask = width >= 64 ? UINT64_MAX : ((UINT64_C(1) << width) - 1);
  return LLVMBuildAnd(g->b, raw, pq_int(g, 64, mask), "");
}

static LLVMValueRef pq_trunc_index(ParquetGenerator *g, LLVMValueRef value,
                                   unsigned bytes) {
  LLVMTypeRef out_t =
      bytes == 1 ? LLVMInt8TypeInContext(g->c)
                 : (bytes == 2 ? LLVMInt16TypeInContext(g->c)
                               : LLVMInt32TypeInContext(g->c));
  return LLVMBuildTrunc(g->b, value, out_t, "index");
}

static void emit_index_store(ParquetGenerator *g, LLVMValueRef out_base,
                             LLVMTypeRef out_t, unsigned out_bytes,
                             LLVMValueRef row, LLVMValueRef value, int mapped,
                             LLVMValueRef map_param, const char *name) {
  if (mapped) {
    LLVMTypeRef i8 = LLVMInt8TypeInContext(g->c);
    LLVMValueRef mapped_ptr =
        pq_indexed(g, map_param, i8, value, "map.ptr");
    LLVMValueRef mapped_value = pq_load(g, i8, mapped_ptr, 1, "map.val");
    LLVMValueRef dest = pq_indexed(g, out_base, i8, row, name);
    pq_store(g, mapped_value, dest, 1);
    return;
  }
  LLVMValueRef dest = pq_indexed(g, out_base, out_t, row, name);
  pq_store(g, pq_trunc_index(g, value, out_bytes), dest, out_bytes);
}

static void emit_decode_function(ParquetGenerator *g, unsigned column,
                                 unsigned width, unsigned out_bytes, int mapped,
                                 char *error, size_t cap) {
  char name[64];
  if (mapped)
    snprintf(name, sizeof name, "parquet_decode_c%u_w%u_map", column, width);
  else
    snprintf(name, sizeof name, "parquet_decode_c%u_w%u", column, width);
  LLVMTypeRef i8 = LLVMInt8TypeInContext(g->c);
  LLVMTypeRef i8p = LLVMPointerType(i8, 0);
  LLVMTypeRef i64 = LLVMInt64TypeInContext(g->c);
  LLVMTypeRef out_t =
      mapped ? LLVMInt8TypeInContext(g->c)
             : (out_bytes == 1 ? LLVMInt8TypeInContext(g->c)
                               : (out_bytes == 2
                                      ? LLVMInt16TypeInContext(g->c)
                                      : LLVMInt32TypeInContext(g->c)));
  LLVMTypeRef out_ptr = LLVMPointerType(out_t, 0);
  LLVMTypeRef ft =
      mapped ? LLVMFunctionType(LLVMVoidTypeInContext(g->c),
                                (LLVMTypeRef[]){i8p, i64, i8p, i8p}, 4, 0)
             : LLVMFunctionType(LLVMVoidTypeInContext(g->c),
                                (LLVMTypeRef[]){i8p, i64, i8p}, 3, 0);
  LLVMValueRef f = LLVMAddFunction(g->m, name, ft);
  LLVMValueRef stream = LLVMGetParam(f, 0);
  LLVMValueRef rows = LLVMGetParam(f, 1);
  LLVMValueRef out_param = LLVMGetParam(f, 2);
  LLVMValueRef map_param = mapped ? LLVMGetParam(f, 3) : NULL;

  LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(g->c, f, "entry");
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(g->c, f, "run");
  LLVMBasicBlockRef varint =
      LLVMAppendBasicBlockInContext(g->c, f, "varint");
  LLVMBasicBlockRef header =
      LLVMAppendBasicBlockInContext(g->c, f, "header");
  LLVMBasicBlockRef bp =
      LLVMAppendBasicBlockInContext(g->c, f, "bitpacked");
  LLVMBasicBlockRef groups =
      LLVMAppendBasicBlockInContext(g->c, f, "groups");
  LLVMBasicBlockRef tail_check =
      LLVMAppendBasicBlockInContext(g->c, f, "tail_check");
  LLVMBasicBlockRef tail =
      LLVMAppendBasicBlockInContext(g->c, f, "tail");
  LLVMBasicBlockRef bp_done =
      LLVMAppendBasicBlockInContext(g->c, f, "bp_done");
  LLVMBasicBlockRef rle =
      LLVMAppendBasicBlockInContext(g->c, f, "rle");
  LLVMBasicBlockRef rle_loop =
      LLVMAppendBasicBlockInContext(g->c, f, "rle_loop");
  LLVMBasicBlockRef rle_done =
      LLVMAppendBasicBlockInContext(g->c, f, "rle_done");
  LLVMBasicBlockRef done = LLVMAppendBasicBlockInContext(g->c, f, "done");

  LLVMValueRef zero = pq_int(g, 64, 0);
  LLVMValueRef one = pq_int(g, 64, 1);
  LLVMValueRef mask_const =
      pq_int(g, 64, width >= 64 ? UINT64_MAX : ((UINT64_C(1) << width) - 1));
  LLVMPositionBuilderAtEnd(g->b, entry);
  LLVMValueRef out_base = LLVMBuildBitCast(g->b, out_param, out_ptr, "");
  LLVMValueRef src0 = pq_byte_ptr(g, stream, one);
  LLVMBuildBr(g->b, loop);

  LLVMPositionBuilderAtEnd(g->b, loop);
  LLVMValueRef produced = LLVMBuildPhi(g->b, i64, "produced");
  LLVMValueRef src = LLVMBuildPhi(g->b, i8p, "src");
  LLVMAddIncoming(produced, &zero, &entry, 1);
  LLVMAddIncoming(src, &src0, &entry, 1);
  LLVMValueRef more =
      LLVMBuildICmp(g->b, LLVMIntULT, produced, rows, "more");
  LLVMBuildCondBr(g->b, more, varint, done);

  LLVMPositionBuilderAtEnd(g->b, varint);
  LLVMValueRef acc = LLVMBuildPhi(g->b, i64, "acc");
  LLVMValueRef shift = LLVMBuildPhi(g->b, i64, "shift");
  LLVMValueRef ptr = LLVMBuildPhi(g->b, i8p, "ptr");
  LLVMAddIncoming(acc, &zero, &loop, 1);
  LLVMAddIncoming(shift, &zero, &loop, 1);
  LLVMAddIncoming(ptr, &src, &loop, 1);
  LLVMValueRef byte = pq_load(g, i8, ptr, 1, "header.byte");
  LLVMValueRef byte64 = LLVMBuildZExt(g->b, byte, i64, "");
  LLVMValueRef low7 = LLVMBuildAnd(g->b, byte64, pq_int(g, 64, 0x7f), "");
  LLVMValueRef term = LLVMBuildShl(g->b, low7, shift, "");
  LLVMValueRef acc_next = LLVMBuildOr(g->b, acc, term, "");
  LLVMValueRef shift_next = LLVMBuildAdd(g->b, shift, pq_int(g, 64, 7), "");
  LLVMValueRef ptr_next = pq_byte_ptr(g, ptr, one);
  LLVMValueRef cont =
      LLVMBuildICmp(g->b, LLVMIntNE,
                    LLVMBuildAnd(g->b, byte64, pq_int(g, 64, 0x80), ""),
                    zero, "");
  LLVMBuildCondBr(g->b, cont, varint, header);
  LLVMAddIncoming(acc, &acc_next, &varint, 1);
  LLVMAddIncoming(shift, &shift_next, &varint, 1);
  LLVMAddIncoming(ptr, &ptr_next, &varint, 1);

  LLVMPositionBuilderAtEnd(g->b, header);
  LLVMValueRef is_bp =
      LLVMBuildICmp(g->b, LLVMIntNE,
                    LLVMBuildAnd(g->b, acc_next, one, ""), zero, "");
  LLVMValueRef run_value = LLVMBuildLShr(g->b, acc_next, one, "run");
  LLVMBuildCondBr(g->b, is_bp, bp, rle);

  LLVMPositionBuilderAtEnd(g->b, bp);
  LLVMValueRef total = LLVMBuildMul(g->b, run_value, pq_int(g, 64, 8), "");
  LLVMValueRef remaining = LLVMBuildSub(g->b, rows, produced, "");
  LLVMValueRef take_less =
      LLVMBuildICmp(g->b, LLVMIntULT, total, remaining, "");
  LLVMValueRef take =
      LLVMBuildSelect(g->b, take_less, total, remaining, "take");
  LLVMValueRef full = LLVMBuildLShr(g->b, take, pq_int(g, 64, 3), "");
  LLVMValueRef rem = LLVMBuildAnd(g->b, take, pq_int(g, 64, 7), "");
  LLVMValueRef has_groups =
      LLVMBuildICmp(g->b, LLVMIntNE, full, zero, "");
  LLVMBuildCondBr(g->b, has_groups, groups, tail_check);

  LLVMPositionBuilderAtEnd(g->b, groups);
  LLVMValueRef group = LLVMBuildPhi(g->b, i64, "group");
  LLVMAddIncoming(group, &zero, &bp, 1);
  LLVMValueRef group_off =
      LLVMBuildMul(g->b, group, pq_int(g, 64, width), "");
  LLVMValueRef group_ptr = pq_byte_ptr(g, ptr_next, group_off);
  (void)pq_byte_ptr; // keep GEP type-specific
  LLVMValueRef lo = pq_load_i64(g, group_ptr);
  LLVMValueRef hi = lo;
  if (width > 8) {
    hi = pq_load_i64(g, pq_byte_ptr(g, group_ptr, pq_int(g, 64, 8)));
  }
  LLVMValueRef group_row = LLVMBuildAdd(
      g->b, produced, LLVMBuildMul(g->b, group, pq_int(g, 64, 8), ""), "");
  for (unsigned lane = 0; lane < 8; ++lane) {
    LLVMValueRef value = pq_extract_lane(g, lo, hi, width, lane);
    LLVMValueRef row =
        LLVMBuildAdd(g->b, group_row, pq_int(g, 64, lane), "");
    emit_index_store(g, out_base, out_t, out_bytes, row, value, mapped,
                     map_param, "out");
  }
  LLVMValueRef group_next = LLVMBuildAdd(g->b, group, one, "");
  LLVMValueRef more_groups =
      LLVMBuildICmp(g->b, LLVMIntULT, group_next, full, "");
  LLVMBuildCondBr(g->b, more_groups, groups, tail_check);
  LLVMAddIncoming(group, &group_next, &groups, 1);

  LLVMPositionBuilderAtEnd(g->b, tail_check);
  LLVMValueRef has_tail = LLVMBuildICmp(g->b, LLVMIntNE, rem, zero, "");
  LLVMBuildCondBr(g->b, has_tail, tail, bp_done);

  LLVMPositionBuilderAtEnd(g->b, tail);
  LLVMValueRef tail_index = LLVMBuildPhi(g->b, i64, "tail.index");
  LLVMAddIncoming(tail_index, &zero, &tail_check, 1);
  LLVMValueRef tail_base =
      pq_byte_ptr(g, ptr_next,
                  LLVMBuildMul(g->b, full, pq_int(g, 64, width), ""));
  LLVMValueRef tail_bitpos =
      LLVMBuildMul(g->b, tail_index, pq_int(g, 64, width), "");
  LLVMValueRef tail_byteoff =
      LLVMBuildLShr(g->b, tail_bitpos, pq_int(g, 64, 3), "");
  LLVMValueRef tail_bitoff =
      LLVMBuildAnd(g->b, tail_bitpos, pq_int(g, 64, 7), "");
  LLVMValueRef tail_word =
      pq_load_i64(g, pq_byte_ptr(g, tail_base, tail_byteoff));
  LLVMValueRef tail_value = LLVMBuildAnd(
      g->b, LLVMBuildLShr(g->b, tail_word, tail_bitoff, ""), mask_const, "");
  LLVMValueRef tail_row_base = LLVMBuildAdd(
      g->b, produced, LLVMBuildMul(g->b, full, pq_int(g, 64, 8), ""), "");
  LLVMValueRef tail_row =
      LLVMBuildAdd(g->b, tail_row_base, tail_index, "");
  emit_index_store(g, out_base, out_t, out_bytes, tail_row, tail_value, mapped,
                   map_param, "tail.out");
  LLVMValueRef tail_next = LLVMBuildAdd(g->b, tail_index, one, "");
  LLVMValueRef more_tail =
      LLVMBuildICmp(g->b, LLVMIntULT, tail_next, rem, "");
  LLVMBuildCondBr(g->b, more_tail, tail, bp_done);
  LLVMAddIncoming(tail_index, &tail_next, &tail, 1);

  LLVMPositionBuilderAtEnd(g->b, bp_done);
  LLVMValueRef bp_next_prod = LLVMBuildAdd(g->b, produced, take, "");
  LLVMValueRef bp_next_src = pq_byte_ptr(g, ptr_next, LLVMBuildMul(g->b, run_value, pq_int(g, 64, width), ""));
  LLVMBuildBr(g->b, loop);

  LLVMPositionBuilderAtEnd(g->b, rle);
  LLVMValueRef rle_count = run_value;
  LLVMValueRef rle_value;
  unsigned value_bytes = width <= 8 ? 1 : 2;
  if (value_bytes == 1) {
    rle_value = LLVMBuildZExt(
        g->b, pq_load(g, i8, ptr_next, 1, "rle.value"), i64, "");
  } else {
    rle_value = LLVMBuildZExt(
        g->b, pq_load(g, LLVMInt16TypeInContext(g->c), ptr_next, 1,
                      "rle.value"),
        i64, "");
  }
  rle_value = LLVMBuildAnd(g->b, rle_value, mask_const, "");
  LLVMValueRef has_rle =
      LLVMBuildICmp(g->b, LLVMIntNE, rle_count, zero, "");
  LLVMBuildCondBr(g->b, has_rle, rle_loop, rle_done);

  LLVMPositionBuilderAtEnd(g->b, rle_loop);
  LLVMValueRef rle_i = LLVMBuildPhi(g->b, i64, "rle.index");
  LLVMAddIncoming(rle_i, &zero, &rle, 1);
  LLVMValueRef rle_row = LLVMBuildAdd(g->b, produced, rle_i, "");
  emit_index_store(g, out_base, out_t, out_bytes, rle_row, rle_value, mapped,
                   map_param, "rle.out");
  LLVMValueRef rle_next = LLVMBuildAdd(g->b, rle_i, one, "");
  LLVMValueRef more_rle =
      LLVMBuildICmp(g->b, LLVMIntULT, rle_next, rle_count, "");
  LLVMBuildCondBr(g->b, more_rle, rle_loop, rle_done);
  LLVMAddIncoming(rle_i, &rle_next, &rle_loop, 1);

  LLVMPositionBuilderAtEnd(g->b, rle_done);
  LLVMValueRef rle_next_prod = LLVMBuildAdd(g->b, produced, rle_count, "");
  LLVMValueRef rle_next_src =
      pq_byte_ptr(g, ptr_next, pq_int(g, 64, value_bytes));
  LLVMBuildBr(g->b, loop);

  LLVMAddIncoming(produced, &bp_next_prod, &bp_done, 1);
  LLVMAddIncoming(produced, &rle_next_prod, &rle_done, 1);
  LLVMAddIncoming(src, &bp_next_src, &bp_done, 1);
  LLVMAddIncoming(src, &rle_next_src, &rle_done, 1);

  LLVMPositionBuilderAtEnd(g->b, done);
  LLVMBuildRetVoid(g->b);
  (void)error;
  (void)cap;
}

static void emit_narrow_scan(ParquetGenerator *g, const uint32_t index_bytes[3]) {
  LLVMTypeRef i8 = LLVMInt8TypeInContext(g->c);
  LLVMTypeRef i8p = LLVMPointerType(i8, 0);
  LLVMTypeRef i64 = LLVMInt64TypeInContext(g->c);
  LLVMTypeRef dbl = LLVMDoubleTypeInContext(g->c);
  LLVMTypeRef ft = LLVMFunctionType(LLVMVoidTypeInContext(g->c),
                                    (LLVMTypeRef[]){i8p, i8p}, 2, 0);
  LLVMValueRef f = LLVMAddFunction(g->m, "parquet_q6_scan", ft);
  LLVMValueRef batch = LLVMGetParam(f, 0);
  LLVMValueRef result = LLVMGetParam(f, 1);
  LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(g->c, f, "entry");
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(g->c, f, "row");
  LLVMBasicBlockRef pass =
      LLVMAppendBasicBlockInContext(g->c, f, "accumulate");
  LLVMBasicBlockRef next = LLVMAppendBasicBlockInContext(g->c, f, "next");
  LLVMBasicBlockRef done = LLVMAppendBasicBlockInContext(g->c, f, "done");

  LLVMPositionBuilderAtEnd(g->b, entry);
  LLVMValueRef rows =
      pq_load_field(g, batch, offsetof(aigen_parquet_q6_narrow_batch, rows), i64);
  LLVMTypeRef idx_t[3] = {
      index_bytes[0] == 1 ? LLVMInt8TypeInContext(g->c)
                          : (index_bytes[0] == 2
                                 ? LLVMInt16TypeInContext(g->c)
                                 : LLVMInt32TypeInContext(g->c)),
      index_bytes[1] == 1 ? LLVMInt8TypeInContext(g->c)
                          : (index_bytes[1] == 2
                                 ? LLVMInt16TypeInContext(g->c)
                                 : LLVMInt32TypeInContext(g->c)),
      index_bytes[2] == 1 ? LLVMInt8TypeInContext(g->c)
                          : (index_bytes[2] == 2
                                 ? LLVMInt16TypeInContext(g->c)
                                 : LLVMInt32TypeInContext(g->c))};
  LLVMValueRef ship_idx =
      pq_load_pointer(g, batch, offsetof(aigen_parquet_q6_narrow_batch, ship_idx),
                      idx_t[0]);
  LLVMValueRef qty_idx =
      pq_load_pointer(g, batch, offsetof(aigen_parquet_q6_narrow_batch, qty_idx),
                      idx_t[1]);
  LLVMValueRef disc_idx =
      pq_load_pointer(g, batch, offsetof(aigen_parquet_q6_narrow_batch, disc_idx),
                      idx_t[2]);
  LLVMValueRef ship_mask =
      pq_load_pointer(g, batch,
                      offsetof(aigen_parquet_q6_narrow_batch, ship_mask), i8);
  LLVMValueRef qty_mask =
      pq_load_pointer(g, batch,
                      offsetof(aigen_parquet_q6_narrow_batch, qty_mask), i8);
  LLVMValueRef disc_mask =
      pq_load_pointer(g, batch,
                      offsetof(aigen_parquet_q6_narrow_batch, disc_mask), i8);
  LLVMValueRef disc_weight =
      pq_load_pointer(g, batch,
                      offsetof(aigen_parquet_q6_narrow_batch, disc_weight), i8);
  LLVMValueRef price =
      pq_load_pointer(g, batch, offsetof(aigen_parquet_q6_narrow_batch, price),
                      dbl);
  LLVMValueRef initial_sum =
      pq_load_field(g, result, offsetof(aigen_parquet_result, sum), i64);
  LLVMValueRef initial_count =
      pq_load_field(g, result, offsetof(aigen_parquet_result, count), i64);
  LLVMValueRef zero64 = pq_int(g, 64, 0);
  LLVMBuildCondBr(g->b, LLVMBuildICmp(g->b, LLVMIntEQ, rows, zero64, ""), done,
                  loop);

  LLVMPositionBuilderAtEnd(g->b, loop);
  LLVMValueRef index = LLVMBuildPhi(g->b, i64, "row.index");
  LLVMValueRef sum = LLVMBuildPhi(g->b, i64, "row.sum");
  LLVMValueRef count = LLVMBuildPhi(g->b, i64, "row.count");
  LLVMAddIncoming(index, &zero64, &entry, 1);
  LLVMAddIncoming(sum, &initial_sum, &entry, 1);
  LLVMAddIncoming(count, &initial_count, &entry, 1);

  LLVMValueRef ship_sel = LLVMBuildZExt(
      g->b, pq_load(g, idx_t[0],
                    pq_indexed(g, ship_idx, idx_t[0], index, "ship.idx.ptr"), 1,
                    "ship.idx"),
      i64, "");
  LLVMValueRef ship_pass = pq_load(
      g, i8, pq_indexed(g, ship_mask, i8, ship_sel, "ship.mask.ptr"), 1,
      "ship.mask");
  LLVMValueRef qty_sel = LLVMBuildZExt(
      g->b, pq_load(g, idx_t[1],
                    pq_indexed(g, qty_idx, idx_t[1], index, "qty.idx.ptr"), 1,
                    "qty.idx"),
      i64, "");
  LLVMValueRef qty_pass = pq_load(
      g, i8, pq_indexed(g, qty_mask, i8, qty_sel, "qty.mask.ptr"), 1,
      "qty.mask");
  LLVMValueRef disc_sel = LLVMBuildZExt(
      g->b, pq_load(g, idx_t[2],
                    pq_indexed(g, disc_idx, idx_t[2], index, "disc.idx.ptr"),
                    1, "disc.idx"),
      i64, "");
  LLVMValueRef disc_pass = pq_load(
      g, i8, pq_indexed(g, disc_mask, i8, disc_sel, "disc.mask.ptr"), 1,
      "disc.mask");
  LLVMValueRef eligible = LLVMBuildAnd(
      g->b, LLVMBuildAnd(g->b, ship_pass, qty_pass, ""), disc_pass, "");
  LLVMBuildCondBr(
      g->b, LLVMBuildICmp(g->b, LLVMIntNE, eligible, pq_int(g, 8, 0), ""),
      pass, next);

  LLVMPositionBuilderAtEnd(g->b, pass);
  LLVMValueRef price_value = pq_load(
      g, dbl, pq_indexed(g, price, dbl, index, "price.ptr"), 8, "price");
  LLVMValueRef scaled = LLVMBuildFAdd(
      g->b,
      LLVMBuildFMul(g->b, price_value, LLVMConstReal(dbl, 100.0), ""),
      LLVMConstReal(dbl, 0.5), "");
  LLVMValueRef cents = LLVMBuildFPToSI(g->b, scaled, i64, "price.cents");
  LLVMValueRef weight = LLVMBuildZExt(
      g->b,
      pq_load(g, i8,
              pq_indexed(g, disc_weight, i8, disc_sel, "disc.weight.ptr"), 1,
              "disc.weight"),
      i64, "");
  LLVMValueRef atom = LLVMBuildMul(g->b, cents, weight, "");
  LLVMValueRef pass_sum = LLVMBuildAdd(g->b, sum, atom, "");
  LLVMValueRef pass_count =
      LLVMBuildAdd(g->b, count, pq_int(g, 64, 1), "");
  LLVMBuildBr(g->b, next);

  LLVMPositionBuilderAtEnd(g->b, next);
  LLVMValueRef next_sum = LLVMBuildPhi(g->b, i64, "next.sum");
  LLVMValueRef next_count = LLVMBuildPhi(g->b, i64, "next.count");
  LLVMAddIncoming(next_sum, &sum, &loop, 1);
  LLVMAddIncoming(next_sum, &pass_sum, &pass, 1);
  LLVMAddIncoming(next_count, &count, &loop, 1);
  LLVMAddIncoming(next_count, &pass_count, &pass, 1);
  LLVMValueRef next_index = LLVMBuildAdd(g->b, index, pq_int(g, 64, 1), "");
  LLVMBuildCondBr(
      g->b, LLVMBuildICmp(g->b, LLVMIntULT, next_index, rows, ""), loop, done);
  LLVMAddIncoming(index, &next_index, &next, 1);
  LLVMAddIncoming(sum, &next_sum, &next, 1);
  LLVMAddIncoming(count, &next_count, &next, 1);

  LLVMPositionBuilderAtEnd(g->b, done);
  LLVMValueRef final_sum = LLVMBuildPhi(g->b, i64, "final.sum");
  LLVMValueRef final_count = LLVMBuildPhi(g->b, i64, "final.count");
  LLVMAddIncoming(final_sum, &initial_sum, &entry, 1);
  LLVMAddIncoming(final_sum, &next_sum, &next, 1);
  LLVMAddIncoming(final_count, &initial_count, &entry, 1);
  LLVMAddIncoming(final_count, &next_count, &next, 1);
  pq_store(g, final_sum,
           pq_field_ptr(g, result, offsetof(aigen_parquet_result, sum), i64), 8);
  pq_store(g, final_count,
           pq_field_ptr(g, result, offsetof(aigen_parquet_result, count), i64),
           8);
  LLVMBuildRetVoid(g->b);
}


static void emit_feature_scan(ParquetGenerator *g) {
  LLVMTypeRef i8 = LLVMInt8TypeInContext(g->c);
  LLVMTypeRef i8p = LLVMPointerType(i8, 0);
  LLVMTypeRef i64 = LLVMInt64TypeInContext(g->c);
  LLVMTypeRef dbl = LLVMDoubleTypeInContext(g->c);
  LLVMTypeRef ft = LLVMFunctionType(LLVMVoidTypeInContext(g->c),
                                    (LLVMTypeRef[]){i8p, i8p}, 2, 0);
  LLVMValueRef f = LLVMAddFunction(g->m, "parquet_q6_scan_features", ft);
  LLVMValueRef batch = LLVMGetParam(f, 0);
  LLVMValueRef result = LLVMGetParam(f, 1);
  LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(g->c, f, "entry");
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(g->c, f, "row");
  LLVMBasicBlockRef pass =
      LLVMAppendBasicBlockInContext(g->c, f, "accumulate");
  LLVMBasicBlockRef next = LLVMAppendBasicBlockInContext(g->c, f, "next");
  LLVMBasicBlockRef done = LLVMAppendBasicBlockInContext(g->c, f, "done");
  LLVMValueRef zero64 = pq_int(g, 64, 0);
  LLVMPositionBuilderAtEnd(g->b, entry);
  LLVMValueRef rows =
      pq_load_field(g, batch, offsetof(aigen_parquet_q6_feature_batch, rows),
                    i64);
  LLVMValueRef ship_feature = pq_load_pointer(
      g, batch, offsetof(aigen_parquet_q6_feature_batch, ship_feature), i8);
  LLVMValueRef qty_feature = pq_load_pointer(
      g, batch, offsetof(aigen_parquet_q6_feature_batch, qty_feature), i8);
  LLVMValueRef disc_feature = pq_load_pointer(
      g, batch, offsetof(aigen_parquet_q6_feature_batch, disc_feature), i8);
  LLVMValueRef price =
      pq_load_pointer(g, batch, offsetof(aigen_parquet_q6_feature_batch, price),
                      dbl);
  LLVMValueRef initial_sum =
      pq_load_field(g, result, offsetof(aigen_parquet_result, sum), i64);
  LLVMValueRef initial_count =
      pq_load_field(g, result, offsetof(aigen_parquet_result, count), i64);
  LLVMBuildCondBr(g->b, LLVMBuildICmp(g->b, LLVMIntEQ, rows, zero64, ""), done,
                  loop);

  LLVMPositionBuilderAtEnd(g->b, loop);
  LLVMValueRef index = LLVMBuildPhi(g->b, i64, "row.index");
  LLVMValueRef sum = LLVMBuildPhi(g->b, i64, "row.sum");
  LLVMValueRef count = LLVMBuildPhi(g->b, i64, "row.count");
  LLVMAddIncoming(index, &zero64, &entry, 1);
  LLVMAddIncoming(sum, &initial_sum, &entry, 1);
  LLVMAddIncoming(count, &initial_count, &entry, 1);
  LLVMValueRef ship_pass =
      pq_load(g, i8, pq_indexed(g, ship_feature, i8, index, "ship.ptr"), 1,
              "ship.feature");
  LLVMValueRef qty_pass =
      pq_load(g, i8, pq_indexed(g, qty_feature, i8, index, "qty.ptr"), 1,
              "qty.feature");
  LLVMValueRef disc_value =
      pq_load(g, i8, pq_indexed(g, disc_feature, i8, index, "disc.ptr"), 1,
              "disc.feature");
  LLVMValueRef eligible = LLVMBuildAnd(
      g->b, LLVMBuildAnd(g->b, ship_pass, qty_pass, ""), disc_value, "");
  LLVMBuildCondBr(
      g->b, LLVMBuildICmp(g->b, LLVMIntNE, eligible, pq_int(g, 8, 0), ""),
      pass, next);

  LLVMPositionBuilderAtEnd(g->b, pass);
  LLVMValueRef price_value = pq_load(
      g, dbl, pq_indexed(g, price, dbl, index, "price.ptr"), 8, "price");
  LLVMValueRef scaled = LLVMBuildFAdd(
      g->b,
      LLVMBuildFMul(g->b, price_value, LLVMConstReal(dbl, 100.0), ""),
      LLVMConstReal(dbl, 0.5), "");
  LLVMValueRef cents = LLVMBuildFPToSI(g->b, scaled, i64, "price.cents");
  LLVMValueRef weight = LLVMBuildZExt(g->b, disc_value, i64, "");
  LLVMValueRef atom = LLVMBuildMul(g->b, cents, weight, "");
  LLVMValueRef pass_sum = LLVMBuildAdd(g->b, sum, atom, "");
  LLVMValueRef pass_count = LLVMBuildAdd(g->b, count, pq_int(g, 64, 1), "");
  LLVMBuildBr(g->b, next);

  LLVMPositionBuilderAtEnd(g->b, next);
  LLVMValueRef next_sum = LLVMBuildPhi(g->b, i64, "next.sum");
  LLVMValueRef next_count = LLVMBuildPhi(g->b, i64, "next.count");
  LLVMAddIncoming(next_sum, &sum, &loop, 1);
  LLVMAddIncoming(next_sum, &pass_sum, &pass, 1);
  LLVMAddIncoming(next_count, &count, &loop, 1);
  LLVMAddIncoming(next_count, &pass_count, &pass, 1);
  LLVMValueRef next_index = LLVMBuildAdd(g->b, index, pq_int(g, 64, 1), "");
  LLVMBuildCondBr(
      g->b, LLVMBuildICmp(g->b, LLVMIntULT, next_index, rows, ""), loop, done);
  LLVMAddIncoming(index, &next_index, &next, 1);
  LLVMAddIncoming(sum, &next_sum, &next, 1);
  LLVMAddIncoming(count, &next_count, &next, 1);

  LLVMPositionBuilderAtEnd(g->b, done);
  LLVMValueRef final_sum = LLVMBuildPhi(g->b, i64, "final.sum");
  LLVMValueRef final_count = LLVMBuildPhi(g->b, i64, "final.count");
  LLVMAddIncoming(final_sum, &initial_sum, &entry, 1);
  LLVMAddIncoming(final_sum, &next_sum, &next, 1);
  LLVMAddIncoming(final_count, &initial_count, &entry, 1);
  LLVMAddIncoming(final_count, &next_count, &next, 1);
  pq_store(g, final_sum,
           pq_field_ptr(g, result, offsetof(aigen_parquet_result, sum), i64), 8);
  pq_store(g, final_count,
           pq_field_ptr(g, result, offsetof(aigen_parquet_result, count), i64),
           8);
  LLVMBuildRetVoid(g->b);
}

LLVMModuleRef aigen_parquet_codegen(LLVMContextRef context,
                                    const uint32_t index_bytes[3],
                                    const uint64_t width_masks[3],
                                    char *error, size_t cap) {
  ParquetGenerator g = {context, NULL, LLVMCreateBuilderInContext(context)};
  if (!g.b) {
    snprintf(error, cap, "parquet codegen: builder allocation failed");
    return NULL;
  }
  g.m = LLVMModuleCreateWithNameInContext("parquet_q6", context);
  for (unsigned column = 0; column < 3; ++column) {
    for (unsigned width = 1; width <= 16; ++width)
      if (width_masks[column] & (UINT64_C(1) << width)) {
        emit_decode_function(&g, column, width, index_bytes[column], 0, error,
                             cap);
        emit_decode_function(&g, column, width, index_bytes[column], 1, error,
                             cap);
      }
  }
  emit_narrow_scan(&g, index_bytes);
  emit_feature_scan(&g);
  LLVMDisposeBuilder(g.b);
  return g.m;
}
