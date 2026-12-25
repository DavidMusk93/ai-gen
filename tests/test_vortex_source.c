#include "aigen_vortex_source.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;

static void expect(int condition, const char *message) {
  if (!condition) {
    fprintf(stderr, "FAIL: %s\n", message);
    failures++;
  }
}

int main(void) {
  char path[160];
  snprintf(path, sizeof path, "/tmp/aigen_vortex_%ld.aigv", (long)getpid());
  const uint64_t rows = 5000;
  uint16_t *ship = malloc((size_t)rows * sizeof *ship);
  uint8_t *qty = malloc((size_t)rows);
  uint8_t *disc = malloc((size_t)rows);
  uint32_t *price = malloc((size_t)rows * sizeof *price);
  expect(ship && qty && disc && price, "allocate fixture arrays");
  if (!ship || !qty || !disc || !price)
    return 1;
  for (uint64_t row = 0; row < rows; ++row) {
    if (row >= 512 && row < 1024)
      ship[row] = 9200;
    else
      ship[row] = (uint16_t)(8700 + (row % 400));
    qty[row] = (uint8_t)((row * 7) % 51);
    disc[row] = (uint8_t)((row * 3) % 11);
    price[row] = (uint32_t)(1000 + (row * 37) % 500000);
  }
  aigen_vortex_write_stats stats;
  char error[256] = "";
  expect(aigen_vortex_write_q6(path, rows, ship, qty, disc, price, 256, &stats,
                               error, sizeof error),
         "write vortex-style source");
  expect(stats.rows == rows && stats.blocks == (rows + 255) / 256 &&
             stats.bytes > 0,
         "write stats");
  aigen_vortex_reader *reader = NULL;
  expect(aigen_vortex_open(path, &reader, error, sizeof error),
         "open vortex-style source");
  if (reader != NULL) {
    uint16_t *out_ship = malloc((size_t)rows * sizeof *out_ship);
    uint8_t *out_qty = malloc((size_t)rows);
    uint8_t *out_disc = malloc((size_t)rows);
    uint32_t *out_price = malloc((size_t)rows * sizeof *out_price);
    expect(out_ship && out_qty && out_disc && out_price,
           "allocate output arrays");
    if (out_ship && out_qty && out_disc && out_price) {
      expect(aigen_vortex_read_q6(reader, out_ship, out_qty, out_disc,
                                  out_price, error, sizeof error),
             "full decode");
      expect(!memcmp(out_ship, ship, (size_t)rows * sizeof *ship) &&
                 !memcmp(out_qty, qty, (size_t)rows) &&
                 !memcmp(out_disc, disc, (size_t)rows) &&
                 !memcmp(out_price, price, (size_t)rows * sizeof *price),
             "roundtrip values");
    }
    aigen_vortex_q6_plan plan = aigen_vortex_q6_plan_default();
    aigen_vortex_result result;
    expect(aigen_vortex_scan_q6(reader, &plan, &result, error, sizeof error),
           "scan vortex-style source");
    uint64_t expected_sum = 0;
    uint64_t expected_count = 0;
    for (uint64_t row = 0; row < rows; ++row) {
      if (ship[row] >= plan.ship_lo && ship[row] < plan.ship_hi &&
          qty[row] < plan.quantity_lt && disc[row] >= plan.discount_lo &&
          disc[row] <= plan.discount_hi) {
        expected_sum += (uint64_t)price[row] * disc[row];
        expected_count++;
      }
    }
    expect(result.sum == expected_sum && result.count == expected_count &&
               result.rows_selected == expected_count,
           "scan exact sum and count");
    expect(result.blocks_total == (rows + 255) / 256 &&
               result.blocks_pruned >= 2 && result.rows_scanned < rows,
           "zone maps prune blocks");
    aigen_vortex_close(reader);
    free(out_ship);
    free(out_qty);
    free(out_disc);
    free(out_price);
  }

  const uint64_t small_rows = 128;
  uint16_t small_ship[128];
  uint8_t small_qty[128];
  uint8_t small_disc[128];
  uint32_t small_price[128];
  for (uint64_t row = 0; row < small_rows; ++row) {
    small_ship[row] = (uint16_t)(8766 + row);
    small_qty[row] = 10;
    small_disc[row] = 5;
    small_price[row] = (uint32_t)(100 + row);
  }
  expect(aigen_vortex_write_q6(path, small_rows, small_ship, small_qty,
                               small_disc, small_price, 64, &stats, error,
                               sizeof error),
         "write constant-column source");
  reader = NULL;
  expect(aigen_vortex_open(path, &reader, error, sizeof error),
         "open constant-column source");
  if (reader != NULL) {
    uint16_t out_ship[128];
    uint8_t out_qty[128];
    uint8_t out_disc[128];
    uint32_t out_price[128];
    expect(aigen_vortex_read_q6(reader, out_ship, out_qty, out_disc,
                                out_price, error, sizeof error) &&
               !memcmp(out_qty, small_qty, sizeof small_qty) &&
               !memcmp(out_disc, small_disc, sizeof small_disc) &&
               !memcmp(out_price, small_price, sizeof small_price),
           "zero-width constant columns roundtrip");
    aigen_vortex_result result;
    aigen_vortex_q6_plan plan = aigen_vortex_q6_plan_default();
    expect(aigen_vortex_scan_q6(reader, &plan, &result, error, sizeof error) &&
               result.count == small_rows,
           "constant columns scan");
    aigen_vortex_close(reader);
  }

  FILE *bad = fopen(path, "wb");
  if (bad != NULL) {
    fputs("not-a-vortex-file", bad);
    fclose(bad);
  }
  reader = NULL;
  expect(!aigen_vortex_open(path, &reader, error, sizeof error),
         "reject bad magic/size");
  unlink(path);
  free(ship);
  free(qty);
  free(disc);
  free(price);
  if (failures) {
    fprintf(stderr, "%d vortex source test(s) failed\n", failures);
    return 1;
  }
  puts("vortex-style source tests passed");
  return 0;
}
