/* The dlopen host's function pointers for c-abi-exports-unaccessed-host.c, named exactly like the
   library's C functions so the shared driver compiles unchanged in both
   legs. Declared in this header so every #include of the host stays at
   the top of the file; the host fills them from dlsym before the driver
   runs. */
#pragma once
#include "c-abi-exports-unaccessed-types.h"

static void (*initialize_hash_function)(spx_ctx *);
static int (*untouched)(const unsigned char *);
static int (*trail)(unsigned char *, int);
static int (*lead)(int, unsigned char *);
