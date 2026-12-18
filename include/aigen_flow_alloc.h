#ifndef AIGEN_FLOW_ALLOC_H
#define AIGEN_FLOW_ALLOC_H
#include <stddef.h>
#include <stdint.h>

/* A single-arena, power-of-two buddy allocator adapted from jparser's
 * generation-tagged pool: free-list links live in released blocks, metadata is
 * one tag and one generation per 64-byte leaf, and releases are validated
 * against the live lease identity before coalescing. */

#define AIGEN_FLOW_BUDDY_MIN_BLOCK 64u
#define AIGEN_FLOW_BUDDY_BASE_ARENA (64u * 1024u)
#define AIGEN_FLOW_BUDDY_MAX_ORDER 24u

typedef struct aigen_flow_buddy aigen_flow_buddy;

typedef struct {
  aigen_flow_buddy *owner;
  uint64_t generation;
  size_t capacity;
  uint32_t leaf;
} aigen_flow_buddy_block;

typedef struct {
  size_t reserved_bytes;
  size_t reserved_system_bytes;
  size_t live_bytes;
  size_t live_blocks;
  size_t peak_live_bytes;
  uint64_t backing_allocations;
  uint64_t backing_releases;
  uint64_t reused_allocations;
  uint64_t splits;
  uint64_t merges;
} aigen_flow_buddy_stats;

int aigen_flow_buddy_create(size_t bytes, aigen_flow_buddy **out, char *error,
                            size_t cap);
int aigen_flow_buddy_acquire(aigen_flow_buddy *buddy, size_t bytes,
                             aigen_flow_buddy_block *out, char *error,
                             size_t cap);
void *aigen_flow_buddy_data(const aigen_flow_buddy *buddy,
                            const aigen_flow_buddy_block *block);
int aigen_flow_buddy_release(aigen_flow_buddy *buddy,
                             aigen_flow_buddy_block *block);
int aigen_flow_buddy_destroy(aigen_flow_buddy *buddy, char *error, size_t cap);
aigen_flow_buddy_stats aigen_flow_buddy_stats_read(const aigen_flow_buddy *);
#endif
