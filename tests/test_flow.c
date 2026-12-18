#include "flow_fixture.h"
#include <unistd.h>

static void put_le(unsigned char *p, uint64_t n, unsigned bytes) {
  for (unsigned i = 0; i < bytes; ++i)
    p[i] = (unsigned char)(n >> (i * 8));
}
static void write_image(const char *path, const unsigned char *image,
                        size_t size) {
  FILE *f = fopen(path, "wb");
  CHECK(f);
  CHECK(fwrite(image, 1, size, f) == size);
  CHECK(!fclose(f));
}
static void loader_gate(void) {
  static const aigen_flow_allocator modes[] = {
      FLOW_ALLOC_AUTO,           FLOW_ALLOC_FREAD_ALIGN64,
      FLOW_ALLOC_MMAP_READONLY,  FLOW_ALLOC_MMAP_STAGING_ALIGN64,
      FLOW_ALLOC_FREAD_HUGEPAGE, FLOW_ALLOC_MMAP_STAGING_HUGEPAGE,
      FLOW_ALLOC_BUDDY};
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
  image[128] = 10471 & 255;
  image[129] = (10471 >> 8) & 255;
  unsigned char corrupt_image[sizeof image];
  char path[512];
  const char *tmp = getenv("TMPDIR");
  snprintf(path, sizeof path, "%s/aigen-flow-XXXXXX", tmp ? tmp : "/tmp");
  int fd = mkstemp(path);
  CHECK(fd >= 0);
  close(fd);
  char error[256];
  aigen_flow_data loaded;
  for (unsigned m = 0; m < sizeof modes / sizeof *modes; ++m) {
    write_image(path, image, sizeof image);
    CHECK(aigen_flow_load_mode(path, &loaded, modes[m], error, sizeof error));
    CHECK(loaded.rows == 1 && loaded.allocator != FLOW_ALLOC_AUTO);
    CHECK(aigen_flow_value(&loaded, 0, 0) == 10471);
    aigen_flow_close(&loaded);
    CHECK(loaded.rows == 0 && loaded.allocation == NULL);
  }
  const unsigned corrupt[] = {0, 8, 12, 24, 80, 512};
  for (unsigned i = 0; i < sizeof corrupt / sizeof *corrupt; ++i) {
    memcpy(corrupt_image, image, sizeof image);
    corrupt_image[corrupt[i]] = 255;
    write_image(path, corrupt_image, sizeof corrupt_image);
    for (unsigned m = 0; m < sizeof modes / sizeof *modes; ++m)
      CHECK(
          !aigen_flow_load_mode(path, &loaded, modes[m], error, sizeof error));
  }
  write_image(path, image, sizeof image - 1);
  for (unsigned m = 0; m < sizeof modes / sizeof *modes; ++m)
    CHECK(!aigen_flow_load_mode(path, &loaded, modes[m], error, sizeof error));
  write_image(path, image, sizeof image);
  FILE *f = fopen(path, "ab");
  CHECK(f);
  CHECK(fputc(0, f) == 0 && !fclose(f));
  for (unsigned m = 0; m < sizeof modes / sizeof *modes; ++m)
    CHECK(!aigen_flow_load_mode(path, &loaded, modes[m], error, sizeof error));
  CHECK(!aigen_flow_load_mode(path, &loaded, (aigen_flow_allocator)99, error,
                              sizeof error));
  CHECK(unlink(path) == 0);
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
