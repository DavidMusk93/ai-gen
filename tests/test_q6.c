#include "aigen_q6.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "Q6 check failed line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static void put(unsigned char *p, uint64_t value, unsigned n) {
  for (unsigned i = 0; i < n; ++i) p[i] = (unsigned char)(value >> (8 * i));
}
static void write_input(const char *path, int invalid) {
  unsigned char bytes[260] = {0};
  memcpy(bytes, "AIGQ6V1\0", 8); put(bytes + 8, 1, 4); put(bytes + 12, 4, 4);
  put(bytes + 16, 1, 8);
  for (unsigned c = 0; c < 4; ++c) put(bytes + 24 + 8 * c, 64 + 64 * c, 8);
  put(bytes + 64, 8766, 2); bytes[128] = 23; bytes[192] = 5; put(bytes + 256, 7, 4);
  if (invalid == 1) put(bytes + 24, 65, 8);
  if (invalid == 2) bytes[192] = 101;
  if (invalid == 3) put(bytes + 16, UINT64_MAX, 8);
  if (invalid == 4) bytes[56] = 1;
  FILE *f = fopen(path, "wb"); CHECK(f);
  CHECK(fwrite(bytes, 1, invalid == 5 ? 259 : 260, f) == (invalid == 5 ? 259u : 260u));
  CHECK(!fclose(f));
}
int main(void) {
  aigen_q6_plan p = aigen_q6_default_plan();
  CHECK(aigen_q6_admit(&p, 0));
  uint64_t limit = UINT64_MAX / ((uint64_t)UINT32_MAX * p.discount_hi);
  CHECK(aigen_q6_admit(&p, limit)); CHECK(!aigen_q6_admit(&p, limit + 1));
  p.discount_hi = 101; CHECK(!aigen_q6_admit(&p, 0)); p = aigen_q6_default_plan();
  uint16_t date[] = {8766, 8766, 9131, 9130, 8765, 8766, 9129};
  uint8_t qty[] = {23, 24, 23, 23, 22, 21, 23}, disc[] = {5, 5, 7, 7, 6, 4, 6};
  uint32_t price[] = {1, 2, 3, 4, 5, 6, 7};
  aigen_q6_data d = {7, date, qty, disc, price, NULL};
  aigen_q6_result r = aigen_q6_reference(&d, &p); CHECK(r.revenue == 75 && r.count == 3);
  char path[] = "/tmp/aigen-q6-test-XXXXXX", err[256];
  int fd = mkstemp(path); CHECK(fd >= 0); close(fd);
  for (int invalid = 0; invalid <= 5; ++invalid) {
    write_input(path, invalid); int ok = aigen_q6_load(path, &d, err, sizeof err);
    CHECK(ok == !invalid);
    if (ok) { r = aigen_q6_reference(&d, &p); CHECK(r.revenue == 35 && r.count == 1); }
    aigen_q6_close(&d);
  }
  unlink(path); puts("Q6 loader, decimal boundaries and overflow admission: pass"); return 0;
}
