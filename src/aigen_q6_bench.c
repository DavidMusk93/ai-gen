/* Measurements only. scripts/auto_plan.py owns every optimization decision. */
#include "aigen_q6_lane.h"
#include <errno.h>
#include <inttypes.h>
#include <linux/perf_event.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

extern long syscall(long number, ...);
typedef struct {
  int leader, member, error;
  uint64_t cycles, instructions, enabled, running;
  uint64_t before_enabled, before_running;
  int valid;
} RegionPerf;

static uint64_t now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC_RAW, &t);
  return (uint64_t)t.tv_sec * 1000000000 + (uint64_t)t.tv_nsec;
}
static void perf_open(RegionPerf *p) {
  memset(p, 0, sizeof *p); p->leader = p->member = -1;
  struct perf_event_attr a = {0};
  a.size = sizeof a; a.type = PERF_TYPE_HARDWARE;
  a.config = PERF_COUNT_HW_CPU_CYCLES; a.disabled = 1;
  a.exclude_kernel = 1; a.exclude_hv = 1;
  a.read_format = PERF_FORMAT_GROUP | PERF_FORMAT_TOTAL_TIME_ENABLED |
                  PERF_FORMAT_TOTAL_TIME_RUNNING;
  p->leader = (int)syscall(SYS_perf_event_open, &a, 0, -1, -1, 0);
  if (p->leader < 0) { p->error = errno; return; }
  a.config = PERF_COUNT_HW_INSTRUCTIONS; a.disabled = 0;
  p->member = (int)syscall(SYS_perf_event_open, &a, 0, -1, p->leader, 0);
  if (p->member < 0) { p->error = errno; close(p->leader); p->leader = -1; }
}
static void perf_begin(RegionPerf *p) {
  p->valid = 0;
  if (p->leader < 0) return;
  uint64_t baseline[5];
  /* RESET clears counts, not cumulative enabled/running times. */
  if (read(p->leader, baseline, sizeof baseline) != sizeof baseline || baseline[0] != 2) {
    p->error = errno ? errno : EIO; return;
  }
  p->before_enabled = baseline[1]; p->before_running = baseline[2];
  if (ioctl(p->leader, PERF_EVENT_IOC_RESET, PERF_IOC_FLAG_GROUP) ||
      ioctl(p->leader, PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP)) p->error = errno;
}
static void perf_end(RegionPerf *p) {
  if (p->leader < 0) return;
  uint64_t values[5];
  if (ioctl(p->leader, PERF_EVENT_IOC_DISABLE, PERF_IOC_FLAG_GROUP) ||
      read(p->leader, values, sizeof values) != sizeof values || values[0] != 2) {
    p->error = errno ? errno : EIO; return;
  }
  p->enabled = values[1] - p->before_enabled;
  p->running = values[2] - p->before_running;
  p->cycles = values[3]; p->instructions = values[4];
  p->valid = !p->error && p->running > 0 && p->running == p->enabled;
}
static void print_perf(const RegionPerf *p) {
  printf("{\"status\":\"%s\",\"errno\":%d,\"cycles\":%" PRIu64
         ",\"instructions\":%" PRIu64 ",\"time_enabled\":%" PRIu64
         ",\"time_running\":%" PRIu64 "}",
         p->valid ? "ok" : "unavailable_or_multiplexed", p->error, p->cycles,
         p->instructions, p->enabled, p->running);
}
static int equal(aigen_q6_result a, aigen_q6_result b) {
  return a.revenue == b.revenue && a.count == b.count;
}
static int compare_u64(const void *a, const void *b) {
  uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
  return (x > y) - (x < y);
}
static uint64_t median(const uint64_t *values, unsigned n) {
  uint64_t copy[101]; memcpy(copy, values, n * sizeof *copy);
  qsort(copy, n, sizeof *copy, compare_u64); return copy[n / 2];
}
static double relmad(const uint64_t *v, unsigned n) {
  uint64_t m = median(v, n), deviations[101];
  for (unsigned i = 0; i < n; ++i) deviations[i] = v[i] > m ? v[i] - m : m - v[i];
  return m ? (double)median(deviations, n) / (double)m : 1;
}
static int shape(const char *s, int *staged, int *native) {
  *staged = !strcmp(s, "staged_generic"); *native = !strcmp(s, "fused_native");
  return *staged || *native || !strcmp(s, "fused_generic");
}
static int visit(const aigen_q6_data *d, aigen_q6_scratch *scratch,
                 aigen_q6_result oracle, const char *name, int serve,
                 uint64_t *elapsed, jitkit_ledger *ledger,
                 jitkit_target_info *target, RegionPerf *perf) {
  int staged, native; char err[512]; aigen_q6_lane lane;
  if (!shape(name, &staged, &native)) return 0;
  aigen_q6_plan plan = aigen_q6_default_plan();
  if (!aigen_q6_prepare(&lane, &plan, staged, native, err, sizeof err)) {
    fprintf(stderr, "Q6 compile: %s\n", err); return 0;
  }
  aigen_q6_result result = aigen_q6_run(d, scratch, lane.decode, lane.aggregate);
  if (!equal(result, oracle)) { fprintf(stderr, "Q6 oracle mismatch\n"); goto fail; }
  result = aigen_q6_run(d, scratch, lane.decode, lane.aggregate);
  if (!equal(result, oracle)) goto fail;
  *ledger = lane.ledger; *target = lane.target;
  if (serve) {
    printf("{\"ready\":true,\"compile_cpu_ns\":%" PRIu64
           ",\"object_bytes\":%" PRIu64 ",\"object_hash\":\"%016" PRIx64
           "\",\"cpu\":\"%s\",\"triple\":\"%s\",\"features\":\"%s\"}\n",
           ledger->compile_cpu_ns, ledger->generated_bytes, ledger->generated_hash,
           target->cpu, target->triple, target->features); fflush(stdout);
  }
  char command[32];
  do {
    if (serve && !fgets(command, sizeof command, stdin)) break;
    perf_begin(perf);
    uint64_t start = now();
    result = aigen_q6_run(d, scratch, lane.decode, lane.aggregate);
    *elapsed = now() - start;
    perf_end(perf);
    if (!equal(result, oracle)) goto fail;
    if (serve) {
      printf("{\"elapsed_ns\":%" PRIu64 ",\"revenue_atoms\":%" PRIu64
             ",\"count\":%" PRIu64 ",\"perf\":", *elapsed, result.revenue, result.count);
      print_perf(perf); puts("}"); fflush(stdout);
    }
  } while (serve);
  if (!aigen_q6_release(&lane, err, sizeof err)) {
    fprintf(stderr, "Q6 mapping teardown: %s\n", err); return 0;
  }
  return 1;
fail:
  (void)aigen_q6_release(&lane, err, sizeof err); return 0;
}

int main(int argc, char **argv) {
  if (argc < 3 || argc > 5) {
    fprintf(stderr, "usage: aigen_q6_bench input fusion|native [odd-rounds] | input serve shape\n"); return 2;
  }
  int serve = !strcmp(argv[2], "serve");
  if ((!serve && strcmp(argv[2], "fusion") && strcmp(argv[2], "native")) ||
      (serve && argc != 4)) return 2;
  char *end = NULL;
  unsigned rounds = !serve && argc == 4 ? (unsigned)strtoul(argv[3], &end, 10) : 21;
  if (!serve && (!rounds || rounds > 101 || !(rounds & 1) || (end && *end))) return 2;
  aigen_q6_data data; char err[512];
  if (!aigen_q6_load(argv[1], &data, err, sizeof err)) { fprintf(stderr, "%s\n", err); return 1; }
  aigen_q6_plan plan = aigen_q6_default_plan();
  if (!aigen_q6_admit(&plan, data.rows)) { fprintf(stderr, "Q6 whole-input overflow admission\n"); aigen_q6_close(&data); return 1; }
  aigen_q6_result oracle = aigen_q6_reference(&data, &plan);
  aigen_q6_scratch *scratch = malloc(sizeof *scratch);
  if (!scratch) { aigen_q6_close(&data); return 1; }
  RegionPerf perf; perf_open(&perf);
  uint64_t times[2][101], compiles[2][101];
  uint64_t hashes[2] = {0, 0};
  jitkit_ledger ledger[2]; jitkit_target_info target[2];
  RegionPerf counters[2][101];
  int ok = 1;
  const char *names[2] = {"staged_generic", "fused_generic"};
  if (!strcmp(argv[2], "native")) { names[0] = "fused_generic"; names[1] = "fused_native"; }
  if (serve) {
    ok = visit(&data, scratch, oracle, argv[3], 1, &times[0][0], &ledger[0], &target[0], &perf);
  } else {
    for (unsigned round = 0; round < rounds && ok; ++round)
      for (unsigned order = 0; order < 2 && ok; ++order) {
        unsigned arm = order ^ (round & 1);
        ok = visit(&data, scratch, oracle, names[arm], 0, &times[arm][round],
                   &ledger[arm], &target[arm], &perf);
        if (!ok) break;
        compiles[arm][round] = ledger[arm].compile_cpu_ns;
        if (round && hashes[arm] != ledger[arm].generated_hash) {
          fprintf(stderr, "Q6 object identity changed between visits\n"); ok = 0; break;
        }
        hashes[arm] = ledger[arm].generated_hash;
        counters[arm][round] = perf;
      }
    if (ok) {
      printf("{\"tool\":\"aigen_q6_grid\",\"rows\":%" PRIu64
             ",\"protocol\":{\"rounds\":%u,\"margin_percent\":1,\"relmad_limit\":0.10,"
             "\"order\":\"alternating paired\",\"live_lanes\":1,\"batch_rows\":2048,"
             "\"compile_oracle_warmup_timed\":false,\"perf_scope\":\"user execution region including batch orchestration\","
             "\"energy_joules\":null},\"revenue_atoms\":%" PRIu64 ",\"count\":%" PRIu64
             ",\"candidates\":[", data.rows, rounds, oracle.revenue, oracle.count);
      for (unsigned arm = 0; arm < 2; ++arm) {
        double mad = relmad(times[arm], rounds);
        printf("%s{\"plan\":\"q6_encoded\",\"strategy\":\"%s\",\"opt_level\":3,"
               "\"prepared\":true,\"eligible\":%s,\"exact\":true,\"timed_protocol_verified\":true,"
               "\"destroy_mapping_growth\":0,\"median_ns\":%" PRIu64 ",\"relative_mad\":%.8f,"
               "\"compile_cpu_ns\":%" PRIu64 ",\"object_bytes\":%" PRIu64
               ",\"object_hash\":\"%016" PRIx64 "\",\"target\":{\"cpu\":\"%s\",\"triple\":\"%s\","
               "\"features\":\"%s\"},\"samples_ns\":[", arm ? "," : "", names[arm],
               mad <= .10 ? "true" : "false", median(times[arm], rounds), mad,
               median(compiles[arm], rounds), ledger[arm].generated_bytes, ledger[arm].generated_hash,
               target[arm].cpu, target[arm].triple, target[arm].features);
        for (unsigned r = 0; r < rounds; ++r) printf("%s%" PRIu64, r ? "," : "", times[arm][r]);
        printf("],\"compile_samples_ns\":[");
        for (unsigned r = 0; r < rounds; ++r) printf("%s%" PRIu64, r ? "," : "", compiles[arm][r]);
        printf("],\"perf\":[");
        for (unsigned r = 0; r < rounds; ++r) { if (r) putchar(','); print_perf(&counters[arm][r]); }
        printf("]}");
      }
      puts("]}");
    }
  }
  if (perf.member >= 0) close(perf.member);
  if (perf.leader >= 0) close(perf.leader);
  free(scratch); aigen_q6_close(&data); return ok ? 0 : 1;
}
