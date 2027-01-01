#include <string.h>

struct K {
  unsigned int words[8];
};
struct C {
  unsigned char V[16];
  unsigned char W[16];
  struct K key;
  unsigned int n;
};
struct T {
  char name[8];
  unsigned int n;
};
struct Inner {
  unsigned char iv[8];
  unsigned int t;
};
struct Outer {
  struct Inner in;
  unsigned int n;
};

static void touch(struct C *c, unsigned int k) {
  /* ARROW root: memset over the whole ui8 member array. */
  memset(c->V, 0xff, sizeof c->V);
  /* OFFSET cursor, runtime PURE index (a parameter read): the FR-86
     cursor form as a REGION — member place at the cast-to-i64 index. */
  memset(&c->V[k], 0xAB, 4);
  /* u32 NESTED member array as memset destination, zero fill, sizeof
     count — the ctr_prng shape: word image, byte count stays i64. */
  memset(c->key.words, 0x00, sizeof c->key.words);
  /* u32 NONZERO fill: the word MUST be the replicated byte
     0xAB * 0x01010101 = 0xABABABAB (a hand-picked word is exactly the
     miscompile the spike's byte-diff caught). Partial count 8 fills
     two words. */
  memset(c->key.words, 0xAB, 8);
  /* SAME (root, field-path) memcpy: one mutable member borrow, both
     cursors, `copy_within` (u8 image — the region is ui8). */
  memcpy(c->V, c->V + 8, 8);
  /* DISJOINT sibling fields: the legal two-borrow form (mut dst,
     shared src), u8 helper. Both member places resolve at argument
     time; the two borrows are created back to back before the call. */
  memcpy(c->W, c->V, sizeof c->W);
  /* Overlapping same-field memmove: the same copy_within lowering is
     exactly memmove's semantics; dst cursor is the runtime index. */
  memmove(&c->W[k], c->W, 8);
}

int main(void) {
  struct C c;
  struct T t;
  struct Outer o;
  /* DOT root over the local struct. */
  memset(c.V, 0, sizeof c.V);
  /* An i8 (char) member array keeps the historical i8 helper: the u8
     image is selected by the region element, never blanket-applied. */
  memset(t.name, 'x', 3);
  /* NESTED dot chain: two member projections, then the slice. */
  memset(o.in.iv, 1, sizeof o.in.iv);
  t.n = 0u;
  o.n = 0u;
  c.n = 0u;
  touch(&c, 2u);
  /* memcmp in VALUE position: both borrows shared, sibling fields. */
  return memcmp(c.V, c.W, 8) & 1;
}
