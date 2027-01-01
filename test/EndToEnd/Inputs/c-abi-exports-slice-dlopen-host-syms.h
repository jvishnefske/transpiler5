/* The dlopen host's function pointers for c-abi-exports-slice-dlopen-host.c, named exactly like the
   library's C functions so the shared driver compiles unchanged in both
   legs. Declared in this header so every #include of the host stays at
   the top of the file; the host fills them from dlsym before the driver
   runs. */
#pragma once

static unsigned (*hdr_bitrate)(const unsigned char *);
static int (*byte_pick)(const unsigned char *, int);
static int (*lead_scalar)(int, const unsigned char *);
static unsigned (*bump_read)(const unsigned char *);
