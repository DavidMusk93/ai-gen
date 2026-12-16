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
  LLVMValueRef filter_max;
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

/* keep = filter_column(row) <= filter_max */
static LLVMValueRef emit_filter_ok(Generator *g, LLVMValueRef row) {
  const size_t filter_index = g->layout->filter_index;
  const int64_t element = (int64_t)g->layout->columns[filter_index]
                              ->element_size;
  LLVMValueRef offset = LLVMBuildMul(g->builder, row, const_i64(g, element), "");
  LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
      g->builder, type_i8(g), column_base(g, filter_index), &offset, 1, "");
  LLVMValueRef value;

  if (g->layout->columns[filter_index]->type == AIGEN_TYPE_I32) {
    LLVMValueRef raw =
        LLVMBuildLoad2(g->builder, type_i32(g), typed(g, pointer, type_i32(g)),
                       "filter");
    LLVMSetAlignment(raw, 4);
    value = LLVMBuildSExt(g->builder, raw, type_i64(g), "");
  } else {
    LLVMValueRef raw =
        LLVMBuildLoad2(g->builder, type_i8(g), pointer, "filter");
    value = LLVMBuildSExt(g->builder, raw, type_i64(g), "");
  }
  return LLVMBuildICmp(
      g->builder, LLVMIntSLE, value,
      LLVMBuildSExt(g->builder, g->filter_max, type_i64(g), ""), "keep");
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
  slot = LLVMBuildSelect(g->builder, ok, group, const_i64(g, discarded), "slot");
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
  if (!emit_accumulate_scaled(g, group, row, NULL))
    return 0;
  emit_count(g, group, const_i64(g, 1));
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
  const int branchless =
      plan != NULL && plan->strategy != AIGEN_STRATEGY_SCALAR;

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
  g.filter_max = LLVMBuildLoad2(
      g.builder, type_i32(&g),
      typed(&g, field_ptr(&g, offsetof(aigen_kernel_io, filter_max)),
            type_i32(&g)),
      "filter.max");
  LLVMSetAlignment(g.filter_max, 4);

  {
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
