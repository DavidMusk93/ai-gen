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
  if (!aigen_parquet_lane_prepare(&lane, 1, error, sizeof error)) {
    fprintf(stderr, "parquet lane prepare: %s\n", error);
    exit(1);
  }
  for (unsigned i = 0; i < 2; ++i) {
    aigen_parquet_result result = {0, 0};
    PCHECK(aigen_parquet_scan_fused(prep, lane.scan, &result, error,
                                    sizeof error));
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

int main(void) {
  test_fused_and_eager();
  puts("parquet kernel tests passed");
  return 0;
}
