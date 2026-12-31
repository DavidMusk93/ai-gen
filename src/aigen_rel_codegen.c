#include "aigen_rel_codegen.h"
#include "aigen_rel_exec.h"
#include "aigen_rel_host.h"
#include "aigen_rel_policy.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct {
  LLVMContextRef context;
  LLVMModuleRef module;
  LLVMBuilderRef builder;
  const aigen_rel_plan *plan;
  const char **error;
  LLVMTypeRef t_void;
  LLVMTypeRef t_i1;
  LLVMTypeRef t_i8;
  LLVMTypeRef t_i32;
  LLVMTypeRef t_i64;
  LLVMTypeRef t_f64;
  LLVMTypeRef p_i8;
  unsigned like_global;
  int failed;
} RelGen;

typedef enum { REL_SIDE_IN = 0, REL_SIDE_BUILD = 1 } rel_column_side;

typedef enum {
  EV_I64 = 0,
  EV_F64 = 1,
  EV_STR = 2,
  EV_BOOL = 3
} EmitKind;

typedef struct {
  EmitKind kind;
  aigen_rel_type typed;
  LLVMValueRef value;
  LLVMValueRef ptr;
  LLVMValueRef len;
} EmitValue;

#define REL_EXPR_CACHE_SIZE 64u

typedef struct {
  uint32_t valid;
  uint32_t index;
  uint8_t side;
  LLVMValueRef row;
  LLVMBasicBlockRef block;
  EmitValue value;
} RelExprCacheEntry;

typedef struct {
  RelGen *g;
  LLVMValueRef io;
  LLVMValueRef in_col[AIGEN_REL_IO_COLUMNS];
  LLVMValueRef in_base[AIGEN_REL_IO_COLUMNS];
  LLVMValueRef out_col[AIGEN_REL_IO_COLUMNS];
  LLVMValueRef build_col[AIGEN_REL_IO_COLUMNS];
  LLVMValueRef build_base[AIGEN_REL_IO_COLUMNS];
  LLVMValueRef in_sel;
  LLVMValueRef build_sel;
  LLVMValueRef out_sel;
  uint32_t branchless_and_index;
  RelExprCacheEntry cache[REL_EXPR_CACHE_SIZE];
} FnGen;

static LLVMValueRef c_i1(RelGen *g, int value) {
  return LLVMConstInt(g->t_i1, (uint64_t)(value != 0), 0);
}

static LLVMValueRef c_i8(RelGen *g, uint64_t value) {
  return LLVMConstInt(g->t_i8, value, 0);
}

static LLVMValueRef c_i32(RelGen *g, int64_t value) {
  return LLVMConstInt(g->t_i32, (uint64_t)(int64_t)value, 1);
}

static LLVMValueRef c_i64(RelGen *g, int64_t value) {
  return LLVMConstInt(g->t_i64, (uint64_t)value, 1);
}

static LLVMValueRef cast_ptr(RelGen *g, LLVMValueRef value, LLVMTypeRef type) {
  return LLVMBuildBitCast(g->builder, value, LLVMPointerType(type, 0), "");
}

static LLVMValueRef io_field(FnGen *f, size_t offset, LLVMTypeRef pointer_type) {
  RelGen *g = f->g;
  LLVMValueRef index = c_i64(g, (int64_t)offset);
  LLVMValueRef base = LLVMBuildInBoundsGEP2(g->builder, g->t_i8, f->io, &index,
                                            1, "");
  return LLVMBuildBitCast(g->builder, base, LLVMPointerType(pointer_type, 0),
                          "");
}

static LLVMValueRef load_i64_field(FnGen *f, size_t offset) {
  RelGen *g = f->g;
  LLVMValueRef value =
      LLVMBuildLoad2(g->builder, g->t_i64, io_field(f, offset, g->t_i64), "");
  LLVMSetAlignment(value, 8);
  return value;
}

static void store_i64_field(FnGen *f, size_t offset, LLVMValueRef value) {
  RelGen *g = f->g;
  LLVMValueRef store =
      LLVMBuildStore(g->builder, value, io_field(f, offset, g->t_i64));
  LLVMSetAlignment(store, 8);
}

static LLVMValueRef load_pointer_field(FnGen *f, size_t offset) {
  RelGen *g = f->g;
  return LLVMBuildLoad2(g->builder, g->p_i8,
                        io_field(f, offset, g->p_i8), "");
}

static LLVMValueRef array_field_pointer(FnGen *f, size_t base, uint32_t index) {
  return load_pointer_field(f, base + (size_t)index * sizeof(void *));
}

static int node_has_selection(const aigen_rel_plan *plan, uint32_t node) {
  return plan->node[node].kind == AIGEN_REL_NODE_FILTER;
}

static void preload_columns(FnGen *f, LLVMValueRef *target, size_t base,
                            uint32_t count) {
  for (uint32_t index = 0; index < count; ++index)
    target[index] = array_field_pointer(f, base, index);
}

static LLVMValueRef element_pointer(RelGen *g, LLVMValueRef base,
                                    LLVMTypeRef type, LLVMValueRef row) {
  LLVMValueRef pointer = cast_ptr(g, base, type);
  return LLVMBuildInBoundsGEP2(g->builder, type, pointer, &row, 1, "");
}

static LLVMValueRef selected_row(FnGen *f, LLVMValueRef selection,
                                 LLVMValueRef row) {
  RelGen *g = f->g;
  LLVMValueRef value = LLVMBuildLoad2(
      g->builder, g->t_i64,
      element_pointer(g, selection, g->t_i64, row), "");
  LLVMSetAlignment(value, 8);
  return value;
}

static LLVMValueRef load_i64_cell(RelGen *g, LLVMValueRef base,
                                  aigen_rel_type type, LLVMValueRef row) {
  if (type == AIGEN_REL_TYPE_I32 || type == AIGEN_REL_TYPE_DATE) {
    LLVMValueRef value =
        LLVMBuildLoad2(g->builder, g->t_i32,
                       element_pointer(g, base, g->t_i32, row), "");
    LLVMSetAlignment(value, 4);
    return LLVMBuildSExt(g->builder, value, g->t_i64, "");
  }
  LLVMValueRef value =
      LLVMBuildLoad2(g->builder, g->t_i64,
                     element_pointer(g, base, g->t_i64, row), "");
  LLVMSetAlignment(value, 8);
  return value;
}

static void store_i64_cell(RelGen *g, LLVMValueRef base, aigen_rel_type type,
                           LLVMValueRef row, LLVMValueRef value) {
  if (type == AIGEN_REL_TYPE_I32 || type == AIGEN_REL_TYPE_DATE) {
    LLVMValueRef truncated = LLVMBuildTrunc(g->builder, value, g->t_i32, "");
    LLVMValueRef store = LLVMBuildStore(
        g->builder, truncated, element_pointer(g, base, g->t_i32, row));
    LLVMSetAlignment(store, 4);
  } else {
    LLVMValueRef store = LLVMBuildStore(
        g->builder, value, element_pointer(g, base, g->t_i64, row));
    LLVMSetAlignment(store, 8);
  }
}

static void copy_cell(RelGen *g, aigen_rel_type type, LLVMValueRef source,
                      LLVMValueRef source_row, LLVMValueRef target,
                      LLVMValueRef target_row) {
  switch (type) {
  case AIGEN_REL_TYPE_I32:
  case AIGEN_REL_TYPE_DATE: {
    LLVMValueRef value =
        LLVMBuildLoad2(g->builder, g->t_i32,
                       element_pointer(g, source, g->t_i32, source_row), "");
    LLVMSetAlignment(value, 4);
    LLVMValueRef store = LLVMBuildStore(
        g->builder, value,
        element_pointer(g, target, g->t_i32, target_row));
    LLVMSetAlignment(store, 4);
    break;
  }
  case AIGEN_REL_TYPE_I64:
  case AIGEN_REL_TYPE_DEC2:
  case AIGEN_REL_TYPE_DEC4:
  case AIGEN_REL_TYPE_DEC6: {
    LLVMValueRef value =
        LLVMBuildLoad2(g->builder, g->t_i64,
                       element_pointer(g, source, g->t_i64, source_row), "");
    LLVMSetAlignment(value, 8);
    LLVMValueRef store = LLVMBuildStore(
        g->builder, value,
        element_pointer(g, target, g->t_i64, target_row));
    LLVMSetAlignment(store, 8);
    break;
  }
  case AIGEN_REL_TYPE_F64: {
    LLVMValueRef value =
        LLVMBuildLoad2(g->builder, g->t_f64,
                       element_pointer(g, source, g->t_f64, source_row), "");
    LLVMSetAlignment(value, 8);
    LLVMValueRef store = LLVMBuildStore(
        g->builder, value,
        element_pointer(g, target, g->t_f64, target_row));
    LLVMSetAlignment(store, 8);
    break;
  }
  case AIGEN_REL_TYPE_STR: {
    /* Slices are one packed 64-bit word; a 64-bit copy keeps offset/length together. */
    LLVMValueRef value =
        LLVMBuildLoad2(g->builder, g->t_i64,
                       element_pointer(g, source, g->t_i64, source_row), "");
    LLVMSetAlignment(value, 4);
    LLVMValueRef store = LLVMBuildStore(
        g->builder, value,
        element_pointer(g, target, g->t_i64, target_row));
    LLVMSetAlignment(store, 4);
    break;
  }
  }
}

static LLVMValueRef column_data(FnGen *f, rel_column_side side, uint32_t col) {
  return side == REL_SIDE_IN ? f->in_col[col] : f->build_col[col];
}

static LLVMValueRef column_base(FnGen *f, rel_column_side side, uint32_t col) {
  return side == REL_SIDE_IN ? f->in_base[col] : f->build_base[col];
}

static LLVMValueRef emit_str_base(FnGen *f, uint32_t index,
                                  rel_column_side side) {
  const aigen_rel_expr *expr = &f->g->plan->expr[index];
  if (expr->kind == AIGEN_REL_EXPR_COLUMN)
    return column_base(f, side, expr->column);
  if (expr->kind == AIGEN_REL_EXPR_STR_SUBSTR)
    return emit_str_base(f, expr->left, side);
  return NULL;
}

static void store_str_slice_ptr(RelGen *g, LLVMValueRef target_base,
                                LLVMValueRef row, LLVMValueRef base_ptr,
                                LLVMValueRef ptr, LLVMValueRef len) {
  LLVMValueRef base_int = LLVMBuildPtrToInt(g->builder, base_ptr, g->t_i64, "");
  LLVMValueRef ptr_int = LLVMBuildPtrToInt(g->builder, ptr, g->t_i64, "");
  LLVMValueRef offset_raw = LLVMBuildSub(g->builder, ptr_int, base_int, "");
  LLVMValueRef packed = LLVMBuildOr(g->builder,
      LLVMBuildAnd(g->builder, offset_raw, c_i64(g, 0xFFFFFFFFFFll), ""),
      LLVMBuildShl(g->builder, LLVMBuildAnd(g->builder,
          LLVMBuildZExt(g->builder, len, g->t_i64, ""),
          c_i64(g, 0xFFFFFFll), ""), c_i64(g, 40), ""), "");
  LLVMValueRef word_store = LLVMBuildStore(
      g->builder, packed, element_pointer(g, target_base, g->t_i64, row));
  LLVMSetAlignment(word_store, 8);
}

static void store_zero_cell(RelGen *g, aigen_rel_type type,
                            LLVMValueRef target, LLVMValueRef row) {
  switch (type) {
  case AIGEN_REL_TYPE_I32:
  case AIGEN_REL_TYPE_DATE: {
    LLVMValueRef store =
        LLVMBuildStore(g->builder, c_i32(g, 0),
                       element_pointer(g, target, g->t_i32, row));
    LLVMSetAlignment(store, 4);
    break;
  }
  case AIGEN_REL_TYPE_I64:
  case AIGEN_REL_TYPE_DEC2:
  case AIGEN_REL_TYPE_DEC4:
  case AIGEN_REL_TYPE_DEC6: {
    LLVMValueRef store =
        LLVMBuildStore(g->builder, c_i64(g, 0),
                       element_pointer(g, target, g->t_i64, row));
    LLVMSetAlignment(store, 8);
    break;
  }
  case AIGEN_REL_TYPE_F64: {
    LLVMValueRef store =
        LLVMBuildStore(g->builder, LLVMConstNull(g->t_f64),
                       element_pointer(g, target, g->t_f64, row));
    LLVMSetAlignment(store, 8);
    break;
  }
  case AIGEN_REL_TYPE_STR: {
    LLVMValueRef store =
        LLVMBuildStore(g->builder, c_i64(g, 0),
                       element_pointer(g, target, g->t_i64, row));
    LLVMSetAlignment(store, 4);
    break;
  }
  }
}

static LLVMValueRef host_hash_bytes_function(RelGen *g);

static LLVMTypeRef int_type_for_bytes(RelGen *g, unsigned bytes) {
  switch (bytes) {
  case 8:
    return g->t_i64;
  case 4:
    return g->t_i32;
  case 2:
    return LLVMInt16TypeInContext(g->context);
  default:
    return g->t_i8;
  }
}

static LLVMValueRef emit_unaligned_load(RelGen *g, LLVMValueRef pointer,
                                        uint32_t offset, unsigned bytes) {
  LLVMTypeRef type = int_type_for_bytes(g, bytes);
  LLVMValueRef index = c_i64(g, offset);
  LLVMValueRef address =
      LLVMBuildGEP2(g->builder, g->t_i8, pointer, &index, 1, "");
  LLVMValueRef typed = cast_ptr(g, address, type);
  LLVMValueRef value = LLVMBuildLoad2(g->builder, type, typed, "");
  LLVMSetAlignment(value, 1);
  return value;
}

static LLVMValueRef emit_const_bytes_equal(RelGen *g, LLVMValueRef pointer,
                                           const char *text, uint32_t length) {
  if (length == 0)
    return c_i1(g, 1);
  if (length < 8u) {
    uint64_t packed = 0;
    for (unsigned byte_index = 0; byte_index < length; ++byte_index)
      packed |= (uint64_t)(unsigned char)text[byte_index]
                << (8u * byte_index);
    LLVMValueRef loaded = emit_unaligned_load(g, pointer, 0, 8);
    uint64_t mask = (UINT64_C(1) << (length * 8u)) - 1u;
    LLVMValueRef masked =
        LLVMBuildAnd(g->builder, loaded, c_i64(g, (int64_t)mask), "");
    return LLVMBuildICmp(g->builder, LLVMIntEQ, masked,
                         c_i64(g, (int64_t)packed), "");
  }
  LLVMValueRef equal = c_i1(g, 1);
  static const unsigned chunk_sizes[4] = {8, 4, 2, 1};
  uint32_t offset = 0;
  for (unsigned chunk_index = 0; chunk_index < 4; ++chunk_index) {
    unsigned bytes = chunk_sizes[chunk_index];
    while (length - offset >= bytes) {
      uint64_t packed = 0;
      for (unsigned byte_index = 0; byte_index < bytes; ++byte_index)
        packed |= (uint64_t)(unsigned char)text[offset + byte_index]
                  << (8u * byte_index);
      LLVMValueRef loaded = emit_unaligned_load(g, pointer, offset, bytes);
      LLVMValueRef expected =
          LLVMConstInt(int_type_for_bytes(g, bytes), packed, 0);
      LLVMValueRef compared =
          LLVMBuildICmp(g->builder, LLVMIntEQ, loaded, expected, "");
      equal = LLVMBuildAnd(g->builder, equal, compared, "");
      offset += bytes;
    }
  }
  return equal;
}

/* Dynamic byte equality over `length` bytes; leaves the builder in the done
 * block with the i1 result dominating subsequent emission. */
static LLVMValueRef emit_bytes_equal_loop(RelGen *g, LLVMValueRef left,
                                          LLVMValueRef right,
                                          LLVMValueRef length) {
  LLVMBasicBlockRef start = LLVMGetInsertBlock(g->builder);
  LLVMValueRef function = LLVMGetBasicBlockParent(start);
  LLVMBasicBlockRef loop =
      LLVMAppendBasicBlockInContext(g->context, function, "bytes.loop");
  LLVMBasicBlockRef step =
      LLVMAppendBasicBlockInContext(g->context, function, "bytes.step");
  LLVMBasicBlockRef done =
      LLVMAppendBasicBlockInContext(g->context, function, "bytes.done");
  LLVMValueRef zero = c_i64(g, 0);
  LLVMBuildCondBr(g->builder,
                  LLVMBuildICmp(g->builder, LLVMIntEQ, length, zero, ""), done,
                  loop);
  LLVMPositionBuilderAtEnd(g->builder, loop);
  LLVMValueRef index = LLVMBuildPhi(g->builder, g->t_i64, "byte");
  LLVMValueRef left_address =
      LLVMBuildInBoundsGEP2(g->builder, g->t_i8, left, &index, 1, "");
  LLVMValueRef right_address =
      LLVMBuildInBoundsGEP2(g->builder, g->t_i8, right, &index, 1, "");
  LLVMValueRef left_byte =
      LLVMBuildLoad2(g->builder, g->t_i8, left_address, "");
  LLVMValueRef right_byte =
      LLVMBuildLoad2(g->builder, g->t_i8, right_address, "");
  LLVMValueRef equal = LLVMBuildICmp(g->builder, LLVMIntEQ, left_byte,
                                     right_byte, "");
  LLVMBuildCondBr(g->builder, equal, step, done);
  LLVMPositionBuilderAtEnd(g->builder, step);
  LLVMValueRef next = LLVMBuildAdd(g->builder, index, c_i64(g, 1), "");
  LLVMValueRef more = LLVMBuildICmp(g->builder, LLVMIntULT, next, length, "");
  LLVMBuildCondBr(g->builder, more, loop, done);
  LLVMValueRef index_in[2] = {zero, next};
  LLVMBasicBlockRef index_blocks[2] = {start, step};
  LLVMAddIncoming(index, index_in, index_blocks, 2);
  LLVMPositionBuilderAtEnd(g->builder, done);
  LLVMValueRef result = LLVMBuildPhi(g->builder, g->t_i1, "bytes.equal");
  LLVMValueRef true_value = c_i1(g, 1), false_value = c_i1(g, 0);
  LLVMValueRef result_in[3] = {true_value, false_value, true_value};
  LLVMBasicBlockRef result_blocks[3] = {start, loop, step};
  LLVMAddIncoming(result, result_in, result_blocks, 3);
  return result;
}

static LLVMValueRef emit_branch_equal(RelGen *g, LLVMValueRef pointer,
                                      LLVMValueRef length_i32,
                                      const char *text, uint32_t text_length) {
  if (text_length <= 64u) {
    /* Raw mappings keep one readable zero page past EOF, so a masked overread
     * of up to 64 bytes stays valid while the length predicate rejects it. */
    LLVMValueRef same_length = LLVMBuildICmp(
        g->builder, LLVMIntEQ, length_i32, c_i32(g, text_length), "");
    LLVMValueRef equal = emit_const_bytes_equal(g, pointer, text, text_length);
    return LLVMBuildAnd(g->builder, same_length, equal, "str.equal");
  }
  LLVMBasicBlockRef start = LLVMGetInsertBlock(g->builder);
  LLVMValueRef function = LLVMGetBasicBlockParent(start);
  LLVMBasicBlockRef compare =
      LLVMAppendBasicBlockInContext(g->context, function, "str.compare");
  LLVMBasicBlockRef merge =
      LLVMAppendBasicBlockInContext(g->context, function, "str.merge");
  LLVMValueRef same_length = LLVMBuildICmp(
      g->builder, LLVMIntEQ, length_i32, c_i32(g, text_length), "");
  LLVMBuildCondBr(g->builder, same_length, compare, merge);
  LLVMPositionBuilderAtEnd(g->builder, compare);
  LLVMValueRef equal =
      emit_const_bytes_equal(g, pointer, text, text_length);
  LLVMBuildBr(g->builder, merge);
  LLVMPositionBuilderAtEnd(g->builder, merge);
  LLVMValueRef result = LLVMBuildPhi(g->builder, g->t_i1, "str.equal");
  LLVMValueRef values[2] = {c_i1(g, 0), equal};
  LLVMBasicBlockRef blocks[2] = {start, compare};
  LLVMAddIncoming(result, values, blocks, 2);
  return result;
}

static LLVMValueRef emit_affix(RelGen *g, LLVMValueRef pointer,
                               LLVMValueRef length_i32, const char *text,
                               uint32_t text_length, int suffix) {
  LLVMBasicBlockRef start = LLVMGetInsertBlock(g->builder);
  LLVMValueRef function = LLVMGetBasicBlockParent(start);
  LLVMBasicBlockRef compare =
      LLVMAppendBasicBlockInContext(g->context, function, "str.compare");
  LLVMBasicBlockRef merge =
      LLVMAppendBasicBlockInContext(g->context, function, "str.merge");
  LLVMValueRef literal_length = c_i32(g, text_length);
  LLVMValueRef long_enough = LLVMBuildICmp(
      g->builder, LLVMIntUGE, length_i32, literal_length, "");
  LLVMBuildCondBr(g->builder, long_enough, compare, merge);
  LLVMPositionBuilderAtEnd(g->builder, compare);
  LLVMValueRef start_pointer = pointer;
  if (suffix && text_length > 0) {
    LLVMValueRef difference =
        LLVMBuildSub(g->builder, length_i32, literal_length, "");
    LLVMValueRef wide = LLVMBuildZExt(g->builder, difference, g->t_i64, "");
    start_pointer =
        LLVMBuildInBoundsGEP2(g->builder, g->t_i8, pointer, &wide, 1, "");
  }
  LLVMValueRef equal =
      emit_const_bytes_equal(g, start_pointer, text, text_length);
  LLVMBuildBr(g->builder, merge);
  LLVMPositionBuilderAtEnd(g->builder, merge);
  LLVMValueRef result = LLVMBuildPhi(g->builder, g->t_i1, "str.affix");
  LLVMValueRef values[2] = {c_i1(g, 0), equal};
  LLVMBasicBlockRef blocks[2] = {start, compare};
  LLVMAddIncoming(result, values, blocks, 2);
  return result;
}

static LLVMValueRef emit_string_equality(RelGen *g,
                                         const aigen_rel_plan *plan,
                                         EmitValue left, uint32_t left_index,
                                         EmitValue right,
                                         uint32_t right_index) {
  if (plan->expr[left_index].kind == AIGEN_REL_EXPR_CONST_STR)
    return emit_branch_equal(g, right.ptr, right.len,
                             plan->expr[left_index].text,
                             plan->expr[left_index].text_length);
  if (plan->expr[right_index].kind == AIGEN_REL_EXPR_CONST_STR)
    return emit_branch_equal(g, left.ptr, left.len,
                             plan->expr[right_index].text,
                             plan->expr[right_index].text_length);
  LLVMBasicBlockRef start = LLVMGetInsertBlock(g->builder);
  LLVMValueRef function = LLVMGetBasicBlockParent(start);
  LLVMBasicBlockRef compare =
      LLVMAppendBasicBlockInContext(g->context, function, "str.compare");
  LLVMBasicBlockRef merge =
      LLVMAppendBasicBlockInContext(g->context, function, "str.merge");
  LLVMValueRef same_length =
      LLVMBuildICmp(g->builder, LLVMIntEQ, left.len, right.len, "");
  LLVMBuildCondBr(g->builder, same_length, compare, merge);
  LLVMPositionBuilderAtEnd(g->builder, compare);
  LLVMValueRef wide = LLVMBuildZExt(g->builder, left.len, g->t_i64, "");
  LLVMValueRef equal = emit_bytes_equal_loop(g, left.ptr, right.ptr, wide);
  LLVMBasicBlockRef end = LLVMGetInsertBlock(g->builder);
  LLVMBuildBr(g->builder, merge);
  LLVMPositionBuilderAtEnd(g->builder, merge);
  LLVMValueRef result = LLVMBuildPhi(g->builder, g->t_i1, "str.equal");
  LLVMValueRef values[2] = {c_i1(g, 0), equal};
  LLVMBasicBlockRef blocks[2] = {start, end};
  LLVMAddIncoming(result, values, blocks, 2);
  return result;
}

static int plan_expr_has_string(const aigen_rel_plan *plan, uint32_t index,
                                const aigen_rel_node *schema) {
  if (index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  switch (expr->kind) {
  case AIGEN_REL_EXPR_COLUMN:
    return expr->column < schema->out_count &&
           schema->out_types[expr->column] == AIGEN_REL_TYPE_STR;
  case AIGEN_REL_EXPR_CONST_STR:
  case AIGEN_REL_EXPR_STR_STARTS:
  case AIGEN_REL_EXPR_STR_ENDS:
  case AIGEN_REL_EXPR_STR_LIKE:
  case AIGEN_REL_EXPR_STR_SUBSTR:
    return 1;
  case AIGEN_REL_EXPR_NOT:
  case AIGEN_REL_EXPR_DATE_YEAR:
    return plan_expr_has_string(plan, expr->left, schema);
  case AIGEN_REL_EXPR_CONST_I64:
    return 0;
  default:
    return plan_expr_has_string(plan, expr->left, schema) ||
           plan_expr_has_string(plan, expr->right, schema);
  }
}

static int plan_expr_is_string_leaf(const aigen_rel_plan *plan, uint32_t index,
                                    const aigen_rel_node *schema) {
  if (index >= plan->expr_count)
    return 0;
  aigen_rel_expr_kind kind = plan->expr[index].kind;
  if (kind != AIGEN_REL_EXPR_EQ && kind != AIGEN_REL_EXPR_NE &&
      kind != AIGEN_REL_EXPR_LT && kind != AIGEN_REL_EXPR_LE &&
      kind != AIGEN_REL_EXPR_GT && kind != AIGEN_REL_EXPR_GE)
    return 0;
  return plan_expr_has_string(plan, index, schema);
}

static int plan_expr_uses_short_circuit(const aigen_rel_plan *plan,
                                        uint32_t index,
                                        const aigen_rel_node *schema) {
  if (index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  if (expr->kind == AIGEN_REL_EXPR_AND || expr->kind == AIGEN_REL_EXPR_OR) {
    int leaf_or =
        expr->kind == AIGEN_REL_EXPR_OR &&
        plan_expr_is_string_leaf(plan, expr->left, schema) &&
        plan_expr_is_string_leaf(plan, expr->right, schema);
    if (plan_expr_has_string(plan, expr->left, schema) &&
        plan_expr_has_string(plan, expr->right, schema) && !leaf_or)
      return 1;
    return plan_expr_uses_short_circuit(plan, expr->left, schema) ||
           plan_expr_uses_short_circuit(plan, expr->right, schema);
  }
  if (expr->kind == AIGEN_REL_EXPR_NOT ||
      expr->kind == AIGEN_REL_EXPR_DATE_YEAR)
    return plan_expr_uses_short_circuit(plan, expr->left, schema);
  if (expr->kind == AIGEN_REL_EXPR_COLUMN ||
      expr->kind == AIGEN_REL_EXPR_CONST_I64 ||
      expr->kind == AIGEN_REL_EXPR_CONST_STR ||
      expr->kind == AIGEN_REL_EXPR_STR_STARTS ||
      expr->kind == AIGEN_REL_EXPR_STR_ENDS ||
      expr->kind == AIGEN_REL_EXPR_STR_LIKE ||
      expr->kind == AIGEN_REL_EXPR_STR_SUBSTR)
    return 0;
  return plan_expr_uses_short_circuit(plan, expr->left, schema) ||
         plan_expr_uses_short_circuit(plan, expr->right, schema);
}

int aigen_rel_filter_short_circuit(const aigen_rel_plan *plan,
                                   uint32_t node_index) {
  if (!plan || node_index >= plan->node_count)
    return 0;
  const aigen_rel_node *node = &plan->node[node_index];
  if (node->kind != AIGEN_REL_NODE_FILTER)
    return 0;
  uint32_t input = node->u.filter.input;
  if (input >= plan->node_count)
    return 0;
  return plan_expr_uses_short_circuit(plan, node->u.filter.predicate,
                                      &plan->node[input]);
}

static EmitValue emit_expr(FnGen *f, uint32_t index,
                           const aigen_rel_node *schema,
                           rel_column_side side, LLVMValueRef row);

static int emit_collect_string_in(const aigen_rel_plan *plan, uint32_t index,
                                  uint32_t depth, uint32_t *column_expr,
                                  uint32_t *same_column, uint32_t *literal_expr,
                                  uint32_t *count) {
  if (depth > 8u || index >= plan->expr_count || *count >= 4u)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  if (expr->kind == AIGEN_REL_EXPR_OR) {
    return emit_collect_string_in(plan, expr->left, depth + 1u, column_expr,
                                  same_column, literal_expr, count) &&
           emit_collect_string_in(plan, expr->right, depth + 1u, column_expr,
                                  same_column, literal_expr, count);
  }
  if (expr->kind != AIGEN_REL_EXPR_EQ)
    return 0;
  uint32_t col = 0;
  uint32_t lit = 0;
  if (plan->expr[expr->left].kind == AIGEN_REL_EXPR_COLUMN &&
      plan->expr[expr->right].kind == AIGEN_REL_EXPR_CONST_STR) {
    col = expr->left;
    lit = expr->right;
  } else if (plan->expr[expr->right].kind == AIGEN_REL_EXPR_COLUMN &&
             plan->expr[expr->left].kind == AIGEN_REL_EXPR_CONST_STR) {
    col = expr->right;
    lit = expr->left;
  } else {
    return 0;
  }
  uint32_t column = plan->expr[col].column;
  if (plan->expr[lit].text_length > 8u)
    return 0;
  if (*count == 0) {
    *column_expr = col;
    *same_column = column;
  } else if (column != *same_column || plan->expr[col].column != *same_column) {
    return 0;
  }
  literal_expr[(*count)++] = lit;
  return 1;
}

static EmitValue emit_expr_impl(FnGen *f, uint32_t index,
                                const aigen_rel_node *schema,
                                rel_column_side side, LLVMValueRef row) {
  RelGen *g = f->g;
  const aigen_rel_expr *expr = &g->plan->expr[index];
  EmitValue result;
  memset(&result, 0, sizeof(result));
  if (expr->kind == AIGEN_REL_EXPR_OR) {
    uint32_t column_expr = 0;
    uint32_t same_column = 0;
    uint32_t literals[4];
    uint32_t count = 0;
    if (emit_collect_string_in(g->plan, index, 0, &column_expr, &same_column,
                               literals, &count) && count >= 2u) {
      EmitValue column = emit_expr(f, column_expr, schema, side, row);
      LLVMValueRef word = emit_unaligned_load(g, column.ptr, 0, 8);
      LLVMValueRef combined = c_i1(g, 0);
      for (uint32_t i = 0; i < count; ++i) {
        const aigen_rel_expr *lit = &g->plan->expr[literals[i]];
        uint32_t length = lit->text_length;
        uint64_t packed = 0;
        for (uint32_t b = 0; b < length; ++b)
          packed |= (uint64_t)(unsigned char)lit->text[b] << (8u * b);
        LLVMValueRef compared_word = word;
        if (length < 8u) {
          uint64_t mask = (UINT64_C(1) << (length * 8u)) - 1u;
          compared_word =
              LLVMBuildAnd(g->builder, word, c_i64(g, (int64_t)mask), "");
        }
        LLVMValueRef same_bytes = LLVMBuildICmp(
            g->builder, LLVMIntEQ, compared_word,
            c_i64(g, (int64_t)packed), "");
        LLVMValueRef same_length = LLVMBuildICmp(
            g->builder, LLVMIntEQ, column.len,
            c_i32(g, (int32_t)length), "");
        LLVMValueRef equal =
            LLVMBuildAnd(g->builder, same_bytes, same_length, "");
        combined = LLVMBuildOr(g->builder, combined, equal, "");
      }
      result.kind = EV_BOOL;
      result.typed = AIGEN_REL_TYPE_I64;
      result.value = LLVMBuildZExt(g->builder, combined, g->t_i64, "");
      return result;
    }
  }
  switch (expr->kind) {
  case AIGEN_REL_EXPR_COLUMN: {
    uint32_t column = expr->column;
    aigen_rel_type type = schema->out_types[column];
    result.typed = type;
    LLVMValueRef data = column_data(f, side, column);
    if (type == AIGEN_REL_TYPE_STR) {
      LLVMValueRef packed =
          LLVMBuildLoad2(g->builder, g->t_i64,
                         element_pointer(g, data, g->t_i64, row), "");
      LLVMSetAlignment(packed, 8);
      LLVMValueRef offset =
          LLVMBuildAnd(g->builder, packed, c_i64(g, 0xFFFFFFFFFFll), "");
      LLVMValueRef length_wide = LLVMBuildLShr(
          g->builder, packed, c_i64(g, 40), "");
      LLVMValueRef length =
          LLVMBuildTrunc(g->builder, length_wide, g->t_i32, "");
      LLVMValueRef base = column_base(f, side, column);
      result.kind = EV_STR;
      result.ptr =
          LLVMBuildInBoundsGEP2(g->builder, g->t_i8, base, &offset, 1, "");
      result.len = length;
    } else if (type == AIGEN_REL_TYPE_F64) {
      result.kind = EV_F64;
      LLVMValueRef value =
          LLVMBuildLoad2(g->builder, g->t_f64,
                         element_pointer(g, data, g->t_f64, row), "");
      LLVMSetAlignment(value, 8);
      result.value = value;
    } else {
      result.kind = EV_I64;
      result.value = load_i64_cell(g, data, type, row);
    }
    return result;
  }
  case AIGEN_REL_EXPR_CONST_I64:
    result.kind = EV_I64;
    result.typed = AIGEN_REL_TYPE_I64;
    result.value = c_i64(g, expr->value);
    return result;
  case AIGEN_REL_EXPR_CONST_STR:
    result.kind = EV_STR;
    result.typed = AIGEN_REL_TYPE_STR;
    result.ptr = LLVMBuildGlobalStringPtr(g->builder,
                                          expr->text ? expr->text : "", "lit");
    result.len = c_i32(g, expr->text_length);
    return result;
  case AIGEN_REL_EXPR_ADD:
  case AIGEN_REL_EXPR_SUB:
  case AIGEN_REL_EXPR_MUL: {
    EmitValue left = emit_expr(f, expr->left, schema, side, row);
    EmitValue right = emit_expr(f, expr->right, schema, side, row);
    result.kind = EV_I64;
    result.typed = AIGEN_REL_TYPE_I64;
    if (expr->kind == AIGEN_REL_EXPR_ADD)
      result.value = LLVMBuildAdd(g->builder, left.value, right.value, "");
    else if (expr->kind == AIGEN_REL_EXPR_SUB)
      result.value = LLVMBuildSub(g->builder, left.value, right.value, "");
    else
      result.value = LLVMBuildMul(g->builder, left.value, right.value, "");
    return result;
  }
  case AIGEN_REL_EXPR_DIV_F64: {
    EmitValue left = emit_expr(f, expr->left, schema, side, row);
    EmitValue right = emit_expr(f, expr->right, schema, side, row);
    LLVMValueRef numerator =
        LLVMBuildSIToFP(g->builder, left.value, g->t_f64, "");
    LLVMValueRef denominator =
        LLVMBuildSIToFP(g->builder, right.value, g->t_f64, "");
    result.kind = EV_F64;
    result.typed = AIGEN_REL_TYPE_F64;
    result.value = LLVMBuildFDiv(g->builder, numerator, denominator, "");
    return result;
  }
  case AIGEN_REL_EXPR_AND:
  case AIGEN_REL_EXPR_OR: {
    EmitValue left = emit_expr(f, expr->left, schema, side, row);
    int leaf_or = expr->kind == AIGEN_REL_EXPR_OR &&
                  (plan_expr_is_string_leaf(g->plan, expr->left, schema) &&
                   plan_expr_is_string_leaf(g->plan, expr->right, schema));
    if (!plan_expr_has_string(g->plan, expr->left, schema) ||
        !plan_expr_has_string(g->plan, expr->right, schema) || leaf_or ||
        index == f->branchless_and_index) {
      EmitValue right = emit_expr(f, expr->right, schema, side, row);
      result.kind = EV_BOOL;
      result.typed = AIGEN_REL_TYPE_I64;
      result.value =
          expr->kind == AIGEN_REL_EXPR_AND
              ? LLVMBuildAnd(g->builder, left.value, right.value, "")
              : LLVMBuildOr(g->builder, left.value, right.value, "");
      return result;
    }
    LLVMBasicBlockRef left_end = LLVMGetInsertBlock(g->builder);
    LLVMValueRef function = LLVMGetBasicBlockParent(left_end);
    LLVMBasicBlockRef rhs =
        LLVMAppendBasicBlockInContext(g->context, function, "logic.rhs");
    LLVMBasicBlockRef done =
        LLVMAppendBasicBlockInContext(g->context, function, "logic.done");
    LLVMValueRef non_zero =
        LLVMBuildICmp(g->builder, LLVMIntNE, left.value, c_i64(g, 0), "");
    if (expr->kind == AIGEN_REL_EXPR_AND)
      LLVMBuildCondBr(g->builder, non_zero, rhs, done);
    else
      LLVMBuildCondBr(g->builder, non_zero, done, rhs);
    LLVMPositionBuilderAtEnd(g->builder, rhs);
    EmitValue right = emit_expr(f, expr->right, schema, side, row);
    LLVMBasicBlockRef right_end = LLVMGetInsertBlock(g->builder);
    LLVMBuildBr(g->builder, done);
    LLVMPositionBuilderAtEnd(g->builder, done);
    LLVMValueRef phi = LLVMBuildPhi(g->builder, g->t_i64, "logic");
    LLVMValueRef values[2];
    LLVMBasicBlockRef blocks[2];
    if (expr->kind == AIGEN_REL_EXPR_AND) {
      values[0] = c_i64(g, 0);
      values[1] = right.value;
      blocks[0] = left_end;
      blocks[1] = right_end;
    } else {
      values[0] = c_i64(g, 1);
      values[1] = right.value;
      blocks[0] = left_end;
      blocks[1] = right_end;
    }
    LLVMAddIncoming(phi, values, blocks, 2);
    result.kind = EV_BOOL;
    result.typed = AIGEN_REL_TYPE_I64;
    result.value = phi;
    return result;
  }
  case AIGEN_REL_EXPR_NOT: {
    EmitValue child = emit_expr(f, expr->left, schema, side, row);
    result.kind = EV_BOOL;
    result.typed = AIGEN_REL_TYPE_I64;
    result.value = LLVMBuildXor(g->builder, child.value, c_i64(g, 1), "");
    return result;
  }
  case AIGEN_REL_EXPR_STR_STARTS:
  case AIGEN_REL_EXPR_STR_ENDS: {
    EmitValue left = emit_expr(f, expr->left, schema, side, row);
    const aigen_rel_expr *literal = &g->plan->expr[expr->right];
    LLVMValueRef equal =
        emit_affix(g, left.ptr, left.len, literal->text,
                   literal->text_length,
                   expr->kind == AIGEN_REL_EXPR_STR_ENDS);
    result.kind = EV_BOOL;
    result.typed = AIGEN_REL_TYPE_I64;
    result.value = LLVMBuildZExt(g->builder, equal, g->t_i64, "");
    return result;
  }
  case AIGEN_REL_EXPR_DATE_YEAR: {
    EmitValue child = emit_expr(f, expr->left, schema, side, row);
    LLVMValueRef function = LLVMGetNamedFunction(g->module,
                                                 "aigen_rel_date_year");
    if (!function) {
      LLVMTypeRef params[1] = {g->t_i64};
      LLVMTypeRef type = LLVMFunctionType(g->t_i64, params, 1, 0);
      function = LLVMAddFunction(g->module, "aigen_rel_date_year", type);
    }
    LLVMTypeRef params[1] = {g->t_i64};
    LLVMTypeRef type = LLVMFunctionType(g->t_i64, params, 1, 0);
    LLVMValueRef args[1] = {child.value};
    result.kind = EV_I64;
    result.typed = AIGEN_REL_TYPE_I64;
    result.value = LLVMBuildCall2(g->builder, type, function, args, 1, "year");
    return result;
  }
  case AIGEN_REL_EXPR_STR_LIKE: {
    EmitValue left = emit_expr(f, expr->left, schema, side, row);
    const aigen_rel_expr *literal = &g->plan->expr[expr->right];
    const char *pattern_text = literal->text ? literal->text : "";
    aigen_rel_like_program program;
    aigen_rel_like_compile_pattern(pattern_text, literal->text_length,
                                   &program);
    result.kind = EV_BOOL;
    result.typed = AIGEN_REL_TYPE_I64;
    if (!(program.flags & AIGEN_REL_LIKE_FALLBACK)) {
      LLVMValueRef matched = NULL;
      if (program.flags & AIGEN_REL_LIKE_EXACT) {
        matched = emit_branch_equal(g, left.ptr, left.len, pattern_text,
                                    literal->text_length);
      } else if (program.segment_count == 0) {
        matched = c_i1(g, 1);
      } else if (program.segment_count == 1) {
        const char *segment = pattern_text + program.offset[0];
        uint32_t segment_length = program.length[0];
        int anchored_start =
            (program.flags & AIGEN_REL_LIKE_ANCHORED_START) != 0;
        int anchored_end =
            (program.flags & AIGEN_REL_LIKE_ANCHORED_END) != 0;
        if (anchored_start && !anchored_end)
          matched = emit_affix(g, left.ptr, left.len, segment, segment_length,
                               0);
        else if (!anchored_start && anchored_end)
          matched = emit_affix(g, left.ptr, left.len, segment, segment_length,
                               1);
      }
      if (matched) {
        result.value = LLVMBuildZExt(g->builder, matched, g->t_i64, "");
        return result;
      }
    }
    LLVMValueRef function = LLVMGetNamedFunction(
        g->module, "aigen_rel_like_program_bytes");
    if (!function) {
      LLVMTypeRef params[5] = {g->p_i8, g->t_i32, g->p_i8, g->t_i32,
                               g->p_i8};
      LLVMTypeRef type = LLVMFunctionType(g->t_i64, params, 5, 0);
      function =
          LLVMAddFunction(g->module, "aigen_rel_like_program_bytes", type);
    }
    LLVMTypeRef params[5] = {g->p_i8, g->t_i32, g->p_i8, g->t_i32, g->p_i8};
    LLVMTypeRef type = LLVMFunctionType(g->t_i64, params, 5, 0);
    LLVMValueRef pattern = LLVMBuildGlobalStringPtr(g->builder, pattern_text,
                                                    "like");
    char name[48];
    snprintf(name, sizeof name, "like.program.%u", g->like_global++);
    LLVMTypeRef program_type =
        LLVMArrayType(g->t_i8, (unsigned)sizeof(program));
    LLVMValueRef global = LLVMAddGlobal(g->module, program_type, name);
    LLVMSetInitializer(
        global, LLVMConstStringInContext(g->context, (const char *)&program,
                                         (unsigned)sizeof(program), 1));
    LLVMSetGlobalConstant(global, 1);
    LLVMSetLinkage(global, LLVMPrivateLinkage);
    LLVMSetAlignment(global, 4);
    LLVMValueRef program_pointer =
        LLVMBuildBitCast(g->builder, global, g->p_i8, "");
    LLVMValueRef args[5] = {left.ptr, left.len, pattern,
                            c_i32(g, (int32_t)literal->text_length),
                            program_pointer};
    result.value =
        LLVMBuildCall2(g->builder, type, function, args, 5, "like.match");
    return result;
  }
  case AIGEN_REL_EXPR_STR_SUBSTR: {
    EmitValue left = emit_expr(f, expr->left, schema, side, row);
    LLVMValueRef start = c_i32(g, (int32_t)expr->value);
    LLVMValueRef length = c_i32(g, (int32_t)expr->text_length);
    LLVMValueRef start_ok = LLVMBuildICmp(g->builder, LLVMIntULT, start,
                                          left.len, "");
    LLVMValueRef clamped =
        LLVMBuildSelect(g->builder, start_ok, start, left.len, "");
    LLVMValueRef remaining =
        LLVMBuildSub(g->builder, left.len, clamped, "");
    LLVMValueRef take_ok = LLVMBuildICmp(g->builder, LLVMIntULT, length,
                                         remaining, "");
    LLVMValueRef take =
        LLVMBuildSelect(g->builder, take_ok, length, remaining, "");
    LLVMValueRef start64 = LLVMBuildZExt(g->builder, clamped, g->t_i64, "");
    result.kind = EV_STR;
    result.typed = AIGEN_REL_TYPE_STR;
    result.ptr =
        LLVMBuildGEP2(g->builder, g->t_i8, left.ptr, &start64, 1, "");
    result.len = take;
    return result;
  }
  default: {
    EmitValue left = emit_expr(f, expr->left, schema, side, row);
    EmitValue right = emit_expr(f, expr->right, schema, side, row);
    result.kind = EV_BOOL;
    result.typed = AIGEN_REL_TYPE_I64;
    if (left.kind == EV_STR) {
      LLVMValueRef equal = emit_string_equality(g, g->plan, left, expr->left,
                                                right, expr->right);
      if (expr->kind == AIGEN_REL_EXPR_NE)
        equal = LLVMBuildXor(g->builder, equal, c_i1(g, 1), "");
      result.value = LLVMBuildZExt(g->builder, equal, g->t_i64, "");
      return result;
    }
    LLVMValueRef compared;
    if (left.kind == EV_F64) {
      LLVMRealPredicate predicate = LLVMRealOEQ;
      switch (expr->kind) {
      case AIGEN_REL_EXPR_EQ:
        predicate = LLVMRealOEQ;
        break;
      case AIGEN_REL_EXPR_NE:
        predicate = LLVMRealONE;
        break;
      case AIGEN_REL_EXPR_LT:
        predicate = LLVMRealOLT;
        break;
      case AIGEN_REL_EXPR_LE:
        predicate = LLVMRealOLE;
        break;
      case AIGEN_REL_EXPR_GT:
        predicate = LLVMRealOGT;
        break;
      default:
        predicate = LLVMRealOGE;
        break;
      }
      compared = LLVMBuildFCmp(g->builder, predicate, left.value, right.value,
                               "");
    } else {
      LLVMIntPredicate predicate = LLVMIntEQ;
      switch (expr->kind) {
      case AIGEN_REL_EXPR_EQ:
        predicate = LLVMIntEQ;
        break;
      case AIGEN_REL_EXPR_NE:
        predicate = LLVMIntNE;
        break;
      case AIGEN_REL_EXPR_LT:
        predicate = LLVMIntSLT;
        break;
      case AIGEN_REL_EXPR_LE:
        predicate = LLVMIntSLE;
        break;
      case AIGEN_REL_EXPR_GT:
        predicate = LLVMIntSGT;
        break;
      default:
        predicate = LLVMIntSGE;
        break;
      }
      compared = LLVMBuildICmp(g->builder, predicate, left.value, right.value,
                               "");
    }
    result.value = LLVMBuildZExt(g->builder, compared, g->t_i64, "");
    return result;
  }
  }
}

static EmitValue emit_expr(FnGen *f, uint32_t index,
                           const aigen_rel_node *schema,
                           rel_column_side side, LLVMValueRef row) {
  RelGen *g = f->g;
  LLVMBasicBlockRef block = LLVMGetInsertBlock(g->builder);
  RelExprCacheEntry *entry = &f->cache[index & (REL_EXPR_CACHE_SIZE - 1u)];
  if (entry->valid && entry->index == index &&
      entry->side == (uint8_t)side && entry->row == row &&
      entry->block == block)
    return entry->value;
  EmitValue result = emit_expr_impl(f, index, schema, side, row);
  if (LLVMGetInsertBlock(g->builder) == block) {
    entry->valid = 1;
    entry->index = index;
    entry->side = (uint8_t)side;
    entry->row = row;
    entry->block = block;
    entry->value = result;
  }
  return result;
}

static LLVMValueRef emit_hash_keys(RelGen *g, LLVMValueRef *keys,
                                   uint32_t count) {
  LLVMValueRef hash = c_i64(g, (int64_t)0xcbf29ce484222325ull);
  LLVMValueRef multiplier = c_i64(g, (int64_t)0x100000001b3ull);
  for (uint32_t k = 0; k < count; ++k) {
    hash = LLVMBuildXor(g->builder, hash, keys[k], "");
    hash = LLVMBuildMul(g->builder, hash, multiplier, "");
    hash = LLVMBuildXor(g->builder, hash,
                        LLVMBuildLShr(g->builder, hash, c_i64(g, 29), ""), "");
  }
  return hash;
}

static LLVMValueRef host_hash_bytes_function(RelGen *g) {
  LLVMValueRef existing = LLVMGetNamedFunction(g->module,
                                               "aigen_rel_hash_bytes");
  if (existing)
    return existing;
  LLVMTypeRef params[2] = {g->p_i8, g->t_i32};
  LLVMTypeRef type = LLVMFunctionType(g->t_i64, params, 2, 0);
  return LLVMAddFunction(g->module, "aigen_rel_hash_bytes", type);
}

static LLVMValueRef emit_group_hash_string(RelGen *g, LLVMValueRef pointer,
                                           LLVMValueRef length) {
  LLVMBasicBlockRef start = LLVMGetInsertBlock(g->builder);
  LLVMValueRef function = LLVMGetBasicBlockParent(start);
  LLVMBasicBlockRef one =
      LLVMAppendBasicBlockInContext(g->context, function, "str.hash.one");
  LLVMBasicBlockRef slow =
      LLVMAppendBasicBlockInContext(g->context, function, "str.hash.slow");
  LLVMBasicBlockRef merge =
      LLVMAppendBasicBlockInContext(g->context, function, "str.hash.merge");
  LLVMBuildCondBr(g->builder,
                  LLVMBuildICmp(g->builder, LLVMIntEQ, length, c_i32(g, 1), ""),
                  one, slow);
  LLVMPositionBuilderAtEnd(g->builder, one);
  LLVMValueRef byte = LLVMBuildLoad2(g->builder, g->t_i8, pointer, "");
  LLVMValueRef wide = LLVMBuildZExt(g->builder, byte, g->t_i64, "");
  LLVMValueRef fast = LLVMBuildMul(
      g->builder,
      LLVMBuildXor(g->builder, wide, c_i64(g, (int64_t)0xcbf29ce484222325ull),
                   ""),
      c_i64(g, (int64_t)0x100000001b3ull), "");
  LLVMBuildBr(g->builder, merge);
  LLVMPositionBuilderAtEnd(g->builder, slow);
  LLVMValueRef helper = host_hash_bytes_function(g);
  LLVMTypeRef params[2] = {g->p_i8, g->t_i32};
  LLVMTypeRef type = LLVMFunctionType(g->t_i64, params, 2, 0);
  LLVMValueRef args[2] = {pointer, length};
  LLVMValueRef slow_value =
      LLVMBuildCall2(g->builder, type, helper, args, 2, "str.hash");
  LLVMBuildBr(g->builder, merge);
  LLVMPositionBuilderAtEnd(g->builder, merge);
  LLVMValueRef result = LLVMBuildPhi(g->builder, g->t_i64, "str.hash");
  LLVMValueRef values[2] = {fast, slow_value};
  LLVMBasicBlockRef blocks[2] = {one, slow};
  LLVMAddIncoming(result, values, blocks, 2);
  return result;
}

static LLVMValueRef emit_group_key_equal_string(RelGen *g, LLVMValueRef left,
                                                LLVMValueRef left_length,
                                                LLVMValueRef right,
                                                LLVMValueRef right_length) {
  LLVMBasicBlockRef start = LLVMGetInsertBlock(g->builder);
  LLVMValueRef function = LLVMGetBasicBlockParent(start);
  LLVMBasicBlockRef one =
      LLVMAppendBasicBlockInContext(g->context, function, "str.eq.one");
  LLVMBasicBlockRef slow =
      LLVMAppendBasicBlockInContext(g->context, function, "str.eq.slow");
  LLVMBasicBlockRef merge =
      LLVMAppendBasicBlockInContext(g->context, function, "str.eq.merge");
  LLVMValueRef same_len =
      LLVMBuildICmp(g->builder, LLVMIntEQ, left_length, right_length, "");
  LLVMValueRef is_one =
      LLVMBuildICmp(g->builder, LLVMIntEQ, left_length, c_i32(g, 1), "");
  LLVMBuildCondBr(g->builder, LLVMBuildAnd(g->builder, same_len, is_one, ""),
                  one, slow);
  LLVMPositionBuilderAtEnd(g->builder, one);
  LLVMValueRef left_byte = LLVMBuildLoad2(g->builder, g->t_i8, left, "");
  LLVMValueRef right_byte = LLVMBuildLoad2(g->builder, g->t_i8, right, "");
  LLVMValueRef fast =
      LLVMBuildICmp(g->builder, LLVMIntEQ, left_byte, right_byte, "");
  LLVMBuildBr(g->builder, merge);
  LLVMPositionBuilderAtEnd(g->builder, slow);
  LLVMValueRef helper = LLVMGetNamedFunction(g->module, "aigen_rel_key_equal");
  LLVMTypeRef params[4] = {g->p_i8, g->t_i32, g->p_i8, g->t_i32};
  LLVMTypeRef type = LLVMFunctionType(g->t_i32, params, 4, 0);
  if (!helper)
    helper = LLVMAddFunction(g->module, "aigen_rel_key_equal", type);
  LLVMValueRef args[4] = {left, left_length, right, right_length};
  LLVMValueRef compared =
      LLVMBuildCall2(g->builder, type, helper, args, 4, "key.cmp");
  LLVMValueRef slow_equal =
      LLVMBuildICmp(g->builder, LLVMIntNE, compared, c_i32(g, 0), "");
  LLVMBuildBr(g->builder, merge);
  LLVMPositionBuilderAtEnd(g->builder, merge);
  LLVMValueRef result = LLVMBuildPhi(g->builder, g->t_i1, "str.eq");
  LLVMValueRef values[2] = {fast, slow_equal};
  LLVMBasicBlockRef blocks[2] = {one, slow};
  LLVMAddIncoming(result, values, blocks, 2);
  return result;
}

static LLVMValueRef emit_group_hash_keys(RelGen *g, const EmitValue *keys,
                                         uint32_t count) {
  LLVMValueRef hash = c_i64(g, (int64_t)0xcbf29ce484222325ull);
  LLVMValueRef multiplier = c_i64(g, (int64_t)0x100000001b3ull);
  int inline_strings = count <= 2u;
  for (uint32_t k = 0; k < count; ++k) {
    LLVMValueRef component = keys[k].value;
    if (keys[k].kind == EV_STR) {
      if (inline_strings) {
        component = emit_group_hash_string(g, keys[k].ptr, keys[k].len);
      } else {
        LLVMValueRef function = host_hash_bytes_function(g);
        LLVMTypeRef params[2] = {g->p_i8, g->t_i32};
        LLVMTypeRef type = LLVMFunctionType(g->t_i64, params, 2, 0);
        LLVMValueRef args[2] = {keys[k].ptr, keys[k].len};
        component =
            LLVMBuildCall2(g->builder, type, function, args, 2, "str.hash");
      }
    }
    hash = LLVMBuildXor(g->builder, hash, component, "");
    hash = LLVMBuildMul(g->builder, hash, multiplier, "");
    hash = LLVMBuildXor(g->builder, hash,
                        LLVMBuildLShr(g->builder, hash, c_i64(g, 29), ""), "");
  }
  return hash;
}

static void function_entry(RelGen *g, FnGen *f, const char *name,
                           LLVMValueRef *function_out) {
  memset(f, 0, sizeof(*f));
  f->g = g;
  f->branchless_and_index = UINT32_MAX;
  LLVMTypeRef parameter = g->p_i8;
  LLVMTypeRef signature = LLVMFunctionType(g->t_void, &parameter, 1, 0);
  LLVMValueRef function = LLVMAddFunction(g->module, name, signature);
  LLVMBasicBlockRef entry =
      LLVMAppendBasicBlockInContext(g->context, function, "entry");
  LLVMPositionBuilderAtEnd(g->builder, entry);
  f->io = LLVMGetParam(function, 0);
  *function_out = function;
}

static LLVMValueRef alloca_i64(FnGen *f, int64_t initial) {
  RelGen *g = f->g;
  LLVMValueRef slot = LLVMBuildAlloca(g->builder, g->t_i64, "slot");
  LLVMValueRef store = LLVMBuildStore(g->builder, c_i64(g, initial), slot);
  LLVMSetAlignment(store, 8);
  return slot;
}

static LLVMValueRef alloca_i64_value(FnGen *f, LLVMValueRef initial) {
  RelGen *g = f->g;
  LLVMValueRef slot = LLVMBuildAlloca(g->builder, g->t_i64, "slot");
  LLVMValueRef store = LLVMBuildStore(g->builder, initial, slot);
  LLVMSetAlignment(store, 8);
  return slot;
}

static LLVMValueRef alloca_i32(FnGen *f, int32_t initial) {
  RelGen *g = f->g;
  LLVMValueRef slot = LLVMBuildAlloca(g->builder, g->t_i32, "slot");
  LLVMValueRef store = LLVMBuildStore(g->builder, c_i32(g, initial), slot);
  LLVMSetAlignment(store, 4);
  return slot;
}

static LLVMValueRef load_alloca(FnGen *f, LLVMValueRef slot,
                                LLVMTypeRef type, unsigned alignment) {
  LLVMValueRef value =
      LLVMBuildLoad2(f->g->builder, type, slot, "");
  LLVMSetAlignment(value, alignment);
  return value;
}

static LLVMValueRef slot_index(RelGen *g, LLVMValueRef base,
                               LLVMValueRef row) {
  return element_pointer(g, base, g->t_i32, row);
}

static void emit_filter_function(RelGen *g, const aigen_rel_plan *plan,
                                 uint32_t node_index) {
  const aigen_rel_node *node = &plan->node[node_index];
  const aigen_rel_node *input = &plan->node[node->u.filter.input];
  char name[48];
  snprintf(name, sizeof name, "rel_filter_%u", node_index);
  FnGen f;
  LLVMValueRef function;
  function_entry(g, &f, name, &function);
  preload_columns(&f, f.in_col, offsetof(aigen_rel_io, in_col),
                  input->out_count);
  preload_columns(&f, f.in_base, offsetof(aigen_rel_io, in_base),
                  input->out_count);
  preload_columns(&f, f.out_col, offsetof(aigen_rel_io, out_col),
                  node->out_count);
  if (node_has_selection(plan, node->u.filter.input))
    f.in_sel = load_pointer_field(&f, offsetof(aigen_rel_io, in_sel));
  f.out_sel = load_pointer_field(&f, offsetof(aigen_rel_io, out_sel));
  LLVMValueRef row_slot = alloca_i64(&f, 0);
  LLVMValueRef out_slot = alloca_i64(&f, 0);
  LLVMValueRef rows = load_i64_field(&f, offsetof(aigen_rel_io, in_rows));
  LLVMBasicBlockRef cond =
      LLVMAppendBasicBlockInContext(g->context, function, "cond");
  LLVMBasicBlockRef body =
      LLVMAppendBasicBlockInContext(g->context, function, "body");
  LLVMBasicBlockRef done =
      LLVMAppendBasicBlockInContext(g->context, function, "done");
  LLVMBuildBr(g->builder, cond);
  LLVMPositionBuilderAtEnd(g->builder, cond);
  LLVMValueRef row = load_alloca(&f, row_slot, g->t_i64, 8);
  LLVMValueRef more =
      LLVMBuildICmp(g->builder, LLVMIntULT, row, rows, "");
  LLVMBuildCondBr(g->builder, more, body, done);
  LLVMPositionBuilderAtEnd(g->builder, body);
  LLVMValueRef physical =
      f.in_sel ? selected_row(&f, f.in_sel, row) : row;
  if (plan->expr[node->u.filter.predicate].kind == AIGEN_REL_EXPR_AND)
    f.branchless_and_index = node->u.filter.predicate;
  EmitValue predicate = emit_expr(&f, node->u.filter.predicate, input,
                                  REL_SIDE_IN, physical);
  f.branchless_and_index = UINT32_MAX;
  LLVMValueRef keep =
      LLVMBuildICmp(g->builder, LLVMIntNE, predicate.value, c_i64(g, 0), "");
  LLVMValueRef keep_i64 = LLVMBuildZExt(g->builder, keep, g->t_i64, "");
  LLVMValueRef out_row = load_alloca(&f, out_slot, g->t_i64, 8);
  LLVMValueRef selected_store =
      LLVMBuildStore(g->builder, physical,
                     element_pointer(g, f.out_sel, g->t_i64, out_row));
  LLVMSetAlignment(selected_store, 8);
  LLVMValueRef out_next = LLVMBuildAdd(g->builder, out_row, keep_i64, "");
  LLVMValueRef out_store = LLVMBuildStore(g->builder, out_next, out_slot);
  LLVMSetAlignment(out_store, 8);
  LLVMValueRef row_next = LLVMBuildAdd(g->builder, row, c_i64(g, 1), "");
  LLVMValueRef row_store = LLVMBuildStore(g->builder, row_next, row_slot);
  LLVMSetAlignment(row_store, 8);
  LLVMBuildBr(g->builder, cond);
  LLVMPositionBuilderAtEnd(g->builder, done);
  store_i64_field(&f, offsetof(aigen_rel_io, out_rows),
                  load_alloca(&f, out_slot, g->t_i64, 8));
  LLVMBuildRetVoid(g->builder);
}

static void emit_project_function(RelGen *g, const aigen_rel_plan *plan,
                                  uint32_t node_index) {
  const aigen_rel_node *node = &plan->node[node_index];
  const aigen_rel_node *input = &plan->node[node->u.project.input];
  char name[48];
  snprintf(name, sizeof name, "rel_project_%u", node_index);
  FnGen f;
  LLVMValueRef function;
  function_entry(g, &f, name, &function);
  preload_columns(&f, f.in_col, offsetof(aigen_rel_io, in_col),
                  input->out_count);
  preload_columns(&f, f.in_base, offsetof(aigen_rel_io, in_base),
                  input->out_count);
  preload_columns(&f, f.out_col, offsetof(aigen_rel_io, out_col),
                  node->out_count);
  if (node_has_selection(plan, node->u.project.input))
    f.in_sel = load_pointer_field(&f, offsetof(aigen_rel_io, in_sel));
  LLVMValueRef row_slot = alloca_i64(&f, 0);
  LLVMValueRef rows = load_i64_field(&f, offsetof(aigen_rel_io, in_rows));
  LLVMBasicBlockRef cond =
      LLVMAppendBasicBlockInContext(g->context, function, "cond");
  LLVMBasicBlockRef body =
      LLVMAppendBasicBlockInContext(g->context, function, "body");
  LLVMBasicBlockRef done =
      LLVMAppendBasicBlockInContext(g->context, function, "done");
  LLVMBuildBr(g->builder, cond);
  LLVMPositionBuilderAtEnd(g->builder, cond);
  LLVMValueRef row = load_alloca(&f, row_slot, g->t_i64, 8);
  LLVMValueRef more = LLVMBuildICmp(g->builder, LLVMIntULT, row, rows, "");
  LLVMBuildCondBr(g->builder, more, body, done);
  LLVMPositionBuilderAtEnd(g->builder, body);
  LLVMValueRef input_row = f.in_sel ? selected_row(&f, f.in_sel, row) : row;
  for (uint32_t c = 0; c < node->out_count; ++c) {
    uint32_t expr = node->u.project.expr[c];
    if (plan->expr[expr].kind == AIGEN_REL_EXPR_COLUMN) {
      uint32_t source = plan->expr[expr].column;
      copy_cell(g, input->out_types[source], f.in_col[source], input_row,
                f.out_col[c], row);
    } else {
      EmitValue value = emit_expr(&f, expr, input, REL_SIDE_IN, input_row);
      if (value.kind == EV_F64) {
        LLVMValueRef store = LLVMBuildStore(
            g->builder, value.value,
            element_pointer(g, f.out_col[c], g->t_f64, row));
        LLVMSetAlignment(store, 8);
      } else if (value.kind == EV_STR) {
        LLVMValueRef base = emit_str_base(&f, expr, REL_SIDE_IN);
        store_str_slice_ptr(g, f.out_col[c], row, base, value.ptr, value.len);
      } else {
        store_i64_cell(g, f.out_col[c], node->out_types[c], row, value.value);
      }
    }
  }
  LLVMValueRef row_next = LLVMBuildAdd(g->builder, row, c_i64(g, 1), "");
  LLVMValueRef row_store = LLVMBuildStore(g->builder, row_next, row_slot);
  LLVMSetAlignment(row_store, 8);
  LLVMBuildBr(g->builder, cond);
  LLVMPositionBuilderAtEnd(g->builder, done);
  store_i64_field(&f, offsetof(aigen_rel_io, out_rows), rows);
  LLVMBuildRetVoid(g->builder);
}

static void emit_join_build_function(RelGen *g, const aigen_rel_plan *plan,
                                     uint32_t node_index, int swap) {
  const aigen_rel_node *node = &plan->node[node_index];
  uint32_t build_node = swap ? node->u.join.left : node->u.join.right;
  const aigen_rel_node *build = &plan->node[build_node];
  const uint32_t *key_expr = swap ? node->u.join.left_key
                                  : node->u.join.right_key;
  char name[48];
  snprintf(name, sizeof name, swap ? "rel_join_build_swap_%u"
                                   : "rel_join_build_%u",
           node_index);
  FnGen f;
  LLVMValueRef function;
  function_entry(g, &f, name, &function);
  if (build->out_count == 0) {
    LLVMBuildRetVoid(g->builder);
    return;
  }
  preload_columns(&f, f.build_col, offsetof(aigen_rel_io, build_col),
                  build->out_count);
  if (node_has_selection(plan, build_node))
    f.build_sel = load_pointer_field(&f, offsetof(aigen_rel_io, build_sel));
  LLVMValueRef slots =
      load_pointer_field(&f, offsetof(aigen_rel_io, hash_slots));
  LLVMValueRef next =
      load_pointer_field(&f, offsetof(aigen_rel_io, build_next));
  LLVMValueRef mask = load_i64_field(&f, offsetof(aigen_rel_io, hash_mask));
  LLVMValueRef rows = load_i64_field(&f, offsetof(aigen_rel_io, build_rows));
  LLVMValueRef row_slot = alloca_i64(&f, 0);
  LLVMBasicBlockRef cond =
      LLVMAppendBasicBlockInContext(g->context, function, "cond");
  LLVMBasicBlockRef body =
      LLVMAppendBasicBlockInContext(g->context, function, "body");
  LLVMBasicBlockRef done =
      LLVMAppendBasicBlockInContext(g->context, function, "done");
  LLVMBuildBr(g->builder, cond);
  LLVMPositionBuilderAtEnd(g->builder, cond);
  LLVMValueRef row = load_alloca(&f, row_slot, g->t_i64, 8);
  LLVMValueRef more = LLVMBuildICmp(g->builder, LLVMIntULT, row, rows, "");
  LLVMBuildCondBr(g->builder, more, body, done);
  LLVMPositionBuilderAtEnd(g->builder, body);
  LLVMValueRef build_physical =
      f.build_sel ? selected_row(&f, f.build_sel, row) : row;
  LLVMValueRef keys[AIGEN_REL_MAX_KEYS];
  for (uint32_t k = 0; k < node->u.join.key_count; ++k) {
    EmitValue key = emit_expr(&f, key_expr[k], build, REL_SIDE_BUILD,
                              build_physical);
    keys[k] = key.value;
  }
  LLVMValueRef hash = emit_hash_keys(g, keys, node->u.join.key_count);
  LLVMValueRef slot = LLVMBuildAnd(g->builder, hash, mask, "");
  LLVMValueRef slot_address = slot_index(g, slots, slot);
  LLVMValueRef old =
      LLVMBuildLoad2(g->builder, g->t_i32, slot_address, "");
  LLVMSetAlignment(old, 4);
  LLVMValueRef next_address = slot_index(g, next, row);
  LLVMValueRef next_store = LLVMBuildStore(g->builder, old, next_address);
  LLVMSetAlignment(next_store, 4);
  LLVMValueRef row32 = LLVMBuildTrunc(g->builder, row, g->t_i32, "");
  LLVMValueRef encoded =
      LLVMBuildAdd(g->builder, row32, c_i32(g, 1), "");
  LLVMValueRef slot_store = LLVMBuildStore(g->builder, encoded, slot_address);
  LLVMSetAlignment(slot_store, 4);
  LLVMValueRef row_next = LLVMBuildAdd(g->builder, row, c_i64(g, 1), "");
  LLVMValueRef row_store = LLVMBuildStore(g->builder, row_next, row_slot);
  LLVMSetAlignment(row_store, 8);
  LLVMBuildBr(g->builder, cond);
  LLVMPositionBuilderAtEnd(g->builder, done);
  LLVMBuildRetVoid(g->builder);
}

static void emit_join_probe_function(RelGen *g, const aigen_rel_plan *plan,
                                     uint32_t node_index) {
  const aigen_rel_node *node = &plan->node[node_index];
  const aigen_rel_node *left = &plan->node[node->u.join.left];
  const aigen_rel_node *right = &plan->node[node->u.join.right];
  char name[48];
  snprintf(name, sizeof name, "rel_join_probe_%u", node_index);
  FnGen f;
  LLVMValueRef function;
  function_entry(g, &f, name, &function);
  preload_columns(&f, f.in_col, offsetof(aigen_rel_io, in_col),
                  left->out_count);
  preload_columns(&f, f.build_col, offsetof(aigen_rel_io, build_col),
                  right->out_count);
  preload_columns(&f, f.out_col, offsetof(aigen_rel_io, out_col),
                  node->out_count);
  if (node_has_selection(plan, node->u.join.left))
    f.in_sel = load_pointer_field(&f, offsetof(aigen_rel_io, in_sel));
  if (node_has_selection(plan, node->u.join.right))
    f.build_sel = load_pointer_field(&f, offsetof(aigen_rel_io, build_sel));
  LLVMValueRef slots =
      load_pointer_field(&f, offsetof(aigen_rel_io, hash_slots));
  LLVMValueRef next =
      load_pointer_field(&f, offsetof(aigen_rel_io, build_next));
  LLVMValueRef mask = load_i64_field(&f, offsetof(aigen_rel_io, hash_mask));
  LLVMValueRef rows = load_i64_field(&f, offsetof(aigen_rel_io, in_rows));
  LLVMValueRef row_slot = alloca_i64(&f, 0);
  LLVMValueRef out_slot = alloca_i64_value(
      &f, load_i64_field(&f, offsetof(aigen_rel_io, out_rows)));
  LLVMValueRef idx_slot = alloca_i64(&f, 0);
  LLVMValueRef matched_slot = alloca_i32(&f, 0);
  LLVMBasicBlockRef cond =
      LLVMAppendBasicBlockInContext(g->context, function, "cond");
  LLVMBasicBlockRef body =
      LLVMAppendBasicBlockInContext(g->context, function, "body");
  LLVMBasicBlockRef chain_cond =
      LLVMAppendBasicBlockInContext(g->context, function, "chain.cond");
  LLVMBasicBlockRef chain_body =
      LLVMAppendBasicBlockInContext(g->context, function, "chain.body");
  LLVMBasicBlockRef match =
      LLVMAppendBasicBlockInContext(g->context, function, "match");
  LLVMBasicBlockRef next_chain =
      LLVMAppendBasicBlockInContext(g->context, function, "next.chain");
  LLVMBasicBlockRef after_chain =
      LLVMAppendBasicBlockInContext(g->context, function, "after.chain");
  LLVMBasicBlockRef cont =
      LLVMAppendBasicBlockInContext(g->context, function, "cont");
  LLVMBasicBlockRef done =
      LLVMAppendBasicBlockInContext(g->context, function, "done");
  LLVMBuildBr(g->builder, cond);
  LLVMPositionBuilderAtEnd(g->builder, cond);
  LLVMValueRef row = load_alloca(&f, row_slot, g->t_i64, 8);
  LLVMValueRef more = LLVMBuildICmp(g->builder, LLVMIntULT, row, rows, "");
  LLVMBuildCondBr(g->builder, more, body, done);
  LLVMPositionBuilderAtEnd(g->builder, body);
  LLVMValueRef left_physical =
      f.in_sel ? selected_row(&f, f.in_sel, row) : row;
  LLVMValueRef left_keys[AIGEN_REL_MAX_KEYS];
  for (uint32_t k = 0; k < node->u.join.key_count; ++k) {
    EmitValue key = emit_expr(&f, node->u.join.left_key[k], left, REL_SIDE_IN,
                              left_physical);
    left_keys[k] = key.value;
  }
  LLVMValueRef hash = emit_hash_keys(g, left_keys, node->u.join.key_count);
  LLVMValueRef slot = LLVMBuildAnd(g->builder, hash, mask, "");
  LLVMValueRef head = LLVMBuildLoad2(
      g->builder, g->t_i32, slot_index(g, slots, slot), "");
  LLVMSetAlignment(head, 4);
  LLVMValueRef head64 = LLVMBuildZExt(g->builder, head, g->t_i64, "");
  LLVMValueRef idx_store = LLVMBuildStore(g->builder, head64, idx_slot);
  LLVMSetAlignment(idx_store, 8);
  LLVMValueRef zero32 = c_i32(g, 0);
  LLVMValueRef match_store = LLVMBuildStore(g->builder, zero32, matched_slot);
  LLVMSetAlignment(match_store, 4);
  LLVMBuildBr(g->builder, chain_cond);
  LLVMPositionBuilderAtEnd(g->builder, chain_cond);
  LLVMValueRef index = load_alloca(&f, idx_slot, g->t_i64, 8);
  LLVMValueRef has_entry =
      LLVMBuildICmp(g->builder, LLVMIntNE, index, c_i64(g, 0), "");
  LLVMBuildCondBr(g->builder, has_entry, chain_body, after_chain);
  LLVMPositionBuilderAtEnd(g->builder, chain_body);
  LLVMValueRef build_row = LLVMBuildSub(g->builder, index, c_i64(g, 1), "");
  LLVMValueRef right_physical =
      f.build_sel ? selected_row(&f, f.build_sel, build_row) : build_row;
  LLVMValueRef equal = c_i1(g, 1);
  for (uint32_t k = 0; k < node->u.join.key_count; ++k) {
    EmitValue key = emit_expr(&f, node->u.join.right_key[k], right,
                              REL_SIDE_BUILD, right_physical);
    LLVMValueRef same = LLVMBuildICmp(g->builder, LLVMIntEQ, key.value,
                                      left_keys[k], "");
    equal = LLVMBuildAnd(g->builder, equal, same, "");
  }
  LLVMBuildCondBr(g->builder, equal, match, next_chain);
  LLVMPositionBuilderAtEnd(g->builder, match);
  if (node->u.join.kind == AIGEN_REL_JOIN_INNER ||
      node->u.join.kind == AIGEN_REL_JOIN_LEFT) {
    LLVMValueRef one = LLVMBuildStore(g->builder, c_i32(g, 1), matched_slot);
    LLVMSetAlignment(one, 4);
    LLVMValueRef out_row = load_alloca(&f, out_slot, g->t_i64, 8);
    for (uint32_t c = 0; c < node->out_count; ++c) {
      uint8_t side = node->u.join.out_side[c];
      uint32_t source_col = node->u.join.out_column[c];
      const aigen_rel_node *schema = side == 0 ? left : right;
      aigen_rel_type type = schema->out_types[source_col];
      LLVMValueRef source =
          side == 0 ? f.in_col[source_col] : f.build_col[source_col];
      LLVMValueRef source_row = side == 0 ? left_physical : right_physical;
      copy_cell(g, type, source, source_row, f.out_col[c], out_row);
    }
    LLVMValueRef out_next =
        LLVMBuildAdd(g->builder, out_row, c_i64(g, 1), "");
    LLVMValueRef out_store = LLVMBuildStore(g->builder, out_next, out_slot);
    LLVMSetAlignment(out_store, 8);
    LLVMBuildBr(g->builder, next_chain);
  } else if (node->u.join.kind == AIGEN_REL_JOIN_SEMI) {
    LLVMValueRef out_row = load_alloca(&f, out_slot, g->t_i64, 8);
    for (uint32_t c = 0; c < left->out_count; ++c)
      copy_cell(g, left->out_types[c], f.in_col[c], left_physical,
                f.out_col[c], out_row);
    LLVMValueRef out_next =
        LLVMBuildAdd(g->builder, out_row, c_i64(g, 1), "");
    LLVMValueRef out_store = LLVMBuildStore(g->builder, out_next, out_slot);
    LLVMSetAlignment(out_store, 8);
    LLVMValueRef one = LLVMBuildStore(g->builder, c_i32(g, 1), matched_slot);
    LLVMSetAlignment(one, 4);
    LLVMBuildBr(g->builder, after_chain);
  } else {
    LLVMValueRef one = LLVMBuildStore(g->builder, c_i32(g, 1), matched_slot);
    LLVMSetAlignment(one, 4);
    LLVMBuildBr(g->builder, after_chain);
  }
  LLVMPositionBuilderAtEnd(g->builder, next_chain);
  LLVMValueRef next_value =
      LLVMBuildLoad2(g->builder, g->t_i32,
                     slot_index(g, next, build_row), "");
  LLVMSetAlignment(next_value, 4);
  LLVMValueRef next64 = LLVMBuildZExt(g->builder, next_value, g->t_i64, "");
  LLVMValueRef next_store = LLVMBuildStore(g->builder, next64, idx_slot);
  LLVMSetAlignment(next_store, 8);
  LLVMBuildBr(g->builder, chain_cond);
  LLVMPositionBuilderAtEnd(g->builder, after_chain);
  if (node->u.join.kind == AIGEN_REL_JOIN_LEFT) {
    LLVMValueRef matched = load_alloca(&f, matched_slot, g->t_i32, 4);
    LLVMBasicBlockRef left_emit =
        LLVMAppendBasicBlockInContext(g->context, function, "left.emit");
    LLVMValueRef was_absent =
        LLVMBuildICmp(g->builder, LLVMIntEQ, matched, c_i32(g, 0), "");
    LLVMBuildCondBr(g->builder, was_absent, left_emit, cont);
    LLVMPositionBuilderAtEnd(g->builder, left_emit);
    LLVMValueRef out_row = load_alloca(&f, out_slot, g->t_i64, 8);
    for (uint32_t c = 0; c < node->out_count; ++c) {
      uint8_t side = node->u.join.out_side[c];
      uint32_t source_col = node->u.join.out_column[c];
      if (side == 0)
        copy_cell(g, left->out_types[source_col], f.in_col[source_col],
                  left_physical, f.out_col[c], out_row);
      else
        store_zero_cell(g, node->out_types[c], f.out_col[c], out_row);
    }
    LLVMValueRef out_next =
        LLVMBuildAdd(g->builder, out_row, c_i64(g, 1), "");
    LLVMValueRef out_store = LLVMBuildStore(g->builder, out_next, out_slot);
    LLVMSetAlignment(out_store, 8);
    LLVMBuildBr(g->builder, cont);
  } else if (node->u.join.kind == AIGEN_REL_JOIN_ANTI) {
    LLVMValueRef matched = load_alloca(&f, matched_slot, g->t_i32, 4);
    LLVMBasicBlockRef anti_emit =
        LLVMAppendBasicBlockInContext(g->context, function, "anti.emit");
    LLVMValueRef was_absent =
        LLVMBuildICmp(g->builder, LLVMIntEQ, matched, c_i32(g, 0), "");
    LLVMBuildCondBr(g->builder, was_absent, anti_emit, cont);
    LLVMPositionBuilderAtEnd(g->builder, anti_emit);
    LLVMValueRef out_row = load_alloca(&f, out_slot, g->t_i64, 8);
    for (uint32_t c = 0; c < left->out_count; ++c)
      copy_cell(g, left->out_types[c], f.in_col[c], left_physical,
                f.out_col[c], out_row);
    LLVMValueRef out_next =
        LLVMBuildAdd(g->builder, out_row, c_i64(g, 1), "");
    LLVMValueRef out_store = LLVMBuildStore(g->builder, out_next, out_slot);
    LLVMSetAlignment(out_store, 8);
    LLVMBuildBr(g->builder, cont);
  } else {
    LLVMBuildBr(g->builder, cont);
  }
  LLVMPositionBuilderAtEnd(g->builder, cont);
  LLVMValueRef row_next = LLVMBuildAdd(g->builder, row, c_i64(g, 1), "");
  LLVMValueRef row_store = LLVMBuildStore(g->builder, row_next, row_slot);
  LLVMSetAlignment(row_store, 8);
  LLVMBuildBr(g->builder, cond);
  LLVMPositionBuilderAtEnd(g->builder, done);
  store_i64_field(&f, offsetof(aigen_rel_io, out_rows),
                  load_alloca(&f, out_slot, g->t_i64, 8));
  LLVMBuildRetVoid(g->builder);
}

static void emit_join_probe_swap_function(RelGen *g,
                                          const aigen_rel_plan *plan,
                                          uint32_t node_index) {
  const aigen_rel_node *node = &plan->node[node_index];
  const aigen_rel_node *left = &plan->node[node->u.join.left];
  const aigen_rel_node *right = &plan->node[node->u.join.right];
  char name[48];
  snprintf(name, sizeof name, "rel_join_probe_swap_%u", node_index);
  FnGen f;
  LLVMValueRef function;
  function_entry(g, &f, name, &function);
  preload_columns(&f, f.in_col, offsetof(aigen_rel_io, in_col),
                  right->out_count);
  preload_columns(&f, f.build_col, offsetof(aigen_rel_io, build_col),
                  left->out_count);
  if (node_has_selection(plan, node->u.join.right))
    f.in_sel = load_pointer_field(&f, offsetof(aigen_rel_io, in_sel));
  if (node_has_selection(plan, node->u.join.left))
    f.build_sel = load_pointer_field(&f, offsetof(aigen_rel_io, build_sel));
  LLVMValueRef slots =
      load_pointer_field(&f, offsetof(aigen_rel_io, hash_slots));
  LLVMValueRef next =
      load_pointer_field(&f, offsetof(aigen_rel_io, build_next));
  LLVMValueRef mask = load_i64_field(&f, offsetof(aigen_rel_io, hash_mask));
  LLVMValueRef rows = load_i64_field(&f, offsetof(aigen_rel_io, in_rows));
  LLVMValueRef flags =
      load_pointer_field(&f, offsetof(aigen_rel_io, match_flags));
  LLVMValueRef row_slot = alloca_i64(&f, 0);
  LLVMValueRef idx_slot = alloca_i64(&f, 0);
  LLVMBasicBlockRef cond =
      LLVMAppendBasicBlockInContext(g->context, function, "cond");
  LLVMBasicBlockRef body =
      LLVMAppendBasicBlockInContext(g->context, function, "body");
  LLVMBasicBlockRef chain_cond =
      LLVMAppendBasicBlockInContext(g->context, function, "chain.cond");
  LLVMBasicBlockRef chain_body =
      LLVMAppendBasicBlockInContext(g->context, function, "chain.body");
  LLVMBasicBlockRef match =
      LLVMAppendBasicBlockInContext(g->context, function, "match");
  LLVMBasicBlockRef next_chain =
      LLVMAppendBasicBlockInContext(g->context, function, "next.chain");
  LLVMBasicBlockRef cont =
      LLVMAppendBasicBlockInContext(g->context, function, "cont");
  LLVMBasicBlockRef done =
      LLVMAppendBasicBlockInContext(g->context, function, "done");
  LLVMBuildBr(g->builder, cond);
  LLVMPositionBuilderAtEnd(g->builder, cond);
  LLVMValueRef row = load_alloca(&f, row_slot, g->t_i64, 8);
  LLVMValueRef more = LLVMBuildICmp(g->builder, LLVMIntULT, row, rows, "");
  LLVMBuildCondBr(g->builder, more, body, done);
  LLVMPositionBuilderAtEnd(g->builder, body);
  LLVMValueRef probe_physical =
      f.in_sel ? selected_row(&f, f.in_sel, row) : row;
  LLVMValueRef probe_keys[AIGEN_REL_MAX_KEYS];
  for (uint32_t k = 0; k < node->u.join.key_count; ++k) {
    EmitValue key = emit_expr(&f, node->u.join.right_key[k], right,
                              REL_SIDE_IN, probe_physical);
    probe_keys[k] = key.value;
  }
  LLVMValueRef hash = emit_hash_keys(g, probe_keys, node->u.join.key_count);
  LLVMValueRef slot = LLVMBuildAnd(g->builder, hash, mask, "");
  LLVMValueRef head = LLVMBuildLoad2(
      g->builder, g->t_i32, slot_index(g, slots, slot), "");
  LLVMSetAlignment(head, 4);
  LLVMValueRef head64 = LLVMBuildZExt(g->builder, head, g->t_i64, "");
  LLVMValueRef idx_store = LLVMBuildStore(g->builder, head64, idx_slot);
  LLVMSetAlignment(idx_store, 8);
  LLVMBuildBr(g->builder, chain_cond);
  LLVMPositionBuilderAtEnd(g->builder, chain_cond);
  LLVMValueRef index = load_alloca(&f, idx_slot, g->t_i64, 8);
  LLVMValueRef has_entry =
      LLVMBuildICmp(g->builder, LLVMIntNE, index, c_i64(g, 0), "");
  LLVMBuildCondBr(g->builder, has_entry, chain_body, cont);
  LLVMPositionBuilderAtEnd(g->builder, chain_body);
  LLVMValueRef build_row = LLVMBuildSub(g->builder, index, c_i64(g, 1), "");
  LLVMValueRef build_physical =
      f.build_sel ? selected_row(&f, f.build_sel, build_row) : build_row;
  LLVMValueRef equal = c_i1(g, 1);
  for (uint32_t k = 0; k < node->u.join.key_count; ++k) {
    EmitValue key = emit_expr(&f, node->u.join.left_key[k], left,
                              REL_SIDE_BUILD, build_physical);
    LLVMValueRef same = LLVMBuildICmp(g->builder, LLVMIntEQ, key.value,
                                      probe_keys[k], "");
    equal = LLVMBuildAnd(g->builder, equal, same, "");
  }
  LLVMBuildCondBr(g->builder, equal, match, next_chain);
  LLVMPositionBuilderAtEnd(g->builder, match);
  LLVMValueRef flag_ptr =
      LLVMBuildInBoundsGEP2(g->builder, g->t_i8, flags, &build_row, 1, "");
  LLVMValueRef flag_store = LLVMBuildStore(g->builder, c_i8(g, 1), flag_ptr);
  LLVMSetAlignment(flag_store, 1);
  LLVMBuildBr(g->builder, next_chain);
  LLVMPositionBuilderAtEnd(g->builder, next_chain);
  LLVMValueRef next_value = LLVMBuildLoad2(
      g->builder, g->t_i32, slot_index(g, next, build_row), "");
  LLVMSetAlignment(next_value, 4);
  LLVMValueRef next64 = LLVMBuildZExt(g->builder, next_value, g->t_i64, "");
  LLVMValueRef next_store = LLVMBuildStore(g->builder, next64, idx_slot);
  LLVMSetAlignment(next_store, 8);
  LLVMBuildBr(g->builder, chain_cond);
  LLVMPositionBuilderAtEnd(g->builder, cont);
  LLVMValueRef row_next = LLVMBuildAdd(g->builder, row, c_i64(g, 1), "");
  LLVMValueRef row_store = LLVMBuildStore(g->builder, row_next, row_slot);
  LLVMSetAlignment(row_store, 8);
  LLVMBuildBr(g->builder, cond);
  LLVMPositionBuilderAtEnd(g->builder, done);
  LLVMBuildRetVoid(g->builder);
}

static LLVMValueRef emit_group_keys_equal(FnGen *f,
                                         const aigen_rel_node *node,
                                         const EmitValue *keys,
                                         LLVMValueRef group_id) {
  RelGen *g = f->g;
  LLVMValueRef same = c_i1(g, 1);
  for (uint32_t k = 0; k < node->u.group.group_count; ++k) {
    LLVMValueRef equal = NULL;
    if (keys[k].kind == EV_STR) {
      uint32_t key_expr = node->u.group.group_key[k];
      LLVMValueRef packed =
          LLVMBuildLoad2(g->builder, g->t_i64,
                         element_pointer(g, f->out_col[k], g->t_i64, group_id),
                         "");
      LLVMSetAlignment(packed, 8);
      LLVMValueRef offset_value =
          LLVMBuildAnd(g->builder, packed, c_i64(g, 0xFFFFFFFFFFll), "");
      LLVMValueRef length_wide = LLVMBuildLShr(
          g->builder, packed, c_i64(g, 40), "");
      LLVMValueRef length_value =
          LLVMBuildTrunc(g->builder, length_wide, g->t_i32, "");
      LLVMValueRef base = emit_str_base(f, key_expr, REL_SIDE_IN);
      LLVMValueRef stored_ptr = LLVMBuildInBoundsGEP2(
          g->builder, g->t_i8, base, &offset_value, 1, "");
      if (node->u.group.group_count <= 2u) {
        equal = emit_group_key_equal_string(g, keys[k].ptr, keys[k].len,
                                            stored_ptr, length_value);
      } else {
        LLVMValueRef function = LLVMGetNamedFunction(g->module,
                                                     "aigen_rel_key_equal");
        LLVMTypeRef params[4] = {g->p_i8, g->t_i32, g->p_i8, g->t_i32};
        LLVMTypeRef type = LLVMFunctionType(g->t_i32, params, 4, 0);
        if (!function)
          function = LLVMAddFunction(g->module, "aigen_rel_key_equal", type);
        LLVMValueRef args[4] = {keys[k].ptr, keys[k].len, stored_ptr,
                                length_value};
        LLVMValueRef compared =
            LLVMBuildCall2(g->builder, type, function, args, 4, "key.cmp");
        equal =
            LLVMBuildICmp(g->builder, LLVMIntNE, compared, c_i32(g, 0), "");
      }
    } else {
      LLVMValueRef stored = load_i64_cell(g, f->out_col[k], node->out_types[k],
                                          group_id);
      equal = LLVMBuildICmp(g->builder, LLVMIntEQ, keys[k].value, stored, "");
    }
    same = LLVMBuildAnd(g->builder, same, equal, "");
  }
  return same;
}

static void emit_group_initialize(FnGen *f, RelGen *g,
                                const aigen_rel_plan *plan,
                                const aigen_rel_node *node,
                                const EmitValue *keys, LLVMValueRef input_row,
                                LLVMValueRef group_id) {
  for (uint32_t k = 0; k < node->u.group.group_count; ++k) {
    if (node->out_types[k] == AIGEN_REL_TYPE_STR) {
      uint32_t key_expr = node->u.group.group_key[k];
      if (plan->expr[key_expr].kind == AIGEN_REL_EXPR_COLUMN) {
        uint32_t source = plan->expr[key_expr].column;
        copy_cell(g, AIGEN_REL_TYPE_STR, f->in_col[source], input_row,
                  f->out_col[k], group_id);
      } else {
        LLVMValueRef base = emit_str_base(f, key_expr, REL_SIDE_IN);
        store_str_slice_ptr(g, f->out_col[k], group_id, base, keys[k].ptr,
                            keys[k].len);
      }
    } else {
      store_i64_cell(g, f->out_col[k], node->out_types[k], group_id,
                     keys[k].value);
    }
  }
  for (uint32_t a = 0; a < node->u.group.aggregate_count; ++a) {
    uint32_t column = node->u.group.group_count + a;
    aigen_rel_agg_kind kind = node->u.group.aggregate[a].kind;
    int64_t neutral = 0;
    if (kind == AIGEN_REL_AGG_MIN)
      neutral = (node->out_types[column] == AIGEN_REL_TYPE_I32 ||
                 node->out_types[column] == AIGEN_REL_TYPE_DATE)
                    ? INT32_MAX
                    : INT64_MAX;
    else if (kind == AIGEN_REL_AGG_MAX)
      neutral = (node->out_types[column] == AIGEN_REL_TYPE_I32 ||
                 node->out_types[column] == AIGEN_REL_TYPE_DATE)
                    ? INT32_MIN
                    : INT64_MIN;
    store_i64_cell(g, f->out_col[column], node->out_types[column], group_id,
                   c_i64(g, neutral));
  }
}

static void emit_group_function(RelGen *g, const aigen_rel_plan *plan,
                                uint32_t node_index) {
  const aigen_rel_node *node = &plan->node[node_index];
  const aigen_rel_node *input = &plan->node[node->u.group.input];
  int cache_eligible = 0;
  if (node->u.group.group_count == 1) {
    uint32_t key_expr = node->u.group.group_key[0];
    if (key_expr < plan->expr_count &&
        plan->expr[key_expr].kind == AIGEN_REL_EXPR_COLUMN) {
      uint32_t column = plan->expr[key_expr].column;
      aigen_rel_type type = input->out_types[column];
      if (type == AIGEN_REL_TYPE_I32 || type == AIGEN_REL_TYPE_DATE ||
          type == AIGEN_REL_TYPE_I64 || type == AIGEN_REL_TYPE_DEC2 ||
          type == AIGEN_REL_TYPE_DEC4 || type == AIGEN_REL_TYPE_DEC6)
        cache_eligible = 1;
    }
  }
  char name[48];
  snprintf(name, sizeof name, "rel_group_%u", node_index);
  FnGen f;
  LLVMValueRef function;
  function_entry(g, &f, name, &function);
  preload_columns(&f, f.in_col, offsetof(aigen_rel_io, in_col),
                  input->out_count);
  preload_columns(&f, f.in_base, offsetof(aigen_rel_io, in_base),
                  input->out_count);
  preload_columns(&f, f.out_col, offsetof(aigen_rel_io, out_col),
                  node->out_count);
  if (node_has_selection(plan, node->u.group.input))
    f.in_sel = load_pointer_field(&f, offsetof(aigen_rel_io, in_sel));
  LLVMValueRef slots =
      load_pointer_field(&f, offsetof(aigen_rel_io, group_slots));
  LLVMValueRef mask = load_i64_field(&f, offsetof(aigen_rel_io, group_mask));
  LLVMValueRef rows = load_i64_field(&f, offsetof(aigen_rel_io, in_rows));
  LLVMValueRef row_slot = alloca_i64(&f, 0);
  LLVMValueRef out_slot = alloca_i64_value(
      &f, load_i64_field(&f, offsetof(aigen_rel_io, out_rows)));
  LLVMValueRef slot_slot = alloca_i64(&f, 0);
  LLVMValueRef gid_slot = alloca_i64(&f, 0);
  LLVMValueRef last_slot = NULL;
  LLVMValueRef group_cache = NULL;
  LLVMValueRef group_domain = NULL;
  LLVMValueRef group_domain_min = NULL;
  if (cache_eligible) {
    last_slot = alloca_i64_value(
        &f, load_i64_field(&f, offsetof(aigen_rel_io, group_last)));
    group_cache = load_i64_field(&f, offsetof(aigen_rel_io, group_cache));
    group_domain = load_i64_field(&f, offsetof(aigen_rel_io, group_domain));
    group_domain_min =
        load_i64_field(&f, offsetof(aigen_rel_io, group_domain_min));
  }
  LLVMBasicBlockRef cond =
      LLVMAppendBasicBlockInContext(g->context, function, "cond");
  LLVMBasicBlockRef body =
      LLVMAppendBasicBlockInContext(g->context, function, "body");
  LLVMBasicBlockRef direct = NULL;
  LLVMBasicBlockRef direct_new = NULL;
  LLVMBasicBlockRef direct_found = NULL;
  LLVMBasicBlockRef mode_dispatch = NULL;
  LLVMBasicBlockRef sorted_check = NULL;
  LLVMBasicBlockRef verify_last = NULL;
  LLVMBasicBlockRef cached = NULL;
  LLVMBasicBlockRef new_group_sorted = NULL;
  if (cache_eligible) {
    direct = LLVMAppendBasicBlockInContext(g->context, function, "direct");
    direct_new =
        LLVMAppendBasicBlockInContext(g->context, function, "direct.new");
    direct_found =
        LLVMAppendBasicBlockInContext(g->context, function, "direct.found");
    mode_dispatch =
        LLVMAppendBasicBlockInContext(g->context, function, "mode.dispatch");
    sorted_check =
        LLVMAppendBasicBlockInContext(g->context, function, "sorted.check");
    verify_last =
        LLVMAppendBasicBlockInContext(g->context, function, "verify.last");
    cached = LLVMAppendBasicBlockInContext(g->context, function, "cached");
    new_group_sorted =
        LLVMAppendBasicBlockInContext(g->context, function, "new.group.sorted");
  }
  LLVMBasicBlockRef hash_block =
      LLVMAppendBasicBlockInContext(g->context, function, "hash");
  LLVMBasicBlockRef probe =
      LLVMAppendBasicBlockInContext(g->context, function, "probe");
  LLVMBasicBlockRef check =
      LLVMAppendBasicBlockInContext(g->context, function, "check");
  LLVMBasicBlockRef probe_next =
      LLVMAppendBasicBlockInContext(g->context, function, "probe.next");
  LLVMBasicBlockRef new_group =
      LLVMAppendBasicBlockInContext(g->context, function, "new.group");
  LLVMBasicBlockRef found_entry =
      LLVMAppendBasicBlockInContext(g->context, function, "found.entry");
  LLVMBasicBlockRef update =
      LLVMAppendBasicBlockInContext(g->context, function, "update");
  LLVMBasicBlockRef done =
      LLVMAppendBasicBlockInContext(g->context, function, "done");
  LLVMBuildBr(g->builder, cond);
  LLVMPositionBuilderAtEnd(g->builder, cond);
  LLVMValueRef row = load_alloca(&f, row_slot, g->t_i64, 8);
  LLVMValueRef more = LLVMBuildICmp(g->builder, LLVMIntULT, row, rows, "");
  LLVMBuildCondBr(g->builder, more, body, done);
  LLVMPositionBuilderAtEnd(g->builder, body);
  LLVMValueRef input_row = f.in_sel ? selected_row(&f, f.in_sel, row) : row;
  EmitValue keys[AIGEN_REL_MAX_GROUP_KEYS];
  for (uint32_t k = 0; k < node->u.group.group_count; ++k)
    keys[k] = emit_expr(&f, node->u.group.group_key[k], input, REL_SIDE_IN,
                        input_row);
  if (cache_eligible) {
    LLVMValueRef is_direct =
        LLVMBuildICmp(g->builder, LLVMIntNE, group_domain, c_i64(g, 0), "");
    LLVMBuildCondBr(g->builder, is_direct, direct, mode_dispatch);
    LLVMPositionBuilderAtEnd(g->builder, mode_dispatch);
    LLVMValueRef is_sorted =
        LLVMBuildICmp(g->builder, LLVMIntNE, group_cache, c_i64(g, 0), "");
    LLVMBuildCondBr(g->builder, is_sorted, sorted_check, hash_block);
    LLVMPositionBuilderAtEnd(g->builder, sorted_check);
    LLVMValueRef last_gid = load_alloca(&f, last_slot, g->t_i64, 8);
    LLVMValueRef last_valid =
        LLVMBuildICmp(g->builder, LLVMIntNE, last_gid, c_i64(g, -1), "");
    LLVMBuildCondBr(g->builder, last_valid, verify_last, new_group_sorted);
    LLVMPositionBuilderAtEnd(g->builder, verify_last);
    LLVMValueRef same_last =
        emit_group_keys_equal(&f, node, keys, last_gid);
    LLVMBuildCondBr(g->builder, same_last, cached, new_group_sorted);
    LLVMPositionBuilderAtEnd(g->builder, cached);
    LLVMValueRef cached_copy = LLVMBuildStore(g->builder, last_gid, gid_slot);
    LLVMSetAlignment(cached_copy, 8);
    LLVMBuildBr(g->builder, update);
    LLVMPositionBuilderAtEnd(g->builder, new_group_sorted);
    LLVMValueRef sorted_gid = load_alloca(&f, out_slot, g->t_i64, 8);
    LLVMValueRef sorted_next =
        LLVMBuildAdd(g->builder, sorted_gid, c_i64(g, 1), "");
    LLVMValueRef sorted_store =
        LLVMBuildStore(g->builder, sorted_next, out_slot);
    LLVMSetAlignment(sorted_store, 8);
    emit_group_initialize(&f, g, plan, node, keys, input_row,
                          sorted_gid);
    LLVMValueRef sorted_gid_copy =
        LLVMBuildStore(g->builder, sorted_gid, gid_slot);
    LLVMSetAlignment(sorted_gid_copy, 8);
    LLVMValueRef sorted_last =
        LLVMBuildStore(g->builder, sorted_gid, last_slot);
    LLVMSetAlignment(sorted_last, 8);
    LLVMBuildBr(g->builder, update);
    LLVMPositionBuilderAtEnd(g->builder, direct);
    LLVMValueRef direct_index =
        LLVMBuildSub(g->builder, keys[0].value, group_domain_min, "");
    LLVMValueRef direct_entry =
        LLVMBuildLoad2(g->builder, g->t_i32,
                       slot_index(g, slots, direct_index), "");
    LLVMSetAlignment(direct_entry, 4);
    LLVMValueRef direct_empty =
        LLVMBuildICmp(g->builder, LLVMIntEQ, direct_entry, c_i32(g, 0), "");
    LLVMBuildCondBr(g->builder, direct_empty, direct_new, direct_found);
    LLVMPositionBuilderAtEnd(g->builder, direct_found);
    LLVMValueRef direct_found_id =
        LLVMBuildSub(g->builder, direct_entry, c_i32(g, 1), "");
    LLVMValueRef direct_found_gid =
        LLVMBuildZExt(g->builder, direct_found_id, g->t_i64, "");
    LLVMValueRef direct_found_copy =
        LLVMBuildStore(g->builder, direct_found_gid, gid_slot);
    LLVMSetAlignment(direct_found_copy, 8);
    LLVMBuildBr(g->builder, update);
    LLVMPositionBuilderAtEnd(g->builder, direct_new);
    LLVMValueRef direct_gid = load_alloca(&f, out_slot, g->t_i64, 8);
    LLVMValueRef direct_gid32 =
        LLVMBuildTrunc(g->builder, direct_gid, g->t_i32, "");
    LLVMValueRef direct_encoded =
        LLVMBuildAdd(g->builder, direct_gid32, c_i32(g, 1), "");
    LLVMValueRef direct_slot_gid = LLVMBuildStore(
        g->builder, direct_encoded, slot_index(g, slots, direct_index));
    LLVMSetAlignment(direct_slot_gid, 4);
    LLVMValueRef direct_next =
        LLVMBuildAdd(g->builder, direct_gid, c_i64(g, 1), "");
    LLVMValueRef direct_out_store =
        LLVMBuildStore(g->builder, direct_next, out_slot);
    LLVMSetAlignment(direct_out_store, 8);
    emit_group_initialize(&f, g, plan, node, keys, input_row, direct_gid);
    LLVMValueRef direct_gid_copy =
        LLVMBuildStore(g->builder, direct_gid, gid_slot);
    LLVMSetAlignment(direct_gid_copy, 8);
    LLVMBuildBr(g->builder, update);
    LLVMPositionBuilderAtEnd(g->builder, hash_block);
  } else {
    LLVMBuildBr(g->builder, hash_block);
    LLVMPositionBuilderAtEnd(g->builder, hash_block);
  }
  LLVMValueRef hash =
      emit_group_hash_keys(g, keys, node->u.group.group_count);
  LLVMValueRef slot = LLVMBuildAnd(g->builder, hash, mask, "");
  LLVMValueRef slot_store = LLVMBuildStore(g->builder, slot, slot_slot);
  LLVMSetAlignment(slot_store, 8);
  LLVMBuildBr(g->builder, probe);
  LLVMPositionBuilderAtEnd(g->builder, probe);
  LLVMValueRef current_slot = load_alloca(&f, slot_slot, g->t_i64, 8);
  LLVMValueRef entry =
      LLVMBuildLoad2(g->builder, g->t_i32,
                     slot_index(g, slots, current_slot), "");
  LLVMSetAlignment(entry, 4);
  LLVMValueRef empty =
      LLVMBuildICmp(g->builder, LLVMIntEQ, entry, c_i32(g, 0), "");
  LLVMBuildCondBr(g->builder, empty, new_group, check);
  LLVMPositionBuilderAtEnd(g->builder, check);
  LLVMValueRef candidate =
      LLVMBuildSub(g->builder, entry, c_i32(g, 1), "");
  LLVMValueRef candidate64 =
      LLVMBuildZExt(g->builder, candidate, g->t_i64, "");
  LLVMValueRef same =
      emit_group_keys_equal(&f, node, keys, candidate64);
  LLVMBuildCondBr(g->builder, same, found_entry, probe_next);
  LLVMPositionBuilderAtEnd(g->builder, probe_next);
  LLVMValueRef next_slot =
      LLVMBuildAdd(g->builder, current_slot, c_i64(g, 1), "");
  next_slot = LLVMBuildAnd(g->builder, next_slot, mask, "");
  LLVMValueRef next_slot_store =
      LLVMBuildStore(g->builder, next_slot, slot_slot);
  LLVMSetAlignment(next_slot_store, 8);
  LLVMBuildBr(g->builder, probe);
  LLVMPositionBuilderAtEnd(g->builder, new_group);
  LLVMValueRef group_id = load_alloca(&f, out_slot, g->t_i64, 8);
  LLVMValueRef group_id32 = LLVMBuildTrunc(g->builder, group_id, g->t_i32, "");
  LLVMValueRef encoded_gid =
      LLVMBuildAdd(g->builder, group_id32, c_i32(g, 1), "");
  LLVMValueRef slot_gid = LLVMBuildStore(g->builder, encoded_gid,
                                         slot_index(g, slots, current_slot));
  LLVMSetAlignment(slot_gid, 4);
  LLVMValueRef gid_next = LLVMBuildAdd(g->builder, group_id, c_i64(g, 1), "");
  LLVMValueRef out_store = LLVMBuildStore(g->builder, gid_next, out_slot);
  LLVMSetAlignment(out_store, 8);
  emit_group_initialize(&f, g, plan, node, keys, input_row, group_id);
  LLVMValueRef gid_copy = LLVMBuildStore(g->builder, group_id, gid_slot);
  LLVMSetAlignment(gid_copy, 8);
  LLVMBuildBr(g->builder, update);
  LLVMPositionBuilderAtEnd(g->builder, found_entry);
  LLVMValueRef found_gid = LLVMBuildZExt(g->builder, candidate, g->t_i64, "");
  LLVMValueRef found_copy = LLVMBuildStore(g->builder, found_gid, gid_slot);
  LLVMSetAlignment(found_copy, 8);
  LLVMBuildBr(g->builder, update);
  LLVMPositionBuilderAtEnd(g->builder, update);
  LLVMValueRef output_group = load_alloca(&f, gid_slot, g->t_i64, 8);
  for (uint32_t a = 0; a < node->u.group.aggregate_count; ++a) {
    uint32_t column = node->u.group.group_count + a;
    aigen_rel_agg_kind kind = node->u.group.aggregate[a].kind;
    aigen_rel_type out_type = node->out_types[column];
    LLVMValueRef current =
        load_i64_cell(g, f.out_col[column], out_type, output_group);
    LLVMValueRef updated = current;
    if (kind == AIGEN_REL_AGG_COUNT) {
      updated = LLVMBuildAdd(g->builder, current, c_i64(g, 1), "");
    } else {
      EmitValue argument = emit_expr(&f, node->u.group.aggregate[a].expr,
                                     input, REL_SIDE_IN, input_row);
      if (kind == AIGEN_REL_AGG_SUM) {
        updated = LLVMBuildAdd(g->builder, current, argument.value, "");
      } else if (kind == AIGEN_REL_AGG_MIN) {
        LLVMValueRef less = LLVMBuildICmp(g->builder, LLVMIntSLT,
                                           argument.value, current, "");
        updated =
            LLVMBuildSelect(g->builder, less, argument.value, current, "");
      } else {
        LLVMValueRef greater = LLVMBuildICmp(g->builder, LLVMIntSGT,
                                             argument.value, current, "");
        updated =
            LLVMBuildSelect(g->builder, greater, argument.value, current, "");
      }
    }
    store_i64_cell(g, f.out_col[column], out_type, output_group, updated);
  }
  LLVMValueRef row_next = LLVMBuildAdd(g->builder, row, c_i64(g, 1), "");
  LLVMValueRef row_store = LLVMBuildStore(g->builder, row_next, row_slot);
  LLVMSetAlignment(row_store, 8);
  LLVMBuildBr(g->builder, cond);
  LLVMPositionBuilderAtEnd(g->builder, done);
  store_i64_field(&f, offsetof(aigen_rel_io, out_rows),
                  load_alloca(&f, out_slot, g->t_i64, 8));
  if (cache_eligible)
    store_i64_field(&f, offsetof(aigen_rel_io, group_last),
                    load_alloca(&f, last_slot, g->t_i64, 8));
  LLVMBuildRetVoid(g->builder);
}

int aigen_rel_join_swap_emit(const aigen_rel_plan *plan,
                             uint32_t node_index) {
  if (!plan || node_index >= plan->node_count)
    return 0;
  const aigen_rel_node *join = &plan->node[node_index];
  if (join->kind != AIGEN_REL_NODE_JOIN ||
      (join->u.join.kind != AIGEN_REL_JOIN_SEMI &&
       join->u.join.kind != AIGEN_REL_JOIN_ANTI))
    return 0;
  uint32_t current = join->u.join.right;
  for (uint32_t depth = 0; depth < plan->node_count; ++depth) {
    if (current >= plan->node_count)
      return 0;
    const aigen_rel_node *node = &plan->node[current];
    if (node->kind == AIGEN_REL_NODE_FILTER) {
      current = node->u.filter.input;
      continue;
    }
    if (node->kind == AIGEN_REL_NODE_SCAN)
      return node->out_count >= AIGEN_REL_SCAN_OPERATOR_MIN_COLUMNS;
    return 0;
  }
  return 0;
}

LLVMModuleRef aigen_rel_codegen_join_probe(const aigen_rel_plan *plan,
                                             uint32_t node_index,
                                             LLVMContextRef context,
                                             const char **error) {
  if (!plan || !context || node_index >= plan->node_count ||
      plan->node[node_index].kind != AIGEN_REL_NODE_JOIN) {
    if (error)
      *error = "invalid join probe codegen arguments";
    return NULL;
  }
  RelGen g;
  memset(&g, 0, sizeof(g));
  g.context = context;
  g.module = LLVMModuleCreateWithNameInContext("aigen_rel_join_probe", context);
  g.builder = LLVMCreateBuilderInContext(context);
  g.plan = plan;
  g.error = error;
  g.t_void = LLVMVoidTypeInContext(context);
  g.t_i1 = LLVMInt1TypeInContext(context);
  g.t_i8 = LLVMInt8TypeInContext(context);
  g.t_i32 = LLVMInt32TypeInContext(context);
  g.t_i64 = LLVMInt64TypeInContext(context);
  g.t_f64 = LLVMDoubleTypeInContext(context);
  g.p_i8 = LLVMPointerType(g.t_i8, 0);
  if (error)
    *error = NULL;
  emit_join_probe_function(&g, plan, node_index);
  LLVMDisposeBuilder(g.builder);
  if (g.failed) {
    LLVMDisposeModule(g.module);
    return NULL;
  }
  return g.module;
}

LLVMModuleRef aigen_rel_codegen(const aigen_rel_plan *plan,
                                LLVMContextRef context, const char **error) {
  if (!plan || !context) {
    if (error)
      *error = "invalid codegen arguments";
    return NULL;
  }
  RelGen g;
  memset(&g, 0, sizeof(g));
  g.context = context;
  g.module = LLVMModuleCreateWithNameInContext("aigen_rel_pipeline", context);
  g.builder = LLVMCreateBuilderInContext(context);
  g.plan = plan;
  g.error = error;
  g.t_void = LLVMVoidTypeInContext(context);
  g.t_i1 = LLVMInt1TypeInContext(context);
  g.t_i8 = LLVMInt8TypeInContext(context);
  g.t_i32 = LLVMInt32TypeInContext(context);
  g.t_i64 = LLVMInt64TypeInContext(context);
  g.t_f64 = LLVMDoubleTypeInContext(context);
  g.p_i8 = LLVMPointerType(g.t_i8, 0);
  if (error)
    *error = NULL;
  for (uint32_t node = 0; node < plan->node_count && !g.failed; ++node) {
    switch (plan->node[node].kind) {
    case AIGEN_REL_NODE_FILTER: {
      aigen_rel_host_filter host_filter;
      if (!aigen_rel_host_filter_compile(plan, node, &host_filter))
        emit_filter_function(&g, plan, node);
      break;
    }
    case AIGEN_REL_NODE_PROJECT: {
      aigen_rel_host_project host_project;
      if (!aigen_rel_host_project_compile(plan, node, &host_project))
        emit_project_function(&g, plan, node);
      break;
    }
    case AIGEN_REL_NODE_JOIN:
      if (aigen_rel_join_host_only(plan, node))
        break;
      if (!aigen_rel_join_host_build(plan, node, 0))
        emit_join_build_function(&g, plan, node, 0);
      if (!aigen_rel_join_host_probe_supported(plan, node))
        emit_join_probe_function(&g, plan, node);
      if (aigen_rel_join_swap_emit(plan, node)) {
        if (!aigen_rel_join_host_build(plan, node, 1))
          emit_join_build_function(&g, plan, node, 1);
        emit_join_probe_swap_function(&g, plan, node);
      }
      break;
    case AIGEN_REL_NODE_GROUP:
      if (aigen_rel_group_host_only(plan, node))
        break;
      emit_group_function(&g, plan, node);
      break;
    case AIGEN_REL_NODE_SCAN:
    case AIGEN_REL_NODE_TOPN:
      break;
    }
  }
  LLVMDisposeBuilder(g.builder);
  if (g.failed) {
    LLVMDisposeModule(g.module);
    return NULL;
  }
  return g.module;
}
