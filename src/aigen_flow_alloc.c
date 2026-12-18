#include "aigen_flow_alloc.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FLOW_BUDDY_NONE UINT32_MAX
#define FLOW_BUDDY_ALLOCATED 128u
#define FLOW_BUDDY_INTERIOR 255u

typedef struct {
  uint32_t next;
  uint32_t previous;
} FlowBuddyLink;

struct aigen_flow_buddy {
  unsigned char *bytes;
  uint64_t *generations;
  unsigned char *tags;
  size_t capacity;
  size_t backing_bytes;
  size_t live_blocks;
  unsigned order;
  uint32_t free_mask;
  uint32_t heads[AIGEN_FLOW_BUDDY_MAX_ORDER + 1];
  uint64_t generation;
  aigen_flow_buddy_stats stats;
};

static unsigned block_order(size_t bytes) {
  unsigned order = 0;
  size_t capacity = AIGEN_FLOW_BUDDY_MIN_BLOCK;
  while (capacity < bytes) {
    capacity <<= 1;
    ++order;
  }
  return order;
}

static int round_capacity(size_t bytes, size_t *capacity, unsigned *order) {
  if (!bytes || bytes > ((size_t)AIGEN_FLOW_BUDDY_MIN_BLOCK
                         << AIGEN_FLOW_BUDDY_MAX_ORDER))
    return 0;
  size_t value = AIGEN_FLOW_BUDDY_BASE_ARENA;
  while (value < bytes) {
    if (value >
        ((size_t)AIGEN_FLOW_BUDDY_MIN_BLOCK << AIGEN_FLOW_BUDDY_MAX_ORDER) / 2)
      return 0;
    value <<= 1;
  }
  *capacity = value;
  *order = block_order(value);
  return *order <= AIGEN_FLOW_BUDDY_MAX_ORDER;
}

static FlowBuddyLink read_link(const aigen_flow_buddy *buddy, uint32_t leaf) {
  FlowBuddyLink link;
  memcpy(&link, buddy->bytes + (size_t)leaf * AIGEN_FLOW_BUDDY_MIN_BLOCK,
         sizeof link);
  return link;
}

static void write_link(aigen_flow_buddy *buddy, uint32_t leaf,
                       FlowBuddyLink link) {
  memcpy(buddy->bytes + (size_t)leaf * AIGEN_FLOW_BUDDY_MIN_BLOCK, &link,
         sizeof link);
}

static void push_free(aigen_flow_buddy *buddy, uint32_t leaf, unsigned order) {
  const uint32_t next = buddy->heads[order];
  write_link(buddy, leaf, (FlowBuddyLink){next, FLOW_BUDDY_NONE});
  if (next != FLOW_BUDDY_NONE) {
    FlowBuddyLink link = read_link(buddy, next);
    link.previous = leaf;
    write_link(buddy, next, link);
  }
  buddy->heads[order] = leaf;
  buddy->tags[leaf] = (unsigned char)order;
  buddy->free_mask |= UINT32_C(1) << order;
}

static void remove_free(aigen_flow_buddy *buddy, uint32_t leaf,
                        unsigned order) {
  const FlowBuddyLink link = read_link(buddy, leaf);
  if (link.previous == FLOW_BUDDY_NONE) {
    buddy->heads[order] = link.next;
  } else {
    FlowBuddyLink previous = read_link(buddy, link.previous);
    previous.next = link.next;
    write_link(buddy, link.previous, previous);
  }
  if (link.next != FLOW_BUDDY_NONE) {
    FlowBuddyLink next = read_link(buddy, link.next);
    next.previous = link.previous;
    write_link(buddy, link.next, next);
  }
  if (buddy->heads[order] == FLOW_BUDDY_NONE)
    buddy->free_mask &= ~(UINT32_C(1) << order);
  buddy->tags[leaf] = FLOW_BUDDY_INTERIOR;
}

static void initialize(aigen_flow_buddy *buddy) {
  const size_t leaves = buddy->capacity / AIGEN_FLOW_BUDDY_MIN_BLOCK;
  memset(buddy->generations, 0, leaves * sizeof(uint64_t));
  memset(buddy->tags, FLOW_BUDDY_INTERIOR, leaves);
  for (unsigned order = 0; order <= AIGEN_FLOW_BUDDY_MAX_ORDER; ++order)
    buddy->heads[order] = FLOW_BUDDY_NONE;
  push_free(buddy, 0, buddy->order);
}

int aigen_flow_buddy_create(size_t bytes, aigen_flow_buddy **out, char *error,
                            size_t cap) {
  if (!out)
    return 0;
  *out = NULL;
  size_t capacity = 0;
  unsigned order = 0;
  if (!round_capacity(bytes, &capacity, &order)) {
    snprintf(error, cap, "buddy create: size out of range");
    return 0;
  }
  const size_t leaves = capacity / AIGEN_FLOW_BUDDY_MIN_BLOCK;
  if (capacity > SIZE_MAX - leaves * (sizeof(uint64_t) + 1) - 63) {
    snprintf(error, cap, "buddy create: metadata overflow");
    return 0;
  }
  const size_t backing =
      (capacity + leaves * (sizeof(uint64_t) + 1) + 63) & ~(size_t)63;
  aigen_flow_buddy *buddy = calloc(1, sizeof *buddy);
  if (!buddy) {
    snprintf(error, cap, "buddy create: control allocation failed");
    return 0;
  }
  unsigned char *raw = aligned_alloc(64, backing);
  if (!raw) {
    free(buddy);
    snprintf(error, cap, "buddy create: arena allocation failed");
    return 0;
  }
  buddy->bytes = raw;
  buddy->generations = (uint64_t *)(raw + capacity);
  buddy->tags = raw + capacity + leaves * sizeof(uint64_t);
  buddy->capacity = capacity;
  buddy->backing_bytes = backing;
  buddy->order = order;
  buddy->stats.reserved_bytes = capacity;
  buddy->stats.reserved_system_bytes = backing + sizeof *buddy;
  buddy->stats.backing_allocations = 1;
  initialize(buddy);
  *out = buddy;
  return 1;
}

int aigen_flow_buddy_acquire(aigen_flow_buddy *buddy, size_t bytes,
                             aigen_flow_buddy_block *out, char *error,
                             size_t cap) {
  if (!out)
    return 0;
  *out = (aigen_flow_buddy_block){0};
  if (!buddy || !bytes ||
      bytes >
          ((size_t)AIGEN_FLOW_BUDDY_MIN_BLOCK << AIGEN_FLOW_BUDDY_MAX_ORDER)) {
    snprintf(error, cap, "buddy acquire: invalid request");
    return 0;
  }
  if (buddy->generation == UINT64_MAX) {
    snprintf(error, cap, "buddy acquire: generation exhausted");
    return 0;
  }
  const unsigned order = block_order(bytes);
  if (buddy->free_mask == 0 || order > buddy->order) {
    snprintf(error, cap, "buddy acquire: exhausted");
    return 0;
  }
  const uint32_t candidates = buddy->free_mask & (UINT32_MAX << order);
  if (!candidates) {
    snprintf(error, cap, "buddy acquire: exhausted");
    return 0;
  }
  unsigned found = (unsigned)__builtin_ctz(candidates);
  ++buddy->stats.reused_allocations;
  const uint32_t leaf = buddy->heads[found];
  remove_free(buddy, leaf, found);
  while (found > order) {
    --found;
    push_free(buddy, leaf + (UINT32_C(1) << found), found);
    ++buddy->stats.splits;
  }
  buddy->tags[leaf] = (unsigned char)(FLOW_BUDDY_ALLOCATED | order);
  buddy->generations[leaf] = ++buddy->generation;
  ++buddy->live_blocks;
  ++buddy->stats.live_blocks;
  buddy->stats.live_bytes += (size_t)AIGEN_FLOW_BUDDY_MIN_BLOCK << order;
  if (buddy->stats.live_bytes > buddy->stats.peak_live_bytes)
    buddy->stats.peak_live_bytes = buddy->stats.live_bytes;
  *out = (aigen_flow_buddy_block){buddy, buddy->generation,
                                  (size_t)AIGEN_FLOW_BUDDY_MIN_BLOCK << order,
                                  leaf};
  return 1;
}

static int lookup(const aigen_flow_buddy *buddy,
                  const aigen_flow_buddy_block *block) {
  if (!buddy || !block || block->owner != buddy || !block->generation ||
      block->leaf >= buddy->capacity / AIGEN_FLOW_BUDDY_MIN_BLOCK)
    return 0;
  const unsigned tag = buddy->tags[block->leaf];
  const unsigned order = tag & 127;
  if (!(tag & FLOW_BUDDY_ALLOCATED) || order > buddy->order ||
      buddy->generations[block->leaf] != block->generation ||
      block->capacity != ((size_t)AIGEN_FLOW_BUDDY_MIN_BLOCK << order))
    return 0;
  return 1;
}

void *aigen_flow_buddy_data(const aigen_flow_buddy *buddy,
                            const aigen_flow_buddy_block *block) {
  return lookup(buddy, block)
             ? buddy->bytes + (size_t)block->leaf * AIGEN_FLOW_BUDDY_MIN_BLOCK
             : NULL;
}

int aigen_flow_buddy_release(aigen_flow_buddy *buddy,
                             aigen_flow_buddy_block *block) {
  if (!lookup(buddy, block))
    return 0;
  const aigen_flow_buddy_block saved = *block;
  *block = (aigen_flow_buddy_block){0};
  uint32_t leaf = saved.leaf;
  unsigned order = buddy->tags[leaf] & 127;
  buddy->tags[leaf] = (unsigned char)order;
  --buddy->live_blocks;
  --buddy->stats.live_blocks;
  buddy->stats.live_bytes -= saved.capacity;
  while (order < buddy->order) {
    const uint32_t buddy_leaf = leaf ^ (UINT32_C(1) << order);
    if (buddy->tags[buddy_leaf] != order)
      break;
    remove_free(buddy, buddy_leaf, order);
    buddy->tags[leaf] = FLOW_BUDDY_INTERIOR;
    leaf &= ~(UINT32_C(1) << order);
    buddy->tags[leaf] = (unsigned char)++order;
    ++buddy->stats.merges;
  }
  push_free(buddy, leaf, order);
  return 1;
}

int aigen_flow_buddy_destroy(aigen_flow_buddy *buddy, char *error, size_t cap) {
  if (!buddy)
    return 1;
  if (buddy->live_blocks) {
    snprintf(error, cap, "buddy destroy: live leases remain");
    return 0;
  }
  free(buddy->bytes);
  free(buddy);
  return 1;
}

aigen_flow_buddy_stats
aigen_flow_buddy_stats_read(const aigen_flow_buddy *buddy) {
  return buddy ? buddy->stats : (aigen_flow_buddy_stats){0};
}
