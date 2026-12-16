// Dataset loading: validate the columnar file and hand out pointers into it.
//
// The file is mmap'd read-only and never copied, so a benchmark measures the
// kernel rather than a parser. Every descriptor is checked against the mapping
// size before it is used, because a truncated file must fail loudly instead of
// reading past the end of a map.

#include "aigen.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define AIGEN_MAGIC "AIGENv1"
#define AIGEN_HEADER_BYTES 48u
#define AIGEN_DESCRIPTOR_BYTES 56u

static uint32_t load_u32(const unsigned char *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

static uint64_t load_u64(const unsigned char *p) {
  return (uint64_t)load_u32(p) | ((uint64_t)load_u32(p + 4) << 32);
}

static aigen_status fail(aigen_status status, char *err, size_t errlen,
                         const char *message) {
  if (err != NULL && errlen > 0)
    snprintf(err, errlen, "%s", message);
  return status;
}

aigen_status aigen_dataset_open(const char *path, aigen_dataset *out,
                                char *err, size_t errlen) {
  int descriptor = -1;
  struct stat info;
  void *mapping = MAP_FAILED;
  const unsigned char *bytes;
  uint64_t rows;
  uint64_t descriptor_offset;
  uint64_t payload_offset;
  uint32_t column_count;
  uint32_t index;

  if (path == NULL || out == NULL)
    return fail(AIGEN_INVALID, err, errlen, "path and out are required");
  memset(out, 0, sizeof *out);

  descriptor = open(path, O_RDONLY);
  if (descriptor < 0)
    return fail(AIGEN_IO_ERROR, err, errlen, strerror(errno));
  if (fstat(descriptor, &info) != 0) {
    close(descriptor);
    return fail(AIGEN_IO_ERROR, err, errlen, strerror(errno));
  }
  if ((uint64_t)info.st_size < AIGEN_HEADER_BYTES) {
    close(descriptor);
    return fail(AIGEN_LAYOUT_ERROR, err, errlen,
                "dataset is smaller than its header");
  }
  mapping = mmap(NULL, (size_t)info.st_size, PROT_READ, MAP_PRIVATE, descriptor,
                 0);
  close(descriptor);
  if (mapping == MAP_FAILED)
    return fail(AIGEN_IO_ERROR, err, errlen, strerror(errno));

  bytes = (const unsigned char *)mapping;
  if (memcmp(bytes, AIGEN_MAGIC, 8) != 0) {
    munmap(mapping, (size_t)info.st_size);
    return fail(AIGEN_LAYOUT_ERROR, err, errlen, "dataset magic mismatch");
  }
  if (load_u32(bytes + 8) != 1) {
    munmap(mapping, (size_t)info.st_size);
    return fail(AIGEN_LAYOUT_ERROR, err, errlen, "unsupported dataset version");
  }
  column_count = load_u32(bytes + 12);
  rows = load_u64(bytes + 16);
  descriptor_offset = load_u64(bytes + 24);
  payload_offset = load_u64(bytes + 32);

  if (column_count == 0 || column_count > AIGEN_MAX_COLUMNS) {
    munmap(mapping, (size_t)info.st_size);
    return fail(AIGEN_LAYOUT_ERROR, err, errlen,
                "column count outside the supported range");
  }
  if (descriptor_offset + (uint64_t)column_count * AIGEN_DESCRIPTOR_BYTES >
          (uint64_t)info.st_size ||
      payload_offset > (uint64_t)info.st_size ||
      descriptor_offset < AIGEN_HEADER_BYTES) {
    munmap(mapping, (size_t)info.st_size);
    return fail(AIGEN_LAYOUT_ERROR, err, errlen,
                "descriptor table or payload offset outside the file");
  }

  out->columns = calloc(column_count, sizeof *out->columns);
  if (out->columns == NULL) {
    munmap(mapping, (size_t)info.st_size);
    return fail(AIGEN_IO_ERROR, err, errlen, "out of memory");
  }

  for (index = 0; index < column_count; ++index) {
    const unsigned char *entry =
        bytes + descriptor_offset + (uint64_t)index * AIGEN_DESCRIPTOR_BYTES;
    aigen_column *column = &out->columns[index];
    uint64_t element_bytes;

    memcpy(column->name, entry, 24);
    column->name[23] = '\0';
    column->type = (aigen_column_type)load_u32(entry + 24);
    column->element_size = load_u32(entry + 28);
    column->offset = load_u64(entry + 32);
    column->bytes = load_u64(entry + 40);

    if (column->name[0] == '\0') {
      free(out->columns);
      munmap(mapping, (size_t)info.st_size);
      return fail(AIGEN_LAYOUT_ERROR, err, errlen, "column without a name");
    }
    if (column->type == AIGEN_TYPE_F64)
      element_bytes = 8;
    else if (column->type == AIGEN_TYPE_I32)
      element_bytes = 4;
    else if (column->type == AIGEN_TYPE_I8)
      element_bytes = 1;
    else {
      free(out->columns);
      munmap(mapping, (size_t)info.st_size);
      return fail(AIGEN_LAYOUT_ERROR, err, errlen, "unknown column type");
    }
    if (column->element_size != element_bytes) {
      free(out->columns);
      munmap(mapping, (size_t)info.st_size);
      return fail(AIGEN_LAYOUT_ERROR, err, errlen,
                  "column element size contradicts its type");
    }
    if (column->offset < payload_offset ||
        column->offset + column->bytes > (uint64_t)info.st_size) {
      free(out->columns);
      munmap(mapping, (size_t)info.st_size);
      return fail(AIGEN_LAYOUT_ERROR, err, errlen,
                  "column payload lies outside the file");
    }
    if (element_bytes != 0 && column->bytes / element_bytes != rows) {
      free(out->columns);
      munmap(mapping, (size_t)info.st_size);
      return fail(AIGEN_LAYOUT_ERROR, err, errlen,
                  "column length does not match the row count");
    }
  }

  out->mapping = mapping;
  out->mapping_bytes = (size_t)info.st_size;
  out->rows = rows;
  out->column_count = column_count;
  out->path = path;
  return AIGEN_OK;
}

void aigen_dataset_close(aigen_dataset *dataset) {
  if (dataset == NULL)
    return;
  if (dataset->mapping != NULL)
    munmap(dataset->mapping, dataset->mapping_bytes);
  free(dataset->columns);
  memset(dataset, 0, sizeof *dataset);
}

const aigen_column *aigen_dataset_column(const aigen_dataset *dataset,
                                         const char *name) {
  uint32_t index;
  if (dataset == NULL || name == NULL)
    return NULL;
  for (index = 0; index < dataset->column_count; ++index)
    if (strcmp(dataset->columns[index].name, name) == 0)
      return &dataset->columns[index];
  return NULL;
}

const void *aigen_column_bytes(const aigen_dataset *dataset,
                               const aigen_column *column) {
  if (dataset == NULL || column == NULL || dataset->mapping == NULL)
    return NULL;
  return (const unsigned char *)dataset->mapping + column->offset;
}
