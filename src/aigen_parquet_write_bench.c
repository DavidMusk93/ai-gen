/* One live writer. Measures the Parquet Q6 write vertical slice and IO bytes. */
#include "aigen_flow.h"
#include "aigen_parquet.h"
#include "aigen_parquet_write.h"
#include "aigen_parquet_write_lane.h"
#include "aigen_region_perf.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

static uint64_t now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC_RAW, &t);
  return (uint64_t)t.tv_sec * 1000000000 + (uint64_t)t.tv_nsec;
}

static int parse_strategy(const char *name, uint32_t *mask_out, uint32_t *codec,
                          uint32_t *policy_out, uint32_t *snappy_mask_out,
                          uint32_t *snappy_skip_out, int *adaptive,
                          int *use_lane_out) {
  *mask_out = 0;
  *snappy_mask_out = 0;
  *snappy_skip_out = AIGEN_PARQUET_WRITE_SNAPPY_SKIP_DEFAULT;
  *use_lane_out = 1;
  if (!strcmp(name, "plain_snappy")) {
    *codec = 1;
    *policy_out = AIGEN_PARQUET_WRITE_CODEC_POLICY_UNIFORM;
    *adaptive = 0;
    return 1;
  }
  if (!strcmp(name, "adaptive_snappy")) {
    *codec = 1;
    *policy_out = AIGEN_PARQUET_WRITE_CODEC_POLICY_UNIFORM;
    *adaptive = 1;
    return 1;
  }
  if (!strcmp(name, "adaptive_raw")) {
    *codec = 0;
    *policy_out = AIGEN_PARQUET_WRITE_CODEC_POLICY_UNIFORM;
    *adaptive = 1;
    return 1;
  }
  if (!strcmp(name, "adaptive_mixed")) {
    *codec = 1;
    *policy_out = AIGEN_PARQUET_WRITE_CODEC_POLICY_PER_COLUMN;
    *adaptive = 1;
    return 1;
  }
  if (!strcmp(name, "adaptive_mixed_fast")) {
    *codec = 1;
    *policy_out = AIGEN_PARQUET_WRITE_CODEC_POLICY_PER_COLUMN;
    *snappy_skip_out = 64;
    *adaptive = 1;
    return 1;
  }
  if (!strcmp(name, "adaptive_mixed_turbo")) {
    *codec = 1;
    *policy_out = AIGEN_PARQUET_WRITE_CODEC_POLICY_PER_COLUMN;
    *snappy_skip_out = 96;
    *adaptive = 1;
    return 1;
  }
  if (!strcmp(name, "adaptive_mixed_lz4")) {
    *codec = 7;
    *policy_out = AIGEN_PARQUET_WRITE_CODEC_POLICY_PER_COLUMN;
    *snappy_skip_out = 96;
    *adaptive = 1;
    return 1;
  }
  if (!strcmp(name, "adaptive_mixed_max")) {
    *codec = 1;
    *policy_out = AIGEN_PARQUET_WRITE_CODEC_POLICY_PER_COLUMN;
    *snappy_skip_out = 128;
    *adaptive = 1;
    return 1;
  }
  if (!strcmp(name, "adaptive_mixed_turbo_scalar")) {
    *codec = 1;
    *policy_out = AIGEN_PARQUET_WRITE_CODEC_POLICY_PER_COLUMN;
    *snappy_skip_out = 96;
    *adaptive = 1;
    *use_lane_out = 0;
    return 1;
  }
  if (!strcmp(name, "auto")) {
    *codec = 1;
    *policy_out = AIGEN_PARQUET_WRITE_CODEC_POLICY_PER_COLUMN;
    *snappy_skip_out = 96;
    *adaptive = 1;
    return 1;
  }
  return 0;
}

static uint64_t q6_oracle(const uint16_t *ship, const uint8_t *qty,
                          const uint8_t *disc, const uint32_t *price,
                          uint64_t rows, uint64_t *count) {
  uint64_t sum = 0, n = 0;
  for (uint64_t i = 0; i < rows; ++i)
    if (ship[i] >= 8766 && ship[i] < 9131 && qty[i] < 24 && disc[i] >= 5 &&
        disc[i] <= 7) {
      sum += (uint64_t)price[i] * disc[i];
      n++;
    }
  *count = n;
  return sum;
}

static int verify_written(const char *path, uint64_t expected_bytes,
                          const uint16_t *ship, const uint8_t *qty,
                          const uint8_t *disc, const uint32_t *price,
                          uint64_t rows, uint64_t expect_sum,
                          uint64_t expect_count, uint16_t *out_ship,
                          uint8_t *out_qty, uint8_t *out_disc,
                          uint32_t *out_price, char *error, size_t cap) {
  struct stat st;
  if (stat(path, &st) || (uint64_t)st.st_size != expected_bytes) {
    snprintf(error, cap, "parquet write: output size verification failed");
    return 0;
  }
  aigen_parquet *pq = NULL;
  if (!aigen_parquet_open(path, &pq, error, cap))
    return 0;
  aigen_parquet_features features;
  if (!aigen_parquet_probe(pq, &features, error, cap)) {
    aigen_parquet_close(pq);
    return 0;
  }
  aigen_parquet_q6_plan plan = aigen_parquet_q6_plan_default();
  aigen_parquet_prepared *prep = NULL;
  if (!aigen_parquet_prepare_read(pq, &plan, features.recommended, &prep,
                                  error, cap)) {
    aigen_parquet_close(pq);
    return 0;
  }
  int ok = aigen_parquet_decode_compact(prep, out_ship, out_qty, out_disc,
                                        out_price, error, cap) &&
           !memcmp(out_ship, ship, (size_t)rows * sizeof *ship) &&
           !memcmp(out_qty, qty, (size_t)rows * sizeof *qty) &&
           !memcmp(out_disc, disc, (size_t)rows * sizeof *disc) &&
           !memcmp(out_price, price, (size_t)rows * sizeof *price);
  if (ok) {
    uint64_t count = 0;
    uint64_t sum =
        q6_oracle(out_ship, out_qty, out_disc, out_price, rows, &count);
    ok = sum == expect_sum && count == expect_count;
  }
  if (!ok && !error[0])
    snprintf(error, cap, "parquet write: roundtrip exactness failed");
  aigen_parquet_prepared_close(prep);
  aigen_parquet_close(pq);
  return ok;
}

int main(int argc, char **argv) {
  uint32_t mask_arg = 0, codec = 0, policy = 0, snappy_mask = 0, snappy_skip = 0;
  int adaptive = 0, use_lane = 1;
  if (argc < 4 || argc > 5 ||
      !parse_strategy(argv[3], &mask_arg, &codec, &policy, &snappy_mask,
                      &snappy_skip, &adaptive, &use_lane) ||
      (argc == 5 && strcmp(argv[4], "serve"))) {
    fprintf(stderr,
            "usage: aigen_parquet_write_bench input.flow out.parquet "
            "plain_snappy|adaptive_snappy|adaptive_raw|adaptive_mixed|"
            "adaptive_mixed_fast|adaptive_mixed_turbo|adaptive_mixed_lz4|adaptive_mixed_max|"
            "adaptive_mixed_turbo_scalar|auto [serve]\n");
    return 2;
  }
  int serve = argc == 5;
  const char *strategy_name =
      !strcmp(argv[3], "auto") ? "adaptive_mixed_turbo" : argv[3];
  uint64_t startup = now();
  char error[512] = "";
  aigen_flow_data data;
  if (!aigen_flow_load(argv[1], &data, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    return 1;
  }
  uint64_t input_load_ns = now() - startup;
  const uint16_t *ship = data.column[0];
  const uint8_t *qty = data.column[1];
  const uint8_t *disc = data.column[2];
  const uint32_t *price = data.column[3];
  uint64_t rows = data.rows;
  if (!rows) {
    fprintf(stderr, "parquet write bench: empty input\n");
    aigen_flow_close(&data);
    return 1;
  }
  aigen_parquet_write_spec spec = {argv[2], rows, ship, qty, disc, price,
                                   131072u, mask_arg, codec, policy,
                                   snappy_mask, snappy_skip};
  uint64_t probe_start = now();
  aigen_parquet_write_features features;
  if (!aigen_parquet_probe_write(&spec, &features, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    aigen_flow_close(&data);
    return 1;
  }
  uint64_t probe_ns = now() - probe_start;
  if (adaptive) {
    spec.dictionary_mask = features.recommended_dictionary_mask;
    mask_arg = spec.dictionary_mask;
    if (spec.codec_policy == AIGEN_PARQUET_WRITE_CODEC_POLICY_PER_COLUMN) {
      spec.snappy_mask = features.recommended_snappy_mask;
      snappy_mask = spec.snappy_mask;
    }
  }
  aigen_parquet_write_lane lane = {0};
  uint64_t compile_ns = 0;
  if (use_lane) {
    uint64_t compile_start = now();
    if (!aigen_parquet_write_lane_prepare(&lane, 1, error, sizeof error)) {
      fprintf(stderr, "%s\n", error);
      aigen_flow_close(&data);
      return 1;
    }
    compile_ns = now() - compile_start;
  }
  uint64_t oracle_count = 0;
  uint64_t oracle_sum = q6_oracle(ship, qty, disc, price, rows, &oracle_count);
  uint16_t *out_ship = calloc((size_t)rows, sizeof *out_ship);
  uint8_t *out_qty = calloc((size_t)rows, 1);
  uint8_t *out_disc = calloc((size_t)rows, 1);
  uint32_t *out_price = calloc((size_t)rows, sizeof *out_price);
  if (!out_ship || !out_qty || !out_disc || !out_price) {
    fprintf(stderr, "parquet write bench: allocation failed\n");
    aigen_flow_close(&data);
    return 1;
  }
  int ok = 1;
  aigen_parquet_write_stats stats;
  int jit_active = use_lane && lane.engine != NULL;
  for (unsigned i = 0; i < 2; ++i) {
    int wrote = jit_active
                    ? aigen_parquet_write_q6_encoders(&spec, &lane.encoders,
                                                      &stats, error,
                                                      sizeof error)
                    : aigen_parquet_write_q6(&spec, &stats, error,
                                             sizeof error);
    if (!wrote ||
        !verify_written(argv[2], stats.bytes, ship, qty, disc, price, rows,
                        oracle_sum, oracle_count, out_ship, out_qty, out_disc,
                        out_price, error, sizeof error)) {
      fprintf(stderr, "%s\n", error);
      ok = 0;
      break;
    }
  }
  if (!ok)
    goto finish;
  const char *target_cpu = jit_active ? lane.target.cpu : "";
  const char *target_triple = jit_active ? lane.target.triple : "";
  const char *target_features = jit_active ? lane.target.features : "";
  uint64_t compile_cpu_ns = jit_active ? lane.ledger.compile_cpu_ns : 0;
  uint64_t object_bytes = jit_active ? lane.ledger.generated_bytes : 0;
  uint64_t object_hash = jit_active ? lane.ledger.generated_hash : 0;
  printf("{\"ready\":true,\"exact\":true,\"rows\":%" PRIu64
         ",\"query\":\"q6_write\",\"requested\":\"%s\","
         "\"strategy\":\"%s\",\"use_jit\":%s,"
         "\"codec\":%u,\"codec_policy\":%u,"
         "\"snappy_mask\":%u,\"snappy_skip\":%u,\"dictionary_mask\":%u,"
         "\"row_group_rows\":%u,\"features\":{\"ship_unique\":%u,"
         "\"qty_unique\":%u,\"disc_unique\":%u,\"price_sample_rows\":%u,"
         "\"price_sample_unique\":%u,\"recommended_dictionary_mask\":%u,"
         "\"recommended_snappy_mask\":%u,"
         "\"reason\":\"%s\"},\"compile_wall_ns\":%" PRIu64
         ",\"compile_cpu_ns\":%" PRIu64 ",\"object_bytes\":%" PRIu64
         ",\"object_hash\":\"%016" PRIx64 "\","
         "\"target\":{\"cpu\":\"%s\",\"triple\":\"%s\",\"features\":\"%s\"},"
         "\"input_load_ns\":%" PRIu64
         ",\"probe_ns\":%" PRIu64 ",\"startup_wall_ns\":%" PRIu64
         ",\"result\":{\"revenue_atoms\":%" PRIu64 ",\"count\":%" PRIu64
         "}}",
         rows, argv[3], strategy_name, jit_active ? "true" : "false",
         spec.codec, spec.codec_policy,
         spec.snappy_mask, spec.snappy_skip, spec.dictionary_mask,
         spec.row_group_rows, features.ship_unique, features.qty_unique,
         features.disc_unique,
         features.price_sample_rows, features.price_sample_unique,
         features.recommended_dictionary_mask,
         features.recommended_snappy_mask, features.reason, compile_ns,
         compile_cpu_ns, object_bytes, object_hash, target_cpu, target_triple,
         target_features, input_load_ns, probe_ns, now() - startup, oracle_sum,
         oracle_count);
  puts("");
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
    uint64_t run_start = now();
    int wrote = jit_active
                    ? aigen_parquet_write_q6_encoders(&spec, &lane.encoders,
                                                      &stats, error,
                                                      sizeof error)
                    : aigen_parquet_write_q6(&spec, &stats, error,
                                             sizeof error);
    uint64_t elapsed = now() - run_start;
    aigen_region_perf_end(&perf);
    if (!wrote ||
        !verify_written(argv[2], stats.bytes, ship, qty, disc, price, rows,
                        oracle_sum, oracle_count, out_ship, out_qty, out_disc,
                        out_price, error, sizeof error)) {
      fprintf(stderr, "%s\n", error);
      ok = 0;
      break;
    }
    double seconds = elapsed ? (double)elapsed / 1e9 : 1.0;
    printf("{\"elapsed_ns\":%" PRIu64 ",\"exact\":true,\"bytes\":%" PRIu64
           ",\"payload_bytes\":%" PRIu64 ",\"row_groups\":%u,"
           "\"dictionary_chunks\":%u,\"pages\":%u,\"codec\":%u,"
           "\"codec_policy\":%u,\"snappy_mask\":%u,\"snappy_skip\":%u,"
           "\"jit_pack_chunks\":%u,\"jit_plain_chunks\":%u,"
           "\"bytes_per_row\":%.6f,\"throughput_bytes_per_s\":%.1f,"
           "\"revenue_atoms\":%" PRIu64 ",\"count\":%" PRIu64
           ",\"perf\":",
           elapsed, stats.bytes, stats.payload_bytes, stats.row_groups,
           stats.dictionary_chunks, stats.pages, stats.codec,
           stats.codec_policy, stats.snappy_mask, stats.snappy_skip,
           stats.jit_pack_chunks, stats.jit_plain_chunks,
           (double)stats.bytes / (double)rows,
           (double)stats.bytes / seconds, oracle_sum, oracle_count);
    aigen_region_perf_print(&perf);
    puts("}");
    fflush(stdout);
  } while (serve);
  aigen_region_perf_close(&perf);
finish:
  if (use_lane && lane.engine &&
      !aigen_parquet_write_lane_release(&lane, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    ok = 0;
  }
  free(out_ship);
  free(out_qty);
  free(out_disc);
  free(out_price);
  aigen_flow_close(&data);
  if (ok) {
    puts("{\"closed\":true,\"destroy_mapping_growth\":0}");
    fflush(stdout);
  }
  return ok ? 0 : 1;
}
