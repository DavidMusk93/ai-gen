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
#include <unistd.h>

#include "aigen_autobench_metrics.h"
#include "aigen_codegen.h"
#include "aigen_kernel.h"
#include "aigen_plans.h"
#include "jitkit.h"
#include "jitkit_ir.h"

/* The lane resolves only published symbols. LLVM lowers a block-wide clear to a
 * memset call, so the runtime surface the generated code needs includes it. */
static void publish_runtime_symbols(jitkit_engine *engine, char *err,
                                    size_t errlen) {
  (void)jitkit_add_host_symbol(engine, "memset", (void *)&memset, err, errlen);
  (void)jitkit_add_host_symbol(engine, "memcpy", (void *)&memcpy, err, errlen);
}

#define MAX_CANDIDATES 64
#define MAX_ROUNDS 63

typedef struct {
  int found;
  int resolved;
  int single_candidate;
  size_t winner;
  size_t second;
  double margin;
} PerPlan;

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
  aigen_block_bounds bounds[AIGEN_MAX_COLUMNS];
  size_t bounds_used;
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
  aigen_autobench_hw hardware;
  char rejection[160];
} Candidate;

/* Host facts the receipt has to carry: a ratio measured on a machine whose
 * resources changed mid-run is not a ratio. */
typedef struct {
  long cores;
  uint64_t mem_available_bytes;
  double load1;
  char cpu_model[96];
} HostFacts;

static int read_host_facts(HostFacts *out) {
  FILE *file;
  memset(out, 0, sizeof *out);
  out->cores = sysconf(_SC_NPROCESSORS_ONLN);
  file = fopen("/proc/meminfo", "re");
  if (file != NULL) {
    char line[256];
    while (fgets(line, sizeof line, file) != NULL)
      if (sscanf(line, "MemAvailable: %lu kB", &out->mem_available_bytes) == 1) {
        out->mem_available_bytes *= 1024;
        break;
      }
    fclose(file);
  }
  file = fopen("/proc/loadavg", "re");
  if (file != NULL) {
    if (fscanf(file, "%lf", &out->load1) != 1)
      out->load1 = 0.0;
    fclose(file);
  }
  file = fopen("/proc/cpuinfo", "re");
  if (file != NULL) {
    char line[256];
    while (fgets(line, sizeof line, file) != NULL)
      if (strncmp(line, "model name", 10) == 0) {
        const char *colon = strchr(line, ':');
        if (colon != NULL)
          snprintf(out->cpu_model, sizeof out->cpu_model, "%s", colon + 2);
        break;
      }
    fclose(file);
  }
  {
    const size_t length = strlen(out->cpu_model);
    if (length > 0 && out->cpu_model[length - 1] == '\n')
      out->cpu_model[length - 1] = '\0';
  }
  return out->cores > 0;
}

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
    snprintf(candidate->rejection, sizeof candidate->rejection, "%.*s",
               (int)(sizeof candidate->rejection - 1), err);
    return;
  }
  memset(&config, 0, sizeof config);
  config.max_object_bytes = 4u << 20;
  config.opt_level = candidate->opt_level;
  if (jitkit_create(&config, &candidate->engine, err, errlen) != JITKIT_OK) {
    snprintf(candidate->rejection, sizeof candidate->rejection, "%.*s",
               (int)(sizeof candidate->rejection - 1), err);
    return;
  }
  publish_runtime_symbols(candidate->engine, err, errlen);
  context = LLVMContextCreate();
  module = aigen_codegen_build(&plan, &layout, context, &generator_problem);
  if (module == NULL) {
    snprintf(candidate->rejection, sizeof candidate->rejection, "codegen: %s",
             generator_problem != NULL ? generator_problem : "unknown");
    LLVMContextDispose(context);
    return;
  }
  if (jitkit_add_module(candidate->engine, module, err, errlen) != JITKIT_OK) {
    snprintf(candidate->rejection, sizeof candidate->rejection, "%.*s",
               (int)(sizeof candidate->rejection - 1), err);
    LLVMDisposeModule(module);
    LLVMContextDispose(context);
    return;
  }
  LLVMDisposeModule(module);
  LLVMContextDispose(context);
  if (jitkit_lookup(candidate->engine, "aigen_kernel", &entry, err, errlen) !=
      JITKIT_OK) {
    snprintf(candidate->rejection, sizeof candidate->rejection, "%.*s",
               (int)(sizeof candidate->rejection - 1), err);
    return;
  }
  candidate->kernel = (aigen_kernel_fn)entry;
  memset(&ledger, 0, sizeof ledger);
  jitkit_ledger_read(candidate->engine, &ledger);
  candidate->object_bytes = ledger.generated_bytes;
  candidate->compile_cpu_ns = ledger.compile_cpu_ns;

  memset(&candidate->io, 0, sizeof candidate->io);
  candidate->io.rows = (int64_t)dataset->rows;
  candidate->io.column_count = (int32_t)layout.count;
  for (index = 0; index < layout.count; ++index)
    candidate->io.columns[index] =
        aigen_column_bytes(dataset, layout.columns[index]);
  memset(candidate->bounds, 0, sizeof candidate->bounds);
  candidate->bounds_used = 0;
  candidate->io.block_size = 1024;
  for (index = 0; index < layout.predicate_count; ++index) {
    if (aigen_dataset_block_bounds(dataset, layout.columns[index],
                                   (size_t)candidate->io.block_size,
                                   &candidate->bounds[candidate->bounds_used])) {
      candidate->io.block_mins[index] =
          candidate->bounds[candidate->bounds_used].mins;
      candidate->io.block_maxs[index] =
          candidate->bounds[candidate->bounds_used].maxs;
      candidate->io.block_count =
          (int64_t)candidate->bounds[candidate->bounds_used].block_count;
      candidate->bounds_used += 1;
    }
  }

  candidate->kernel(&candidate->io);
  memset(&produced, 0, sizeof produced);
  {
    uint32_t write = 0;
    for (group = 0; group < plan.group_capacity; ++group) {
      size_t slot;
      if (candidate->io.seen[group] == 0)
        continue;
      produced.rows[write].group = group;
      produced.rows[write].key =
          aigen_strategy_is_hash(candidate->strategy)
              ? candidate->io.keys[group]
              : group;
      produced.rows[write].count = candidate->io.counts[group];
      produced.grouped_rows += candidate->io.counts[group];
      for (slot = 0; slot < AIGEN_MAX_AGGREGATES; ++slot)
        produced.rows[write].sums[slot] = candidate->io.sums[group][slot];
      write += 1;
    }
    produced.group_count = write;
  }
  if (aigen_strategy_is_hash(candidate->strategy)) {
    uint32_t left;
    for (left = 0; left + 1 < produced.group_count; ++left) {
      uint32_t right;
      for (right = left + 1; right < produced.group_count; ++right)
        if (produced.rows[right].key < produced.rows[left].key) {
          aigen_group_result swap = produced.rows[left];
          produced.rows[left] = produced.rows[right];
          produced.rows[right] = swap;
        }
    }
    /* Canonical numbering: after sorting by key, the row index is the group. */
    {
      uint32_t row_index;
      for (row_index = 0; row_index < produced.group_count; ++row_index)
        produced.rows[row_index].group = row_index;
    }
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
  int declared_threads = 1;
  int allow_busy = 0;
  const char *only_spec = NULL;
  double margin_percent = 3.0;
  double max_relative_mad = 0.10;
  aigen_dataset dataset;
  Candidate candidates[MAX_CANDIDATES];
  size_t candidate_count = 0;
  int grid_truncated = 0;
  char host_cpu_model[96] = {0};
  long host_cores = 0;
  uint64_t host_mem_available = 0;
  uint64_t host_need_bytes = 0;
  double host_load1 = 0.0;
  /* Measured (feedback/0002, 0003): branchless, unroll4 and masked_simd are
   * dominated on every plan. They stay selectable with --only, but the default
   * grid carries the survivors plus the newest candidate. */
  static const aigen_strategy kStrategies[] = {
      AIGEN_STRATEGY_SCALAR,     AIGEN_STRATEGY_VEC4,
      AIGEN_STRATEGY_PIPELINED,  AIGEN_STRATEGY_PREFILTER,
      AIGEN_STRATEGY_HASH_GROUP, AIGEN_STRATEGY_HASH_VEC4};
  static const int kOptLevels[] = {2, 3};
  char err[512] = {0};
  size_t index;
  uint32_t round;
  FILE *receipt;
  int decision = 0;
  int have_winner = 0;
  int resolved_plans = 0;
  int total_plans = 0;
  PerPlan per_plan[AIGEN_PLAN_KIND_COUNT] = {0};

  for (index = 1; index < (size_t)argc; ++index) {
    if (strcmp(argv[index], "--rounds") == 0 && index + 1 < (size_t)argc)
      rounds = (uint32_t)atoi(argv[++index]);
    else if (strcmp(argv[index], "--margin") == 0 && index + 1 < (size_t)argc)
      margin_percent = atof(argv[++index]);
    else if (strcmp(argv[index], "--threads") == 0 && index + 1 < (size_t)argc)
      declared_threads = atoi(argv[++index]);
    else if (strcmp(argv[index], "--allow-busy") == 0)
      allow_busy = 1;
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

  /* Resource contract. The receipt is only a decision if the machine had what
   * the run needed and was not already busy: three rounds of join numbers were
   * wasted learning that a loaded host produces 2x spreads. */
  {
    HostFacts host;
    uint64_t need_bytes = 0;
    size_t column;
    if (!read_host_facts(&host)) {
      fprintf(stderr, "cannot read host facts (nproc/meminfo/loadavg)\n");
      aigen_dataset_close(&dataset);
      return 1;
    }
    for (column = 0; column < dataset.column_count; ++column)
      need_bytes += dataset.columns[column].bytes;
    need_bytes = need_bytes * 3 / 2; /* mapping plus per-candidate tables */
    fprintf(stderr,
            "autobench host: %ld cores, %.0f MB available, load1 %.2f, threads "
            "declared %d, working set ~%.0f MB\n",
            host.cores, (double)host.mem_available_bytes / (1024.0 * 1024.0),
            host.load1, declared_threads,
            (double)need_bytes / (1024.0 * 1024.0));
    if (host.mem_available_bytes < need_bytes) {
      fprintf(stderr,
              "refusing to measure: %.0f MB available < %.0f MB needed; this is "
              "the condition under which the join bench died in swap\n",
              (double)host.mem_available_bytes / (1024.0 * 1024.0),
              (double)need_bytes / (1024.0 * 1024.0));
      aigen_dataset_close(&dataset);
      return 2;
    }
    if (!allow_busy && host.load1 > 0.5 * (double)host.cores) {
      fprintf(stderr,
              "refusing to measure: load1 %.2f above half the %ld cores; pass "
              "--allow-busy to record an explicitly unstable run\n",
              host.load1, host.cores);
      aigen_dataset_close(&dataset);
      return 2;
    }
    if (declared_threads < 1 || declared_threads > host.cores) {
      fprintf(stderr,
              "declared threads %d outside 1..%ld; a receipt must state the "
              "parallelism it used\n",
              declared_threads, host.cores);
      aigen_dataset_close(&dataset);
      return 2;
    }
    /* Keep the facts for the receipt. */
    snprintf(host_cpu_model, sizeof host_cpu_model, "%s", host.cpu_model);
    host_cores = host.cores;
    host_mem_available = host.mem_available_bytes;
    host_load1 = host.load1;
    host_need_bytes = need_bytes;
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
        /* hash_group is the only strategy for an open domain, and it is
         * meaningless for a closed one: the grid carries it where it applies. */
        {
          const int open = plan.group_key_count > 0 &&
                           plan.group_keys[0].value_count == 0;
          const int hash = kStrategies[strategy_index] ==
                               AIGEN_STRATEGY_HASH_GROUP ||
                           kStrategies[strategy_index] ==
                               AIGEN_STRATEGY_HASH_VEC4;
          if (open != hash)
            continue;
        }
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
          if (candidate_count == MAX_CANDIDATES) {
            /* A silently cut grid looks like a complete measurement. Refuse the
             * run instead: the cap is a memory guard, not a policy. */
            grid_truncated = 1;
            break;
          }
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

  /* Auto-bench data collection: one untimed hardware-counter pass per prepared
   * candidate after timing, so PMU setup never enters a timing sample. */
  for (index = 0; index < candidate_count; ++index) {
    Candidate *candidate = &candidates[index];
    if (!candidate->prepared)
      continue;
    aigen_autobench_hw_open(&candidate->hardware);
    aigen_autobench_hw_begin(&candidate->hardware);
    candidate->kernel(&candidate->io);
    aigen_autobench_hw_end(&candidate->hardware);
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

  /* Decisions are per plan: comparing Q6's two aggregates against Q1's eight is
   * not a comparison, it is two different jobs. Within a plan, the winner must
   * lead the next *different* strategy by the margin. */
  {
    aigen_plan_kind kind;
    for (kind = 0; kind < AIGEN_PLAN_KIND_COUNT; ++kind) {
      size_t best = 0;
      size_t second = 0;
      int found = 0;
      int second_found = 0;
      double lead = 0.0;
      for (index = 0; index < candidate_count; ++index) {
        Candidate *candidate = &candidates[index];
        if (!candidate->eligible || candidate->plan_kind != kind)
          continue;
        if (!found || candidate->median_ns < candidates[best].median_ns) {
          best = index;
          found = 1;
        }
      }
      if (!found) {
        per_plan[kind].found = 0;
        per_plan[kind].resolved = 0;
        per_plan[kind].margin = 0.0;
        continue;
      }
      /* Candidate index 0 is a valid winner, so "winner == 0" cannot mean
       * "no winner": the explicit flag is what the receipt writer checks. */
      per_plan[kind].found = 1;
      per_plan[kind].winner = best;
      for (index = 0; index < candidate_count; ++index) {
        Candidate *candidate = &candidates[index];
        if (!candidate->eligible || candidate->plan_kind != kind ||
            index == best)
          continue;
        if (candidate->strategy == candidates[best].strategy)
          continue; /* another opt level of the same option */
        if (!second_found ||
            candidate->median_ns < candidates[second].median_ns) {
          second = index;
          second_found = 1;
        }
      }
      per_plan[kind].single_candidate = second_found ? 0 : 1;
      if (second_found && candidates[best].median_ns > 0) {
        lead = 100.0 *
               ((double)candidates[second].median_ns -
                (double)candidates[best].median_ns) /
               (double)candidates[best].median_ns;
        per_plan[kind].margin = lead;
        per_plan[kind].resolved = lead >= margin_percent;
      } else {
        /* A plan measured alone cannot confirm anything: there is nothing to
         * compare against, and reporting it as resolved would let a round of
         * one-candidate runs look like a decision. */
        per_plan[kind].margin = 0.0;
        per_plan[kind].resolved = 0;
        per_plan[kind].single_candidate = 1;
      }
      per_plan[kind].second = second;
      if (per_plan[kind].resolved)
        resolved_plans += 1;
      total_plans += 1;
    }
    have_winner = resolved_plans == total_plans;
  }

  receipt = fopen(receipt_path, "we");
  if (receipt == NULL) {
    fprintf(stderr, "cannot write %s\n", receipt_path);
    aigen_dataset_close(&dataset);
    return 1;
  }
  fprintf(receipt, "{\"schema\":1,\"tool\":\"aigen_autobench\",\n");
  fprintf(receipt,
          " \"host\":{\"cpu\":\"%s\",\"cores\":%ld,\"mem_available_bytes\":%llu,"
          "\"load1\":%.2f,\"working_set_bytes\":%llu},\n",
          host_cpu_model, host_cores, (unsigned long long)host_mem_available,
          host_load1, (unsigned long long)host_need_bytes);
  fprintf(receipt, " \"engine_config\":{\"threads\":%d,\"opt_levels\":\"2,3\","
                   "\"runtime_filter\":false,\"prefetch_distance\":0},\n",
          declared_threads);
  fprintf(receipt, " \"dataset\":\"%s\",\"rows\":%llu,\n", dataset_path,
          (unsigned long long)dataset.rows);
  {
    uint64_t column_bytes = 0;
    uint32_t column;
    for (column = 0; column < dataset.column_count; ++column)
      column_bytes += dataset.columns[column].bytes;
    fprintf(receipt,
            " \"workload_profile\":{\"rows\":%llu,\"columns\":%u,"
            "\"column_bytes\":%llu},\n",
            (unsigned long long)dataset.rows, dataset.column_count,
            (unsigned long long)column_bytes);
  }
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
            "\"compile_cpu_ns\":%llu,\"rejection\":\"%s\",\"hardware\":",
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
    if (candidate->prepared)
      aigen_autobench_hw_print_json(receipt, &candidate->hardware);
    else
      fprintf(receipt, "null");
    fprintf(receipt, ",\"samples_ns\":[");
    for (round = 0; round < candidate->sample_count; ++round)
      fprintf(receipt, "%s%llu", round == 0 ? "" : ",",
              (unsigned long long)candidate->samples[round]);
    fprintf(receipt, "]}%s\n", index + 1 < candidate_count ? "," : "");
  }
  fprintf(receipt, " ],\n");
  fprintf(receipt, " \"margin_percent\":%.2f,\n", margin_percent);
  fprintf(receipt, " \"per_plan\":[\n");
  {
    aigen_plan_kind kind;
    int first = 1;
    for (kind = 0; kind < AIGEN_PLAN_KIND_COUNT; ++kind) {
      if (!per_plan[kind].found)
        continue;
      if (!first)
        fprintf(receipt, ",\n");
      first = 0;

      fprintf(receipt,
              "  {\"plan\":\"%s\",\"winner\":{\"strategy\":\"%s\","
              "\"opt_level\":%d,\"median_ns\":%llu},"
              "\"margin_over_next_strategy_percent\":%.2f,"
              "\"resolved\":%s,\"single_candidate\":%s}",
              aigen_plan_kind_name(kind),
              aigen_strategy_name(candidates[per_plan[kind].winner].strategy),
              candidates[per_plan[kind].winner].opt_level,
              (unsigned long long)candidates[per_plan[kind].winner].median_ns,
              per_plan[kind].margin,
              per_plan[kind].resolved ? "true" : "false",
              per_plan[kind].single_candidate ? "true" : "false");
    }
    fprintf(receipt, "\n ],\n");
  }
  fprintf(receipt, " \"grid_truncated\":%s,\"candidate_cap\":%d,\n",
          grid_truncated ? "true" : "false", MAX_CANDIDATES);
  fprintf(receipt, " \"decision\":\"%s\"}\n",
          grid_truncated ? "truncated-grid"
          : have_winner ? "resolved"
                        : "unresolved");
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
  {
    aigen_plan_kind kind;
    for (kind = 0; kind < AIGEN_PLAN_KIND_COUNT; ++kind) {
      if (!per_plan[kind].found)
        continue;
      fprintf(stderr,
              "auto-bench: %-9s winner %-10s O%d (leads next strategy by "
              "%.2f%%, %s)\n",
              aigen_plan_kind_name(kind),
              aigen_strategy_name(candidates[per_plan[kind].winner].strategy),
              candidates[per_plan[kind].winner].opt_level,
              per_plan[kind].margin,
              per_plan[kind].single_candidate ? "single candidate: no comparison"
              : per_plan[kind].resolved ? "resolved"
                                        : "inside margin");
    }
    fprintf(stderr, "auto-bench: %d of %d plans resolved\n", resolved_plans,
            total_plans);
  }

  if (grid_truncated) {
    fprintf(stderr,
            "auto-bench: candidate grid truncated at %d; raise MAX_CANDIDATES "
            "or narrow the grid -- this run is not a decision\n",
            MAX_CANDIDATES);
    decision = 2;
  } else {
    decision = have_winner ? 0 : 2;
  }
  for (index = 0; index < candidate_count; ++index) {
    size_t bound_index;
    if (candidates[index].engine != NULL)
      jitkit_destroy(candidates[index].engine, NULL, err, sizeof err);
    if (candidates[index].prepared)
      aigen_autobench_hw_close(&candidates[index].hardware);
    for (bound_index = 0; bound_index < candidates[index].bounds_used;
         ++bound_index)
      aigen_block_bounds_free(&candidates[index].bounds[bound_index]);
  }
  aigen_dataset_close(&dataset);
  return decision;
}
