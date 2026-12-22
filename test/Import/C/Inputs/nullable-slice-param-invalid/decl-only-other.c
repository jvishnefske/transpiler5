typedef unsigned char uint8_t;
void sink_decl(const uint8_t *p, unsigned int n);
void other_caller(void) {
  uint8_t buf[4];
  sink_decl(buf, 4u);
}
