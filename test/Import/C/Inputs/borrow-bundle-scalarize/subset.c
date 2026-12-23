// Sonar-clean twin (c:S995 asks for a never-written pointee to be const):
// `probe` takes its bundle as a pointer to const here, and
// emitrust-ast-probe's `mutable-subset-probe` case drops that const in the parsed
// AST, giving the mutable bundle pointer this input pins, before the importer
// runs (tools/emitrust-ast-probe/EndToEndCases.cpp).
#include <stddef.h>
#include <stdint.h>
typedef struct { uint8_t *buf; size_t buf_size; size_t *output_size; } oi_t;
static int probe(const oi_t *oi) { return *oi->output_size < 8; }
static void write(oi_t *oi, uint8_t b) {
  if (*oi->output_size < oi->buf_size) { oi->buf[(*oi->output_size)++] = b; }
}
static void fwd(oi_t *oi, uint8_t b) {
  if (probe(oi)) { write(oi, b); }
}
static void drive(uint8_t *p, size_t n, size_t *o, int seed) {
  oi_t oi;
  oi.buf = p;
  oi.buf_size = n;
  oi.output_size = o;
  for (int i = 0; i < 4; i++) { fwd(&oi, (uint8_t)(seed + i)); }
}
int main(int argc, char **argv) {
  uint8_t b[8];
  size_t n = 0;
  drive(b, sizeof(b), &n, argc);
  return (int)n;
}
