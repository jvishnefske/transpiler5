/* The dlopen host's function pointers for c-abi-exports-actor-host.c, named exactly like the
   library's C functions so the shared driver compiles unchanged in both
   legs. Declared in this header so every #include of the host stays at
   the top of the file; the host fills them from dlsym before the driver
   runs. */
#pragma once

static unsigned short (*encode)(int);
static int (*acc_add)(int);
static int (*acc_get)(void);
