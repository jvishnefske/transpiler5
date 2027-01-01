// RUN: not emitrust-import-c %S/Inputs/stdio-file-invalid/seek.c 2>&1 | FileCheck %s --check-prefix=FSEEK
// RUN: not emitrust-import-c %S/Inputs/stdio-file-invalid/tell.c 2>&1 | FileCheck %s --check-prefix=FTELL
// RUN: not emitrust-import-c %S/Inputs/stdio-file-invalid/rewindcase.c 2>&1 | FileCheck %s --check-prefix=REWIND
// RUN: not emitrust-import-c %S/Inputs/stdio-file-invalid/mode-append.c 2>&1 | FileCheck %s --check-prefix=MODEA
// RUN: not emitrust-import-c %S/Inputs/stdio-file-invalid/fprintf-stream.c 2>&1 | FileCheck %s --check-prefix=FPRINTF
// RUN: not emitrust-import-c %S/Inputs/stdio-file-invalid/fread-wide.c 2>&1 | FileCheck %s --check-prefix=FREADN
// RUN: not emitrust-import-c %S/Inputs/stdio-file-invalid/fwrite-wide.c 2>&1 | FileCheck %s --check-prefix=FWRITEN
// RUN: not emitrust-import-c %S/Inputs/stdio-file-invalid/escape.c 2>&1 | FileCheck %s --check-prefix=ESCAPE
// RUN: not emitrust-import-c %S/Inputs/stdio-file-invalid/struct-member.c 2>&1 | FileCheck %s --check-prefix=STRUCTFILE
// RUN: not emitrust-import-c %S/Inputs/stdio-file-invalid/global-file.c 2>&1 | FileCheck %s --check-prefix=GLOBALFILE
// RUN: not emitrust-import-c %S/Inputs/stdio-file-invalid/array-file.c 2>&1 | FileCheck %s --check-prefix=ARRAYFILE

// C99-48 (00187) rejections: the FILE* slice covers exactly sequential
// byte-wise I/O on an owned, function-local handle opened with mode "r"
// or "w". Everything else stays a located rejection:
//   - file positioning (fseek/ftell/rewind);
//   - fopen modes other than "r"/"w" (e.g. "a");
//   - fprintf to a real FILE* stream variable (the only accepted fprintf
//     remains the devirtualized stdout-swallow form);
//   - fread/fwrite with element size != 1 (byte-wise only);
//   - a FILE* crossing into a user-defined function (no escapes, v1);
//   - FILE* stored anywhere but a function-local variable (struct
//     member, global, array).
// The wordings pinned below are authored by this RED phase and are
// binding on GREEN.

// Input file Inputs/stdio-file-invalid/seek.c.
// FSEEK: seek.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: file positioning 'fseek' (FILE* streams are sequential-only)

// Input file Inputs/stdio-file-invalid/tell.c.
// FTELL: tell.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: file positioning 'ftell' (FILE* streams are sequential-only)

// Input file Inputs/stdio-file-invalid/rewindcase.c.
// REWIND: rewindcase.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: file positioning 'rewind' (FILE* streams are sequential-only)

// Input file Inputs/stdio-file-invalid/mode-append.c.
// MODEA: mode-append.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: fopen mode "a" (only "r" and "w" are supported)

// Input file Inputs/stdio-file-invalid/fprintf-stream.c.
// FPRINTF: fprintf-stream.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: fprintf to a FILE* stream (only the devirtualized stdout form is supported)

// Input file Inputs/stdio-file-invalid/fread-wide.c.
// FREADN: fread-wide.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: fread element size other than 1 (FILE* I/O is byte-wise)

// Input file Inputs/stdio-file-invalid/fwrite-wide.c.
// FWRITEN: fwrite-wide.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: fwrite element size other than 1 (FILE* I/O is byte-wise)

// Input file Inputs/stdio-file-invalid/escape.c.
// ESCAPE: escape.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: FILE* cannot cross a user-defined function boundary

// Input file Inputs/stdio-file-invalid/struct-member.c.
// STRUCTFILE: struct-member.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: FILE* is only supported as a function-local variable

// Input file Inputs/stdio-file-invalid/global-file.c.
// GLOBALFILE: global-file.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: FILE* is only supported as a function-local variable

// Input file Inputs/stdio-file-invalid/array-file.c.
// ARRAYFILE: array-file.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: FILE* is only supported as a function-local variable
