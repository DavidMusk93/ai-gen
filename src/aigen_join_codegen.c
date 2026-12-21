/* Join code generation: build, probe, aggregate, count groups.
 *
 * Invariants this file is responsible for, checked exhaustively by
 * scripts/formal_join.py (which also mutates the model to prove the checker has
 * teeth):
 *
 *   S1   a partition's table holds only keys owned by that partition
 *        -- the `key & (P-1) == partition_index` guard in build and probe
 *   S2   a probe never reports a hit for a key that is not in the table
 *        -- the chain compares the stored key, never just the slot
 *   S2b  a probe never misses a key that is present while a slot is free
 *        -- insert places every owned key until the table is full
 *   S4   a row-window split covers every probe row exactly once
 *        -- window starts at the window's first row, not at zero (a scan that
 *        starts at zero and skips stops before it begins)
 *   L1   every probe returns within capacity steps
 *        -- the `steps > mask` bound in emit_probe_chain
 *
 * Proven consequence: a key can only be dropped when the table is full, so the
 * harness must keep capacity above the expected key count. That requirement is
 * printed by the model, not assumed here.
 *
 * Emits `void aigen_join_kernel(aigen_join_io *io)`. Every field it touches is at
 * an offset taken from offsetof on the shared ABI struct, so the generator cannot
 * drift from the harness. The probe chain is emitted twice -- once for the build
 * side (insert) and once for the probe side (accumulate) -- because the two sides
 * differ only in what happens when a slot is found or empty.
 */

#include "aigen_join.h"

#include <llvm-c/Core.h>
#include <llvm-c/DebugInfo.h>

#include <stddef.h>
#include <string.h>

#include "aigen_join_codegen.h"

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__)) && \
    !defined(__FILC__)
#include <immintrin.h>
#define AIGEN_SEMI_MASK_AVX512 1
#else
#define AIGEN_SEMI_MASK_AVX512 0
#endif

/* Host-side 32-row semi membership mask. The generated kernel calls this once
 * per full build-mask block; the dense bitset fits in L1 and AVX-512 gathers
 * eight words per instruction instead of testing 32 lanes serially. */
static uint64_t semi_filter_mask32_scalar(const int32_t *keys,
                                          const uint64_t *bits,
                                          int64_t key_min,
                                          uint64_t key_count) {
  uint64_t mask = 0;
  unsigned lane;
  if (key_count == 0)
    return 0;
  for (lane = 0; lane < 32; ++lane) {
    int64_t offset = (int64_t)keys[lane] - key_min;
    uint64_t in_range = (uint64_t)offset < key_count;
    uint64_t safe = in_range ? (uint64_t)offset : 0;
    uint64_t member = (bits[safe >> 6] >> (safe & 63)) & 1u;
    mask |= (in_range & member) << lane;
  }
  return mask;
}

#if AIGEN_SEMI_MASK_AVX512
__attribute__((noinline, target("avx512f,avx512dq"))) static uint64_t
semi_filter_mask32_avx512(const int32_t *keys, const uint64_t *bits,
                          int64_t key_min, uint64_t key_count) {
  __m512i min_vector;
  __m512i count_vector;
  __m512i one_vector;
  uint64_t mask = 0;
  unsigned chunk;
  if (key_count == 0)
    return 0;
  min_vector = _mm512_set1_epi64((long long)key_min);
  count_vector = _mm512_set1_epi64((long long)key_count);
  one_vector = _mm512_set1_epi64(1);
  for (chunk = 0; chunk < 4; ++chunk) {
    __m256i raw =
        _mm256_loadu_si256((const __m256i *)(keys + (size_t)chunk * 8));
    __m512i keys64 = _mm512_cvtepi32_epi64(raw);
    __m512i offset = _mm512_sub_epi64(keys64, min_vector);
    __mmask8 in_range = _mm512_cmp_epu64_mask(offset, count_vector,
                                              _MM_CMPINT_LT);
    __m512i safe = _mm512_maskz_mov_epi64(in_range, offset);
    __m512i word = _mm512_srli_epi64(safe, 6);
    __m512i gathered = _mm512_mask_i64gather_epi64(_mm512_setzero_si512(),
                                                   in_range, word, bits, 8);
    __m512i shifted = _mm512_srlv_epi64(
        gathered, _mm512_and_si512(safe, _mm512_set1_epi64(63)));
    __mmask8 member = _mm512_test_epi64_mask(shifted, one_vector);
    mask |= (uint64_t)(unsigned char)(member & in_range)
            << (chunk * 8);
  }
  return mask;
}
#endif

typedef uint64_t (*aigen_semi_mask32_fn)(const int32_t *, const uint64_t *,
                                         int64_t, uint64_t);
static aigen_semi_mask32_fn g_semi_filter_mask32 = semi_filter_mask32_scalar;

#if AIGEN_SEMI_MASK_AVX512
__attribute__((constructor)) static void semi_filter_mask32_init(void) {
  __builtin_cpu_init();
  if (__builtin_cpu_supports("avx512f") &&
      __builtin_cpu_supports("avx512dq"))
    g_semi_filter_mask32 = semi_filter_mask32_avx512;
}
#endif

uint64_t aigen_semi_filter_mask32(const int32_t *keys, const uint64_t *bits,
                                  int64_t key_min, uint64_t key_count) {
  return g_semi_filter_mask32(keys, bits, key_min, key_count);
}

typedef struct {
  LLVMContextRef context;
  LLVMModuleRef module;
  LLVMBuilderRef builder;
  LLVMValueRef function;
  LLVMValueRef io;
  const aigen_join_plan *plan;
  const aigen_join_layout *layout;
  /* Set while emitting the build path, so the diagnostic slot mode can replace the
   * chain's first slot with a sequential one. NULL means "hash the key". */
  LLVMValueRef row_for_slot;
  const char *error;
  struct {
    size_t offset;
    LLVMValueRef value;
  } hoisted[48];
  size_t hoisted_count;
} JoinGen;

static void fail(JoinGen *g, const char *message) {
  if (g->error == NULL)
    g->error = message;
}

static LLVMTypeRef t_i8(JoinGen *g) { return LLVMInt8TypeInContext(g->context); }
static LLVMTypeRef t_i32(JoinGen *g) {
  return LLVMInt32TypeInContext(g->context);
}
static LLVMTypeRef t_i64(JoinGen *g) {
  return LLVMInt64TypeInContext(g->context);
}
static LLVMTypeRef t_f64(JoinGen *g) {
  return LLVMDoubleTypeInContext(g->context);
}

static LLVMValueRef c_i32(JoinGen *g, int32_t value) {
  return LLVMConstInt(t_i32(g), (uint64_t)(int64_t)value, 1);
}
static LLVMValueRef c_i64(JoinGen *g, int64_t value) {
  return LLVMConstInt(t_i64(g), (uint64_t)value, 1);
}
static LLVMValueRef c_f64(JoinGen *g, double value) {
  return LLVMConstReal(t_f64(g), value);
}
static LLVMValueRef typed(JoinGen *g, LLVMValueRef pointer, LLVMTypeRef type) {
  return LLVMBuildBitCast(g->builder, pointer, LLVMPointerType(type, 0), "");
}

/* io + byte offset */
static LLVMValueRef field(JoinGen *g, size_t offset) {
  LLVMValueRef index = c_i64(g, (int64_t)offset);
  return LLVMBuildInBoundsGEP2(g->builder, t_i8(g), g->io, &index, 1, "");
}

static LLVMValueRef load_i64_field(JoinGen *g, size_t offset) {
  LLVMValueRef value =
      LLVMBuildLoad2(g->builder, t_i64(g), typed(g, field(g, offset), t_i64(g)),
                     "");
  LLVMSetAlignment(value, 8);
  return value;
}

/* io-><array of pointers>[index] */
static LLVMValueRef pointer_slot(JoinGen *g, size_t base, size_t index) {
  const size_t offset = base + index * sizeof(void *);
  if (g->plan->hoist_pointers) {
    size_t position;
    for (position = 0; position < g->hoisted_count; ++position)
      if (g->hoisted[position].offset == offset)
        return g->hoisted[position].value;
  }
  LLVMValueRef pointer = field(g, offset);
  return LLVMBuildLoad2(g->builder, LLVMPointerType(t_i8(g), 0), pointer, "");
}

static void preload_pointer_slot(JoinGen *g, size_t base, size_t index) {
  const size_t offset = base + index * sizeof(void *);
  LLVMValueRef pointer = field(g, offset);
  LLVMValueRef value = LLVMBuildLoad2(
      g->builder, LLVMPointerType(t_i8(g), 0), pointer, "");
  if (g->hoisted_count < sizeof g->hoisted / sizeof g->hoisted[0]) {
    g->hoisted[g->hoisted_count].offset = offset;
    g->hoisted[g->hoisted_count].value = value;
    g->hoisted_count += 1;
  }
}

static void preload_io_pointers(JoinGen *g, const aigen_join_plan *plan) {
  size_t index;
  preload_pointer_slot(g, offsetof(aigen_join_io, keys), 0);
  preload_pointer_slot(g, offsetof(aigen_join_io, sums), 0);
  preload_pointer_slot(g, offsetof(aigen_join_io, counts), 0);
  preload_pointer_slot(g, offsetof(aigen_join_io, counts32), 0);
  preload_pointer_slot(g, offsetof(aigen_join_io, carried), 0);
  preload_pointer_slot(g, offsetof(aigen_join_io, epochs), 0);
  preload_pointer_slot(g, offsetof(aigen_join_io, bloom), 0);
  preload_pointer_slot(g, offsetof(aigen_join_io, build_key), 0);
  preload_pointer_slot(g, offsetof(aigen_join_io, probe_key), 0);
  preload_pointer_slot(g, offsetof(aigen_join_io, build_order), 0);
  preload_pointer_slot(g, offsetof(aigen_join_io, semi_key), 0);
  preload_pointer_slot(g, offsetof(aigen_join_io, semi_bits), 0);
  for (index = 0; index < g->layout->build_predicate_count; ++index)
    preload_pointer_slot(g, offsetof(aigen_join_io, build_predicate_columns),
                         index);
  for (index = 0; index < g->layout->build_predicate_count; ++index)
    if (g->layout->build_predicate_rhs[index] != NULL)
      preload_pointer_slot(
          g, offsetof(aigen_join_io, build_predicate_rhs_columns), index);
  for (index = 0; index < g->layout->probe_predicate_count; ++index)
    preload_pointer_slot(g, offsetof(aigen_join_io, probe_predicate_columns),
                         index);
  for (index = 0; index < g->layout->probe_predicate_count; ++index)
    if (g->layout->probe_predicate_rhs[index] != NULL)
      preload_pointer_slot(
          g, offsetof(aigen_join_io, probe_predicate_rhs_columns), index);
  for (index = 0; index < g->layout->carried_count; ++index)
    preload_pointer_slot(g, offsetof(aigen_join_io, carried_columns), index);
  for (index = 0; index < g->layout->probe_column_count; ++index)
    preload_pointer_slot(g, offsetof(aigen_join_io, probe_columns), index);
  (void)plan;
}

/* Byte pointer + row * element_size, loaded as `type`. */
static LLVMValueRef column_value(JoinGen *g, LLVMValueRef base,
                                 LLVMValueRef row, LLVMTypeRef type,
                                 size_t element_size) {
  LLVMValueRef offset =
      LLVMBuildMul(g->builder, row, c_i64(g, (int64_t)element_size), "");
  LLVMValueRef pointer =
      LLVMBuildInBoundsGEP2(g->builder, t_i8(g), base, &offset, 1, "");
  LLVMValueRef value =
      LLVMBuildLoad2(g->builder, type, typed(g, pointer, type), "");
  LLVMSetAlignment(value, element_size);
  return value;
}

/* Plan-selected count storage: scalar, batch and clear must agree on width. */
static LLVMValueRef count_pointer(JoinGen *g, LLVMValueRef slot) {
  LLVMTypeRef type = g->plan->compact_counts ? t_i32(g) : t_i64(g);
  size_t offset = g->plan->compact_counts ? offsetof(aigen_join_io, counts32)
                                         : offsetof(aigen_join_io, counts);
  LLVMValueRef counts = pointer_slot(g, offset, 0);
  return LLVMBuildInBoundsGEP2(g->builder, type, typed(g, counts, type),
                               &slot, 1, "");
}

static void increment_count_pointer(JoinGen *g, LLVMValueRef pointer) {
  LLVMTypeRef type = g->plan->compact_counts ? t_i32(g) : t_i64(g);
  unsigned alignment = g->plan->compact_counts ? 4 : 8;
  LLVMValueRef current = LLVMBuildLoad2(g->builder, type, pointer, "");
  LLVMSetAlignment(current, alignment);
  LLVMSetAlignment(LLVMBuildStore(
      g->builder, LLVMBuildAdd(g->builder, current, LLVMConstInt(type, 1, 0), ""),
      pointer), alignment);
}

static void increment_count(JoinGen *g, LLVMValueRef slot) {
  increment_count_pointer(g, count_pointer(g, slot));
}

static LLVMValueRef emit_predicates(JoinGen *g, LLVMValueRef row,
                                    const aigen_predicate *predicates,
                                    const aigen_column *const *columns,
                                    const aigen_column *const *rhs_columns,
                                    size_t count, size_t base_offset) {
  LLVMValueRef result = NULL;
  size_t index;
  const size_t rhs_base_offset =
      base_offset == offsetof(aigen_join_io, build_predicate_columns)
          ? offsetof(aigen_join_io, build_predicate_rhs_columns)
          : offsetof(aigen_join_io, probe_predicate_rhs_columns);
  for (index = 0; index < count; ++index) {
    LLVMValueRef base = pointer_slot(g, base_offset, index);
    const aigen_column *rhs =
        rhs_columns != NULL ? rhs_columns[index] : NULL;
    LLVMValueRef term;
    if (columns[index]->type == AIGEN_TYPE_F64) {
      LLVMValueRef value = column_value(g, base, row, t_f64(g), 8);
      LLVMValueRef bound =
          rhs != NULL
              ? column_value(g, pointer_slot(g, rhs_base_offset, index), row,
                             t_f64(g), 8)
              : c_f64(g, predicates[index].value_f64);
      switch (predicates[index].op) {
      case AIGEN_CMP_LE:
        term = LLVMBuildFCmp(g->builder, LLVMRealOLE, value, bound, "");
        break;
      case AIGEN_CMP_LT:
        term = LLVMBuildFCmp(g->builder, LLVMRealOLT, value, bound, "");
        break;
      case AIGEN_CMP_GE:
        term = LLVMBuildFCmp(g->builder, LLVMRealOGE, value, bound, "");
        break;
      case AIGEN_CMP_GT:
        term = LLVMBuildFCmp(g->builder, LLVMRealOGT, value, bound, "");
        break;
      default:
        term = LLVMBuildFCmp(g->builder, LLVMRealOEQ, value, bound, "");
        break;
      }
    } else {
      const int is_i32 = columns[index]->type == AIGEN_TYPE_I32;
      LLVMValueRef raw = is_i32 ? column_value(g, base, row, t_i32(g), 4)
                                : column_value(g, base, row, t_i8(g), 1);
      LLVMValueRef value = LLVMBuildSExt(g->builder, raw, t_i64(g), "");
      LLVMValueRef bound;
      if (rhs != NULL) {
        LLVMValueRef rhs_raw =
            is_i32 ? column_value(g, pointer_slot(g, rhs_base_offset, index),
                                  row, t_i32(g), 4)
                   : column_value(g, pointer_slot(g, rhs_base_offset, index),
                                  row, t_i8(g), 1);
        bound = LLVMBuildSExt(g->builder, rhs_raw, t_i64(g), "");
      } else {
        bound = c_i64(g, predicates[index].value_int);
      }
      switch (predicates[index].op) {
      case AIGEN_CMP_LE:
        term = LLVMBuildICmp(g->builder, LLVMIntSLE, value, bound, "");
        break;
      case AIGEN_CMP_LT:
        term = LLVMBuildICmp(g->builder, LLVMIntSLT, value, bound, "");
        break;
      case AIGEN_CMP_GE:
        term = LLVMBuildICmp(g->builder, LLVMIntSGE, value, bound, "");
        break;
      case AIGEN_CMP_GT:
        term = LLVMBuildICmp(g->builder, LLVMIntSGT, value, bound, "");
        break;
      default:
        term = LLVMBuildICmp(g->builder, LLVMIntEQ, value, bound, "");
        break;
      }
    }
    if (term == NULL) {
      fail(g, "predicate emission failed");
      return NULL;
    }
    result = result == NULL ? term : LLVMBuildAnd(g->builder, result, term, "");
  }
  return result;
}

/* Probe-side expression over io->probe_columns[]. */
static LLVMValueRef emit_expression(JoinGen *g, const aigen_expr *expr,
                                    LLVMValueRef row) {
  size_t index;
  if (expr == NULL) {
    fail(g, "null expression reached join codegen");
    return NULL;
  }
  if (expr->kind == AIGEN_EXPR_CONST)
    return c_f64(g, expr->constant);
  if (expr->kind == AIGEN_EXPR_COLUMN) {
    for (index = 0; index < g->layout->probe_column_count; ++index)
      if (strcmp(g->layout->probe_columns[index]->name, expr->column) == 0)
        return column_value(
            g, pointer_slot(g, offsetof(aigen_join_io, probe_columns), index),
            row, t_f64(g), 8);
    fail(g, "probe aggregate column missing from the layout");
    return NULL;
  }
  {
    LLVMValueRef left = emit_expression(g, expr->left, row);
    LLVMValueRef right;
    if (left == NULL)
      return NULL;
    right = emit_expression(g, expr->right, row);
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
  fail(g, "unknown expression node in join codegen");
  return NULL;
}

/* Apply an optional equality/comparison gate on a carried build column:
 * return value when gate holds, otherwise 0.0, so the caller stays branchless. */
static LLVMValueRef emit_gate_value(JoinGen *g, const aigen_aggregate *aggregate,
                                    size_t aggregate_index, LLVMValueRef value,
                                    LLVMValueRef slot) {
  int gate = g->layout->aggregate_gate_carried[aggregate_index];
  if (gate < 0)
    return value;
  LLVMBuilderRef b = g->builder;
  LLVMValueRef carried_base = typed(
      g, pointer_slot(g, offsetof(aigen_join_io, carried), 0), t_i32(g));
  LLVMValueRef linear = LLVMBuildAdd(
      b, LLVMBuildMul(b, slot, c_i64(g, AIGEN_JOIN_MAX_CARRIED), ""),
      c_i64(g, gate), "");
  LLVMValueRef pointer =
      LLVMBuildInBoundsGEP2(b, t_i32(g), carried_base, &linear, 1, "");
  LLVMValueRef raw = LLVMBuildLoad2(b, t_i32(g), pointer, "gate.carried");
  LLVMValueRef value_i64 = LLVMBuildSExt(b, raw, t_i64(g), "");
  LLVMValueRef bound = c_i64(g, aggregate->gate_value);
  LLVMValueRef cmp;
  switch (aggregate->gate_op) {
  case AIGEN_CMP_LE:
    cmp = LLVMBuildICmp(b, LLVMIntSLE, value_i64, bound, "gate.cmp");
    break;
  case AIGEN_CMP_LT:
    cmp = LLVMBuildICmp(b, LLVMIntSLT, value_i64, bound, "gate.cmp");
    break;
  case AIGEN_CMP_GE:
    cmp = LLVMBuildICmp(b, LLVMIntSGE, value_i64, bound, "gate.cmp");
    break;
  case AIGEN_CMP_GT:
    cmp = LLVMBuildICmp(b, LLVMIntSGT, value_i64, bound, "gate.cmp");
    break;
  default:
    cmp = LLVMBuildICmp(b, LLVMIntEQ, value_i64, bound, "gate.cmp");
    break;
  }
  return LLVMBuildSelect(b, cmp, value, c_f64(g, 0.0), "gate.value");
}

/* Accumulate one probe row into the dense group at `out`. */
static int emit_aggregate_row(JoinGen *g, LLVMValueRef row, LLVMValueRef out,
                              LLVMValueRef stride_value) {
  LLVMBuilderRef b = g->builder;
  LLVMValueRef sums_base = pointer_slot(g, offsetof(aigen_join_io, sums), 0);
  size_t aggregate_index;
  for (aggregate_index = 0; aggregate_index < g->plan->aggregate_count;
       ++aggregate_index) {
    const aigen_aggregate *aggregate = &g->plan->aggregates[aggregate_index];
    LLVMValueRef value;
    LLVMValueRef linear;
    LLVMValueRef pointer;
    LLVMValueRef current;
    if (aggregate->kind == AIGEN_AGG_COUNT)
      continue;
    value = emit_expression(g, aggregate->value, row);
    if (value == NULL)
      return 0;
    value = emit_gate_value(g, aggregate, aggregate_index, value, out);
    linear = LLVMBuildAdd(
        b, LLVMBuildMul(b, out, stride_value, ""),
        c_i64(g, (int64_t)aggregate_index), "");
    pointer = LLVMBuildInBoundsGEP2(b, t_f64(g), typed(g, sums_base, t_f64(g)),
                                    &linear, 1, "");
    current = LLVMBuildLoad2(b, t_f64(g), pointer, "");
    LLVMSetAlignment(current, 8);
    LLVMSetAlignment(
        LLVMBuildStore(b, LLVMBuildFAdd(b, current, value, ""), pointer), 8);
  }
  increment_count(g, out);
  return 1;
}

static void mark_loop_no_unroll(JoinGen *g, LLVMValueRef branch) {
  LLVMMetadataRef placeholder = LLVMTemporaryMDNode(g->context, NULL, 0);
  LLVMMetadataRef disable = LLVMMDStringInContext2(
      g->context, "llvm.loop.unroll.disable", 24);
  LLVMMetadataRef disable_node = LLVMMDNodeInContext2(g->context, &disable, 1);
  LLVMMetadataRef operands[2] = {placeholder, disable_node};
  LLVMMetadataRef loop = LLVMMDNodeInContext2(g->context, operands, 2);
  LLVMMetadataReplaceAllUsesWith(placeholder, loop);
  LLVMSetMetadata(branch, LLVMGetMDKindIDInContext(g->context, "llvm.loop", 9),
                  LLVMMetadataAsValue(g->context, loop));
}

/* Sorted merge variant: accumulate into per-group locals; the caller writes
 * them back once before advancing to the next group. One scalar alloca per
 * aggregate lets mem2reg keep the live values in registers across the match
 * loop instead of leaving a stack array behind. */
static int emit_aggregate_row_local(JoinGen *g, LLVMValueRef row,
                                    LLVMValueRef out,
                                    LLVMValueRef *sums_local,
                                    LLVMValueRef count_local) {
  LLVMBuilderRef b = g->builder;
  size_t aggregate_index;
  for (aggregate_index = 0; aggregate_index < g->plan->aggregate_count;
       ++aggregate_index) {
    const aigen_aggregate *aggregate = &g->plan->aggregates[aggregate_index];
    LLVMValueRef value;
    LLVMValueRef pointer = sums_local[aggregate_index];
    LLVMValueRef current;
    if (aggregate->kind == AIGEN_AGG_COUNT)
      continue;
    value = emit_expression(g, aggregate->value, row);
    if (value == NULL)
      return 0;
    value = emit_gate_value(g, aggregate, aggregate_index, value, out);
    current = LLVMBuildLoad2(b, t_f64(g), pointer, "");
    LLVMSetAlignment(current, 8);
    LLVMSetAlignment(
        LLVMBuildStore(b, LLVMBuildFAdd(b, current, value, ""), pointer), 8);
  }
  increment_count_pointer(g, count_local);
  return 1;
}

static int emit_group_row(JoinGen *g, LLVMValueRef row, LLVMValueRef out,
                          LLVMValueRef stride_value, LLVMValueRef *sums_local,
                          LLVMValueRef count_local) {
  if (g->plan->defer_group_accum)
    return emit_aggregate_row_local(g, row, out, sums_local, count_local);
  return emit_aggregate_row(g, row, out, stride_value);
}

/* A slot is empty when its epoch is stale (epoch mode) or when its key is zero
 * (the default mode). One place decides, so the build, the probe and the count
 * phase cannot disagree about what "empty" means. */
static LLVMValueRef emit_slot_empty(JoinGen *g, LLVMValueRef slot) {
  if (g->plan->epoch_slots) {
    LLVMValueRef epochs = pointer_slot(g, offsetof(aigen_join_io, epochs), 0);
    LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
        g->builder, t_i32(g), typed(g, epochs, t_i32(g)), &slot, 1, "");
    LLVMValueRef stored = LLVMBuildLoad2(g->builder, t_i32(g), pointer, "");
    LLVMValueRef current = LLVMBuildTrunc(
        g->builder,
        LLVMBuildLoad2(g->builder, t_i64(g),
                       typed(g, field(g, offsetof(aigen_join_io, epoch)),
                             t_i64(g)),
                       ""),
        t_i32(g), "");
    LLVMSetAlignment(stored, 4);
    return LLVMBuildICmp(g->builder, LLVMIntNE, stored, current, "");
  }
  {
    LLVMValueRef keys = pointer_slot(g, offsetof(aigen_join_io, keys), 0);
    LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
        g->builder, t_i32(g), typed(g, keys, t_i32(g)), &slot, 1, "");
    LLVMValueRef stored = LLVMBuildLoad2(g->builder, t_i32(g), pointer, "");
    LLVMSetAlignment(stored, 4);
    return LLVMBuildICmp(g->builder, LLVMIntEQ, stored, c_i32(g, 0), "");
  }
}

/* Claim a slot: mark the epoch when epoch mode is on, and always write the key. */
static void emit_claim_slot(JoinGen *g, LLVMValueRef slot) {
  if (g->plan->epoch_slots) {
    LLVMValueRef epochs = pointer_slot(g, offsetof(aigen_join_io, epochs), 0);
    LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
        g->builder, t_i32(g), typed(g, epochs, t_i32(g)), &slot, 1, "");
    LLVMValueRef current = LLVMBuildTrunc(
        g->builder,
        LLVMBuildLoad2(g->builder, t_i64(g),
                       typed(g, field(g, offsetof(aigen_join_io, epoch)),
                             t_i64(g)),
                       ""),
        t_i32(g), "");
    LLVMSetAlignment(LLVMBuildStore(g->builder, current, pointer), 4);
  }
}

/* The probe chain: slot = key & mask, walk forward while the slot is occupied by
 * a different key. On return the builder sits in a fresh block, and the caller
 * positions at `out_empty` or `out_occupied`; `out_slot` is the phi that holds
 * the final slot and dominates both. */
/* llvm.prefetch(ptr, rw, locality, cache_type). The intrinsic is declared by its
 * mangled name rather than through LLVMGetIntrinsicDeclaration: LLVM 14 mangles
 * the pointer parameter into the symbol (llvm.prefetch.p0i8) and rejects the
 * four-parameter spelling. */
static void emit_prefetch(JoinGen *g, LLVMValueRef pointer) {
  LLVMTypeRef params[4];
  LLVMTypeRef function_type;
  LLVMValueRef function;
  LLVMValueRef args[4];

  params[0] = LLVMPointerType(t_i8(g), 0);
  params[1] = t_i32(g);
  params[2] = t_i32(g);
  params[3] = t_i32(g);
  function_type = LLVMFunctionType(LLVMVoidTypeInContext(g->context), params, 4,
                                   0);
  function = LLVMGetNamedFunction(g->module, "llvm.prefetch.p0i8");
  if (function == NULL)
    function = LLVMAddFunction(g->module, "llvm.prefetch.p0i8", function_type);
  args[0] = pointer;
  args[1] = c_i32(g, 0); /* read */
  args[2] = c_i32(g, 3); /* high locality */
  args[3] = c_i32(g, 1); /* data cache */
  LLVMBuildCall2(g->builder, function_type, function, args, 4, "");
}

/* Warm the probe predicate columns for a probe row that is about to be read. */
static void emit_predicate_prefetch(JoinGen *g, LLVMValueRef row) {
  size_t index;
  for (index = 0; index < g->layout->probe_predicate_count; ++index) {
    LLVMValueRef base = pointer_slot(
        g, offsetof(aigen_join_io, probe_predicate_columns), index);
    size_t element_size =
        g->layout->probe_predicates[index]->type == AIGEN_TYPE_F64 ? 8 : 4;
    LLVMValueRef offset =
        LLVMBuildMul(g->builder, row, c_i64(g, (int64_t)element_size), "");
    LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
        g->builder, t_i8(g), base, &offset, 1, "");
    emit_prefetch(g, pointer);
  }
}

/* Slot for a key, shared by the chain and the prefetch. */
static LLVMValueRef emit_slot_for(JoinGen *g, LLVMValueRef key) {
  const uint64_t capacity = (uint64_t)g->plan->table_capacity;
  const uint64_t mask = capacity - 1;
  uint64_t log2_capacity = 0;
  while ((1ull << log2_capacity) < capacity)
    log2_capacity += 1;
  if (log2_capacity >= 32 || g->plan->low_hash)
    return LLVMBuildAnd(g->builder, key, c_i64(g, (int64_t)mask), "slot0");
  {
    LLVMValueRef mixed =
        LLVMBuildMul(g->builder, key, c_i64(g, (int64_t)AIGEN_JOIN_HASH_MULT), "");
    mixed = LLVMBuildAnd(g->builder, mixed, c_i64(g, 0xFFFFFFFFll), "");
    return LLVMBuildAnd(
        g->builder,
        LLVMBuildLShr(g->builder, mixed,
                      c_i64(g, (int64_t)(32 - log2_capacity)), ""),
        c_i64(g, (int64_t)mask), "slot0");
  }
}

static LLVMValueRef emit_slot_for_row(JoinGen *g, LLVMValueRef key,
                                      LLVMValueRef row) {
  if (g->plan->build_seq_slots)
    return LLVMBuildAnd(
        g->builder, row,
        c_i64(g, (int64_t)(g->plan->table_capacity - 1)), "seq.slot");
  return emit_slot_for(g, key);
}

static int emit_probe_chain(JoinGen *g, LLVMValueRef key,
                            LLVMBasicBlockRef *out_empty,
                            LLVMBasicBlockRef *out_occupied,
                            LLVMValueRef *out_slot) {
  const uint64_t mask = (uint64_t)g->plan->table_capacity - 1;
  LLVMBasicBlockRef probe =
      LLVMAppendBasicBlockInContext(g->context, g->function, "probe");
  LLVMBasicBlockRef check =
      LLVMAppendBasicBlockInContext(g->context, g->function, "probe.check");
  LLVMBasicBlockRef advance =
      LLVMAppendBasicBlockInContext(g->context, g->function, "probe.next");
  LLVMBasicBlockRef empty =
      LLVMAppendBasicBlockInContext(g->context, g->function, "probe.empty");
  LLVMBasicBlockRef occupied =
      LLVMAppendBasicBlockInContext(g->context, g->function, "probe.occupied");
  LLVMBasicBlockRef entry_block = LLVMGetInsertBlock(g->builder);
  LLVMValueRef keys = pointer_slot(g, offsetof(aigen_join_io, keys), 0);
  LLVMValueRef first_slot;
  LLVMValueRef slot;
  LLVMValueRef steps;
  LLVMValueRef entry;
  LLVMValueRef is_empty;
  LLVMValueRef partition_base = NULL;

  first_slot = g->row_for_slot != NULL ? emit_slot_for_row(g, key, g->row_for_slot)
                                     : emit_slot_for(g, key);
  /* S6: a slot-partitioned table confines the chain to the partition that owns
   * the key's first slot, so two builders never write the same chain. */
  if (g->plan->slot_partition_shift > 0) {
    const uint64_t size = (uint64_t)1 << g->plan->slot_partition_shift;
    partition_base = LLVMBuildAnd(g->builder, first_slot,
                                  c_i64(g, -(int64_t)size), "chain.base");
  }
  LLVMBuildBr(g->builder, probe);

  LLVMPositionBuilderAtEnd(g->builder, probe);
  slot = LLVMBuildPhi(g->builder, t_i64(g), "slot");
  /* A full table has no empty slot, and an unbounded probe walks it forever.
   * The cap turns a mis-sized table into a visible wrong answer (which the
   * exactness gate rejects) instead of a hang. */
  steps = LLVMBuildPhi(g->builder, t_i64(g), "steps");
  entry = LLVMBuildLoad2(g->builder, t_i32(g),
                         LLVMBuildInBoundsGEP2(g->builder, t_i32(g),
                                               typed(g, keys, t_i32(g)), &slot,
                                               1, ""),
                         "entry");
  LLVMSetAlignment(entry, 4);
  is_empty = emit_slot_empty(g, slot);
  LLVMBuildCondBr(g->builder, is_empty, empty, check);

  LLVMPositionBuilderAtEnd(g->builder, check);
  {
    LLVMValueRef same = LLVMBuildICmp(
        g->builder, LLVMIntEQ, entry,
        LLVMBuildTrunc(g->builder, key, t_i32(g), ""), "");
    /* Diagnostic: depth one keeps the load and the compare and drops the walk, so
     * the time difference is what chain traversal costs. */
    LLVMBuildCondBr(g->builder, same, occupied,
                    g->plan->probe_depth_one ? empty : advance);
  }

  LLVMPositionBuilderAtEnd(g->builder, advance);
  {
    LLVMValueRef next_slot;
    if (g->plan->slot_partition_shift > 0) {
      const uint64_t size = (uint64_t)1 << g->plan->slot_partition_shift;
      next_slot = LLVMBuildOr(
          g->builder, partition_base,
          LLVMBuildAnd(g->builder,
                       LLVMBuildAdd(g->builder, slot, c_i64(g, 1), ""),
                       c_i64(g, (int64_t)(size - 1)), ""),
          "");
    } else {
      next_slot = LLVMBuildAnd(
          g->builder, LLVMBuildAdd(g->builder, slot, c_i64(g, 1), ""),
          c_i64(g, (int64_t)mask), "");
    }
    LLVMValueRef next_steps =
        LLVMBuildAdd(g->builder, steps, c_i64(g, 1), "steps.next");
    LLVMBasicBlockRef exhausted =
        LLVMAppendBasicBlockInContext(g->context, g->function, "probe.full");
    const uint64_t bound = g->plan->slot_partition_shift > 0
                               ? ((uint64_t)1 << g->plan->slot_partition_shift)
                               : mask + 1;
    LLVMValueRef overflow = LLVMBuildICmp(
        g->builder, LLVMIntUGE, next_steps, c_i64(g, (int64_t)bound), "");
    LLVMValueRef zero_steps = c_i64(g, 0);
    LLVMBuildCondBr(g->builder, overflow, exhausted, probe);
    LLVMPositionBuilderAtEnd(g->builder, exhausted);
    LLVMBuildBr(g->builder, empty);
    LLVMAddIncoming(slot, &first_slot, &entry_block, 1);
    LLVMAddIncoming(slot, &next_slot, &advance, 1);
    LLVMAddIncoming(steps, &zero_steps, &entry_block, 1);
    LLVMAddIncoming(steps, &next_steps, &advance, 1);
  }

  *out_empty = empty;
  *out_occupied = occupied;
  *out_slot = slot;
  return 1;
}

static LLVMValueRef emit_cttz_i64(JoinGen *g, LLVMValueRef value) {
  LLVMTypeRef params[2] = {t_i64(g), LLVMInt1TypeInContext(g->context)};
  LLVMTypeRef function_type = LLVMFunctionType(t_i64(g), params, 2, 0);
  LLVMValueRef function = LLVMGetNamedFunction(g->module, "llvm.cttz.i64");
  LLVMValueRef args[2];
  if (function == NULL)
    function = LLVMAddFunction(g->module, "llvm.cttz.i64", function_type);
  args[0] = value;
  args[1] = LLVMConstInt(LLVMInt1TypeInContext(g->context), 0, 0);
  return LLVMBuildCall2(g->builder, function_type, function, args, 2, "mask.bit");
}

/* Does the build row's semi key belong to the dense membership set? The set is
 * range-checked before the bit load, and the load uses a zero offset when the
 * key is out of range so the generated code never touches a wild address. */
static LLVMValueRef emit_semi_row(JoinGen *g, LLVMValueRef row,
                                  LLVMValueRef zero) {
  LLVMBuilderRef b = g->builder;
  LLVMValueRef semi_key_base =
      pointer_slot(g, offsetof(aigen_join_io, semi_key), 0);
  LLVMValueRef bits_base =
      pointer_slot(g, offsetof(aigen_join_io, semi_bits), 0);
  LLVMValueRef key = LLVMBuildSExt(
      b, column_value(g, semi_key_base, row, t_i32(g), 4), t_i64(g), "");
  LLVMValueRef key_min =
      load_i64_field(g, offsetof(aigen_join_io, semi_key_min));
  LLVMValueRef key_count =
      load_i64_field(g, offsetof(aigen_join_io, semi_key_count));
  LLVMValueRef offset = LLVMBuildSub(b, key, key_min, "");
  LLVMValueRef in_range =
      LLVMBuildICmp(b, LLVMIntULT, offset, key_count, "semi.range");
  LLVMValueRef safe_offset =
      LLVMBuildSelect(b, in_range, offset, zero, "semi.offset");
  LLVMValueRef word_index =
      LLVMBuildLShr(b, safe_offset, c_i64(g, 6), "semi.word");
  LLVMValueRef word_pointer = LLVMBuildInBoundsGEP2(
      b, t_i64(g), typed(g, bits_base, t_i64(g)), &word_index, 1, "");
  LLVMValueRef word = LLVMBuildLoad2(b, t_i64(g), word_pointer, "");
  LLVMValueRef shifted = LLVMBuildLShr(
      b, word, LLVMBuildAnd(b, safe_offset, c_i64(g, 63), ""), "");
  LLVMValueRef is_member = LLVMBuildICmp(
      b, LLVMIntNE, LLVMBuildAnd(b, shifted, c_i64(g, 1), ""), zero, "");
  LLVMSetAlignment(word, 8);
  return LLVMBuildAnd(b, in_range, is_member, "semi.keep");
}

/* Filter a 32-lane build mask by the semi membership set. All 32 lane tests
 * are emitted straight-line so the compiler can schedule the independent
 * bitset loads without the ctz loop's carried dependency; the predicate mask
 * still discards lanes that failed the vector build predicate. */
static LLVMValueRef emit_semi_filter_mask(JoinGen *g, LLVMValueRef mask,
                                          LLVMValueRef base, LLVMValueRef zero,
                                          LLVMValueRef one) {
  LLVMValueRef keep_mask = zero;
  int lane;
  (void)one;
  for (lane = 0; lane < 32; ++lane) {
    LLVMValueRef row = LLVMBuildAdd(g->builder, base, c_i64(g, lane), "");
    LLVMValueRef keep = emit_semi_row(g, row, zero);
    LLVMValueRef bit = LLVMBuildShl(
        g->builder, LLVMBuildZExt(g->builder, keep, t_i64(g), ""),
        c_i64(g, lane), "");
    keep_mask = LLVMBuildOr(g->builder, keep_mask, bit, "");
  }
  return LLVMBuildAnd(g->builder, mask, keep_mask, "");
}

/* Call the runtime-dispatched host helper for a full 32-row block. */
static LLVMValueRef emit_semi_filter_call(JoinGen *g, LLVMValueRef mask,
                                          LLVMValueRef base) {
  LLVMBuilderRef b = g->builder;
  LLVMTypeRef pointer_type = LLVMPointerType(t_i8(g), 0);
  LLVMTypeRef params[4] = {pointer_type, pointer_type, t_i64(g), t_i64(g)};
  LLVMTypeRef function_type =
      LLVMFunctionType(t_i64(g), params, 4, 0);
  LLVMValueRef function =
      LLVMGetNamedFunction(g->module, "aigen_semi_filter_mask32");
  LLVMValueRef key_base;
  LLVMValueRef key_pointer;
  LLVMValueRef bits_base;
  LLVMValueRef args[4];
  LLVMValueRef member;
  if (function == NULL)
    function = LLVMAddFunction(g->module, "aigen_semi_filter_mask32",
                               function_type);
  key_base = pointer_slot(g, offsetof(aigen_join_io, semi_key), 0);
  key_pointer = LLVMBuildInBoundsGEP2(
      b, t_i32(g), typed(g, key_base, t_i32(g)), &base, 1, "");
  bits_base = pointer_slot(g, offsetof(aigen_join_io, semi_bits), 0);
  args[0] = LLVMBuildBitCast(b, key_pointer, pointer_type, "");
  args[1] = bits_base;
  args[2] = load_i64_field(g, offsetof(aigen_join_io, semi_key_min));
  args[3] = load_i64_field(g, offsetof(aigen_join_io, semi_key_count));
  member = LLVMBuildCall2(b, function_type, function, args, 4, "semi.mask");
  return LLVMBuildAnd(b, mask, member, "");
}

/* Build a 32-row build-predicate mask. Bounded mode clamps out-of-range lanes
 * to row zero and clears their bits; bounds-free mode is used for full blocks
 * where every lane is valid row data. */
static LLVMValueRef column_vector(JoinGen *g, LLVMValueRef base,
                                  LLVMValueRef row, LLVMTypeRef vector_type,
                                  LLVMTypeRef element_type, size_t element_size);
static LLVMValueRef splat_i32_lanes(JoinGen *g, LLVMValueRef value,
                                    unsigned lanes);
static LLVMValueRef emit_build_block_mask(JoinGen *g, LLVMValueRef base,
                                          LLVMValueRef limit, int bounded,
                                          LLVMValueRef zero, LLVMValueRef one) {
  const aigen_predicate *predicates = g->plan->build.predicates;
  const aigen_column *const *columns = g->layout->build_predicates;
  const size_t count = g->layout->build_predicate_count;
  const size_t base_offset = offsetof(aigen_join_io, build_predicate_columns);
  LLVMValueRef mask = c_i64(g, 0);
  int lane;
  if (!bounded && g->plan->build_mask_vec && count > 0) {
    size_t predicate_index;
    int all_i32 = 1;
    for (predicate_index = 0; predicate_index < count; ++predicate_index) {
      if (columns[predicate_index]->type != AIGEN_TYPE_I32) {
        all_i32 = 0;
        break;
      }
    }
    if (all_i32) {
      LLVMTypeRef vector_type = LLVMVectorType(t_i32(g), 16);
      LLVMTypeRef mask_type = LLVMInt16TypeInContext(g->context);
      LLVMValueRef low = c_i64(g, 0xFFFF);
      LLVMValueRef high = c_i64(g, 0xFFFF);
      LLVMValueRef high_base =
          LLVMBuildAdd(g->builder, base, c_i64(g, 16), "");
      for (predicate_index = 0; predicate_index < count; ++predicate_index) {
        LLVMValueRef column_base = pointer_slot(g, base_offset, predicate_index);
        LLVMValueRef bound =
            c_i32(g, (int32_t)predicates[predicate_index].value_int);
        int half;
        for (half = 0; half < 2; ++half) {
          LLVMValueRef row_base = half == 0 ? base : high_base;
          LLVMValueRef values = column_vector(
              g, column_base, row_base, vector_type, t_i32(g), 4);
          LLVMValueRef splat = splat_i32_lanes(g, bound, 16);
          LLVMValueRef cmp;
          LLVMValueRef bits;
          switch (predicates[predicate_index].op) {
          case AIGEN_CMP_LE:
            cmp = LLVMBuildICmp(g->builder, LLVMIntSLE, values, splat, "");
            break;
          case AIGEN_CMP_LT:
            cmp = LLVMBuildICmp(g->builder, LLVMIntSLT, values, splat, "");
            break;
          case AIGEN_CMP_GE:
            cmp = LLVMBuildICmp(g->builder, LLVMIntSGE, values, splat, "");
            break;
          case AIGEN_CMP_GT:
            cmp = LLVMBuildICmp(g->builder, LLVMIntSGT, values, splat, "");
            break;
          default:
            cmp = LLVMBuildICmp(g->builder, LLVMIntEQ, values, splat, "");
            break;
          }
          bits = LLVMBuildZExt(
              g->builder,
              LLVMBuildBitCast(g->builder, cmp, mask_type, ""), t_i64(g), "");
          if (half == 0)
            low = LLVMBuildAnd(g->builder, low, bits, "");
          else
            high = LLVMBuildAnd(g->builder, high, bits, "");
        }
      }
      {
        LLVMValueRef combined = LLVMBuildOr(
            g->builder, low,
            LLVMBuildShl(g->builder, high, c_i64(g, 16), ""), "");
        if (g->plan->semi_filter) {
          if (g->plan->semi_filter_vec)
            combined = emit_semi_filter_call(g, combined, base);
          else
            combined =
                emit_semi_filter_mask(g, combined, base, zero, one);
        }
        return combined;
      }
    }
  }
  for (lane = 0; lane < 32; ++lane) {
    LLVMValueRef raw = LLVMBuildAdd(g->builder, base, c_i64(g, lane), "");
    LLVMValueRef bit;
    if (bounded) {
      LLVMValueRef in_range =
          LLVMBuildICmp(g->builder, LLVMIntULT, raw, limit, "");
      LLVMValueRef safe =
          LLVMBuildSelect(g->builder, in_range, raw, zero, "");
      LLVMValueRef keep = emit_predicates(
          g, safe, predicates, columns, g->layout->build_predicate_rhs, count,
          base_offset);
      bit = keep == NULL
                ? in_range
                : LLVMBuildAnd(g->builder, in_range, keep, "");
      if (g->plan->semi_filter)
        bit = LLVMBuildAnd(g->builder, bit,
                           emit_semi_row(g, safe, zero), "");
    } else {
      bit = emit_predicates(g, raw, predicates, columns,
                            g->layout->build_predicate_rhs, count, base_offset);
      if (bit == NULL)
        bit = one;
      if (g->plan->semi_filter)
        bit = LLVMBuildAnd(g->builder, bit,
                           emit_semi_row(g, raw, zero), "");
    }
    mask = LLVMBuildOr(
        g->builder, mask,
        LLVMBuildShl(g->builder, LLVMBuildZExt(g->builder, bit, t_i64(g), ""),
                     c_i64(g, lane), ""),
        "");
  }
  return mask;
}

/* Load `lanes` contiguous column values starting at `row` as one vector. */
static LLVMValueRef column_vector(JoinGen *g, LLVMValueRef base,
                                  LLVMValueRef row, LLVMTypeRef vector_type,
                                  LLVMTypeRef element_type, size_t element_size) {
  LLVMValueRef offset =
      LLVMBuildMul(g->builder, row, c_i64(g, (int64_t)element_size), "");
  LLVMValueRef pointer =
      LLVMBuildInBoundsGEP2(g->builder, t_i8(g), base, &offset, 1, "");
  LLVMValueRef value = LLVMBuildLoad2(g->builder, vector_type,
                                      typed(g, pointer, vector_type), "");
  LLVMSetAlignment(value, element_size);
  (void)element_type;
  return value;
}

/* Splat a runtime i32 across an 8-lane vector. */
static LLVMValueRef splat_i32_lanes(JoinGen *g, LLVMValueRef value,
                                    unsigned lanes) {
  LLVMTypeRef vector_type = LLVMVectorType(t_i32(g), lanes);
  LLVMValueRef poison = LLVMGetUndef(vector_type);
  LLVMValueRef first = LLVMBuildInsertElement(
      g->builder, poison, value, LLVMConstInt(t_i32(g), 0, 0), "");
  LLVMValueRef mask_values[16];
  unsigned lane;
  for (lane = 0; lane < lanes; ++lane)
    mask_values[lane] = LLVMConstInt(t_i32(g), 0, 0);
  return LLVMBuildShuffleVector(g->builder, first, poison,
                                LLVMConstVector(mask_values, lanes), "");
}

static LLVMValueRef splat_i32(JoinGen *g, LLVMValueRef value) {
  return splat_i32_lanes(g, value, 8);
}

/* Build the 8-lane probe-predicate mask for a full block starting at `base`.
 * All eight rows must be inside the probe range. */
static LLVMValueRef emit_probe_predicate_block_mask(JoinGen *g,
                                                    LLVMValueRef base) {
  const aigen_predicate *predicates = g->plan->probe.predicates;
  const size_t count = g->layout->probe_predicate_count;
  const size_t base_offset = offsetof(aigen_join_io, probe_predicate_columns);
  LLVMValueRef pred_mask = c_i64(g, 0xFF);
  size_t lane;
  if (count == 0)
    return pred_mask;
  {
    LLVMTypeRef vector_type = LLVMVectorType(t_i32(g), 8);
    for (lane = 0; lane < count; ++lane) {
      LLVMValueRef pred_base = pointer_slot(g, base_offset, lane);
      LLVMValueRef values =
          column_vector(g, pred_base, base, vector_type, t_i32(g), 4);
      LLVMValueRef bound = c_i32(g, (int32_t)predicates[lane].value_int);
      LLVMValueRef cmp;
      LLVMValueRef mask_byte;
      LLVMValueRef mask_bits;
      switch (predicates[lane].op) {
      case AIGEN_CMP_LE:
        cmp = LLVMBuildICmp(g->builder, LLVMIntSLE, values,
                            splat_i32(g, bound), "");
        break;
      case AIGEN_CMP_LT:
        cmp = LLVMBuildICmp(g->builder, LLVMIntSLT, values,
                            splat_i32(g, bound), "");
        break;
      case AIGEN_CMP_GE:
        cmp = LLVMBuildICmp(g->builder, LLVMIntSGE, values,
                            splat_i32(g, bound), "");
        break;
      case AIGEN_CMP_GT:
        cmp = LLVMBuildICmp(g->builder, LLVMIntSGT, values,
                            splat_i32(g, bound), "");
        break;
      default:
        cmp = LLVMBuildICmp(g->builder, LLVMIntEQ, values,
                            splat_i32(g, bound), "");
        break;
      }
      mask_byte = LLVMBuildBitCast(g->builder, cmp, t_i8(g), "");
      mask_bits = LLVMBuildZExt(g->builder, mask_byte, t_i64(g), "");
      pred_mask = LLVMBuildAnd(g->builder, pred_mask, mask_bits, "");
    }
  }
  return pred_mask;
}

/* Build the equality and probe-predicate masks for 8 probe rows starting at
 * `base`. Bounded mode clears out-of-range lanes; bounds-free mode uses
 * explicit 8-lane vector compares when all 8 rows are inside probe_high. */
static LLVMValueRef emit_match_block_mask(JoinGen *g, LLVMValueRef base,
                                          LLVMValueRef limit, int bounded,
                                          LLVMValueRef key, LLVMValueRef zero,
                                          LLVMValueRef one,
                                          LLVMValueRef *out_pred_mask) {
  LLVMValueRef key_base =
      pointer_slot(g, offsetof(aigen_join_io, probe_key), 0);
  const aigen_predicate *predicates = g->plan->probe.predicates;
  const aigen_column *const *columns = g->layout->probe_predicates;
  const size_t count = g->layout->probe_predicate_count;
  const size_t base_offset = offsetof(aigen_join_io, probe_predicate_columns);
  LLVMValueRef key32 = LLVMBuildTrunc(g->builder, key, t_i32(g), "");
  LLVMValueRef eq_mask = c_i64(g, 0);
  LLVMValueRef pred_mask = count > 0 ? c_i64(g, 0) : c_i64(g, 0xFF);
  int lane;
  if (!bounded) {
    LLVMTypeRef vector_type = LLVMVectorType(t_i32(g), 8);
    LLVMValueRef keys =
        column_vector(g, key_base, base, vector_type, t_i32(g), 4);
    LLVMValueRef eq_vector =
        LLVMBuildICmp(g->builder, LLVMIntEQ, keys, splat_i32(g, key32), "");
    LLVMValueRef eq_byte =
        LLVMBuildBitCast(g->builder, eq_vector, t_i8(g), "");
    eq_mask = LLVMBuildZExt(g->builder, eq_byte, t_i64(g), "");
    *out_pred_mask = emit_probe_predicate_block_mask(g, base);
    return eq_mask;
  }
  for (lane = 0; lane < 8; ++lane) {
    LLVMValueRef raw = LLVMBuildAdd(g->builder, base, c_i64(g, lane), "");
    LLVMValueRef in_range =
        LLVMBuildICmp(g->builder, LLVMIntULT, raw, limit, "");
    LLVMValueRef row =
        LLVMBuildSelect(g->builder, in_range, raw, zero, "");
    LLVMValueRef eq_bit = LLVMBuildICmp(
        g->builder, LLVMIntEQ, column_value(g, key_base, row, t_i32(g), 4),
        key32, "");
    eq_bit = LLVMBuildAnd(g->builder, in_range, eq_bit, "");
    eq_mask = LLVMBuildOr(
        g->builder, eq_mask,
        LLVMBuildShl(g->builder, LLVMBuildZExt(g->builder, eq_bit, t_i64(g), ""),
                     c_i64(g, lane), ""),
        "");
  }
  if (count > 0) {
    for (lane = 0; lane < 8; ++lane) {
      LLVMValueRef raw = LLVMBuildAdd(g->builder, base, c_i64(g, lane), "");
      LLVMValueRef in_range =
          LLVMBuildICmp(g->builder, LLVMIntULT, raw, limit, "");
      LLVMValueRef row =
          LLVMBuildSelect(g->builder, in_range, raw, zero, "");
      LLVMValueRef pred_bit = emit_predicates(
          g, row, predicates, columns, g->layout->probe_predicate_rhs, count,
          base_offset);
      if (pred_bit == NULL)
        return NULL;
      pred_mask = LLVMBuildOr(
          g->builder, pred_mask,
          LLVMBuildShl(g->builder,
                       LLVMBuildZExt(g->builder, pred_bit, t_i64(g), ""),
                       c_i64(g, lane), ""),
          "");
    }
  }
  (void)one;
  *out_pred_mask = pred_mask;
  return eq_mask;
}

/* Build the less-than mask for `lanes` probe keys starting at `base`. When
 * out_eq_mask is non-NULL, also build the equality mask from the same loaded
 * key vector. */
static LLVMValueRef emit_skip_block_mask(JoinGen *g, LLVMValueRef base,
                                         LLVMValueRef key, unsigned lanes,
                                         LLVMValueRef *out_eq_mask) {
  LLVMValueRef key_base =
      pointer_slot(g, offsetof(aigen_join_io, probe_key), 0);
  LLVMTypeRef vector_type = LLVMVectorType(t_i32(g), lanes);
  LLVMTypeRef mask_type = lanes == 16 ? LLVMInt16TypeInContext(g->context)
                                      : t_i8(g);
  LLVMValueRef keys =
      column_vector(g, key_base, base, vector_type, t_i32(g), 4);
  LLVMValueRef key32 = LLVMBuildTrunc(g->builder, key, t_i32(g), "");
  LLVMValueRef key_vector = splat_i32_lanes(g, key32, lanes);
  LLVMValueRef less =
      LLVMBuildICmp(g->builder, LLVMIntSLT, keys, key_vector, "");
  LLVMValueRef byte = LLVMBuildBitCast(g->builder, less, mask_type, "");
  if (out_eq_mask != NULL) {
    LLVMValueRef equal =
        LLVMBuildICmp(g->builder, LLVMIntEQ, keys, key_vector, "");
    LLVMValueRef eq_byte =
        LLVMBuildBitCast(g->builder, equal, mask_type, "");
    *out_eq_mask = LLVMBuildZExt(g->builder, eq_byte, t_i64(g), "");
  }
  return LLVMBuildZExt(g->builder, byte, t_i64(g), "");
}

/* Runtime filter: set both bits of a key during the build phase. */
static void emit_bloom_set(JoinGen *g, LLVMValueRef key) {
  const uint32_t bits = g->plan->bloom_bits;
  LLVMValueRef bloom = pointer_slot(g, offsetof(aigen_join_io, bloom), 0);
  if (g->plan->blocked_bloom) {
    LLVMValueRef h1 = LLVMBuildAnd(
        g->builder,
        LLVMBuildMul(g->builder, key,
                     c_i64(g, (int64_t)AIGEN_JOIN_HASH_MULT), ""),
        c_i64(g, 0xFFFFFFFFll), "");
    LLVMValueRef h2 = LLVMBuildAnd(
        g->builder,
        LLVMBuildLShr(
            g->builder,
            LLVMBuildMul(g->builder, key, c_i64(g, 2246822519ll), ""),
            c_i64(g, 7), ""),
        c_i64(g, 0xFFFFFFFFll), "");
    LLVMValueRef word_index = LLVMBuildLShr(
        g->builder,
        LLVMBuildAnd(g->builder, h1, c_i64(g, (int64_t)(bits - 1)), ""),
        c_i64(g, 6), "");
    LLVMValueRef mask1 = LLVMBuildShl(
        g->builder, c_i64(g, 1),
        LLVMBuildAnd(g->builder, h1, c_i64(g, 63), ""), "");
    LLVMValueRef mask2 = LLVMBuildShl(
        g->builder, c_i64(g, 1),
        LLVMBuildAnd(g->builder, h2, c_i64(g, 63), ""), "");
    LLVMValueRef mask = LLVMBuildOr(g->builder, mask1, mask2, "");
    LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
        g->builder, t_i64(g), typed(g, bloom, t_i64(g)), &word_index, 1, "");
    LLVMValueRef current = LLVMBuildLoad2(g->builder, t_i64(g), pointer, "");
    LLVMSetAlignment(current, 8);
    LLVMSetAlignment(
        LLVMBuildStore(g->builder,
                       LLVMBuildOr(g->builder, current, mask, ""), pointer),
        8);
    return;
  }
  uint32_t h = 0;
  for (h = 0; h < 2; ++h) {
    LLVMValueRef mixed =
        h == 0 ? LLVMBuildMul(g->builder, key, c_i64(g, (int64_t)AIGEN_JOIN_HASH_MULT), "")
               : LLVMBuildLShr(
                     g->builder,
                     LLVMBuildMul(g->builder, key, c_i64(g, 2246822519ll), ""),
                     c_i64(g, 7), "");
    LLVMValueRef bit = LLVMBuildAnd(
        g->builder, LLVMBuildAnd(g->builder, mixed, c_i64(g, 0xFFFFFFFFll), ""),
        c_i64(g, (int64_t)(bits - 1)), "");
    LLVMValueRef byte_index = LLVMBuildLShr(g->builder, bit, c_i64(g, 3), "");
    LLVMValueRef mask = LLVMBuildShl(
        g->builder, c_i64(g, 1),
        LLVMBuildAnd(g->builder, bit, c_i64(g, 7), ""), "");
    LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
        g->builder, t_i8(g), bloom, &byte_index, 1, "");
    LLVMValueRef current = LLVMBuildLoad2(g->builder, t_i8(g), pointer, "");
    LLVMBuildStore(
        g->builder,
        LLVMBuildTrunc(g->builder,
                       LLVMBuildOr(g->builder,
                                   LLVMBuildZExt(g->builder, current, t_i64(g),
                                                 ""),
                                   mask, ""),
                       t_i8(g), ""),
        pointer);
  }
}

/* `true` when both bits are set: the row may be in the build side. */
static LLVMValueRef emit_bloom_maybe(JoinGen *g, LLVMValueRef key) {
  const uint32_t bits = g->plan->bloom_bits;
  LLVMValueRef bloom = pointer_slot(g, offsetof(aigen_join_io, bloom), 0);
  if (g->plan->blocked_bloom) {
    LLVMValueRef h1 = LLVMBuildAnd(
        g->builder,
        LLVMBuildMul(g->builder, key,
                     c_i64(g, (int64_t)AIGEN_JOIN_HASH_MULT), ""),
        c_i64(g, 0xFFFFFFFFll), "");
    LLVMValueRef h2 = LLVMBuildAnd(
        g->builder,
        LLVMBuildLShr(
            g->builder,
            LLVMBuildMul(g->builder, key, c_i64(g, 2246822519ll), ""),
            c_i64(g, 7), ""),
        c_i64(g, 0xFFFFFFFFll), "");
    LLVMValueRef word_index = LLVMBuildLShr(
        g->builder,
        LLVMBuildAnd(g->builder, h1, c_i64(g, (int64_t)(bits - 1)), ""),
        c_i64(g, 6), "");
    LLVMValueRef mask1 = LLVMBuildShl(
        g->builder, c_i64(g, 1),
        LLVMBuildAnd(g->builder, h1, c_i64(g, 63), ""), "");
    LLVMValueRef mask2 = LLVMBuildShl(
        g->builder, c_i64(g, 1),
        LLVMBuildAnd(g->builder, h2, c_i64(g, 63), ""), "");
    LLVMValueRef mask = LLVMBuildOr(g->builder, mask1, mask2, "");
    LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
        g->builder, t_i64(g), typed(g, bloom, t_i64(g)), &word_index, 1, "");
    LLVMValueRef value = LLVMBuildLoad2(g->builder, t_i64(g), pointer, "");
    LLVMSetAlignment(value, 8);
    return LLVMBuildICmp(
        g->builder, LLVMIntEQ,
        LLVMBuildAnd(g->builder, value, mask, ""), mask, "");
  }
  LLVMValueRef result = NULL;
  uint32_t h = 0;
  for (h = 0; h < 2; ++h) {
    LLVMValueRef mixed =
        h == 0 ? LLVMBuildMul(g->builder, key, c_i64(g, (int64_t)AIGEN_JOIN_HASH_MULT), "")
               : LLVMBuildLShr(
                     g->builder,
                     LLVMBuildMul(g->builder, key, c_i64(g, 2246822519ll), ""),
                     c_i64(g, 7), "");
    LLVMValueRef bit = LLVMBuildAnd(
        g->builder, LLVMBuildAnd(g->builder, mixed, c_i64(g, 0xFFFFFFFFll), ""),
        c_i64(g, (int64_t)(bits - 1)), "");
    LLVMValueRef byte_index = LLVMBuildLShr(g->builder, bit, c_i64(g, 3), "");
    /* Shift *left* by the bit position: shifting right tested only bit 0 and
     * made the filter reject keys it had itself inserted (false negatives are
     * the one error a bloom filter must not have). */
    LLVMValueRef mask = LLVMBuildShl(
        g->builder, c_i64(g, 1),
        LLVMBuildAnd(g->builder, bit, c_i64(g, 7), ""), "");
    LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
        g->builder, t_i8(g), bloom, &byte_index, 1, "");
    LLVMValueRef byte_value = LLVMBuildLoad2(g->builder, t_i8(g), pointer, "");
    LLVMValueRef set = LLVMBuildICmp(
        g->builder, LLVMIntNE,
        LLVMBuildAnd(g->builder,
                     LLVMBuildZExt(g->builder, byte_value, t_i64(g), ""), mask,
                     ""),
        c_i64(g, 0), "");
    result = result == NULL ? set : LLVMBuildAnd(g->builder, result, set, "");
  }
  return result;
}

/* Dense-domain bitmap filter: one bit per key in [min,max]. Exact membership
 * when the admitted range fits bloom_bits; key comparison guards the bit load. */
static void emit_bitmap_set(JoinGen *g, LLVMValueRef key) {
  LLVMBuilderRef b = g->builder;
  const int64_t minimum = g->layout->build_key_min;
  const int64_t maximum = g->layout->build_key_max;
  LLVMValueRef bloom = pointer_slot(g, offsetof(aigen_join_io, bloom), 0);
  LLVMValueRef in_low =
      LLVMBuildICmp(b, LLVMIntSGE, key, c_i64(g, minimum), "");
  LLVMValueRef in_high =
      LLVMBuildICmp(b, LLVMIntSLE, key, c_i64(g, maximum), "");
  LLVMValueRef in_range = LLVMBuildAnd(b, in_low, in_high, "bitmap.range");
  LLVMBasicBlockRef set = LLVMAppendBasicBlockInContext(
      g->context, g->function, "bitmap.set");
  LLVMBasicBlockRef done = LLVMAppendBasicBlockInContext(
      g->context, g->function, "bitmap.set.done");
  LLVMBuildCondBr(b, in_range, set, done);
  LLVMPositionBuilderAtEnd(b, set);
  {
    LLVMValueRef offset =
        LLVMBuildSub(b, key, c_i64(g, minimum), "bitmap.offset");
    LLVMValueRef word = LLVMBuildLShr(b, offset, c_i64(g, 6), "");
    LLVMValueRef mask = LLVMBuildShl(
        b, c_i64(g, 1),
        LLVMBuildAnd(b, offset, c_i64(g, 63), ""), "");
    LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
        b, t_i64(g), typed(g, bloom, t_i64(g)), &word, 1, "");
    LLVMValueRef current = LLVMBuildLoad2(b, t_i64(g), pointer, "");
    LLVMSetAlignment(current, 8);
    LLVMSetAlignment(
        LLVMBuildStore(b, LLVMBuildOr(b, current, mask, ""), pointer), 8);
  }
  LLVMBuildBr(b, done);
  LLVMPositionBuilderAtEnd(b, done);
}

static LLVMValueRef emit_bitmap_maybe(JoinGen *g, LLVMValueRef key) {
  LLVMBuilderRef b = g->builder;
  const int64_t minimum = g->layout->build_key_min;
  const int64_t maximum = g->layout->build_key_max;
  LLVMValueRef bloom = pointer_slot(g, offsetof(aigen_join_io, bloom), 0);
  LLVMValueRef in_low =
      LLVMBuildICmp(b, LLVMIntSGE, key, c_i64(g, minimum), "");
  LLVMValueRef in_high =
      LLVMBuildICmp(b, LLVMIntSLE, key, c_i64(g, maximum), "");
  LLVMValueRef in_range = LLVMBuildAnd(b, in_low, in_high, "bitmap.range");
  LLVMValueRef offset = LLVMBuildSub(b, key, c_i64(g, minimum), "");
  LLVMValueRef safe_offset =
      LLVMBuildSelect(b, in_range, offset, c_i64(g, 0), "");
  LLVMValueRef word = LLVMBuildLShr(b, safe_offset, c_i64(g, 6), "");
  LLVMValueRef mask = LLVMBuildShl(
      b, c_i64(g, 1),
      LLVMBuildAnd(b, safe_offset, c_i64(g, 63), ""), "");
  LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
      b, t_i64(g), typed(g, bloom, t_i64(g)), &word, 1, "");
  LLVMValueRef value = LLVMBuildLoad2(b, t_i64(g), pointer, "");
  LLVMSetAlignment(value, 8);
  LLVMValueRef bit = LLVMBuildICmp(
      b, LLVMIntNE, LLVMBuildAnd(b, value, mask, ""), c_i64(g, 0), "");
  return LLVMBuildAnd(b, in_range, bit, "bitmap.maybe");
}

/* keys[slot] = key (the table stores the i32 key, zero means empty). */
static void emit_store_key(JoinGen *g, LLVMValueRef slot, LLVMValueRef key) {
  LLVMValueRef keys = pointer_slot(g, offsetof(aigen_join_io, keys), 0);
  LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
      g->builder, t_i32(g), typed(g, keys, t_i32(g)), &slot, 1, "");
  LLVMSetAlignment(
      LLVMBuildStore(g->builder, LLVMBuildTrunc(g->builder, key, t_i32(g), ""),
                     pointer),
      4);
}

/* One scan, bounded per-worker storage. Full and EOF drains share the same
 * insert path, preserving each key's original row for carried columns. A full
 * buffer on the final input row still returns to scan.next; it must not be
 * confused with the EOF drain and skip the first tail bucket. */
static int emit_buffered_build(JoinGen *g, LLVMValueRef rows,
                               LLVMBasicBlockRef latch) {
  enum { BUCKETS = 16, WIDTH = 8 };
  LLVMBuilderRef b = g->builder;
  LLVMValueRef zero = c_i64(g, 0);
  LLVMValueRef one = c_i64(g, 1);
  LLVMValueRef keys = LLVMBuildArrayAlloca(
      b, t_i64(g), c_i64(g, BUCKETS * WIDTH), "buffer.keys");
  LLVMValueRef original = LLVMBuildArrayAlloca(
      b, t_i64(g), c_i64(g, BUCKETS * WIDTH), "buffer.rows");
  LLVMValueRef counts =
      LLVMBuildArrayAlloca(b, t_i64(g), c_i64(g, BUCKETS), "buffer.counts");
  LLVMBasicBlockRef init =
      LLVMAppendBasicBlockInContext(g->context, g->function, "buffer.init");
  LLVMBasicBlockRef scan =
      LLVMAppendBasicBlockInContext(g->context, g->function, "buffer.scan");
  LLVMBasicBlockRef pred = LLVMAppendBasicBlockInContext(
      g->context, g->function, "buffer.predicate");
  LLVMBasicBlockRef owner =
      LLVMAppendBasicBlockInContext(g->context, g->function, "buffer.owner");
  LLVMBasicBlockRef append =
      LLVMAppendBasicBlockInContext(g->context, g->function, "buffer.append");
  LLVMBasicBlockRef next = LLVMAppendBasicBlockInContext(
      g->context, g->function, "buffer.scan.next");
  LLVMBasicBlockRef tail =
      LLVMAppendBasicBlockInContext(g->context, g->function, "buffer.tail");
  LLVMBasicBlockRef start = LLVMAppendBasicBlockInContext(
      g->context, g->function, "buffer.drain.start");
  LLVMBasicBlockRef drain =
      LLVMAppendBasicBlockInContext(g->context, g->function, "buffer.drain");
  LLVMBasicBlockRef insert =
      LLVMAppendBasicBlockInContext(g->context, g->function, "buffer.insert");
  LLVMBasicBlockRef drain_next = LLVMAppendBasicBlockInContext(
      g->context, g->function, "buffer.drain.next");
  LLVMBasicBlockRef done = LLVMAppendBasicBlockInContext(
      g->context, g->function, "buffer.drain.done");
  LLVMValueRef run = load_i64_field(g, offsetof(aigen_join_io, run_build));
  LLVMBuildCondBr(b, LLVMBuildICmp(b, LLVMIntNE, run, zero, ""), init, latch);

  LLVMPositionBuilderAtEnd(b, init);
  for (int i = 0; i < BUCKETS; ++i) {
    LLVMValueRef index = c_i64(g, i);
    LLVMBuildStore(b, zero,
                   LLVMBuildInBoundsGEP2(b, t_i64(g), counts, &index, 1, ""));
  }
  LLVMBuildBr(b, scan);

  LLVMPositionBuilderAtEnd(b, scan);
  LLVMValueRef row = LLVMBuildPhi(b, t_i64(g), "buffer.row");
  LLVMAddIncoming(row, &zero, &init, 1);
  LLVMBuildCondBr(b, LLVMBuildICmp(b, LLVMIntULT, row, rows, ""), pred, tail);

  LLVMPositionBuilderAtEnd(b, pred);
  LLVMValueRef keep = emit_predicates(
      g, row, g->plan->build.predicates, g->layout->build_predicates,
      g->layout->build_predicate_rhs, g->layout->build_predicate_count,
      offsetof(aigen_join_io, build_predicate_columns));
  if (keep != NULL)
    LLVMBuildCondBr(b, keep, owner, next);
  else
    LLVMBuildBr(b, owner);

  LLVMPositionBuilderAtEnd(b, owner);
  LLVMValueRef key = LLVMBuildSExt(
      b,
      column_value(g, pointer_slot(g, offsetof(aigen_join_io, build_key), 0),
                   row, t_i32(g), 4),
      t_i64(g), "");
  LLVMValueRef slot = emit_slot_for(g, key);
  LLVMValueRef mine = LLVMBuildICmp(
      b, LLVMIntEQ,
      LLVMBuildLShr(b, slot, c_i64(g, g->plan->slot_partition_shift), ""),
      load_i64_field(g, offsetof(aigen_join_io, partition_index)), "");
  LLVMBuildCondBr(b, mine, append, next);

  LLVMPositionBuilderAtEnd(b, append);
  LLVMValueRef bucket = LLVMBuildAnd(
      b,
      LLVMBuildLShr(b, slot, c_i64(g, g->plan->slot_partition_shift - 4), ""),
      c_i64(g, BUCKETS - 1), "buffer.bucket");
  LLVMValueRef count_pointer =
      LLVMBuildInBoundsGEP2(b, t_i64(g), counts, &bucket, 1, "");
  LLVMValueRef count = LLVMBuildLoad2(b, t_i64(g), count_pointer, "");
  LLVMValueRef offset =
      LLVMBuildAdd(b, LLVMBuildMul(b, bucket, c_i64(g, WIDTH), ""), count, "");
  LLVMBuildStore(b, key,
                 LLVMBuildInBoundsGEP2(b, t_i64(g), keys, &offset, 1, ""));
  LLVMBuildStore(b, row,
                 LLVMBuildInBoundsGEP2(b, t_i64(g), original, &offset, 1, ""));
  LLVMValueRef filled = LLVMBuildAdd(b, count, one, "");
  LLVMBuildStore(b, filled, count_pointer);
  LLVMBuildCondBr(b, LLVMBuildICmp(b, LLVMIntEQ, filled, c_i64(g, WIDTH), ""),
                  start, next);

  LLVMPositionBuilderAtEnd(b, next);
  LLVMValueRef following = LLVMBuildAdd(b, row, one, "buffer.row.next");
  LLVMAddIncoming(row, &following, &next, 1);
  LLVMBuildBr(b, scan);

  LLVMPositionBuilderAtEnd(b, tail);
  LLVMValueRef tail_bucket = LLVMBuildPhi(b, t_i64(g), "buffer.tail.bucket");
  LLVMAddIncoming(tail_bucket, &zero, &scan, 1);
  LLVMBuildCondBr(
      b, LLVMBuildICmp(b, LLVMIntULT, tail_bucket, c_i64(g, BUCKETS), ""),
      start, latch);

  LLVMPositionBuilderAtEnd(b, start);
  LLVMValueRef active = LLVMBuildPhi(b, t_i64(g), "buffer.active");
  LLVMAddIncoming(active, &bucket, &append, 1);
  LLVMAddIncoming(active, &tail_bucket, &tail, 1);
  LLVMValueRef is_tail =
      LLVMBuildPhi(b, LLVMInt1TypeInContext(g->context), "buffer.is.tail");
  LLVMValueRef no = LLVMConstInt(LLVMInt1TypeInContext(g->context), 0, 0);
  LLVMValueRef yes = LLVMConstInt(LLVMInt1TypeInContext(g->context), 1, 0);
  LLVMAddIncoming(is_tail, &no, &append, 1);
  LLVMAddIncoming(is_tail, &yes, &tail, 1);
  LLVMValueRef active_pointer =
      LLVMBuildInBoundsGEP2(b, t_i64(g), counts, &active, 1, "");
  LLVMValueRef length = LLVMBuildLoad2(b, t_i64(g), active_pointer, "");
  LLVMBuildBr(b, drain);

  LLVMPositionBuilderAtEnd(b, drain);
  LLVMValueRef position = LLVMBuildPhi(b, t_i64(g), "buffer.position");
  LLVMAddIncoming(position, &zero, &start, 1);
  LLVMBuildCondBr(b, LLVMBuildICmp(b, LLVMIntULT, position, length, ""), insert,
                  done);

  LLVMPositionBuilderAtEnd(b, insert);
  LLVMValueRef buffered_offset = LLVMBuildAdd(
      b, LLVMBuildMul(b, active, c_i64(g, WIDTH), ""), position, "");
  LLVMValueRef buffered_key = LLVMBuildLoad2(
      b, t_i64(g),
      LLVMBuildInBoundsGEP2(b, t_i64(g), keys, &buffered_offset, 1, ""),
      "buffer.key");
  LLVMValueRef buffered_row = LLVMBuildLoad2(
      b, t_i64(g),
      LLVMBuildInBoundsGEP2(b, t_i64(g), original, &buffered_offset, 1, ""),
      "buffer.original.row");
  LLVMBasicBlockRef empty;
  LLVMBasicBlockRef occupied;
  LLVMValueRef target;
  if (!emit_probe_chain(g, buffered_key, &empty, &occupied, &target))
    return 0;
  LLVMPositionBuilderAtEnd(b, empty);
  emit_store_key(g, target, buffered_key);
  for (size_t i = 0; i < g->layout->carried_count; ++i) {
    LLVMValueRef value = column_value(
        g, pointer_slot(g, offsetof(aigen_join_io, carried_columns), i),
        buffered_row, t_i32(g), 4);
    LLVMValueRef linear = LLVMBuildAdd(
        b, LLVMBuildMul(b, target, c_i64(g, AIGEN_JOIN_MAX_CARRIED), ""),
        c_i64(g, (int64_t)i), "");
    LLVMValueRef carried = typed(
        g, pointer_slot(g, offsetof(aigen_join_io, carried), 0), t_i32(g));
    LLVMSetAlignment(LLVMBuildStore(b, value,
                                    LLVMBuildInBoundsGEP2(b, t_i32(g), carried,
                                                          &linear, 1, "")),
                     4);
  }
  LLVMBuildBr(b, drain_next);
  LLVMPositionBuilderAtEnd(b, occupied);
  LLVMBuildBr(b, drain_next);

  LLVMPositionBuilderAtEnd(b, drain_next);
  LLVMValueRef next_position = LLVMBuildAdd(b, position, one, "");
  LLVMAddIncoming(position, &next_position, &drain_next, 1);
  LLVMBuildBr(b, drain);

  LLVMPositionBuilderAtEnd(b, done);
  LLVMBuildStore(b, zero, active_pointer);
  LLVMValueRef next_tail = LLVMBuildAdd(b, active, one, "");
  LLVMAddIncoming(tail_bucket, &next_tail, &done, 1);
  LLVMBuildCondBr(b, is_tail, tail, next);
  return 1;
}

/* Binary search over a sorted probe key column: lower_bound when upper=0
 * (first key >= target), upper_bound when upper=1 (first key > target). */
static LLVMValueRef emit_probe_bound(JoinGen *g, LLVMValueRef keys_base,
                                     LLVMValueRef rows, LLVMValueRef target,
                                     int upper, const char *name) {
  LLVMBuilderRef b = g->builder;
  LLVMValueRef lo_slot = LLVMBuildAlloca(b, t_i64(g), "bound.lo");
  LLVMValueRef hi_slot = LLVMBuildAlloca(b, t_i64(g), "bound.hi");
  LLVMBasicBlockRef loop = LLVMAppendBasicBlockInContext(
      g->context, g->function, "bound.loop");
  LLVMBasicBlockRef body = LLVMAppendBasicBlockInContext(
      g->context, g->function, "bound.body");
  LLVMBasicBlockRef done = LLVMAppendBasicBlockInContext(
      g->context, g->function, "bound.done");
  LLVMSetAlignment(LLVMBuildStore(b, c_i64(g, 0), lo_slot), 8);
  LLVMSetAlignment(LLVMBuildStore(b, rows, hi_slot), 8);
  LLVMBuildBr(b, loop);
  LLVMPositionBuilderAtEnd(b, loop);
  {
    LLVMValueRef lo = LLVMBuildLoad2(b, t_i64(g), lo_slot, "");
    LLVMValueRef hi = LLVMBuildLoad2(b, t_i64(g), hi_slot, "");
    LLVMSetAlignment(lo, 8);
    LLVMSetAlignment(hi, 8);
    LLVMValueRef more =
        LLVMBuildICmp(b, LLVMIntULT, lo, hi, "bound.more");
    LLVMBuildCondBr(b, more, body, done);
    LLVMPositionBuilderAtEnd(b, body);
    {
      LLVMValueRef middle =
          LLVMBuildLShr(b, LLVMBuildAdd(b, lo, hi, ""), c_i64(g, 1), "");
      LLVMValueRef middle_key = LLVMBuildSExt(
          b, column_value(g, keys_base, middle, t_i32(g), 4), t_i64(g), "");
      LLVMValueRef take_left =
          upper ? LLVMBuildICmp(b, LLVMIntSLE, middle_key, target, "")
                : LLVMBuildICmp(b, LLVMIntSLT, middle_key, target, "");
      LLVMValueRef next_lo =
          LLVMBuildSelect(b, take_left,
                          LLVMBuildAdd(b, middle, c_i64(g, 1), ""), lo, "");
      LLVMValueRef next_hi = LLVMBuildSelect(b, take_left, hi, middle, "");
      LLVMSetAlignment(LLVMBuildStore(b, next_lo, lo_slot), 8);
      LLVMSetAlignment(LLVMBuildStore(b, next_hi, hi_slot), 8);
      LLVMBuildBr(b, loop);
    }
  }
  LLVMPositionBuilderAtEnd(b, done);
  (void)name;
  {
    LLVMValueRef result = LLVMBuildLoad2(b, t_i64(g), lo_slot, "");
    LLVMSetAlignment(result, 8);
    return result;
  }
}

/* Sorted merge join: both inputs are ordered on the join key, so one pass over
 * build and probe emits dense groups in ascending key order with no hash table.
 * The reference emits a group for every passing build row even when no probe row
 * matches, so this path preserves that semantics with count zero. */
static int emit_sorted_merge(JoinGen *g, LLVMValueRef zero, LLVMValueRef one,
                             LLVMValueRef build_rows, LLVMValueRef probe_rows) {
  LLVMBuilderRef b = g->builder;
  const int fused = g->plan->fused_skip_match && g->plan->match_mask &&
                    g->plan->skip_mask && g->plan->wide_skip;
  const int block_pass = g->plan->block_pass_buffer && fused &&
                         g->plan->build_mask && g->plan->build_mask_fast;
  LLVMBasicBlockRef skipped = LLVMAppendBasicBlockInContext(
      g->context, g->function, "merge.skipped");
  LLVMBasicBlockRef start = LLVMAppendBasicBlockInContext(
      g->context, g->function, "merge.start");
  LLVMBasicBlockRef build_loop = LLVMAppendBasicBlockInContext(
      g->context, g->function, "merge.build.loop");
  LLVMBasicBlockRef build_body = LLVMAppendBasicBlockInContext(
      g->context, g->function, "merge.build.body");
  LLVMBasicBlockRef build_key = LLVMAppendBasicBlockInContext(
      g->context, g->function, "merge.build.key");
  LLVMBasicBlockRef build_nonzero = LLVMAppendBasicBlockInContext(
      g->context, g->function, "merge.build.nonzero");
  LLVMBasicBlockRef build_next = LLVMAppendBasicBlockInContext(
      g->context, g->function, "merge.build.next");
  LLVMBasicBlockRef mask_loop = NULL;
  LLVMBasicBlockRef mask_body = NULL;
  LLVMBasicBlockRef mask_advance = NULL;
  LLVMBasicBlockRef mask_full = NULL;
  LLVMBasicBlockRef mask_full_end = NULL;
  LLVMBasicBlockRef mask_tail = NULL;
  LLVMBasicBlockRef mask_tail_lane = NULL;
  if (g->plan->build_mask) {
    mask_loop = LLVMAppendBasicBlockInContext(g->context, g->function,
                                              "merge.mask.loop");
    mask_body = LLVMAppendBasicBlockInContext(g->context, g->function,
                                              "merge.mask.body");
    mask_advance = LLVMAppendBasicBlockInContext(g->context, g->function,
                                                 "merge.mask.advance");
    if (g->plan->build_mask_fast) {
      mask_full = LLVMAppendBasicBlockInContext(g->context, g->function,
                                                "merge.mask.full");
      mask_tail = LLVMAppendBasicBlockInContext(g->context, g->function,
                                                "merge.mask.tail");
      mask_tail_lane = LLVMAppendBasicBlockInContext(
          g->context, g->function, "merge.mask.tail.lane");
    }
  }
  const int skip_block =
      !g->plan->skip_mask && g->plan->probe_skip_block >= 2;
  LLVMBasicBlockRef probe_skip = NULL;
  LLVMBasicBlockRef probe_skip_check = NULL;
  LLVMBasicBlockRef probe_skip_step = NULL;
  LLVMBasicBlockRef probe_block_loop = NULL;
  LLVMBasicBlockRef probe_block_check = NULL;
  LLVMBasicBlockRef probe_binary = NULL;
  LLVMValueRef probe_block_p = NULL;
  LLVMBasicBlockRef skip_mask_loop = NULL;
  LLVMBasicBlockRef skip_mask_choose = NULL;
  LLVMBasicBlockRef skip_mask_full = NULL;
  LLVMBasicBlockRef skip_mask_tail = NULL;
  LLVMBasicBlockRef skip_tail_loop = NULL;
  LLVMBasicBlockRef skip_tail_check = NULL;
  LLVMBasicBlockRef skip_tail_step = NULL;
  LLVMBasicBlockRef skip_exit = NULL;
  if (g->plan->skip_mask) {
    skip_mask_loop = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.skip.mask.loop");
    skip_mask_choose = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.skip.mask.choose");
    skip_mask_full = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.skip.mask.full");
    skip_mask_tail = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.skip.mask.tail");
    skip_tail_loop = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.skip.tail.loop");
    skip_tail_check = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.skip.tail.check");
    skip_tail_step = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.skip.tail.step");
    skip_exit = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.skip.exit");
  } else {
    probe_skip = LLVMAppendBasicBlockInContext(g->context, g->function,
                                               "merge.skip");
    probe_skip_check = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.skip.check");
    probe_skip_step = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.skip.step");
    if (skip_block) {
      probe_block_loop = LLVMAppendBasicBlockInContext(
          g->context, g->function, "merge.skip.block.loop");
      probe_block_check = LLVMAppendBasicBlockInContext(
          g->context, g->function, "merge.skip.block.check");
      if (g->plan->probe_skip_binary)
        probe_binary = LLVMAppendBasicBlockInContext(
            g->context, g->function, "merge.skip.binary");
    }
  }
  LLVMBasicBlockRef init = LLVMAppendBasicBlockInContext(
      g->context, g->function, "merge.init");
  LLVMBasicBlockRef match_loop = NULL;
  LLVMBasicBlockRef match_check = NULL;
  LLVMBasicBlockRef match_pred = NULL;
  LLVMBasicBlockRef match_accum = NULL;
  LLVMBasicBlockRef match_next = NULL;
  LLVMBasicBlockRef mask_match_loop = NULL;
  LLVMBasicBlockRef mask_match_choose = NULL;
  LLVMBasicBlockRef mask_match_full = NULL;
  LLVMBasicBlockRef mask_match_tail = NULL;
  LLVMBasicBlockRef mask_match_ready = NULL;
  LLVMBasicBlockRef mask_pass_loop = NULL;
  LLVMBasicBlockRef mask_match_advance = NULL;
  LLVMBasicBlockRef fused_pred = NULL;
  LLVMBasicBlockRef fused_pass_loop = NULL;
  LLVMBasicBlockRef fused_buffer = NULL;
  LLVMBasicBlockRef fused_advance = NULL;
  LLVMBasicBlockRef pass_flush_outer = NULL;
  LLVMBasicBlockRef pass_flush_entry = NULL;
  LLVMBasicBlockRef pass_flush_bits = NULL;
  LLVMBasicBlockRef pass_flush_next = NULL;
  LLVMBasicBlockRef pass_flush_done = NULL;
  if (g->plan->match_mask) {
    mask_match_loop = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.match.mask.loop");
    mask_match_choose = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.match.mask.choose");
    mask_match_full = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.match.mask.full");
    mask_match_tail = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.match.mask.tail");
    mask_match_ready = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.match.mask.ready");
    mask_pass_loop = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.match.pass");
    mask_match_advance = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.match.mask.advance");
    if (fused) {
      fused_pred = LLVMAppendBasicBlockInContext(
          g->context, g->function, "merge.fused.pred");
      if (block_pass) {
        fused_buffer = LLVMAppendBasicBlockInContext(
            g->context, g->function, "merge.fused.buffer");
        pass_flush_outer = LLVMAppendBasicBlockInContext(
            g->context, g->function, "merge.pass.flush.outer");
        pass_flush_entry = LLVMAppendBasicBlockInContext(
            g->context, g->function, "merge.pass.flush.entry");
        pass_flush_bits = LLVMAppendBasicBlockInContext(
            g->context, g->function, "merge.pass.flush.bits");
        pass_flush_next = LLVMAppendBasicBlockInContext(
            g->context, g->function, "merge.pass.flush.next");
        pass_flush_done = LLVMAppendBasicBlockInContext(
            g->context, g->function, "merge.pass.flush.done");
      } else {
        fused_pass_loop = LLVMAppendBasicBlockInContext(
            g->context, g->function, "merge.fused.pass");
      }
      fused_advance = LLVMAppendBasicBlockInContext(
          g->context, g->function, "merge.fused.advance");
    }
  } else {
    match_loop = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.match.loop");
    match_check = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.match.check");
    match_pred = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.match.pred");
    match_accum = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.match.accum");
    match_next = LLVMAppendBasicBlockInContext(
        g->context, g->function, "merge.match.next");
  }
  LLVMBasicBlockRef match_done = LLVMAppendBasicBlockInContext(
      g->context, g->function, "merge.match.done");
  LLVMBasicBlockRef done = LLVMAppendBasicBlockInContext(
      g->context, g->function, "merge.done");
  LLVMBasicBlockRef bounds = LLVMAppendBasicBlockInContext(
      g->context, g->function, "merge.bounds");
  LLVMBasicBlockRef bounds_keys = LLVMAppendBasicBlockInContext(
      g->context, g->function, "merge.bounds.keys");
  LLVMValueRef pi_slot = LLVMBuildAlloca(b, t_i64(g), "merge.pi.slot");
  LLVMValueRef out_slot = LLVMBuildAlloca(b, t_i64(g), "merge.out.slot");
  LLVMValueRef accum_sums[AIGEN_JOIN_MAX_AGGS] = {0};
  LLVMValueRef accum_count = NULL;
  if (g->plan->defer_group_accum) {
    LLVMTypeRef count_type = g->plan->compact_counts ? t_i32(g) : t_i64(g);
    size_t aggregate_index;
    for (aggregate_index = 0;
         aggregate_index < g->plan->aggregate_count; ++aggregate_index)
      accum_sums[aggregate_index] =
          LLVMBuildAlloca(b, t_f64(g), "merge.group.sum");
    accum_count = LLVMBuildAlloca(b, count_type, "merge.group.count");
  }
  LLVMValueRef pass_out_buf = NULL;
  LLVMValueRef pass_p_buf = NULL;
  LLVMValueRef pass_mask_buf = NULL;
  LLVMValueRef pass_count_slot = NULL;
  LLVMValueRef flush_idx = NULL;
  if (block_pass) {
    LLVMTypeRef array_type = LLVMArrayType(t_i64(g), 32);
    pass_out_buf = LLVMBuildAlloca(b, array_type, "merge.pass.out.buf");
    pass_p_buf = LLVMBuildAlloca(b, array_type, "merge.pass.p.buf");
    pass_mask_buf = LLVMBuildAlloca(b, array_type, "merge.pass.mask.buf");
    pass_count_slot = LLVMBuildAlloca(b, t_i64(g), "merge.pass.count");
  }
  LLVMValueRef b_begin = NULL;
  LLVMValueRef b_end = NULL;
  LLVMValueRef probe_high = NULL;
  LLVMBasicBlockRef bounds_end = NULL;
  LLVMValueRef run_build =
      load_i64_field(g, offsetof(aigen_join_io, run_build));
  LLVMValueRef run_probe =
      load_i64_field(g, offsetof(aigen_join_io, run_probe));
  LLVMValueRef active = LLVMBuildAnd(
      b, LLVMBuildICmp(b, LLVMIntNE, run_build, zero, ""),
      LLVMBuildICmp(b, LLVMIntNE, run_probe, zero, ""), "merge.active");
  LLVMValueRef keys_base = pointer_slot(g, offsetof(aigen_join_io, keys), 0);
  LLVMValueRef sums_base = pointer_slot(g, offsetof(aigen_join_io, sums), 0);
  LLVMValueRef carried_base =
      pointer_slot(g, offsetof(aigen_join_io, carried), 0);
  LLVMValueRef build_key_base =
      pointer_slot(g, offsetof(aigen_join_io, build_key), 0);
  LLVMValueRef probe_key_base =
      pointer_slot(g, offsetof(aigen_join_io, probe_key), 0);
  LLVMValueRef stride_value =
      c_i64(g, (int64_t)aigen_join_sums_stride(g->plan));
  LLVMValueRef bi = NULL;
  LLVMValueRef key = NULL;
  LLVMValueRef p = NULL;
  LLVMValueRef m = NULL;
  LLVMValueRef mask_loop_p = NULL;
  LLVMValueRef mask_eq_value = NULL;
  LLVMValueRef mask_exit_value = NULL;
  LLVMValueRef current_row = NULL;
  LLVMValueRef current_mask = NULL;
  LLVMValueRef cleared_mask = NULL;
  LLVMValueRef mask_full_value = NULL;
  LLVMValueRef mask_tail_value = NULL;
  LLVMValueRef skip_full_next = NULL;
  LLVMValueRef skip_tail_p = NULL;
  LLVMValueRef fused_fast_cond = NULL;
  LLVMValueRef fused_eq8_edge = NULL;
  LLVMValueRef fused_use = NULL;
  LLVMValueRef fused_eq8 = NULL;
  LLVMValueRef fused_match_end = NULL;

  LLVMBuildCondBr(b, active, start, skipped);

  LLVMPositionBuilderAtEnd(b, skipped);
  LLVMSetAlignment(
      LLVMBuildStore(b, zero,
                     typed(g, field(g, offsetof(aigen_join_io, groups_seen)),
                           t_i64(g))),
      8);
  LLVMBuildRetVoid(b);

  LLVMPositionBuilderAtEnd(b, start);
  LLVMSetAlignment(LLVMBuildStore(b, zero, pi_slot), 8);
  LLVMSetAlignment(LLVMBuildStore(b, zero, out_slot), 8);
  if (g->plan->partition_count > 1) {
    const int64_t partitions = (int64_t)g->plan->partition_count;
    LLVMValueRef index = LLVMBuildLoad2(
        b, t_i64(g),
        typed(g, field(g, offsetof(aigen_join_io, partition_index)), t_i64(g)),
        "merge.partition");
    LLVMSetAlignment(index, 8);
    b_begin = LLVMBuildUDiv(
        b, LLVMBuildMul(b, build_rows, index, ""), c_i64(g, partitions),
        "merge.begin");
    b_end = LLVMBuildUDiv(
        b, LLVMBuildMul(b, build_rows,
                        LLVMBuildAdd(b, index, one, ""), ""),
        c_i64(g, partitions), "merge.end");
  } else {
    b_begin = zero;
    b_end = build_rows;
  }
  LLVMBuildBr(b, bounds);

  LLVMPositionBuilderAtEnd(b, bounds);
  {
    LLVMValueRef has_rows =
        LLVMBuildICmp(b, LLVMIntULT, b_begin, b_end, "merge.has.rows");
    LLVMBuildCondBr(b, has_rows, bounds_keys, done);
  }

  LLVMPositionBuilderAtEnd(b, bounds_keys);
  {
    LLVMValueRef pi_start = zero;
    if (g->plan->partition_count > 1) {
      LLVMValueRef raw_first = LLVMBuildSExt(
          b, column_value(g, build_key_base, b_begin, t_i32(g), 4),
          t_i64(g), "merge.raw.first");
      LLVMValueRef last_row =
          LLVMBuildSub(b, b_end, one, "merge.raw.last.row");
      LLVMValueRef raw_last = LLVMBuildSExt(
          b, column_value(g, build_key_base, last_row, t_i32(g), 4),
          t_i64(g), "merge.raw.last");
      pi_start = emit_probe_bound(g, probe_key_base, probe_rows, raw_first,
                                  0, "merge.probe.lo");
      probe_high = emit_probe_bound(g, probe_key_base, probe_rows, raw_last,
                                    1, "merge.probe.hi");
    } else {
      probe_high = probe_rows;
    }
    LLVMSetAlignment(LLVMBuildStore(b, pi_start, pi_slot), 8);
    bounds_end = LLVMGetInsertBlock(b);
    LLVMBuildBr(b, build_loop);
  }

  LLVMPositionBuilderAtEnd(b, build_loop);
  {
    bi = LLVMBuildPhi(b, t_i64(g), "merge.bi");
    LLVMValueRef more =
        LLVMBuildICmp(b, LLVMIntULT, bi, b_end, "merge.build.more");
    LLVMBuildCondBr(b, more, build_body, done);

    LLVMPositionBuilderAtEnd(b, build_body);
    if (g->plan->build_mask) {
      LLVMValueRef mask = NULL;
      if (g->plan->build_mask_fast) {
        LLVMValueRef remaining = LLVMBuildSub(b, b_end, bi, "");
        LLVMValueRef full =
            LLVMBuildICmp(b, LLVMIntUGE, remaining, c_i64(g, 32), "");
        LLVMBuildCondBr(b, full, mask_full, mask_tail);

        LLVMPositionBuilderAtEnd(b, mask_full);
        if (block_pass)
          LLVMSetAlignment(
              LLVMBuildStore(b, zero, pass_count_slot), 8);
        mask_full_value = emit_build_block_mask(g, bi, NULL, 0, zero, one);
        mask_full_end = LLVMGetInsertBlock(b);
        LLVMBuildBr(b, mask_loop);

        LLVMPositionBuilderAtEnd(b, mask_tail);
        if (block_pass)
          LLVMSetAlignment(
              LLVMBuildStore(b, zero, pass_count_slot), 8);
        LLVMBuildBr(b, mask_tail_lane);

        LLVMPositionBuilderAtEnd(b, mask_tail_lane);
        {
          LLVMValueRef lane_index =
              LLVMBuildPhi(b, t_i64(g), "merge.tail.k");
          LLVMValueRef tail_mask =
              LLVMBuildPhi(b, t_i64(g), "merge.tail.mask");
          LLVMValueRef raw = LLVMBuildAdd(b, bi, lane_index, "");
          LLVMValueRef in_range =
              LLVMBuildICmp(b, LLVMIntULT, raw, b_end, "");
          LLVMValueRef safe =
              LLVMBuildSelect(b, in_range, raw, zero, "");
          LLVMValueRef keep = emit_predicates(
              g, safe, g->plan->build.predicates,
              g->layout->build_predicates, g->layout->build_predicate_rhs,
              g->layout->build_predicate_count,
              offsetof(aigen_join_io, build_predicate_columns));
          LLVMValueRef bit = keep == NULL
                                 ? in_range
                                 : LLVMBuildAnd(b, in_range, keep, "");
          if (g->plan->semi_filter)
            bit = LLVMBuildAnd(b, bit, emit_semi_row(g, safe, zero), "");
          mask_tail_value = LLVMBuildOr(
              b, tail_mask,
              LLVMBuildShl(b, LLVMBuildZExt(b, bit, t_i64(g), ""),
                           lane_index, ""),
              "");
          LLVMValueRef next_k = LLVMBuildAdd(b, lane_index, one, "");
          LLVMValueRef more =
              LLVMBuildICmp(b, LLVMIntULT, next_k, c_i64(g, 32), "");
          LLVMBuildCondBr(b, more, mask_tail_lane, mask_loop);
          LLVMAddIncoming(lane_index, &zero, &mask_tail, 1);
          LLVMAddIncoming(lane_index, &next_k, &mask_tail_lane, 1);
          LLVMAddIncoming(tail_mask, &zero, &mask_tail, 1);
          LLVMAddIncoming(tail_mask, &mask_tail_value, &mask_tail_lane, 1);
        }
      } else {
        mask = c_i64(g, 0);
        int lane;
        for (lane = 0; lane < 32; ++lane) {
          LLVMValueRef raw =
              LLVMBuildAdd(b, bi, c_i64(g, lane), "merge.mask.lane");
          LLVMValueRef in_range =
              LLVMBuildICmp(b, LLVMIntULT, raw, b_end, "");
          LLVMValueRef safe = LLVMBuildSelect(b, in_range, raw, zero, "");
          LLVMValueRef keep = NULL;
          LLVMValueRef bit;
          if (g->layout->build_predicate_count > 0)
            keep = emit_predicates(
                g, safe, g->plan->build.predicates,
                g->layout->build_predicates, g->layout->build_predicate_rhs,
                g->layout->build_predicate_count,
                offsetof(aigen_join_io, build_predicate_columns));
          bit = keep == NULL ? in_range
                             : LLVMBuildAnd(b, in_range, keep, "");
          if (g->plan->semi_filter)
            bit = LLVMBuildAnd(b, bit, emit_semi_row(g, safe, zero), "");
          mask = LLVMBuildOr(
              b, mask,
              LLVMBuildShl(b, LLVMBuildZExt(b, bit, t_i64(g), ""),
                           c_i64(g, lane), ""),
              "");
        }
        LLVMBuildBr(b, mask_loop);
      }

      LLVMPositionBuilderAtEnd(b, mask_loop);
      current_mask = LLVMBuildPhi(b, t_i64(g), "merge.mask");
      {
        LLVMValueRef any =
            LLVMBuildICmp(b, LLVMIntNE, current_mask, zero, "");
        LLVMBuildCondBr(b, any, mask_body, mask_advance);
        if (g->plan->build_mask_fast) {
          LLVMAddIncoming(current_mask, &mask_full_value, &mask_full_end, 1);
          LLVMAddIncoming(current_mask, &mask_tail_value, &mask_tail_lane, 1);
        } else {
          LLVMAddIncoming(current_mask, &mask, &build_body, 1);
        }
      }

      LLVMPositionBuilderAtEnd(b, mask_body);
      {
        LLVMValueRef bit = emit_cttz_i64(g, current_mask);
        cleared_mask = LLVMBuildAnd(
            b, current_mask,
            LLVMBuildSub(b, current_mask, one, ""), "merge.mask.cleared");
        current_row = LLVMBuildAdd(b, bi, bit, "merge.mask.row");
        LLVMBuildBr(b, build_key);
      }

      LLVMPositionBuilderAtEnd(b, mask_advance);
      if (block_pass) {
        LLVMTypeRef array_type = LLVMArrayType(t_i64(g), 32);
        LLVMValueRef flush_count;
        LLVMValueRef flush_p;
        LLVMValueRef flush_out;
        LLVMValueRef flush_mask;
        LLVMValueRef flush_bits;
        LLVMValueRef flush_next_bits;
        LLVMValueRef flush_idx_next;
        LLVMBuildBr(b, pass_flush_outer);
        LLVMPositionBuilderAtEnd(b, pass_flush_outer);
        flush_idx = LLVMBuildPhi(b, t_i64(g), "merge.pass.flush.idx");
        flush_count = LLVMBuildLoad2(b, t_i64(g), pass_count_slot, "");
        LLVMSetAlignment(flush_count, 8);
        {
          LLVMValueRef more = LLVMBuildICmp(
              b, LLVMIntULT, flush_idx, flush_count, "");
          LLVMBuildCondBr(b, more, pass_flush_entry, pass_flush_done);
        }
        LLVMPositionBuilderAtEnd(b, pass_flush_entry);
        {
          LLVMValueRef indices[2] = {zero, flush_idx};
          LLVMValueRef out_ptr = LLVMBuildInBoundsGEP2(
              b, array_type, pass_out_buf, indices, 2, "");
          LLVMValueRef p_ptr = LLVMBuildInBoundsGEP2(
              b, array_type, pass_p_buf, indices, 2, "");
          LLVMValueRef mask_ptr = LLVMBuildInBoundsGEP2(
              b, array_type, pass_mask_buf, indices, 2, "");
          flush_out = LLVMBuildLoad2(b, t_i64(g), out_ptr, "");
          flush_p = LLVMBuildLoad2(b, t_i64(g), p_ptr, "");
          flush_mask = LLVMBuildLoad2(b, t_i64(g), mask_ptr, "");
          LLVMSetAlignment(flush_out, 8);
          LLVMSetAlignment(flush_p, 8);
          LLVMSetAlignment(flush_mask, 8);
          LLVMBuildBr(b, pass_flush_bits);
        }
        LLVMPositionBuilderAtEnd(b, pass_flush_bits);
        {
          LLVMValueRef bit;
          LLVMValueRef row;
          LLVMValueRef more_bits;
          flush_bits = LLVMBuildPhi(b, t_i64(g), "merge.pass.flush.bits");
          bit = emit_cttz_i64(g, flush_bits);
          row = LLVMBuildAdd(b, flush_p, bit, "merge.pass.flush.row");
          flush_next_bits = LLVMBuildAnd(
              b, flush_bits, LLVMBuildSub(b, flush_bits, one, ""), "");
          more_bits =
              LLVMBuildICmp(b, LLVMIntNE, flush_next_bits, zero, "");
          if (!emit_group_row(g, row, flush_out, stride_value, accum_sums,
                              accum_count))
            return 0;
          LLVMBuildCondBr(b, more_bits, pass_flush_bits, pass_flush_next);
          LLVMAddIncoming(flush_bits, &flush_mask, &pass_flush_entry, 1);
          LLVMAddIncoming(flush_bits, &flush_next_bits, &pass_flush_bits, 1);
        }
        LLVMPositionBuilderAtEnd(b, pass_flush_next);
        flush_idx_next =
            LLVMBuildAdd(b, flush_idx, one, "merge.pass.flush.idx.next");
        LLVMBuildBr(b, pass_flush_outer);
        LLVMAddIncoming(flush_idx, &zero, &mask_advance, 1);
        LLVMAddIncoming(flush_idx, &flush_idx_next, &pass_flush_next, 1);

        LLVMPositionBuilderAtEnd(b, pass_flush_done);
        {
          LLVMValueRef bi_next = LLVMBuildAdd(
              b, bi, c_i64(g, 32), "merge.bi.block.next");
          LLVMBuildBr(b, build_loop);
          LLVMAddIncoming(bi, &b_begin, &bounds_end, 1);
          LLVMAddIncoming(bi, &bi_next, &pass_flush_done, 1);
        }
      } else {
        LLVMValueRef bi_next =
            LLVMBuildAdd(b, bi, c_i64(g, 32), "merge.bi.block.next");
        LLVMBuildBr(b, build_loop);
        LLVMAddIncoming(bi, &b_begin, &bounds_end, 1);
        LLVMAddIncoming(bi, &bi_next, &mask_advance, 1);
      }
    } else {
      LLVMValueRef keep = emit_predicates(
          g, bi, g->plan->build.predicates, g->layout->build_predicates,
          g->layout->build_predicate_rhs, g->layout->build_predicate_count,
          offsetof(aigen_join_io, build_predicate_columns));
      if (g->plan->semi_filter) {
        LLVMValueRef semi_keep = emit_semi_row(g, bi, zero);
        keep = keep == NULL ? semi_keep : LLVMBuildAnd(b, keep, semi_keep, "");
      }
      current_row = bi;
      if (keep == NULL)
        LLVMBuildBr(b, build_key);
      else
        LLVMBuildCondBr(b, keep, build_key, build_next);
    }

    LLVMPositionBuilderAtEnd(b, build_key);
    {
      key = LLVMBuildSExt(
          b, column_value(g, build_key_base, current_row, t_i32(g), 4),
          t_i64(g), "merge.key");
      if (g->plan->merge_clean) {
        LLVMBuildBr(b, build_nonzero);
      } else {
        LLVMValueRef key_zero = LLVMBuildICmp(b, LLVMIntEQ, key, zero, "");
        LLVMBuildCondBr(b, key_zero, build_next, build_nonzero);
      }

      LLVMPositionBuilderAtEnd(b, build_nonzero);
      LLVMValueRef pi_start = LLVMBuildLoad2(b, t_i64(g), pi_slot, "");
      LLVMValueRef key_i32 = LLVMBuildTrunc(b, key, t_i32(g), "");
      LLVMSetAlignment(pi_start, 8);
      if (g->plan->skip_mask)
        LLVMBuildBr(b, skip_mask_loop);
      else if (skip_block)
        LLVMBuildBr(b, probe_block_loop);
      else
        LLVMBuildBr(b, probe_skip);

      if (g->plan->skip_mask) {
        LLVMPositionBuilderAtEnd(b, skip_mask_loop);
        {
          const unsigned skip_lanes = g->plan->wide_skip ? 16u : 8u;
          const int64_t skip_full_mask = skip_lanes == 16 ? 0xFFFF : 0xFF;
          LLVMValueRef sp = LLVMBuildPhi(b, t_i64(g), "merge.skip.p");
          LLVMValueRef more =
              LLVMBuildICmp(b, LLVMIntULT, sp, probe_high, "");
          LLVMBuildCondBr(b, more, skip_mask_choose, skip_exit);

          LLVMPositionBuilderAtEnd(b, skip_mask_choose);
          {
            LLVMValueRef remaining =
                LLVMBuildSub(b, probe_high, sp, "");
            LLVMValueRef full = LLVMBuildICmp(
                b, LLVMIntUGE, remaining,
                c_i64(g, (int64_t)skip_lanes), "");
            LLVMBuildCondBr(b, full, skip_mask_full, skip_mask_tail);
          }

          LLVMPositionBuilderAtEnd(b, skip_mask_full);
          {
            LLVMValueRef eq_mask_skip = NULL;
            LLVMValueRef mask = emit_skip_block_mask(
                g, sp, key, skip_lanes, fused ? &eq_mask_skip : NULL);
            LLVMValueRef not_mask =
                LLVMBuildXor(b, mask, c_i64(g, -1), "");
            LLVMValueRef advance = emit_cttz_i64(g, not_mask);
            LLVMValueRef next_p =
                LLVMBuildAdd(b, sp, advance, "merge.skip.next");
            LLVMValueRef all_less = LLVMBuildICmp(
                b, LLVMIntEQ, mask, c_i64(g, skip_full_mask), "");
            skip_full_next = next_p;
            if (fused) {
              LLVMValueRef eq_shifted =
                  LLVMBuildLShr(b, eq_mask_skip, advance, "");
              LLVMValueRef avail = LLVMBuildSub(
                  b, c_i64(g, (int64_t)skip_lanes), advance, "");
              LLVMValueRef known = LLVMBuildSelect(
                  b, LLVMBuildICmp(b, LLVMIntUGE, avail, c_i64(g, 8), ""),
                  c_i64(g, 8), avail, "");
              LLVMValueRef known_mask = LLVMBuildSub(
                  b, LLVMBuildShl(b, one, known, ""), one, "");
              LLVMValueRef eq_known =
                  LLVMBuildAnd(b, eq_shifted, known_mask, "");
              LLVMValueRef run_ends = LLVMBuildICmp(
                  b, LLVMIntNE, eq_known, known_mask, "");
              LLVMValueRef remaining_next =
                  LLVMBuildSub(b, probe_high, next_p, "");
              LLVMValueRef enough = LLVMBuildICmp(
                  b, LLVMIntUGE, remaining_next, c_i64(g, 8), "");
              fused_fast_cond = LLVMBuildAnd(b, run_ends, enough, "");
              fused_eq8_edge =
                  LLVMBuildAnd(b, eq_shifted, c_i64(g, 0xFF), "");
            }
            LLVMBuildCondBr(b, all_less, skip_mask_loop, skip_exit);
            LLVMAddIncoming(sp, &pi_start, &build_nonzero, 1);
            LLVMAddIncoming(sp, &next_p, &skip_mask_full, 1);
          }

          LLVMPositionBuilderAtEnd(b, skip_mask_tail);
          LLVMBuildBr(b, skip_tail_loop);

          LLVMPositionBuilderAtEnd(b, skip_tail_loop);
          {
            skip_tail_p = LLVMBuildPhi(b, t_i64(g), "merge.skip.tail.p");
            LLVMValueRef more_tail =
                LLVMBuildICmp(b, LLVMIntULT, skip_tail_p, probe_high, "");
            LLVMBuildCondBr(b, more_tail, skip_tail_check, skip_exit);
            LLVMAddIncoming(skip_tail_p, &sp, &skip_mask_tail, 1);
          }

          LLVMPositionBuilderAtEnd(b, skip_tail_check);
          {
            LLVMValueRef probe_key =
                column_value(g, probe_key_base, skip_tail_p, t_i32(g), 4);
            LLVMValueRef less =
                LLVMBuildICmp(b, LLVMIntSLT, probe_key, key_i32, "");
            LLVMBuildCondBr(b, less, skip_tail_step, skip_exit);
          }

          LLVMPositionBuilderAtEnd(b, skip_tail_step);
          {
            LLVMValueRef tp_next =
                LLVMBuildAdd(b, skip_tail_p, one, "merge.skip.tail.next");
            LLVMBuildBr(b, skip_tail_loop);
            LLVMAddIncoming(skip_tail_p, &tp_next, &skip_tail_step, 1);
          }

          LLVMPositionBuilderAtEnd(b, skip_exit);
          p = LLVMBuildPhi(b, t_i64(g), "merge.skip.done");
          if (fused) {
            fused_use = LLVMBuildPhi(
                b, LLVMInt1TypeInContext(g->context), "merge.use.fused");
            fused_eq8 = LLVMBuildPhi(b, t_i64(g), "merge.fused.eq8");
          }
          LLVMAddIncoming(p, &sp, &skip_mask_loop, 1);
          LLVMAddIncoming(p, &skip_full_next, &skip_mask_full, 1);
          LLVMAddIncoming(p, &skip_tail_p, &skip_tail_loop, 1);
          LLVMAddIncoming(p, &skip_tail_p, &skip_tail_check, 1);
          if (fused) {
            LLVMValueRef false_value = LLVMConstInt(
                LLVMInt1TypeInContext(g->context), 0, 0);
            LLVMAddIncoming(fused_use, &false_value, &skip_mask_loop, 1);
            LLVMAddIncoming(fused_use, &fused_fast_cond, &skip_mask_full, 1);
            LLVMAddIncoming(fused_use, &false_value, &skip_tail_loop, 1);
            LLVMAddIncoming(fused_use, &false_value, &skip_tail_check, 1);
            LLVMAddIncoming(fused_eq8, &zero, &skip_mask_loop, 1);
            LLVMAddIncoming(fused_eq8, &fused_eq8_edge, &skip_mask_full, 1);
            LLVMAddIncoming(fused_eq8, &zero, &skip_tail_loop, 1);
            LLVMAddIncoming(fused_eq8, &zero, &skip_tail_check, 1);
          }
          LLVMBuildBr(b, init);
        }
      } else {
        LLVMValueRef probe_binary_value = NULL;
        if (skip_block) {
          const int64_t block = (int64_t)g->plan->probe_skip_block;
          LLVMPositionBuilderAtEnd(b, probe_block_loop);
          probe_block_p = LLVMBuildPhi(b, t_i64(g), "merge.skip.block.p");
          {
            LLVMValueRef remaining =
                LLVMBuildSub(b, probe_high, probe_block_p, "");
            LLVMValueRef enough = LLVMBuildICmp(
                b, LLVMIntUGE, remaining, c_i64(g, block), "");
            LLVMBuildCondBr(b, enough, probe_block_check, probe_skip);
          }

          LLVMPositionBuilderAtEnd(b, probe_block_check);
          {
            LLVMValueRef last_index = LLVMBuildAdd(
                b, probe_block_p, c_i64(g, block - 1), "merge.skip.block.last");
            LLVMValueRef last_key =
                column_value(g, probe_key_base, last_index, t_i32(g), 4);
            LLVMValueRef less = LLVMBuildICmp(
                b, LLVMIntSLT, last_key, key_i32, "merge.skip.block.less");
            LLVMValueRef block_next = LLVMBuildAdd(
                b, probe_block_p, c_i64(g, block), "merge.skip.block.next");
            LLVMBuildCondBr(
                b, less, probe_block_loop,
                probe_binary != NULL ? probe_binary : probe_skip);
            LLVMAddIncoming(probe_block_p, &pi_start, &build_nonzero, 1);
            LLVMAddIncoming(probe_block_p, &block_next, &probe_block_check, 1);
          }

          if (probe_binary != NULL) {
            LLVMPositionBuilderAtEnd(b, probe_binary);
            probe_binary_value = probe_block_p;
            if (g->plan->match_prefetch) {
              LLVMValueRef last_row = LLVMBuildAdd(
                  b, probe_block_p, c_i64(g, block - 1), "");
              emit_predicate_prefetch(g, probe_block_p);
              emit_predicate_prefetch(g, last_row);
            }
            {
              int64_t step;
              for (step = block / 2; step >= 1; step /= 2) {
                LLVMValueRef index = LLVMBuildAdd(
                    b, probe_binary_value, c_i64(g, step - 1), "");
                LLVMValueRef value =
                    column_value(g, probe_key_base, index, t_i32(g), 4);
                LLVMValueRef less = LLVMBuildICmp(
                    b, LLVMIntSLT, value, key_i32, "merge.skip.binary.less");
                LLVMValueRef next = LLVMBuildAdd(
                    b, probe_binary_value, c_i64(g, step), "");
                probe_binary_value = LLVMBuildSelect(
                    b, less, next, probe_binary_value, "merge.skip.binary.p");
              }
            }
            LLVMBuildBr(b, probe_skip);
          }
        }
        LLVMPositionBuilderAtEnd(b, probe_skip);
        {
          p = LLVMBuildPhi(b, t_i64(g), "merge.p");
          LLVMValueRef in_probe =
              LLVMBuildICmp(b, LLVMIntULT, p, probe_high, "");
          LLVMBuildCondBr(b, in_probe, probe_skip_check, init);

          LLVMPositionBuilderAtEnd(b, probe_skip_check);
          {
            LLVMValueRef probe_key = LLVMBuildSExt(
                b, column_value(g, probe_key_base, p, t_i32(g), 4), t_i64(g),
                "merge.probe.key");
            LLVMValueRef less =
                LLVMBuildICmp(b, LLVMIntSLT, probe_key, key, "");
            LLVMBuildCondBr(b, less, probe_skip_step, init);
          }

          LLVMPositionBuilderAtEnd(b, probe_skip_step);
          {
            LLVMValueRef p_next = LLVMBuildAdd(b, p, one, "merge.p.next");
            LLVMBuildBr(b, probe_skip);
            if (skip_block) {
              LLVMAddIncoming(p, &probe_block_p, &probe_block_loop, 1);
              if (probe_binary != NULL)
                LLVMAddIncoming(p, &probe_binary_value, &probe_binary, 1);
              else
                LLVMAddIncoming(p, &probe_block_p, &probe_block_check, 1);
            } else {
              LLVMAddIncoming(p, &pi_start, &build_nonzero, 1);
            }
            LLVMAddIncoming(p, &p_next, &probe_skip_step, 1);
          }
        }
      }

      LLVMPositionBuilderAtEnd(b, init);
      {
        LLVMValueRef out = LLVMBuildLoad2(b, t_i64(g), out_slot, "");
        LLVMSetAlignment(out, 8);
        LLVMValueRef key_pointer = LLVMBuildInBoundsGEP2(
            b, t_i32(g), typed(g, keys_base, t_i32(g)), &out, 1, "");
        LLVMSetAlignment(
            LLVMBuildStore(b, LLVMBuildTrunc(b, key, t_i32(g), ""),
                           key_pointer),
            4);
        {
          size_t carried_index;
          const size_t zero_start =
              g->plan->merge_clean ? g->layout->carried_count : 0;
          for (carried_index = zero_start;
               carried_index < AIGEN_JOIN_MAX_CARRIED; ++carried_index) {
            LLVMValueRef linear = LLVMBuildAdd(
                b, LLVMBuildMul(b, out, c_i64(g, AIGEN_JOIN_MAX_CARRIED), ""),
                c_i64(g, (int64_t)carried_index), "");
            LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
                b, t_i32(g), typed(g, carried_base, t_i32(g)), &linear, 1, "");
            LLVMSetAlignment(LLVMBuildStore(b, c_i32(g, 0), pointer), 4);
          }
          for (carried_index = 0; carried_index < g->layout->carried_count;
               ++carried_index) {
            LLVMValueRef value = column_value(
                g,
                pointer_slot(g, offsetof(aigen_join_io, carried_columns),
                             carried_index),
                current_row, t_i32(g), 4);
            LLVMValueRef linear = LLVMBuildAdd(
                b, LLVMBuildMul(b, out, c_i64(g, AIGEN_JOIN_MAX_CARRIED), ""),
                c_i64(g, (int64_t)carried_index), "");
            LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
                b, t_i32(g), typed(g, carried_base, t_i32(g)), &linear, 1, "");
            LLVMSetAlignment(LLVMBuildStore(b, value, pointer), 4);
          }
        }
        if (g->plan->defer_group_accum) {
          LLVMTypeRef count_type = g->plan->compact_counts ? t_i32(g) : t_i64(g);
          size_t aggregate_index;
          for (aggregate_index = 0;
               aggregate_index < g->plan->aggregate_count; ++aggregate_index)
            LLVMSetAlignment(
                LLVMBuildStore(b, c_f64(g, 0.0),
                               accum_sums[aggregate_index]),
                8);
          LLVMSetAlignment(
              LLVMBuildStore(b, LLVMConstInt(count_type, 0, 0), accum_count),
              g->plan->compact_counts ? 4 : 8);
        } else {
          {
            size_t aggregate_index;
            for (aggregate_index = 0;
                 aggregate_index < g->plan->aggregate_count;
                 ++aggregate_index) {
              LLVMValueRef linear = LLVMBuildAdd(
                  b, LLVMBuildMul(b, out, stride_value, ""),
                  c_i64(g, (int64_t)aggregate_index), "");
              LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
                  b, t_f64(g), typed(g, sums_base, t_f64(g)), &linear, 1, "");
              LLVMSetAlignment(
                  LLVMBuildStore(b, c_f64(g, 0.0), pointer), 8);
            }
          }
          {
            LLVMTypeRef type = g->plan->compact_counts ? t_i32(g) : t_i64(g);
            LLVMValueRef counts = pointer_slot(
                g,
                g->plan->compact_counts ? offsetof(aigen_join_io, counts32)
                                         : offsetof(aigen_join_io, counts),
                0);
            LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
                b, type, typed(g, counts, type), &out, 1, "");
            LLVMSetAlignment(
                LLVMBuildStore(b, g->plan->compact_counts ? c_i32(g, 0) : zero,
                               pointer),
                g->plan->compact_counts ? 4 : 8);
          }
        }
        if (fused)
          LLVMBuildCondBr(b, fused_use, fused_pred, mask_match_loop);
        else
          LLVMBuildBr(b, g->plan->match_mask ? mask_match_loop : match_loop);
      }

      if (g->plan->match_mask) {
        LLVMPositionBuilderAtEnd(b, mask_match_loop);
        mask_loop_p = LLVMBuildPhi(b, t_i64(g), "merge.mm.p");
        {
          LLVMValueRef more_probe =
              LLVMBuildICmp(b, LLVMIntULT, mask_loop_p, probe_high, "");
          LLVMBuildCondBr(b, more_probe, mask_match_choose, match_done);

          LLVMPositionBuilderAtEnd(b, mask_match_choose);
          {
            LLVMValueRef remaining =
                LLVMBuildSub(b, probe_high, mask_loop_p, "");
            LLVMValueRef full =
                LLVMBuildICmp(b, LLVMIntUGE, remaining, c_i64(g, 8), "");
            LLVMBuildCondBr(b, full, mask_match_full, mask_match_tail);
          }

          LLVMValueRef mask_eq_full = NULL;
          LLVMValueRef mask_pred_full = NULL;
          LLVMValueRef mask_eq_tail = NULL;
          LLVMValueRef mask_pred_tail = NULL;
          LLVMPositionBuilderAtEnd(b, mask_match_full);
          mask_eq_full =
              emit_match_block_mask(g, mask_loop_p, NULL, 0, key, zero, one,
                                    &mask_pred_full);
          if (mask_eq_full == NULL)
            return 0;
          LLVMBuildBr(b, mask_match_ready);

          LLVMPositionBuilderAtEnd(b, mask_match_tail);
          mask_eq_tail =
              emit_match_block_mask(g, mask_loop_p, probe_high, 1, key, zero,
                                    one, &mask_pred_tail);
          if (mask_eq_tail == NULL)
            return 0;
          LLVMBuildBr(b, mask_match_ready);

          LLVMPositionBuilderAtEnd(b, mask_match_ready);
          {
            LLVMValueRef eq_phi = LLVMBuildPhi(b, t_i64(g), "merge.mm.eq");
            LLVMValueRef pred_phi =
                LLVMBuildPhi(b, t_i64(g), "merge.mm.pred");
            LLVMValueRef pass_mask;
            LLVMValueRef any_pass;
            LLVMAddIncoming(eq_phi, &mask_eq_full, &mask_match_full, 1);
            LLVMAddIncoming(eq_phi, &mask_eq_tail, &mask_match_tail, 1);
            LLVMAddIncoming(pred_phi, &mask_pred_full, &mask_match_full, 1);
            LLVMAddIncoming(pred_phi, &mask_pred_tail, &mask_match_tail, 1);
            mask_eq_value = eq_phi;
            pass_mask = LLVMBuildAnd(b, eq_phi, pred_phi, "");
            any_pass = LLVMBuildICmp(b, LLVMIntNE, pass_mask, zero, "");
            LLVMBuildCondBr(b, any_pass, mask_pass_loop,
                            mask_match_advance);

            LLVMPositionBuilderAtEnd(b, mask_pass_loop);
            {
              LLVMValueRef bits =
                  LLVMBuildPhi(b, t_i64(g), "merge.mm.bits");
              LLVMValueRef bit = emit_cttz_i64(g, bits);
              LLVMValueRef row =
                  LLVMBuildAdd(b, mask_loop_p, bit, "merge.mm.row");
              LLVMValueRef out = LLVMBuildLoad2(b, t_i64(g), out_slot, "");
              LLVMValueRef next_bits =
                  LLVMBuildAnd(b, bits, LLVMBuildSub(b, bits, one, ""), "");
              LLVMValueRef more_bits =
                  LLVMBuildICmp(b, LLVMIntNE, next_bits, zero, "");
              LLVMSetAlignment(out, 8);
              if (!emit_group_row(g, row, out, stride_value, accum_sums,
                                  accum_count))
                return 0;
              {
                LLVMValueRef loop_branch = LLVMBuildCondBr(
                    b, more_bits, mask_pass_loop, mask_match_advance);
                if (g->plan->defer_group_accum)
                  mark_loop_no_unroll(g, loop_branch);
              }
              LLVMAddIncoming(bits, &pass_mask, &mask_match_ready, 1);
              LLVMAddIncoming(bits, &next_bits, &mask_pass_loop, 1);
            }

            LLVMPositionBuilderAtEnd(b, mask_match_advance);
            {
              LLVMValueRef not_eq =
                  LLVMBuildXor(b, mask_eq_value, c_i64(g, -1), "");
              LLVMValueRef advance = emit_cttz_i64(g, not_eq);
              LLVMValueRef next_p =
                  LLVMBuildAdd(b, mask_loop_p, advance, "merge.mm.next");
              LLVMValueRef full_mask =
                  LLVMBuildICmp(b, LLVMIntEQ, mask_eq_value,
                                c_i64(g, 0xFF), "");
              mask_exit_value = next_p;
              LLVMBuildCondBr(b, full_mask, mask_match_loop, match_done);
              LLVMAddIncoming(mask_loop_p, &p, &init, 1);
              LLVMAddIncoming(mask_loop_p, &next_p, &mask_match_advance, 1);
            }
          }
        }
      } else {
        LLVMPositionBuilderAtEnd(b, match_loop);
        {
          m = LLVMBuildPhi(b, t_i64(g), "merge.m");
          LLVMValueRef more_probe =
              LLVMBuildICmp(b, LLVMIntULT, m, probe_high, "");
          LLVMBuildCondBr(b, more_probe, match_check, match_done);

          LLVMPositionBuilderAtEnd(b, match_check);
          {
            LLVMValueRef probe_key = LLVMBuildSExt(
                b, column_value(g, probe_key_base, m, t_i32(g), 4), t_i64(g),
                "merge.match.key");
            LLVMValueRef same = LLVMBuildICmp(b, LLVMIntEQ, probe_key, key, "");
            LLVMBuildCondBr(b, same, match_pred, match_done);
          }

          LLVMPositionBuilderAtEnd(b, match_pred);
          {
            LLVMValueRef keep = emit_predicates(
                g, m, g->plan->probe.predicates, g->layout->probe_predicates,
                g->layout->probe_predicate_rhs,
                g->layout->probe_predicate_count,
                offsetof(aigen_join_io, probe_predicate_columns));
            if (keep == NULL)
              LLVMBuildBr(b, match_accum);
            else
              LLVMBuildCondBr(b, keep, match_accum, match_next);
          }

          LLVMPositionBuilderAtEnd(b, match_accum);
          {
            LLVMValueRef out = LLVMBuildLoad2(b, t_i64(g), out_slot, "");
            LLVMSetAlignment(out, 8);
            if (!emit_group_row(g, m, out, stride_value, accum_sums,
                                accum_count))
              return 0;
            LLVMBuildBr(b, match_next);
          }

          LLVMPositionBuilderAtEnd(b, match_next);
          {
            LLVMValueRef m_next = LLVMBuildAdd(b, m, one, "merge.m.next");
            LLVMValueRef loop_branch = LLVMBuildBr(b, match_loop);
            if (g->plan->defer_group_accum)
              mark_loop_no_unroll(g, loop_branch);
            LLVMAddIncoming(m, &p, &init, 1);
            LLVMAddIncoming(m, &m_next, &match_next, 1);
          }
        }
      }

      if (fused) {
        LLVMPositionBuilderAtEnd(b, fused_pred);
        {
          LLVMValueRef pred_mask = emit_probe_predicate_block_mask(g, p);
          LLVMValueRef pass_mask =
              LLVMBuildAnd(b, fused_eq8, pred_mask, "");
          LLVMValueRef any_pass =
              LLVMBuildICmp(b, LLVMIntNE, pass_mask, zero, "");
          if (block_pass) {
            LLVMTypeRef array_type = LLVMArrayType(t_i64(g), 32);
            LLVMBuildCondBr(b, any_pass, fused_buffer, fused_advance);
            LLVMPositionBuilderAtEnd(b, fused_buffer);
            {
              LLVMValueRef count =
                  LLVMBuildLoad2(b, t_i64(g), pass_count_slot, "");
              LLVMValueRef out =
                  LLVMBuildLoad2(b, t_i64(g), out_slot, "");
              LLVMValueRef indices[2] = {zero, count};
              LLVMValueRef out_ptr = LLVMBuildInBoundsGEP2(
                  b, array_type, pass_out_buf, indices, 2, "");
              LLVMValueRef p_ptr = LLVMBuildInBoundsGEP2(
                  b, array_type, pass_p_buf, indices, 2, "");
              LLVMValueRef mask_ptr = LLVMBuildInBoundsGEP2(
                  b, array_type, pass_mask_buf, indices, 2, "");
              LLVMValueRef next_count =
                  LLVMBuildAdd(b, count, one, "merge.pass.count.next");
              size_t column_index;
              LLVMValueRef last_row =
                  LLVMBuildAdd(b, p, c_i64(g, 7), "");
              LLVMValueRef rows[2] = {p, last_row};
              LLVMSetAlignment(count, 8);
              LLVMSetAlignment(out, 8);
              LLVMSetAlignment(LLVMBuildStore(b, out, out_ptr), 8);
              LLVMSetAlignment(LLVMBuildStore(b, p, p_ptr), 8);
              LLVMSetAlignment(LLVMBuildStore(b, pass_mask, mask_ptr), 8);
              LLVMSetAlignment(
                  LLVMBuildStore(b, next_count, pass_count_slot), 8);
              for (column_index = 0;
                   column_index < g->layout->probe_column_count;
                   ++column_index) {
                LLVMValueRef column_base = pointer_slot(
                    g, offsetof(aigen_join_io, probe_columns), column_index);
                int which;
                for (which = 0; which < 2; ++which) {
                  LLVMValueRef offset =
                      LLVMBuildMul(b, rows[which], c_i64(g, 8), "");
                  LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
                      b, t_i8(g), column_base, &offset, 1, "");
                  emit_prefetch(g, pointer);
                }
              }
              LLVMBuildBr(b, fused_advance);
            }
          } else {
            LLVMBuildCondBr(b, any_pass, fused_pass_loop, fused_advance);

            LLVMPositionBuilderAtEnd(b, fused_pass_loop);
            {
              LLVMValueRef bits =
                  LLVMBuildPhi(b, t_i64(g), "merge.fused.bits");
              LLVMValueRef bit = emit_cttz_i64(g, bits);
              LLVMValueRef row =
                  LLVMBuildAdd(b, p, bit, "merge.fused.row");
              LLVMValueRef out = LLVMBuildLoad2(b, t_i64(g), out_slot, "");
              LLVMValueRef next_bits = LLVMBuildAnd(
                  b, bits, LLVMBuildSub(b, bits, one, ""), "");
              LLVMValueRef more_bits =
                  LLVMBuildICmp(b, LLVMIntNE, next_bits, zero, "");
              LLVMSetAlignment(out, 8);
              if (!emit_group_row(g, row, out, stride_value, accum_sums,
                                  accum_count))
                return 0;
              {
                LLVMValueRef loop_branch = LLVMBuildCondBr(
                    b, more_bits, fused_pass_loop, fused_advance);
                if (g->plan->defer_group_accum)
                  mark_loop_no_unroll(g, loop_branch);
              }
              LLVMAddIncoming(bits, &pass_mask, &fused_pred, 1);
              LLVMAddIncoming(bits, &next_bits, &fused_pass_loop, 1);
            }
          }

          LLVMPositionBuilderAtEnd(b, fused_advance);
          {
            LLVMValueRef not_eq =
                LLVMBuildXor(b, fused_eq8, c_i64(g, -1), "");
            LLVMValueRef run = emit_cttz_i64(g, not_eq);
            fused_match_end =
                LLVMBuildAdd(b, p, run, "merge.fused.end");
            LLVMBuildBr(b, match_done);
          }
        }
      }

      LLVMPositionBuilderAtEnd(b, match_done);
      {
        LLVMValueRef match_end = LLVMBuildPhi(b, t_i64(g), "merge.match.end");
        LLVMValueRef out = LLVMBuildLoad2(b, t_i64(g), out_slot, "");
        LLVMValueRef out_next;
        LLVMSetAlignment(out, 8);
        if (g->plan->defer_group_accum) {
          LLVMTypeRef count_type = g->plan->compact_counts ? t_i32(g) : t_i64(g);
          size_t aggregate_index;
          for (aggregate_index = 0;
               aggregate_index < g->plan->aggregate_count; ++aggregate_index) {
            LLVMValueRef value = LLVMBuildLoad2(
                b, t_f64(g), accum_sums[aggregate_index], "");
            LLVMValueRef index = c_i64(g, (int64_t)aggregate_index);
            LLVMValueRef linear = LLVMBuildAdd(
                b, LLVMBuildMul(b, out, stride_value, ""), index, "");
            LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
                b, t_f64(g), typed(g, sums_base, t_f64(g)), &linear, 1, "");
            LLVMSetAlignment(value, 8);
            LLVMSetAlignment(LLVMBuildStore(b, value, pointer), 8);
          }
          {
            LLVMValueRef value =
                LLVMBuildLoad2(b, count_type, accum_count, "");
            LLVMValueRef pointer = count_pointer(g, out);
            LLVMSetAlignment(value,
                             g->plan->compact_counts ? 4 : 8);
            LLVMSetAlignment(
                LLVMBuildStore(b, value, pointer),
                g->plan->compact_counts ? 4 : 8);
          }
        }
        if (g->plan->match_mask) {
          LLVMAddIncoming(match_end, &mask_loop_p, &mask_match_loop, 1);
          LLVMAddIncoming(match_end, &mask_exit_value, &mask_match_advance, 1);
          if (fused)
            LLVMAddIncoming(match_end, &fused_match_end, &fused_advance, 1);
        } else {
          LLVMAddIncoming(match_end, &m, &match_loop, 1);
          LLVMAddIncoming(match_end, &m, &match_check, 1);
        }
        LLVMSetAlignment(LLVMBuildStore(b, match_end, pi_slot), 8);
        out_next = LLVMBuildAdd(b, out, one, "merge.out.next");
        LLVMSetAlignment(LLVMBuildStore(b, out_next, out_slot), 8);
        LLVMBuildBr(b, build_next);
      }
    }

    LLVMPositionBuilderAtEnd(b, build_next);
    {
      if (g->plan->build_mask) {
        LLVMBuildBr(b, mask_loop);
        LLVMAddIncoming(current_mask, &cleared_mask, &build_next, 1);
      } else {
        LLVMValueRef bi_next = LLVMBuildAdd(b, bi, one, "merge.bi.next");
        LLVMBuildBr(b, build_loop);
        LLVMAddIncoming(bi, &b_begin, &bounds_end, 1);
        LLVMAddIncoming(bi, &bi_next, &build_next, 1);
      }
    }

    LLVMPositionBuilderAtEnd(b, done);
    {
      LLVMValueRef out = LLVMBuildLoad2(b, t_i64(g), out_slot, "");
      LLVMSetAlignment(out, 8);
      LLVMSetAlignment(
          LLVMBuildStore(b, out,
                         typed(g,
                               field(g, offsetof(aigen_join_io, groups_seen)),
                               t_i64(g))),
          8);
      LLVMBuildRetVoid(b);
    }
  }
  return 1;
}

LLVMModuleRef aigen_join_codegen_build(const aigen_join_plan *plan,
                                       const aigen_join_layout *layout,
                                       LLVMContextRef context,
                                       const char **error) {
  JoinGen g;
  LLVMTypeRef function_type;
  LLVMTypeRef io_pointer;
  LLVMBasicBlockRef entry;
  LLVMBasicBlockRef build_rows = NULL;
  LLVMBasicBlockRef build_body = NULL;
  LLVMBasicBlockRef build_key = NULL;
  LLVMBasicBlockRef build_empty;
  LLVMBasicBlockRef build_occupied;
  LLVMBasicBlockRef build_next = NULL;
  LLVMBasicBlockRef latch;
  LLVMBasicBlockRef probe_start;
  LLVMBasicBlockRef probe_rows;
  LLVMBasicBlockRef probe_body;
  LLVMBasicBlockRef probe_key;
  LLVMBasicBlockRef probe_empty;
  LLVMBasicBlockRef probe_occupied;
  LLVMBasicBlockRef probe_next;
  LLVMBasicBlockRef probe_granule = NULL;
  LLVMBasicBlockRef probe_granule_check = NULL;
  LLVMBasicBlockRef probe_granule_skip = NULL;
  LLVMValueRef block_end_slot = NULL;
  LLVMBasicBlockRef count_loop;
  LLVMBasicBlockRef count_body;
  LLVMBasicBlockRef finish;
  LLVMValueRef zero = NULL;
  LLVMValueRef one = NULL;
  LLVMValueRef build_rows_value = NULL;
  LLVMValueRef probe_rows_value = NULL;
  LLVMValueRef capacity_value = NULL;
  LLVMValueRef build_index = NULL;
  LLVMValueRef probe_index = NULL;
  LLVMValueRef window_low = NULL;
  LLVMValueRef window_high = NULL;
  LLVMValueRef slot = NULL;

  if (plan == NULL || layout == NULL || context == NULL) {
    if (error != NULL)
      *error = "plan, layout and context are required";
    return NULL;
  }
  memset(&g, 0, sizeof g);
  g.context = context;
  g.plan = plan;
  g.layout = layout;
  g.module = LLVMModuleCreateWithNameInContext("aigen-join", context);
  g.builder = LLVMCreateBuilderInContext(context);

  io_pointer = LLVMPointerType(t_i8(&g), 0);
  function_type = LLVMFunctionType(LLVMVoidTypeInContext(context), &io_pointer,
                                   1, 0);
  g.function = LLVMAddFunction(g.module, "aigen_join_kernel", function_type);
  entry = LLVMAppendBasicBlockInContext(context, g.function, "entry");
  LLVMPositionBuilderAtEnd(g.builder, entry);
  g.io = LLVMGetParam(g.function, 0);
  if (plan->hoist_pointers)
    preload_io_pointers(&g, plan);
  zero = c_i64(&g, 0);
  one = c_i64(&g, 1);
  build_rows_value = load_i64_field(&g, offsetof(aigen_join_io, build_rows));
  probe_rows_value = load_i64_field(&g, offsetof(aigen_join_io, probe_rows));
  {
    LLVMValueRef value = LLVMBuildLoad2(
        g.builder, t_i32(&g),
        typed(&g, field(&g, offsetof(aigen_join_io, table_capacity)), t_i32(&g)),
        "");
    LLVMSetAlignment(value, 4);
    capacity_value = LLVMBuildZExt(g.builder, value, t_i64(&g), "");
  }
  if (plan->sorted_merge) {
    if (!emit_sorted_merge(&g, zero, one, build_rows_value, probe_rows_value))
      return NULL;
    LLVMDisposeBuilder(g.builder);
    if (error != NULL)
      *error = NULL;
    return g.module;
  }

  /* Every block is created and terminated; which phases run is decided at
   * runtime by the io flags, so one module serves both arms of a phase split. */
  if (!plan->buffered_build) {
    build_rows = LLVMAppendBasicBlockInContext(context, g.function, "build.rows");
    build_body = LLVMAppendBasicBlockInContext(context, g.function, "build.row");
    build_key = LLVMAppendBasicBlockInContext(context, g.function, "build.key");
    build_next = LLVMAppendBasicBlockInContext(context, g.function, "build.next");
  }
  latch = LLVMAppendBasicBlockInContext(context, g.function, "latch");
  probe_start =
      LLVMAppendBasicBlockInContext(context, g.function, "probe.start");
  probe_rows = LLVMAppendBasicBlockInContext(context, g.function, "probe.rows");
  probe_body = LLVMAppendBasicBlockInContext(context, g.function, "probe.row");
  probe_key = LLVMAppendBasicBlockInContext(context, g.function, "probe.key");
  probe_next = LLVMAppendBasicBlockInContext(context, g.function, "probe.next");
  if (plan->granule_filter) {
    probe_granule = LLVMAppendBasicBlockInContext(context, g.function,
                                                  "probe.granule");
    probe_granule_check = LLVMAppendBasicBlockInContext(context, g.function,
                                                        "probe.granule.check");
    probe_granule_skip = LLVMAppendBasicBlockInContext(context, g.function,
                                                       "probe.granule.skip");
  }
  count_loop = LLVMAppendBasicBlockInContext(context, g.function, "count.rows");
  count_body = LLVMAppendBasicBlockInContext(context, g.function, "count.row");
  finish = LLVMAppendBasicBlockInContext(context, g.function, "finish");

  /* ---- build side ------------------------------------------------------- */
  if (plan->buffered_build) {
    if (!emit_buffered_build(&g, build_rows_value, latch))
      return NULL;
  } else {
    {
      LLVMValueRef run_build = LLVMBuildLoad2(
          g.builder, t_i64(&g),
          typed(&g, field(&g, offsetof(aigen_join_io, run_build)), t_i64(&g)),
          "run.build");
      LLVMSetAlignment(run_build, 8);
      LLVMBuildCondBr(g.builder,
                      LLVMBuildICmp(g.builder, LLVMIntNE, run_build, zero, ""),
                      build_rows, latch);
    }

    LLVMPositionBuilderAtEnd(g.builder, build_rows);
    build_index = LLVMBuildPhi(g.builder, t_i64(&g), "bi");
    {
      LLVMValueRef more = LLVMBuildICmp(g.builder, LLVMIntULT, build_index,
                                        build_rows_value, "");
      LLVMBuildCondBr(g.builder, more, build_body, latch);
    }

    LLVMPositionBuilderAtEnd(g.builder, build_body);
    {
      LLVMValueRef keep = emit_predicates(
          &g, build_index, plan->build.predicates, layout->build_predicates,
          layout->build_predicate_rhs, layout->build_predicate_count,
          offsetof(aigen_join_io, build_predicate_columns));
      if (keep == NULL)
        LLVMBuildBr(g.builder, build_next);
      else
        LLVMBuildCondBr(g.builder, keep, build_key, build_next);
    }

    LLVMPositionBuilderAtEnd(g.builder, build_key);
    {
      /* Radix-ordered build: with a permutation supplied by the caller the
       * kernel inserts build_order[i] instead of row i, so the rows can arrive
       * bucketed by slot. Emitted only when the plan asks for it, because the
       * load must never be reachable with a null base. */
      LLVMValueRef build_row = build_index;
      if (plan->radix_build) {
        build_row = LLVMBuildSExt(
            g.builder,
            LLVMBuildLoad2(
                g.builder, t_i32(&g),
                LLVMBuildInBoundsGEP2(
                    g.builder, t_i32(&g),
                    typed(&g,
                          LLVMBuildLoad2(g.builder,
                                         LLVMPointerType(t_i32(&g), 0),
                                         typed(&g,
                                               field(&g, offsetof(aigen_join_io,
                                                                  build_order)),
                                               LLVMPointerType(t_i32(&g), 0)),
                                         "build.order"),
                          t_i32(&g)),
                    &build_index, 1, ""),
                ""),
            t_i64(&g), "build.row");
      }
      LLVMValueRef build_key_value = column_value(
          &g, pointer_slot(&g, offsetof(aigen_join_io, build_key), 0),
          build_row, t_i32(&g), 4);
      LLVMValueRef key =
          LLVMBuildSExt(g.builder, build_key_value, t_i64(&g), "");
      if (plan->build_prefetch_distance > 0) {
        /* Every insert lands on a random slot, so the miss is unavoidable;
         * issue it a few rows early instead of paying it in the chain walk. */
        LLVMValueRef keys_base =
            pointer_slot(&g, offsetof(aigen_join_io, keys), 0);
        LLVMValueRef sums_base =
            pointer_slot(&g, offsetof(aigen_join_io, sums), 0);
        LLVMValueRef build_keys =
            pointer_slot(&g, offsetof(aigen_join_io, build_key), 0);
        int step;
        for (step = 1; step <= plan->build_prefetch_distance; ++step) {
          LLVMValueRef next_row =
              LLVMBuildAdd(g.builder, build_index, c_i64(&g, step), "");
          LLVMValueRef in_range = LLVMBuildICmp(g.builder, LLVMIntULT, next_row,
                                                build_rows_value, "");
          LLVMValueRef safe_row =
              LLVMBuildSelect(g.builder, in_range, next_row, build_index, "");
          LLVMValueRef next_key = LLVMBuildSExt(
              g.builder, column_value(&g, build_keys, safe_row, t_i32(&g), 4),
              t_i64(&g), "");
          LLVMValueRef next_slot = emit_slot_for(&g, next_key);
          LLVMValueRef key_pointer = LLVMBuildInBoundsGEP2(
              g.builder, t_i32(&g), typed(&g, keys_base, t_i32(&g)), &next_slot,
              1, "");
          LLVMValueRef linear = LLVMBuildMul(
              g.builder, next_slot,
              c_i64(&g, (int64_t)aigen_join_sums_stride(g.plan)), "");
          LLVMValueRef sums_pointer = LLVMBuildInBoundsGEP2(
              g.builder, t_f64(&g), typed(&g, sums_base, t_f64(&g)), &linear, 1,
              "");
          emit_prefetch(&g, LLVMBuildBitCast(g.builder, key_pointer,
                                             LLVMPointerType(t_i8(&g), 0), ""));
          emit_prefetch(&g, LLVMBuildBitCast(g.builder, sums_pointer,
                                             LLVMPointerType(t_i8(&g), 0), ""));
        }
      }
      if (plan->partition_count > 1 && plan->slot_partition_shift > 0) {
        /* S6: a builder owns the slot range that its keys hash into, so the
         * guard is on the first slot, not on the key's low bits. */
        LLVMValueRef index = LLVMBuildLoad2(
            g.builder, t_i64(&g),
            typed(&g, field(&g, offsetof(aigen_join_io, partition_index)),
                  t_i64(&g)),
            "partition");
        /* Bucket ownership: the slot's top bucket bits pick the owner. When the
         * bucket count equals the worker count this is the plain slot-range
         * guard; with 256 two-level buckets each worker owns interleaved buckets
         * (bucket & (workers-1)), so builders still never share a bucket. */
        LLVMValueRef owner = LLVMBuildLShr(
            g.builder, emit_slot_for(&g, key),
            c_i64(&g, (int64_t)plan->slot_partition_shift), "slot.owner");
        owner = LLVMBuildAnd(
            g.builder, owner, c_i64(&g, (int64_t)(plan->partition_count - 1)),
            "slot.bucket.owner");
        LLVMValueRef mine =
            LLVMBuildICmp(g.builder, LLVMIntEQ, owner, index, "build.mine");
        LLVMBasicBlockRef proceed =
            LLVMAppendBasicBlockInContext(context, g.function, "build.owned");
        LLVMBuildCondBr(g.builder, mine, proceed, build_next);
        LLVMPositionBuilderAtEnd(g.builder, proceed);
      } else if (plan->partition_count > 1 && !plan->no_key_partition) {
        /* Partition p owns the keys whose low bits equal p; other rows belong
         * to another instance's table and must not be inserted here. */
        LLVMValueRef mask = c_i64(&g, (int64_t)(plan->partition_count - 1));
        LLVMValueRef index = LLVMBuildLoad2(
            g.builder, t_i64(&g),
            typed(&g, field(&g, offsetof(aigen_join_io, partition_index)),
                  t_i64(&g)),
            "partition");
        LLVMValueRef mine =
            LLVMBuildICmp(g.builder, LLVMIntEQ,
                          LLVMBuildAnd(g.builder, key, mask, ""), index, "");
        LLVMBasicBlockRef proceed =
            LLVMAppendBasicBlockInContext(context, g.function, "build.mine");
        LLVMBuildCondBr(g.builder, mine, proceed, build_next);
        LLVMPositionBuilderAtEnd(g.builder, proceed);
      }
      g.row_for_slot = build_index;
      if (!emit_probe_chain(&g, key, &build_empty, &build_occupied, &slot))
        return NULL;

      g.row_for_slot = NULL;
      LLVMPositionBuilderAtEnd(g.builder, build_empty);
      emit_claim_slot(&g, slot);
      emit_store_key(&g, slot, key);
      if (plan->runtime_filter && plan->bloom_bits != 0) {
        if (plan->bitmap_filter)
          emit_bitmap_set(&g, key);
        else
          emit_bloom_set(&g, key);
      }
      {
        size_t carried_index;
        for (carried_index = 0; carried_index < layout->carried_count;
             ++carried_index) {
          LLVMValueRef value = column_value(
              &g,
              pointer_slot(&g, offsetof(aigen_join_io, carried_columns),
                           carried_index),
              build_index, t_i32(&g), 4);
          LLVMValueRef slot_base = LLVMBuildMul(
              g.builder, slot, c_i64(&g, AIGEN_JOIN_MAX_CARRIED), "");
          LLVMValueRef linear = LLVMBuildAdd(
              g.builder, slot_base, c_i64(&g, (int64_t)carried_index), "");
          LLVMValueRef carried =
              pointer_slot(&g, offsetof(aigen_join_io, carried), 0);
          LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
              g.builder, t_i32(&g), typed(&g, carried, t_i32(&g)), &linear, 1,
              "");
          LLVMSetAlignment(LLVMBuildStore(g.builder, value, pointer), 4);
        }
      }
      LLVMBuildBr(g.builder, build_next);

      LLVMPositionBuilderAtEnd(g.builder, build_occupied);
      LLVMBuildBr(g.builder, build_next);
    }

    LLVMPositionBuilderAtEnd(g.builder, build_next);
    {
      LLVMValueRef following =
          LLVMBuildAdd(g.builder, build_index, one, "bi.next");
      LLVMBuildBr(g.builder, build_rows);
      LLVMAddIncoming(build_index, &zero, &entry, 1);
      LLVMAddIncoming(build_index, &following, &build_next, 1);
    }
  }
  /* ---- probe side ------------------------------------------------------- */
  /* S4 (scripts/formal_join.py): the row window decides which rows a worker
   * sees, so the scan starts at the window's first row. Starting at zero and
   * skipping inside the body makes a worker whose window begins later exit on
   * its first compare and contribute nothing. The window is computed in a block
   * that dominates the loop header, so its value can seed the loop phi. */
  LLVMPositionBuilderAtEnd(g.builder, latch);
  LLVMBuildBr(g.builder, probe_start);
  LLVMPositionBuilderAtEnd(g.builder, probe_start);
  {
    LLVMValueRef begin = LLVMBuildLoad2(
        g.builder, t_i64(&g),
        typed(&g, field(&g, offsetof(aigen_join_io, row_begin)), t_i64(&g)),
        "row.begin");
    LLVMValueRef end = LLVMBuildLoad2(
        g.builder, t_i64(&g),
        typed(&g, field(&g, offsetof(aigen_join_io, row_end)), t_i64(&g)),
        "row.end");
    LLVMValueRef bounded = LLVMBuildICmp(g.builder, LLVMIntNE, end, zero, "");
    window_low = LLVMBuildSelect(g.builder, bounded, begin, zero, "window.low");
    window_high =
        LLVMBuildSelect(g.builder, bounded, end, probe_rows_value, "window.high");
    if (plan->granule_filter) {
      block_end_slot = LLVMBuildAlloca(g.builder, t_i64(&g), "granule.end.slot");
      LLVMSetAlignment(LLVMBuildStore(g.builder, zero, block_end_slot), 8);
    }
    LLVMBuildBr(g.builder, probe_rows);
  }

  /* Branchless predicate scan: evaluate the predicate for a 16-row block into
   * one i64 mask without a data-dependent branch, then resolve set rows in
   * ascending order so floating-point accumulation order is unchanged. */
  if (plan->block_predicate && plan->batch <= 1) {
    const int lanes = 16;
    LLVMBasicBlockRef mask_row = LLVMAppendBasicBlockInContext(
        context, g.function, "probe.mask.row");
    LLVMBasicBlockRef advance = LLVMAppendBasicBlockInContext(
        context, g.function, "probe.mask.advance");
    LLVMBasicBlockRef probe_empty;
    LLVMBasicBlockRef probe_occupied;
    LLVMValueRef block_base;
    LLVMValueRef initial_mask;
    LLVMValueRef mask;
    LLVMValueRef next_mask;
    LLVMValueRef row_index;
    LLVMValueRef slot = NULL;
    int lane;

    LLVMPositionBuilderAtEnd(g.builder, probe_rows);
    block_base = LLVMBuildPhi(g.builder, t_i64(&g), "block.base");
    {
      LLVMValueRef run_probe = LLVMBuildLoad2(
          g.builder, t_i64(&g),
          typed(&g, field(&g, offsetof(aigen_join_io, run_probe)), t_i64(&g)),
          "run.probe.block");
      LLVMValueRef more = LLVMBuildAnd(
          g.builder,
          LLVMBuildICmp(g.builder, LLVMIntNE, run_probe, zero, ""),
          LLVMBuildICmp(g.builder, LLVMIntULT, block_base, window_high, ""),
          "probe.more.block");
      LLVMBuildCondBr(g.builder, more, probe_body, count_loop);
    }

    LLVMPositionBuilderAtEnd(g.builder, probe_body);
    initial_mask = zero;
    for (lane = 0; lane < lanes; ++lane) {
      LLVMValueRef lane_index = c_i64(&g, lane);
      LLVMValueRef row = LLVMBuildAdd(g.builder, block_base, lane_index, "");
      LLVMValueRef in_range =
          LLVMBuildICmp(g.builder, LLVMIntULT, row, window_high, "");
      LLVMValueRef safe =
          LLVMBuildSelect(g.builder, in_range, row, block_base, "");
      LLVMValueRef keep = emit_predicates(
          &g, safe, plan->probe.predicates, layout->probe_predicates,
          layout->probe_predicate_rhs, layout->probe_predicate_count,
          offsetof(aigen_join_io, probe_predicate_columns));
      LLVMValueRef selected =
          keep == NULL ? in_range
                       : LLVMBuildAnd(g.builder, keep, in_range, "");
      LLVMValueRef bit = LLVMBuildShl(
          g.builder,
          LLVMBuildZExt(g.builder, selected, t_i64(&g), ""), lane_index, "");
      initial_mask = LLVMBuildOr(g.builder, initial_mask, bit, "");
    }
    LLVMBuildBr(g.builder, probe_key);

    LLVMPositionBuilderAtEnd(g.builder, probe_key);
    mask = LLVMBuildPhi(g.builder, t_i64(&g), "block.mask");
    {
      LLVMValueRef nonempty =
          LLVMBuildICmp(g.builder, LLVMIntNE, mask, zero, "");
      LLVMBuildCondBr(g.builder, nonempty, mask_row, advance);
    }

    LLVMPositionBuilderAtEnd(g.builder, mask_row);
    row_index =
        LLVMBuildAdd(g.builder, block_base, emit_cttz_i64(&g, mask), "");
    next_mask = LLVMBuildAnd(
        g.builder, mask, LLVMBuildSub(g.builder, mask, one, ""), "");
    {
      LLVMValueRef probe_key_value = column_value(
          &g, pointer_slot(&g, offsetof(aigen_join_io, probe_key), 0),
          row_index, t_i32(&g), 4);
      LLVMValueRef key =
          LLVMBuildSExt(g.builder, probe_key_value, t_i64(&g), "");
      if (plan->partition_count > 1 && !plan->no_key_partition &&
          !plan->no_probe_partition) {
        LLVMValueRef partition_mask =
            c_i64(&g, (int64_t)(plan->partition_count - 1));
        LLVMValueRef index = LLVMBuildLoad2(
            g.builder, t_i64(&g),
            typed(&g, field(&g, offsetof(aigen_join_io, partition_index)),
                  t_i64(&g)),
            "partition");
        LLVMValueRef mine = LLVMBuildICmp(
            g.builder, LLVMIntEQ,
            LLVMBuildAnd(g.builder, key, partition_mask, ""), index, "");
        LLVMBasicBlockRef proceed = LLVMAppendBasicBlockInContext(
            context, g.function, "probe.mine.block");
        LLVMBuildCondBr(g.builder, mine, proceed, probe_next);
        LLVMPositionBuilderAtEnd(g.builder, proceed);
      }
      if (plan->prefetch_distance > 0) {
        LLVMValueRef probe_keys_base =
            pointer_slot(&g, offsetof(aigen_join_io, probe_key), 0);
        LLVMValueRef keys_base =
            pointer_slot(&g, offsetof(aigen_join_io, keys), 0);
        LLVMValueRef sums_base =
            pointer_slot(&g, offsetof(aigen_join_io, sums), 0);
        int step;
        for (step = 1; step <= plan->prefetch_distance; ++step) {
          LLVMValueRef next_row =
              LLVMBuildAdd(g.builder, row_index, c_i64(&g, step), "");
          LLVMValueRef in_range =
              LLVMBuildICmp(g.builder, LLVMIntULT, next_row, window_high, "");
          LLVMValueRef safe_row =
              LLVMBuildSelect(g.builder, in_range, next_row, row_index, "");
          LLVMValueRef next_key = LLVMBuildSExt(
              g.builder,
              column_value(&g, probe_keys_base, safe_row, t_i32(&g), 4),
              t_i64(&g), "");
          LLVMValueRef next_slot = emit_slot_for(&g, next_key);
          LLVMValueRef key_pointer = LLVMBuildInBoundsGEP2(
              g.builder, t_i32(&g), typed(&g, keys_base, t_i32(&g)),
              &next_slot, 1, "");
          LLVMValueRef sums_linear = LLVMBuildMul(
              g.builder, next_slot,
              c_i64(&g, (int64_t)aigen_join_sums_stride(g.plan)), "");
          LLVMValueRef sums_pointer = LLVMBuildInBoundsGEP2(
              g.builder, t_f64(&g), typed(&g, sums_base, t_f64(&g)),
              &sums_linear, 1, "");
          emit_prefetch(
              &g, LLVMBuildBitCast(g.builder, key_pointer,
                                   LLVMPointerType(t_i8(&g), 0), ""));
          emit_prefetch(
              &g, LLVMBuildBitCast(g.builder, sums_pointer,
                                   LLVMPointerType(t_i8(&g), 0), ""));
        }
      }
      if (plan->runtime_filter && plan->bloom_bits != 0) {
        LLVMValueRef maybe = plan->bitmap_filter
                                ? emit_bitmap_maybe(&g, key)
                                : emit_bloom_maybe(&g, key);
        if (maybe == NULL)
          return NULL;
        LLVMBasicBlockRef chain =
            LLVMAppendBasicBlockInContext(context, g.function, "probe.chain.block");
        LLVMBuildCondBr(g.builder, maybe, chain, probe_next);
        LLVMPositionBuilderAtEnd(g.builder, chain);
      }
      if (!emit_probe_chain(&g, key, &probe_empty, &probe_occupied, &slot))
        return NULL;
      LLVMPositionBuilderAtEnd(g.builder, probe_empty);
      LLVMBuildBr(g.builder, probe_next);
      LLVMPositionBuilderAtEnd(g.builder, probe_occupied);
      {
        size_t aggregate_index;
        for (aggregate_index = 0; aggregate_index < plan->aggregate_count;
             ++aggregate_index) {
          const aigen_aggregate *aggregate =
              &plan->aggregates[aggregate_index];
          LLVMValueRef value;
          LLVMValueRef linear;
          LLVMValueRef sums;
          LLVMValueRef pointer;
          LLVMValueRef current;
          if (aggregate->kind == AIGEN_AGG_COUNT)
            continue;
          value = emit_expression(&g, aggregate->value, row_index);
          if (value == NULL)
            return NULL;
          value = emit_gate_value(&g, aggregate, aggregate_index, value, slot);
          linear = LLVMBuildAdd(
              g.builder,
              LLVMBuildMul(g.builder, slot,
                           c_i64(&g, (int64_t)aigen_join_sums_stride(g.plan)),
                           ""),
              c_i64(&g, (int64_t)aggregate_index), "");
          sums = pointer_slot(&g, offsetof(aigen_join_io, sums), 0);
          pointer = LLVMBuildInBoundsGEP2(
              g.builder, t_f64(&g), typed(&g, sums, t_f64(&g)), &linear, 1,
              "");
          current = LLVMBuildLoad2(g.builder, t_f64(&g), pointer, "");
          LLVMSetAlignment(current, 8);
          LLVMSetAlignment(
              LLVMBuildStore(
                  g.builder, LLVMBuildFAdd(g.builder, current, value, ""),
                  pointer),
              8);
        }
        increment_count(&g, slot);
      }
      LLVMBuildBr(g.builder, probe_next);
    }

    LLVMPositionBuilderAtEnd(g.builder, probe_next);
    LLVMBuildBr(g.builder, probe_key);
    LLVMAddIncoming(mask, &initial_mask, &probe_body, 1);
    LLVMAddIncoming(mask, &next_mask, &probe_next, 1);

    LLVMPositionBuilderAtEnd(g.builder, advance);
    {
      LLVMValueRef next_base =
          LLVMBuildAdd(g.builder, block_base, c_i64(&g, lanes), "");
      LLVMBuildBr(g.builder, probe_rows);
      LLVMAddIncoming(block_base, &window_low, &probe_start, 1);
      LLVMAddIncoming(block_base, &next_base, &advance, 1);
    }
    goto count_groups;
  }

  /* Batched probe: `plan->batch` rows per iteration. Phase one computes the
   * key and slot for every lane and issues the prefetches; phase two resolves
   * the chains one after another, so several memory accesses are in flight at
   * once. S3 in scripts/formal_join.py: every row exactly once, tails included. */
  if (plan->batch > 1) {
    const int lanes = plan->batch > 8 ? 8 : plan->batch;
    LLVMBasicBlockRef lane_entry[8];
    LLVMBasicBlockRef lane_pred[8];
    LLVMBasicBlockRef lane_chain[8];
    LLVMValueRef keys[8];
    LLVMValueRef slots[8];
    LLVMValueRef in_range[8];
    /* Resolved after the insert point moves into probe_body: these are IR
     * instructions, and emitting them while the builder sits in a terminated
     * block appends code after its terminator. */
    LLVMValueRef probe_keys_base;
    LLVMValueRef keys_base;
    LLVMValueRef sums_base;
    int lane;

    LLVMPositionBuilderAtEnd(g.builder, probe_rows);
    probe_index = LLVMBuildPhi(g.builder, t_i64(&g), "pi");
    {
      /* run_probe gates the batched loop exactly like the scalar one. Without it a
       * caller that runs the build phase alone (the grid's two-phase arms, the
       * bench's phase split) probes anyway, so every row is counted twice. */
      LLVMValueRef more = LLVMBuildAnd(
          g.builder,
          LLVMBuildICmp(g.builder, LLVMIntNE,
                        LLVMBuildLoad2(g.builder, t_i64(&g),
                                       typed(&g, field(&g, offsetof(aigen_join_io,
                                                                   run_probe)),
                                             t_i64(&g)),
                                       "run.probe.batch"),
                        zero, ""),
          LLVMBuildICmp(g.builder, LLVMIntULT, probe_index, window_high, ""),
          "probe.more.batch");
      LLVMBuildCondBr(g.builder, more, probe_body, count_loop);
    }

    /* Every lane block exists before any branch names it: a branch to a block
     * that does not exist yet is a null pointer inside LLVM. */
    for (lane = 0; lane < lanes; ++lane) {
      lane_entry[lane] = LLVMAppendBasicBlockInContext(context, g.function, "lane");
      lane_pred[lane] = LLVMAppendBasicBlockInContext(context, g.function, "lane.pred");
      lane_chain[lane] = LLVMAppendBasicBlockInContext(context, g.function, "lane.chain");
    }

    LLVMPositionBuilderAtEnd(g.builder, probe_body);
    probe_keys_base = pointer_slot(&g, offsetof(aigen_join_io, probe_key), 0);
    keys_base = pointer_slot(&g, offsetof(aigen_join_io, keys), 0);
    sums_base = pointer_slot(&g, offsetof(aigen_join_io, sums), 0);
    for (lane = 0; lane < lanes; ++lane) {
      LLVMValueRef row = LLVMBuildAdd(g.builder, probe_index, c_i64(&g, lane), "");
      /* A lane past the window end belongs to no worker: skip it (S3). */
      LLVMValueRef range =
          LLVMBuildICmp(g.builder, LLVMIntULT, row, window_high, "");
      LLVMValueRef safe = LLVMBuildSelect(g.builder, range, row, probe_index, "");
      LLVMValueRef raw =
          column_value(&g, probe_keys_base, safe, t_i32(&g), 4);
      keys[lane] = LLVMBuildSExt(g.builder, raw, t_i64(&g), "");
      slots[lane] = emit_slot_for(&g, keys[lane]);
      in_range[lane] = range;
      {
        LLVMValueRef key_pointer = LLVMBuildInBoundsGEP2(
            g.builder, t_i32(&g), typed(&g, keys_base, t_i32(&g)), &slots[lane],
            1, "");
        LLVMValueRef sums_linear = LLVMBuildMul(
            g.builder, slots[lane], c_i64(&g, (int64_t)aigen_join_sums_stride(g.plan)), "");
        LLVMValueRef sums_pointer = LLVMBuildInBoundsGEP2(
            g.builder, t_f64(&g), typed(&g, sums_base, t_f64(&g)),
            &sums_linear, 1, "");
        emit_prefetch(&g, LLVMBuildBitCast(g.builder, key_pointer,
                                           LLVMPointerType(t_i8(&g), 0), ""));
        emit_prefetch(&g, LLVMBuildBitCast(g.builder, sums_pointer,
                                           LLVMPointerType(t_i8(&g), 0), ""));
      }
    }
    LLVMBuildBr(g.builder, lane_entry[0]);

    for (lane = 0; lane < lanes; ++lane) {
      LLVMBasicBlockRef chain_next =
          lane + 1 < lanes ? lane_entry[lane + 1] : probe_next;
      LLVMValueRef row;

      /* Position first, then build: an instruction built while the builder sits
       * in a terminated block is appended after that block's terminator. */
      LLVMPositionBuilderAtEnd(g.builder, lane_entry[lane]);
      row = LLVMBuildAdd(g.builder, probe_index, c_i64(&g, lane), "");
      LLVMBuildCondBr(g.builder, in_range[lane], lane_pred[lane], chain_next);

      LLVMPositionBuilderAtEnd(g.builder, lane_pred[lane]);
      {
        LLVMValueRef keep = emit_predicates(
            &g, row, plan->probe.predicates, layout->probe_predicates,
            layout->probe_predicate_rhs, layout->probe_predicate_count,
            offsetof(aigen_join_io, probe_predicate_columns));
        if (keep == NULL)
          return NULL;
        LLVMBuildCondBr(g.builder, keep, lane_chain[lane], chain_next);
      }

      LLVMPositionBuilderAtEnd(g.builder, lane_chain[lane]);
      {
        LLVMBasicBlockRef empty = NULL;
        LLVMBasicBlockRef occupied = NULL;
        LLVMValueRef slot = NULL;
        size_t aggregate_index;
        if (!emit_probe_chain(&g, keys[lane], &empty, &occupied, &slot))
          return NULL;
        LLVMPositionBuilderAtEnd(g.builder, empty);
        LLVMBuildBr(g.builder, chain_next);
        LLVMPositionBuilderAtEnd(g.builder, occupied);
        for (aggregate_index = 0; aggregate_index < plan->aggregate_count;
             ++aggregate_index) {
          const aigen_aggregate *aggregate = &plan->aggregates[aggregate_index];
          LLVMValueRef value;
          LLVMValueRef linear;
          LLVMValueRef pointer;
          LLVMValueRef current;
          if (aggregate->kind == AIGEN_AGG_COUNT)
            continue;
          value = emit_expression(&g, aggregate->value, row);
          if (value == NULL)
            return NULL;
          value = emit_gate_value(&g, aggregate, aggregate_index, value, slot);
          linear = LLVMBuildAdd(
              g.builder,
              LLVMBuildMul(g.builder, slot, c_i64(&g, (int64_t)aigen_join_sums_stride(g.plan)), ""),
              c_i64(&g, (int64_t)aggregate_index), "");
          pointer = LLVMBuildInBoundsGEP2(g.builder, t_f64(&g),
                                          typed(&g, sums_base, t_f64(&g)),
                                          &linear, 1, "");
          current = LLVMBuildLoad2(g.builder, t_f64(&g), pointer, "");
          LLVMSetAlignment(current, 8);
          LLVMSetAlignment(
              LLVMBuildStore(
                  g.builder,
                  LLVMBuildFAdd(g.builder, current, value, ""), pointer),
              8);
        }
        increment_count(&g, slot);
        LLVMBuildBr(g.builder, chain_next);
      }
    }

    LLVMPositionBuilderAtEnd(g.builder, probe_next);
    {
      LLVMValueRef following = LLVMBuildAdd(
          g.builder, probe_index, c_i64(&g, lanes), "pi.next");
      LLVMBuildBr(g.builder, probe_rows);
      LLVMAddIncoming(probe_index, &window_low, &probe_start, 1);
      LLVMAddIncoming(probe_index, &following, &probe_next, 1);
    }
    /* probe_key is unreachable in batched mode; terminate it so the module
     * verifies without pretending it is part of the loop. */
    LLVMPositionBuilderAtEnd(g.builder, probe_key);
    LLVMBuildUnreachable(g.builder);
    LLVMPositionBuilderAtEnd(g.builder, count_loop);
    goto count_groups;
  }

  LLVMPositionBuilderAtEnd(g.builder, probe_rows);
  probe_index = LLVMBuildPhi(g.builder, t_i64(&g), "pi");
  {
    LLVMValueRef run_probe = LLVMBuildLoad2(
        g.builder, t_i64(&g),
        typed(&g, field(&g, offsetof(aigen_join_io, run_probe)), t_i64(&g)),
        "run.probe");
    LLVMValueRef more = LLVMBuildAnd(
        g.builder,
        LLVMBuildICmp(g.builder, LLVMIntNE, run_probe, zero, ""),
        LLVMBuildICmp(g.builder, LLVMIntULT, probe_index, window_high, ""),
        "probe.more");
    LLVMBuildCondBr(g.builder, more,
                    plan->granule_filter ? probe_granule : probe_body,
                    count_loop);
  }

  if (plan->granule_filter) {
    LLVMPositionBuilderAtEnd(g.builder, probe_granule);
    {
      LLVMValueRef block_end =
          LLVMBuildLoad2(g.builder, t_i64(&g), block_end_slot, "");
      LLVMSetAlignment(block_end, 8);
      LLVMValueRef within =
          LLVMBuildICmp(g.builder, LLVMIntULT, probe_index, block_end, "");
      LLVMBuildCondBr(g.builder, within, probe_body, probe_granule_check);
    }
    LLVMPositionBuilderAtEnd(g.builder, probe_granule_check);
    {
      LLVMValueRef raw_end = LLVMBuildAdd(g.builder, probe_index,
                                          c_i64(&g, 256), "granule.raw.end");
      LLVMValueRef capped = LLVMBuildSelect(
          g.builder,
          LLVMBuildICmp(g.builder, LLVMIntULT, raw_end, window_high, ""),
          raw_end, window_high, "granule.end");
      LLVMValueRef last_row = LLVMBuildSub(g.builder, capped, one, "");
      LLVMValueRef probe_keys_base =
          pointer_slot(&g, offsetof(aigen_join_io, probe_key), 0);
      LLVMValueRef first_key = LLVMBuildSExt(
          g.builder,
          column_value(&g, probe_keys_base, probe_index, t_i32(&g), 4),
          t_i64(&g), "");
      LLVMValueRef last_key = LLVMBuildSExt(
          g.builder,
          column_value(&g, probe_keys_base, last_row, t_i32(&g), 4),
          t_i64(&g), "");
      LLVMValueRef below =
          LLVMBuildICmp(g.builder, LLVMIntSLT, last_key,
                        c_i64(&g, layout->granule_key_min), "");
      LLVMValueRef above =
          LLVMBuildICmp(g.builder, LLVMIntSGT, first_key,
                        c_i64(&g, layout->granule_key_max), "");
      LLVMValueRef skip =
          layout->granule_has_keys
              ? LLVMBuildOr(g.builder, below, above, "granule.skip")
              : LLVMConstInt(LLVMInt1TypeInContext(g.context), 1, 0);
      LLVMSetAlignment(LLVMBuildStore(g.builder, capped, block_end_slot), 8);
      LLVMBuildCondBr(g.builder, skip, probe_granule_skip, probe_body);
      LLVMPositionBuilderAtEnd(g.builder, probe_granule_skip);
      LLVMBuildBr(g.builder, probe_rows);
      LLVMAddIncoming(probe_index, &capped, &probe_granule_skip, 1);
    }
  }

  LLVMPositionBuilderAtEnd(g.builder, probe_body);
  {
    LLVMValueRef keep = emit_predicates(
        &g, probe_index, plan->probe.predicates, layout->probe_predicates,
        layout->probe_predicate_rhs, layout->probe_predicate_count,
        offsetof(aigen_join_io, probe_predicate_columns));
    if (keep == NULL)
      LLVMBuildBr(g.builder, probe_next);
    else
      LLVMBuildCondBr(g.builder, keep, probe_key, probe_next);
  }

  LLVMPositionBuilderAtEnd(g.builder, probe_key);
  {
    LLVMValueRef probe_key_value =
        column_value(&g, pointer_slot(&g, offsetof(aigen_join_io, probe_key), 0),
                     probe_index, t_i32(&g), 4);
    LLVMValueRef key = LLVMBuildSExt(g.builder, probe_key_value, t_i64(&g), "");
    if (plan->partition_count > 1 && !plan->no_key_partition &&
        !plan->no_probe_partition) {
      LLVMValueRef mask = c_i64(&g, (int64_t)(plan->partition_count - 1));
      LLVMValueRef index = LLVMBuildLoad2(
          g.builder, t_i64(&g),
          typed(&g, field(&g, offsetof(aigen_join_io, partition_index)),
                t_i64(&g)),
          "partition");
      LLVMValueRef mine = LLVMBuildICmp(
          g.builder, LLVMIntEQ, LLVMBuildAnd(g.builder, key, mask, ""), index,
          "");
      LLVMBasicBlockRef proceed =
          LLVMAppendBasicBlockInContext(context, g.function, "probe.mine");
      LLVMBuildCondBr(g.builder, mine, proceed, probe_next);
      LLVMPositionBuilderAtEnd(g.builder, proceed);
    }
    if (plan->prefetch_distance > 0) {
      /* Deeper prefetch: every iteration requests the table line for the rows it
       * will probe a few iterations later, so the miss is in flight before the
       * chain needs it. Slot arithmetic is one multiply-shift per row. */
      LLVMValueRef probe_keys_base =
          pointer_slot(&g, offsetof(aigen_join_io, probe_key), 0);
      LLVMValueRef keys_base = pointer_slot(&g, offsetof(aigen_join_io, keys), 0);
      LLVMValueRef sums_base = pointer_slot(&g, offsetof(aigen_join_io, sums), 0);
      int step;
      for (step = 1; step <= plan->prefetch_distance; ++step) {
        LLVMValueRef next_row = LLVMBuildAdd(g.builder, probe_index,
                                             c_i64(&g, step), "");
        LLVMValueRef in_range =
            LLVMBuildICmp(g.builder, LLVMIntULT, next_row, window_high, "");
        LLVMValueRef safe_row =
            LLVMBuildSelect(g.builder, in_range, next_row, probe_index, "");
        LLVMValueRef next_key = LLVMBuildSExt(
            g.builder,
            column_value(&g, probe_keys_base, safe_row, t_i32(&g), 4),
            t_i64(&g), "");
        LLVMValueRef next_slot = emit_slot_for(&g, next_key);
        LLVMValueRef key_pointer = LLVMBuildInBoundsGEP2(
            g.builder, t_i32(&g), typed(&g, keys_base, t_i32(&g)), &next_slot,
            1, "");
        LLVMValueRef sums_linear = LLVMBuildMul(
            g.builder, next_slot, c_i64(&g, (int64_t)aigen_join_sums_stride(g.plan)), "");
        LLVMValueRef sums_pointer = LLVMBuildInBoundsGEP2(
            g.builder, t_f64(&g), typed(&g, sums_base, t_f64(&g)),
            &sums_linear, 1, "");
        emit_prefetch(&g, LLVMBuildBitCast(g.builder, key_pointer,
                                           LLVMPointerType(t_i8(&g), 0), ""));
        emit_prefetch(&g, LLVMBuildBitCast(g.builder, sums_pointer,
                                           LLVMPointerType(t_i8(&g), 0), ""));
      }
    }
    if (plan->runtime_filter && plan->bloom_bits != 0) {
      /* Runtime filter first: two bit tests reject rows that cannot be in the
       * build side without any table traffic. */
      LLVMValueRef maybe = plan->bitmap_filter
                              ? emit_bitmap_maybe(&g, key)
                              : emit_bloom_maybe(&g, key);
      if (maybe == NULL)
        return NULL;
      {
        LLVMBasicBlockRef chain =
            LLVMAppendBasicBlockInContext(context, g.function, "probe.chain");
        LLVMBuildCondBr(g.builder, maybe, chain, probe_next);
        LLVMPositionBuilderAtEnd(g.builder, chain);
      }
    }
    if (!emit_probe_chain(&g, key, &probe_empty, &probe_occupied, &slot))
      return NULL;

    /* No build row: inner-join miss, drop the row. */
    LLVMPositionBuilderAtEnd(g.builder, probe_empty);
    LLVMBuildBr(g.builder, probe_next);

    LLVMPositionBuilderAtEnd(g.builder, probe_occupied);
    {
      size_t aggregate_index;
      for (aggregate_index = 0; aggregate_index < plan->aggregate_count;
           ++aggregate_index) {
        const aigen_aggregate *aggregate = &plan->aggregates[aggregate_index];
        LLVMValueRef value;
        LLVMValueRef linear;
        LLVMValueRef sums;
        LLVMValueRef pointer;
        LLVMValueRef current;
        if (aggregate->kind == AIGEN_AGG_COUNT)
          continue;
        value = emit_expression(&g, aggregate->value, probe_index);
        if (value == NULL)
          return NULL;
        value = emit_gate_value(&g, aggregate, aggregate_index, value, slot);
        linear = LLVMBuildAdd(
            g.builder,
            LLVMBuildMul(g.builder, slot,
                         c_i64(&g, (int64_t)aigen_join_sums_stride(g.plan)), ""),
            c_i64(&g, (int64_t)aggregate_index), "");
        sums = pointer_slot(&g, offsetof(aigen_join_io, sums), 0);
        pointer = LLVMBuildInBoundsGEP2(g.builder, t_f64(&g),
                                        typed(&g, sums, t_f64(&g)), &linear, 1,
                                        "");
        current = LLVMBuildLoad2(g.builder, t_f64(&g), pointer, "");
        LLVMSetAlignment(current, 8);
        LLVMSetAlignment(
            LLVMBuildStore(
                g.builder, LLVMBuildFAdd(g.builder, current, value, ""), pointer),
            8);
      }
      increment_count(&g, slot);
    }
    LLVMBuildBr(g.builder, probe_next);
  }

  LLVMPositionBuilderAtEnd(g.builder, probe_next);
  {
    LLVMValueRef following =
        LLVMBuildAdd(g.builder, probe_index, one, "pi.next");
    LLVMBuildBr(g.builder, probe_rows);
    LLVMAddIncoming(probe_index, &window_low, &probe_start, 1);
    LLVMAddIncoming(probe_index, &following, &probe_next, 1);
  }

  /* ---- count groups ----------------------------------------------------- */
count_groups:
  LLVMPositionBuilderAtEnd(g.builder, count_loop);
  {
    LLVMBasicBlockRef count_start = probe_rows;
    if (plan->defer_build_count == 2) {
      /* Check invariant phase flags once, before loading any table slot. */
      LLVMBasicBlockRef count_rows = LLVMAppendBasicBlockInContext(
          context, g.function, "count.scan");
      LLVMBasicBlockRef skipped = LLVMAppendBasicBlockInContext(
          context, g.function, "count.deferred");
      LLVMValueRef building = LLVMBuildICmp(
          g.builder, LLVMIntNE,
          load_i64_field(&g, offsetof(aigen_join_io, run_build)), zero, "");
      LLVMValueRef probing = LLVMBuildICmp(
          g.builder, LLVMIntNE,
          load_i64_field(&g, offsetof(aigen_join_io, run_probe)), zero, "");
      LLVMValueRef clearing = LLVMBuildICmp(
          g.builder, LLVMIntNE,
          load_i64_field(&g, offsetof(aigen_join_io, clear_on_count)), zero, "");
      LLVMValueRef required = LLVMBuildOr(
          g.builder, LLVMBuildNot(g.builder, building, ""),
          LLVMBuildOr(g.builder, probing, clearing, ""), "count.required");
      LLVMBuildCondBr(g.builder, required, count_rows, skipped);
      LLVMPositionBuilderAtEnd(g.builder, skipped);
      LLVMSetAlignment(LLVMBuildStore(g.builder, zero,
          typed(&g, field(&g, offsetof(aigen_join_io, groups_seen)), t_i64(&g))), 8);
      LLVMBuildRetVoid(g.builder);
      count_start = count_loop;
      count_loop = count_rows;
      LLVMPositionBuilderAtEnd(g.builder, count_loop);
    }
    LLVMValueRef index = LLVMBuildPhi(g.builder, t_i64(&g), "ci");
    LLVMValueRef seen = LLVMBuildPhi(g.builder, t_i64(&g), "seen");
    LLVMValueRef more =
        LLVMBuildICmp(g.builder, LLVMIntULT, index, capacity_value, "");
    if (plan->defer_build_count == 1) {
      /* Split-phase callers discard build-only groups_seen. Do not read the
       * shared table before all builders have joined; explicit clear overrides
       * the deferral, including when probe is disabled. */
      LLVMValueRef building = LLVMBuildICmp(
          g.builder, LLVMIntNE,
          load_i64_field(&g, offsetof(aigen_join_io, run_build)), zero, "");
      LLVMValueRef probing = LLVMBuildICmp(
          g.builder, LLVMIntNE,
          load_i64_field(&g, offsetof(aigen_join_io, run_probe)), zero, "");
      LLVMValueRef clearing = LLVMBuildICmp(
          g.builder, LLVMIntNE,
          load_i64_field(&g, offsetof(aigen_join_io, clear_on_count)), zero, "");
      LLVMValueRef required = LLVMBuildOr(
          g.builder, LLVMBuildNot(g.builder, building, ""),
          LLVMBuildOr(g.builder, probing, clearing, ""), "count.required");
      more = LLVMBuildAnd(g.builder, more, required, "count.more");
    }
    /* The only edge into count.rows is the probe header's exit. */
    LLVMBuildCondBr(g.builder, more, count_body, finish);

    LLVMPositionBuilderAtEnd(g.builder, count_body);
    {
      /* Occupied is the negation of empty, so there is exactly one definition of
       * "empty" shared by build, probe and this count. */
      LLVMValueRef empty = emit_slot_empty(&g, index);
      LLVMBasicBlockRef clear_body =
          LLVMAppendBasicBlockInContext(context, g.function, "count.clear");
      LLVMBasicBlockRef count_next =
          LLVMAppendBasicBlockInContext(context, g.function, "count.next");
      LLVMValueRef clear_requested = LLVMBuildICmp(
          g.builder, LLVMIntNE,
          LLVMBuildLoad2(g.builder, t_i64(&g),
                         typed(&g, field(&g, offsetof(aigen_join_io,
                                                     clear_on_count)),
                               t_i64(&g)),
                         ""),
          zero, "clear.requested");
      LLVMValueRef nonzero = LLVMBuildXor(
          g.builder, empty,
          LLVMConstInt(LLVMInt1TypeInContext(context), 1, 0), "");
      LLVMValueRef next_index = LLVMBuildAdd(g.builder, index, one, "");
      LLVMValueRef next_seen = LLVMBuildAdd(
          g.builder, seen, LLVMBuildZExt(g.builder, nonzero, t_i64(&g), ""), "");
      LLVMBuildCondBr(g.builder, clear_requested, clear_body, count_next);
      LLVMPositionBuilderAtEnd(g.builder, clear_body);
      {
        /* Fused clear: the slot was just loaded for the count, so zeroing it here
         * costs stores without a second pass over the table. */
        LLVMValueRef keys = pointer_slot(&g, offsetof(aigen_join_io, keys), 0);
        LLVMValueRef sums = pointer_slot(&g, offsetof(aigen_join_io, sums), 0);
        LLVMValueRef key_pointer = LLVMBuildInBoundsGEP2(
            g.builder, t_i32(&g), typed(&g, keys, t_i32(&g)), &index, 1, "");
        LLVMValueRef count_slot = count_pointer(&g, index);
        LLVMValueRef base = LLVMBuildMul(
            g.builder, index,
            c_i64(&g, (int64_t)aigen_join_sums_stride(g.plan)), "");
        int aggregate;
        LLVMSetAlignment(LLVMBuildStore(g.builder, c_i32(&g, 0), key_pointer), 4);
        if (g.plan->epoch_slots) {
          /* "Empty" is epoch-defined here, so clearing must invalidate the epoch
           * too -- zeroing the key alone leaves the slot occupied. */
          LLVMValueRef epochs =
              pointer_slot(&g, offsetof(aigen_join_io, epochs), 0);
          LLVMValueRef epoch_pointer = LLVMBuildInBoundsGEP2(
              g.builder, t_i32(&g), typed(&g, epochs, t_i32(&g)), &index, 1, "");
          LLVMSetAlignment(
              LLVMBuildStore(g.builder, c_i32(&g, 0), epoch_pointer), 4);
        }
        LLVMSetAlignment(
            LLVMBuildStore(g.builder,
                g.plan->compact_counts ? c_i32(&g, 0) : zero, count_slot),
            g.plan->compact_counts ? 4 : 8);
        for (aggregate = 0; aggregate < (int)aigen_join_sums_stride(g.plan);
             ++aggregate) {
          LLVMValueRef linear =
              LLVMBuildAdd(g.builder, base, c_i64(&g, aggregate), "");
          LLVMValueRef pointer = LLVMBuildInBoundsGEP2(
              g.builder, t_f64(&g), typed(&g, sums, t_f64(&g)), &linear, 1, "");
          LLVMSetAlignment(
              LLVMBuildStore(g.builder,
                             LLVMConstReal(LLVMDoubleTypeInContext(context), 0.0),
                             pointer),
              8);
        }
      }
      LLVMBuildBr(g.builder, count_next);
      LLVMPositionBuilderAtEnd(g.builder, count_next);
      LLVMAddIncoming(index, &zero, &count_start, 1);
      LLVMAddIncoming(index, &next_index, &count_next, 1);
      LLVMAddIncoming(seen, &zero, &count_start, 1);
      LLVMAddIncoming(seen, &next_seen, &count_next, 1);
      LLVMBuildBr(g.builder, count_loop);
    }
    LLVMPositionBuilderAtEnd(g.builder, finish);
    LLVMSetAlignment(
        LLVMBuildStore(g.builder, seen,
                       typed(&g, field(&g, offsetof(aigen_join_io, groups_seen)),
                             t_i64(&g))),
        8);
    LLVMBuildRetVoid(g.builder);
  }

  LLVMDisposeBuilder(g.builder);
  if (error != NULL)
    *error = NULL;
  return g.module;
}
