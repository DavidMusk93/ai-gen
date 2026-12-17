/* Linux task user-region counters. RESET does not reset cumulative time. */
#ifndef AIGEN_REGION_PERF_H
#define AIGEN_REGION_PERF_H
#include <errno.h>
#include <inttypes.h>
#include <linux/perf_event.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>
extern long syscall(long number, ...);
typedef struct {
  int leader, member, error, valid;
  uint64_t cycles, instructions, enabled, running, before_enabled,
      before_running;
} aigen_region_perf;
static void aigen_region_perf_open(aigen_region_perf *p) {
  memset(p, 0, sizeof *p);
  p->leader = p->member = -1;
  struct perf_event_attr a = {0};
  a.size = sizeof a;
  a.type = PERF_TYPE_HARDWARE;
  a.config = PERF_COUNT_HW_CPU_CYCLES;
  a.disabled = 1;
  a.exclude_kernel = 1;
  a.exclude_hv = 1;
  a.read_format = PERF_FORMAT_GROUP | PERF_FORMAT_TOTAL_TIME_ENABLED |
                  PERF_FORMAT_TOTAL_TIME_RUNNING;
  p->leader = (int)syscall(SYS_perf_event_open, &a, 0, -1, -1, 0);
  if (p->leader < 0) {
    p->error = errno;
    return;
  }
  a.config = PERF_COUNT_HW_INSTRUCTIONS;
  a.disabled = 0;
  p->member = (int)syscall(SYS_perf_event_open, &a, 0, -1, p->leader, 0);
  if (p->member < 0) {
    p->error = errno;
    close(p->leader);
    p->leader = -1;
  }
}
static void aigen_region_perf_begin(aigen_region_perf *p) {
  p->valid = 0;
  if (p->leader < 0)
    return;
  uint64_t baseline[5];
  if (read(p->leader, baseline, sizeof baseline) != sizeof baseline ||
      baseline[0] != 2) {
    p->error = errno ? errno : EIO;
    return;
  }
  p->before_enabled = baseline[1];
  p->before_running = baseline[2];
  if (ioctl(p->leader, PERF_EVENT_IOC_RESET, PERF_IOC_FLAG_GROUP) ||
      ioctl(p->leader, PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP))
    p->error = errno;
}
static void aigen_region_perf_end(aigen_region_perf *p) {
  if (p->leader < 0)
    return;
  uint64_t values[5];
  if (ioctl(p->leader, PERF_EVENT_IOC_DISABLE, PERF_IOC_FLAG_GROUP) ||
      read(p->leader, values, sizeof values) != sizeof values ||
      values[0] != 2) {
    p->error = errno ? errno : EIO;
    return;
  }
  p->enabled = values[1] - p->before_enabled;
  p->running = values[2] - p->before_running;
  p->cycles = values[3];
  p->instructions = values[4];
  p->valid = !p->error && p->running > 0 && p->running == p->enabled;
}
static void aigen_region_perf_print(const aigen_region_perf *p) {
  printf("{\"status\":\"%s\",\"errno\":%d,\"cycles\":%" PRIu64
         ",\"instructions\":%" PRIu64 ",\"time_enabled\":%" PRIu64
         ",\"time_running\":%" PRIu64 "}",
         p->valid ? "ok" : "unavailable_or_multiplexed", p->error, p->cycles,
         p->instructions, p->enabled, p->running);
}
static void aigen_region_perf_close(aigen_region_perf *p) {
  if (p->member >= 0)
    close(p->member);
  if (p->leader >= 0)
    close(p->leader);
}
#endif
