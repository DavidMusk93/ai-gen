#define _POSIX_C_SOURCE 200809L
#include "aigen_vortex_source.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define AIGEN_VORTEX_HEADER_BYTES 40u
#define AIGEN_VORTEX_BLOCK_BYTES 104u
#define AIGEN_VORTEX_PADDING 8u

typedef struct {
  uint32_t min;
  uint32_t max;
  uint32_t width;
  uint32_t payload_len;
  uint64_t offset;
} vortex_segment;

typedef struct {
  uint32_t rows;
  vortex_segment col[AIGEN_VORTEX_COLUMNS];
} vortex_block;

struct aigen_vortex_reader {
  int fd;
  const unsigned char *map;
  size_t map_size;
  uint64_t rows;
  uint32_t block_rows;
  uint32_t block_count;
  uint64_t footer_offset;
  uint64_t footer_size;
  vortex_block *blocks;
};

static void vortex_error(char *error, size_t cap, const char *message) {
  if (error && cap)
    snprintf(error, cap, "%s", message);
}

static void put_u32(unsigned char *dst, uint32_t value) {
  dst[0] = (unsigned char)value;
  dst[1] = (unsigned char)(value >> 8);
  dst[2] = (unsigned char)(value >> 16);
  dst[3] = (unsigned char)(value >> 24);
}

static void put_u64(unsigned char *dst, uint64_t value) {
  for (unsigned index = 0; index < 8; ++index)
    dst[index] = (unsigned char)(value >> (8u * index));
}

static uint32_t get_u32(const unsigned char *src) {
  return (uint32_t)src[0] | ((uint32_t)src[1] << 8) |
         ((uint32_t)src[2] << 16) | ((uint32_t)src[3] << 24);
}

static uint64_t get_u64(const unsigned char *src) {
  uint64_t value = 0;
  for (unsigned index = 0; index < 8; ++index)
    value |= (uint64_t)src[index] << (8u * index);
  return value;
}

static uint32_t bit_width_for(uint32_t range) {
  if (range == 0)
    return 0;
  uint32_t width = 0;
  while (width < 32u && ((uint64_t)1u << width) <= (uint64_t)range)
    width++;
  return width;
}

static uint32_t column_value(const void *const sources[AIGEN_VORTEX_COLUMNS],
                             unsigned column, uint64_t row) {
  switch (column) {
  case 0:
    return ((const uint16_t *)sources[0])[row];
  case 1:
    return ((const uint8_t *)sources[1])[row];
  case 2:
    return ((const uint8_t *)sources[2])[row];
  default:
    return ((const uint32_t *)sources[3])[row];
  }
}

static void pack_segment(const uint32_t *values, uint32_t rows, uint32_t width,
                         unsigned char *out) {
  uint64_t accumulator = 0;
  unsigned bits = 0;
  for (uint32_t row = 0; row < rows; ++row) {
    accumulator |= (uint64_t)values[row] << bits;
    bits += width;
    while (bits >= 8u) {
      *out++ = (unsigned char)(accumulator & 0xffu);
      accumulator >>= 8;
      bits -= 8u;
    }
  }
  if (bits)
    *out++ = (unsigned char)(accumulator & 0xffu);
}

aigen_vortex_q6_plan aigen_vortex_q6_plan_default(void) {
  aigen_vortex_q6_plan plan = {8766, 9131, 24, 5, 7};
  return plan;
}

int aigen_vortex_write_q6(const char *path, uint64_t rows,
                          const uint16_t *shipdate, const uint8_t *quantity,
                          const uint8_t *discount, const uint32_t *price,
                          uint32_t block_rows, aigen_vortex_write_stats *stats,
                          char *error, size_t cap) {
  if (!path || !stats || !rows || !block_rows || !shipdate || !quantity ||
      !discount || !price || block_rows > 65536u) {
    vortex_error(error, cap, "vortex source: invalid write arguments");
    return 0;
  }
  uint64_t block_count64 = (rows + block_rows - 1u) / block_rows;
  if (block_count64 > UINT32_MAX) {
    vortex_error(error, cap, "vortex source: too many blocks");
    return 0;
  }
  uint32_t block_count = (uint32_t)block_count64;
  vortex_block *blocks = calloc(block_count, sizeof *blocks);
  uint32_t *values = malloc((size_t)block_rows * sizeof *values);
  uint32_t *relative = malloc((size_t)block_rows * sizeof *relative);
  unsigned char *payload =
      malloc((size_t)block_rows * 4u + AIGEN_VORTEX_PADDING);
  if (!blocks || !values || !relative || !payload) {
    vortex_error(error, cap, "vortex source: allocation failed");
    free(blocks);
    free(values);
    free(relative);
    free(payload);
    return 0;
  }
  const void *const sources[AIGEN_VORTEX_COLUMNS] = {shipdate, quantity,
                                                     discount, price};
  FILE *file = fopen(path, "wb");
  if (!file) {
    snprintf(error, cap, "vortex source: cannot open %s", path);
    free(blocks);
    free(values);
    free(relative);
    free(payload);
    return 0;
  }
  unsigned char header[AIGEN_VORTEX_HEADER_BYTES] = {0};
  memcpy(header, "AIGV0001", 8);
  int ok = fwrite(header, 1, sizeof header, file) == sizeof header;
  uint64_t base_row = 0;
  uint64_t position = AIGEN_VORTEX_HEADER_BYTES;
  for (uint32_t block = 0; ok && block < block_count; ++block) {
    uint64_t remaining = rows - base_row;
    uint32_t count =
        remaining < block_rows ? (uint32_t)remaining : block_rows;
    blocks[block].rows = count;
    for (unsigned column = 0; column < AIGEN_VORTEX_COLUMNS; ++column) {
      uint32_t min = UINT32_MAX;
      uint32_t max = 0;
      for (uint32_t row = 0; row < count; ++row) {
        uint32_t value =
            column_value(sources, column, base_row + (uint64_t)row);
        values[row] = value;
        if (value < min)
          min = value;
        if (value > max)
          max = value;
      }
      uint32_t width = bit_width_for(max - min);
      for (uint32_t row = 0; row < count; ++row)
        relative[row] = values[row] - min;
      size_t bytes =
          width == 0 ? 0 : ((size_t)count * width + 7u) / 8u;
      memset(payload, 0, bytes + AIGEN_VORTEX_PADDING);
      if (width)
        pack_segment(relative, count, width, payload);
      uint32_t payload_len = (uint32_t)(bytes + AIGEN_VORTEX_PADDING);
      vortex_segment *segment = &blocks[block].col[column];
      segment->min = min;
      segment->max = max;
      segment->width = width;
      segment->payload_len = payload_len;
      segment->offset = position;
      if (fwrite(payload, 1, payload_len, file) != payload_len) {
        ok = 0;
        break;
      }
      position += payload_len;
    }
    base_row += count;
  }
  unsigned char footer[AIGEN_VORTEX_BLOCK_BYTES];
  uint64_t footer_offset = position;
  for (uint32_t block = 0; ok && block < block_count; ++block) {
    put_u32(footer, blocks[block].rows);
    put_u32(footer + 4, 0);
    for (unsigned column = 0; column < AIGEN_VORTEX_COLUMNS; ++column) {
      const vortex_segment *segment = &blocks[block].col[column];
      unsigned char *entry = footer + 8u + (size_t)column * 24u;
      put_u32(entry, segment->min);
      put_u32(entry + 4, segment->max);
      put_u32(entry + 8, segment->width);
      put_u32(entry + 12, segment->payload_len);
      put_u64(entry + 16, segment->offset);
    }
    if (fwrite(footer, 1, sizeof footer, file) != sizeof footer) {
      ok = 0;
      break;
    }
    position += sizeof footer;
  }
  uint64_t footer_size = (uint64_t)block_count * AIGEN_VORTEX_BLOCK_BYTES;
  if (ok) {
    put_u64(header + 8, rows);
    put_u32(header + 16, block_rows);
    put_u32(header + 20, block_count);
    put_u64(header + 24, footer_offset);
    put_u64(header + 32, footer_size);
    if (fseek(file, 0, SEEK_SET) != 0 ||
        fwrite(header, 1, sizeof header, file) != sizeof header ||
        fclose(file) != 0)
      ok = 0;
    file = NULL;
  }
  if (file && fclose(file))
    ok = 0;
  if (!ok) {
    vortex_error(error, cap, "vortex source: write failed");
  } else {
    stats->rows = rows;
    stats->blocks = block_count;
    stats->bytes = position;
  }
  free(blocks);
  free(values);
  free(relative);
  free(payload);
  return ok;
}

static void vortex_release_reader(aigen_vortex_reader *reader) {
  if (!reader)
    return;
  if (reader->map && reader->map != MAP_FAILED)
    munmap((void *)reader->map, reader->map_size);
  if (reader->fd >= 0)
    close(reader->fd);
  free(reader->blocks);
  free(reader);
}

int aigen_vortex_open(const char *path, aigen_vortex_reader **out, char *error,
                      size_t cap) {
  if (!path || !out) {
    vortex_error(error, cap, "vortex source: invalid open arguments");
    return 0;
  }
  *out = NULL;
  int fd = open(path, O_RDONLY);
  if (fd < 0) {
    snprintf(error, cap, "vortex source: cannot open %s", path);
    return 0;
  }
  struct stat status;
  if (fstat(fd, &status) != 0 || !S_ISREG(status.st_mode) ||
      status.st_size < (off_t)AIGEN_VORTEX_HEADER_BYTES) {
    vortex_error(error, cap, "vortex source: invalid file size");
    close(fd);
    return 0;
  }
  size_t map_size = (size_t)status.st_size;
  void *mapping = mmap(NULL, map_size, PROT_READ, MAP_PRIVATE, fd, 0);
  if (mapping == MAP_FAILED) {
    vortex_error(error, cap, "vortex source: mmap failed");
    close(fd);
    return 0;
  }
  aigen_vortex_reader *reader = calloc(1, sizeof *reader);
  if (!reader) {
    vortex_error(error, cap, "vortex source: allocation failed");
    munmap(mapping, map_size);
    close(fd);
    return 0;
  }
  reader->fd = fd;
  reader->map = mapping;
  reader->map_size = map_size;
  const unsigned char *header = reader->map;
  if (memcmp(header, "AIGV0001", 8) != 0) {
    vortex_error(error, cap, "vortex source: bad magic");
    vortex_release_reader(reader);
    return 0;
  }
  reader->rows = get_u64(header + 8);
  reader->block_rows = get_u32(header + 16);
  reader->block_count = get_u32(header + 20);
  reader->footer_offset = get_u64(header + 24);
  reader->footer_size = get_u64(header + 32);
  uint64_t expected_blocks =
      reader->block_rows ? (reader->rows + reader->block_rows - 1u) /
                               reader->block_rows
                         : 0;
  if (!reader->rows || !reader->block_rows ||
      reader->block_count != expected_blocks ||
      reader->footer_size !=
          (uint64_t)reader->block_count * AIGEN_VORTEX_BLOCK_BYTES ||
      reader->footer_offset < AIGEN_VORTEX_HEADER_BYTES ||
      reader->footer_offset > map_size ||
      reader->footer_size > map_size - reader->footer_offset ||
      reader->footer_offset + reader->footer_size != map_size) {
    vortex_error(error, cap, "vortex source: invalid footer bounds");
    vortex_release_reader(reader);
    return 0;
  }
  reader->blocks =
      calloc(reader->block_count, sizeof *reader->blocks);
  if (!reader->blocks) {
    vortex_error(error, cap, "vortex source: allocation failed");
    vortex_release_reader(reader);
    return 0;
  }
  uint64_t expected_row = 0;
  const unsigned char *footer = reader->map + reader->footer_offset;
  for (uint32_t block = 0; block < reader->block_count; ++block) {
    const unsigned char *entry = footer + (size_t)block * AIGEN_VORTEX_BLOCK_BYTES;
    vortex_block *target = &reader->blocks[block];
    target->rows = get_u32(entry);
    if (!target->rows || target->rows > reader->block_rows ||
        expected_row + target->rows > reader->rows) {
      vortex_error(error, cap, "vortex source: invalid block row count");
      vortex_release_reader(reader);
      return 0;
    }
    expected_row += target->rows;
    for (unsigned column = 0; column < AIGEN_VORTEX_COLUMNS; ++column) {
      const unsigned char *segment_entry = entry + 8u + (size_t)column * 24u;
      vortex_segment *segment = &target->col[column];
      segment->min = get_u32(segment_entry);
      segment->max = get_u32(segment_entry + 4);
      segment->width = get_u32(segment_entry + 8);
      segment->payload_len = get_u32(segment_entry + 12);
      segment->offset = get_u64(segment_entry + 16);
      uint64_t expected_len =
          segment->width == 0
              ? 0
              : ((uint64_t)target->rows * segment->width + 7u) / 8u;
      if (segment->max < segment->min || segment->width > 32u ||
          expected_len + AIGEN_VORTEX_PADDING > UINT32_MAX ||
          segment->payload_len != expected_len + AIGEN_VORTEX_PADDING ||
          segment->offset > reader->footer_offset ||
          segment->payload_len > reader->footer_offset - segment->offset) {
        vortex_error(error, cap, "vortex source: invalid segment metadata");
        vortex_release_reader(reader);
        return 0;
      }
    }
  }
  if (expected_row != reader->rows) {
    vortex_error(error, cap, "vortex source: block row sum mismatch");
    vortex_release_reader(reader);
    return 0;
  }
  *out = reader;
  return 1;
}

void aigen_vortex_close(aigen_vortex_reader *reader) {
  vortex_release_reader(reader);
}

static inline uint32_t vortex_get_bits(const unsigned char *segment,
                                       uint64_t row, uint32_t width) {
  if (width == 0)
    return 0;
  uint64_t bit = row * width;
  uint64_t word;
  memcpy(&word, segment + (bit >> 3), sizeof word);
  uint32_t value = (uint32_t)(word >> (bit & 7u));
  if (width == 32u)
    return value;
  return value & ((1u << width) - 1u);
}

int aigen_vortex_scan_q6(aigen_vortex_reader *reader,
                         const aigen_vortex_q6_plan *plan,
                         aigen_vortex_result *result, char *error,
                         size_t cap) {
  if (!reader || !plan || !result) {
    vortex_error(error, cap, "vortex source: invalid scan arguments");
    return 0;
  }
  memset(result, 0, sizeof *result);
  result->blocks_total = reader->block_count;
  for (uint32_t block_index = 0; block_index < reader->block_count;
       ++block_index) {
    const vortex_block *block = &reader->blocks[block_index];
    const vortex_segment *ship_segment = &block->col[0];
    const vortex_segment *qty_segment = &block->col[1];
    const vortex_segment *disc_segment = &block->col[2];
    const vortex_segment *price_segment = &block->col[3];
    if (ship_segment->max < plan->ship_lo ||
        ship_segment->min >= plan->ship_hi ||
        qty_segment->min >= plan->quantity_lt ||
        disc_segment->max < plan->discount_lo ||
        disc_segment->min > plan->discount_hi) {
      result->blocks_pruned++;
      continue;
    }
    const unsigned char *ship_data = reader->map + ship_segment->offset;
    const unsigned char *qty_data = reader->map + qty_segment->offset;
    const unsigned char *disc_data = reader->map + disc_segment->offset;
    const unsigned char *price_data = reader->map + price_segment->offset;
    uint32_t ship_min = ship_segment->min;
    uint32_t qty_min = qty_segment->min;
    uint32_t disc_min = disc_segment->min;
    uint32_t price_min = price_segment->min;
    for (uint32_t row = 0; row < block->rows; ++row) {
      uint32_t ship =
          ship_min + vortex_get_bits(ship_data, row, ship_segment->width);
      if (ship < plan->ship_lo || ship >= plan->ship_hi)
        continue;
      uint32_t qty =
          qty_min + vortex_get_bits(qty_data, row, qty_segment->width);
      if (qty >= plan->quantity_lt)
        continue;
      uint32_t disc =
          disc_min + vortex_get_bits(disc_data, row, disc_segment->width);
      if (disc < plan->discount_lo || disc > plan->discount_hi)
        continue;
      uint32_t price =
          price_min + vortex_get_bits(price_data, row, price_segment->width);
      result->sum += (uint64_t)price * disc;
      result->count++;
    }
    result->rows_scanned += block->rows;
  }
  result->rows_selected = result->count;
  return 1;
}

int aigen_vortex_read_q6(const aigen_vortex_reader *reader, uint16_t *shipdate,
                         uint8_t *quantity, uint8_t *discount, uint32_t *price,
                         char *error, size_t cap) {
  if (!reader || !shipdate || !quantity || !discount || !price) {
    vortex_error(error, cap, "vortex source: invalid read arguments");
    return 0;
  }
  uint64_t base = 0;
  for (uint32_t block_index = 0; block_index < reader->block_count;
       ++block_index) {
    const vortex_block *block = &reader->blocks[block_index];
    const unsigned char *ship_data = reader->map + block->col[0].offset;
    const unsigned char *qty_data = reader->map + block->col[1].offset;
    const unsigned char *disc_data = reader->map + block->col[2].offset;
    const unsigned char *price_data = reader->map + block->col[3].offset;
    for (uint32_t row = 0; row < block->rows; ++row) {
      uint64_t index = base + row;
      uint32_t relative = vortex_get_bits(ship_data, row, block->col[0].width);
      shipdate[index] = (uint16_t)(block->col[0].min + relative);
      relative = vortex_get_bits(qty_data, row, block->col[1].width);
      quantity[index] = (uint8_t)(block->col[1].min + relative);
      relative = vortex_get_bits(disc_data, row, block->col[2].width);
      discount[index] = (uint8_t)(block->col[2].min + relative);
      relative = vortex_get_bits(price_data, row, block->col[3].width);
      price[index] = block->col[3].min + relative;
    }
    base += block->rows;
  }
  return 1;
}
