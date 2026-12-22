/* Auto-bench measurement helpers: workload data collection and hardware
 * performance counters. Benchmarks record facts here; auto_plan.py owns every
 * model and decision derived from those facts. */
#ifndef AIGEN_AUTOBENCH_METRICS_H
#define AIGEN_AUTOBENCH_METRICS_H

#include <errno.h>
#include <inttypes.h>
#include <linux/perf_event.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

extern long syscall(long number, ...);

#define AIGEN_AUTOBENCH_HW_EVENTS 4

typedef struct {
  int leader;
  int members[AIGEN_AUTOBENCH_HW_EVENTS - 1];
  int event_count;
  int error;
  int valid;
  uint64_t cycles;
  uint64_t instructions;
  uint64_t branch_misses;
  uint64_t cache_misses;
  uint64_t time_enabled;
  uint64_t time_running;
  uint64_t before_enabled;
  uint64_t before_running;
} aigen_autobench_hw;

static inline void aigen_autobench_hw_open(aigen_autobench_hw *hw) {
  static const uint64_t configs[AIGEN_AUTOBENCH_HW_EVENTS] = {
      PERF_COUNT_HW_CPU_CYCLES, PERF_COUNT_HW_INSTRUCTIONS,
      PERF_COUNT_HW_BRANCH_MISSES, PERF_COUNT_HW_CACHE_MISSES};
  memset(hw, 0, sizeof *hw);
  hw->leader = -1;
  for (int index = 0; index < AIGEN_AUTOBENCH_HW_EVENTS - 1; ++index)
    hw->members[index] = -1;
  for (int count = AIGEN_AUTOBENCH_HW_EVENTS; count >= 2; count -= 2) {
    struct perf_event_attr attr = {0};
    attr.size = sizeof attr;
    attr.type = PERF_TYPE_HARDWARE;
    attr.config = configs[0];
    attr.disabled = 1;
    attr.exclude_kernel = 1;
    attr.exclude_hv = 1;
    attr.read_format = PERF_FORMAT_GROUP | PERF_FORMAT_TOTAL_TIME_ENABLED |
                       PERF_FORMAT_TOTAL_TIME_RUNNING;
    int leader = (int)syscall(SYS_perf_event_open, &attr, 0, -1, -1, 0);
    if (leader < 0) {
      hw->error = errno;
      continue;
    }
    int opened = 0;
    attr.disabled = 0;
    for (int index = 1; index < count; ++index) {
      attr.config = configs[index];
      int member =
          (int)syscall(SYS_perf_event_open, &attr, 0, -1, leader, 0);
      if (member < 0) {
        hw->error = errno;
        break;
      }
      hw->members[index - 1] = member;
      opened += 1;
    }
    if (opened == count - 1) {
      hw->leader = leader;
      hw->event_count = count;
      hw->error = 0;
      return;
    }
    for (int index = 0; index < AIGEN_AUTOBENCH_HW_EVENTS - 1; ++index) {
      if (hw->members[index] >= 0)
        close(hw->members[index]);
      hw->members[index] = -1;
    }
    close(leader);
  }
}

static inline void aigen_autobench_hw_begin(aigen_autobench_hw *hw) {
  uint64_t baseline[3 + AIGEN_AUTOBENCH_HW_EVENTS];
  hw->valid = 0;
  if (hw->leader < 0)
    return;
  const size_t bytes = sizeof(uint64_t) * (size_t)(3 + hw->event_count);
  if (read(hw->leader, baseline, bytes) != (ssize_t)bytes ||
      baseline[0] != (uint64_t)hw->event_count) {
    hw->error = errno ? errno : EIO;
    return;
  }
  hw->before_enabled = baseline[1];
  hw->before_running = baseline[2];
  if (ioctl(hw->leader, PERF_EVENT_IOC_RESET, PERF_IOC_FLAG_GROUP) ||
      ioctl(hw->leader, PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP))
    hw->error = errno;
}

static inline void aigen_autobench_hw_end(aigen_autobench_hw *hw) {
  uint64_t values[3 + AIGEN_AUTOBENCH_HW_EVENTS];
  if (hw->leader < 0)
    return;
  const size_t bytes = sizeof(uint64_t) * (size_t)(3 + hw->event_count);
  if (ioctl(hw->leader, PERF_EVENT_IOC_DISABLE, PERF_IOC_FLAG_GROUP) ||
      read(hw->leader, values, bytes) != (ssize_t)bytes ||
      values[0] != (uint64_t)hw->event_count) {
    hw->error = errno ? errno : EIO;
    return;
  }
  hw->time_enabled = values[1] - hw->before_enabled;
  hw->time_running = values[2] - hw->before_running;
  hw->cycles = values[3];
  hw->instructions = values[4];
  if (hw->event_count >= 3)
    hw->branch_misses = values[5];
  if (hw->event_count >= 4)
    hw->cache_misses = values[6];
  hw->valid = !hw->error && hw->time_running > 0 &&
              hw->time_running == hw->time_enabled;
}

static inline void aigen_autobench_hw_print_json(FILE *out,
                                          const aigen_autobench_hw *hw) {
  fprintf(out,
          "{\"status\":\"%s\",\"errno\":%d,\"events\":%d,"
          "\"cycles\":%" PRIu64 ",\"instructions\":%" PRIu64
          ",\"branch_misses\":%" PRIu64 ",\"cache_misses\":%" PRIu64
          ",\"time_enabled\":%" PRIu64 ",\"time_running\":%" PRIu64 "}",
          hw->valid ? "ok" : "unavailable_or_multiplexed", hw->error,
          hw->event_count, hw->cycles, hw->instructions, hw->branch_misses,
          hw->cache_misses, hw->time_enabled, hw->time_running);
}

static inline void aigen_autobench_hw_close(aigen_autobench_hw *hw) {
  for (int index = 0; index < AIGEN_AUTOBENCH_HW_EVENTS - 1; ++index)
    if (hw->members[index] >= 0)
      close(hw->members[index]);
  if (hw->leader >= 0)
    close(hw->leader);
}

/* Workload data collected by the measurement harness before auto-plan models
 * the cost. Fields stay raw facts; ratios and predictions belong to auto-plan. */
typedef struct {
  uint64_t build_rows;
  uint64_t probe_rows;
  uint64_t groups;
  uint64_t joined_rows;
  uint64_t build_attempts;
  uint64_t probe_attempts;
  uint64_t capacity;
  int build_predicates;
  int probe_predicates;
  int sorted_merge;
  int build_mask;
  int skip_mask;
  int match_mask;
  int probe_skip_block;
  int probe_skip_binary;
  int match_prefetch;
  int carried_columns;
  int aggregates;
} aigen_autobench_workload;

static inline void aigen_autobench_workload_print_json(
    FILE *out, const aigen_autobench_workload *workload) {
  fprintf(out,
          "{\"build_rows\":%" PRIu64 ",\"probe_rows\":%" PRIu64
          ",\"groups\":%" PRIu64 ",\"joined_rows\":%" PRIu64
          ",\"build_attempts\":%" PRIu64 ",\"probe_attempts\":%" PRIu64
          ",\"capacity\":%" PRIu64 ",\"build_predicates\":%d,"
          "\"probe_predicates\":%d,\"sorted_merge\":%d,\"build_mask\":%d,"
          "\"skip_mask\":%d,\"match_mask\":%d,\"probe_skip_block\":%d,"
          "\"probe_skip_binary\":%d,\"match_prefetch\":%d,"
          "\"carried_columns\":%d,\"aggregates\":%d}",
          workload->build_rows, workload->probe_rows, workload->groups,
          workload->joined_rows, workload->build_attempts,
          workload->probe_attempts, workload->capacity,
          workload->build_predicates, workload->probe_predicates,
          workload->sorted_merge, workload->build_mask, workload->skip_mask,
          workload->match_mask, workload->probe_skip_block,
          workload->probe_skip_binary, workload->match_prefetch,
          workload->carried_columns, workload->aggregates);
}

#endif
