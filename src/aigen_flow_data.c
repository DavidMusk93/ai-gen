#define _GNU_SOURCE
#include "aigen_flow.h"
#include "aigen_flow_alloc.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

const unsigned aigen_flow_width[AIGEN_FLOW_COLUMNS] = {2, 1, 1, 4, 1, 1, 1};
const uint64_t aigen_flow_domain_max[AIGEN_FLOW_COLUMNS] = {
    65535, 255, 100, UINT32_MAX, 100, 2, 1};

static const char *const allocator_names[] = {
    "auto",       "fread64",      "mmap_ro", "staging64",
    "fread_huge", "staging_huge", "buddy"};
_Static_assert(sizeof allocator_names / sizeof *allocator_names ==
                   FLOW_ALLOC_BUDDY + 1,
               "allocator name table must match enum");

const char *aigen_flow_allocator_name(aigen_flow_allocator allocator) {
  if ((unsigned)allocator > FLOW_ALLOC_BUDDY)
    return "unknown";
  return allocator_names[allocator];
}

int aigen_flow_allocator_parse(const char *name, aigen_flow_allocator *out) {
  if (!name || !out)
    return 0;
  for (unsigned i = 0; i <= FLOW_ALLOC_BUDDY; ++i) {
    if (!strcmp(name, allocator_names[i])) {
      *out = (aigen_flow_allocator)i;
      return 1;
    }
  }
  return 0;
}

uint64_t aigen_flow_value(const aigen_flow_data *d, unsigned c, uint64_t row) {
  if (aigen_flow_width[c] == 1)
    return ((const uint8_t *)d->column[c])[row];
  if (aigen_flow_width[c] == 2)
    return ((const uint16_t *)d->column[c])[row];
  return ((const uint32_t *)d->column[c])[row];
}

int aigen_flow_measure(aigen_flow_data *d, char *error, size_t cap) {
  for (unsigned c = 0; c < AIGEN_FLOW_COLUMNS; ++c) {
    if (d->rows && !d->column[c]) {
      snprintf(error, cap, "flow column %u: missing storage", c);
      return 0;
    }
    uint64_t lo = d->rows ? UINT64_MAX : 0, hi = 0;
    for (uint64_t r = 0; r < d->rows; ++r) {
      uint64_t v = aigen_flow_value(d, c, r);
      if (v > aigen_flow_domain_max[c]) {
        snprintf(error, cap, "flow column %u: value outside domain", c);
        return 0;
      }
      if (v < lo)
        lo = v;
      if (v > hi)
        hi = v;
    }
    d->range[c] = (aigen_flow_range){lo, hi};
  }
  return 1;
}

static uint64_t little(const unsigned char *p, unsigned n) {
  uint64_t value = 0;
  for (unsigned i = 0; i < n; ++i)
    value |= (uint64_t)p[i] << (i * 8);
  return value;
}

typedef struct {
  aigen_flow_buddy *buddy;
  aigen_flow_buddy_block block;
  void *data;
} FlowBuddyOwner;

void aigen_flow_close(aigen_flow_data *d) {
  if (d->allocator == FLOW_ALLOC_MMAP_READONLY) {
    if (d->allocation)
      munmap(d->allocation, d->allocation_bytes);
  } else if (d->allocator == FLOW_ALLOC_BUDDY) {
    FlowBuddyOwner *owner = d->allocation_owner;
    if (owner) {
      char ignored[128];
      (void)aigen_flow_buddy_release(owner->buddy, &owner->block);
      (void)aigen_flow_buddy_destroy(owner->buddy, ignored, sizeof ignored);
      free(owner);
    }
  } else {
    free(d->allocation);
  }
  memset(d, 0, sizeof *d);
}

static int parse_header(const unsigned char *h, uint64_t *rows,
                        uint64_t offsets[7], uint64_t *end_out) {
  if (memcmp(h, "AIGFLOW1", 8) || little(h + 8, 4) != 1 ||
      little(h + 12, 4) != 7)
    return 0;
  for (unsigned i = 80; i < 128; ++i)
    if (h[i])
      return 0;
  *rows = little(h + 16, 8);
  uint64_t end = 128;
  for (unsigned c = 0; c < 7; ++c) {
    if (end > SIZE_MAX - 63)
      return 0;
    end = (end + 63) & ~(uint64_t)63;
    offsets[c] = little(h + 24 + c * 8, 8);
    if (offsets[c] != end || *rows > (SIZE_MAX - end) / aigen_flow_width[c])
      return 0;
    end += *rows * aigen_flow_width[c];
  }
  *end_out = end;
  return 1;
}

static size_t alignment_for(int hugepage) {
#ifdef __FILC__
  (void)hugepage;
  return 64;
#else
  return hugepage ? 2 * 1024 * 1024 : 64;
#endif
}

static int allocate_owned(aigen_flow_data *d, size_t size, size_t alignment,
                          int hugepage, char *error, size_t cap) {
  void *raw = NULL;
  if (posix_memalign(&raw, alignment, size)) {
    snprintf(error, cap, "flow load: allocation failed");
    return 0;
  }
#ifdef MADV_HUGEPAGE
  if (hugepage)
    (void)madvise(raw, size, MADV_HUGEPAGE);
#else
  (void)hugepage;
#endif
  d->allocation = raw;
  d->allocation_owner = raw;
  d->allocation_bytes = size;
  return 1;
}

static int finish_data(aigen_flow_data *d, uint64_t rows,
                       const uint64_t offsets[7], char *error, size_t cap) {
  d->rows = rows;
  for (unsigned c = 0; c < 7; ++c)
    d->column[c] = (const unsigned char *)d->allocation + offsets[c];
  if (aigen_flow_measure(d, error, cap))
    return 1;
  aigen_flow_close(d);
  return 0;
}

static int load_via_buddy(const char *path, aigen_flow_data *d, size_t size,
                          uint64_t rows, const uint64_t offsets[7], char *error,
                          size_t cap) {
  aigen_flow_buddy *buddy = NULL;
  if (!aigen_flow_buddy_create(size, &buddy, error, cap))
    return 0;
  FlowBuddyOwner *owner = calloc(1, sizeof *owner);
  if (!owner) {
    char ignored[128];
    (void)aigen_flow_buddy_destroy(buddy, ignored, sizeof ignored);
    snprintf(error, cap, "flow load: allocation failed");
    return 0;
  }
  owner->buddy = buddy;
  if (!aigen_flow_buddy_acquire(buddy, size, &owner->block, error, cap)) {
    char ignored[128];
    (void)aigen_flow_buddy_destroy(buddy, ignored, sizeof ignored);
    free(owner);
    return 0;
  }
  owner->data = aigen_flow_buddy_data(buddy, &owner->block);
  if (!owner->data) {
    char ignored[128];
    (void)aigen_flow_buddy_release(buddy, &owner->block);
    (void)aigen_flow_buddy_destroy(buddy, ignored, sizeof ignored);
    free(owner);
    snprintf(error, cap, "flow load: buddy data unavailable");
    return 0;
  }
  d->allocation = owner->data;
  d->allocation_owner = owner;
  d->allocation_bytes = owner->block.capacity;
  d->allocator = FLOW_ALLOC_BUDDY;
  FILE *f = fopen(path, "rb");
  if (!f) {
    snprintf(error, cap, "flow load: cannot open input");
    aigen_flow_close(d);
    return 0;
  }
  if (fread(d->allocation, 1, size, f) != size) {
    snprintf(error, cap,
             "flow load: invalid header, canonical offsets or exact file size");
    fclose(f);
    aigen_flow_close(d);
    return 0;
  }
  fclose(f);
  return finish_data(d, rows, offsets, error, cap);
}

static int load_fread(const char *path, aigen_flow_data *d,
                      aigen_flow_allocator mode, char *error, size_t cap) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    snprintf(error, cap, "flow load: cannot open input");
    return 0;
  }
  unsigned char h[128];
  if (fread(h, 1, sizeof h, f) != sizeof h)
    goto invalid;
  uint64_t rows = 0, offsets[7], end = 0;
  if (!parse_header(h, &rows, offsets, &end))
    goto invalid;
  if (fseek(f, 0, SEEK_END) || ftell(f) < 0 || (uint64_t)ftell(f) != end ||
      fseek(f, 0, SEEK_SET))
    goto invalid;
  size_t size = (size_t)end;
  if (mode == FLOW_ALLOC_BUDDY) {
    fclose(f);
    return load_via_buddy(path, d, size, rows, offsets, error, cap);
  }
  int hugepage = mode == FLOW_ALLOC_FREAD_HUGEPAGE;
  if (!allocate_owned(d, size, alignment_for(hugepage), hugepage, error, cap)) {
    fclose(f);
    return 0;
  }
  d->allocator = mode;
  if (fread(d->allocation, 1, size, f) != size) {
    snprintf(error, cap,
             "flow load: invalid header, canonical offsets or exact file size");
    fclose(f);
    aigen_flow_close(d);
    return 0;
  }
  fclose(f);
  return finish_data(d, rows, offsets, error, cap);
invalid:
  snprintf(error, cap,
           "flow load: invalid header, canonical offsets or exact file size");
  fclose(f);
  aigen_flow_close(d);
  return 0;
}

static int load_mmap(const char *path, aigen_flow_data *d,
                     aigen_flow_allocator mode, char *error, size_t cap) {
  int fd = open(path, O_RDONLY);
  struct stat st;
  if (fd < 0) {
    snprintf(error, cap, "flow load: cannot open input");
    return 0;
  }
  if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 128 ||
      (uint64_t)st.st_size > SIZE_MAX) {
    close(fd);
    snprintf(error, cap,
             "flow load: invalid header, canonical offsets or exact file size");
    return 0;
  }
  size_t size = (size_t)st.st_size;
  void *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (map == MAP_FAILED) {
    if (mode == FLOW_ALLOC_MMAP_READONLY) {
      snprintf(error, cap, "flow load: read-only mapping failed");
      return 0;
    }
    return load_fread(path, d,
                      mode == FLOW_ALLOC_MMAP_STAGING_ALIGN64
                          ? FLOW_ALLOC_FREAD_ALIGN64
                          : FLOW_ALLOC_FREAD_HUGEPAGE,
                      error, cap);
  }
  uint64_t rows = 0, offsets[7], end = 0;
  if (!parse_header(map, &rows, offsets, &end) || end != size) {
    munmap(map, size);
    snprintf(error, cap,
             "flow load: invalid header, canonical offsets or exact file size");
    return 0;
  }
  if (mode == FLOW_ALLOC_MMAP_READONLY) {
    d->allocation = map;
    d->allocation_owner = map;
    d->allocation_bytes = size;
    d->allocator = mode;
    return finish_data(d, rows, offsets, error, cap);
  }
  int hugepage = mode == FLOW_ALLOC_MMAP_STAGING_HUGEPAGE;
  if (!allocate_owned(d, size, alignment_for(hugepage), hugepage, error, cap)) {
    munmap(map, size);
    return 0;
  }
  d->allocator = mode;
  memcpy(d->allocation, map, size);
  munmap(map, size);
  return finish_data(d, rows, offsets, error, cap);
}

int aigen_flow_load_mode(const char *path, aigen_flow_data *d,
                         aigen_flow_allocator mode, char *error, size_t cap) {
  memset(d, 0, sizeof *d);
  const uint16_t endian = 1;
  if (*(const uint8_t *)&endian != 1) {
    snprintf(error, cap, "flow load: little-endian host required");
    return 0;
  }
  if (mode == FLOW_ALLOC_AUTO)
    mode = FLOW_ALLOC_FREAD_HUGEPAGE;
  switch (mode) {
  case FLOW_ALLOC_FREAD_ALIGN64:
  case FLOW_ALLOC_FREAD_HUGEPAGE:
  case FLOW_ALLOC_BUDDY:
    return load_fread(path, d, mode, error, cap);
  case FLOW_ALLOC_MMAP_READONLY:
  case FLOW_ALLOC_MMAP_STAGING_ALIGN64:
  case FLOW_ALLOC_MMAP_STAGING_HUGEPAGE:
    return load_mmap(path, d, mode, error, cap);
  default:
    snprintf(error, cap, "flow load: unknown allocator");
    return 0;
  }
}

int aigen_flow_load(const char *path, aigen_flow_data *d, char *error,
                    size_t cap) {
  return aigen_flow_load_mode(path, d, FLOW_ALLOC_AUTO, error, cap);
}
