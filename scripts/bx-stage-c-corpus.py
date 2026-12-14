#!/usr/bin/env python3
"""bx-stage-c-corpus: stage zlib and bzip2 as C++ translation units.

INTENT.  The owner's question was how much REAL C the bx subset reaches, and
charybdis (the Scylla work) measured exactly two projects: bzip2 1.0.8 and
zlib 1.3.2.  emitrust-bx reads C++, so each library .c file is copied to a
.cpp of the same name next to its headers; clang compiles all 23 of them as
C++17 unchanged.  bx-census.py then takes the staged files through --files
and the same per-function attribution it uses everywhere (CLAUDE.md section
3: functions, with transitive callees, never events).

Nothing here is a build: the staged tree is DATA for `clang++ -fsyntax-only`.
Only the library files are staged (not the command-line programs' test
drivers, the examples, or the platform glue), so the measurement is about the
codec, as charybdis' was.

    nix develop -c python3 scripts/bx-stage-c-corpus.py \\
        --zlib  $ZLIB_SRC --bzip2 $BZIP2_SRC --out /tmp/corpus-c
    nix develop -c python3 scripts/bx-census.py --bx tools/emitrust-bx/emitrust-bx.py \\
        --out /tmp/census-c -j 4 --files /tmp/corpus-c/zlib/*.cpp /tmp/corpus-c/bzip2/*.cpp
"""

import argparse
import glob
import os
import shutil
import sys
import tempfile

# the library translation units of zlib 1.3.2 and bzip2 1.0.8 (bzip2.c is the
# command-line tool: it is the one place real error handling lives)
ZLIB = (
    "adler32 compress crc32 deflate gzclose gzlib gzread gzwrite infback "
    "inffast inflate inftrees trees uncompr zutil"
).split()
BZIP2 = "blocksort bzlib compress crctable decompress huffman randtable bzip2".split()


def inside_roots(value):
    """Resolve the command-line path ``value``; refuse it (SystemExit) unless
    it stays inside this checkout, the working directory or the temporary
    directory."""
    real = os.path.realpath(value)
    here = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))
    for root in (here, os.getcwd(), tempfile.gettempdir()):
        root = os.path.realpath(root)
        if os.path.commonpath([real, root]) == root:
            return real
    raise SystemExit("error: %r resolves outside the allowed roots" % value)


def stage(src, out, names):
    """Copy ``src``'s headers and ``names``.c (as .cpp) into ``out``;
    returns the staged .cpp paths.  Raises FileNotFoundError for a missing
    library file (a wrong source tree must not stage silently half a corpus)."""
    os.makedirs(out, exist_ok=True)
    for h in glob.glob(os.path.join(src, "*.h")):
        shutil.copyfile(h, os.path.join(out, os.path.basename(h)))
    staged = []
    for n in names:
        dst = os.path.join(out, n + ".cpp")
        shutil.copyfile(os.path.join(src, n + ".c"), dst)
        os.chmod(dst, 0o640)
        staged.append(dst)
    return staged


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--zlib", required=True, help="a zlib 1.3.2 source tree")
    ap.add_argument("--bzip2", required=True, help="a bzip2 1.0.8 source tree")
    ap.add_argument("--out", required=True, help="an empty directory to stage into")
    a = ap.parse_args(argv)
    out = inside_roots(a.out)
    if os.path.exists(out) and os.listdir(out):
        ap.error("--out %s is not empty" % a.out)
    files = stage(inside_roots(a.zlib), os.path.join(out, "zlib"), ZLIB)
    files += stage(inside_roots(a.bzip2), os.path.join(out, "bzip2"), BZIP2)
    for f in files:
        print(f)
    return 0


if __name__ == "__main__":
    sys.exit(main())
