typedef unsigned char uint8_t;
void sink_decl(const uint8_t *p, unsigned int n);
void caller(void) {
  sink_decl(0, 0u);
}
