#include <stdio.h>

static void ph(const unsigned char *p, int n) {
  int i;
  for (i = 0; i < n; i++)
    printf("%02x", p[i]);
}

static void zap(unsigned char *p, int n) {
  for (int i = 0; i < n; i++)
    p[i] = 0xaa;
}

/* Capability D: `char[4]` is `[i8; 4]` and the callee wants `&[u8]`. */
void view_decay(int s) {
  char raw[4];
  raw[0] = (char)s;
  raw[1] = 1;
  raw[2] = 2;
  raw[3] = 3;
  ph((const unsigned char *)raw, sizeof(raw));
}

/* Capability E: the SAME program with the `&arr` spelling. It must lower
   identically -- in C the two denote the same address. */
void view_addr(int s) {
  char raw[4];
  raw[0] = (char)s;
  raw[1] = 1;
  raw[2] = 2;
  raw[3] = 3;
  ph((const unsigned char *)&raw, sizeof(raw));
}

/* An array already in the u8 domain: `&arr` joins the decay spelling's
   lowering and NO copy is made. A needless copy here would change what a
   mutating callee writes through. */
void view_u8_addr(int s) {
  unsigned char raw[4];
  raw[0] = (unsigned char)s;
  raw[1] = 1;
  raw[2] = 2;
  raw[3] = 3;
  ph((const unsigned char *)&raw, sizeof(raw));
}

/* The write-back. `zap` takes `&mut [u8]`, so the mutated image must be
   cast back into `raw` -- the exact inverse of the copy-in -- before the
   program reads `raw` again. */
void view_writeback(int s) {
  char raw[4];
  raw[0] = (char)s;
  raw[1] = 1;
  raw[2] = 2;
  raw[3] = 3;
  zap((unsigned char *)raw, sizeof(raw));
  printf("%d\n", (int)raw[0]);
}
