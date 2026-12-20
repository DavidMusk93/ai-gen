#include "aigen_parquet_write.h"
#include "aigen_parquet_write_lane.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PCHECK(x)                                                              \
  do {                                                                         \
    if (!(x)) {                                                                \
      fprintf(stderr, "parquet write kernel test failed line %d: %s\n",        \
              __LINE__, #x);                                                   \
      exit(1);                                                                 \
    }                                                                          \
  } while (0)

static void tmp_path(char *path, size_t cap) {
  const char *tmp = getenv("TMPDIR");
  snprintf(path, cap, "%s/aigen-pqw-jit-XXXXXX", tmp ? tmp : "/tmp");
  int fd = mkstemp(path);
  PCHECK(fd >= 0);
  close(fd);
}

static int files_equal(const char *a, const char *b) {
  FILE *fa = fopen(a, "rb");
  FILE *fb = fopen(b, "rb");
  if (!fa || !fb) {
    if (fa)
      fclose(fa);
    if (fb)
      fclose(fb);
    return 0;
  }
  int equal = 1;
  unsigned char ba[4096], bb[4096];
  for (;;) {
    size_t na = fread(ba, 1, sizeof ba, fa);
    size_t nb = fread(bb, 1, sizeof bb, fb);
    if (na != nb || memcmp(ba, bb, na)) {
      equal = 0;
      break;
    }
    if (na < sizeof ba)
      break;
  }
  fclose(fa);
  fclose(fb);
  return equal;
}

int main(void) {
  char scalar_path[512], jit_path[512];
  tmp_path(scalar_path, sizeof scalar_path);
  tmp_path(jit_path, sizeof jit_path);
  const uint32_t rows = 4093;
  uint16_t *ship = malloc(rows * sizeof *ship);
  uint8_t *qty = malloc(rows);
  uint8_t *disc = malloc(rows);
  uint32_t *price = malloc(rows * sizeof *price);
  PCHECK(ship && qty && disc && price);
  for (uint32_t i = 0; i < rows; ++i) {
    ship[i] = (uint16_t)(1000 + (i * 37u) % 2525u);
    qty[i] = (uint8_t)(1 + i % 50u);
    disc[i] = (uint8_t)(1 + i % 11u);
    price[i] = 1u + (i * 97u) % 100000u;
  }
  aigen_parquet_write_lane lane;
  char error[512] = "";
  PCHECK(aigen_parquet_write_lane_prepare(&lane, 1, error, sizeof error));
  PCHECK(lane.encoders.pack[4] && lane.encoders.pack[6] &&
         lane.encoders.pack[12] && lane.encoders.plain_d1 &&
         lane.encoders.plain_d100 && lane.encoders.plain_u8_d1 &&
         lane.encoders.plain_u8_d100 && lane.encoders.plain_u16_i32);
  PCHECK(lane.ledger.generated_bytes > 0 && lane.ledger.generated_hash != 0);

  aigen_parquet_write_spec spec = {
      scalar_path, rows, ship, qty, disc, price, 2048u,
      AIGEN_PARQUET_WRITE_SHIP | AIGEN_PARQUET_WRITE_QTY |
          AIGEN_PARQUET_WRITE_DISC,
      1, AIGEN_PARQUET_WRITE_CODEC_POLICY_PER_COLUMN,
      AIGEN_PARQUET_WRITE_PRICE, 96};
  aigen_parquet_write_stats stats_scalar, stats_jit;
  PCHECK(aigen_parquet_write_q6(&spec, &stats_scalar, error, sizeof error));
  PCHECK(stats_scalar.jit_pack_chunks == 0 &&
         stats_scalar.jit_plain_chunks == 0);
  spec.path = jit_path;
  PCHECK(aigen_parquet_write_q6_encoders(&spec, &lane.encoders, &stats_jit,
                                         error, sizeof error));
  PCHECK(stats_jit.jit_pack_chunks == 6 && stats_jit.jit_plain_chunks == 2);
  PCHECK(stats_jit.bytes == stats_scalar.bytes);
  PCHECK(files_equal(scalar_path, jit_path));
  unlink(jit_path);

  spec.path = jit_path;
  spec.dictionary_mask = 0;
  spec.codec = 0;
  spec.codec_policy = AIGEN_PARQUET_WRITE_CODEC_POLICY_UNIFORM;
  spec.snappy_mask = 0;
  PCHECK(aigen_parquet_write_q6(&spec, &stats_scalar, error, sizeof error));
  PCHECK(files_equal(scalar_path, jit_path) == 0);
  spec.path = scalar_path;
  PCHECK(aigen_parquet_write_q6(&spec, &stats_scalar, error, sizeof error));
  PCHECK(stats_scalar.jit_pack_chunks == 0 &&
         stats_scalar.jit_plain_chunks == 0);
  spec.path = jit_path;
  PCHECK(aigen_parquet_write_q6_encoders(&spec, &lane.encoders, &stats_jit,
                                         error, sizeof error));
  PCHECK(stats_jit.jit_pack_chunks == 0 && stats_jit.jit_plain_chunks == 8);
  PCHECK(stats_jit.bytes == stats_scalar.bytes);
  PCHECK(files_equal(scalar_path, jit_path));
  PCHECK(aigen_parquet_write_lane_release(&lane, error, sizeof error));
  unlink(scalar_path);
  unlink(jit_path);
  free(ship);
  free(qty);
  free(disc);
  free(price);
  puts("parquet write kernel tests passed");
  return 0;
}
