// A mask that is not exactly one of glibc's twelve classifier bits has no
// measured Rust image, so the shape is NOT admitted -- even in boolean
// context. Written by hand because no <ctype.h> macro spells it.
extern const unsigned short **__ctype_b_loc(void);
int upper_or_lower(int c) {
  if ((*__ctype_b_loc())[c] & (256 | 512))
    return 1;
  return 0;
}
