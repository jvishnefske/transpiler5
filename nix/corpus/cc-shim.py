#!/usr/bin/env python3
"""emitrust CC shim -- drive a real project's build through the transpiler.

`emitrust-cc` is not a C compiler: it emits a Rust crate, not an object file,
and it does not link. So it cannot be `CC` literally for a project whose build
compiles to `.o` and then links. This shim is the equivalent: presented as
`CC` to an unmodified CMake/Make/autotools build, it intercepts every genuine
per-TU compile (`... -c foo.c -o foo.o`), runs `emitrust-cc` with the SAME
`-I/-isystem/-D/-std` flags the build chose, records the transpile verdict for
that TU as one JSONL line, and then SHADOW-COMPILES the TU with the real clang
so the build proceeds normally. A full per-TU transpile report over the whole
project falls out as a side effect of an ordinary build, and because the flags
are the build's own, PARSE_FAIL is near zero by construction (the same property
that made Track 5's 289-unit run credible).

Everything that is not a single-C-source `-c` compile -- link steps, `--version`
/ feature probes, CMake/autoconf try-compile scratch TUs -- is passed straight
through to the real compiler untouched, so configuration and linking behave
exactly as the project expects.

Environment (all set by the Nix derivation):
  EMITRUST_SHIM_REAL_CC      real C compiler to shadow-build with (clang)
  EMITRUST_SHIM_EMITRUST_CC  the emitrust-cc binary
  EMITRUST_SHIM_LOG          JSONL report path (appended, one line per TU)
  EMITRUST_SHIM_CRATES       optional dir to keep emitted crates (else TMPDIR)
  EMITRUST_RESOURCE_DIR      clang resource dir, so emitrust's libclang finds
                             the SAME builtin headers as the shadow compile
  EMITRUST_PATH_ROOTS        extra directories (os.pathsep-separated) that
                             source and response files may live under; the
                             working directory, the temporary directory and
                             /nix/store are always allowed

Every file the shim opens or hands on is resolved and required to stay under
those roots, and flags that make a compiler load or run another program
(plugins, a different linker or assembler search path) are refused rather than
forwarded; any other option must be on the FORWARDED_OPTIONS list. This file is
copied into the Nix store on its own (default.nix), so it carries its own copy
of that check instead of importing scripts/_safe_paths.
"""

import hashlib
import json
import os
import string
import subprocess
import sys
import tempfile
import time

# Real compiler to shadow-build with, so a REAL project build keeps progressing
# past each transpiled TU (make/cmake still get their .o and can link). Set it
# to "none" (or leave empty) for a pure file SWEEP, where there is no build to
# keep alive and emitrust-cc's own diagnostic is the only signal wanted.
REAL_CC = os.environ.get("EMITRUST_SHIM_REAL_CC", "none")
EMITRUST_CC = os.environ["EMITRUST_SHIM_EMITRUST_CC"]
LOG = os.environ["EMITRUST_SHIM_LOG"]
CRATES = os.environ.get("EMITRUST_SHIM_CRATES", "")

# CMake/autoconf emit throwaway probe TUs; their path always carries one of
# these markers. Transpiling them would pollute the per-TU tally with the
# build system's own feature checks, so they pass straight through.
PROBE_MARKERS = (
    "CMakeFiles/",
    "CMakeScratch",
    "CMakeTmp",
    "TryCompile",
    "conftest",
    "cmake.check_",
)


# Flags that make the compiler load code or run a program the build did not
# name as the compiler: a shim must not become a way to do either.
REFUSED_FLAGS = (
    "-fplugin",
    "-fpass-plugin",
    "-B",
    "--ld-path",
    "-fuse-ld",
    "-specs",
    "--specs",
    "-wrapper",
)


def allowed_roots():
    tmp = tempfile.gettempdir()
    roots = [os.getcwd(), tmp, "/nix/store"]
    if os.path.basename(tmp).startswith("nix-shell."):
        roots.append(os.path.dirname(tmp))  # `nix develop`'s TMPDIR is a subdir
    roots += [
        r for r in os.environ.get("EMITRUST_PATH_ROOTS", "").split(os.pathsep) if r
    ]
    return tuple(os.path.realpath(r) for r in roots)


def checked_path(value):
    """The resolved form of ``value``; exits unless it is under a root."""
    path = os.path.realpath(value)
    roots = allowed_roots()
    if not path.startswith(roots):
        sys.exit("cc-shim: %r is outside the allowed roots" % value)
    # startswith alone would also accept /src-other for the root /src
    if not any(path == r or path.startswith(os.path.join(r, "")) for r in roots):
        sys.exit("cc-shim: %r is outside the allowed roots" % value)
    return path


# The driver options a C build passes to its compiler (compile, preprocess,
# dependency output, link, version/feature probes), by prefix. An option outside
# this list is refused rather than forwarded unseen.
FORWARDED_OPTIONS = (
    "-c",
    "-o",
    "-E",
    "-S",
    "-M",
    "-H",
    "-P",
    "-C",
    "-I",
    "-i",  # -isystem -iquote -idirafter -include -imacros -isysroot
    "-D",
    "-U",
    "-std=",
    "-O",
    "-g",
    "-W",  # warnings, and -Wl,/-Wa,/-Wp, pass-through to the tools
    "-w",
    "-f",
    "-m",
    "-l",
    "-L",
    "-x",
    "-v",
    "-d",  # -dM -dD -dumpversion -dumpmachine
    "-p",  # -pipe -pthread -pedantic -pie -print-*
    "-shared",
    "-static",
    "-rdynamic",
    "-no-pie",
    "-nostdinc",
    "-nostdlib",
    "-nodefaultlibs",
    "-nostartfiles",
    "-ansi",
    "-undef",
    "-s",
    "-r",
    "-u",
    "-e",
    "-T",
    "-z",
    "-Xlinker",
    "-Xpreprocessor",
    "-Xassembler",
    "-Qunused-arguments",
    "-arch",
    "-target",
    "-save-temps",
    "-###",
    "--target=",
    "--sysroot=",
    "--gcc-toolchain=",
    "--param",
    "--version",
    "--help",
)
# What a positional argument (a source, object, library or an option's value)
# may start with: anything but "-" (an option) and "@" (a response file, which
# expand_response_files has already opened through checked_path).
POSITIONAL_STARTS = tuple(string.ascii_letters + string.digits + "/._+=,:%~")


def checked_flags(argv):
    """``argv`` with every argument checked; exits on a flag that loads or runs
    other code, or one that is neither a listed option nor a positional."""
    checked = []
    for a in argv:
        if a == "":
            checked.append("")
            continue
        if a == "-load" or a.startswith(REFUSED_FLAGS):
            sys.exit("cc-shim: refusing to forward %r" % a)
        if not a.startswith(FORWARDED_OPTIONS + POSITIONAL_STARTS):
            sys.exit("cc-shim: refusing to forward unlisted option %r" % a)
        checked.append(a)
    return checked


def expand_response_files(argv):
    """Expand leading-@ response files (ninja/cmake use them on long links)."""
    out = []
    for a in argv:
        if a.startswith("@") and os.path.exists(a[1:]):
            with open(checked_path(a[1:]), encoding="utf-8", errors="replace") as fh:
                out.extend(fh.read().split())
        else:
            out.append(a)
    return out


def keep_flags(argv):
    """The subset of the build's flags that affect AST construction, in order:
    include paths, defines, the language standard, and target/feature `-f`/`-m`
    flags. Output/dependency/optimization flags are dropped."""
    keep = []
    i = 0
    while i < len(argv):
        a = argv[i]
        if a in (
            "-I",
            "-isystem",
            "-iquote",
            "-idirafter",
            "-include",
            "-D",
            "-U",
            "-x",
        ):
            if i + 1 < len(argv):
                keep += [a, argv[i + 1]]
            i += 2
            continue
        if a.startswith(
            (
                "-I",
                "-D",
                "-U",
                "-isystem",
                "-std=",
                "-f",
                "-m",
                "-nostdinc",
                "-include",
                "--target=",
                "--sysroot=",
                "-march",
                "-mcpu",
                "-mthumb",
                "-arch",
            )
        ):
            keep.append(a)
        i += 1
    return keep


def real_compile(argv):
    """Shadow-build with the real compiler, or None in sweep mode (no shadow)."""
    if not REAL_CC or REAL_CC == "none":
        return None
    return subprocess.call([REAL_CC] + checked_flags(argv))


def main():
    argv = checked_flags(expand_response_files(sys.argv[1:]))

    sources = [
        a
        for a in argv
        if a.endswith(".c") and not a.startswith("-") and os.path.exists(a)
    ]
    compiling = "-c" in argv and len(sources) == 1

    if not compiling:
        # link / probe / --version / assemble / multi-or-zero source: passthrough
        sys.exit(real_compile(argv) or 0)

    src = checked_path(sources[0])
    norm = os.path.abspath(sources[0]).replace("\\", "/")
    if any(m in norm for m in PROBE_MARKERS):
        sys.exit(real_compile(argv) or 0)

    flags = keep_flags(argv)
    name = hashlib.sha1(norm.encode()).hexdigest()[:12]
    crate_dir = CRATES or tempfile.gettempdir()
    out = os.path.join(crate_dir, name + ".crate")

    # emitrust-cc is an LLVM-CommandLine tool: clang flags (`-std=`, `-isystem
    # <dir>`, `-D...`) are NOT its own options, they are passed through with the
    # repeatable `--extra-arg=<arg>`, appended to clang verbatim (equivalent to
    # the flags a --compdb entry would carry). One --extra-arg per kept token.
    extra = ["--extra-arg=" + f for f in flags]
    t0 = time.time()
    proc = subprocess.run(
        [EMITRUST_CC, "--emit=crate", "-o", out] + extra + ["--", src],
        capture_output=True,
        text=True,
    )
    diag = ""
    for line in proc.stderr.splitlines():
        if "error:" in line:
            diag = line.strip()
            break

    # Shadow-compile with the real toolchain so the project build proceeds;
    # its return code also tells us the TU actually parses/compiles (a genuine
    # config failure would fail here, separating it from a transpile REJECT).
    real_rc = real_compile(argv)

    record = {
        "tu": norm,
        "outcome": "TRANSPILED" if proc.returncode == 0 else "REJECT",
        "emitrust_rc": proc.returncode,
        "real_cc_rc": real_rc,
        "blocker": diag,
        "ms": int((time.time() - t0) * 1000),
        "flags": flags,
    }
    with open(LOG, "a", encoding="utf-8") as fh:
        fh.write(json.dumps(record) + "\n")

    # In sweep mode (no shadow) exit 0 so a driving loop continues regardless of
    # this TU's verdict; in build mode return the real compiler's code so the
    # project build sees exactly what it would have without the shim.
    sys.exit(real_rc if real_rc is not None else 0)


if __name__ == "__main__":
    main()
