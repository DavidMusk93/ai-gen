/* Code generation: plan in, LLVM module out.
 *
 * The generator is ordinary C calling LLVM's C API. It emits one function,
 *
 *     void aigen_kernel(aigen_kernel_io *io);
 *
 * whose body is the plan unrolled: a row loop, the filter predicate, a group
 * index computed from the declared key domains, one accumulation per aggregate
 * with the plan's expression tree inlined, and a final pass that marks the
 * observed groups. Offsets and array shapes come from `offsetof` on the shared
 * ABI struct, so the generator cannot drift from the harness.
 *
 * The module is returned to the caller, which hands it to jitkit. Nothing here
 * knows how to compile, map or destroy code.
 */

#include "aigen.h"

#include <llvm-c/Core.h>

#include <stddef.h>
#include <string.h>

#include "aigen_codegen.h"
#include "aigen_kernel.h"

typedef struct {
  LLVMContextRef context;
  LLVMModuleRef module;
  LLVMBuilderRef builder;
  LLVMValueRef function;
  LLVMValueRef io;
  LLVMValueRef rows;
  const aigen_plan *plan;
  const aigen_column_layout *layout;
  const char *error;
} Generator;

static void generator_error(Generator *g, const char *message) {
  if (g->error == NULL)
    g->error = message;
}

static LLVMTypeRef type_i8(Generator *g) {
  return LLVMInt8TypeInContext(g->context);
}
static LLVMTypeRef type_i32(Generator *g) {
  return LLVMInt32TypeInContext(g->context);
}
static LLVMTypeRef type_i64(Generator *g) {
  return LLVMInt64TypeInContext(g->context);
}
static LLVMTypeRef type_f64(Generator *g) {
  return LLVMDoubleTypeInContext(g->context);
}

static LLVMValueRef const_i32_zero(Generator *g) {
  return LLVMConstInt(type_i32(g), 0, 0);
}

static LLVMValueRef const_i64(Generator *g, int64_t value) {
  return LLVMConstInt(type_i64(g), (uint64_t)value, 1);
}

static LLVMValueRef const_f64(Generator *g, double value) {
  return LLVMConstReal(type_f64(g), value);
}

/* Byte pointer -> typed pointer. LLVM's load/store take typed pointers, so every
 * byte-offset access is cast once, at the use site. */
static LLVMValueRef typed(Generator *g, LLVMValueRef pointer, LLVMTypeRef type) {
  return LLVMBuildBitCast(g->builder, pointer, LLVMPointerType(type, 0), "");
}

/* Pointer to io + byte offset, typed i8*. */
static LLVMValueRef field_ptr(Generator *g, size_t offset) {
  LLVMValueRef index = const_i64(g, (int64_t)offset);
  return LLVMBuildInBoundsGEP2(g->builder, type_i8(g), g->io, &index, 1, "");
}

/* Pointer into an io array: base offset + element_index * stride. */
static LLVMValueRef array_element(Generator *g, size_t base, size_t stride,
                                  LLVMValueRef element) {
  LLVMValueRef offset =
      LLVMBuildMul(g->builder, element, const_i64(g, (int64_t)stride), "");
  return LLVMBuildInBoundsGEP2(g->builder, type_i8(g), field_ptr(g, base),
                               &offset, 1, "");
}

/* io->columns[layout_index] as i8*. */
static LLVMValueRef column_base(Generator *g, size_t layout_index) {
  LLVMValueRef slot =
      field_ptr(g, offsetof(aigen_kernel_io, columns) +
                        layout_index * sizeof(const void *));
  return LLVMBuildLoad2(g->builder, LLVMPointerType(type_i8(g), 0), slot, "");
}

static size_t layout_index_of(const Generator *g, const char *name) {
  size_t index;
  if (name == NULL)
    return (size_t)-1;
  for (index = 0; index < g->layout->count; ++index)
    if (strcmp(g->layout->columns[index]->name, name) == 0)
      return index;
  return (size_t)-1;
}

static LLVMValueRef load_f64_column(Generator *g, size_t layout_index,
                                    LLVMValueRef row) {
  LLVMValueRef base = column_base(g, layout_index);
  LLVMValueRef offset = LLVMBuildMul(g->builder, row, const_i64(g, 8), "");
  LLVMValueRef pointer =
      LLVMBuildInBoundsGEP2(g->builder, type_i8(g), base, &offset, 1, "");
  LLVMValueRef value =
      LLVMBuildLoad2(g->builder, type_f64(g), typed(g, pointer, type_f64(g)), "");
  LLVMSetAlignment(value, 8);
  return value;
}

/* Evaluate the plan's expression for `row`, as straight-line IR. */
static LLVMValueRef emit_expr(Generator *g, const aigen_expr *expr,
                              LLVMValueRef row) {
  if (expr == NULL) {
    generator_error(g, "null expression reached codegen");
    return NULL;
  }
  if (expr->kind == AIGEN_EXPR_CONST)
    return const_f64(g, expr->constant);
  if (expr->kind == AIGEN_EXPR_COLUMN) {
    const size_t index = layout_index_of(g, expr->column);
    if (index == (size_t)-1) {
      generator_error(g, "expression column missing from the layout");
      return NULL;
    }
    return load_f64_column(g, index, row);
  }
  {
    LLVMValueRef left = emit_expr(g, expr->left, row);
    LLVMValueRef right;
    if (left == NULL)
      return NULL;
    right = emit_expr(g, expr->right, row);
    if (right == NULL)
      return NULL;
    switch (expr->kind) {
    case AIGEN_EXPR_ADD:
      return LLVMBuildFAdd(g->builder, left, right, "");
    case AIGEN_EXPR_SUB:
      return LLVMBuildFSub(g->builder, left, right, "");
    case AIGEN_EXPR_MUL:
      return LLVMBuildFMul(g->builder, left, right, "");
    case AIGEN_EXPR_DIV:
      return LLVMBuildFDiv(g->builder, left, right, "");
    default:
      break;
    }
  }
  generator_error(g, "unknown expression node reached codegen");
  return NULL;
}

/* sums[slot][aggregate] += value for every non-count aggregate. `scale` is the
 * multiply applied to every value: 1.0 for kept rows, 0.0 for discarded ones,
 * which is how the branchless strategies turn a predicate into arithmetic. */
static int emit_accumulate_scaled(Generator *g, LLVMValueRef slot,
                                  LLVMValueRef row, LLVMValueRef scale) {
  const size_t sums_base = offsetof(aigen_kernel_io, sums);
  size_t index;

  for (index = 0; index < g->plan->aggregate_count; ++index) {
    const aigen_aggregate *aggregate = &g->plan->aggregates[index];
    LLVMValueRef linear;
    LLVMValueRef pointer;
    LLVMValueRef current;
    LLVMValueRef value;

    if (aggregate->kind == AIGEN_AGG_COUNT)
      continue;
    value = emit_expr(g, aggregate->value, row);
    if (value == NULL)
      return 0;
    if (scale != NULL)
      value = LLVMBuildFMul(g->builder, value, scale, "");
    linear = LLVMBuildMul(g->builder, slot, const_i64(g, AIGEN_MAX_AGGREGATES),
                          "");
    linear = LLVMBuildAdd(g->builder, linear, const_i64(g, (int64_t)index), "");
    pointer = typed(g, array_element(g, sums_base, 8, linear), type_f64(g));
    current = LLVMBuildLoad2(g->builder, type_f64(g), pointer, "");
    LLVMSetAlignment(current, 8);
    LLVMSetAlignment(
        LLVMBuildStore(g->builder,
                       LLVMBuildFAdd(g->builder, current, value, ""), pointer),
        8);
  }
  return 1;
}

/* Vector helpers live with the masked strategy below; the accumulator needs the
 * type before that point. */
static LLVMTypeRef type_v4f64(Generator *g);

/* Accumulate four aggregates at once into sums[slot][0..3] and the rest scalar.
 * One unaligned load/add/store replaces four RMW chains; the four lane values
 * are assembled in registers, which is cheap next to the memory traffic. */
static int emit_accumulate_vec4(Generator *g, LLVMValueRef slot,
                               LLVMValueRef row) {
  const size_t sums_base = offsetof(aigen_kernel_io, sums);
  LLVMValueRef lanes[4];
  size_t count = 0;
  size_t index;
  LLVMValueRef vector = NULL;
  LLVMValueRef pointer;
  LLVMValueRef current;
  LLVMValueRef linear;

  for (index = 0; index < g->plan->aggregate_count && count < 4; ++index) {
    const aigen_aggregate *aggregate = &g->plan->aggregates[index];
    LLVMValueRef value;
    if (aggregate->kind == AIGEN_AGG_COUNT)
      continue;
    value = emit_expr(g, aggregate->value, row);
    if (value == NULL)
      return 0;
    lanes[count++] = value;
  }
  if (count > 0) {
    vector = LLVMGetUndef(type_v4f64(g));
    for (index = 0; index < count; ++index)
      vector = LLVMBuildInsertElement(
          g->builder, vector, lanes[index],
          LLVMConstInt(type_i32(g), (uint64_t)index, 0), "");
    linear = LLVMBuildMul(g->builder, slot,
                          const_i64(g, AIGEN_MAX_AGGREGATES), "");
    pointer = typed(g, array_element(g, sums_base, 8, linear), type_v4f64(g));
    current = LLVMBuildLoad2(g->builder, type_v4f64(g), pointer, "");
    LLVMSetAlignment(current, 8);
    LLVMSetAlignment(
        LLVMBuildStore(
            g->builder,
            LLVMBuildFAdd(g->builder, current, vector, ""), pointer),
        8);
  }
  /* Anything past the first four aggregates stays scalar. */
  for (index = 4; index < g->plan->aggregate_count; ++index) {
    const aigen_aggregate *aggregate = &g->plan->aggregates[index];
    LLVMValueRef value;
    LLVMValueRef pointer_scalar;
    LLVMValueRef current_scalar;
    LLVMValueRef linear_scalar;
    if (aggregate->kind == AIGEN_AGG_COUNT)
      continue;
    value = emit_expr(g, aggregate->value, row);
    if (value == NULL)
      return 0;
    linear_scalar = LLVMBuildAdd(
        g->builder,
        LLVMBuildMul(g->builder, slot, const_i64(g, AIGEN_MAX_AGGREGATES), ""),
        const_i64(g, (int64_t)index), "");
    pointer_scalar =
        typed(g, array_element(g, sums_base, 8, linear_scalar), type_f64(g));
    current_scalar =
        LLVMBuildLoad2(g->builder, type_f64(g), pointer_scalar, "");
    LLVMSetAlignment(current_scalar, 8);
    LLVMSetAlignment(
        LLVMBuildStore(
            g->builder,
            LLVMBuildFAdd(g->builder, current_scalar, value, ""),
            pointer_scalar),
        8);
  }
  return 1;
}

/* counts[slot] += increment (1 for kept rows, 0 for discarded ones). */
static void emit_count(Generator *g, LLVMValueRef slot, LLVMValueRef increment) {
  LLVMValueRef pointer = typed(
      g, array_element(g, offsetof(aigen_kernel_io, counts), 8, slot),
      type_i64(g));
  LLVMValueRef current = LLVMBuildLoad2(g->builder, type_i64(g), pointer, "");
  LLVMSetAlignment(current, 8);
  LLVMSetAlignment(
      LLVMBuildStore(g->builder,
                     LLVMBuildAdd(g->builder, current, increment, ""), pointer),
      8);
}

/* Group index for `row` as i64, or -1 when a key value is outside its domain. */
static LLVMValueRef emit_group(Generator *g, LLVMValueRef row) {
  LLVMValueRef group = const_i64(g, 0);
  int64_t domain = 1;
  size_t key;

  for (key = 0; key < g->plan->group_key_count; ++key) {
    const aigen_group_key *group_key = &g->plan->group_keys[key];
    const size_t layout_index = layout_index_of(g, group_key->column);
    LLVMValueRef pointer;
    LLVMValueRef byte;
    LLVMValueRef code = const_i64(g, -1);
    size_t value;

    if (layout_index == (size_t)-1) {
      generator_error(g, "group-key column missing from the layout");
      return NULL;
    }
    pointer = LLVMBuildInBoundsGEP2(g->builder, type_i8(g),
                                    column_base(g, layout_index), &row, 1, "");
    byte = LLVMBuildLoad2(g->builder, type_i8(g), pointer, "");
    for (value = 0; value < group_key->value_count; ++value) {
      LLVMValueRef match = LLVMBuildICmp(
          g->builder, LLVMIntEQ, byte,
          LLVMConstInt(type_i8(g), (unsigned char)group_key->values[value], 0),
          "");
      code = LLVMBuildSelect(g->builder, match, const_i64(g, (int64_t)value),
                             code, "");
    }
    group = LLVMBuildAdd(
        g->builder, group,
        LLVMBuildMul(g->builder, code, const_i64(g, domain), ""), "");
    domain *= (int64_t)group_key->value_count;
  }
  {
    LLVMValueRef in_range = LLVMBuildICmp(
        g->builder, LLVMIntULT, group,
        const_i64(g, (int64_t)g->plan->group_capacity), "");
    return LLVMBuildSelect(g->builder, in_range, group, const_i64(g, -1),
                           "group");
  }
}

/* Accumulator slot for a row: its group, or (pipelined) the group in the block
 * selected by the row's parity. Two blocks put two iterations between a store
 * and the load that depends on it. */
static LLVMValueRef emit_slot(Generator *g, LLVMValueRef group,
                              LLVMValueRef row) {
  LLVMValueRef parity;
  LLVMValueRef offset;
  if (g->plan->strategy != AIGEN_STRATEGY_PIPELINED)
    return group;
  parity = LLVMBuildAnd(g->builder, row, const_i64(g, 1), "parity");
  offset = LLVMBuildMul(g->builder, parity,
                        const_i64(g, (int64_t)g->plan->group_capacity), "");
  return LLVMBuildAdd(g->builder, group, offset, "slot");
}

/* One predicate, for one row. Integer columns compare in i64 (sign-extended),
 * f64 columns compare as ordered-less/greater so a NaN never passes. */
static LLVMValueRef emit_predicate(Generator *g, size_t layout_index,
                                   const aigen_predicate *predicate,
                                   LLVMValueRef row) {
  const aigen_column *column = g->layout->columns[layout_index];
  const int64_t element = (int64_t)column->element_size;
  LLVMValueRef offset =
      LLVMBuildMul(g->builder, row, const_i64(g, element), "p.byte");
  LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
      g->builder, type_i8(g), column_base(g, layout_index), &offset, 1, "");

  if (column->type == AIGEN_TYPE_F64) {
    LLVMValueRef value;
    LLVMValueRef bound = const_f64(g, predicate->value_f64);
    value =
        LLVMBuildLoad2(g->builder, type_f64(g), typed(g, pointer, type_f64(g)),
                       "p.value");
    LLVMSetAlignment(value, 8);
    switch (predicate->op) {
    case AIGEN_CMP_LE:
      return LLVMBuildFCmp(g->builder, LLVMRealOLE, value, bound, "p");
    case AIGEN_CMP_LT:
      return LLVMBuildFCmp(g->builder, LLVMRealOLT, value, bound, "p");
    case AIGEN_CMP_GE:
      return LLVMBuildFCmp(g->builder, LLVMRealOGE, value, bound, "p");
    case AIGEN_CMP_GT:
      return LLVMBuildFCmp(g->builder, LLVMRealOGT, value, bound, "p");
    case AIGEN_CMP_EQ:
      return LLVMBuildFCmp(g->builder, LLVMRealOEQ, value, bound, "p");
    }
    return NULL;
  }

  {
    LLVMValueRef raw;
    LLVMValueRef value;
    LLVMValueRef bound = const_i64(g, predicate->value_int);
    if (column->type == AIGEN_TYPE_I32) {
      raw = LLVMBuildLoad2(g->builder, type_i32(g),
                           typed(g, pointer, type_i32(g)), "p.value");
      LLVMSetAlignment(raw, 4);
      value = LLVMBuildSExt(g->builder, raw, type_i64(g), "");
    } else {
      raw = LLVMBuildLoad2(g->builder, type_i8(g), pointer, "p.value");
      value = LLVMBuildSExt(g->builder, raw, type_i64(g), "");
    }
    switch (predicate->op) {
    case AIGEN_CMP_LE:
      return LLVMBuildICmp(g->builder, LLVMIntSLE, value, bound, "p");
    case AIGEN_CMP_LT:
      return LLVMBuildICmp(g->builder, LLVMIntSLT, value, bound, "p");
    case AIGEN_CMP_GE:
      return LLVMBuildICmp(g->builder, LLVMIntSGE, value, bound, "p");
    case AIGEN_CMP_GT:
      return LLVMBuildICmp(g->builder, LLVMIntSGT, value, bound, "p");
    case AIGEN_CMP_EQ:
      return LLVMBuildICmp(g->builder, LLVMIntEQ, value, bound, "p");
    }
  }
  return NULL;
}

/* keep = conjunction of every predicate for this row. */
static LLVMValueRef emit_filter_ok(Generator *g, LLVMValueRef row) {
  LLVMValueRef result = NULL;
  size_t index;
  for (index = 0; index < g->layout->predicate_count; ++index) {
    LLVMValueRef term = emit_predicate(g, index, &g->plan->predicates[index],
                                       row);
    if (term == NULL) {
      generator_error(g, "predicate emission failed");
      return NULL;
    }
    result = result == NULL ? term : LLVMBuildAnd(g->builder, result, term, "");
  }
  return result;
}

/* One row, branchless: predicate and validity become selects, so the row loop
 * has one shape for every input. Discarded rows land in slot `capacity`, which
 * the finalize scan never reads. */
static int emit_row_branchless(Generator *g, LLVMValueRef row,
                               LLVMBasicBlockRef next_block) {
  const int64_t discarded = (int64_t)g->plan->group_capacity;
  LLVMValueRef keep = emit_filter_ok(g, row);
  LLVMValueRef group = emit_group(g, row);
  LLVMValueRef valid;
  LLVMValueRef ok;
  LLVMValueRef slot;
  LLVMValueRef scale;
  LLVMValueRef increment;

  if (group == NULL)
    return 0;
  valid = LLVMBuildICmp(g->builder, LLVMIntSGE, group, const_i64(g, 0), "");
  ok = LLVMBuildAnd(g->builder, keep, valid, "use");
  slot = LLVMBuildSelect(g->builder, ok, emit_slot(g, group, row),
                         const_i64(g, discarded), "slot");
  scale = LLVMBuildSelect(g->builder, keep, const_f64(g, 1.0),
                          const_f64(g, 0.0), "scale");
  increment = LLVMBuildZExt(g->builder, keep, type_i64(g), "");
  if (!emit_accumulate_scaled(g, slot, row, scale))
    return 0;
  emit_count(g, slot, increment);
  LLVMBuildBr(g->builder, next_block);
  return 1;
}

/* One row, branchy: a failed predicate or an out-of-domain key leaves the block
 * immediately. 98%-predictable on Q1, which is exactly why the auto-bench
 * candidates exist on both sides of that bet. */
static int emit_row_branchy(Generator *g, LLVMValueRef row,
                            LLVMBasicBlockRef next_block) {
  LLVMBasicBlockRef group_block =
      LLVMAppendBasicBlockInContext(g->context, g->function, "row.group");
  LLVMBasicBlockRef acc_block =
      LLVMAppendBasicBlockInContext(g->context, g->function, "row.acc");
  LLVMValueRef keep = emit_filter_ok(g, row);
  LLVMValueRef group;
  LLVMValueRef valid;

  LLVMBuildCondBr(g->builder, keep, group_block, next_block);

  LLVMPositionBuilderAtEnd(g->builder, group_block);
  group = emit_group(g, row);
  if (group == NULL)
    return 0;
  valid = LLVMBuildICmp(g->builder, LLVMIntSGE, group, const_i64(g, 0), "");
  LLVMBuildCondBr(g->builder, valid, acc_block, next_block);

  LLVMPositionBuilderAtEnd(g->builder, acc_block);
  {
    LLVMValueRef slot = emit_slot(g, group, row);
    const int vectorized = g->plan->strategy == AIGEN_STRATEGY_VEC4;
    if (vectorized) {
      if (!emit_accumulate_vec4(g, slot, row))
        return 0;
    } else if (!emit_accumulate_scaled(g, slot, row, NULL)) {
      return 0;
    }
    emit_count(g, slot, const_i64(g, 1));
  }
  LLVMBuildBr(g->builder, next_block);
  return 1;
}

/* ---- masked SIMD ---------------------------------------------------------
 *
 * Four rows at a time, but instead of scattering each row into its group, the
 * generator builds a vector of group indices and then, per declared group,
 * accumulates with a vector compare. The work per four rows is
 * capacity x aggregates vector operations instead of aggregates scalar
 * operations; whether that trade pays is a measurement, not a preference.
 */

static LLVMTypeRef type_v4i64(Generator *g) {
  return LLVMVectorType(type_i64(g), 4);
}

static LLVMTypeRef type_v4f64(Generator *g) {
  return LLVMVectorType(type_f64(g), 4);
}

static LLVMValueRef splat_i64(Generator *g, int64_t value) {
  LLVMValueRef lane = const_i64(g, value);
  LLVMValueRef lanes[4] = {lane, lane, lane, lane};
  return LLVMConstVector(lanes, 4);
}

static LLVMValueRef splat_f64(Generator *g, double value) {
  LLVMValueRef lane = const_f64(g, value);
  LLVMValueRef lanes[4] = {lane, lane, lane, lane};
  return LLVMConstVector(lanes, 4);
}

/* Build a <4 x i64> from four scalar values. */
static LLVMValueRef vector_of_i64(Generator *g, LLVMValueRef lanes[4]) {
  LLVMValueRef vector = LLVMGetUndef(type_v4i64(g));
  int lane;
  for (lane = 0; lane < 4; ++lane)
    vector = LLVMBuildInsertElement(g->builder, vector, lanes[lane],
                                    LLVMConstInt(type_i32(g), (uint64_t)lane, 0),
                                    "");
  return vector;
}

static LLVMValueRef vector_of_f64(Generator *g, LLVMValueRef lanes[4]) {
  LLVMValueRef vector = LLVMGetUndef(type_v4f64(g));
  int lane;
  for (lane = 0; lane < 4; ++lane)
    vector = LLVMBuildInsertElement(g->builder, vector, lanes[lane],
                                    LLVMConstInt(type_i32(g), (uint64_t)lane, 0),
                                    "");
  return vector;
}

/* Sum the four lanes of a <4 x f64>. */
static LLVMValueRef reduce_f64(Generator *g, LLVMValueRef vector) {
  LLVMValueRef lane[4];
  int index;
  for (index = 0; index < 4; ++index)
    lane[index] = LLVMBuildExtractElement(
        g->builder, vector, LLVMConstInt(type_i32(g), (uint64_t)index, 0), "");
  return LLVMBuildFAdd(
      g->builder,
      LLVMBuildFAdd(g->builder, lane[0], lane[1], ""),
      LLVMBuildFAdd(g->builder, lane[2], lane[3], ""), "");
}

/* Sum the four lanes of a <4 x i64>. */
static LLVMValueRef reduce_i64(Generator *g, LLVMValueRef vector) {
  LLVMValueRef lane[4];
  int index;
  for (index = 0; index < 4; ++index)
    lane[index] = LLVMBuildExtractElement(
        g->builder, vector, LLVMConstInt(type_i32(g), (uint64_t)index, 0), "");
  return LLVMBuildAdd(
      g->builder,
      LLVMBuildAdd(g->builder, lane[0], lane[1], ""),
      LLVMBuildAdd(g->builder, lane[2], lane[3], ""), "");
}

/* Four rows, masked accumulation. Emits into the current block and ends with a
 * branch to `next_block`. */
static int emit_rows_masked(Generator *g, LLVMValueRef base,
                            LLVMBasicBlockRef next_block) {
  LLVMValueRef keep_lane[4];
  LLVMValueRef group_lane[4];
  LLVMValueRef keep_extended[4];
  LLVMValueRef row_lane[4];
  LLVMValueRef group_vector;
  LLVMValueRef keep_vector;
  uint64_t group;

  for (int lane = 0; lane < 4; ++lane) {
    row_lane[lane] =
        lane == 0 ? base
                  : LLVMBuildAdd(g->builder, base, const_i64(g, lane), "");
    keep_lane[lane] = emit_filter_ok(g, row_lane[lane]);
    group_lane[lane] = emit_group(g, row_lane[lane]);
    if (group_lane[lane] == NULL)
      return 0;
    keep_extended[lane] =
        LLVMBuildZExt(g->builder, keep_lane[lane], type_i64(g), "");
  }
  group_vector = vector_of_i64(g, group_lane);
  keep_vector = vector_of_i64(g, keep_extended);

  for (group = 0; group < g->plan->group_capacity; ++group) {
    LLVMValueRef equal = LLVMBuildICmp(g->builder, LLVMIntEQ, group_vector,
                                       splat_i64(g, (int64_t)group), "");
    LLVMValueRef kept =
        LLVMBuildICmp(g->builder, LLVMIntNE, keep_vector, splat_i64(g, 0), "");
    LLVMValueRef selected = LLVMBuildAnd(g->builder, equal, kept, "mask");
    size_t aggregate_index;

    for (aggregate_index = 0; aggregate_index < g->plan->aggregate_count;
         ++aggregate_index) {
      const aigen_aggregate *aggregate = &g->plan->aggregates[aggregate_index];
      LLVMValueRef lanes[4];
      LLVMValueRef value;
      LLVMValueRef masked;
      LLVMValueRef total;
      LLVMValueRef pointer;
      LLVMValueRef current;
      LLVMValueRef linear;
      int lane;

      if (aggregate->kind == AIGEN_AGG_COUNT)
        continue;
      for (lane = 0; lane < 4; ++lane)
        lanes[lane] = emit_expr(g, aggregate->value, row_lane[lane]);
      value = vector_of_f64(g, lanes);
      masked = LLVMBuildSelect(g->builder, selected, value, splat_f64(g, 0.0),
                               "masked");
      total = reduce_f64(g, masked);
      linear = LLVMBuildAdd(
          g->builder,
          LLVMBuildMul(g->builder, const_i64(g, (int64_t)group),
                       const_i64(g, AIGEN_MAX_AGGREGATES), ""),
          const_i64(g, (int64_t)aggregate_index), "");
      pointer = typed(g, array_element(g, offsetof(aigen_kernel_io, sums), 8,
                                       linear),
                      type_f64(g));
      current = LLVMBuildLoad2(g->builder, type_f64(g), pointer, "");
      LLVMSetAlignment(current, 8);
      LLVMSetAlignment(
          LLVMBuildStore(g->builder,
                         LLVMBuildFAdd(g->builder, current, total, ""), pointer),
          8);
    }
    {
      LLVMValueRef widened =
          LLVMBuildZExt(g->builder, selected, type_v4i64(g), "");
      LLVMValueRef total = reduce_i64(g, widened);
      LLVMValueRef pointer =
          typed(g, array_element(g, offsetof(aigen_kernel_io, counts), 8,
                                 const_i64(g, (int64_t)group)),
                type_i64(g));
      LLVMValueRef current = LLVMBuildLoad2(g->builder, type_i64(g), pointer, "");
      LLVMSetAlignment(current, 8);
      LLVMSetAlignment(
          LLVMBuildStore(
              g->builder,
              LLVMBuildAdd(g->builder, current, total, ""), pointer),
          8);
    }
  }
  LLVMBuildBr(g->builder, next_block);
  return 1;
}

/* ---- prefilter -----------------------------------------------------------
 *
 * Chunked two-pass: pass 1 evaluates the predicate and the group index and
 * writes surviving (row, group) pairs into a stack buffer; pass 2 accumulates
 * with neither predicate nor group computation. The filter's selectivity
 * decides whether the compaction pays, which is exactly the question the
 * auto-bench is asked.
 */

#define AIGEN_PREFILTER_CHUNK 256
#define AIGEN_PREFILTER_SHIFT 7
#define AIGEN_PREFILTER_MASK 127

static void emit_loop_prefilter(Generator *g) {
  LLVMBasicBlockRef entry = LLVMGetInsertBlock(g->builder);
  LLVMBasicBlockRef chunk =
      LLVMAppendBasicBlockInContext(g->context, g->function, "chunk");
  LLVMBasicBlockRef chunk_body =
      LLVMAppendBasicBlockInContext(g->context, g->function, "chunk.body");
  LLVMBasicBlockRef scan =
      LLVMAppendBasicBlockInContext(g->context, g->function, "scan");
  LLVMBasicBlockRef scan_body =
      LLVMAppendBasicBlockInContext(g->context, g->function, "scan.body");
  LLVMBasicBlockRef drain =
      LLVMAppendBasicBlockInContext(g->context, g->function, "drain");
  LLVMBasicBlockRef drain_body =
      LLVMAppendBasicBlockInContext(g->context, g->function, "drain.body");
  LLVMBasicBlockRef chunk_next =
      LLVMAppendBasicBlockInContext(g->context, g->function, "chunk.next");
  LLVMBasicBlockRef done =
      LLVMAppendBasicBlockInContext(g->context, g->function, "done");
  LLVMValueRef buffer =
      LLVMBuildArrayAlloca(g->builder, type_i64(g), const_i64(g, AIGEN_PREFILTER_CHUNK),
                           "compact");
  LLVMValueRef base;
  LLVMValueRef base_next;
  LLVMValueRef span;
  LLVMValueRef more;
  LLVMValueRef index;
  LLVMValueRef count;
  LLVMValueRef index_next;
  LLVMValueRef count_next;
  LLVMValueRef row;
  LLVMValueRef keep;
  LLVMValueRef group;
  LLVMValueRef ok;
  LLVMValueRef packed;
  LLVMValueRef slot;
  LLVMValueRef drained;
  LLVMValueRef entry_value;
  LLVMValueRef entry_row;
  LLVMValueRef entry_group;
  LLVMValueRef zero = const_i64(g, 0);

  LLVMSetAlignment(buffer, 8);
  if (g->error != NULL)
    return;
  LLVMBuildBr(g->builder, chunk);

  /* for (base = 0; base < rows; base += CHUNK) */
  LLVMPositionBuilderAtEnd(g->builder, chunk);
  base = LLVMBuildPhi(g->builder, type_i64(g), "base");
  more = LLVMBuildICmp(g->builder, LLVMIntULT, base, g->rows, "chunk.more");
  LLVMBuildCondBr(g->builder, more, chunk_body, done);

  LLVMPositionBuilderAtEnd(g->builder, chunk_body);
  span = LLVMBuildSub(g->builder, g->rows, base, "span");
  span = LLVMBuildSelect(
      g->builder,
      LLVMBuildICmp(g->builder, LLVMIntULT, span,
                    const_i64(g, AIGEN_PREFILTER_CHUNK), ""),
      span, const_i64(g, AIGEN_PREFILTER_CHUNK), "span.clamped");
  LLVMBuildBr(g->builder, scan);

  /* pass 1: for (j = 0; j < span; ++j) */
  LLVMPositionBuilderAtEnd(g->builder, scan);
  index = LLVMBuildPhi(g->builder, type_i64(g), "j");
  count = LLVMBuildPhi(g->builder, type_i64(g), "n");
  more = LLVMBuildICmp(g->builder, LLVMIntULT, index, span, "scan.more");
  LLVMBuildCondBr(g->builder, more, scan_body, drain);

  LLVMPositionBuilderAtEnd(g->builder, scan_body);
  row = LLVMBuildAdd(g->builder, base, index, "row");
  keep = emit_filter_ok(g, row);
  group = emit_group(g, row);
  if (group == NULL)
    return;
  ok = LLVMBuildAnd(
      g->builder, keep,
      LLVMBuildICmp(g->builder, LLVMIntSGE, group, zero, "in.range"), "");
  packed = LLVMBuildOr(
      g->builder,
      LLVMBuildShl(g->builder, row, const_i64(g, AIGEN_PREFILTER_SHIFT), ""),
      group, "packed");
  /* LLVMBuildArrayAlloca returns a pointer to the element type, so the index
   * is a single element offset; a [N x i64] index pair here would compute
   * buffer + count * 8 * 8 and write past the buffer. */
  slot = LLVMBuildInBoundsGEP2(g->builder, type_i64(g), buffer, &count, 1, "");
  LLVMSetAlignment(
      LLVMBuildStore(g->builder,
                     LLVMBuildSelect(g->builder, ok, packed, zero, ""), slot),
      8);
  index_next = LLVMBuildAdd(g->builder, index, const_i64(g, 1), "");
  count_next = LLVMBuildAdd(
      g->builder, count, LLVMBuildZExt(g->builder, ok, type_i64(g), ""), "");
  LLVMBuildBr(g->builder, scan);
  LLVMAddIncoming(index, &zero, &chunk_body, 1);
  LLVMAddIncoming(index, &index_next, &scan_body, 1);
  LLVMAddIncoming(count, &zero, &chunk_body, 1);
  LLVMAddIncoming(count, &count_next, &scan_body, 1);

  /* pass 2: for (k = 0; k < count; ++k) */
  LLVMPositionBuilderAtEnd(g->builder, drain);
  index = LLVMBuildPhi(g->builder, type_i64(g), "k");
  more = LLVMBuildICmp(g->builder, LLVMIntULT, index, count, "drain.more");
  LLVMBuildCondBr(g->builder, more, drain_body, chunk_next);

  LLVMPositionBuilderAtEnd(g->builder, drain_body);
  entry_value = LLVMBuildLoad2(
      g->builder, type_i64(g),
      LLVMBuildInBoundsGEP2(g->builder, type_i64(g), buffer, &index, 1, ""),
      "entry");
  LLVMSetAlignment(entry_value, 8);
  entry_row =
      LLVMBuildAShr(g->builder, entry_value, const_i64(g, AIGEN_PREFILTER_SHIFT),
                    "row");
  entry_group =
      LLVMBuildAnd(g->builder, entry_value,
                   const_i64(g, AIGEN_PREFILTER_MASK), "group");
  if (!emit_accumulate_scaled(g, entry_group, entry_row, NULL))
    return;
  emit_count(g, entry_group, const_i64(g, 1));
  drained = LLVMBuildAdd(g->builder, index, const_i64(g, 1), "");
  LLVMBuildBr(g->builder, drain);
  LLVMAddIncoming(index, &zero, &scan, 1);
  LLVMAddIncoming(index, &drained, &drain_body, 1);

  LLVMPositionBuilderAtEnd(g->builder, chunk_next);
  base_next = LLVMBuildAdd(g->builder, base,
                           const_i64(g, AIGEN_PREFILTER_CHUNK), "");
  LLVMBuildBr(g->builder, chunk);
  LLVMAddIncoming(base, &zero, &entry, 1);
  LLVMAddIncoming(base, &base_next, &chunk_next, 1);

  LLVMPositionBuilderAtEnd(g->builder, done);
}

/* ---- open-domain hash grouping -------------------------------------------
 *
 * The keys declare no domain, so the kernel packs them and linear-probes the
 * table that lives in the ABI struct. This is deliberately the same algorithm
 * the reference implements: the question is what hashing costs relative to the
 * closed-domain index, not whether a different grouping algorithm is correct.
 */

static LLVMValueRef emit_key_pack(Generator *g, LLVMValueRef row) {
  LLVMValueRef key = const_i64(g, 0);
  size_t index;
  for (index = 0; index < g->plan->group_key_count; ++index) {
    const size_t layout_index =
        layout_index_of(g, g->plan->group_keys[index].column);
    LLVMValueRef pointer;
    LLVMValueRef byte;
    if (layout_index == (size_t)-1) {
      generator_error(g, "open-domain key column missing from the layout");
      return NULL;
    }
    pointer = LLVMBuildInBoundsGEP2(g->builder, type_i8(g),
                                    column_base(g, layout_index), &row, 1, "");
    byte = LLVMBuildLoad2(g->builder, type_i8(g), pointer, "");
    key = LLVMBuildOr(
        g->builder, key,
        LLVMBuildShl(g->builder,
                     LLVMBuildZExt(g->builder, byte, type_i64(g), ""),
                     const_i64(g, (int64_t)(8 * index)), ""),
        "");
  }
  /* Zero is the empty marker: a packed zero is remapped. */
  return LLVMBuildSelect(
      g->builder,
      LLVMBuildICmp(g->builder, LLVMIntEQ, key, const_i64(g, 0), ""),
      const_i64(g, 0xFFFFFFFFll), key, "key");
}

static void emit_loop_hash(Generator *g) {
  const uint64_t capacity = g->plan->group_capacity;
  const size_t keys_base = offsetof(aigen_kernel_io, keys);
  LLVMBasicBlockRef entry = LLVMGetInsertBlock(g->builder);
  LLVMBasicBlockRef rows =
      LLVMAppendBasicBlockInContext(g->context, g->function, "rows");
  LLVMBasicBlockRef body =
      LLVMAppendBasicBlockInContext(g->context, g->function, "row");
  LLVMBasicBlockRef key_block =
      LLVMAppendBasicBlockInContext(g->context, g->function, "row.key");
  LLVMBasicBlockRef probe =
      LLVMAppendBasicBlockInContext(g->context, g->function, "probe");
  LLVMBasicBlockRef advance =
      LLVMAppendBasicBlockInContext(g->context, g->function, "probe.next");
  LLVMBasicBlockRef found =
      LLVMAppendBasicBlockInContext(g->context, g->function, "probe.found");
  LLVMBasicBlockRef insert =
      LLVMAppendBasicBlockInContext(g->context, g->function, "probe.insert");
  LLVMBasicBlockRef accumulator =
      LLVMAppendBasicBlockInContext(g->context, g->function, "probe.acc");
  LLVMBasicBlockRef next =
      LLVMAppendBasicBlockInContext(g->context, g->function, "row.next");
  LLVMBasicBlockRef done =
      LLVMAppendBasicBlockInContext(g->context, g->function, "done");
  LLVMValueRef zero = const_i64(g, 0);
  LLVMValueRef index = NULL;
  LLVMValueRef more = NULL;
  LLVMValueRef keep = NULL;
  LLVMValueRef packed = NULL;
  LLVMValueRef key_phi = NULL;
  LLVMValueRef slot_phi = NULL;
  LLVMValueRef first_slot = NULL;

  LLVMBuildBr(g->builder, rows);
  LLVMPositionBuilderAtEnd(g->builder, rows);
  index = LLVMBuildPhi(g->builder, type_i64(g), "i");
  more = LLVMBuildICmp(g->builder, LLVMIntULT, index, g->rows, "more");
  LLVMBuildCondBr(g->builder, more, body, done);

  LLVMPositionBuilderAtEnd(g->builder, body);
  keep = emit_filter_ok(g, index);
  if (keep == NULL)
    return;
  LLVMBuildCondBr(g->builder, keep, key_block, next);

  LLVMPositionBuilderAtEnd(g->builder, key_block);
  packed = emit_key_pack(g, index);
  if (packed == NULL)
    return;
  first_slot = LLVMBuildURem(g->builder, packed,
                             const_i64(g, (int64_t)capacity), "slot");
  LLVMBuildBr(g->builder, probe);

  /* probe: while (keys[slot] != 0 && keys[slot] != key) slot = (slot+1)%cap */
  LLVMPositionBuilderAtEnd(g->builder, probe);
  key_phi = LLVMBuildPhi(g->builder, type_i64(g), "key");
  slot_phi = LLVMBuildPhi(g->builder, type_i64(g), "slot");
  {
    LLVMValueRef occupied = LLVMBuildLoad2(
        g->builder, type_i32(g),
        typed(g, array_element(g, keys_base, 4, slot_phi), type_i32(g)),
        "occupied");
    LLVMValueRef same =
        LLVMBuildICmp(g->builder, LLVMIntEQ, occupied,
                      LLVMBuildTrunc(g->builder, key_phi, type_i32(g), ""), "");
    LLVMValueRef empty =
        LLVMBuildICmp(g->builder, LLVMIntEQ, occupied, const_i32_zero(g), "");
    LLVMBuildCondBr(g->builder, LLVMBuildOr(g->builder, empty, same, ""), found,
                    advance);
  }

  LLVMPositionBuilderAtEnd(g->builder, advance);
  {
    LLVMValueRef next_slot = LLVMBuildURem(
        g->builder,
        LLVMBuildAdd(g->builder, slot_phi, const_i64(g, 1), ""),
        const_i64(g, (int64_t)capacity), "slot.next");
    LLVMBuildBr(g->builder, probe);
    LLVMAddIncoming(slot_phi, &next_slot, &advance, 1);
    LLVMAddIncoming(slot_phi, &first_slot, &key_block, 1);
    LLVMAddIncoming(key_phi, &packed, &key_block, 1);
    LLVMAddIncoming(key_phi, &key_phi, &advance, 1);
  }

  LLVMPositionBuilderAtEnd(g->builder, found);
  {
    LLVMValueRef occupied = LLVMBuildLoad2(
        g->builder, type_i32(g),
        typed(g, array_element(g, keys_base, 4, slot_phi), type_i32(g)),
        "occupied.here");
    LLVMValueRef empty =
        LLVMBuildICmp(g->builder, LLVMIntEQ, occupied, const_i32_zero(g), "");
    LLVMBuildCondBr(g->builder, empty, insert, accumulator);
  }

  LLVMPositionBuilderAtEnd(g->builder, insert);
  LLVMSetAlignment(
      LLVMBuildStore(
          g->builder, LLVMBuildTrunc(g->builder, key_phi, type_i32(g), ""),
          typed(g, array_element(g, keys_base, 4, slot_phi), type_i32(g))),
      4);
  LLVMBuildBr(g->builder, accumulator);

  LLVMPositionBuilderAtEnd(g->builder, accumulator);
  if (g->plan->strategy == AIGEN_STRATEGY_HASH_VEC4) {
    if (!emit_accumulate_vec4(g, slot_phi, index))
      return;
  } else if (!emit_accumulate_scaled(g, slot_phi, index, NULL)) {
    return;
  }
  emit_count(g, slot_phi, const_i64(g, 1));
  LLVMBuildBr(g->builder, next);

  LLVMPositionBuilderAtEnd(g->builder, next);
  {
    LLVMValueRef following =
        LLVMBuildAdd(g->builder, index, const_i64(g, 1), "i.next");
    LLVMBuildBr(g->builder, rows);
    LLVMAddIncoming(index, &zero, &entry, 1);
    LLVMAddIncoming(index, &following, &next, 1);
  }

  LLVMPositionBuilderAtEnd(g->builder, done);
}

/* ---- local partial aggregation -------------------------------------------
 *
 * The cost split says accumulation is the dominant term because every row does a
 * load/add/store against the global table. This strategy keeps a block-local
 * copy of the accumulator (capacity x 8 doubles, L1 resident), accumulates into
 * it for a whole block, and merges once per block. The table is touched
 * rows/block_size times instead of once per row.
 */

static void emit_local_merge(Generator *g, LLVMValueRef local_sums,
                             LLVMValueRef local_counts) {
  const size_t sums_base = offsetof(aigen_kernel_io, sums);
  const size_t counts_base = offsetof(aigen_kernel_io, counts);
  uint64_t group;
  for (group = 0; group < g->plan->group_capacity; ++group) {
    size_t aggregate;
    for (aggregate = 0; aggregate < g->plan->aggregate_count; ++aggregate) {
      LLVMValueRef local;
      LLVMValueRef global;
      if (g->plan->aggregates[aggregate].kind == AIGEN_AGG_COUNT)
        continue;
      /* LLVMBuildArrayAlloca hands back a pointer to the element type, so the
       * index is a single linear element offset (group * 8 + aggregate). */
      local = LLVMBuildInBoundsGEP2(
          g->builder, type_i64(g), local_sums,
          &(LLVMValueRef){const_i64(
              g, (int64_t)(group * AIGEN_MAX_AGGREGATES + aggregate))},
          1, "");
      global = typed(g,
                     array_element(g, sums_base, 8,
                                   const_i64(g,
                                             (int64_t)(group *
                                                           AIGEN_MAX_AGGREGATES +
                                                       aggregate))),
                     type_f64(g));
      {
        LLVMValueRef local_value = LLVMBuildLoad2(
            g->builder, type_f64(g), typed(g, local, type_f64(g)), "");
        LLVMValueRef global_value =
            LLVMBuildLoad2(g->builder, type_f64(g), global, "");
        LLVMSetAlignment(global_value, 8);
        LLVMSetAlignment(
            LLVMBuildStore(
                g->builder,
                LLVMBuildFAdd(g->builder, global_value, local_value, ""),
                global),
            8);
      }
    }
    {
      LLVMValueRef local = LLVMBuildInBoundsGEP2(
          g->builder, type_i64(g), local_counts, &(LLVMValueRef){const_i64(
              g, (int64_t)group)},
          1, "");
      LLVMValueRef global = typed(
          g, array_element(g, counts_base, 8, const_i64(g, (int64_t)group)),
          type_i64(g));
      LLVMValueRef local_value =
          LLVMBuildLoad2(g->builder, type_i64(g), local, "");
      LLVMValueRef global_value =
          LLVMBuildLoad2(g->builder, type_i64(g), global, "");
      LLVMSetAlignment(global_value, 8);
      LLVMSetAlignment(
          LLVMBuildStore(
              g->builder,
              LLVMBuildAdd(g->builder, global_value, local_value, ""), global),
          8);
    }
  }
}

/* Zero the local block before each block is accumulated into it. */
static void emit_local_clear(Generator *g, LLVMValueRef local_sums,
                             LLVMValueRef local_counts) {
  const uint64_t slots =
      (uint64_t)g->plan->group_capacity * AIGEN_MAX_AGGREGATES;
  uint64_t index;
  for (index = 0; index < slots; ++index) {
    LLVMValueRef pointer = typed(
        g,
        LLVMBuildInBoundsGEP2(g->builder, type_i64(g), local_sums,
                              &(LLVMValueRef){const_i64(g, (int64_t)index)}, 1,
                              ""),
        type_f64(g));
    LLVMSetAlignment(
        LLVMBuildStore(g->builder, const_f64(g, 0.0), pointer), 8);
  }
  for (index = 0; index < g->plan->group_capacity; ++index) {
    LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
        g->builder, type_i64(g), local_counts,
        &(LLVMValueRef){const_i64(g, (int64_t)index)}, 1, "");
    LLVMSetAlignment(LLVMBuildStore(g->builder, const_i64(g, 0), pointer), 8);
  }
}

/* Accumulate one row into the local block instead of the global table. */
static int emit_row_local(Generator *g, LLVMValueRef row,
                          LLVMBasicBlockRef next_block, LLVMValueRef local_sums,
                          LLVMValueRef local_counts) {
  LLVMBasicBlockRef group_block =
      LLVMAppendBasicBlockInContext(g->context, g->function, "lp.group");
  LLVMBasicBlockRef acc_block =
      LLVMAppendBasicBlockInContext(g->context, g->function, "lp.acc");
  LLVMValueRef keep = emit_filter_ok(g, row);
  LLVMValueRef group;
  LLVMValueRef valid;
  size_t index;

  if (keep == NULL)
    return 0;
  LLVMBuildCondBr(g->builder, keep, group_block, next_block);

  LLVMPositionBuilderAtEnd(g->builder, group_block);
  group = emit_group(g, row);
  if (group == NULL)
    return 0;
  valid = LLVMBuildICmp(g->builder, LLVMIntSGE, group, const_i64(g, 0), "");
  LLVMBuildCondBr(g->builder, valid, acc_block, next_block);

  LLVMPositionBuilderAtEnd(g->builder, acc_block);
  for (index = 0; index < g->plan->aggregate_count; ++index) {
    const aigen_aggregate *aggregate = &g->plan->aggregates[index];
    LLVMValueRef value;
    LLVMValueRef pointer;
    LLVMValueRef current;
    if (aggregate->kind == AIGEN_AGG_COUNT)
      continue;
    value = emit_expr(g, aggregate->value, row);
    if (value == NULL)
      return 0;
    {
      LLVMValueRef linear =
          LLVMBuildAdd(g->builder,
                       LLVMBuildMul(g->builder, group,
                                    const_i64(g, AIGEN_MAX_AGGREGATES), ""),
                       const_i64(g, (int64_t)index), "");
      pointer = typed(g,
                      LLVMBuildInBoundsGEP2(g->builder, type_i64(g), local_sums,
                                            &linear, 1, ""),
                      type_f64(g));
    }
    current = LLVMBuildLoad2(g->builder, type_f64(g), pointer, "");
    LLVMSetAlignment(current, 8);
    LLVMSetAlignment(
        LLVMBuildStore(g->builder,
                       LLVMBuildFAdd(g->builder, current, value, ""), pointer),
        8);
  }
  {
    LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
        g->builder, type_i64(g), local_counts, &group, 1, "");
    LLVMValueRef current = LLVMBuildLoad2(g->builder, type_i64(g), pointer, "");
    LLVMSetAlignment(current, 8);
    LLVMSetAlignment(
        LLVMBuildStore(g->builder,
                       LLVMBuildAdd(g->builder, current, const_i64(g, 1), ""),
                       pointer),
        8);
  }
  LLVMBuildBr(g->builder, next_block);
  return 1;
}

/* Block loop: clear, accumulate a block locally, merge once. */
static int emit_loop_local_partial(Generator *g) {
  const size_t block_size_offset = offsetof(aigen_kernel_io, block_size);
  const size_t block_count_offset = offsetof(aigen_kernel_io, block_count);
  LLVMBasicBlockRef entry = LLVMGetInsertBlock(g->builder);
  LLVMBasicBlockRef blocks =
      LLVMAppendBasicBlockInContext(g->context, g->function, "blocks");
  LLVMBasicBlockRef block_body =
      LLVMAppendBasicBlockInContext(g->context, g->function, "block.body");
  LLVMBasicBlockRef rows =
      LLVMAppendBasicBlockInContext(g->context, g->function, "rows");
  LLVMBasicBlockRef row_body =
      LLVMAppendBasicBlockInContext(g->context, g->function, "row");
  LLVMBasicBlockRef row_next =
      LLVMAppendBasicBlockInContext(g->context, g->function, "row.next");
  LLVMBasicBlockRef merge =
      LLVMAppendBasicBlockInContext(g->context, g->function, "block.merge");
  LLVMBasicBlockRef next =
      LLVMAppendBasicBlockInContext(g->context, g->function, "block.next");
  LLVMBasicBlockRef done =
      LLVMAppendBasicBlockInContext(g->context, g->function, "done");
  LLVMValueRef local_sums =
      LLVMBuildArrayAlloca(g->builder, type_i64(g),
                           const_i64(g, (int64_t)g->plan->group_capacity *
                                             AIGEN_MAX_AGGREGATES),
                           "local.sums");
  LLVMValueRef local_counts =
      LLVMBuildArrayAlloca(g->builder, type_i64(g),
                           const_i64(g, (int64_t)g->plan->group_capacity),
                           "local.counts");
  LLVMValueRef zero = const_i64(g, 0);
  LLVMValueRef block_size;
  LLVMValueRef block_count;
  LLVMValueRef block;
  LLVMValueRef more;
  LLVMValueRef first_row;
  LLVMValueRef last_row;
  LLVMValueRef row;
  LLVMValueRef row_more;

  block_size = LLVMBuildLoad2(
      g->builder, type_i64(g),
      typed(g, field_ptr(g, block_size_offset), type_i64(g)), "block.size");
  block_count = LLVMBuildLoad2(
      g->builder, type_i64(g),
      typed(g, field_ptr(g, block_count_offset), type_i64(g)), "block.count");

  LLVMBuildBr(g->builder, blocks);
  LLVMPositionBuilderAtEnd(g->builder, blocks);
  block = LLVMBuildPhi(g->builder, type_i64(g), "b");
  more = LLVMBuildICmp(g->builder, LLVMIntULT, block, block_count, "");
  LLVMBuildCondBr(g->builder, more, block_body, done);

  LLVMPositionBuilderAtEnd(g->builder, block_body);
  emit_local_clear(g, local_sums, local_counts);
  first_row = LLVMBuildMul(g->builder, block, block_size, "first.row");
  last_row = LLVMBuildAdd(g->builder, first_row, block_size, "last.row");
  last_row = LLVMBuildSelect(
      g->builder,
      LLVMBuildICmp(g->builder, LLVMIntULT, last_row, g->rows, ""), last_row,
      g->rows, "last.clamped");
  LLVMBuildBr(g->builder, rows);

  LLVMPositionBuilderAtEnd(g->builder, rows);
  row = LLVMBuildPhi(g->builder, type_i64(g), "i");
  row_more = LLVMBuildICmp(g->builder, LLVMIntULT, row, last_row, "");
  LLVMBuildCondBr(g->builder, row_more, row_body, merge);

  LLVMPositionBuilderAtEnd(g->builder, row_body);
  if (!emit_row_local(g, row, row_next, local_sums, local_counts))
    return 0;

  LLVMPositionBuilderAtEnd(g->builder, row_next);
  {
    LLVMValueRef following = LLVMBuildAdd(g->builder, row, const_i64(g, 1), "");
    LLVMBuildBr(g->builder, rows);
    LLVMAddIncoming(row, &first_row, &block_body, 1);
    LLVMAddIncoming(row, &following, &row_next, 1);
  }

  LLVMPositionBuilderAtEnd(g->builder, merge);
  emit_local_merge(g, local_sums, local_counts);
  LLVMBuildBr(g->builder, next);

  LLVMPositionBuilderAtEnd(g->builder, next);
  {
    LLVMValueRef following =
        LLVMBuildAdd(g->builder, block, const_i64(g, 1), "b.next");
    LLVMBuildBr(g->builder, blocks);
    LLVMAddIncoming(block, &zero, &entry, 1);
    LLVMAddIncoming(block, &following, &next, 1);
  }

  LLVMPositionBuilderAtEnd(g->builder, done);
  return 1;
}

/* ---- block pruning -------------------------------------------------------
 *
 * A columnar engine ships per-block bounds with its data; the harness builds the
 * same manifest at load time. The generator emits a block loop in front of the
 * row loop: a block whose bounds cannot satisfy a predicate is skipped without
 * touching any of its rows. The row-level predicate is still evaluated inside a
 * surviving block -- pruning is an optimisation, never a correctness shortcut.
 */

/* "This block may contain a matching row for predicate i." Null metadata means
 * unknown, which must mean "may match". */
static LLVMValueRef emit_block_may_match(Generator *g, size_t predicate_index,
                                         LLVMValueRef block) {
  const aigen_predicate *predicate = &g->plan->predicates[predicate_index];
  const aigen_column *column = g->layout->columns[predicate_index];
  const size_t mins_offset = offsetof(aigen_kernel_io, block_mins);
  const size_t maxs_offset = offsetof(aigen_kernel_io, block_maxs);
  LLVMValueRef mins_slot =
      field_ptr(g, mins_offset + predicate_index * sizeof(void *));
  LLVMValueRef maxs_slot =
      field_ptr(g, maxs_offset + predicate_index * sizeof(void *));
  LLVMValueRef mins = LLVMBuildLoad2(
      g->builder, LLVMPointerType(type_i8(g), 0), mins_slot, "mins");
  LLVMValueRef maxs = LLVMBuildLoad2(
      g->builder, LLVMPointerType(type_i8(g), 0), maxs_slot, "maxs");
  LLVMValueRef result;

  if (column->type == AIGEN_TYPE_F64) {
    LLVMValueRef min_pointer = LLVMBuildInBoundsGEP2(
        g->builder, type_f64(g),
        LLVMBuildBitCast(g->builder, mins, LLVMPointerType(type_f64(g), 0), ""),
        &block, 1, "");
    LLVMValueRef max_pointer = LLVMBuildInBoundsGEP2(
        g->builder, type_f64(g),
        LLVMBuildBitCast(g->builder, maxs, LLVMPointerType(type_f64(g), 0), ""),
        &block, 1, "");
    LLVMValueRef low = LLVMBuildLoad2(g->builder, type_f64(g), min_pointer, "");
    LLVMValueRef high = LLVMBuildLoad2(g->builder, type_f64(g), max_pointer, "");
    LLVMValueRef bound = const_f64(g, predicate->value_f64);
    switch (predicate->op) {
    case AIGEN_CMP_LE:
      result = LLVMBuildFCmp(g->builder, LLVMRealOLE, low, bound, "");
      break;
    case AIGEN_CMP_LT:
      result = LLVMBuildFCmp(g->builder, LLVMRealOLT, low, bound, "");
      break;
    case AIGEN_CMP_GE:
      result = LLVMBuildFCmp(g->builder, LLVMRealOGE, high, bound, "");
      break;
    case AIGEN_CMP_GT:
      result = LLVMBuildFCmp(g->builder, LLVMRealOGT, high, bound, "");
      break;
    default:
      result = LLVMBuildAnd(
          g->builder, LLVMBuildFCmp(g->builder, LLVMRealOLE, low, bound, ""),
          LLVMBuildFCmp(g->builder, LLVMRealOGE, high, bound, ""), "");
      break;
    }
  } else {
    LLVMValueRef min_pointer = LLVMBuildInBoundsGEP2(
        g->builder, type_i32(g),
        LLVMBuildBitCast(g->builder, mins, LLVMPointerType(type_i32(g), 0), ""),
        &block, 1, "");
    LLVMValueRef max_pointer = LLVMBuildInBoundsGEP2(
        g->builder, type_i32(g),
        LLVMBuildBitCast(g->builder, maxs, LLVMPointerType(type_i32(g), 0), ""),
        &block, 1, "");
    LLVMValueRef low = LLVMBuildLoad2(g->builder, type_i32(g), min_pointer, "");
    LLVMValueRef high = LLVMBuildLoad2(g->builder, type_i32(g), max_pointer, "");
    LLVMValueRef low64 = LLVMBuildSExt(g->builder, low, type_i64(g), "");
    LLVMValueRef high64 = LLVMBuildSExt(g->builder, high, type_i64(g), "");
    LLVMValueRef bound = const_i64(g, predicate->value_int);
    switch (predicate->op) {
    case AIGEN_CMP_LE:
      result = LLVMBuildICmp(g->builder, LLVMIntSLE, low64, bound, "");
      break;
    case AIGEN_CMP_LT:
      result = LLVMBuildICmp(g->builder, LLVMIntSLT, low64, bound, "");
      break;
    case AIGEN_CMP_GE:
      result = LLVMBuildICmp(g->builder, LLVMIntSGE, high64, bound, "");
      break;
    case AIGEN_CMP_GT:
      result = LLVMBuildICmp(g->builder, LLVMIntSGT, high64, bound, "");
      break;
    default:
      result = LLVMBuildAnd(
          g->builder, LLVMBuildICmp(g->builder, LLVMIntSLE, low64, bound, ""),
          LLVMBuildICmp(g->builder, LLVMIntSGE, high64, bound, ""), "");
      break;
    }
  }
  {
    LLVMValueRef unknown = LLVMBuildICmp(
        g->builder, LLVMIntEQ, mins,
        LLVMConstPointerNull(LLVMPointerType(type_i8(g), 0)), "no.bounds");
    return LLVMBuildSelect(g->builder, unknown,
                           LLVMConstInt(LLVMInt1TypeInContext(g->context), 1, 0),
                           result, "may.match");
  }
}

/* Block-pruned loop: outer block loop with a bounds test, inner row loop that is
 * the ordinary branchy body. */
static int emit_loop_pruned(Generator *g) {
  const size_t block_size_offset = offsetof(aigen_kernel_io, block_size);
  const size_t block_count_offset = offsetof(aigen_kernel_io, block_count);
  LLVMBasicBlockRef entry = LLVMGetInsertBlock(g->builder);
  LLVMBasicBlockRef blocks =
      LLVMAppendBasicBlockInContext(g->context, g->function, "blocks");
  LLVMBasicBlockRef check =
      LLVMAppendBasicBlockInContext(g->context, g->function, "block.check");
  LLVMBasicBlockRef block_body =
      LLVMAppendBasicBlockInContext(g->context, g->function, "block.body");
  LLVMBasicBlockRef rows =
      LLVMAppendBasicBlockInContext(g->context, g->function, "rows");
  LLVMBasicBlockRef row_body =
      LLVMAppendBasicBlockInContext(g->context, g->function, "row");
  LLVMBasicBlockRef row_next =
      LLVMAppendBasicBlockInContext(g->context, g->function, "row.next");
  LLVMBasicBlockRef next =
      LLVMAppendBasicBlockInContext(g->context, g->function, "block.next");
  LLVMBasicBlockRef done =
      LLVMAppendBasicBlockInContext(g->context, g->function, "done");
  LLVMValueRef zero = const_i64(g, 0);
  LLVMValueRef block_size;
  LLVMValueRef block_count;
  LLVMValueRef block;
  LLVMValueRef more;
  LLVMValueRef may_match;
  LLVMValueRef first_row;
  LLVMValueRef last_row;
  LLVMValueRef row;
  LLVMValueRef row_more;
  size_t index;

  block_size = LLVMBuildLoad2(
      g->builder, type_i64(g),
      typed(g, field_ptr(g, block_size_offset), type_i64(g)), "block.size");
  block_count = LLVMBuildLoad2(
      g->builder, type_i64(g),
      typed(g, field_ptr(g, block_count_offset), type_i64(g)), "block.count");

  LLVMBuildBr(g->builder, blocks);
  LLVMPositionBuilderAtEnd(g->builder, blocks);
  block = LLVMBuildPhi(g->builder, type_i64(g), "b");
  more = LLVMBuildICmp(g->builder, LLVMIntULT, block, block_count, "");
  LLVMBuildCondBr(g->builder, more, check, done);

  LLVMPositionBuilderAtEnd(g->builder, check);
  may_match = NULL;
  for (index = 0; index < g->layout->predicate_count; ++index) {
    LLVMValueRef term = emit_block_may_match(g, index, block);
    if (term == NULL)
      return 0;
    may_match = may_match == NULL ? term
                                  : LLVMBuildAnd(g->builder, may_match, term, "");
  }
  LLVMBuildCondBr(g->builder, may_match, block_body, next);

  LLVMPositionBuilderAtEnd(g->builder, block_body);
  first_row = LLVMBuildMul(g->builder, block, block_size, "first.row");
  last_row = LLVMBuildAdd(g->builder, first_row, block_size, "last.row");
  last_row = LLVMBuildSelect(
      g->builder,
      LLVMBuildICmp(g->builder, LLVMIntULT, last_row, g->rows, ""), last_row,
      g->rows, "last.clamped");
  LLVMBuildBr(g->builder, rows);

  LLVMPositionBuilderAtEnd(g->builder, rows);
  row = LLVMBuildPhi(g->builder, type_i64(g), "i");
  row_more = LLVMBuildICmp(g->builder, LLVMIntULT, row, last_row, "");
  LLVMBuildCondBr(g->builder, row_more, row_body, next);

  LLVMPositionBuilderAtEnd(g->builder, row_body);
  if (!emit_row_branchy(g, row, row_next))
    return 0;

  LLVMPositionBuilderAtEnd(g->builder, row_next);
  {
    LLVMValueRef following = LLVMBuildAdd(g->builder, row, const_i64(g, 1), "");
    LLVMBuildBr(g->builder, rows);
    LLVMAddIncoming(row, &first_row, &block_body, 1);
    LLVMAddIncoming(row, &following, &row_next, 1);
  }

  LLVMPositionBuilderAtEnd(g->builder, next);
  {
    LLVMValueRef following =
        LLVMBuildAdd(g->builder, block, const_i64(g, 1), "b.next");
    LLVMBuildBr(g->builder, blocks);
    LLVMAddIncoming(block, &zero, &entry, 1);
    LLVMAddIncoming(block, &following, &next, 1);
  }

  LLVMPositionBuilderAtEnd(g->builder, done);
  return 1;
}

/* A row loop. `step` rows are emitted per iteration; `start` is the first index
 * (0 for the main loop, the main loop's exit index for a tail). Returns the exit
 * block and the index value there, so a tail loop can continue from it without
 * re-deriving the bound. */
typedef struct {
  LLVMBasicBlockRef block;
  LLVMValueRef index;
} LoopExit;

static LoopExit emit_loop(Generator *g, int step, int branchless,
                          LLVMValueRef start, LLVMBasicBlockRef entry,
                          const char *name) {
  LLVMBasicBlockRef loop =
      LLVMAppendBasicBlockInContext(g->context, g->function, name);
  LLVMBasicBlockRef after =
      LLVMAppendBasicBlockInContext(g->context, g->function, "after");
  LLVMBasicBlockRef latch =
      LLVMAppendBasicBlockInContext(g->context, g->function, "latch");
  /* The masked strategy consumes all `step` rows in one body, so it gets a
   * single block; leaving the other lane blocks empty would fail verification
   * with "basic block does not have terminator". */
  const int merged = g->plan->strategy == AIGEN_STRATEGY_MASKED_SIMD && step > 1;
  const int body_count = merged ? 1 : step;
  LLVMBasicBlockRef bodies[4];
  LoopExit exit_result;
  LLVMValueRef index;
  LLVMValueRef more;
  LLVMValueRef index_next;
  int lane;

  for (lane = 0; lane < body_count; ++lane)
    bodies[lane] = LLVMAppendBasicBlockInContext(g->context, g->function, "row");

  LLVMPositionBuilderAtEnd(g->builder, entry);
  LLVMBuildBr(g->builder, loop);

  LLVMPositionBuilderAtEnd(g->builder, loop);
  index = LLVMBuildPhi(g->builder, type_i64(g), "i");
  if (step == 1) {
    more = LLVMBuildICmp(g->builder, LLVMIntULT, index, g->rows, "more");
  } else {
    /* i + step <= rows, written as i <= rows - step. The caller only selects a
     * multi-row step when rows >= step. */
    LLVMValueRef bound =
        LLVMBuildSub(g->builder, g->rows, const_i64(g, step), "bound");
    more = LLVMBuildICmp(g->builder, LLVMIntULE, index, bound, "more");
  }
  LLVMBuildCondBr(g->builder, more, bodies[0], after);

  for (lane = 0; lane < body_count; ++lane) {
    LLVMBasicBlockRef next =
        lane + 1 < body_count ? bodies[lane + 1] : latch;
    LLVMValueRef row;
    LLVMPositionBuilderAtEnd(g->builder, bodies[lane]);
    row = lane == 0 ? index
                    : LLVMBuildAdd(g->builder, index, const_i64(g, lane), "");
    if (merged) {
      if (!emit_rows_masked(g, index, latch))
        goto failed;
      continue;
    }
    if (branchless) {
      if (!emit_row_branchless(g, row, next))
        goto failed;
    } else {
      if (!emit_row_branchy(g, row, next))
        goto failed;
    }
  }

  LLVMPositionBuilderAtEnd(g->builder, latch);
  index_next = LLVMBuildAdd(g->builder, index, const_i64(g, step), "i.next");
  LLVMBuildBr(g->builder, loop);
  LLVMAddIncoming(index, &start, &entry, 1);
  LLVMAddIncoming(index, &index_next, &latch, 1);

  LLVMPositionBuilderAtEnd(g->builder, after);
  exit_result.block = after;
  exit_result.index = index;
  return exit_result;

failed:
  exit_result.block = NULL;
  exit_result.index = NULL;
  return exit_result;
}

/* seen[group] = count != 0, and the observed group count is summed into
 * io->group_count. Straight-line body: no branch on group data. */
/* Merge the two accumulator blocks into the first one: sums[g][a] +=
 * sums[g + capacity][a], counts[g] += counts[g + capacity]. Runs before the scan
 * so the rest of the finalize logic never learns about the split. */
static void emit_merge_blocks(Generator *g) {
  const size_t sums_base = offsetof(aigen_kernel_io, sums);
  const size_t counts_base = offsetof(aigen_kernel_io, counts);
  uint64_t group;
  for (group = 0; group < g->plan->group_capacity; ++group) {
    size_t aggregate;
    for (aggregate = 0; aggregate < g->plan->aggregate_count; ++aggregate) {
      LLVMValueRef first;
      LLVMValueRef second;
      LLVMValueRef pointer;
      LLVMValueRef value;
      if (g->plan->aggregates[aggregate].kind == AIGEN_AGG_COUNT)
        continue;
      first = LLVMBuildAdd(
          g->builder,
          LLVMBuildMul(g->builder, const_i64(g, (int64_t)group),
                       const_i64(g, AIGEN_MAX_AGGREGATES), ""),
          const_i64(g, (int64_t)aggregate), "");
      second = LLVMBuildAdd(
          g->builder, first,
          const_i64(g, (int64_t)g->plan->group_capacity * AIGEN_MAX_AGGREGATES),
          "");
      pointer = typed(g, array_element(g, sums_base, 8, first), type_f64(g));
      value = LLVMBuildLoad2(g->builder, type_f64(g), pointer, "");
      LLVMSetAlignment(value, 8);
      {
        LLVMValueRef other_pointer =
            typed(g, array_element(g, sums_base, 8, second), type_f64(g));
        LLVMValueRef other = LLVMBuildLoad2(g->builder, type_f64(g),
                                            other_pointer, "");
        LLVMSetAlignment(other, 8);
        LLVMSetAlignment(
            LLVMBuildStore(g->builder,
                           LLVMBuildFAdd(g->builder, value, other, ""), pointer),
            8);
      }
    }
    {
      LLVMValueRef pointer = typed(
          g, array_element(g, counts_base, 8, const_i64(g, (int64_t)group)),
          type_i64(g));
      LLVMValueRef other_pointer = typed(
          g,
          array_element(
              g, counts_base, 8,
              const_i64(g, (int64_t)(group + g->plan->group_capacity))),
          type_i64(g));
      LLVMValueRef value = LLVMBuildLoad2(g->builder, type_i64(g), pointer, "");
      LLVMValueRef other =
          LLVMBuildLoad2(g->builder, type_i64(g), other_pointer, "");
      LLVMSetAlignment(value, 8);
      LLVMSetAlignment(other, 8);
      LLVMSetAlignment(
          LLVMBuildStore(g->builder,
                         LLVMBuildAdd(g->builder, value, other, ""), pointer),
          8);
    }
  }
}

static void emit_finalize(Generator *g) {
  const size_t counts_base = offsetof(aigen_kernel_io, counts);
  const size_t seen_base = offsetof(aigen_kernel_io, seen);
  LLVMBasicBlockRef entry = LLVMGetInsertBlock(g->builder);
  LLVMBasicBlockRef loop =
      LLVMAppendBasicBlockInContext(g->context, g->function, "scan");
  LLVMBasicBlockRef body =
      LLVMAppendBasicBlockInContext(g->context, g->function, "scan.body");
  LLVMBasicBlockRef finish =
      LLVMAppendBasicBlockInContext(g->context, g->function, "finish");
  LLVMValueRef index;
  LLVMValueRef observed;
  LLVMValueRef more;
  LLVMValueRef count;
  LLVMValueRef nonzero;
  LLVMValueRef following;
  LLVMValueRef seen_value;
  LLVMValueRef observed_next;
  LLVMValueRef zero = const_i64(g, 0);

  /* The pipelined strategy writes into two accumulator blocks; merging them
   * first keeps the scan and the result layout identical to every other
   * strategy. */
  if (g->plan->strategy == AIGEN_STRATEGY_PIPELINED)
    emit_merge_blocks(g);

  LLVMBuildBr(g->builder, loop);

  LLVMPositionBuilderAtEnd(g->builder, loop);
  index = LLVMBuildPhi(g->builder, type_i64(g), "g");
  observed = LLVMBuildPhi(g->builder, type_i64(g), "observed");
  more = LLVMBuildICmp(g->builder, LLVMIntULT, index,
                       const_i64(g, (int64_t)g->plan->group_capacity), "");
  LLVMBuildCondBr(g->builder, more, body, finish);

  LLVMPositionBuilderAtEnd(g->builder, body);
  count = LLVMBuildLoad2(
      g->builder, type_i64(g),
      typed(g, array_element(g, counts_base, 8, index), type_i64(g)), "count");
  LLVMSetAlignment(count, 8);
  nonzero = LLVMBuildICmp(g->builder, LLVMIntNE, count, zero, "seen");
  seen_value = LLVMBuildZExt(g->builder, nonzero, type_i8(g), "");
  LLVMSetAlignment(
      LLVMBuildStore(g->builder, seen_value,
                     array_element(g, seen_base, 1, index)),
      1);
  following = LLVMBuildAdd(g->builder, index, const_i64(g, 1), "g.next");
  observed_next = LLVMBuildAdd(
      g->builder, observed, LLVMBuildZExt(g->builder, nonzero, type_i64(g), ""),
      "observed.next");
  LLVMBuildBr(g->builder, loop);

  LLVMAddIncoming(index, &zero, &entry, 1);
  LLVMAddIncoming(index, &following, &body, 1);
  LLVMAddIncoming(observed, &zero, &entry, 1);
  LLVMAddIncoming(observed, &observed_next, &body, 1);

  LLVMPositionBuilderAtEnd(g->builder, finish);
  LLVMSetAlignment(
      LLVMBuildStore(
          g->builder, LLVMBuildTrunc(g->builder, observed, type_i32(g), ""),
          typed(g, field_ptr(g, offsetof(aigen_kernel_io, group_count)),
                type_i32(g))),
      4);
  LLVMBuildRetVoid(g->builder);
}

/* Build the module. Returns NULL and sets `*error` on a static message. */
LLVMModuleRef aigen_codegen_build(const aigen_plan *plan,
                                  const aigen_column_layout *layout,
                                  LLVMContextRef context, const char **error) {
  Generator g;
  LLVMTypeRef io_type;
  LLVMTypeRef io_pointer;
  LLVMTypeRef function_type;
  LLVMBasicBlockRef entry;
  const int step = plan != NULL && (plan->strategy == AIGEN_STRATEGY_UNROLL4 ||
                                    plan->strategy == AIGEN_STRATEGY_MASKED_SIMD)
                       ? 4
                       : 1;
  /* Only the strategies that actually discard rows need the select-based
   * accumulation; scalar and pipelined keep the branchy predicate and differ
   * in which accumulator block a row lands in. */
  const int branchless =
      plan != NULL && (plan->strategy == AIGEN_STRATEGY_BRANCHLESS ||
                       plan->strategy == AIGEN_STRATEGY_UNROLL4);

  if (plan == NULL || layout == NULL || context == NULL) {
    if (error != NULL)
      *error = "plan, layout and context are required";
    return NULL;
  }
  memset(&g, 0, sizeof g);
  g.context = context;
  g.plan = plan;
  g.layout = layout;
  g.module = LLVMModuleCreateWithNameInContext("aigen-kernel", context);
  g.builder = LLVMCreateBuilderInContext(context);

  /* The io struct is a byte blob for codegen purposes: every access goes
   * through offsetof(aigen_kernel_io, ...), so the IR never encodes a second
   * copy of the layout. */
  io_type = LLVMArrayType(type_i8(&g), sizeof(aigen_kernel_io));
  io_pointer = LLVMPointerType(io_type, 0);
  function_type = LLVMFunctionType(LLVMVoidTypeInContext(context), &io_pointer,
                                   1, 0);
  g.function = LLVMAddFunction(g.module, "aigen_kernel", function_type);
  LLVMSetLinkage(g.function, LLVMExternalLinkage);

  entry = LLVMAppendBasicBlockInContext(context, g.function, "entry");
  LLVMPositionBuilderAtEnd(g.builder, entry);
  /* Every field access is a byte offset, so the io pointer is cast once. */
  g.io = LLVMBuildBitCast(
      g.builder, LLVMGetParam(g.function, 0),
      LLVMPointerType(type_i8(&g), 0), "io");
  g.rows = LLVMBuildLoad2(
      g.builder, type_i64(&g),
      typed(&g, field_ptr(&g, offsetof(aigen_kernel_io, rows)), type_i64(&g)),
      "rows");
  LLVMSetAlignment(g.rows, 8);

  if (plan->strategy == AIGEN_STRATEGY_LOCAL_PARTIAL) {
    if (!emit_loop_local_partial(&g)) {
      LLVMDisposeBuilder(g.builder);
      LLVMDisposeModule(g.module);
      if (error != NULL)
        *error = g.error != NULL ? g.error : "local-partial loop failed";
      return NULL;
    }
    emit_finalize(&g);
  } else if (plan->block_skip && plan->strategy != AIGEN_STRATEGY_HASH_GROUP &&
      plan->strategy != AIGEN_STRATEGY_HASH_VEC4 &&
      plan->strategy != AIGEN_STRATEGY_PREFILTER &&
      plan->strategy != AIGEN_STRATEGY_MASKED_SIMD) {
    if (!emit_loop_pruned(&g)) {
      LLVMDisposeBuilder(g.builder);
      LLVMDisposeModule(g.module);
      if (error != NULL)
        *error = g.error != NULL ? g.error : "block-pruned loop emission failed";
      return NULL;
    }
    emit_finalize(&g);
  } else if (plan->strategy == AIGEN_STRATEGY_HASH_GROUP ||
      plan->strategy == AIGEN_STRATEGY_HASH_VEC4) {
    emit_loop_hash(&g);
    if (g.error != NULL) {
      LLVMDisposeBuilder(g.builder);
      LLVMDisposeModule(g.module);
      if (error != NULL)
        *error = g.error;
      return NULL;
    }
    emit_finalize(&g);
  } else if (plan->strategy == AIGEN_STRATEGY_PREFILTER) {
    emit_loop_prefilter(&g);
    if (g.error != NULL) {
      LLVMDisposeBuilder(g.builder);
      LLVMDisposeModule(g.module);
      if (error != NULL)
        *error = g.error;
      return NULL;
    }
    emit_finalize(&g);
  } else {
    LLVMValueRef zero = const_i64(&g, 0);
    LoopExit loop_exit =
        emit_loop(&g, step, branchless, zero, entry, step == 4 ? "main" : "rows");
    if (loop_exit.block == NULL) {
      LLVMDisposeBuilder(g.builder);
      LLVMDisposeModule(g.module);
      if (error != NULL)
        *error = g.error != NULL ? g.error : "row loop emission failed";
      return NULL;
    }
    if (step > 1) {
      /* Rows left over after the last full group of `step` are handled by a
       * one-row loop starting at the exit index, so the dataset tail is never
       * read past the end. */
      LoopExit tail_exit = emit_loop(&g, 1, branchless, loop_exit.index,
                                     loop_exit.block, "tail");
      if (tail_exit.block == NULL) {
        LLVMDisposeBuilder(g.builder);
        LLVMDisposeModule(g.module);
        if (error != NULL)
          *error = g.error != NULL ? g.error : "tail emission failed";
        return NULL;
      }
    }
    emit_finalize(&g);
  }

  LLVMDisposeBuilder(g.builder);
  if (error != NULL)
    *error = NULL;
  return g.module;
}
