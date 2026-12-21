#include <stddef.h>
#include <stdint.h>
typedef struct { uint8_t *buf; size_t buf_size; size_t *output_size; } oi_t;
static void put(oi_t *oi, uint8_t b) {
  if (*oi->output_size < oi->buf_size) { oi->buf[(*oi->output_size)++] = b; }
}
static void run(oi_t *a, oi_t *b, int n) {
  int i;
  for (i = 0; i < n; i++) { put(a, (uint8_t)i); put(b, (uint8_t)(i * 2)); }
}
static void drive(uint8_t *p, size_t pn, size_t *po,
                  uint8_t *q, size_t qn, size_t *qo, int n) {
  oi_t x; x.buf = p; x.buf_size = pn; x.output_size = po;
  oi_t y; y.buf = q; y.buf_size = qn; y.output_size = qo;
  run(&x, &y, n);
}
int main(int argc, char **argv) {
  uint8_t a[6];
  uint8_t b[6];
  size_t na = 0;
  size_t nb = 0;
  drive(a, sizeof(a), &na, b, sizeof(b), &nb, argc + 2);
  return (int)(na + nb);
}
