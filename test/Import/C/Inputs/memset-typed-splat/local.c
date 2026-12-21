#include <string.h>
#include <stdint.h>

int main(void) {
  int16_t a[8];
  uint16_t b[8];
  int32_t q[4];
  unsigned int w[8];
  int64_t r[3];
  uint64_t u[2];
  /* i16 local, 0xFF fill, sizeof count: fill word 0xFFFF = -1i16. */
  memset(a, 0xFF, sizeof(a));
  /* i16 local, 0xAB (the non-symmetric proof byte): 0xABAB = -21589. */
  memset(a, 0xAB, sizeof(a));
  /* i16 local, zero fill, PARTIAL count 4 (two elements). */
  memset(a, 0x00, 4);
  /* u16 local: the unsigned image, 0xABAB = 43947u16. */
  memset(b, 0xAB, sizeof(b));
  /* i32 local: 0xABABABAB = -1414812757i32. */
  memset(q, 0xAB, sizeof(q));
  /* Local u32 array: FR-87's image now reachable from a local
     destination. */
  memset(w, 0xAB, sizeof(w));
  /* i64 local: 0xABAB..AB = -6076574518398440533i64. */
  memset(r, 0xAB, sizeof(r));
  /* u64 local, 0xFF: the EXACT all-ones bit pattern (u64::MAX). */
  memset(u, 0xFF, sizeof(u));
  return (int)(a[0] & 1) + (int)(b[0] & 1u) + (q[0] & 1) +
         (int)(w[0] & 1u) + (int)(r[0] & 1) + (int)(u[0] & 1u);
}
