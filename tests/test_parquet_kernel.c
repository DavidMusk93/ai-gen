#include "aigen_flow_lane.h"
#include "aigen_parquet_lane.h"
#include "parquet_fixture.h"
#include <unistd.h>

static const int32_t ship[12] = {8766, 9131, 8765, 9000, 8766, 9000,
                                 9000, 9130, 8766, 9131, 8700, 9000};
static const double qty[12] = {23.0, 10.0, 10.0, 24.0, 22.0, 5.0,
                               23.0, 10.0, 24.0, 1.0, 10.0, 23.0};
static const double price[12] = {10.00, 20.00, 30.00, 40.00, 50.25, 60.10,
                                 70.00, 80.99, 90.00, 100.00, 110.00, 120.45};
static const double disc[12] = {0.05, 0.05, 0.05, 0.05, 0.07, 0.06,
                                0.04, 0.05, 0.06, 0.07, 0.05, 0.07};

static void tmp_path(char *path, size_t cap) {
  const char *tmp = getenv("TMPDIR");
  snprintf(path, cap, "%s/aigen-pqk-XXXXXX", tmp ? tmp : "/tmp");
  int fd = mkstemp(path);
  PCHECK(fd >= 0);
  close(fd);
}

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

static void test_fused_and_eager(void) {
  char path[512];
  tmp_path(path, sizeof path);
  fixture_spec spec = fixture_default();
  fixture_write_parquet(path, &spec);
  char error[512];
  aigen_parquet *pq = NULL;
  PCHECK(aigen_parquet_open(path, &pq, error, sizeof error));
  aigen_parquet_q6_plan q6 = aigen_parquet_q6_plan_default();
  aigen_parquet_prepared *prep = NULL;
  PCHECK(aigen_parquet_prepare_read(pq, &q6,
                                    AIGEN_PARQUET_STRATEGY_FUSED_DICT, &prep,
                                    error, sizeof error));
  aigen_parquet_lane lane;
  if (!aigen_parquet_lane_prepare(&lane, prep, 1, error, sizeof error)) {
    fprintf(stderr, "parquet lane prepare: %s\n", error);
    exit(1);
  }
  PCHECK(lane.scan_features);
  aigen_parquet_q6_feature_kernels feature_kernels = {
      lane.scan_features, &lane.decode_map};
  for (unsigned i = 0; i < 2; ++i) {
    aigen_parquet_result result = {0, 0};
    PCHECK(aigen_parquet_scan_fused_narrow(prep, lane.scan, &lane.decode,
                                           &result, error, sizeof error));
    PCHECK(result.sum == 201045 && result.count == 5);
    result.sum = 0;
    result.count = 0;
    PCHECK(aigen_parquet_scan_fused_features(prep, &feature_kernels, &result,
                                             error, sizeof error));
    PCHECK(result.sum == 201045 && result.count == 5);
  }
  PCHECK(aigen_parquet_lane_release(&lane, error, sizeof error));
  aigen_parquet_prepared_close(prep);

  uint16_t *ship_out = calloc(12, sizeof *ship_out);
  uint8_t *qty_out = calloc(12, 1);
  uint8_t *disc_out = calloc(12, 1);
  uint32_t *price_out = calloc(12, sizeof *price_out);
  uint8_t *z1 = calloc(12, 1);
  uint8_t *z2 = calloc(12, 1);
  uint8_t *z3 = calloc(12, 1);
  PCHECK(ship_out && qty_out && disc_out && price_out && z1 && z2 && z3);
  PCHECK(aigen_parquet_prepare_read(pq, &q6,
                                    AIGEN_PARQUET_STRATEGY_EAGER_COMPACT, &prep,
                                    error, sizeof error));
  PCHECK(aigen_parquet_decode_compact(prep, ship_out, qty_out, disc_out,
                                      price_out, error, sizeof error));
  aigen_flow_data data = {0};
  data.rows = 12;
  data.column[0] = ship_out;
  data.column[1] = qty_out;
  data.column[2] = disc_out;
  data.column[3] = price_out;
  data.column[4] = z1;
  data.column[5] = z2;
  data.column[6] = z3;
  aigen_flow_plan plan = aigen_flow_q6();
  PCHECK(aigen_flow_measure(&data, error, sizeof error));
  PCHECK(aigen_flow_admit(&plan, &data, error, sizeof error));
  aigen_flow_lane flow;
  PCHECK(aigen_flow_prepare(&flow, &plan, &data, FLOW_VECTOR, 1, error,
                            sizeof error));
  aigen_flow_result expected = aigen_flow_reference(&data, &plan);
  PCHECK(expected.sum[0][0] == 201045 && expected.sum[0][1] == 5);
  PCHECK(aigen_parquet_decode_compact(prep, ship_out, qty_out, disc_out,
                                      price_out, error, sizeof error));
  aigen_flow_result actual =
      aigen_flow_run(&data, flow.aggregate, flow.finalize);
  PCHECK(!memcmp(&expected, &actual, sizeof expected));
  PCHECK(aigen_flow_release(&flow, error, sizeof error));
  aigen_parquet_prepared_close(prep);
  aigen_parquet_close(pq);
  free(ship_out);
  free(qty_out);
  free(disc_out);
  free(price_out);
  free(z1);
  free(z2);
  free(z3);
  unlink(path);
}

static void test_wide_dictionary_and_tail(void) {
  char path[512];
  tmp_path(path, sizeof path);
  uint32_t rows = 300;
  int32_t *ship = malloc(rows * sizeof *ship);
  double *qty = malloc(rows * sizeof *qty);
  double *price = malloc(rows * sizeof *price);
  double *disc = malloc(rows * sizeof *disc);
  PCHECK(ship && qty && price && disc);
  uint64_t expect_sum = 0, expect_count = 0;
  for (uint32_t i = 0; i < rows; ++i) {
    ship[i] = 8700 + (int32_t)((i * 7) % 360);
    qty[i] = (double)(i % 50 + 1);
    disc[i] = (double)(i % 11) / 100.0;
    price[i] = (double)(i + 1);
    if (ship[i] >= 8766 && ship[i] < 9131 && qty[i] < 24.0 &&
        disc[i] >= 0.05 && disc[i] <= 0.07) {
      expect_sum += (uint64_t)(price[i] * 100.0 + 0.5) *
                    (uint64_t)(disc[i] * 100.0 + 0.5);
      expect_count++;
    }
  }
  fixture_spec spec;
  memset(&spec, 0, sizeof spec);
  spec.rows = rows;
  spec.codec = 1;
  spec.dict_ship = 1;
  spec.dict_qty = 1;
  spec.dict_price = 0;
  spec.dict_disc = 1;
  spec.ship = ship;
  spec.qty = qty;
  spec.price = price;
  spec.disc = disc;
  fixture_write_parquet(path, &spec);
  char error[512];
  aigen_parquet *pq = NULL;
  PCHECK(aigen_parquet_open(path, &pq, error, sizeof error));
  aigen_parquet_q6_plan plan = aigen_parquet_q6_plan_default();
  aigen_parquet_prepared *prep = NULL;
  PCHECK(aigen_parquet_prepare_read(pq, &plan,
                                    AIGEN_PARQUET_STRATEGY_FUSED_DICT, &prep,
                                    error, sizeof error));
  uint32_t index_bytes[3] = {0};
  uint64_t width_masks[3] = {0};
  aigen_parquet_prepared_decode_info(prep, index_bytes, width_masks);
  PCHECK(index_bytes[0] == 2 && (width_masks[0] & (UINT64_C(1) << 9)));
  aigen_parquet_lane lane;
  PCHECK(aigen_parquet_lane_prepare(&lane, prep, 1, error, sizeof error));
  aigen_parquet_q6_feature_kernels feature_kernels = {
      lane.scan_features, &lane.decode_map};
  aigen_parquet_result result = {0, 0};
  PCHECK(aigen_parquet_scan_fused_narrow(prep, lane.scan, &lane.decode,
                                         &result, error, sizeof error));
  PCHECK(result.sum == expect_sum && result.count == expect_count);
  for (unsigned i = 0; i < 2; ++i) {
    result.sum = 0;
    result.count = 0;
    PCHECK(aigen_parquet_scan_fused_features(prep, &feature_kernels, &result,
                                             error, sizeof error));
    PCHECK(result.sum == expect_sum && result.count == expect_count);
  }
  PCHECK(aigen_parquet_lane_release(&lane, error, sizeof error));
  aigen_parquet_prepared_close(prep);
  aigen_parquet_close(pq);
  free(ship);
  free(qty);
  free(price);
  free(disc);
  unlink(path);
}

int main(void) {
  test_fused_and_eager();
  test_wide_dictionary_and_tail();
  puts("parquet kernel tests passed");
  return 0;
}
