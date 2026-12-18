#include "aigen_flow_alloc.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x)                                                               \
  do {                                                                         \
    if (!(x)) {                                                                \
      fprintf(stderr, "flow alloc failed line %d: %s\n", __LINE__, #x);        \
      exit(1);                                                                 \
    }                                                                          \
  } while (0)

static void split_merge_and_reuse(void) {
  char error[128];
  aigen_flow_buddy *buddy = NULL;
  CHECK(aigen_flow_buddy_create(AIGEN_FLOW_BUDDY_BASE_ARENA, &buddy, error,
                                sizeof error));
  aigen_flow_buddy_stats initial = aigen_flow_buddy_stats_read(buddy);
  CHECK(initial.reserved_bytes == AIGEN_FLOW_BUDDY_BASE_ARENA);
  CHECK(initial.reserved_system_bytes > initial.reserved_bytes);
  aigen_flow_buddy_block a = {0}, b = {0}, c = {0}, extra = {0};
  CHECK(aigen_flow_buddy_acquire(buddy, 16 * 1024, &a, error, sizeof error));
  CHECK(aigen_flow_buddy_acquire(buddy, 16 * 1024, &b, error, sizeof error));
  unsigned char *pa = aigen_flow_buddy_data(buddy, &a);
  unsigned char *pb = aigen_flow_buddy_data(buddy, &b);
  CHECK(pa && pb && pa != pb);
  CHECK(((uintptr_t)pa % 64) == 0 && ((uintptr_t)pb % 64) == 0);
  memset(pa, 0xa1, 16 * 1024);
  memset(pb, 0xb2, 16 * 1024);
  CHECK(aigen_flow_buddy_release(buddy, &a));
  CHECK(aigen_flow_buddy_release(buddy, &b));
  CHECK(!aigen_flow_buddy_release(buddy, &a));
  CHECK(aigen_flow_buddy_stats_read(buddy).live_blocks == 0);
  CHECK(aigen_flow_buddy_acquire(buddy, 32 * 1024, &c, error, sizeof error));
  CHECK(aigen_flow_buddy_data(buddy, &c) == pa);
  CHECK(aigen_flow_buddy_stats_read(buddy).merges > 0);
  CHECK(aigen_flow_buddy_stats_read(buddy).splits > 0);
  CHECK(aigen_flow_buddy_release(buddy, &c));
  CHECK(
      aigen_flow_buddy_acquire(buddy, 64 * 1024, &extra, error, sizeof error));
  CHECK(aigen_flow_buddy_release(buddy, &extra));
  CHECK(aigen_flow_buddy_stats_read(buddy).reused_allocations > 0);
  CHECK(aigen_flow_buddy_destroy(buddy, error, sizeof error));
}

static void fragmentation_and_live_data(void) {
  char error[128];
  aigen_flow_buddy *buddy = NULL;
  CHECK(aigen_flow_buddy_create(AIGEN_FLOW_BUDDY_BASE_ARENA, &buddy, error,
                                sizeof error));
  aigen_flow_buddy_block blocks[4] = {{0}};
  for (unsigned i = 0; i < 4; ++i) {
    CHECK(aigen_flow_buddy_acquire(buddy, 16 * 1024, &blocks[i], error,
                                   sizeof error));
    memset(aigen_flow_buddy_data(buddy, &blocks[i]), (int)(i + 1), 16 * 1024);
  }
  unsigned char *first_data = aigen_flow_buddy_data(buddy, &blocks[0]);
  CHECK(aigen_flow_buddy_release(buddy, &blocks[0]));
  CHECK(aigen_flow_buddy_release(buddy, &blocks[2]));
  aigen_flow_buddy_block too_large = {0};
  CHECK(!aigen_flow_buddy_acquire(buddy, 32 * 1024, &too_large, error,
                                  sizeof error));
  CHECK(aigen_flow_buddy_release(buddy, &blocks[1]));
  aigen_flow_buddy_block merged = {0};
  CHECK(
      aigen_flow_buddy_acquire(buddy, 32 * 1024, &merged, error, sizeof error));
  CHECK(aigen_flow_buddy_data(buddy, &merged) == first_data);
  unsigned char *p = aigen_flow_buddy_data(buddy, &blocks[3]);
  CHECK(p);
  for (unsigned i = 0; i < 16 * 1024; ++i)
    CHECK(p[i] == 4);
  CHECK(aigen_flow_buddy_release(buddy, &merged));
  CHECK(aigen_flow_buddy_release(buddy, &blocks[3]));
  CHECK(aigen_flow_buddy_destroy(buddy, error, sizeof error));
}

static void stale_lease_and_destroy_guard(void) {
  char error[128];
  aigen_flow_buddy *buddy = NULL;
  CHECK(aigen_flow_buddy_create(AIGEN_FLOW_BUDDY_BASE_ARENA, &buddy, error,
                                sizeof error));
  aigen_flow_buddy_block first = {0}, second = {0};
  CHECK(aigen_flow_buddy_acquire(buddy, 64, &first, error, sizeof error));
  aigen_flow_buddy_block stale = first;
  CHECK(aigen_flow_buddy_release(buddy, &first));
  CHECK(aigen_flow_buddy_acquire(buddy, 64, &second, error, sizeof error));
  CHECK(aigen_flow_buddy_data(buddy, &second));
  CHECK(aigen_flow_buddy_data(buddy, &stale) == NULL);
  CHECK(aigen_flow_buddy_release(buddy, &stale) == 0);
  CHECK(aigen_flow_buddy_stats_read(buddy).live_blocks == 1);
  CHECK(!aigen_flow_buddy_destroy(buddy, error, sizeof error));
  CHECK(strstr(error, "live leases") != NULL);
  CHECK(aigen_flow_buddy_release(buddy, &second));
  CHECK(aigen_flow_buddy_destroy(buddy, error, sizeof error));
}

static uint32_t next_rand(uint32_t *state) {
  uint32_t x = *state;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  *state = x;
  return x;
}

static void randomized_lifetimes(void) {
  char error[128];
  aigen_flow_buddy *buddy = NULL;
  CHECK(aigen_flow_buddy_create(256 * 1024, &buddy, error, sizeof error));
  aigen_flow_buddy_block leases[32] = {{0}};
  unsigned char tags[32] = {0};
  uint32_t state = 0x12345678u;
  unsigned live = 0;
  for (unsigned step = 0; step < 4000; ++step) {
    if (live < 32 && (live == 0 || (next_rand(&state) & 1))) {
      unsigned slot = next_rand(&state) % 32;
      if (tags[slot])
        continue;
      size_t bytes = 64 + (next_rand(&state) % 8192);
      if (aigen_flow_buddy_acquire(buddy, bytes, &leases[slot], error,
                                   sizeof error)) {
        tags[slot] = 1;
        ++live;
        unsigned char *p = aigen_flow_buddy_data(buddy, &leases[slot]);
        CHECK(p && ((uintptr_t)p % 64) == 0);
        memset(p, (int)(slot + 1), leases[slot].capacity);
      }
    } else {
      unsigned slot = next_rand(&state) % 32;
      if (!tags[slot])
        continue;
      unsigned char *p = aigen_flow_buddy_data(buddy, &leases[slot]);
      CHECK(p);
      for (size_t i = 0; i < leases[slot].capacity; ++i)
        CHECK(p[i] == (unsigned char)(slot + 1));
      CHECK(aigen_flow_buddy_release(buddy, &leases[slot]));
      tags[slot] = 0;
      --live;
    }
  }
  for (unsigned slot = 0; slot < 32; ++slot)
    if (tags[slot])
      CHECK(aigen_flow_buddy_release(buddy, &leases[slot]));
  CHECK(aigen_flow_buddy_stats_read(buddy).live_blocks == 0);
  aigen_flow_buddy_block whole = {0};
  CHECK(
      aigen_flow_buddy_acquire(buddy, 256 * 1024, &whole, error, sizeof error));
  CHECK(aigen_flow_buddy_release(buddy, &whole));
  CHECK(aigen_flow_buddy_destroy(buddy, error, sizeof error));
}

static void bounds(void) {
  char error[128];
  aigen_flow_buddy *buddy = NULL;
  CHECK(!aigen_flow_buddy_create(0, &buddy, error, sizeof error));
  CHECK(!aigen_flow_buddy_create(SIZE_MAX, &buddy, error, sizeof error));
  CHECK(aigen_flow_buddy_create(100000, &buddy, error, sizeof error));
  CHECK(aigen_flow_buddy_stats_read(buddy).reserved_bytes == 128 * 1024);
  aigen_flow_buddy_block block = {0};
  CHECK(!aigen_flow_buddy_acquire(buddy, 0, &block, error, sizeof error));
  CHECK(!aigen_flow_buddy_acquire(buddy, 256 * 1024, &block, error,
                                  sizeof error));
  CHECK(
      aigen_flow_buddy_acquire(buddy, 128 * 1024, &block, error, sizeof error));
  CHECK(aigen_flow_buddy_release(buddy, &block));
  CHECK(aigen_flow_buddy_destroy(buddy, error, sizeof error));
  CHECK(aigen_flow_buddy_destroy(NULL, error, sizeof error));
}

int main(void) {
  split_merge_and_reuse();
  fragmentation_and_live_data();
  stale_lease_and_destroy_guard();
  randomized_lifetimes();
  bounds();
  puts("flow alloc: buddy split/merge, fragmentation, stale lease, alignment "
       "and bounded lifetimes");
  return 0;
}
