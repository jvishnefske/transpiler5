"""The executable definition of the subset (FR-284): ``--check-subset``.

docs/design/cpp-subset.md defines three nested sets of C++ translation
units, and this module decides which one a file is in:

* ``canonical``  -- IN THE SUBSET.  The file is the image of the Rust -> C++
  rules: ``cxx_print(cxx_import(x))`` is ``x`` up to the formatter (the two
  texts have the same TOKEN sequence; whitespace and comments are not
  tokens), and the round-trip laws hold for its Kernel term on both sides
  (``cli.check_roundtrip``).
* ``normal-form`` -- ACCEPTED, not canonical.  The importer reads the file,
  the laws hold, and the canonical member of the subset it denotes is what
  ``--emit=cpp`` prints; the file itself spells something the importer's
  normal forms N1..N26 rewrite (a typedef name, an implicit conversion,
  `static`, `auto`, an extra include).  The first differing token is
  reported so the answer is located.
* ``out``        -- OUTSIDE.  Every located ``unsupported:`` reason is
  reported (all of them, not the first).

Two more outcomes are failures of the TOOL, not verdicts about the input:
``clang`` (clang itself rejects the file) and ``law`` (the importer
accepted a program whose Kernel term does not round-trip -- a soundness
bug by definition, exit status 2 so no caller can mistake it for `in`).

The same question for a Rust file is answered against the Rust printer:
canonical iff ``rs_print(rs_parse(x))`` has the tokens of ``x``.
"""

import re
from dataclasses import dataclass, field
from typing import List, Optional, Tuple

from . import cxx_print as CP
from . import rs_lex
from . import rs_print as RSP

CANONICAL = "canonical"
NORMAL_FORM = "normal-form"
OUT = "out"
CLANG = "clang"
LAW = "law"
DEFAULT_CLANG = "clang++"

# exit statuses of `emitrust-bx --check-subset`
EXIT = {CANONICAL: 0, NORMAL_FORM: 3, OUT: 1, CLANG: 1, LAW: 2}

_PUNCT = [
    "<<=",
    ">>=",
    "...",
    "->*",
    "::",
    "->",
    "++",
    "--",
    "<<",
    ">>",
    "<=",
    ">=",
    "==",
    "!=",
    "&&",
    "||",
    "+=",
    "-=",
    "*=",
    "/=",
    "%=",
    "&=",
    "|=",
    "^=",
    ".*",
    "##",
]
_CXX_TOKEN = re.compile(
    r"""
      (?P<ws>\s+)
    | (?P<lc>//[^\n]*)
    | (?P<bc>/\*.*?\*/)
    | (?P<str>(?:u8|[uUL])?"(?:\\.|[^"\\\n])*")
    | (?P<chr>(?:u8|[uUL])?'(?:\\.|[^'\\\n])+')
    | (?P<num>\.?[0-9](?:[eEpP][+-]|[0-9A-Za-z_.'])*)
    | (?P<id>[A-Za-z_][A-Za-z_0-9]*)
    | (?P<punct>%s|[\[\](){}<>#;:,.?~!+\-*/%%&|^=])
    """
    % "|".join(re.escape(p) for p in _PUNCT),
    re.S | re.X,
)


class TokenError(Exception):
    pass


def cxx_tokens(text):
    """[(token text, line, col)] of C++ source: comments and whitespace are
    not tokens (they are the formatter's)."""
    out = []
    i, line, col = 0, 1, 1
    n = len(text)
    while i < n:
        m = _CXX_TOKEN.match(text, i)
        if m is None:
            raise TokenError("%d:%d: unexpected character %r" % (line, col, text[i]))
        tok = m.group(0)
        if m.lastgroup not in ("ws", "lc", "bc"):
            out.append((tok, line, col))
        nl = tok.count("\n")
        if nl:
            line += nl
            col = len(tok) - tok.rfind("\n")
        else:
            col += len(tok)
        i = m.end()
    return out


def rust_tokens(text):
    """[(token text, line, col)] of Rust source, by the tool's own lexer."""
    return [
        (t.text, t.loc.line, t.loc.col) for t in rs_lex.lex(text) if t.kind != "eof"
    ]


def first_difference(src_toks, canon_toks):
    """None when the two token sequences are equal, else (line, col, found,
    canonical) at the first position where they differ (located in the
    SOURCE; '<end of file>' when one sequence is a prefix of the other)."""
    for a, b in zip(src_toks, canon_toks):
        if a[0] != b[0]:
            return (a[1], a[2], a[0], b[0])
    if len(src_toks) > len(canon_toks):
        a = src_toks[len(canon_toks)]
        return (a[1], a[2], a[0], "<end of file>")
    if len(src_toks) < len(canon_toks):
        last = src_toks[-1] if src_toks else ("", 1, 1)
        return (last[1], last[2], "<end of file>", canon_toks[len(src_toks)][0])
    return None


@dataclass
class Verdict:
    status: str
    # OUT: [(Loc or None, message)]; LAW: [(None, failure text)]
    errs: List[Tuple[object, str]] = field(default_factory=list)
    # NORMAL_FORM: (line, col, found, canonical)
    diff: Optional[Tuple[int, int, str, str]] = None
    # the canonical text of the program (CANONICAL / NORMAL_FORM)
    canonical: Optional[str] = None
    prog: object = None

    @property
    def accepted(self):
        return self.status in (CANONICAL, NORMAL_FORM)


def check_cpp(path, clang=DEFAULT_CLANG):
    """The verdict for C++ file ``path``."""
    from . import cli  # (cli imports this module for --check-subset)
    from .cxx_import import ClangError

    try:
        prog, errs = cli.load_cpp(path, clang)
    except ClangError as ex:
        return Verdict(CLANG, [(None, str(ex).strip())])
    if errs:
        return Verdict(OUT, list(errs))
    fails = cli.check_roundtrip(prog, clang)
    if fails:
        return Verdict(LAW, [(None, f) for f in fails], prog=prog)
    canon = CP.cxx_print(prog)
    with open(path, encoding="utf-8") as f:
        src = f.read()
    diff = first_difference(cxx_tokens(src), cxx_tokens(canon))
    status = CANONICAL if diff is None else NORMAL_FORM
    return Verdict(status, diff=diff, canonical=canon, prog=prog)


def check_rust(path, clang=DEFAULT_CLANG):
    """The verdict for Rust file ``path`` (the Rust side of the subset)."""
    from . import cli

    prog, errs = cli.load_rust(path)
    if errs:
        return Verdict(OUT, list(errs))
    fails = cli.check_roundtrip(prog, clang)
    if fails:
        return Verdict(LAW, [(None, f) for f in fails], prog=prog)
    canon = RSP.rs_print(prog)
    with open(path, encoding="utf-8") as f:
        src = f.read()
    diff = first_difference(rust_tokens(src), rust_tokens(canon))
    status = CANONICAL if diff is None else NORMAL_FORM
    return Verdict(status, diff=diff, canonical=canon, prog=prog)


def check(path, lang, clang=DEFAULT_CLANG):
    return check_rust(path, clang) if lang == "rust" else check_cpp(path, clang)


def summary(path, v):
    """The one-line answer `--check-subset` prints on stdout."""
    if v.status == CANONICAL:
        return "%s: in the subset (canonical)" % path
    if v.status == NORMAL_FORM:
        return (
            "%s: accepted, not canonical (the importer's normal forms apply; "
            "--emit prints the canonical member)" % path
        )
    if v.status == OUT:
        return "%s: outside the subset (%d located reason%s)" % (
            path,
            len(v.errs),
            "" if len(v.errs) == 1 else "s",
        )
    if v.status == CLANG:
        return "%s: not C++ that clang accepts" % path
    return "%s: ROUND-TRIP LAW FAILURE (a soundness bug in emitrust-bx)" % path
