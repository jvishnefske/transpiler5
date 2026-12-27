#!/usr/bin/env python3
"""bx-validate-subset: run the subset definition against the translator on
accept AND reject samples, and classify every one.

INTENT.  A translator that ACCEPTS input outside its sound subset and emits
wrong code is the worst failure it can have (the lesson of the Scylla work:
9 of the 14 defects charybdis recorded there were miscompiles).  The lit
tests under test/BX pin what the importer refuses and what it prints; none
of them asks, sample by sample, "the importer accepted this -- does the
Rust BEHAVE like the C++?".  This script does, for a directory of small
samples that each isolate one trap (integer promotion, signed overflow,
null, switch, statics, evaluation order, aliasing, moves, dangling,
bounds, uninitialized reads, division), in both directions:

  C++ sample (.cpp)                          Rust sample (.rs)
    emitrust-bx --check-subset                 emitrust-bx --check-subset
    -> emitted Rust, rustc -O with             -> emitted C++, clang++ with
       overflow checks ON                         ASan + UBSan
    original C++, clang++ with ASan+UBSan      original Rust, rustc as left
    run both, compare stdout                   run both, compare stdout

Outcomes (the first column of the ledger's verdict):

  canonical            in the subset; both programs print the same bytes
  normal-form          accepted through the importer's normal forms; same bytes
  refused:N            N located refusals, nothing emitted
  clang-refused        clang itself rejects the sample
  ub-input/rust-panics the C++ is undefined on this input (sanitizer report);
                       the Rust panics -- the contract of rust-to-cpp-rules.md
  cxx-stops/rust-panics  both stop (an uncaught C++ exception, a Rust panic)
  rust-panics/image-stops  Rust sample: Rust panics, the C++ image is undefined
                       or aborts -- the same contract read from the Rust side
  rust-panics/image-runs   Rust sample: Rust panics where the C++ image is
                       defined (allowed: the contract only binds panic-free runs)
  diverges-loud        the C++ is defined and sanitizer-clean and the Rust
                       PANICS.  A run-time refusal, never silent, and only
                       ever recorded by hand with a `KNOWN:` reason.

and the outcomes that are DEFECTS OF THE TOOL.  They are never written to
the ledger and always fail the run:

  MISCOMPILED          accepted, both run to completion, different bytes
  UB-INPUT/RUST-RUNS   the C++ is undefined and the Rust runs on silently
  IMAGE-UB             Rust sample: defined, panic-free Rust whose C++ image
                       is undefined
  RUSTC-REFUSED        accepted, and rustc rejects the emitted Rust
  CLANG-REFUSED-IMAGE  Rust sample accepted, and clang rejects the emitted C++
  ROUNDTRIP-FAIL       accepted, and the bijection laws do not hold

The ledger (test/BX/Inputs/subset/outcomes.txt) records one line per sample,
`name<TAB>verdict<TAB>detail`, and is a RATCHET IN BOTH DIRECTIONS: a run
fails when any sample's verdict differs from the recorded one, whether it
got worse or better.  `--update` rewrites it, and refuses to if any sample
is a defect or a new `diverges-loud`.

    nix develop -c python3 scripts/bx-validate-subset.py            # check
    nix develop -c python3 scripts/bx-validate-subset.py --update   # record
    nix develop -c python3 scripts/bx-validate-subset.py --markdown # the doc's table
"""

import argparse
import multiprocessing
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from _safe_paths import checked_path

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(REPO, "tools", "emitrust-bx"))

from emitrust_bx import cxx_print as CP  # noqa: E402
from emitrust_bx import rs_print as RSP  # noqa: E402
from emitrust_bx import subset as S  # noqa: E402

SAMPLES = os.path.join(REPO, "test", "BX", "Inputs", "subset")
LEDGER = os.path.join(SAMPLES, "outcomes.txt")
DEFECTS = (
    "MISCOMPILED",
    "UB-INPUT/RUST-RUNS",
    "IMAGE-UB",
    "RUSTC-REFUSED",
    "CLANG-REFUSED-IMAGE",
    "ROUNDTRIP-FAIL",
)
HAND_ONLY = "diverges-loud"
KNOWN = "KNOWN:"
ERROR_MARKER = "error:"
RUN_TIMEOUT = 20
# what a C++ run prints when it hit undefined behaviour: UBSan, ASan, or a
# libstdc++ precondition assertion (`Assertion '!this->empty()' failed`)
SAN_MARKS = ("runtime error:", "AddressSanitizer", "LeakSanitizer", "Assertion '")


def _run(cmd, env=None, timeout=None):
    return subprocess.run(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        errors="replace",
        env=env,
        timeout=timeout,
    )


def build_rust(src, exe):
    """rustc -O with overflow checks ON: a signed overflow or an oversized
    shift must PANIC here, as the Rust -> C++ contract reads it."""
    return _run(
        [
            "rustc",
            "-O",
            "-C",
            "overflow-checks=on",
            "--edition",
            "2021",
            "-A",
            "warnings",
            "--crate-name",
            "sample",
            src,
            "-o",
            exe,
        ]
    )


def build_cxx(src, exe):
    """clang++ with ASan + UBSan, hard errors, libstdc++ assertions on.

    The nix clang wrapper adds -fno-strict-overflow by default, under which
    signed overflow WRAPS and UBSan stays silent; NIX_HARDENING_ENABLE=
    turns that off so the sanitizer sees ISO C++'s rule.  (Elsewhere the
    variable is ignored.)

    -fno-sanitize=shift-base: `-1 << 3` and `1 << 31` are undefined in
    C++17 and DEFINED in C++20 (P1236: two's complement), and every
    compiler this subset targets computes the C++20 result in every
    language mode.  The subset takes the C++20 rule; a shift by the width
    or by a negative count (shift-exponent) stays undefined and checked."""
    env = dict(os.environ)
    env["NIX_HARDENING_ENABLE"] = ""
    return _run(
        [
            "clang++",
            "-std=c++23",
            "-fsanitize=address,undefined",
            "-fno-sanitize=shift-base",
            "-fno-sanitize-recover=all",
            "-D_GLIBCXX_ASSERTIONS",
            src,
            "-o",
            exe,
        ],
        env=env,
    )


def execute(exe):
    """(kind, stdout): kind is 'ok', 'sanitizer', 'panic', 'stops' or
    'timeout'."""
    env = dict(os.environ)
    env["ASAN_OPTIONS"] = "detect_leaks=0"
    try:
        p = _run([exe], env=env, timeout=RUN_TIMEOUT)
    except subprocess.TimeoutExpired:
        return "timeout", ""
    if p.returncode == 0:
        return "ok", p.stdout
    if any(m in p.stderr for m in SAN_MARKS):
        return "sanitizer", p.stdout
    if p.returncode == 101 and "panicked at" in p.stderr:
        return "panic", p.stdout
    return "stops", p.stdout


def first_line(text):
    for line in text.strip().split("\n"):
        if line.strip():
            return line.strip()
    return ""


def _compare_cpp_outcome(v, ck, cout, rk, rout):
    if ck == "sanitizer":
        if rk == "panic":
            return "ub-input/rust-panics", ""
        return "UB-INPUT/RUST-RUNS", "rust prints %r" % rout
    if ck == "stops":
        if rk == "panic":
            return "cxx-stops/rust-panics", ""
        return "MISCOMPILED", "c++ stops, rust %s %r" % (rk, rout)
    if rk == "panic":
        return HAND_ONLY, "c++ prints %r" % cout
    if rk != "ok" or rout != cout:
        return "MISCOMPILED", "c++ %r, rust %s %r" % (cout, rk, rout)
    return v.status, repr(cout)


def _compare_rust_outcome(v, ck, cout, rk, rout):
    if rk == "panic":
        if ck == "ok":
            return "rust-panics/image-runs", "c++ prints %r" % cout
        return "rust-panics/image-stops", ""
    if rk != "ok":
        return "MISCOMPILED", "rust %s" % rk
    if ck == "sanitizer":
        return "IMAGE-UB", "rust prints %r" % rout
    if ck != "ok" or rout != cout:
        return "MISCOMPILED", "rust %r, c++ %s %r" % (rout, ck, cout)
    return v.status, repr(rout)


def classify(path, work):
    """(verdict, detail) for one sample."""
    name = os.path.basename(path)
    stem, ext = os.path.splitext(name)
    lang = "rust" if ext == ".rs" else "cpp"
    v = S.check(path, lang)
    if v.status == S.CLANG:
        return "clang-refused", first_line(_clang_error(v))
    if v.status == S.OUT:
        return "refused:%d" % len(v.errs), _located(v.errs[0])
    if v.status == S.LAW:
        return "ROUNDTRIP-FAIL", first_line(v.errs[0][1])

    d = os.path.join(work, stem + "-" + lang)
    os.makedirs(d, exist_ok=True)
    rs = os.path.join(d, "sample.rs")
    cx = os.path.join(d, "sample.cpp")
    with open(path, encoding="utf-8") as f:
        src = f.read()
    with open(rs, "w") as f:
        f.write(src if lang == "rust" else RSP.rs_print(v.prog))
    with open(cx, "w") as f:
        f.write(src if lang == "cpp" else CP.cxx_print(v.prog))
    r = build_rust(rs, os.path.join(d, "rs.bin"))
    if r.returncode != 0:
        return "RUSTC-REFUSED", first_line(r.stderr)
    c = build_cxx(cx, os.path.join(d, "cx.bin"))
    if c.returncode != 0:
        err = [x for x in c.stderr.split("\n") if ERROR_MARKER in x]
        tag = "CLANG-REFUSED-IMAGE" if lang == "rust" else "clang-refused"
        return tag, first_line(err[0] if err else c.stderr)
    rk, rout = execute(os.path.join(d, "rs.bin"))
    ck, cout = execute(os.path.join(d, "cx.bin"))
    if "timeout" in (rk, ck):
        return "MISCOMPILED", "timeout (rust %s, c++ %s)" % (rk, ck)
    if lang == "cpp":
        return _compare_cpp_outcome(v, ck, cout, rk, rout)
    return _compare_rust_outcome(v, ck, cout, rk, rout)


def _located(err):
    loc, msg = err
    where = "%d:%d" % (loc.line, loc.col) if loc is not None else "?:?"
    return "%s: %s" % (where, msg)


def _clang_error(v):
    lines = [x for x in v.errs[0][1].split("\n") if ERROR_MARKER in x]
    return lines[0].split(ERROR_MARKER, 1)[1] if lines else v.errs[0][1]


def _job(args):
    path, work = args
    try:
        verdict, detail = classify(path, work)
    except Exception as ex:  # a crash of the tool is a defect, not a verdict
        verdict, detail = "ROUNDTRIP-FAIL", "%s: %s" % (type(ex).__name__, ex)
    return os.path.basename(path), verdict, detail.replace("\t", " ")


def read_ledger(path):
    out = {}
    if not os.path.isfile(path):
        return out
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            name, verdict, detail = (line.split("\t") + ["", ""])[:3]
            out[name] = (verdict, detail)
    return out


HEADER = """\
# test/BX/Inputs/subset/outcomes.txt -- the subset validation ledger.
# One line per sample in this directory: name, verdict, detail
# (tab separated). Written by `scripts/bx-validate-subset.py --update`, which
# refuses to record a defect (MISCOMPILED, UB-INPUT/RUST-RUNS, IMAGE-UB,
# RUSTC-REFUSED, CLANG-REFUSED-IMAGE, ROUNDTRIP-FAIL). A `diverges-loud` line
# is the one kind written BY HAND: its detail must start with `KNOWN:` and
# say why the run-time refusal stands. The verdicts are explained at the top
# of the script and in docs/design/cpp-subset.md.
"""


def write_ledger(path, rows, old):
    with open(path, "w", encoding="utf-8") as f:
        f.write(HEADER)
        for name in sorted(rows):
            verdict, detail = rows[name]
            if verdict == HAND_ONLY:
                detail = old[name][1]  # keep the hand-written reason
            f.write("%s\t%s\t%s\n" % (name, verdict, detail))


def sample_files(directory, shard=None):
    names = sorted(
        f for f in os.listdir(directory) if f.endswith((".cpp", ".rs")) and f[0] != "."
    )  # (the ledger itself is outcomes.txt, in the same directory)
    if shard is not None:
        k, n = shard
        names = [x for i, x in enumerate(names) if i % n == k]
    return [os.path.join(directory, x) for x in names]


def compare(rows, old, names):
    """Problems (strings) between measured ``rows`` and the ledger ``old``
    over ``names``: defects, unrecorded samples, changed verdicts, and
    `diverges-loud` lines without a hand-written KNOWN: reason."""
    problems = []
    for name in names:
        verdict, detail = rows[name]
        if verdict in DEFECTS:
            problems.append("%s: %s  %s" % (name, verdict, detail))
            continue
        if name not in old:
            problems.append("%s: not in the ledger (measured %s)" % (name, verdict))
            continue
        if verdict == HAND_ONLY:
            if old[name][0] != HAND_ONLY or not old[name][1].startswith(KNOWN):
                problems.append(
                    "%s: %s without a hand-written `%s` reason in the ledger  %s"
                    % (name, verdict, KNOWN, detail)
                )
            continue
        if old[name] != (verdict, detail):
            problems.append(
                "%s: ledger says %r, measured %r"
                % (name, "\t".join(old[name]), "\t".join((verdict, detail)))
            )
    return problems


TRAP = re.compile(r"^// trap: (.+?) -- (.*)$")


def trap_of(path):
    """(trap class, what it probes) from a sample's first line."""
    with open(path, encoding="utf-8") as f:
        m = TRAP.match(f.readline().rstrip("\n"))
    if m is None:
        raise ValueError("%s: first line is not `// trap: CLASS -- WHAT`" % path)
    return m.group(1), m.group(2)


def markdown(directory, ledger):
    """The probe table of docs/design/cpp-subset.md, rendered from the
    samples' own first lines and the recorded ledger (nothing is run)."""
    old = read_ledger(ledger)
    out = [
        "| Sample | Trap | What it probes | Verdict | Evidence |",
        "|---|---|---|---|---|",
    ]
    for path in sample_files(directory):
        name = os.path.basename(path)
        trap, what = trap_of(path)
        verdict, detail = old.get(name, ("(not in the ledger)", ""))
        if verdict == HAND_ONLY:
            detail = (
                detail[len(KNOWN) :].strip() if detail.startswith(KNOWN) else detail
            )
        elif verdict in ("canonical", "normal-form"):
            detail = "both print " + detail
        cells = [name, trap, what, verdict, detail]
        out.append(
            "| "
            + " | ".join(
                "`%s`" % c if i in (0,) else c.replace("|", "\\|")
                for i, c in enumerate(cells)
            )
            + " |"
        )
    return "\n".join(out) + "\n"


def tally(rows):
    counts = {}
    for verdict, _ in rows.values():
        key = verdict.split(":")[0] if verdict.startswith("refused:") else verdict
        counts[key] = counts.get(key, 0) + 1
    return counts


def _parse_shard(ap, a):
    if not a.shard:
        return None
    k, n = (int(x) for x in a.shard.split("/"))
    if not 0 <= k < n:
        ap.error("--shard K/N needs 0 <= K < N")
    if a.update:
        ap.error("--update records the whole ledger; it takes no --shard")
    return (k, n)


def _run_jobs(files, work_arg, jobs_n):
    with tempfile.TemporaryDirectory(prefix="bx-validate-") as tmp:
        work = checked_path(work_arg or tmp)
        os.makedirs(work, exist_ok=True)
        jobs = [(p, work) for p in files]
        if jobs_n > 1:
            with multiprocessing.Pool(jobs_n) as pool:
                return pool.map(_job, jobs, chunksize=1)
        return [_job(j) for j in jobs]


def _handle_update(ledger, a_ledger, rows, old, names):
    bad = [n for n in names if rows[n][0] in DEFECTS]
    bad += [
        n
        for n in names
        if rows[n][0] == HAND_ONLY
        and not (n in old and old[n][0] == HAND_ONLY and old[n][1].startswith(KNOWN))
    ]
    if bad:
        for n in bad:
            print("REFUSING to record %s: %s  %s" % (n, rows[n][0], rows[n][1]))
        return 1
    write_ledger(ledger, rows, old)
    print("recorded %d samples in %s" % (len(names), os.path.relpath(a_ledger, REPO)))
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--samples", default=SAMPLES)
    ap.add_argument("--ledger", default=LEDGER)
    ap.add_argument("--update", action="store_true")
    ap.add_argument(
        "--markdown",
        action="store_true",
        help="print the probe table (from the ledger; runs nothing) and exit",
    )
    ap.add_argument("--shard", metavar="K/N")
    ap.add_argument("-j", type=int, default=min(8, os.cpu_count() or 1))
    ap.add_argument("--work", help="keep build products here (default: a temp dir)")
    a = ap.parse_args(argv)
    samples = checked_path(a.samples)
    ledger = checked_path(a.ledger)

    if a.markdown:
        sys.stdout.write(markdown(samples, ledger))
        return 0

    shard = _parse_shard(ap, a)
    files = sample_files(samples, shard)
    if not files:
        ap.error("no samples under %s" % a.samples)

    results = _run_jobs(files, a.work, a.j)
    rows = {name: (verdict, detail) for name, verdict, detail in results}
    names = sorted(rows)
    old = read_ledger(ledger)

    counts = tally(rows)
    print("samples: %d%s" % (len(names), " (shard %s)" % a.shard if a.shard else ""))
    for key in sorted(counts):
        print("  %-26s %d" % (key, counts[key]))

    if a.update:
        return _handle_update(ledger, a.ledger, rows, old, names)

    problems = compare(rows, old, names)
    if shard is None:
        problems += [
            "%s: in the ledger but not among the samples" % n
            for n in sorted(set(old) - set(rows))
        ]
    for p in problems:
        print("FAIL " + p)
    if problems:
        return 1
    print("ledger agrees: %d samples" % len(names))
    return 0


if __name__ == "__main__":
    sys.exit(main())
