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

/* Block bounds: one (min, max) pair per block, computed by one pass over the
 * column. This is the manifest a columnar engine would ship with the data; here
 * it is built at load time so the timed region stays a pure scan. */
int aigen_dataset_block_bounds(const aigen_dataset *dataset,
                               const aigen_column *column, size_t block_size,
                               aigen_block_bounds *out) {
  const size_t blocks =
      dataset != NULL && block_size != 0
          ? (size_t)((dataset->rows + block_size - 1) / block_size)
          : 0;
  const void *bytes;
  size_t block;

  if (dataset == NULL || column == NULL || out == NULL || blocks == 0)
    return 0;
  if (column->type != AIGEN_TYPE_F64 && column->type != AIGEN_TYPE_I32)
    return 0;
  memset(out, 0, sizeof *out);
  bytes = aigen_column_bytes(dataset, column);
  out->block_count = blocks;
  out->block_size = block_size;
  if (column->type == AIGEN_TYPE_F64) {
    double *mins = malloc(blocks * sizeof *mins);
    double *maxs = malloc(blocks * sizeof *maxs);
    const double *values = bytes;
    if (mins == NULL || maxs == NULL) {
      free(mins);
      free(maxs);
      return 0;
    }
    for (block = 0; block < blocks; ++block) {
      const size_t first = block * block_size;
      const size_t last = first + block_size <= dataset->rows
                              ? first + block_size
                              : (size_t)dataset->rows;
      double low = values[first];
      double high = values[first];
      size_t row;
      for (row = first + 1; row < last; ++row) {
        if (values[row] < low)
          low = values[row];
        if (values[row] > high)
          high = values[row];
      }
      mins[block] = low;
      maxs[block] = high;
    }
    out->mins = mins;
    out->maxs = maxs;
    return 1;
  }
  {
    int32_t *mins = malloc(blocks * sizeof *mins);
    int32_t *maxs = malloc(blocks * sizeof *maxs);
    const int32_t *values = bytes;
    if (mins == NULL || maxs == NULL) {
      free(mins);
      free(maxs);
      return 0;
    }
    for (block = 0; block < blocks; ++block) {
      const size_t first = block * block_size;
      const size_t last = first + block_size <= dataset->rows
                              ? first + block_size
                              : (size_t)dataset->rows;
      int32_t low = values[first];
      int32_t high = values[first];
      size_t row;
      for (row = first + 1; row < last; ++row) {
        if (values[row] < low)
          low = values[row];
        if (values[row] > high)
          high = values[row];
      }
      mins[block] = low;
      maxs[block] = high;
    }
    out->mins = mins;
    out->maxs = maxs;
    return 1;
  }
}

int aigen_block_selectivity_of(const aigen_dataset *dataset,
                               const aigen_column *column,
                               const aigen_predicate *predicate,
                               size_t block_size,
                               aigen_block_selectivity *out) {
  aigen_block_bounds bounds;
  size_t block;

  if (out == NULL)
    return 0;
  out->blocks = 0;
  out->blocks_may_match = 0;
  if (!aigen_dataset_block_bounds(dataset, column, block_size, &bounds))
    return 0;
  out->blocks = bounds.block_count;
  for (block = 0; block < bounds.block_count; ++block) {
    if (column->type == AIGEN_TYPE_F64) {
      const double low = ((const double *)bounds.mins)[block];
      const double high = ((const double *)bounds.maxs)[block];
      const double bound = predicate->value_f64;
      switch (predicate->op) {
      case AIGEN_CMP_LE:
        if (low > bound)
          continue;
        break;
      case AIGEN_CMP_LT:
        if (low >= bound)
          continue;
        break;
      case AIGEN_CMP_GE:
        if (high < bound)
          continue;
        break;
      case AIGEN_CMP_GT:
        if (high <= bound)
          continue;
        break;
      default:
        if (high < bound || low > bound)
          continue;
        break;
      }
    } else {
      const int32_t low = ((const int32_t *)bounds.mins)[block];
      const int32_t high = ((const int32_t *)bounds.maxs)[block];
      const int64_t bound = predicate->value_int;
      switch (predicate->op) {
      case AIGEN_CMP_LE:
        if ((int64_t)low > bound)
          continue;
        break;
      case AIGEN_CMP_LT:
        if ((int64_t)low >= bound)
          continue;
        break;
      case AIGEN_CMP_GE:
        if ((int64_t)high < bound)
          continue;
        break;
      case AIGEN_CMP_GT:
        if ((int64_t)high <= bound)
          continue;
        break;
      default:
        if ((int64_t)high < bound || (int64_t)low > bound)
          continue;
        break;
      }
    }
    out->blocks_may_match += 1;
  }
  aigen_block_bounds_free(&bounds);
  return 1;
}

void aigen_block_bounds_free(aigen_block_bounds *bounds) {
  if (bounds == NULL)
    return;
  free(bounds->mins);
  free(bounds->maxs);
  memset(bounds, 0, sizeof *bounds);
}

const void *aigen_column_bytes(const aigen_dataset *dataset,
                               const aigen_column *column) {
  if (dataset == NULL || column == NULL || dataset->mapping == NULL)
    return NULL;
  return (const unsigned char *)dataset->mapping + column->offset;
}
