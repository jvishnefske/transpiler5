/* Library TU (no main, external linkage): the null-compared context
   pointer demotes to the FR-86 DECOMPOSED slice-of-struct
   representation — tinycrypt ctr_prng's tc_ctr_prng_uninstantiate,
   verbatim: the u32 nested `ctx->key.words` memset (line 275) and the
   byte `ctx->V` memset (line 276), both with sizeof counts. */

#include <string.h>

struct K {
  unsigned int words[44];
};
struct P {
  struct K key;
  unsigned char V[16];
  unsigned int reseedCount;
};

void uninst(struct P *ctx) {
  if (0 != ctx) {
    /* subscript-at-cursor -> member -> member -> mut u32 slice ->
       word-fill image; sizeof count 44*4 = 176 stays the byte count. */
    memset(ctx->key.words, 0x00, sizeof ctx->key.words);
    /* The byte member of the same decomposed root: u8 image. */
    memset(ctx->V, 0x00, sizeof ctx->V);
    ctx->reseedCount = 0u;
  }
}
