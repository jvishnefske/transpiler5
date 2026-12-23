// Sonar-clean twin (c:S995 asks for a never-written pointee to be const):
// `can_take_byte` takes its bundle as a pointer to const here, and
// emitrust-ast-probe's `mutable-bundle-predicate` case drops that const in the parsed
// AST, giving the mutable bundle pointer this input pins, before the importer
// runs (tools/emitrust-ast-probe/EndToEndCases.cpp).
#include <stddef.h>
#include <stdint.h>

typedef struct {
  uint8_t *buf;
  size_t buf_size;
  size_t *output_size;
} output_info;

static int can_take_byte(const output_info *oi);
static void add_tag_bit(int *st, output_info *oi, uint8_t tag);
static void push_bits(int *st, uint8_t count, uint8_t bits, output_info *oi);

static void push_bits(int *st, uint8_t count, uint8_t bits, output_info *oi) {
  for (uint8_t i = 0; i < count; i++) {
    if (*oi->output_size < oi->buf_size) {
      oi->buf[(*oi->output_size)++] = (uint8_t)(bits + i + (uint8_t)*st);
    }
  }
  *st += 1;
}
static void add_tag_bit(int *st, output_info *oi, uint8_t tag) {
  push_bits(st, 2, tag, oi);
}
static int can_take_byte(const output_info *oi) {
  return *oi->output_size < oi->buf_size;
}
static int yield_lit(int *st, output_info *oi, uint8_t c) {
  if (can_take_byte(oi)) {
    add_tag_bit(st, oi, c);
    return 1;
  }
  return 0;
}
static void poll(uint8_t *out_buf, size_t out_buf_size, size_t *output_size,
                 int seed) {
  int st = seed;
  output_info oi;
  oi.buf = out_buf;
  oi.buf_size = out_buf_size;
  oi.output_size = output_size;
  for (int i = 0; i < 40; i++) {
    if (!yield_lit(&st, &oi, (uint8_t)(seed + i * 5))) { break; }
  }
}
int main(int argc, char **argv) {
  uint8_t buf[24];
  size_t n = 0;
  poll(buf, sizeof(buf), &n, argc);
  return (int)n;
}
