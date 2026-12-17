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
int main(void) {
  char error[512];
  const unsigned lengths[] = {0, 1, 7, 2047, 2048, 2049, 4096, 4097};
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
        for (unsigned s = 0; s < 3; ++s) {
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
  /* A different DAG must compile without query-specific generator branches. */
  aigen_flow_data d = fixture(7);
  aigen_flow_plan p = aigen_flow_q6();
  p.predicates = 0;
  p.node[4] = (aigen_flow_node){FLOW_ADD, 1, 3, 0};
  for (unsigned s = 0; s < 3; ++s) {
    aigen_flow_lane lane;
    CHECK(aigen_flow_prepare(&lane, &p, &d, (aigen_flow_strategy)s, 0, error,
                             sizeof error));
    aigen_flow_result actual =
        aigen_flow_run(&d, lane.aggregate, lane.finalize);
    CHECK(actual.sum[0][0] == 56 && actual.sum[0][1] == 7);
    CHECK(aigen_flow_release(&lane, error, sizeof error));
  }
  fixture_close(&d);
  puts("flow JIT: Q1/Q6 and custom DAG exact; generic/native "
       "direct/masked/packed; 2049/4097 tail and LLVM group-stride/packed-lane "
       "mutation replay; zero mappings");
  return 0;
}
