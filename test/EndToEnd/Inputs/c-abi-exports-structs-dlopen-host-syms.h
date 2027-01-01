/* The dlopen host's function pointers for c-abi-exports-structs-dlopen-host.c, named exactly like the
   library's C functions so the shared driver compiles unchanged in both
   legs. Declared in this header so every #include of the host stays at
   the top of the file; the host fills them from dlsym before the driver
   runs. */
#pragma once
#include "c-abi-exports-structs-dlopen-types.h"

static vec2 (*vec_add)(vec2, vec2);
static float (*vec_dot)(vec2, vec2);
static double (*wide_mix)(struct wide, int);
static struct big (*big_shift)(struct big, int);
static int (*big_sum)(struct big);
static int (*mix_after)(int, vec2, int, double, vec2, int);
static int (*tflac_validate)(struct tflac *, int);
static unsigned (*tflac_peek)(struct tflac *);
static float (*span_width)(struct span *);
