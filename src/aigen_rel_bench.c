#define _POSIX_C_SOURCE 200809L
#include "aigen_rel_lane.h"
#include "aigen_rel_tpch.h"
#include "aigen_rel_profile.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t now_ns(void) {
  struct timespec value;
  clock_gettime(CLOCK_MONOTONIC_RAW, &value);
  return (uint64_t)value.tv_sec * 1000000000ull + (uint64_t)value.tv_nsec;
}

static int write_profile_json(const char *path, const char *query,
                              uint64_t compile_ns, uint64_t execute_ns,
                              uint64_t sink_ns,
                              const aigen_rel_profile *profile) {
  FILE *file = fopen(path, "wb");
  if (!file)
    return 0;
  fprintf(file,
          "{\"query\":\"%s\",\"compile_ns\":%" PRIu64
          ",\"execute_ns\":%" PRIu64 ",\"sink_ns\":%" PRIu64
          ",\"profile_execute_ns\":%" PRIu64 ",\"node_count\":%u,\"nodes\":[",
          query, compile_ns, execute_ns, sink_ns, profile->execute_ns,
          profile->node_count);
  for (uint32_t index = 0; index < profile->node_count; ++index) {
    const aigen_rel_node_profile *node = &profile->node[index];
    fprintf(file,
            "%s{\"index\":%u,\"kind\":%u,\"input_rows\":%" PRIu64
            ",\"output_rows\":%" PRIu64 ",\"build_rows\":%" PRIu64
            ",\"probe_rows\":%" PRIu64 ",\"buckets\":%" PRIu64
            ",\"elapsed_ns\":%" PRIu64
            ",\"limit\":%" PRIu64
            ",\"mode\":%u,\"selected_output\":%u,\"fused\":%u"
            ",\"lazy\":%u,\"lazy_columns\":%u,\"lazy_rows\":%" PRIu64
            ",\"lazy_compact\":%u"
            ",\"consumers\":%u,\"branches\":%u,\"skipped_columns\":%u"
            ",\"raw_predicate\":%u,\"scan_runtime_filter\":%u,\"raw_rows\":%" PRIu64
            ",\"raw_candidates\":%" PRIu64 ",\"raw_eligible\":%u,\"raw_columns\":%u"
            ",\"join_domain\":%u,\"join_sorted_merge\":%u,\"join_host_probe\":%u,\"join_prefilter\":%u,\"join_prefilter_saved_rows\":%" PRIu64 ",\"filter_host_range\":%u,\"filter_host_compare_simd\":%u,\"group_domain\":%u,\"group_host\":%u,\"group_flow_bridge\":%u,\"string_short_circuit\":%u}",
            index ? "," : "", node->node_index, node->kind, node->input_rows,
            node->output_rows, node->build_rows, node->probe_rows,
            node->buckets, node->elapsed_ns, node->limit, node->mode,
            node->selected_output, node->fused, node->lazy, node->lazy_columns,
            node->lazy_rows, node->lazy_compact, node->consumers, node->branches,
            node->skipped_columns, node->raw_predicate, node->scan_runtime_filter,
            node->raw_rows,
            node->raw_candidates, node->raw_eligible, node->raw_columns,
            node->join_domain, node->join_sorted_merge, node->join_host_probe,
            node->join_prefilter,
            node->join_prefilter_saved_rows, node->filter_host_range,
            node->filter_host_compare_simd, node->group_domain, node->group_host,
            node->group_flow_bridge, node->string_short_circuit);
  }
  fprintf(file, "]}\n");
  int ok = fclose(file) == 0;
  return ok;
}

static int build_plan(const char *query, aigen_rel_plan *plan,
                      const char *raw_dir, char *error, size_t capacity) {
  if (strcmp(query, "q1") == 0)
    return aigen_rel_q1_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q2") == 0)
    return aigen_rel_q2_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q3") == 0)
    return aigen_rel_q3_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q4") == 0)
    return aigen_rel_q4_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q6") == 0)
    return aigen_rel_q6_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q10") == 0)
    return aigen_rel_q10_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q11") == 0)
    return aigen_rel_q11_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q12") == 0)
    return aigen_rel_q12_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q15") == 0)
    return aigen_rel_q15_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q5") == 0)
    return aigen_rel_q5_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q7") == 0)
    return aigen_rel_q7_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q8") == 0)
    return aigen_rel_q8_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q9") == 0)
    return aigen_rel_q9_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q13") == 0)
    return aigen_rel_q13_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q14") == 0)
    return aigen_rel_q14_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q16") == 0)
    return aigen_rel_q16_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q17") == 0)
    return aigen_rel_q17_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q22") == 0)
    return aigen_rel_q22_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q18") == 0)
    return aigen_rel_q18_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q19") == 0)
    return aigen_rel_q19_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q20") == 0)
    return aigen_rel_q20_plan(plan, raw_dir, error, capacity);
  if (strcmp(query, "q21") == 0)
    return aigen_rel_q21_plan(plan, raw_dir, error, capacity);
  if (error && capacity)
    snprintf(error, capacity, "aigen_rel_bench: unsupported query %s", query);
  return 0;
}

int main(int argc, char **argv) {
  if (argc != 4) {
    fprintf(stderr, "usage: aigen_rel_bench RAW_DIR QUERY OUT.tsv\n");
    return 2;
  }
  const char *raw_dir = argv[1];
  const char *query = argv[2];
  const char *out_path = argv[3];
  char error[512] = "";
  if (strcmp(query, "q1") != 0 && strcmp(query, "q2") != 0 &&
      strcmp(query, "q3") != 0 && strcmp(query, "q4") != 0 &&
      strcmp(query, "q6") != 0 && strcmp(query, "q10") != 0 &&
      strcmp(query, "q11") != 0 && strcmp(query, "q12") != 0 &&
      strcmp(query, "q15") != 0 && strcmp(query, "q18") != 0 &&
      strcmp(query, "q19") != 0 && strcmp(query, "q20") != 0 &&
      strcmp(query, "q21") != 0 && strcmp(query, "q5") != 0 &&
      strcmp(query, "q7") != 0 && strcmp(query, "q8") != 0 &&
      strcmp(query, "q9") != 0 && strcmp(query, "q13") != 0 &&
      strcmp(query, "q14") != 0 && strcmp(query, "q16") != 0 &&
      strcmp(query, "q17") != 0 && strcmp(query, "q22") != 0) {
    fprintf(stderr, "aigen_rel_bench: unsupported query %s\n", query);
    return 2;
  }
  const char *profile_out = getenv("AIGEN_REL_PROFILE_OUT");
  static aigen_rel_plan plan;
  if (!build_plan(query, &plan, raw_dir, error, sizeof(error))) {
    fprintf(stderr, "%s\n", error[0] ? error : "plan failed");
    return 1;
  }

  char oracle_error[512] = "";
  aigen_rel_result oracle;
  if (!aigen_rel_run_reference(&plan, &oracle, oracle_error,
                               sizeof(oracle_error))) {
    fprintf(stderr, "%s\n",
            oracle_error[0] ? oracle_error : "reference oracle failed");
    return 1;
  }
  uint64_t oracle_rows = oracle.table->rows;
  uint64_t oracle_digest = aigen_rel_digest(oracle.table);
  aigen_rel_result_free(&oracle);

  uint64_t started = now_ns();
  int ok = build_plan(query, &plan, raw_dir, error, sizeof(error));
  aigen_rel_lane *lane = NULL;
  if (ok)
    ok = aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof(error));
  uint64_t prepared = now_ns();
  aigen_rel_result result;
  memset(&result, 0, sizeof(result));
  aigen_rel_profile profile;
  memset(&profile, 0, sizeof(profile));
  if (ok) {
    if (profile_out)
      ok = aigen_rel_lane_run_profile(lane, &plan, &result, &profile, error,
                                      sizeof(error));
    else
      ok = aigen_rel_lane_run(lane, &plan, &result, error, sizeof(error));
  }
  uint64_t executed = now_ns();
  if (ok)
    ok = aigen_rel_write_table(result.table, out_path, error, sizeof(error));
  uint64_t finished = now_ns();
  if (!ok) {
    fprintf(stderr, "%s\n", error[0] ? error : "rel bench failed");
    if (lane) {
      char teardown[256];
      (void)aigen_rel_lane_release(lane, teardown, sizeof teardown);
    }
    aigen_rel_result_free(&result);
    return 1;
  }
  uint64_t answer_rows = result.table->rows;
  uint64_t answer_digest = aigen_rel_digest(result.table);
  char release_error[256] = "";
  int released = aigen_rel_lane_release(lane, release_error,
                                        sizeof(release_error));
  aigen_rel_result_free(&result);
  if (!released) {
    fprintf(stderr, "rel lane release failed: %s\n", release_error);
    return 1;
  }
  if (answer_rows != oracle_rows || answer_digest != oracle_digest) {
    fprintf(stderr,
            "oracle mismatch: rows %" PRIu64 "/%" PRIu64
            " digest %016" PRIx64 "/%016" PRIx64 "\n",
            answer_rows, oracle_rows, answer_digest, oracle_digest);
    return 1;
  }
  uint64_t elapsed = finished - started;
  uint64_t compile_ns = prepared - started;
  uint64_t execute_ns = executed - prepared;
  uint64_t sink_ns = finished - executed;
  if (profile_out &&
      !write_profile_json(profile_out, query, compile_ns, execute_ns, sink_ns,
                          &profile)) {
    fprintf(stderr, "rel bench: failed to write profile %s\n", profile_out);
    return 1;
  }
  printf("{\"query\":\"%s\",\"engine\":\"aigen_rel\",\"answer_rows\":%" PRIu64
         ",\"elapsed_ns\":%" PRIu64 ",\"compile_ns\":%" PRIu64
         ",\"execute_ns\":%" PRIu64 ",\"sink_ns\":%" PRIu64
         ",\"oracle_verified\":true}\n",
         query, answer_rows, elapsed, compile_ns, execute_ns, sink_ns);
  return 0;
}
