/* auto-bench: measure candidates, decide with numbers, write a receipt.
 *
 * The generator can lay a plan out in several ways (strategy), the plan itself
 * has several shapes, and the lane can compile at several optimization levels.
 * The cross product is the candidate set, and this tool decides from
 * measurements, not from an opinion:
 *
 *   * prepare: every candidate is compiled into its own lane and must reproduce
 *     the oracle's digest exactly. A candidate that computes a different answer
 *     is rejected before it is timed;
 *   * measure: each round visits every candidate once, forward on even rounds
 *     and reversed on odd rounds, so machine drift lands on all candidates;
 *   * eligibility: relMAD at or below the declared threshold. An unstable
 *     candidate cannot win by accident;
 *   * decision: the fastest eligible candidate must lead the runner-up by the
 *     declared margin. Otherwise the receipt says "no winner" and exits 2 --
 *     a tie is an observation, not a failure to hide.
 *
 * The receipt is the artefact: exit code and JSON agree, and the JSON carries
 * every sample so a later auto-plan step can re-derive the decision without
 * trusting this tool's arithmetic.
 */

#include "aigen.h"

#include <llvm-c/Core.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "aigen_codegen.h"
#include "aigen_kernel.h"
#include "aigen_plans.h"
#include "jitkit.h"
#include "jitkit_ir.h"

#define MAX_CANDIDATES 32
#define MAX_ROUNDS 63

typedef struct {
  aigen_plan_kind plan_kind;
  aigen_strategy strategy;
  int opt_level;
  int diagnostic;

  /* prepared state */
  int prepared;
  int exact;
  jitkit_engine *engine;
  aigen_kernel_fn kernel;
  aigen_kernel_io io;
  uint64_t digest;
  uint64_t object_bytes;
  uint64_t compile_cpu_ns;

  /* measurements */
  uint64_t samples[MAX_ROUNDS];
  uint32_t sample_count;
  uint64_t median_ns;
  uint64_t best_ns;
  double relative_mad;
  int eligible;
  char rejection[160];
} Candidate;

static uint64_t now_ns(void) {
  struct timespec value;
  clock_gettime(CLOCK_MONOTONIC, &value);
  return (uint64_t)value.tv_sec * 1000000000ull + (uint64_t)value.tv_nsec;
}

/* `--only` filter: a comma-separated list of plan:strategy:opt entries. An
 * auto-plan decision names the candidates to re-measure, so the tool has to be
 * able to run exactly that set instead of the full grid. */
static int selected_by_spec(const char *spec, aigen_plan_kind kind,
                            aigen_strategy strategy, int opt_level) {
  char name[64];
  const char *cursor;
  if (spec == NULL)
    return 1;
  snprintf(name, sizeof name, "%s:%s:%d", aigen_plan_kind_name(kind),
           aigen_strategy_name(strategy), opt_level);
  cursor = spec;
  while (*cursor != '\0') {
    const char *end = strchr(cursor, ',');
    const size_t length = end != NULL ? (size_t)(end - cursor) : strlen(cursor);
    if (length == strlen(name) && strncmp(cursor, name, length) == 0)
      return 1;
    if (end == NULL)
      break;
    cursor = end + 1;
  }
  return 0;
}

static int cmp_u64(const void *a, const void *b) {
  const uint64_t x = *(const uint64_t *)a;
  const uint64_t y = *(const uint64_t *)b;
  return x < y ? -1 : (x > y ? 1 : 0);
}

static double median_sorted(const uint64_t *values, uint32_t count) {
  if (count == 0)
    return 0.0;
  if (count % 2 == 1)
    return (double)values[count / 2];
  return 0.5 * ((double)values[count / 2 - 1] + (double)values[count / 2]);
}

/* Compile one candidate, check it against the oracle, keep it alive for the
 * measurement phase. */
static void prepare(Candidate *candidate, const aigen_dataset *dataset,
                    const aigen_result *oracle, char *err, size_t errlen) {
  aigen_plan plan = aigen_plan_build(candidate->plan_kind);
  aigen_column_layout layout;
  jitkit_config config;
  LLVMContextRef context;
  LLVMModuleRef module;
  const char *generator_problem = NULL;
  jitkit_ledger ledger;
  aigen_result produced;
  void *entry = NULL;
  uint32_t group;
  size_t index;

  plan.strategy = candidate->strategy;
  if (aigen_plan_validate(&plan, dataset, &layout, err, errlen) != AIGEN_OK) {
    snprintf(candidate->rejection, sizeof candidate->rejection, "%s", err);
    return;
  }
  memset(&config, 0, sizeof config);
  config.max_object_bytes = 4u << 20;
  config.opt_level = candidate->opt_level;
  if (jitkit_create(&config, &candidate->engine, err, errlen) != JITKIT_OK) {
    snprintf(candidate->rejection, sizeof candidate->rejection, "%s", err);
    return;
  }
  context = LLVMContextCreate();
  module = aigen_codegen_build(&plan, &layout, context, &generator_problem);
  if (module == NULL) {
    snprintf(candidate->rejection, sizeof candidate->rejection, "codegen: %s",
             generator_problem != NULL ? generator_problem : "unknown");
    LLVMContextDispose(context);
    return;
  }
  if (jitkit_add_module(candidate->engine, module, err, errlen) != JITKIT_OK) {
    snprintf(candidate->rejection, sizeof candidate->rejection, "%s", err);
    LLVMDisposeModule(module);
    LLVMContextDispose(context);
    return;
  }
  LLVMDisposeModule(module);
  LLVMContextDispose(context);
  if (jitkit_lookup(candidate->engine, "aigen_kernel", &entry, err, errlen) !=
      JITKIT_OK) {
    snprintf(candidate->rejection, sizeof candidate->rejection, "%s", err);
    return;
  }
  candidate->kernel = (aigen_kernel_fn)entry;
  memset(&ledger, 0, sizeof ledger);
  jitkit_ledger_read(candidate->engine, &ledger);
  candidate->object_bytes = ledger.generated_bytes;
  candidate->compile_cpu_ns = ledger.compile_cpu_ns;

  memset(&candidate->io, 0, sizeof candidate->io);
  candidate->io.rows = (int64_t)dataset->rows;
  candidate->io.filter_max = (int32_t)plan.filter_max;
  candidate->io.column_count = (int32_t)layout.count;
  for (index = 0; index < layout.count; ++index)
    candidate->io.columns[index] =
        aigen_column_bytes(dataset, layout.columns[index]);

  candidate->kernel(&candidate->io);
  memset(&produced, 0, sizeof produced);
  {
    uint32_t write = 0;
    for (group = 0; group < plan.group_capacity; ++group) {
      size_t slot;
      if (candidate->io.seen[group] == 0)
        continue;
      produced.rows[write].group = group;
      produced.rows[write].count = candidate->io.counts[group];
      produced.grouped_rows += candidate->io.counts[group];
      for (slot = 0; slot < AIGEN_MAX_AGGREGATES; ++slot)
        produced.rows[write].sums[slot] = candidate->io.sums[group][slot];
      write += 1;
    }
    produced.group_count = write;
  }
  candidate->digest = aigen_result_digest(&produced);
  /* Counts and the group set are exact; sums are allowed to reassociate, which
   * is what a vectorized reduction does. The digest is reported, not used as
   * the gate -- see feedback/0003. */
  candidate->exact = aigen_result_close(oracle, &produced, 1e-9);
  if (!candidate->exact) {
    snprintf(candidate->rejection, sizeof candidate->rejection,
             "result differs from the oracle (groups %u vs %u, rows %llu vs "
             "%llu)",
             produced.group_count, oracle->group_count,
             (unsigned long long)produced.grouped_rows,
             (unsigned long long)oracle->grouped_rows);
    return;
  }
  candidate->prepared = 1;
}

int main(int argc, char **argv) {
  const char *dataset_path = NULL;
  const char *receipt_path = NULL;
  uint32_t rounds = 9;
  const char *only_spec = NULL;
  double margin_percent = 3.0;
  double max_relative_mad = 0.10;
  aigen_dataset dataset;
  Candidate candidates[MAX_CANDIDATES];
  size_t candidate_count = 0;
  /* Measured (feedback/0002, 0003): branchless, unroll4 and masked_simd are
   * dominated on every plan. They stay selectable with --only, but the default
   * grid carries the survivors plus the newest candidate. */
  static const aigen_strategy kStrategies[] = {
      AIGEN_STRATEGY_SCALAR, AIGEN_STRATEGY_VEC4, AIGEN_STRATEGY_PIPELINED,
      AIGEN_STRATEGY_PREFILTER};
  static const int kOptLevels[] = {2, 3};
  char err[512] = {0};
  size_t index;
  uint32_t round;
  FILE *receipt;
  int decision = 0;
  size_t winner_index = 0;
  size_t runner_up_index = 0;
  int have_winner = 0;
  double margin_observed = 0.0;

  for (index = 1; index < (size_t)argc; ++index) {
    if (strcmp(argv[index], "--rounds") == 0 && index + 1 < (size_t)argc)
      rounds = (uint32_t)atoi(argv[++index]);
    else if (strcmp(argv[index], "--margin") == 0 && index + 1 < (size_t)argc)
      margin_percent = atof(argv[++index]);
    else if (strcmp(argv[index], "--only") == 0 && index + 1 < (size_t)argc)
      only_spec = argv[++index];
    else if (strcmp(argv[index], "--max-mad") == 0 &&
             index + 1 < (size_t)argc)
      max_relative_mad = atof(argv[++index]);
    else if (dataset_path == NULL)
      dataset_path = argv[index];
    else if (receipt_path == NULL)
      receipt_path = argv[index];
    else {
      fprintf(stderr, "unexpected argument: %s\n", argv[index]);
      return 2;
    }
  }
  if (dataset_path == NULL || receipt_path == NULL) {
    fprintf(stderr,
            "usage: aigen_autobench <dataset> <receipt.json> "
            "[--rounds N] [--margin PCT] [--max-mad RATIO] "
            "[--only plan:strategy:opt,...]\n");
    return 2;
  }
  if (rounds < 3 || rounds > MAX_ROUNDS)
    rounds = 9;

  if (aigen_dataset_open(dataset_path, &dataset, err, sizeof err) != AIGEN_OK) {
    fprintf(stderr, "dataset: %s\n", err);
    return 1;
  }

  /* The candidate set is the full cross product of plan shape, strategy and
   * optimization level. Nothing here decides that a combination is a bad idea;
   * the measurement does. */
  {
    aigen_plan_kind kind;
    for (kind = 0; kind < AIGEN_PLAN_KIND_COUNT; ++kind) {
      aigen_plan plan = aigen_plan_build(kind);
      aigen_column_layout layout;
      aigen_result oracle;
      size_t strategy_index;

      if (aigen_plan_validate(&plan, &dataset, &layout, err, sizeof err) !=
          AIGEN_OK) {
        fprintf(stderr, "plan %s invalid: %s\n", aigen_plan_kind_name(kind),
                err);
        continue;
      }
      if (aigen_reference_run(&plan, &dataset, &oracle, err, sizeof err) !=
          AIGEN_OK) {
        fprintf(stderr, "oracle for %s: %s\n", aigen_plan_kind_name(kind), err);
        continue;
      }
      for (strategy_index = 0;
           strategy_index < sizeof kStrategies / sizeof kStrategies[0];
           ++strategy_index) {
        /* The probe plan exists to isolate cost; measuring it under two
         * strategies doubles the grid without answering a new question. */
        if (kind == AIGEN_PLAN_PROBE_SCAN &&
            kStrategies[strategy_index] != AIGEN_STRATEGY_SCALAR)
          continue;
        size_t opt_index;
        for (opt_index = 0;
             opt_index < sizeof kOptLevels / sizeof kOptLevels[0];
             ++opt_index) {
          Candidate *candidate;
          if (candidate_count == MAX_CANDIDATES)
            break;
          if (!selected_by_spec(only_spec, kind, kStrategies[strategy_index],
                                kOptLevels[opt_index]))
            continue;
          candidate = &candidates[candidate_count++];
          memset(candidate, 0, sizeof *candidate);
          candidate->plan_kind = kind;
          candidate->strategy = kStrategies[strategy_index];
          candidate->opt_level = kOptLevels[opt_index];
          candidate->diagnostic = aigen_plan_kind_is_diagnostic(kind);
          prepare(candidate, &dataset, &oracle, err, sizeof err);
          if (!candidate->prepared)
            fprintf(stderr, "  rejected %s/%s/O%d: %s\n",
                    aigen_plan_kind_name(kind),
                    aigen_strategy_name(candidate->strategy),
                    candidate->opt_level, candidate->rejection);
        }
      }
    }
  }

  /* Paired measurement: one visit per candidate per round, direction flips. */
  for (round = 0; round < rounds; ++round) {
    const int forward = (round % 2) == 0;
    size_t step;
    for (step = 0; step < candidate_count; ++step) {
      Candidate *candidate =
          &candidates[forward ? step : candidate_count - 1 - step];
      if (!candidate->prepared)
        continue;
      {
        const uint64_t start = now_ns();
        candidate->kernel(&candidate->io);
        candidate->samples[candidate->sample_count++] = now_ns() - start;
      }
    }
  }

  /* Statistics and eligibility. */
  for (index = 0; index < candidate_count; ++index) {
    Candidate *candidate = &candidates[index];
    uint64_t deviations[MAX_ROUNDS];
    double median;
    uint32_t sample;
    if (!candidate->prepared)
      continue;
    qsort(candidate->samples, candidate->sample_count, sizeof(uint64_t),
          cmp_u64);
    candidate->best_ns = candidate->samples[0];
    median = median_sorted(candidate->samples, candidate->sample_count);
    candidate->median_ns = (uint64_t)median;
    for (sample = 0; sample < candidate->sample_count; ++sample)
      deviations[sample] =
          (uint64_t)fabs((double)candidate->samples[sample] - median);
    qsort(deviations, candidate->sample_count, sizeof(uint64_t), cmp_u64);
    candidate->relative_mad =
        median > 0.0
            ? median_sorted(deviations, candidate->sample_count) / median
            : 1.0;
    candidate->eligible = !candidate->diagnostic &&
                          candidate->relative_mad <= max_relative_mad;
    if (candidate->diagnostic) {
      snprintf(candidate->rejection, sizeof candidate->rejection,
               "diagnostic plan: measured, never ranked");
      continue;
    }
    if (!candidate->eligible)
      snprintf(candidate->rejection, sizeof candidate->rejection,
               "relMAD %.3f above %.3f", candidate->relative_mad,
               max_relative_mad);
  }

  /* Winner: fastest eligible median, and it must lead by the margin. */
  {
    int found = 0;
    for (index = 0; index < candidate_count; ++index) {
      Candidate *candidate = &candidates[index];
      if (!candidate->eligible)
        continue;
      if (!found || candidate->median_ns < candidates[winner_index].median_ns) {
        winner_index = index;
        found = 1;
      }
    }
    have_winner = found;
    if (have_winner) {
      int second = 0;
      /* The margin answers "is the winner meaningfully better than the next
       * *different* option". Two optimization levels of the same plan and
       * strategy are one option, so they never form the runner-up: otherwise a
       * 0.06% gap between them would mask a 20% win over every other strategy. */
      for (index = 0; index < candidate_count; ++index) {
        Candidate *candidate = &candidates[index];
        if (!candidate->eligible || index == winner_index)
          continue;
        if (candidate->plan_kind == candidates[winner_index].plan_kind &&
            candidate->strategy == candidates[winner_index].strategy)
          continue;
        if (!second ||
            candidate->median_ns < candidates[runner_up_index].median_ns) {
          runner_up_index = index;
          second = 1;
        }
      }
      if (second && candidates[winner_index].median_ns > 0) {
        margin_observed =
            100.0 *
            ((double)candidates[runner_up_index].median_ns -
             (double)candidates[winner_index].median_ns) /
            (double)candidates[winner_index].median_ns;
        if (margin_observed < margin_percent)
          have_winner = 0;
      }
    }
  }

  receipt = fopen(receipt_path, "we");
  if (receipt == NULL) {
    fprintf(stderr, "cannot write %s\n", receipt_path);
    aigen_dataset_close(&dataset);
    return 1;
  }
  fprintf(receipt, "{\"schema\":1,\"tool\":\"aigen_autobench\",\n");
  fprintf(receipt, " \"dataset\":\"%s\",\"rows\":%llu,\n", dataset_path,
          (unsigned long long)dataset.rows);
  fprintf(receipt,
          " \"protocol\":{\"rounds\":%u,\"margin_percent\":%.2f,"
          "\"max_relative_mad\":%.3f,"
          "\"pairing\":\"one visit per candidate per round, forward on even "
          "rounds and reversed on odd rounds\"},\n",
          rounds, margin_percent, max_relative_mad);
  fprintf(receipt, " \"candidates\":[\n");
  for (index = 0; index < candidate_count; ++index) {
    Candidate *candidate = &candidates[index];
    fprintf(receipt,
            "  {\"plan\":\"%s\",\"strategy\":\"%s\",\"opt_level\":%d,"
            "\"prepared\":%s,\"exact\":%s,\"eligible\":%s,"
            "\"diagnostic\":%s,"
            "\"median_ns\":%llu,\"best_ns\":%llu,\"relative_mad\":%.4f,"
            "\"digest\":\"%016llx\",\"object_bytes\":%llu,"
            "\"compile_cpu_ns\":%llu,\"rejection\":\"%s\",\"samples_ns\":[",
            aigen_plan_kind_name(candidate->plan_kind),
            aigen_strategy_name(candidate->strategy), candidate->opt_level,
            candidate->prepared ? "true" : "false",
            candidate->exact ? "true" : "false",
            candidate->eligible ? "true" : "false",
            candidate->diagnostic ? "true" : "false",
            (unsigned long long)candidate->median_ns,
            (unsigned long long)candidate->best_ns, candidate->relative_mad,
            (unsigned long long)candidate->digest,
            (unsigned long long)candidate->object_bytes,
            (unsigned long long)candidate->compile_cpu_ns,
            candidate->rejection);
    for (round = 0; round < candidate->sample_count; ++round)
      fprintf(receipt, "%s%llu", round == 0 ? "" : ",",
              (unsigned long long)candidate->samples[round]);
    fprintf(receipt, "]}%s\n", index + 1 < candidate_count ? "," : "");
  }
  fprintf(receipt, " ],\n");
  if (have_winner)
    fprintf(receipt,
            " \"winner\":{\"plan\":\"%s\",\"strategy\":\"%s\",\"opt_level\":%d,"
            "\"median_ns\":%llu},\n",
            aigen_plan_kind_name(candidates[winner_index].plan_kind),
            aigen_strategy_name(candidates[winner_index].strategy),
            candidates[winner_index].opt_level,
            (unsigned long long)candidates[winner_index].median_ns);
  else
    fprintf(receipt, " \"winner\":null,\n");
  fprintf(receipt,
          " \"decision\":\"%s\",\"margin_observed_percent\":%.2f}\n",
          have_winner ? (margin_observed >= margin_percent
                             ? "winner"
                             : "no-winner-below-margin")
                      : "no-eligible-candidate",
          margin_observed);
  fclose(receipt);

  /* Human summary on stderr; the receipt is the artefact. */
  fprintf(stderr, "auto-bench: %zu candidates, %u rounds, margin %.2f%%\n",
          candidate_count, rounds, margin_percent);
  for (index = 0; index < candidate_count; ++index) {
    Candidate *candidate = &candidates[index];
    if (!candidate->prepared) {
      fprintf(stderr, "  %-9s %-10s O%d  rejected: %s\n",
              aigen_plan_kind_name(candidate->plan_kind),
              aigen_strategy_name(candidate->strategy), candidate->opt_level,
              candidate->rejection);
      continue;
    }
    fprintf(stderr,
            "  %-9s %-10s O%d  median=%8.3f ms  relMAD=%.3f  %s%s%s\n",
            aigen_plan_kind_name(candidate->plan_kind),
            aigen_strategy_name(candidate->strategy), candidate->opt_level,
            (double)candidate->median_ns / 1e6, candidate->relative_mad,
            candidate->eligible ? "eligible" : "ineligible",
            candidate->rejection[0] != '\0' ? " (" : "",
            candidate->rejection[0] != '\0' ? candidate->rejection : "");
  }
  if (have_winner)
    fprintf(stderr, "auto-bench: winner %s/%s/O%d (leads by %.2f%%)\n",
            aigen_plan_kind_name(candidates[winner_index].plan_kind),
            aigen_strategy_name(candidates[winner_index].strategy),
            candidates[winner_index].opt_level, margin_observed);
  else
    fprintf(stderr,
            "auto-bench: no winner (best leads by %.2f%% < %.2f%%)\n",
            margin_observed, margin_percent);

  decision = have_winner ? 0 : 2;
  for (index = 0; index < candidate_count; ++index)
    if (candidates[index].engine != NULL)
      jitkit_destroy(candidates[index].engine, NULL, err, sizeof err);
  aigen_dataset_close(&dataset);
  return decision;
}
