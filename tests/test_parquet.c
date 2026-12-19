#include "parquet_fixture.h"
#include "aigen_parquet.h"
#include <unistd.h>

static void tmp_path(char *path, size_t cap) {
  const char *tmp = getenv("TMPDIR");
  snprintf(path, cap, "%s/aigen-parquet-XXXXXX", tmp ? tmp : "/tmp");
  int fd = mkstemp(path);
  PCHECK(fd >= 0);
  close(fd);
}

static const int32_t ship[12] = {8766, 9131, 8765, 9000, 8766, 9000,
                                 9000, 9130, 8766, 9131, 8700, 9000};
static const double qty[12] = {23.0, 10.0, 10.0, 24.0, 22.0, 5.0,
                               23.0, 10.0, 24.0, 1.0, 10.0, 23.0};
static const double price[12] = {10.00, 20.00, 30.00, 40.00, 50.25, 60.10,
                                 70.00, 80.99, 90.00, 100.00, 110.00, 120.45};
static const double disc[12] = {0.05, 0.05, 0.05, 0.05, 0.07, 0.06,
                                0.04, 0.05, 0.06, 0.07, 0.05, 0.07};

static fixture_spec fixture_default(void) {
  fixture_spec spec;
  memset(&spec, 0, sizeof spec);
  spec.rows = 12;
  spec.codec = 1;
  spec.dict_ship = 1;
  spec.dict_qty = 1;
  spec.dict_price = 0;
  spec.dict_disc = 1;
  spec.ship = ship;
  spec.qty = qty;
  spec.price = price;
  spec.disc = disc;
  return spec;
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

static void check_exact(aigen_parquet_prepared *prep) {
  uint16_t out_ship[12] = {0};
  uint8_t out_qty[12] = {0};
  uint8_t out_disc[12] = {0};
  uint32_t out_price[12] = {0};
  char error[256] = "";
  if (!aigen_parquet_decode_compact(prep, out_ship, out_qty, out_disc,
                                    out_price, error, sizeof error)) {
    fprintf(stderr, "decode compact: %s\n", error);
    exit(1);
  }
  for (unsigned i = 0; i < 12; ++i) {
    PCHECK(out_ship[i] == (uint16_t)ship[i]);
    PCHECK(out_qty[i] == (uint8_t)(qty[i] + 0.5));
    PCHECK(out_disc[i] == (uint8_t)(disc[i] * 100.0 + 0.5));
    PCHECK(out_price[i] == (uint32_t)(price[i] * 100.0 + 0.5));
  }
}

static void test_mixed_dict_fused(void) {
  char path[512];
  tmp_path(path, sizeof path);
  fixture_spec spec = fixture_default();
  fixture_write_parquet(path, &spec);
  aigen_parquet *pq = NULL;
  char error[256];
  PCHECK(aigen_parquet_open(path, &pq, error, sizeof error));
  aigen_parquet_features features;
  PCHECK(aigen_parquet_probe(pq, &features, error, sizeof error));
  PCHECK(features.rows == 12 && features.row_groups == 1 &&
         features.columns == 4);
  PCHECK(features.recommended == AIGEN_PARQUET_STRATEGY_FUSED_DICT);
  PCHECK(features.column[0].dictionary_encoded);
  PCHECK(features.column[2].plain_encoded);
  PCHECK(features.column[0].max_dict_values == 6);
  aigen_parquet_q6_plan plan = aigen_parquet_q6_plan_default();
  aigen_parquet_prepared *prep = NULL;
  PCHECK(aigen_parquet_prepare_read(pq, &plan,
                                    AIGEN_PARQUET_STRATEGY_FUSED_DICT, &prep,
                                    error, sizeof error));
  check_exact(prep);
  aigen_parquet_result result = {0, 0};
  PCHECK(aigen_parquet_scan_fused(prep, c_kernel, &result, error,
                                  sizeof error));
  PCHECK(result.sum == 201045 && result.count == 5);
  PCHECK(aigen_parquet_prepared_strategy(prep) ==
         AIGEN_PARQUET_STRATEGY_FUSED_DICT);
  aigen_parquet_prepared_close(prep);
  PCHECK(aigen_parquet_prepare_read(pq, &plan,
                                    AIGEN_PARQUET_STRATEGY_EAGER_COMPACT, &prep,
                                    error, sizeof error));
  check_exact(prep);
  PCHECK(!aigen_parquet_scan_fused(prep, c_kernel, &result, error,
                                   sizeof error));
  aigen_parquet_prepared_close(prep);
  aigen_parquet_close(pq);
  unlink(path);
}

static void test_plain_eager(void) {
  char path[512];
  tmp_path(path, sizeof path);
  fixture_spec spec = fixture_default();
  spec.codec = 0;
  spec.dict_ship = 0;
  spec.dict_qty = 0;
  spec.dict_price = 0;
  spec.dict_disc = 0;
  fixture_write_parquet(path, &spec);
  aigen_parquet *pq = NULL;
  char error[256];
  PCHECK(aigen_parquet_open(path, &pq, error, sizeof error));
  aigen_parquet_features features;
  PCHECK(aigen_parquet_probe(pq, &features, error, sizeof error));
  PCHECK(features.recommended == AIGEN_PARQUET_STRATEGY_EAGER_COMPACT);
  PCHECK(features.column[0].plain_encoded);
  PCHECK(!features.column[0].dictionary_encoded);
  aigen_parquet_q6_plan plan = aigen_parquet_q6_plan_default();
  aigen_parquet_prepared *prep = NULL;
  PCHECK(aigen_parquet_prepare_read(pq, &plan,
                                    AIGEN_PARQUET_STRATEGY_EAGER_COMPACT, &prep,
                                    error, sizeof error));
  check_exact(prep);
  aigen_parquet_prepared_close(prep);
  PCHECK(!aigen_parquet_prepare_read(pq, &plan,
                                     AIGEN_PARQUET_STRATEGY_FUSED_DICT, &prep,
                                     error, sizeof error));
  aigen_parquet_close(pq);
  unlink(path);
}

static void test_dict_price_eager(void) {
  char path[512];
  tmp_path(path, sizeof path);
  fixture_spec spec = fixture_default();
  spec.dict_price = 1;
  fixture_write_parquet(path, &spec);
  aigen_parquet *pq = NULL;
  char error[256];
  PCHECK(aigen_parquet_open(path, &pq, error, sizeof error));
  aigen_parquet_features features;
  PCHECK(aigen_parquet_probe(pq, &features, error, sizeof error));
  PCHECK(features.recommended == AIGEN_PARQUET_STRATEGY_EAGER_COMPACT);
  aigen_parquet_q6_plan plan = aigen_parquet_q6_plan_default();
  aigen_parquet_prepared *prep = NULL;
  PCHECK(aigen_parquet_prepare_read(pq, &plan,
                                    AIGEN_PARQUET_STRATEGY_EAGER_COMPACT, &prep,
                                    error, sizeof error));
  check_exact(prep);
  aigen_parquet_prepared_close(prep);
  aigen_parquet_close(pq);
  unlink(path);
}

static void test_malformed(void) {
  char path[512];
  tmp_path(path, sizeof path);
  fixture_spec spec = fixture_default();
  fixture_write_parquet(path, &spec);
  FILE *f = fopen(path, "rb");
  PCHECK(f);
  PCHECK(!fseek(f, 0, SEEK_END));
  long size = ftell(f);
  PCHECK(size > 16);
  PCHECK(!fseek(f, 0, SEEK_SET));
  unsigned char *image = malloc((size_t)size);
  PCHECK(image);
  PCHECK(fread(image, 1, (size_t)size, f) == (size_t)size);
  fclose(f);
  char error[256];
  aigen_parquet *pq = NULL;
  image[0] = 'X';
  f = fopen(path, "wb");
  PCHECK(f && fwrite(image, 1, (size_t)size, f) == (size_t)size && !fclose(f));
  PCHECK(!aigen_parquet_open(path, &pq, error, sizeof error));
  image[0] = 'P';
  f = fopen(path, "wb");
  PCHECK(f && fwrite(image, 1, (size_t)size - 10, f) == (size_t)size - 10 &&
         !fclose(f));
  PCHECK(!aigen_parquet_open(path, &pq, error, sizeof error));
  free(image);
  spec.codec = 2;
  fixture_write_parquet(path, &spec);
  PCHECK(aigen_parquet_open(path, &pq, error, sizeof error));
  aigen_parquet_features features;
  PCHECK(aigen_parquet_probe(pq, &features, error, sizeof error));
  PCHECK(features.recommended == AIGEN_PARQUET_STRATEGY_NONE);
  aigen_parquet_q6_plan plan = aigen_parquet_q6_plan_default();
  aigen_parquet_prepared *prep = NULL;
  PCHECK(!aigen_parquet_prepare_read(pq, &plan,
                                     AIGEN_PARQUET_STRATEGY_EAGER_COMPACT, &prep,
                                     error, sizeof error));
  aigen_parquet_close(pq);
  unlink(path);
}

int main(void) {
  test_mixed_dict_fused();
  test_plain_eager();
  test_dict_price_eager();
  test_malformed();
  puts("parquet tests passed");
  return 0;
}
