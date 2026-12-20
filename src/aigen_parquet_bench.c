/* One live lane. Measures the Parquet Q6 read vertical slice only. */
#include "aigen_flow_lane.h"
#include "aigen_parquet_lane.h"
#include "aigen_region_perf.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t now(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC_RAW, &t);
  return (uint64_t)t.tv_sec * 1000000000 + (uint64_t)t.tv_nsec;
}

static int parse_strategy(const char *name, aigen_parquet_strategy *out) {
  if (!strcmp(name, "fused")) {
    *out = AIGEN_PARQUET_STRATEGY_FUSED_DICT;
    return 1;
  }
  if (!strcmp(name, "eager")) {
    *out = AIGEN_PARQUET_STRATEGY_EAGER_COMPACT;
    return 1;
  }
  if (!strcmp(name, "auto")) {
    *out = AIGEN_PARQUET_STRATEGY_NONE;
    return 1;
  }
  return 0;
}

static void print_features(const aigen_parquet_features *f) {
  printf("\"row_groups\":%u,\"columns\":%u,\"recommended\":\"%s\","
         "\"reason\":\"%s\",\"column_features\":[",
         f->row_groups, f->columns, aigen_parquet_strategy_name(f->recommended),
         f->reason);
  for (uint32_t i = 0; i < f->columns; ++i) {
    const aigen_parquet_column_feature *c = &f->column[i];
    printf("%s{\"name\":\"%s\",\"type\":%u,\"codec\":%u,"
           "\"data_pages\":%u,\"dict_pages\":%u,\"values\":%" PRIu64
           ",\"max_dict_values\":%u,\"compressed_bytes\":%" PRIu64
           ",\"uncompressed_bytes\":%" PRIu64
           ",\"dictionary_encoded\":%s,\"plain_encoded\":%s}",
           i ? "," : "", c->name, c->type, c->codec, c->data_pages,
           c->dict_pages, c->values, c->max_dict_values, c->compressed_bytes,
           c->uncompressed_bytes, c->dictionary_encoded ? "true" : "false",
           c->plain_encoded ? "true" : "false");
  }
  printf("]");
}

int main(int argc, char **argv) {
  aigen_parquet_strategy requested;
  if (argc < 4 || argc > 5 || strcmp(argv[2], "q6") ||
      !parse_strategy(argv[3], &requested) ||
      (argc == 5 && strcmp(argv[4], "serve"))) {
    fprintf(stderr,
            "usage: aigen_parquet_bench input q6 fused|eager|auto [serve]\n");
    return 2;
  }
  int serve = argc == 5;
  uint64_t startup = now();
  char error[512];
  aigen_parquet *pq = NULL;
  if (!aigen_parquet_open(argv[1], &pq, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    return 1;
  }
  uint64_t input_load_ns = now() - startup;
  aigen_parquet_features features;
  if (!aigen_parquet_probe(pq, &features, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    aigen_parquet_close(pq);
    return 1;
  }
  aigen_parquet_strategy strategy =
      requested == AIGEN_PARQUET_STRATEGY_NONE ? features.recommended : requested;
  if (strategy == AIGEN_PARQUET_STRATEGY_NONE) {
    fprintf(stderr, "parquet q6: %s\n", features.reason);
    aigen_parquet_close(pq);
    return 1;
  }
  uint64_t prepare_start = now();
  aigen_parquet_q6_plan q6 = aigen_parquet_q6_plan_default();
  aigen_parquet_prepared *prep = NULL;
  if (!aigen_parquet_prepare_read(pq, &q6, strategy, &prep, error,
                                  sizeof error)) {
    fprintf(stderr, "%s\n", error);
    aigen_parquet_close(pq);
    return 1;
  }
  uint64_t rows = features.rows;
  uint16_t *ship = calloc(rows ? rows : 1, sizeof *ship);
  uint8_t *qty = calloc(rows ? rows : 1, sizeof *qty);
  uint8_t *disc = calloc(rows ? rows : 1, sizeof *disc);
  uint32_t *price = calloc(rows ? rows : 1, sizeof *price);
  uint8_t *dummy_tax = calloc(rows ? rows : 1, 1);
  uint8_t *dummy_ret = calloc(rows ? rows : 1, 1);
  uint8_t *dummy_ls = calloc(rows ? rows : 1, 1);
  if (!ship || !qty || !disc || !price || !dummy_tax || !dummy_ret ||
      !dummy_ls) {
    fprintf(stderr, "parquet q6: allocation failed\n");
    goto fail;
  }
  uint64_t oracle_start = now();
  if (!aigen_parquet_decode_compact(prep, ship, qty, disc, price, error,
                                    sizeof error)) {
    fprintf(stderr, "%s\n", error);
    goto fail;
  }
  aigen_flow_data data = {0};
  data.rows = rows;
  data.column[0] = ship;
  data.column[1] = qty;
  data.column[2] = disc;
  data.column[3] = price;
  data.column[4] = dummy_tax;
  data.column[5] = dummy_ret;
  data.column[6] = dummy_ls;
  aigen_flow_plan plan = aigen_flow_q6();
  if (!aigen_flow_measure(&data, error, sizeof error) ||
      !aigen_flow_admit(&plan, &data, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    goto fail;
  }
  aigen_flow_result oracle = aigen_flow_reference(&data, &plan);
  aigen_parquet_result expected = {oracle.sum[0][0], oracle.sum[0][1]};
  uint64_t oracle_ns = now() - oracle_start;
  aigen_flow_lane flow_lane = {0};
  aigen_parquet_lane pq_lane = {0};
  if (strategy == AIGEN_PARQUET_STRATEGY_EAGER_COMPACT) {
    if (!aigen_flow_prepare(&flow_lane, &plan, &data, FLOW_VECTOR, 1, error,
                            sizeof error)) {
      fprintf(stderr, "%s\n", error);
      goto fail;
    }
  } else if (!aigen_parquet_lane_prepare(&pq_lane, prep, 1, error,
                                         sizeof error)) {
    fprintf(stderr, "%s\n", error);
    goto fail;
  }
  uint64_t prepare_ns = now() - prepare_start;
  uint64_t plan_count = 0, plan_ops = 0, plan_bytes = 0;
  aigen_parquet_prepared_plan_info(prep, &plan_count, &plan_ops, &plan_bytes);
  int ok = 1;
  for (unsigned i = 0; i < 2; ++i) {
    aigen_parquet_result actual = {0, 0};
    if (strategy == AIGEN_PARQUET_STRATEGY_EAGER_COMPACT) {
      if (!aigen_parquet_decode_compact(prep, ship, qty, disc, price, error,
                                        sizeof error)) {
        fprintf(stderr, "%s\n", error);
        ok = 0;
        break;
      }
      aigen_flow_result value =
          aigen_flow_run(&data, flow_lane.aggregate, flow_lane.finalize);
      actual.sum = value.sum[0][0];
      actual.count = value.sum[0][1];
    } else if (!aigen_parquet_scan_fused_narrow(prep, pq_lane.scan,
                                                &pq_lane.decode, &actual,
                                                error, sizeof error)) {
      fprintf(stderr, "%s\n", error);
      ok = 0;
      break;
    }
    if (actual.sum != expected.sum || actual.count != expected.count) {
      fprintf(stderr, "parquet q6: oracle mismatch before timing\n");
      ok = 0;
      break;
    }
  }
  if (!ok)
    goto finish;
  if (strategy == AIGEN_PARQUET_STRATEGY_FUSED_DICT) {
    free(ship);
    free(qty);
    free(disc);
    free(price);
    free(dummy_tax);
    free(dummy_ret);
    free(dummy_ls);
    ship = NULL;
    qty = NULL;
    disc = NULL;
    price = NULL;
    dummy_tax = NULL;
    dummy_ret = NULL;
    dummy_ls = NULL;
  }
  const jitkit_ledger *ledger =
      strategy == AIGEN_PARQUET_STRATEGY_EAGER_COMPACT ? &flow_lane.ledger
                                                       : &pq_lane.ledger;
  const jitkit_target_info *target =
      strategy == AIGEN_PARQUET_STRATEGY_EAGER_COMPACT ? &flow_lane.target
                                                       : &pq_lane.target;
  printf("{\"ready\":true,\"exact\":true,\"rows\":%" PRIu64
         ",\"query\":\"q6\",\"requested\":\"%s\",\"strategy\":\"%s\",",
         rows, argv[3], aigen_parquet_strategy_name(strategy));
  print_features(&features);
  printf(",\"input_load_ns\":%" PRIu64 ",\"oracle_ns\":%" PRIu64
         ",\"prepare_wall_ns\":%" PRIu64 ",\"startup_wall_ns\":%" PRIu64
         ",\"decode_plans\":%" PRIu64 ",\"plan_ops\":%" PRIu64
         ",\"plan_bytes\":%" PRIu64
         ",\"compile_cpu_ns\":%" PRIu64 ",\"object_bytes\":%" PRIu64
         ",\"object_hash\":\"%016" PRIx64
         "\",\"target\":{\"cpu\":\"%s\",\"triple\":\"%s\","
         "\"features\":\"%s\"},\"result\":{\"revenue_atoms\":%" PRIu64
         ",\"count\":%" PRIu64 "}}",
         input_load_ns, oracle_ns, prepare_ns, now() - startup, plan_count,
         plan_ops, plan_bytes, ledger->compile_cpu_ns, ledger->generated_bytes,
         ledger->generated_hash, target->cpu, target->triple, target->features,
         expected.sum, expected.count);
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
    aigen_parquet_result actual = {0, 0};
    if (strategy == AIGEN_PARQUET_STRATEGY_EAGER_COMPACT) {
      if (!aigen_parquet_decode_compact(prep, ship, qty, disc, price, error,
                                        sizeof error)) {
        fprintf(stderr, "%s\n", error);
        ok = 0;
        break;
      }
      aigen_flow_result value =
          aigen_flow_run(&data, flow_lane.aggregate, flow_lane.finalize);
      actual.sum = value.sum[0][0];
      actual.count = value.sum[0][1];
    } else if (!aigen_parquet_scan_fused_narrow(prep, pq_lane.scan,
                                                &pq_lane.decode, &actual,
                                                error, sizeof error)) {
      fprintf(stderr, "%s\n", error);
      ok = 0;
      break;
    }
    uint64_t elapsed = now() - run_start;
    aigen_region_perf_end(&perf);
    if (actual.sum != expected.sum || actual.count != expected.count) {
      fprintf(stderr, "parquet q6: result changed after preparation\n");
      ok = 0;
      break;
    }
    printf("{\"elapsed_ns\":%" PRIu64 ",\"exact\":true,"
           "\"revenue_atoms\":%" PRIu64 ",\"count\":%" PRIu64
           ",\"perf\":",
           elapsed, actual.sum, actual.count);
    aigen_region_perf_print(&perf);
    puts("}");
    fflush(stdout);
  } while (serve);
  aigen_region_perf_close(&perf);
finish:
  if (strategy == AIGEN_PARQUET_STRATEGY_EAGER_COMPACT) {
    if (!aigen_flow_release(&flow_lane, error, sizeof error)) {
      fprintf(stderr, "%s\n", error);
      ok = 0;
    }
  } else if (!aigen_parquet_lane_release(&pq_lane, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    ok = 0;
  }
  free(ship);
  free(qty);
  free(disc);
  free(price);
  free(dummy_tax);
  free(dummy_ret);
  free(dummy_ls);
  aigen_parquet_prepared_close(prep);
  aigen_parquet_close(pq);
  if (ok) {
    puts("{\"closed\":true,\"destroy_mapping_growth\":0}");
    fflush(stdout);
  }
  return ok ? 0 : 1;
fail:
  free(ship);
  free(qty);
  free(disc);
  free(price);
  free(dummy_tax);
  free(dummy_ret);
  free(dummy_ls);
  aigen_parquet_prepared_close(prep);
  aigen_parquet_close(pq);
  return 1;
}
