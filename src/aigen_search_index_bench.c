#define _POSIX_C_SOURCE 200809L
#include "aigen_search_index.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static uint64_t now_ns(void) {
  struct timespec value;
  clock_gettime(CLOCK_MONOTONIC_RAW, &value);
  return (uint64_t)value.tv_sec * 1000000000ull + (uint64_t)value.tv_nsec;
}

static int parse_u32(const char *text, uint32_t *out) {
  char *end = NULL;
  unsigned long value = strtoul(text, &end, 10);
  if (!text[0] || !end || *end || value > UINT32_MAX)
    return 0;
  *out = (uint32_t)value;
  return 1;
}

int main(int argc, char **argv) {
  if (argc < 2) {
    fprintf(stderr,
            "usage: %s build <raw.tsv> <field_index> <field_count> <out.sidx>\n",
            argv[0]);
    return 2;
  }
  if (strcmp(argv[1], "build") == 0 && argc == 6) {
    uint32_t field_index = 0, field_count = 0;
    if (!parse_u32(argv[3], &field_index) ||
        !parse_u32(argv[4], &field_count)) {
      fprintf(stderr, "search index: invalid field arguments\n");
      return 2;
    }
    uint64_t start = now_ns();
    uint64_t rows = 0, raw_size = 0;
    char error[256];
    if (!aigen_search_index_build(argv[2], field_index, field_count, argv[5],
                                  &rows, &raw_size, error, sizeof(error))) {
      fprintf(stderr, "%s\n", error[0] ? error : "search index: build failed");
      return 1;
    }
    uint64_t elapsed = now_ns() - start;
    uint64_t index_bytes = 64u;
    FILE *file = fopen(argv[5], "rb");
    if (file) {
      if (fseek(file, 0, SEEK_END) == 0) {
        long size = ftell(file);
        if (size > 0)
          index_bytes = (uint64_t)size;
      }
      fclose(file);
    }
    printf("{\"rows\":%llu,\"raw_size\":%llu,\"index_bytes\":%llu,"
           "\"field_index\":%u,\"field_count\":%u,\"elapsed_ns\":%llu}\n",
           (unsigned long long)rows, (unsigned long long)raw_size,
           (unsigned long long)index_bytes, field_index, field_count,
           (unsigned long long)elapsed);
    return 0;
  }
  fprintf(stderr, "search index: unknown command\n");
  return 2;
}
