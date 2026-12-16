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

/* sums[group][aggregate] += value for every non-count aggregate. */
static int emit_accumulate(Generator *g, LLVMValueRef group,
                           LLVMValueRef row) {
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
    linear = LLVMBuildMul(g->builder, group, const_i64(g, AIGEN_MAX_AGGREGATES),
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

/* Build the module. Returns NULL and sets `error` on failure. */
LLVMModuleRef aigen_codegen_build(const aigen_plan *plan,
                                  const aigen_column_layout *layout,
                                  LLVMContextRef context, const char **error) {
  Generator g;
  LLVMTypeRef io_type;
  LLVMTypeRef io_pointer;
  LLVMTypeRef function_type;
  LLVMBasicBlockRef entry;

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
      "");
  LLVMSetAlignment(g.rows, 8);
  g.filter_max = LLVMBuildLoad2(
      g.builder, type_i32(&g),
      typed(&g, field_ptr(&g, offsetof(aigen_kernel_io, filter_max)),
            type_i32(&g)),
      "");
  LLVMSetAlignment(g.filter_max, 4);

  {
    LLVMBasicBlockRef loop =
        LLVMAppendBasicBlockInContext(context, g.function, "rows");
    LLVMBasicBlockRef body =
        LLVMAppendBasicBlockInContext(context, g.function, "row");
    LLVMBasicBlockRef group_block =
        LLVMAppendBasicBlockInContext(context, g.function, "row.group");
    LLVMBasicBlockRef acc_block =
        LLVMAppendBasicBlockInContext(context, g.function, "row.accumulate");
    LLVMBasicBlockRef next =
        LLVMAppendBasicBlockInContext(context, g.function, "row.next");
    LLVMBasicBlockRef done =
        LLVMAppendBasicBlockInContext(context, g.function, "done");
    LLVMValueRef index;
    LLVMValueRef more;
    LLVMValueRef filter_base;
    LLVMValueRef filter_pointer;
    LLVMValueRef filter_value;
    LLVMValueRef keep;
    LLVMValueRef group;
    LLVMValueRef valid;

    LLVMBuildBr(g.builder, loop);

    LLVMPositionBuilderAtEnd(g.builder, loop);
    index = LLVMBuildPhi(g.builder, type_i64(&g), "i");
    more = LLVMBuildICmp(g.builder, LLVMIntULT, index, g.rows, "more");
    LLVMBuildCondBr(g.builder, more, body, done);

    LLVMPositionBuilderAtEnd(g.builder, body);
    filter_base = column_base(&g, layout->filter_index);
    /* Byte offset, not element index: the column is typed, so an i32 filter
     * needs row * 4. An element-index GEP here reads overlapping windows and
     * silently passes the wrong rows -- this gate caught exactly that. */
    {
      const int64_t element = (int64_t)layout->columns[layout->filter_index]
                                  ->element_size;
      LLVMValueRef offset = LLVMBuildMul(g.builder, index,
                                         const_i64(&g, element), "f.byte");
      filter_pointer = LLVMBuildInBoundsGEP2(g.builder, type_i8(&g),
                                             filter_base, &offset, 1, "");
    }
    if (layout->columns[layout->filter_index]->type == AIGEN_TYPE_I32) {
      LLVMValueRef raw = LLVMBuildLoad2(
          g.builder, type_i32(&g), typed(&g, filter_pointer, type_i32(&g)),
          "filter");
      LLVMSetAlignment(raw, 4);
      filter_value = LLVMBuildSExt(g.builder, raw, type_i64(&g), "");
    } else {
      LLVMValueRef raw =
          LLVMBuildLoad2(g.builder, type_i8(&g), filter_pointer, "");
      filter_value = LLVMBuildSExt(g.builder, raw, type_i64(&g), "");
    }
    keep = LLVMBuildICmp(
        g.builder, LLVMIntSLE, filter_value,
        LLVMBuildSExt(g.builder, g.filter_max, type_i64(&g), ""), "keep");
    LLVMBuildCondBr(g.builder, keep, group_block, next);

    LLVMPositionBuilderAtEnd(g.builder, group_block);
    group = emit_group(&g, index);
    if (group == NULL) {
      LLVMDisposeBuilder(g.builder);
      LLVMDisposeModule(g.module);
      if (error != NULL)
        *error = g.error != NULL ? g.error : "group index emission failed";
      return NULL;
    }
    valid = LLVMBuildICmp(g.builder, LLVMIntSGE, group, const_i64(&g, 0), "");
    LLVMBuildCondBr(g.builder, valid, acc_block, next);

    LLVMPositionBuilderAtEnd(g.builder, acc_block);
    if (!emit_accumulate(&g, group, index)) {
      LLVMDisposeBuilder(g.builder);
      LLVMDisposeModule(g.module);
      if (error != NULL)
        *error = g.error != NULL ? g.error : "accumulation emission failed";
      return NULL;
    }
    /* counts[group] += 1 */
    {
      LLVMValueRef pointer =
          typed(&g, array_element(&g, offsetof(aigen_kernel_io, counts), 8, group),
                type_i64(&g));
      LLVMValueRef current =
          LLVMBuildLoad2(g.builder, type_i64(&g), pointer, "");
      LLVMSetAlignment(current, 8);
      LLVMSetAlignment(
          LLVMBuildStore(
              g.builder,
              LLVMBuildAdd(g.builder, current, const_i64(&g, 1), ""), pointer),
          8);
    }
    LLVMBuildBr(g.builder, next);

    LLVMPositionBuilderAtEnd(g.builder, next);
    {
      LLVMValueRef following =
          LLVMBuildAdd(g.builder, index, const_i64(&g, 1), "i.next");
      LLVMBuildBr(g.builder, loop);
      LLVMAddIncoming(index, &(LLVMValueRef){const_i64(&g, 0)}, &entry, 1);
      LLVMAddIncoming(index, &following, &next, 1);
    }

    LLVMPositionBuilderAtEnd(g.builder, done);
    emit_finalize(&g);
  }

  LLVMDisposeBuilder(g.builder);
  if (error != NULL)
    *error = NULL;
  return g.module;
}
