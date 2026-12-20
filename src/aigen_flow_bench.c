/* One live lane. Measurements only; auto_plan.py decides between strategies. */
#include "aigen_flow_lane.h"
#include "aigen_region_perf.h"
#include <stdlib.h>
#include <time.h>

static uint64_t now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC_RAW, &t);
  return (uint64_t)t.tv_sec * 1000000000 + (uint64_t)t.tv_nsec;
}
static void print_result(const aigen_flow_result *r, const aigen_flow_plan *p) {
  printf("\"sums\":[");
  for (unsigned g = 0; g < p->groups; ++g) {
    printf("%s[", g ? "," : "");
    for (unsigned s = 0; s < p->sums; ++s)
      printf("%s%" PRIu64, s ? "," : "", r->sum[g][s]);
    putchar(']');
  }
  printf("],\"means\":[");
  for (unsigned g = 0; g < p->groups; ++g) {
    printf("%s[", g ? "," : "");
    for (unsigned s = 0; s < p->means; ++s)
      printf("%s%.17g", s ? "," : "", r->mean[g][s]);
    putchar(']');
  }
  putchar(']');
}
static int parse_strategy(const char *name, aigen_flow_strategy *out) {
  if (!strcmp(name, "direct"))
    *out = FLOW_DIRECT;
  else if (!strcmp(name, "masked"))
    *out = FLOW_MASKED;
  else if (!strcmp(name, "packed"))
    *out = FLOW_PACKED;
  else if (!strcmp(name, "vector"))
    *out = FLOW_VECTOR;
  else if (!strcmp(name, "vector_base"))
    *out = FLOW_VECTOR_BASE;
  else if (!strcmp(name, "vector_pack"))
    *out = FLOW_VECTOR_PACK;
  else if (!strcmp(name, "vector_mask8"))
    *out = FLOW_VECTOR_MASK8;
  else if (!strcmp(name, "vector_unroll"))
    *out = FLOW_VECTOR_UNROLL;
  else if (!strcmp(name, "vector_mul32"))
    *out = FLOW_VECTOR_MUL32;
  else if (!strcmp(name, "vector_singlepack"))
    *out = FLOW_VECTOR_SINGLEPACK;
  else
    return 0;
  return 1;
}
int main(int argc, char **argv) {
  aigen_flow_strategy strategy = FLOW_VECTOR;
  if (argc < 4 || argc > 6 ||
      (strcmp(argv[2], "q1") && strcmp(argv[2], "q6") && strcmp(argv[2], "q14")) ||
      !parse_strategy(argv[3], &strategy)) {
    fprintf(stderr,
            "usage: aigen_flow_bench input q1|q6|q14 "
            "direct|masked|packed|vector|vector_base|vector_pack|"
            "vector_mask8|vector_unroll|vector_mul32|vector_singlepack "
            "[allocator] [serve]\n");
    return 2;
  }
  int serve = 0;
  aigen_flow_allocator allocator = FLOW_ALLOC_AUTO;
  if (argc == 5) {
    if (!strcmp(argv[4], "serve"))
      serve = 1;
    else if (!aigen_flow_allocator_parse(argv[4], &allocator)) {
      fprintf(stderr, "aigen_flow_bench: unknown allocator\n");
      return 2;
    }
  } else if (argc == 6) {
    if (!aigen_flow_allocator_parse(argv[4], &allocator) ||
        strcmp(argv[5], "serve")) {
      fprintf(stderr, "aigen_flow_bench: invalid allocator/serve arguments\n");
      return 2;
    }
    serve = 1;
  }
  uint64_t startup = now(), start = startup;
  char error[512];
  aigen_flow_data d;
  if (!aigen_flow_load_mode(argv[1], &d, allocator, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    return 1;
  }
  uint64_t load_ns = now() - start;
  aigen_flow_plan p =
      !strcmp(argv[2], "q1")
          ? aigen_flow_q1()
          : (!strcmp(argv[2], "q6") ? aigen_flow_q6() : aigen_flow_q14());
  if (!aigen_flow_admit(&p, &d, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    aigen_flow_close(&d);
    return 1;
  }
  start = now();
  aigen_flow_result oracle = aigen_flow_reference(&d, &p);
  uint64_t oracle_ns = now() - start;
  start = now();
  aigen_flow_lane lane;
  if (!aigen_flow_prepare(&lane, &p, &d, strategy, 1, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    aigen_flow_close(&d);
    return 1;
  }
  uint64_t prepare_ns = now() - start;
  int ok = 1;
  for (unsigned i = 0; i < 2; ++i) {
    aigen_flow_result warm = aigen_flow_run(&d, lane.aggregate, lane.finalize);
    if (memcmp(&warm, &oracle, sizeof warm)) {
      ok = 0;
      break;
    }
  }
  if (!ok) {
    fprintf(stderr, "flow pre-timing oracle mismatch\n");
    goto finish;
  }
  printf("{\"ready\":true,\"exact\":true,\"rows\":%" PRIu64
         ",\"strategy\":\"%s\",\"allocator\":\"%s\",\"input_load_ns\":%" PRIu64
         ",\"oracle_ns\":%" PRIu64 ",\"prepare_wall_ns\":%" PRIu64
         ",\"startup_wall_ns\":%" PRIu64 ",\"compile_cpu_ns\":%" PRIu64
         ",\"object_bytes\":%" PRIu64 ",\"object_hash\":\"%016" PRIx64
         "\",\"cpu\":\"%s\",\"triple\":\"%s\",\"features\":\"%s\",",
         d.rows, argv[3],
         aigen_flow_allocator_name((aigen_flow_allocator)d.allocator), load_ns,
         oracle_ns, prepare_ns, now() - startup, lane.ledger.compile_cpu_ns,
         lane.ledger.generated_bytes, lane.ledger.generated_hash,
         lane.target.cpu, lane.target.triple, lane.target.features);
  print_result(&oracle, &p);
  puts("}");
  fflush(stdout);
  aigen_region_perf perf;
  aigen_region_perf_open(&perf);
  char command[32];
  do {
    if (serve) {
      if (!fgets(command, sizeof command, stdin))
        break;
      if (strcmp(command, "run\n")) {
        ok = 0;
        break;
      }
    }
    aigen_region_perf_begin(&perf);
    start = now();
    aigen_flow_result actual =
        aigen_flow_run(&d, lane.aggregate, lane.finalize);
    uint64_t elapsed = now() - start;
    aigen_region_perf_end(&perf);
    if (memcmp(&actual, &oracle, sizeof actual)) {
      ok = 0;
      break;
    }
    printf("{\"elapsed_ns\":%" PRIu64 ",\"exact\":true,", elapsed);
    print_result(&actual, &p);
    printf(",\"perf\":");
    aigen_region_perf_print(&perf);
    puts("}");
    fflush(stdout);
  } while (serve);
  aigen_region_perf_close(&perf);
finish:
  if (!aigen_flow_release(&lane, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    ok = 0;
  }
  aigen_flow_close(&d);
  if (ok) {
    puts("{\"closed\":true,\"destroy_mapping_growth\":0}");
    fflush(stdout);
  }
  return ok ? 0 : 1;
}
