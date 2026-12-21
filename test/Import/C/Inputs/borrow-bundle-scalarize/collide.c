#include <stddef.h>
#include <stdint.h>
typedef struct { uint8_t *buf; size_t buf_size; size_t *output_size; } oi_t;
static void sink(oi_t *oi, uint8_t b) {
  size_t oi_buf = 3;
  oi_buf = oi_buf + b;
  if (*oi->output_size + oi_buf < oi->buf_size) {
    oi->buf[(*oi->output_size)++] = b;
  }
}
static void drive(uint8_t *p, size_t n, size_t *o, int seed) {
  oi_t oi;
  oi.buf = p;
  oi.buf_size = n;
  oi.output_size = o;
  sink(&oi, (uint8_t)seed);
}
int main(int argc, char **argv) {
  uint8_t b[8];
  size_t n = 0;
  drive(b, sizeof(b), &n, argc);
  return (int)n;
}
