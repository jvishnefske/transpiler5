/* The dlopen host's function pointers for c-abi-exports-dlopen-host.c, named exactly like the
   library's C functions so the shared driver compiles unchanged in both
   legs. Declared in this header so every #include of the host stays at
   the top of the file; the host fills them from dlsym before the driver
   runs. */
#pragma once

static int (*scale)(int, int);
static unsigned (*crc_step)(unsigned, unsigned char);
static long long (*widen)(int, int);
static double (*blend)(double, float);
static int (*mix6)(int, int, int, int, int, int);
static int (*mix8)(int, int, int, int, int, int, int, int);
static double (*mixfd)(int, double, int, float, int);
