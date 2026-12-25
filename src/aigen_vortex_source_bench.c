#define _POSIX_C_SOURCE 200809L
#include "aigen_flow.h"
#include "aigen_vortex_source.h"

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

int main(int argc, char **argv) {
  if (argc < 4 || argc > 5) {
    fprintf(stderr,
            "usage: aigen_vortex_source_bench input.flow out.aigv write|scan "
            "[rounds]\n");
    return 2;
  }
  const char *input = argv[1];
  const char *path = argv[2];
  const char *mode = argv[3];
  char error[512] = "";
  if (!strcmp(mode, "write")) {
    aigen_flow_data data;
    if (!aigen_flow_load(input, &data, error, sizeof error)) {
      fprintf(stderr, "%s\n", error);
      return 1;
    }
    aigen_vortex_write_stats stats;
    uint64_t started = now_ns();
    int ok = aigen_vortex_write_q6(
        path, data.rows, (const uint16_t *)data.column[0],
        (const uint8_t *)data.column[1], (const uint8_t *)data.column[2],
        (const uint32_t *)data.column[3], AIGEN_VORTEX_DEFAULT_BLOCK_ROWS,
        &stats, error, sizeof error);
    uint64_t elapsed = now_ns() - started;
    aigen_flow_close(&data);
    if (!ok) {
      fprintf(stderr, "%s\n", error);
      return 1;
    }
    printf("{\"operation\":\"write\",\"elapsed_ns\":%" PRIu64
           ",\"rows\":%" PRIu64 ",\"blocks\":%u,\"bytes\":%" PRIu64 "}\n",
           elapsed, stats.rows, stats.blocks, stats.bytes);
    return 0;
  }
  if (!strcmp(mode, "scan")) {
    int rounds = argc == 5 ? atoi(argv[4]) : 1;
    if (rounds < 1)
      rounds = 1;
    uint64_t open_total = 0;
    uint64_t scan_total = 0;
    uint64_t scan_best = UINT64_MAX;
    aigen_vortex_result result;
    memset(&result, 0, sizeof result);
    aigen_vortex_q6_plan plan = aigen_vortex_q6_plan_default();
    for (int round = 0; round < rounds; ++round) {
      aigen_vortex_reader *reader = NULL;
      uint64_t started = now_ns();
      if (!aigen_vortex_open(path, &reader, error, sizeof error)) {
        fprintf(stderr, "%s\n", error);
        return 1;
      }
      uint64_t opened = now_ns();
      open_total += opened - started;
      aigen_vortex_result current;
      if (!aigen_vortex_scan_q6(reader, &plan, &current, error,
                                sizeof error)) {
        aigen_vortex_close(reader);
        fprintf(stderr, "%s\n", error);
        return 1;
      }
      uint64_t finished = now_ns();
      uint64_t scan_elapsed = finished - opened;
      scan_total += scan_elapsed;
      if (scan_elapsed < scan_best)
        scan_best = scan_elapsed;
      result = current;
      aigen_vortex_close(reader);
    }
    printf("{\"operation\":\"scan\",\"open_ns\":%" PRIu64
           ",\"scan_ns\":%" PRIu64 ",\"scan_best_ns\":%" PRIu64
           ",\"rounds\":%d,\"sum\":%" PRIu64 ",\"count\":%" PRIu64
           ",\"blocks_total\":%" PRIu64 ",\"blocks_pruned\":%" PRIu64
           ",\"rows_scanned\":%" PRIu64 ",\"rows_selected\":%" PRIu64 "}\n",
           open_total / (uint64_t)rounds, scan_total / (uint64_t)rounds,
           scan_best, rounds, result.sum, result.count, result.blocks_total,
           result.blocks_pruned, result.rows_scanned, result.rows_selected);
    return 0;
  }
  fprintf(stderr, "unknown mode %s\n", mode);
  return 2;
}
