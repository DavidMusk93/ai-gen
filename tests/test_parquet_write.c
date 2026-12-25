#include "aigen_parquet.h"
#include "aigen_parquet_write.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PCHECK(x)                                                              \
  do {                                                                         \
    if (!(x)) {                                                                \
      fprintf(stderr, "parquet write test failed line %d: %s\n", __LINE__,     \
              #x);                                                             \
      exit(1);                                                                 \
    }                                                                          \
  } while (0)

static const uint16_t ship[12] = {8766, 9131, 8765, 9000, 8766, 9000,
                                  9000, 9130, 8766, 9131, 8700, 9000};
static const uint8_t qty[12] = {23, 10, 10, 24, 22, 5,
                                23, 10, 24, 1, 10, 23};
static const uint32_t price[12] = {1000, 2000, 3000, 4000, 5025, 6010,
                                   7000, 8099, 9000, 10000, 11000, 12045};
static const uint8_t disc[12] = {5, 5, 5, 5, 7, 6, 4, 5, 6, 7, 5, 7};

static void tmp_path(char *path, size_t cap) {
  const char *tmp = getenv("TMPDIR");
  snprintf(path, cap, "%s/aigen-pqw-XXXXXX", tmp ? tmp : "/tmp");
  int fd = mkstemp(path);
  PCHECK(fd >= 0);
  close(fd);
}

static void c_kernel(const aigen_parquet_q6_batch *batch,
                     aigen_parquet_result *result) {
  for (uint64_t i = 0; i < batch->rows; ++i) {
    if (!batch->ship_mask[batch->ship_idx[i]])
      continue;
    if (!batch->qty_mask[batch->qty_idx[i]])
      continue;
    if (!batch->disc_mask[batch->disc_idx[i]])
      continue;
    uint64_t cents = (uint64_t)(batch->price[i] * 100.0 + 0.5);
    result->sum += cents * batch->disc_weight[batch->disc_idx[i]];
    result->count++;
  }
}

static void roundtrip(const char *path, uint32_t row_group_rows,
                      uint32_t codec, uint32_t dictionary_mask,
                      uint32_t expect_pages, uint32_t expect_dict_chunks) {
  aigen_parquet_write_spec spec = {path, 12, ship, qty, disc, price,
                                   row_group_rows, dictionary_mask, codec, 0, 0,
                                   0};
  aigen_parquet_write_stats stats;
  char error[256] = "";
  PCHECK(aigen_parquet_write_q6(&spec, &stats, error, sizeof error));
  PCHECK(stats.row_groups == (12 + row_group_rows - 1) / row_group_rows);
  PCHECK(stats.pages == expect_pages);
  PCHECK(stats.dictionary_chunks == expect_dict_chunks);
  PCHECK(stats.codec == codec && stats.bytes > stats.payload_bytes);
  aigen_parquet *pq = NULL;
  if (!aigen_parquet_open(path, &pq, error, sizeof error)) {
    fprintf(stderr, "open written parquet: %s\n", error);
    exit(1);
  }
  aigen_parquet_features features;
  PCHECK(aigen_parquet_probe(pq, &features, error, sizeof error));
  PCHECK(features.rows == 12 && features.columns == 4);
  int all_dict =
      (dictionary_mask & (AIGEN_PARQUET_WRITE_SHIP |
                          AIGEN_PARQUET_WRITE_QTY |
                          AIGEN_PARQUET_WRITE_DISC)) ==
      (AIGEN_PARQUET_WRITE_SHIP | AIGEN_PARQUET_WRITE_QTY |
       AIGEN_PARQUET_WRITE_DISC);
  PCHECK(features.recommended ==
         (all_dict ? AIGEN_PARQUET_STRATEGY_FUSED_DICT
                   : AIGEN_PARQUET_STRATEGY_EAGER_COMPACT));
  aigen_parquet_q6_plan plan = aigen_parquet_q6_plan_default();
  aigen_parquet_prepared *prep = NULL;
  if (!aigen_parquet_prepare_read(pq, &plan, features.recommended, &prep,
                                  error, sizeof error)) {
    fprintf(stderr, "prepare written parquet: %s\n", error);
    exit(1);
  }
  uint16_t out_ship[12] = {0};
  uint8_t out_qty[12] = {0};
  uint8_t out_disc[12] = {0};
  uint32_t out_price[12] = {0};
  PCHECK(aigen_parquet_decode_compact(prep, out_ship, out_qty, out_disc,
                                      out_price, error, sizeof error));
  PCHECK(!memcmp(out_ship, ship, sizeof ship));
  PCHECK(!memcmp(out_qty, qty, sizeof qty));
  PCHECK(!memcmp(out_disc, disc, sizeof disc));
  PCHECK(!memcmp(out_price, price, sizeof price));
  aigen_parquet_result result = {0, 0};
  if (all_dict) {
    PCHECK(aigen_parquet_scan_fused(prep, c_kernel, &result, error,
                                    sizeof error));
  } else {
    for (unsigned i = 0; i < 12; ++i) {
      if (out_ship[i] >= 8766 && out_ship[i] < 9131 && out_qty[i] < 24 &&
          out_disc[i] >= 5 && out_disc[i] <= 7) {
        result.sum += (uint64_t)out_price[i] * out_disc[i];
        result.count++;
      }
    }
  }
  PCHECK(result.sum == 201045 && result.count == 5);
  aigen_parquet_prepared_close(prep);
  aigen_parquet_close(pq);
}

int main(void) {
  char path[512];
  tmp_path(path, sizeof path);
  aigen_parquet_write_spec spec = {path, 12, ship, qty, disc, price, 6,
                                   AIGEN_PARQUET_WRITE_SHIP |
                                       AIGEN_PARQUET_WRITE_QTY |
                                       AIGEN_PARQUET_WRITE_DISC,
                                   1, 0, 0, 0};
  aigen_parquet_write_features features;
  char error[256] = "";
  PCHECK(aigen_parquet_probe_write(&spec, &features, error, sizeof error));
  PCHECK(features.ship_unique == 6 && features.qty_unique == 6);
  PCHECK(features.disc_unique == 4);
  PCHECK(features.price_sample_unique == 12 &&
         features.price_sample_rows == 12);
  PCHECK(features.recommended_dictionary_mask ==
         (AIGEN_PARQUET_WRITE_SHIP | AIGEN_PARQUET_WRITE_QTY |
          AIGEN_PARQUET_WRITE_DISC));
  PCHECK(features.recommended_snappy_mask == AIGEN_PARQUET_WRITE_PRICE);
  roundtrip(path, 6, 1, features.recommended_dictionary_mask, 14, 6);
  roundtrip(path, 5, 0, features.recommended_dictionary_mask, 21, 9);
  roundtrip(path, 12, 1, 0, 4, 0);
  roundtrip(path, 12, 7, 0x7, 7, 3);
  roundtrip(path, 6, 7, 0x7, 14, 6);
  spec.codec_policy = AIGEN_PARQUET_WRITE_CODEC_POLICY_PER_COLUMN;
  spec.snappy_mask = features.recommended_snappy_mask;
  aigen_parquet_write_stats mixed_stats;
  PCHECK(aigen_parquet_write_q6(&spec, &mixed_stats, error, sizeof error));
  PCHECK(mixed_stats.codec_policy ==
             AIGEN_PARQUET_WRITE_CODEC_POLICY_PER_COLUMN &&
         mixed_stats.snappy_mask == AIGEN_PARQUET_WRITE_PRICE);
  aigen_parquet *mixed = NULL;
  PCHECK(aigen_parquet_open(path, &mixed, error, sizeof error));
  aigen_parquet_features mixed_features;
  PCHECK(aigen_parquet_probe(mixed, &mixed_features, error, sizeof error));
  PCHECK(mixed_features.recommended == AIGEN_PARQUET_STRATEGY_FUSED_DICT);
  aigen_parquet_q6_plan mixed_plan = aigen_parquet_q6_plan_default();
  aigen_parquet_prepared *mixed_prep = NULL;
  PCHECK(aigen_parquet_prepare_read(mixed, &mixed_plan,
                                    mixed_features.recommended, &mixed_prep,
                                    error, sizeof error));
  uint16_t ms[12] = {0};
  uint8_t mq[12] = {0}, md[12] = {0};
  uint32_t mp[12] = {0};
  PCHECK(aigen_parquet_decode_compact(mixed_prep, ms, mq, md, mp, error,
                                      sizeof error));
  PCHECK(!memcmp(ms, ship, sizeof ms) && !memcmp(mq, qty, sizeof mq) &&
         !memcmp(md, disc, sizeof md) && !memcmp(mp, price, sizeof mp));
  aigen_parquet_prepared_close(mixed_prep);
  aigen_parquet_close(mixed);
  spec.rows = 0;
  aigen_parquet_write_stats stats;
  PCHECK(!aigen_parquet_write_q6(&spec, &stats, error, sizeof error));
  PCHECK(!aigen_parquet_probe_write(&spec, &features, error, sizeof error));
  unlink(path);
  puts("parquet write tests passed");
  return 0;
}
