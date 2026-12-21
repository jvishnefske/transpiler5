#include <stdio.h>
#include <string.h>

/* 4 + 4 + 8 == 16 == sizeof: padding-free, so every byte of the image has
   a determinate value. */
struct Pair {
  int a;
  int b;
  double c;
};

static void ph(const unsigned char *p, int n) {
  int i;
  for (i = 0; i < n; i++)
    printf("%02x", p[i]);
}

void copy_int(int x) {
  unsigned char raw[4];
  memcpy(raw, &x, sizeof(x));
  ph(raw, sizeof(raw));
}

void copy_pair(int a) {
  struct Pair p;
  unsigned char raw[16];
  p.a = a;
  p.b = 3;
  p.c = 2.5;
  memcpy(raw, &p, sizeof(p));
  ph(raw, sizeof(raw));
}

void copy_window(int x) {
  unsigned char w[16];
  int i;
  for (i = 0; i < 16; i++)
    w[i] = 0;
  memcpy(w + 8, &x, sizeof(x));
  ph(w, 16);
}
