#!/usr/bin/env python3
"""bx-rust-census: which Rust constructs OUTSIDE the emitrust-bx fragment
occur in a Rust corpus, counted per FILE.

INTENT.  docs/design/rust-to-cpp-rules.md section 5 lists the Rust the tool
refuses (rows X1..Xn).  This script says how often each row matters on real
Rust, obeying CLAUDE.md section 3:

  * it counts FILES (programs), never occurrences: a construct used 300
    times in one file is one file;
  * the construct table is LEXICAL.  Comments and string literals are
    stripped and token patterns are matched, so a keyword inside a macro
    body counts and a row that needs types or scopes (shadowing, a move of
    an immutable binding, an evaluation-order hazard) has NO detector and is
    reported as `-`, never as 0;
  * the parser table is a FIRST-FAILURE reading: rs_parse stops at the
    first syntax-level refusal in a file, so it says how many files are
    accepted and what each other file's first refusal is, and ranks nothing.

Corpora are named on the command line (`--corpus NAME=PATH`, a file or a
directory searched for *.rs) or taken from git (`--tracked`: every tracked
.rs file).  `--emit-from DIR --emitrust-cc BIN --emit-out OUT` first
translates every .c/.cpp directly under DIR with `BIN --emit=rust` and adds
OUT as the corpus `emitted`: the Rust this repository's own C/C++
translator produces, which is a second, independent population.  That
translator puts the same stdout runtime in front of every program, so a
naive count would report the runtime 300 times; `--emit-baseline SRC`
translates one minimal program and ignores, in the construct table, every
line an emitted file shares with it.  (The parser table still reads whole
files.)

    python3 scripts/bx-rust-census.py --tracked \\
        --emit-from test/EndToEnd --emitrust-cc build/tools/emitrust-cc \\
        --emit-out /tmp/bx-rust-emitted \\
        --emit-baseline test/BX/Inputs/rust-census/hello.c
"""

import argparse
import collections
import json
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from _safe_paths import checked_executable, checked_path

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(REPO, "tools", "emitrust-bx"))

from emitrust_bx import rs_parse as RP  # noqa: E402

CHARLIT = "__BX_CHARLIT__"

# --------------------------------------------------------------- stripping

_TOKEN = re.compile(
    r"""
      //[^\n]*                                  # line comment
    | /\*.*?\*/                                 # block comment (not nested)
    | b?r(?P<h>\#*)".*?"(?P=h)                  # raw string
    | b?"(?:\\.|[^"\\])*"                       # string
    | b?'(?:\\(?:x[0-9a-fA-F]{2}|u\{[0-9a-fA-F]+\}|.)|[^'\\\n])'   # char literal
    """,
    re.S | re.X,
)


def strip(src):
    """``src`` without comments, with every string literal as `""` and every
    char literal as a marker token (a lifetime `'a` has no closing quote and
    is left alone)."""

    def repl(m):
        t = m.group(0)
        if t.startswith("//") or t.startswith("/*"):
            return " "
        if t.endswith("'"):
            return " %s " % CHARLIT
        return '""'

    return _TOKEN.sub(repl, src)


# --------------------------------------------------------------- detectors


def _struct_without_clone(text):
    for m in re.finditer(r"\bstruct\s+\w+", text):
        before = text[max(0, m.start() - 200) : m.start()]
        if not re.search(r"#\[derive\(Clone\)\]\s*(?:pub\s+)?$", before):
            return True
    return False


INT = r"(?:i8|u8|i16|u16|i32|u32|i64|u64|usize|isize|i128|u128|f64|f32)"

# row id of the refusal table -> a regex over stripped text, or a callable
DETECTORS = {
    "X1": r"\benum\b",
    "X2": r"\btrait\b",
    "X3": r"\bimpl\b[^{};]*\bfor\b",
    "X4": r"\bfn\s+\w+\s*<\s*[A-Za-z_]",
    "X5": r"<\s*'\w+",
    "X6": r"\bstruct\s+\w+\s*<",
    "X7": r"\bstatic\s+(?!mut\b)\w+\s*:",
    "X8": r"\bstatic\s+mut\b",
    "X9": r"(?m)^\s*(?:pub\s+)?use\b",
    "X10": r"(?m)^\s*(?:pub\s+)?type\s+\w+",
    "X11": _struct_without_clone,
    "X12": r"#\[(?!derive\(Clone\)\])|#!\[(?!allow\(non_upper_case_globals\)\])",
    "X13": r"\bstruct\s+\w+\s*[(;]",
    "X15": r"\(\s*(?:mut\s+)?self\s*[,)]",
    "X21": r"(?m)^pub\b",
    "X22": r"\bpub\s*\(",
    "X24": r"\bunsafe\s+fn\b",
    "X25": r"\bextern\b",
    "X26": r"\bmacro_rules\s*!",
    "X27": r"\bconst\s+fn\b",
    "X28": r"\bisize\b",
    "X29": r"\b[iu]128\b",
    "X30": r"\bf32\b",
    "X31": r"\bchar\b|" + CHARLIT,
    "X32": r"(?::|->)\s*\(\s*[\w&\[][^()]*,[^()]*\)",
    "X33": r"(?<!vec!)\[[^\[\];]+;[^\[\]]+\]",
    "X34": r"\bOption\s*<|\bSome\s*\(|\bNone\b",
    "X35": r"\bResult\s*<|\bOk\s*\(|\bErr\s*\(",
    "X36": r"\bBox\s*(?:<|::)",
    "X37": r"&\s*(?:'\w+\s+)?str\b",
    "X38": r"\bVec\s*<\s*bool\s*>",
    "X39": r"\b(?:HashMap|BTreeMap|HashSet|BTreeSet|VecDeque|Rc|Arc|RefCell|Cell|Mutex)\b",
    "X40": r"\blet\s+(?:mut\s+)?\w+\s*:\s*&\s*(?:mut\s+)?(?!\[)",
    "X41": r"->\s*&",
    "X42": r"\blet\s+(?:mut\s+)?\w+\s*=(?!\s*(?:move\b|\|))",
    "X43": r"\blet\s+(?:mut\s+)?\w+\s*(?::[^=;{}]+)?;",
    "X44": r"\blet\s+(?:mut\s+)?(?:\(|\[|&|[A-Z]\w*\s*[({])",
    "X47": r"\bmatch\b",
    "X48": r"\bif\s+let\b",
    "X49": r"\bwhile\s+let\b",
    "X50": r"\bloop\b",
    "X51": r"'\w+\s*:\s*(?:loop|while|for)\b",
    "X52": r"\.\.=",
    "X54": r"\bpanic\s*!",
    "X55": r"\b(?!print\b|println\b|vec\b|panic\b|format\b|macro_rules\b)\w+\s*!\s*[(\[{]",
    "X56": r"\bformat\s*!",
    "X58": r"\bunsafe\s*\{",
    "X61": r"\.(?:checked_\w+|saturating_\w+|overflowing_\w+|abs|pow)\s*\(",
    "X63": r"\b0[xob][0-9a-fA-F_]+",
    "X66": r"\b%s::(?:MAX|MIN)\b" % INT,
    "X70": r"\.(?:filter|sum|collect|enumerate|zip|rev|take|skip|chain|flat_map|filter_map|position|find)\s*\(",
    "X71": r"\.(?:insert|remove|truncate|extend_from_slice|drain|swap|last|first|get|retain|dedup|append)\s*\(",
    "X72": r"\[[^\[\]]*\.\.[^\[\]=]+\]",
}
# `{:?}` lives INSIDE a string literal, so this one reads the raw source
RAW_DETECTORS = {"X57": r"\{[^{}\n]*:[^{}\n]*\?\}"}

_COMPILED = {
    k: (v if callable(v) else re.compile(v).search) for k, v in DETECTORS.items()
}
_RAW = {k: re.compile(v).search for k, v in RAW_DETECTORS.items()}


def row_key(row):
    return int(row[1:])


def detect(src):
    """The set of refusal-table rows whose construct occurs in ``src``."""
    text = strip(src)
    hits = {k for k, f in _COMPILED.items() if f(text)}
    hits |= {k for k, f in _RAW.items() if f(src)}
    return hits


def first_refusal(src):
    """None when rs_parse accepts ``src``, else its first refusal with the
    quoted names generalized (so `type `Foo`` and `type `Bar`` are one class)."""
    try:
        prog, errs = RP.rs_parse_all(src)
    except RecursionError:
        return "(parser recursion limit)"
    if not errs:
        return None
    msg = errs[0][1]
    if msg.startswith("unexpected character"):
        return msg  # the character IS the class
    msg = re.sub(r"`[^`]*`", "`_`", msg)
    return re.sub(r"'[^']*'", "'_'", msg)


# --------------------------------------------------------------- corpora


def rs_files(path):
    if os.path.isfile(path):
        return [path]
    out = []
    for root, dirs, files in os.walk(path):
        dirs.sort()
        out.extend(os.path.join(root, f) for f in sorted(files) if f.endswith(".rs"))
    return out


def tracked_files(repo):
    p = subprocess.run(
        ["git", "-C", repo, "ls-files", "*.rs"],
        stdout=subprocess.PIPE,
        text=True,
        check=True,
    )
    return [os.path.join(repo, x) for x in p.stdout.split("\n") if x]


def emit_corpus(src_dir, tool, out_dir):
    """Translate every .c/.cpp directly under ``src_dir`` (emitrust-bx's own
    `bx-*` inputs excluded: they are C++ for the other tool) with ``tool
    --emit=rust``.  (emitted files, number of sources, number refused)."""
    os.makedirs(out_dir, exist_ok=True)
    srcs = [
        f
        for f in sorted(os.listdir(src_dir))
        if f.endswith((".c", ".cpp")) and not f.startswith("bx-")
    ]
    made, failed = [], 0
    for f in srcs:
        out = os.path.join(out_dir, f + ".rs")
        p = subprocess.run(  # the source goes after "--": never read as an option
            [tool, "--emit=rust", "-o", out, "--", os.path.join(src_dir, f)],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        if p.returncode == 0 and os.path.isfile(out) and os.path.getsize(out) > 0:
            made.append(out)
        else:
            failed += 1
            if os.path.isfile(out):
                os.unlink(out)
    return made, len(srcs), failed


def without_lines(src, baseline):
    """``src`` minus every line that also occurs in ``baseline`` (a set)."""
    if not baseline:
        return src
    return "\n".join(x for x in src.split("\n") if x not in baseline)


def emit_baseline(src, tool, out_dir):
    """The lines of ``tool --emit=rust src``: the runtime every emitted
    file shares.  Lines that are only brackets or blank are not baseline."""
    os.makedirs(out_dir, exist_ok=True)
    out = os.path.join(out_dir, "__baseline__.txt")
    subprocess.run(  # the source goes after "--": never read as an option
        [tool, "--emit=rust", "-o", out, "--", src],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.PIPE,
        check=True,
    )
    with open(out, encoding="utf-8") as f:
        lines = f.read().split("\n")
    os.unlink(out)
    return frozenset(x for x in lines if x.strip(" \t{}();,"))


def census(files, baseline=frozenset()):
    """{'files': n, 'rows': {row: n files}, 'accepted': n,
    'first_refusals': {message: n files}}.  ``baseline``: lines ignored by
    the construct table (never by the parser)."""
    rows = collections.Counter()
    refusals = collections.Counter()
    accepted = 0
    for path in files:
        with open(path, encoding="utf-8", errors="replace") as f:
            src = f.read()
        rows.update(detect(without_lines(src, baseline)))
        r = first_refusal(src)
        if r is None:
            accepted += 1
        else:
            refusals[r] += 1
    return {
        "files": len(files),
        "rows": dict(rows),
        "accepted": accepted,
        "first_refusals": dict(refusals),
    }


# --------------------------------------------------------------- report


def report(results, notes, top):
    names = list(results)
    out = []
    out.append(
        "Corpora (FILES): "
        + ", ".join("%s %d" % (n, results[n]["files"]) for n in names)
    )
    out.extend(notes)
    out.append("")
    out.append("| Row | " + " | ".join(names) + " |")
    out.append("|---|" + "---|" * len(names))
    rows = sorted(
        set(DETECTORS) | set(RAW_DETECTORS),
        key=lambda r: (-sum(results[n]["rows"].get(r, 0) for n in names), row_key(r)),
    )
    for r in rows:
        out.append(
            "| %s | " % r
            + " | ".join(str(results[n]["rows"].get(r, 0)) for n in names)
            + " |"
        )
    out.append("")
    for n in names:
        res = results[n]
        out.append(
            "%s: rs_parse accepts %d of %d files; FIRST refusal of each other "
            "file (a first-failure reading: it ranks nothing):"
            % (n, res["accepted"], res["files"])
        )
        ranked = sorted(res["first_refusals"].items(), key=lambda kv: (-kv[1], kv[0]))
        for msg, k in ranked[:top]:
            out.append("  %4d  %s" % (k, msg))
        rest = sum(k for _, k in ranked[top:])
        if rest:
            out.append("  %4d  (%d other first refusals)" % (rest, len(ranked) - top))
        out.append("")
    return "\n".join(out)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--corpus", action="append", default=[], metavar="NAME=PATH")
    ap.add_argument("--tracked", action="store_true")
    ap.add_argument("--emit-from", metavar="DIR")
    ap.add_argument("--emitrust-cc", metavar="BIN")
    ap.add_argument("--emit-out", metavar="OUT")
    ap.add_argument("--emit-baseline", metavar="SRC")
    ap.add_argument("--json", metavar="FILE")
    ap.add_argument("--top", type=int, default=10)
    a = ap.parse_args(argv)

    corpora = collections.OrderedDict()
    baselines = {}
    notes = []
    if a.tracked:
        corpora["tracked"] = tracked_files(REPO)
    if a.emit_from:
        if not (a.emitrust_cc and a.emit_out):
            ap.error("--emit-from needs --emitrust-cc and --emit-out")
        tool = checked_executable(a.emitrust_cc)
        emit_out = checked_path(a.emit_out)
        made, n, failed = emit_corpus(checked_path(a.emit_from), tool, emit_out)
        corpora["emitted"] = made
        notes.append(
            "emitted: %d of %d sources under %s translated by %s (%d refused)"
            % (len(made), n, a.emit_from, os.path.basename(a.emitrust_cc), failed)
        )
        if a.emit_baseline:
            baselines["emitted"] = emit_baseline(
                checked_path(a.emit_baseline), tool, emit_out
            )
            notes.append(
                "emitted: the construct table ignores the %d lines shared with "
                "the translation of %s"
                % (len(baselines["emitted"]), os.path.relpath(a.emit_baseline, REPO))
            )
    elif a.emit_baseline:
        ap.error("--emit-baseline needs --emit-from")
    for spec in a.corpus:
        name, _, path = spec.partition("=")
        if not path:
            ap.error("--corpus wants NAME=PATH, got %r" % spec)
        corpora[name] = rs_files(checked_path(path))
    if not corpora:
        ap.error("no corpus: pass --tracked, --emit-from or --corpus NAME=PATH")

    results = collections.OrderedDict(
        (n, census(fs, baselines.get(n, frozenset()))) for n, fs in corpora.items()
    )
    sys.stdout.write(report(results, notes, a.top) + "\n")
    if a.json:
        with open(checked_path(a.json), "w") as f:
            json.dump(results, f, indent=1, sort_keys=True)
            f.write("\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
