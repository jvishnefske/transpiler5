/* The dlopen host's function pointers for c-abi-exports-mixed-case-host.c, named exactly like the
   library's C functions so the shared driver compiles unchanged in both
   legs. Declared in this header so every #include of the host stays at
   the top of the file; the host fills them from dlsym before the driver
   runs. */
#pragma once
#include "c-abi-exports-mixed-case-types.h"

static int (*SPX_add)(int, int);
static unsigned (*SPX_crcStep)(unsigned, unsigned char);
static long long (*spxWiden)(int, int);
static double (*SPX_blend)(double, float);
static int (*SPX_mix8)(int, int, int, int, int, int, int, int);
static int (*plain_add)(int, int);
static int (*SPX_pair_sum)(spx_pair *);
static void (*SPX_pair_scale)(spx_pair *, int);
