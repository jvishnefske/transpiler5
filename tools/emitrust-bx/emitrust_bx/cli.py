"""emitrust-bx command line (FR-250).

    emitrust-bx [--from=cpp|rust] [--emit=kernel|rust|cpp|crate] [-o OUT]
                [--build] [--check-roundtrip] [--check-subset] [--normalize]
                [--clang=clang++] SRC

``--clang`` names a clang driver (clang, clang++, clang-N or clang++-N),
by name or by path, that sits directly in a PATH directory; anything else
is refused before clang runs (safe_args.checked_clang).

Every construct outside the subset is reported as one located line
`SRC:line:col: error: unsupported: <construct>` on stderr (ALL of them,
sorted by location -- not the first), exit 1.  A program with any
residual never reaches a printer.

FR-254: ``--normalize`` (C++ input only, opt-in) applies the normalizer's
rewrite rules (normalize.RULES) instead of refusing their patterns; each
applied rule is a located `SRC:line:col: note: normalized: <rule>` line on
stderr.  The output is canonical subset C++/Rust: ``--emit=cpp`` prints
the rewritten program, which re-imports WITHOUT --normalize.

FR-254 R4: with ``--project-root DIR`` as well, an ``inline`` /
``constexpr`` / ``static`` free function DEFINED in a header under DIR and
reachable from the main file is imported into one unity translation unit
(`note: normalized: header-inline 'NAME' from HEADER`).  Its residuals are
located in the header, and every call of a header function with a residual
is itself refused at the call site, so the caller is never counted clean.
"""

import argparse
import difflib
import os
import sys
import tempfile

from . import crate
from . import cxx_print as CP
from . import kernel as K
from . import rs_parse as RP
from . import rs_print as RSP
from . import safe_args, subset
from . import typecheck as TC
from .cxx_import import ClangError, cxx_import

_ERR_FMT = "error: %s\n"


def _key(item):
    loc = item[0]
    return (
        loc is None,
        (loc.file or "") if loc else "",
        loc.line if loc else 0,
        loc.col if loc else 0,
        item[1],
    )


def _realpath(cache, f):
    if f not in cache:
        cache[f] = os.path.realpath(f)
    return cache[f]


def _initial_bad_headers(errs, spans):
    real = {}
    bad = set()
    for loc, _ in errs:
        if loc is None or loc.file is None:
            continue
        loc_real = _realpath(real, loc.file)
        for path, (f, l0, l1) in spans.items():
            if _realpath(real, f) == loc_real and l0 <= loc.line <= l1:
                bad.add(path)
    return bad


def _collect_func_header_uses(fn, spans, hconsts):
    caller = (
        fn.path
        if (fn.loc is not None and fn.loc.file is not None and fn.path in spans)
        else None
    )
    uses = []
    for n in K.walk(fn.body):
        if isinstance(n, K.Call) and n.name in spans and n.name not in hconsts:
            uses.append((n.name, caller, n.loc, False))
        elif isinstance(n, K.ConstRef) and n.path in hconsts:
            uses.append((n.path, caller, n.loc, True))
    return uses


def _collect_header_uses(prog, spans, hconsts):
    uses = []  # (callee or constant, caller path if a header function / constant else None, loc, is_const)
    for fn in prog.all_funcs():
        uses.extend(_collect_func_header_uses(fn, spans, hconsts))
    for c in prog.consts():
        caller = c.path if c.path in hconsts else None
        for n in K.walk(c.value):
            if isinstance(n, K.ConstRef) and n.path in hconsts:
                uses.append((n.path, caller, n.loc or c.loc, True))
    return uses


def _propagate_bad_headers(bad, uses):
    changed = True
    while changed:
        changed = False
        for callee, caller, _, _ in uses:
            if callee in bad and caller is not None and caller not in bad:
                bad.add(caller)
                changed = True


def header_cascade(prog, spans, errs):
    """FR-254 R4: the calls of imported header functions that have an error
    (their own, or a call of another such function), as located refusals at
    each call site -- in the main file this is what makes the CALLER
    non-clean (a per-function census attributes only main-file lines).
    FR-277: likewise every use of an imported header constant with an error
    (its own initializer, or a use of another such constant)."""
    if not spans:
        return []
    bad = _initial_bad_headers(errs, spans)
    hconsts = {
        c.path
        for c in prog.consts()
        if c.loc is not None and c.loc.file is not None and c.path in spans
    }
    uses = _collect_header_uses(prog, spans, hconsts)
    _propagate_bad_headers(bad, uses)
    return [
        (
            loc,
            (
                "unsupported: use of a rejected header constant '%s'"
                if is_const
                else "unsupported: call of a rejected header function '%s'"
            )
            % callee.rsplit("::", 1)[-1],
        )
        for callee, _, loc, is_const in uses
        if callee in bad
    ]


def load_cpp(path, clang, normalize=False, notes=None, project_root=None):
    """(normalized program or None, [(loc, msg)]).  FR-254: ``normalize``
    applies the rewrite rules, appending each application to ``notes``;
    R4: ``project_root`` imports reachable project-header functions."""
    spans = {}
    surf = cxx_import(path, clang, normalize, notes, project_root, spans)
    errs = [(r.loc, "unsupported: " + r.reason) for r in K.residuals(surf)]
    prog = TC.normalize(surf)
    for loc, msg in TC.check(prog):
        if msg.startswith("residual:"):
            continue
        errs.append(
            (loc, msg if msg.startswith("unsupported:") else "unsupported: " + msg)
        )
    if errs:
        errs += header_cascade(prog, spans, errs)
        return None, sorted(set(errs), key=_key)
    return prog, []


def load_rust(path):
    with open(path, encoding="utf-8") as f:
        src = f.read()
    prog, errs = RP.rs_parse_all(src)
    return prog, sorted(errs, key=_key)


def report_notes(path, notes):
    for loc, msg in sorted(
        set(notes),
        key=lambda x: (
            x[0] is None,
            (x[0].file or "") if x[0] else "",
            x[0].line if x[0] else 0,
            x[0].col if x[0] else 0,
        ),
    ):
        where = (
            "%s:%d:%d" % (loc.file or path, loc.line, loc.col)
            if loc
            else "%s:1:1" % path
        )
        sys.stderr.write("%s: note: %s\n" % (where, msg))


def report(path, errs):
    for loc, msg in errs:
        where = (
            "%s:%d:%d" % (loc.file or path, loc.line, loc.col)
            if loc
            else "%s:1:1" % path
        )
        sys.stderr.write("%s: error: %s\n" % (where, msg))


def _diff(a, b, an, bn):
    return "".join(difflib.unified_diff(a.splitlines(True), b.splitlines(True), an, bn))


def check_roundtrip(prog, clang):
    """Laws 1 and 2 for ``prog`` on both sides. Returns a list of failures."""
    fails = []
    rs = RSP.rs_print(prog)
    try:
        back = RP.rs_parse(rs)
    except RP.ParseError as ex:
        return [
            "rust: rs_parse(rs_print(k)) failed at %s: %s\n%s" % (ex.loc, ex.msg, rs)
        ]
    if back != prog:
        fails.append(
            "rust: rs_parse(rs_print(k)) != k\n"
            + _diff(K.dump(prog), K.dump(back), "k", "rs_parse(rs_print(k))")
        )
    elif RSP.rs_print(back) != rs:
        fails.append(
            "rust: print not idempotent\n" + _diff(rs, RSP.rs_print(back), "1", "2")
        )
    cxx = CP.cxx_print(prog)
    fd, tmp = tempfile.mkstemp(suffix=".cpp", prefix="bx-roundtrip-")
    try:
        with os.fdopen(fd, "w") as f:
            f.write(cxx)
        try:
            back2, errs = load_cpp(tmp, clang)
        except ClangError as ex:
            return fails + ["c++: clang rejected cxx_print(k):\n%s\n%s" % (ex, cxx)]
        if errs:
            fails.append(
                "c++: cxx_import(cxx_print(k)) has errors:\n"
                + "".join("  %s: %s\n" % (ln, m) for ln, m in errs)
                + cxx
            )
        elif back2 != prog:
            fails.append(
                "c++: cxx_import(cxx_print(k)) != k\n"
                + _diff(K.dump(prog), K.dump(back2), "k", "cxx_import(cxx_print(k))")
            )
        elif CP.cxx_print(back2) != cxx:
            fails.append(
                "c++: print not idempotent\n"
                + _diff(cxx, CP.cxx_print(back2), "1", "2")
            )
    finally:
        os.unlink(tmp)
    return fails


def check_subset(path, lang, clang):
    """FR-284: answer "is ``path`` in the subset?" -- one stdout line, every
    located reason (or the first differing token) on stderr, and the exit
    status subset.EXIT gives the verdict (0 canonical, 3 accepted but not
    canonical, 1 outside, 2 a round-trip-law failure of the tool itself)."""
    try:
        v = subset.check(path, lang, clang)
    except OSError as ex:
        sys.stderr.write(_ERR_FMT % ex)
        return 1
    sys.stdout.write(subset.summary(path, v) + "\n")
    if v.status in (subset.OUT, subset.CLANG):
        report(path, v.errs)
    elif v.status == subset.LAW:
        for _, f in v.errs:
            sys.stderr.write("error: round-trip law failed: " + f + "\n")
    elif v.status == subset.NORMAL_FORM:
        line, col, found, canon = v.diff
        sys.stderr.write(
            "%s:%d:%d: note: the canonical spelling has %r where this file has %r\n"
            % (path, line, col, canon, found)
        )
    return subset.EXIT[v.status]


def _parse_args(argv):
    ap = argparse.ArgumentParser(prog="emitrust-bx")
    ap.add_argument("--from", dest="src_lang", choices=["cpp", "rust"])
    ap.add_argument("--emit", choices=["kernel", "rust", "cpp", "crate"])
    ap.add_argument("-o", dest="out")
    ap.add_argument("--build", action="store_true")
    ap.add_argument("--check-roundtrip", action="store_true")
    ap.add_argument("--check-subset", action="store_true")
    ap.add_argument("--normalize", action="store_true")
    ap.add_argument("--project-root", dest="project_root")
    ap.add_argument("--clang", default="clang++")
    ap.add_argument("src")
    return ap.parse_args(argv)


def _check_arg_paths(a):
    # Every path and program from argv is checked before anything reads,
    # writes or runs it (safe_args: the allowed roots, a real clang driver).
    try:
        a.src = safe_args.checked_path(a.src)
        if a.out and a.out != "-":
            a.out = safe_args.checked_path(a.out)
        if a.project_root is not None:
            a.project_root = safe_args.checked_path(a.project_root)
    except safe_args.UnsafeArgument as ex:
        sys.stderr.write(_ERR_FMT % ex)
        return False
    return True


def _validate_flag_combos(a, lang, emit):
    if a.build and emit != "crate":
        return "error: --build is only valid with --emit=crate\n"
    if a.normalize and lang != "cpp":
        return "error: --normalize applies to C++ input only\n"
    if a.project_root is not None and not a.normalize:
        return "error: --project-root needs --normalize\n"
    if a.check_subset and (a.normalize or a.emit or a.out or a.build):
        return (
            "error: --check-subset only answers in/out; it takes no "
            "--normalize/--emit/-o/--build\n"
        )
    if emit == "crate" and not a.out:
        return "error: --emit=crate needs -o DIR\n"
    return None


def _load_program(a, lang, clang):
    notes = []
    try:
        if lang == "cpp":
            prog, errs = load_cpp(a.src, clang, a.normalize, notes, a.project_root)
        else:
            prog, errs = load_rust(a.src)
    except ClangError as ex:
        sys.stderr.write(str(ex))
        sys.stderr.write("error: clang failed on %s\n" % a.src)
        return None
    except OSError as ex:
        sys.stderr.write(_ERR_FMT % ex)
        return None
    report_notes(a.src, notes)
    if errs:
        report(a.src, errs)
        return None
    return prog


def _emit_program(a, prog, emit):
    if emit == "kernel":
        out = K.dump(prog)
    elif emit in ("rust", "crate"):
        out = RSP.rs_print(prog)
    else:
        out = CP.cxx_print(prog)

    if emit == "crate":
        if not any(f.path == "main" for f in prog.funcs()):
            sys.stderr.write(
                "%s:1:1: error: --emit=crate needs a `main` function\n" % a.src
            )
            return 1
        crate.write_crate(a.out, a.src, out)
        if a.build:
            ok, msg = crate.build_crate(a.out)
            if not ok:
                sys.stderr.write(_ERR_FMT % msg)
                return 1
        return 0

    if a.out and a.out != "-":
        with open(a.out, "w") as f:
            f.write(out)
    else:
        sys.stdout.write(out)
    return 0


def _resolve_clang(a, lang):
    # clang runs for C++ input and for every round-trip law (--check-subset
    # checks them too); a Rust-only run never starts it, so it needs none.
    # The checked driver is kept apart from the parsed arguments, so only
    # the value checked_clang built ever reaches a child process.
    if not (lang == "cpp" or a.check_roundtrip or a.check_subset):
        return True, None
    try:
        return True, safe_args.checked_clang(a.clang)
    except safe_args.UnsafeArgument as ex:
        sys.stderr.write(_ERR_FMT % ex)
        return False, None


def _run_roundtrip_check(prog, clang):
    fails = check_roundtrip(prog, clang)
    for f in fails:
        sys.stderr.write("error: round-trip law failed: " + f + "\n")
    return not fails


def main(argv=None):
    a = _parse_args(argv)
    if not _check_arg_paths(a):
        return 1

    lang = a.src_lang
    if lang is None:
        lang = "rust" if a.src.endswith(".rs") else "cpp"
    emit = a.emit or ("cpp" if lang == "rust" else "rust")
    err = _validate_flag_combos(a, lang, emit)
    if err is not None:
        sys.stderr.write(err)
        return 1

    ok, clang = _resolve_clang(a, lang)
    if not ok:
        return 1

    if a.check_subset:
        return check_subset(a.src, lang, clang)

    prog = _load_program(a, lang, clang)
    if prog is None:
        return 1

    if a.check_roundtrip and not _run_roundtrip_check(prog, clang):
        return 2

    return _emit_program(a, prog, emit)
