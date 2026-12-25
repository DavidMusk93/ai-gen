#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "legacy_signature_index.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
  char magic[8];
  uint64_t rows;
  uint64_t raw_size;
  uint32_t field_index;
  uint32_t field_count;
  uint32_t version;
  uint32_t reserved;
  uint64_t reserved2;
  uint64_t reserved3;
  uint64_t reserved4;
} search_index_header;

typedef char search_index_header_size_check
    [(sizeof(search_index_header) == 64u) ? 1 : -1];

struct legacy_signature_index {
  const unsigned char *mapping;
  size_t mapping_size;
  search_index_header header;
  const aigen_search_signature *signatures;
};

static void index_error(char *error, size_t capacity, const char *message) {
  if (error && capacity)
    snprintf(error, capacity, "%s", message);
}

static uint32_t gram_hash(const unsigned char *text) {
  uint32_t gram = (uint32_t)text[0] | ((uint32_t)text[1] << 8) |
                  ((uint32_t)text[2] << 16) | ((uint32_t)text[3] << 24);
  uint32_t hash = gram * UINT32_C(2654435761);
  hash ^= hash >> 15;
  return hash;
}

static void signature_add(aigen_search_signature *signature,
                          const unsigned char *text, size_t length) {
  for (size_t offset = 0; offset + AIGEN_SEARCH_INDEX_GRAM_BYTES <= length;
       ++offset) {
    uint32_t bit = gram_hash(text + offset) & 127u;
    if (bit < 64u)
      signature->lo |= UINT64_C(1) << bit;
    else
      signature->hi |= UINT64_C(1) << (bit - 64u);
  }
}

void legacy_signature_index_segment_mask(const char *segment, uint32_t length,
                                     aigen_search_signature *mask) {
  mask->lo = 0;
  mask->hi = 0;
  if (!segment || length < AIGEN_SEARCH_INDEX_MIN_SEGMENT)
    return;
  signature_add(mask, (const unsigned char *)segment, length);
}

static int write_all(FILE *stream, const void *data, size_t size,
                     char *error, size_t capacity) {
  if (size == 0)
    return 1;
  if (fwrite(data, 1, size, stream) != size) {
    index_error(error, capacity, "search index: write failed");
    return 0;
  }
  return 1;
}

int legacy_signature_index_build(const char *raw_path, uint32_t field_index,
                             uint32_t field_count, const char *index_path,
                             uint64_t *rows_out, uint64_t *raw_size_out,
                             char *error, size_t capacity) {
  if (!raw_path || !index_path || field_count == 0 ||
      field_index >= field_count) {
    index_error(error, capacity, "search index: invalid arguments");
    return 0;
  }
  struct stat status;
  if (stat(raw_path, &status) != 0 || status.st_size < 0) {
    index_error(error, capacity, "search index: cannot stat raw file");
    return 0;
  }
  uint64_t raw_size = (uint64_t)status.st_size;
  FILE *input = fopen(raw_path, "rb");
  if (!input) {
    index_error(error, capacity, "search index: cannot open raw file");
    return 0;
  }
  FILE *output = fopen(index_path, "wb");
  if (!output) {
    fclose(input);
    index_error(error, capacity, "search index: cannot open index file");
    return 0;
  }
  search_index_header header;
  memset(&header, 0, sizeof(header));
  memcpy(header.magic, AIGEN_SEARCH_INDEX_MAGIC, 8);
  header.raw_size = raw_size;
  header.field_index = field_index;
  header.field_count = field_count;
  header.version = AIGEN_SEARCH_INDEX_VERSION;
  if (!write_all(output, &header, sizeof(header), error, capacity)) {
    fclose(input);
    fclose(output);
    return 0;
  }

  char *line = NULL;
  size_t line_capacity = 0;
  ssize_t line_length;
  uint64_t rows = 0;
  aigen_search_signature signature;
  aigen_search_signature *buffer = NULL;
  size_t buffer_count = 0;
  const size_t buffer_capacity = 4096;
  buffer = malloc(buffer_capacity * sizeof(*buffer));
  if (!buffer) {
    fclose(input);
    fclose(output);
    index_error(error, capacity, "search index: buffer allocation failed");
    return 0;
  }
  int ok = 1;
  while ((line_length = getline(&line, &line_capacity, input)) >= 0) {
    size_t length = (size_t)line_length;
    while (length > 0 && (line[length - 1] == '\n' || line[length - 1] == '\r'))
      length--;
    uint32_t field = 0;
    size_t field_start = 0;
    const char *selected = NULL;
    size_t selected_length = 0;
    for (size_t index = 0; index <= length; ++index) {
      int separator = index == length || line[index] == '\t';
      if (!separator)
        continue;
      if (field == field_index) {
        selected = line + field_start;
        selected_length = index - field_start;
      }
      field++;
      field_start = index + 1u;
    }
    if (field != field_count) {
      index_error(error, capacity, "search index: raw field count mismatch");
      ok = 0;
      break;
    }
    signature.lo = 0;
    signature.hi = 0;
    signature_add(&signature, (const unsigned char *)selected,
                  selected_length);
    buffer[buffer_count++] = signature;
    if (buffer_count == buffer_capacity) {
      if (!write_all(output, buffer, buffer_count * sizeof(*buffer), error,
                     capacity)) {
        ok = 0;
        break;
      }
      buffer_count = 0;
    }
    rows++;
  }
  if (ok && ferror(input)) {
    index_error(error, capacity, "search index: raw read failed");
    ok = 0;
  }
  if (ok && buffer_count > 0 &&
      !write_all(output, buffer, buffer_count * sizeof(*buffer), error,
                 capacity))
    ok = 0;
  free(buffer);
  free(line);
  if (ok) {
    header.rows = rows;
    if (fseek(output, 0, SEEK_SET) != 0 ||
        !write_all(output, &header, sizeof(header), error, capacity))
      ok = 0;
  }
  if (fclose(output) != 0 && ok) {
    index_error(error, capacity, "search index: close failed");
    ok = 0;
  }
  fclose(input);
  if (!ok)
    return 0;
  if (rows_out)
    *rows_out = rows;
  if (raw_size_out)
    *raw_size_out = raw_size;
  return 1;
}

int legacy_signature_index_open(const char *index_path, uint64_t expected_rows,
                            uint64_t expected_raw_size,
                            uint32_t expected_field_index,
                            uint32_t expected_field_count,
                            legacy_signature_index **out, char *error,
                            size_t capacity) {
  if (!index_path || !out) {
    index_error(error, capacity, "search index: invalid open arguments");
    return 0;
  }
  *out = NULL;
  int descriptor = open(index_path, O_RDONLY);
  if (descriptor < 0) {
    index_error(error, capacity, "search index: open failed");
    return 0;
  }
  struct stat status;
  if (fstat(descriptor, &status) != 0 || status.st_size < 0) {
    close(descriptor);
    index_error(error, capacity, "search index: stat failed");
    return 0;
  }
  uint64_t file_size = (uint64_t)status.st_size;
  if (file_size < sizeof(search_index_header)) {
    close(descriptor);
    index_error(error, capacity, "search index: truncated header");
    return 0;
  }
  void *mapping = mmap(NULL, (size_t)file_size, PROT_READ, MAP_PRIVATE,
                       descriptor, 0);
  close(descriptor);
  if (mapping == MAP_FAILED) {
    index_error(error, capacity, "search index: mmap failed");
    return 0;
  }
  search_index_header header;
  memcpy(&header, mapping, sizeof(header));
  if (memcmp(header.magic, AIGEN_SEARCH_INDEX_MAGIC, 8) != 0 ||
      header.version != AIGEN_SEARCH_INDEX_VERSION) {
    munmap(mapping, (size_t)file_size);
    index_error(error, capacity, "search index: bad magic or version");
    return 0;
  }
  if (header.rows > (UINT64_MAX - sizeof(search_index_header)) /
                        AIGEN_SEARCH_INDEX_SIGNATURE_BYTES) {
    munmap(mapping, (size_t)file_size);
    index_error(error, capacity, "search index: row overflow");
    return 0;
  }
  uint64_t expected_size =
      sizeof(search_index_header) +
      header.rows * AIGEN_SEARCH_INDEX_SIGNATURE_BYTES;
  if (file_size != expected_size) {
    munmap(mapping, (size_t)file_size);
    index_error(error, capacity, "search index: size mismatch");
    return 0;
  }
  if ((expected_rows && header.rows != expected_rows) ||
      (expected_raw_size && header.raw_size != expected_raw_size) ||
      header.field_index != expected_field_index ||
      header.field_count != expected_field_count) {
    munmap(mapping, (size_t)file_size);
    index_error(error, capacity, "search index: stale or mismatched metadata");
    return 0;
  }
  legacy_signature_index *index = calloc(1, sizeof(*index));
  if (!index) {
    munmap(mapping, (size_t)file_size);
    index_error(error, capacity, "search index: allocation failed");
    return 0;
  }
  index->mapping = mapping;
  index->mapping_size = (size_t)file_size;
  index->header = header;
  index->signatures =
      (const aigen_search_signature *)((const unsigned char *)mapping +
                                       sizeof(search_index_header));
  *out = index;
  return 1;
}

void legacy_signature_index_close(legacy_signature_index *index) {
  if (!index)
    return;
  if (index->mapping && index->mapping_size)
    (void)munmap((void *)index->mapping, index->mapping_size);
  free(index);
}

uint64_t legacy_signature_index_rows(const legacy_signature_index *index) {
  return index ? index->header.rows : 0;
}

const aigen_search_signature *legacy_signature_index_signatures(
    const legacy_signature_index *index) {
  return index ? index->signatures : NULL;
}
