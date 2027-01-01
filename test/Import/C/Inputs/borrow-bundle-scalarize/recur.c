#include <stddef.h>
#include <stdint.h>
typedef struct { uint8_t *buf; size_t buf_size; size_t *output_size; } oi_t;
static void rec(oi_t *oi, uint8_t b, int depth) {
  if (depth <= 0) { return; }
  if (*oi->output_size < oi->buf_size) { oi->buf[(*oi->output_size)++] = b; }
  rec(oi, (uint8_t)(b + 1), depth - 1);
}
static void drive(uint8_t *p, size_t n, size_t *o, int seed) {
  oi_t oi;
  oi.buf = p;
  oi.buf_size = n;
  oi.output_size = o;
  rec(&oi, (uint8_t)seed, 6);
}
int main(int argc, char **argv) {
  uint8_t b[4];
  size_t n = 0;
  drive(b, sizeof(b), &n, argc);
  return (int)n;
}
