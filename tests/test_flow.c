#include "flow_fixture.h"
#include <unistd.h>

static void put_le(unsigned char *p, uint64_t n, unsigned bytes) {
  for (unsigned i = 0; i < bytes; ++i)
    p[i] = (unsigned char)(n >> (i * 8));
}
static void loader_gate(void) {
  unsigned char image[513] = {0};
  memcpy(image, "AIGFLOW1", 8);
  put_le(image + 8, 1, 4);
  put_le(image + 12, 7, 4);
  put_le(image + 16, 1, 8);
  unsigned end = 128;
  for (unsigned c = 0; c < 7; ++c) {
    end = (end + 63) & ~63u;
    put_le(image + 24 + c * 8, end, 8);
    end += aigen_flow_width[c];
  }
  CHECK(end == sizeof image);
  char path[512];
  const char *tmp = getenv("TMPDIR");
  snprintf(path, sizeof path, "%s/aigen-flow-XXXXXX", tmp ? tmp : "/tmp");
  int fd = mkstemp(path);
  CHECK(fd >= 0);
  FILE *f = fdopen(fd, "wb");
  CHECK(f);
  CHECK(fwrite(image, 1, sizeof image, f) == sizeof image);
  CHECK(!fclose(f));
  char error[256];
  aigen_flow_data loaded;
  CHECK(aigen_flow_load(path, &loaded, error, sizeof error));
  CHECK(loaded.rows == 1);
  aigen_flow_close(&loaded);
  const unsigned corrupt[] = {0, 8, 12, 24, 80, 512};
  for (unsigned i = 0; i < sizeof corrupt / sizeof *corrupt; ++i) {
    image[corrupt[i]] = 255;
    f = fopen(path, "wb");
    CHECK(f);
    CHECK(fwrite(image, 1, sizeof image, f) == sizeof image);
    CHECK(!fclose(f));
    CHECK(!aigen_flow_load(path, &loaded, error, sizeof error));
    image[corrupt[i]] = 0;
    /* Restore the original immutable header after the previous mutation. */
    memcpy(image, "AIGFLOW1", 8);
    put_le(image + 8, 1, 4);
    put_le(image + 12, 7, 4);
    put_le(image + 24, 128, 8);
  }
}
int main(void) {
  char error[256];
  aigen_flow_data d = fixture(7);
  aigen_flow_plan p = aigen_flow_q1();
  CHECK(aigen_flow_admit(&p, &d, error, sizeof error));
  aigen_flow_result r = aigen_flow_reference(&d, &p);
  CHECK(r.sum[0][5] == 2 && r.sum[5][5] == 0 && r.sum[0][0] == 8);
  CHECK(r.mean[0][0] == 4 && r.mean[5][0] == 0);
  aigen_flow_plan invalid = p;
  invalid.node[6].b = 6;
  CHECK(!aigen_flow_admit(&invalid, &d, error, sizeof error));
  invalid = p;
  invalid.node[5].value = 0;
  CHECK(!aigen_flow_admit(&invalid, &d, error, sizeof error));
  invalid = p;
  invalid.group_domain[1] = 1;
  CHECK(!aigen_flow_admit(&invalid, &d, error, sizeof error));
  invalid = p;
  invalid.mean[0].scale = 0;
  CHECK(!aigen_flow_admit(&invalid, &d, error, sizeof error));
  invalid = p;
  invalid.node[5].value = UINT64_MAX;
  CHECK(!aigen_flow_admit(&invalid, &d, error, sizeof error));
  uint64_t rows = d.rows;
  d.rows = UINT64_MAX;
  CHECK(!aigen_flow_admit(&p, &d, error, sizeof error));
  d.rows = rows;
  ((uint8_t *)d.column[5])[0] = 3;
  CHECK(!aigen_flow_measure(&d, error, sizeof error));
  fixture_close(&d);
  loader_gate();
  puts("flow C: exact grouped reductions/means, DAG/domain/overflow admission "
       "and file validation");
  return 0;
}
