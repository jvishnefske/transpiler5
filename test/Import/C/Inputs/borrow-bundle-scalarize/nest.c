#include <stddef.h>
#include <stdint.h>
typedef struct { uint8_t *buf; size_t buf_size; size_t *output_size; } oi_t;
static void put(oi_t *oi, uint8_t b) {
  if (*oi->output_size < oi->buf_size) { oi->buf[(*oi->output_size)++] = b; }
}
static void mid(oi_t *oi, uint8_t *alt, size_t altn, size_t *alto, uint8_t b) {
  oi_t inner;
  inner.buf = alt;
  inner.buf_size = altn;
  inner.output_size = alto;
  put(&inner, (uint8_t)(b + 1));
  put(oi, b);
}
static void drive(uint8_t *p, size_t n, size_t *o, uint8_t *q, size_t qn,
                  size_t *qo, int seed) {
  oi_t oi;
  oi.buf = p;
  oi.buf_size = n;
  oi.output_size = o;
  int i;
  for (i = 0; i < 4; i++) { mid(&oi, q, qn, qo, (uint8_t)(seed + i)); }
}
int main(int argc, char **argv) {
  uint8_t a[8];
  uint8_t b[8];
  size_t na = 0;
  size_t nb = 0;
  drive(a, sizeof(a), &na, b, sizeof(b), &nb, argc);
  return (int)(na + nb);
}
