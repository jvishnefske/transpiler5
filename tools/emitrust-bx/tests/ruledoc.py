"""Reads the doc-tested blocks out of the emitrust-bx design docs.

INTENT.  docs/design/rust-to-cpp-rules.md states every Rust -> C++ rule with
an example, and a rule whose example is prose can rot the day a printer
changes.  This module is the one place that knows the documents' machine-
readable markers, so the tests (test_rules_doc.py) run exactly the text a
reader sees:

* ``<!-- bx-rule: ID -->`` followed by three fenced blocks -- ``rust`` (the
  canonical Rust, WITHOUT the `mod bx` helper module: `with_helpers` appends
  the helpers the example names, exactly as rs_print would), ``cpp`` (the
  C++ cxx_print emits for it) and ``text`` (the stdout both programs print);
* ``<!-- bx-refusals -->`` followed by a table whose rows are
  ``| ID | construct | `example` | `refusal` | files |``: a Rust example
  outside the subset and the located refusal emitrust-bx gives for it.  An
  example that does not start with an item keyword is a statement and is
  wrapped in `fn main() { .. }`;
* every `` `module:Name.attr` `` code anchor (module one of the emitrust_bx
  modules) and every `` `test/...` `` / `` `tools/...` `` / `` `scripts/...` ``
  path, which the tests resolve so a renamed function or a deleted test
  fails loudly instead of leaving a dangling pointer.
"""

import importlib
import os
import re

from emitrust_bx import fmt

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(os.path.dirname(HERE)))
RULES_DOC = os.path.join(REPO, "docs", "design", "rust-to-cpp-rules.md")

RULE_MARK = re.compile(r"^<!-- bx-rule: (\S+) -->$")
REFUSALS_MARK = "<!-- bx-refusals -->"
FENCE = re.compile(r"^```(\w*)$")
MODULES = (
    "cli",
    "crate",
    "cxx_import",
    "cxx_print",
    "fmt",
    "kernel",
    "normalize",
    "rs_lex",
    "rs_parse",
    "rs_print",
    "subset",
    "typecheck",
)
ANCHOR = re.compile(r"`(%s):([A-Za-z_][\w.]*)`" % "|".join(MODULES))
PATH = re.compile(r"`((?:test|tools|scripts|docs)/[\w./+-]+)`")
ITEM_STARTS = (
    "fn",
    "struct",
    "enum",
    "trait",
    "static",
    "use",
    "impl",
    "const",
    "mod",
    "pub",
    "type",
    "extern",
    "macro_rules",
    "unsafe",
    "#",
)


class DocError(Exception):
    pass


def read(path=RULES_DOC):
    with open(path, encoding="utf-8") as f:
        return f.read()


def _fenced(lines, i, lang, what):
    """The body of the fenced block of language ``lang`` that starts at the
    first non-blank line at or after ``i``; (text, index after it)."""
    while i < len(lines) and not lines[i].strip():
        i += 1
    m = FENCE.match(lines[i]) if i < len(lines) else None
    if not m or m.group(1) != lang:
        raise DocError("line %d: expected a ```%s block (%s)" % (i + 1, lang, what))
    j = i + 1
    while j < len(lines) and lines[j] != "```":
        j += 1
    if j == len(lines):
        raise DocError("line %d: unterminated ```%s block" % (i + 1, lang))
    return "".join(x + "\n" for x in lines[i + 1 : j]), j + 1


def rule_examples(text):
    """[{id, rust, cpp, out, line}] in document order."""
    lines = text.split("\n")
    out = []
    for i, line in enumerate(lines):
        m = RULE_MARK.match(line)
        if not m:
            continue
        rust, j = _fenced(lines, i + 1, "rust", m.group(1))
        cpp, j = _fenced(lines, j, "cpp", m.group(1))
        stdout, j = _fenced(lines, j, "text", m.group(1))
        out.append(
            {"id": m.group(1), "rust": rust, "cpp": cpp, "out": stdout, "line": i + 1}
        )
    return out


def _cells(row):
    """A markdown table row's cells; `\\|` is a literal bar inside a cell."""
    parts = re.split(r"(?<!\\)\|", row.strip())
    if parts and parts[0] == "":
        parts = parts[1:]
    if parts and parts[-1] == "":
        parts = parts[:-1]
    return [p.strip().replace("\\|", "|") for p in parts]


def _code(cell):
    """The text of an inline code span (`x` or `` x `` with inner backticks)."""
    m = re.match(r"^(`+)(.*)\1$", cell, re.S)
    if not m:
        raise DocError("not an inline code span: %r" % cell)
    body = m.group(2)
    if len(m.group(1)) > 1 and body.startswith(" ") and body.endswith(" "):
        body = body[1:-1]
    return body


def refusals(text):
    """[{id, construct, example, refusal, files}] from the refusal table."""
    lines = text.split("\n")
    try:
        i = lines.index(REFUSALS_MARK)
    except ValueError:
        raise DocError("no %s marker" % REFUSALS_MARK)
    i += 1
    while not lines[i].startswith("|"):
        i += 1
    rows = []
    for row in lines[i + 2 :]:  # skip the header and the |---| line
        if not row.startswith("|"):
            break
        c = _cells(row)
        if len(c) != 5:
            raise DocError("refusal row with %d cells: %s" % (len(c), row))
        rows.append(
            {
                "id": c[0],
                "construct": c[1],
                "example": _code(c[2]),
                "refusal": _code(c[3]),
                "files": c[4],
            }
        )
    return rows


def refusal_program(example):
    """The Rust program a refusal row's example stands for."""
    first = re.match(r"\s*(#|\w+)", example)
    if first and first.group(1) in ITEM_STARTS:
        return example + "\n"
    return "fn main() {\n    %s\n}\n" % example


def with_helpers(rust):
    """``rust`` plus the canonical `mod bx` for the helpers it names -- what
    rs_print emits and rs_parse requires (a `bx::f` without its definition is
    rustc E0433)."""
    used = set(re.findall(r"\bbx::(\w+)\(", rust))
    return rust + "\n" + fmt.bx_module(used) if used else rust


def anchors(text):
    """[(module, dotted name)] for every `module:Name.attr` anchor."""
    return sorted(set(ANCHOR.findall(text)))


def resolve_anchor(module, dotted):
    obj = importlib.import_module("emitrust_bx." + module)
    for part in dotted.split("."):
        obj = getattr(obj, part)
    return obj


def paths(text):
    """Every repo-relative path the document names in a code span."""
    return sorted(set(PATH.findall(text)))
