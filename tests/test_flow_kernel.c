#include "aigen_flow_codegen.h"
#include "aigen_flow_lane.h"
#include "flow_fixture.h"
#include "jitkit_ir.h"
#include <llvm-c/Analysis.h>

static void alias_replay(const aigen_flow_data *d, const aigen_flow_plan *p,
                         const aigen_flow_result *oracle,
                         aigen_flow_strategy strategy) {
  char error[512];
  LLVMContextRef c = LLVMContextCreate();
  LLVMModuleRef m = aigen_flow_codegen(p, d, strategy, c, error, sizeof error);
  CHECK(m);
  LLVMValueRef fn = LLVMGetNamedFunction(m, "flow_aggregate");
  unsigned mutations = 0;
  for (LLVMBasicBlockRef block = LLVMGetFirstBasicBlock(fn); block;
       block = LLVMGetNextBasicBlock(block))
    for (LLVMValueRef ins = LLVMGetFirstInstruction(block); ins;
         ins = LLVMGetNextInstruction(ins))
      if (!strcmp(LLVMGetValueName(ins), "group.stride")) {
        LLVMSetOperand(ins, 1, LLVMConstInt(LLVMInt64TypeInContext(c), 1, 0));
        ++mutations;
      }
  CHECK(mutations == 1);
  char *message = NULL;
  CHECK(!LLVMVerifyModule(m, LLVMReturnStatusAction, &message));
  LLVMDisposeMessage(message);
  aigen_flow_lane lane = {0};
  jitkit_config config = {0};
  config.opt_level = 3;
  CHECK(jitkit_create(&config, &lane.engine, error, sizeof error) == JITKIT_OK);
  CHECK(jitkit_add_module(lane.engine, m, error, sizeof error) == JITKIT_OK);
  LLVMDisposeModule(m);
  LLVMContextDispose(c);
  void *entry = NULL;
  CHECK(jitkit_lookup(lane.engine, "flow_aggregate", &entry, error,
                      sizeof error) == JITKIT_OK);
  lane.aggregate = (aigen_flow_fn)entry;
  CHECK(jitkit_lookup(lane.engine, "flow_finalize", &entry, error,
                      sizeof error) == JITKIT_OK);
  lane.finalize = (aigen_flow_fn)entry;
  aigen_flow_result mutant = aigen_flow_run(d, lane.aggregate, lane.finalize);
  CHECK(memcmp(&mutant, oracle, sizeof mutant));
  CHECK(mutant.sum[1][5] != oracle->sum[1][5]);
  CHECK(aigen_flow_release(&lane, error, sizeof error));
}
static void lane_replay(const aigen_flow_data *d, const aigen_flow_plan *p,
                        const aigen_flow_result *oracle) {
  char error[512];
  LLVMContextRef c = LLVMContextCreate();
  LLVMModuleRef m =
      aigen_flow_codegen(p, d, FLOW_PACKED, c, error, sizeof error);
  CHECK(m);
  LLVMValueRef fn = LLVMGetNamedFunction(m, "flow_aggregate");
  unsigned mutations = 0;
  for (LLVMBasicBlockRef block = LLVMGetFirstBasicBlock(fn); block;
       block = LLVMGetNextBasicBlock(block))
    for (LLVMValueRef ins = LLVMGetFirstInstruction(block); ins;
         ins = LLVMGetNextInstruction(ins))
      if (LLVMGetInstructionOpcode(ins) == LLVMInsertElement &&
          !strcmp(LLVMGetValueName(ins), "packed.lane")) {
        LLVMSetOperand(ins, 2, LLVMConstInt(LLVMInt32TypeInContext(c), 1, 0));
        ++mutations;
      }
  CHECK(mutations == 1);
  char *message = NULL;
  CHECK(!LLVMVerifyModule(m, LLVMReturnStatusAction, &message));
  LLVMDisposeMessage(message);
  aigen_flow_lane lane = {0};
  jitkit_config config = {0};
  config.opt_level = 3;
  CHECK(jitkit_create(&config, &lane.engine, error, sizeof error) == JITKIT_OK);
  CHECK(jitkit_add_module(lane.engine, m, error, sizeof error) == JITKIT_OK);
  LLVMDisposeModule(m);
  LLVMContextDispose(c);
  void *entry = NULL;
  CHECK(jitkit_lookup(lane.engine, "flow_aggregate", &entry, error,
                      sizeof error) == JITKIT_OK);
  lane.aggregate = (aigen_flow_fn)entry;
  CHECK(jitkit_lookup(lane.engine, "flow_finalize", &entry, error,
                      sizeof error) == JITKIT_OK);
  lane.finalize = (aigen_flow_fn)entry;
  aigen_flow_result mutant = aigen_flow_run(d, lane.aggregate, lane.finalize);
  CHECK(memcmp(&mutant, oracle, sizeof mutant));
  CHECK(mutant.sum[0][0] != oracle->sum[0][0] ||
        mutant.sum[0][1] != oracle->sum[0][1]);
  CHECK(aigen_flow_release(&lane, error, sizeof error));
}
static void vector_replay(const aigen_flow_data *d, const aigen_flow_plan *p,
                          const aigen_flow_result *oracle) {
  char error[512];
  LLVMContextRef c = LLVMContextCreate();
  LLVMModuleRef m =
      aigen_flow_codegen(p, d, FLOW_VECTOR, c, error, sizeof error);
  CHECK(m);
  LLVMValueRef fn = LLVMGetNamedFunction(m, "flow_aggregate");
  unsigned mutations = 0;
  for (LLVMBasicBlockRef block = LLVMGetFirstBasicBlock(fn); block;
       block = LLVMGetNextBasicBlock(block))
    for (LLVMValueRef ins = LLVMGetFirstInstruction(block); ins;
         ins = LLVMGetNextInstruction(ins))
      if (!strcmp(LLVMGetValueName(ins), "vector.active")) {
        LLVMSetOperand(ins, 1, LLVMConstNull(LLVMTypeOf(ins)));
        ++mutations;
      }
  CHECK(mutations == 1);
  char *message = NULL;
  CHECK(!LLVMVerifyModule(m, LLVMReturnStatusAction, &message));
  LLVMDisposeMessage(message);
  aigen_flow_lane lane = {0};
  jitkit_config config = {0};
  config.opt_level = 3;
  CHECK(jitkit_create(&config, &lane.engine, error, sizeof error) == JITKIT_OK);
  CHECK(jitkit_add_module(lane.engine, m, error, sizeof error) == JITKIT_OK);
  LLVMDisposeModule(m);
  LLVMContextDispose(c);
  void *entry = NULL;
  CHECK(jitkit_lookup(lane.engine, "flow_aggregate", &entry, error,
                      sizeof error) == JITKIT_OK);
  lane.aggregate = (aigen_flow_fn)entry;
  CHECK(jitkit_lookup(lane.engine, "flow_finalize", &entry, error,
                      sizeof error) == JITKIT_OK);
  lane.finalize = (aigen_flow_fn)entry;
  aigen_flow_result mutant = aigen_flow_run(d, lane.aggregate, lane.finalize);
  CHECK(memcmp(&mutant, oracle, sizeof mutant));
  CHECK(mutant.sum[0][0] != oracle->sum[0][0]);
  CHECK(aigen_flow_release(&lane, error, sizeof error));
}
static uint64_t rng_state = 0x9e3779b97f4a7c15ULL;
static uint64_t next_rand(void) {
  uint64_t x = rng_state;
  x ^= x >> 12;
  x ^= x << 25;
  x ^= x >> 27;
  rng_state = x;
  return x * 2685821657736338717ULL;
}
static aigen_flow_plan random_plan(void) {
  aigen_flow_plan p = {0};
  for (unsigned c = 0; c < 7; ++c)
    p.node[c] = (aigen_flow_node){FLOW_COLUMN, c, 0, 0};
  p.node[7] = (aigen_flow_node){FLOW_CONST, 0, 0, 100};
  p.node[8] = (aigen_flow_node){FLOW_CONST, 0, 0, 1};
  p.nodes = 9;
  unsigned derived = 2 + (unsigned)(next_rand() % 4);
  for (unsigned d = 0; d < derived; ++d) {
    unsigned op = (unsigned)(next_rand() % 3);
    if (op == 0) {
      unsigned a = (unsigned)(next_rand() % 9);
      unsigned b = (unsigned)(next_rand() % 9);
      p.node[p.nodes++] = (aigen_flow_node){FLOW_ADD, a, b, 0};
    } else if (op == 1) {
      unsigned cols[] = {1, 2, 4};
      unsigned b = cols[next_rand() % 3];
      p.node[p.nodes++] = (aigen_flow_node){FLOW_SUB, 7, b, 0};
    } else {
      unsigned a = (unsigned)(next_rand() % 9);
      unsigned choices[] = {2, 4, 7, 8};
      unsigned b = choices[next_rand() % 4];
      p.node[p.nodes++] = (aigen_flow_node){FLOW_MUL, a, b, 0};
    }
  }
  p.predicates = (unsigned)(next_rand() % 5);
  for (unsigned i = 0; i < p.predicates; ++i) {
    unsigned node = (unsigned)(next_rand() % p.nodes);
    aigen_flow_cmp cmp = (aigen_flow_cmp)(next_rand() % 3);
    uint64_t bound = node == 0 ? next_rand() % 11000 : next_rand() % 1200;
    if (node == 7)
      bound = next_rand() % 150;
    p.predicate[i] = (aigen_flow_pred){node, cmp, bound};
  }
  unsigned mode = (unsigned)(next_rand() % 3);
  if (mode == 0) {
    p.groups = 1;
  } else if (mode == 1) {
    p.group_columns = 1;
    if (next_rand() % 2) {
      p.group_column[0] = 5;
      p.group_domain[0] = 3;
      p.groups = 3;
    } else {
      p.group_column[0] = 6;
      p.group_domain[0] = 2;
      p.groups = 2;
    }
  } else {
    p.group_columns = 2;
    p.group_column[0] = 5;
    p.group_domain[0] = 3;
    p.group_column[1] = 6;
    p.group_domain[1] = 2;
    p.groups = 6;
  }
  p.sums = 1 + (unsigned)(next_rand() % AIGEN_FLOW_SUMS);
  for (unsigned s = 0; s < p.sums; ++s)
    p.sum[s] = (unsigned)(next_rand() % p.nodes);
  if (p.sums >= 2) {
    p.means = (unsigned)(next_rand() % (AIGEN_FLOW_MEANS + 1));
    for (unsigned m = 0; m < p.means; ++m) {
      unsigned sum = (unsigned)(next_rand() % p.sums);
      unsigned count = (unsigned)(next_rand() % p.sums);
      uint64_t scales[] = {1, 10, 100};
      p.mean[m] = (aigen_flow_mean){sum, count, scales[next_rand() % 3]};
    }
  }
  return p;
}
static void randomized_plans(void) {
  const unsigned rows_list[] = {0,    1,    2,    7,    13,   31,   64,  257,
                                1023, 2047, 2048, 2049, 4095, 4096, 4097};
  char error[512];
  unsigned lanes_run = 0;
  for (unsigned k = 0; k < sizeof rows_list / sizeof *rows_list; ++k) {
    aigen_flow_data d = fixture(rows_list[k]);
    aigen_flow_plan p = random_plan();
    if (!aigen_flow_admit(&p, &d, error, sizeof error)) {
      fprintf(stderr, "random plan %u not admitted: %s\n", k, error);
      exit(1);
    }
    aigen_flow_result oracle = aigen_flow_reference(&d, &p);
    for (int native = 0; native < 2; ++native)
      for (unsigned s = 0; s <= FLOW_VECTOR_SINGLEPACK; ++s) {
        aigen_flow_lane lane;
        if (!aigen_flow_prepare(&lane, &p, &d, (aigen_flow_strategy)s, native,
                                error, sizeof error)) {
          fprintf(stderr, "random plan %u prepare failed: %s\n", k, error);
          exit(1);
        }
        aigen_flow_result actual =
            aigen_flow_run(&d, lane.aggregate, lane.finalize);
        if (memcmp(&actual, &oracle, sizeof actual)) {
          fprintf(stderr,
                  "random mismatch plan %u rows %u native %d strategy %u\n", k,
                  rows_list[k], native, s);
          exit(1);
        }
        CHECK(aigen_flow_release(&lane, error, sizeof error));
        ++lanes_run;
      }
    fixture_close(&d);
  }
  CHECK(lanes_run == 300);
}
int main(void) {
  char error[512];
  const unsigned lengths[] = {0, 1, 5, 7, 2047, 2048, 2049, 4096, 4097};
  for (unsigned q = 0; q < 2; ++q)
    for (unsigned k = 0; k < sizeof lengths / sizeof *lengths; ++k) {
      aigen_flow_data d = fixture(lengths[k]);
      aigen_flow_plan p = q ? aigen_flow_q6() : aigen_flow_q1();
      if (q)
        for (uint64_t r = 0; r < d.rows; ++r)
          ((uint16_t *)d.column[0])[r] = 8766;
      if (d.rows) {
        ((uint16_t *)d.column[0])[d.rows - 1] = q ? 8766 : 10471;
        ((uint8_t *)d.column[1])[d.rows - 1] = 23;
        ((uint8_t *)d.column[2])[d.rows - 1] = 5;
      }
      CHECK(aigen_flow_measure(&d, error, sizeof error));
      CHECK(aigen_flow_admit(&p, &d, error, sizeof error));
      aigen_flow_result oracle = aigen_flow_reference(&d, &p);
      for (int native = 0; native < 2; ++native)
        for (unsigned s = 0; s <= FLOW_VECTOR_SINGLEPACK; ++s) {
          aigen_flow_lane lane;
          if (!aigen_flow_prepare(&lane, &p, &d, (aigen_flow_strategy)s, native,
                                  error, sizeof error)) {
            fprintf(stderr, "%s\n", error);
            return 1;
          }
          aigen_flow_result actual =
              aigen_flow_run(&d, lane.aggregate, lane.finalize);
          CHECK(!memcmp(&actual, &oracle, sizeof actual));
          if (d.rows == 2049 || d.rows == 4097) {
            --d.rows;
            aigen_flow_result mutant =
                aigen_flow_run(&d, lane.aggregate, lane.finalize);
            ++d.rows;
            unsigned group =
                q ? 0
                  : (unsigned)aigen_flow_value(&d, 5, d.rows - 1) * 2 +
                        (unsigned)aigen_flow_value(&d, 6, d.rows - 1);
            CHECK(actual.sum[group][p.sums - 1] ==
                  mutant.sum[group][p.sums - 1] + 1);
          }
          CHECK(aigen_flow_release(&lane, error, sizeof error));
        }
      if (!q && d.rows == 7) {
        alias_replay(&d, &p, &oracle, FLOW_DIRECT);
        alias_replay(&d, &p, &oracle, FLOW_PACKED);
      }
      fixture_close(&d);
    }
  /* Row 51 has quantity 1 and price 51, so moving lane 0 into lane 1 must
   * change the exact packed result. */
  aigen_flow_data ld = fixture(60);
  aigen_flow_plan lp = aigen_flow_q1();
  CHECK(aigen_flow_measure(&ld, error, sizeof error));
  CHECK(aigen_flow_admit(&lp, &ld, error, sizeof error));
  aigen_flow_result oracle = aigen_flow_reference(&ld, &lp);
  lane_replay(&ld, &lp, &oracle);
  fixture_close(&ld);
  /* All 16 rows take the vector path; clearing the vector mask must change
   * the exact result. */
  aigen_flow_data vd = fixture(16);
  aigen_flow_plan vp = aigen_flow_q1();
  CHECK(aigen_flow_measure(&vd, error, sizeof error));
  CHECK(aigen_flow_admit(&vp, &vd, error, sizeof error));
  aigen_flow_result voracle = aigen_flow_reference(&vd, &vp);
  vector_replay(&vd, &vp, &voracle);
  fixture_close(&vd);
  /* A different DAG must compile without query-specific generator branches. */
  aigen_flow_data d = fixture(7);
  aigen_flow_plan p = {0};
  p.nodes = 6;
  p.sums = 2;
  p.groups = 1;
  p.predicates = 0;
  for (unsigned c = 0; c < 4; ++c)
    p.node[c] = (aigen_flow_node){FLOW_COLUMN, c, 0, 0};
  p.node[4] = (aigen_flow_node){FLOW_ADD, 1, 3, 0};
  p.node[5] = (aigen_flow_node){FLOW_CONST, 0, 0, 1};
  p.sum[0] = 4;
  p.sum[1] = 5;
  for (unsigned s = 0; s <= FLOW_VECTOR_SINGLEPACK; ++s) {
    aigen_flow_lane lane;
    CHECK(aigen_flow_prepare(&lane, &p, &d, (aigen_flow_strategy)s, 0, error,
                             sizeof error));
    aigen_flow_result actual =
        aigen_flow_run(&d, lane.aggregate, lane.finalize);
    CHECK(actual.sum[0][0] == 56 && actual.sum[0][1] == 7);
    CHECK(aigen_flow_release(&lane, error, sizeof error));
  }
  fixture_close(&d);
  /* Q14 total-revenue flow plan: price_cents * (100-discount) over one month. */
  {
    aigen_flow_data qd = fixture(10);
    for (uint64_t row = 0; row < qd.rows; ++row) {
      ((uint16_t *)qd.column[0])[row] = 9374;
      ((uint8_t *)qd.column[2])[row] = 5;
      ((uint32_t *)qd.column[3])[row] = 100;
    }
    aigen_flow_plan qp = aigen_flow_q14();
    CHECK(aigen_flow_measure(&qd, error, sizeof error));
    CHECK(aigen_flow_admit(&qp, &qd, error, sizeof error));
    aigen_flow_result qo = aigen_flow_reference(&qd, &qp);
    CHECK(qo.sum[0][0] == 10ull * 100ull * 95ull);
    for (unsigned s = 0; s <= FLOW_VECTOR_SINGLEPACK; ++s) {
      aigen_flow_lane qlane;
      CHECK(aigen_flow_prepare(&qlane, &qp, &qd, (aigen_flow_strategy)s, 0,
                               error, sizeof error));
      aigen_flow_result qa =
          aigen_flow_run(&qd, qlane.aggregate, qlane.finalize);
      CHECK(!memcmp(&qa, &qo, sizeof qa));
      CHECK(aigen_flow_release(&qlane, error, sizeof error));
    }
    fixture_close(&qd);
  }
  randomized_plans();
  puts("flow JIT: Q1/Q6 and custom DAG exact; generic/native all accumulator "
       "implementations; 2049/4097 tail and LLVM group-stride/packed-lane/"
       "vector-mask mutation replay; randomized plans exact; zero mappings");
  return 0;
}
