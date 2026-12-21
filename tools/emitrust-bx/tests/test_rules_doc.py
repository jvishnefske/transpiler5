"""docs/design/rust-to-cpp-rules.md is executable: this file runs it.

INTENT.  The rules document states, Rust first, what emitrust-bx prints for
every construct of its safe-Rust fragment.  A rule whose example was typed
by hand is a claim about the tool; a rule whose example is RUN is a
measurement of it.  These tests pin four invariants, so the document cannot
drift from the code:

1. every rule's `rust` block is the canonical Rust (rs_print o rs_parse is
   the identity on it), its `cpp` block is byte-for-byte what cxx_print
   emits for that Kernel term, and cxx_import of the `cpp` block through
   real clang gives the SAME Kernel term back (the bijection laws, on the
   documented examples);
2. both programs, built by rustc and clang++, print the documented `text`
   block -- the behavioural oracle, since equal Kernel terms say nothing
   about what either compiler does with the two spellings;
3. every refusal row's Rust example is refused with exactly the documented
   message, and the refusal is LOCATED;
4. the rules are COMPLETE over the Kernel: every node class, scalar type,
   operator, algorithm and loop mode occurs in some rule's example, so a
   construct added to the Kernel without a documented rule fails here.

Code anchors and test paths named in the document are resolved too.
"""

import dataclasses
import os
import shutil
import subprocess

import pytest
import ruledoc
from emitrust_bx import cli
from emitrust_bx import cxx_print as CP
from emitrust_bx import kernel as K
from emitrust_bx import rs_parse as RP
from emitrust_bx import rs_print as RSP

needs_clang = pytest.mark.skipif(
    shutil.which("clang++") is None, reason="clang++ not on PATH"
)
needs_rustc = pytest.mark.skipif(
    shutil.which("rustc") is None, reason="rustc not on PATH"
)

TEXT = ruledoc.read()
RULES = ruledoc.rule_examples(TEXT)
REFUSALS = ruledoc.refusals(TEXT)
RULE_IDS = [r["id"] for r in RULES]


def parse(rule):
    prog, errs = RP.rs_parse_all(ruledoc.with_helpers(rule["rust"]))
    assert errs == [], "%s (line %d): %s" % (rule["id"], rule["line"], errs)
    return prog


# ------------------------------------------------------------------ structure


def test_rule_and_refusal_ids_are_unique_and_ordered():
    """RC1..RCn and X1..Xn, each once, in document order (a rule without
    an example block -- RC2, RC9, RC40 -- is covered by another rule's)."""
    nums = [int(i[2:]) for i in RULE_IDS]
    assert all(i.startswith("RC") for i in RULE_IDS)
    assert nums == sorted(set(nums))
    assert len(RULES) >= 37
    xs = [r["id"] for r in REFUSALS]
    assert xs == ["X%d" % (i + 1) for i in range(len(xs))]
    assert len(REFUSALS) >= 76


def test_every_rule_heading_is_numbered_once():
    """Every `#### RCn` heading 1..N exists exactly once, and every example
    marker belongs to a heading of the same number."""
    heads = [
        int(line.split()[1][2:])
        for line in TEXT.split("\n")
        if line.startswith("#### RC")
    ]
    assert heads == list(range(1, len(heads) + 1))
    assert set(int(i[2:]) for i in RULE_IDS) <= set(heads)


def test_code_anchors_resolve():
    """Every `module:Name.attr` the document cites exists in the tool."""
    found = ruledoc.anchors(TEXT)
    assert len(found) >= 160
    for module, dotted in found:
        ruledoc.resolve_anchor(module, dotted)


def test_cited_paths_exist():
    """Every test, tool or script path the document cites is in the tree."""
    found = ruledoc.paths(TEXT)
    assert len(found) >= 70
    missing = [p for p in found if not os.path.exists(os.path.join(ruledoc.REPO, p))]
    assert missing == []


# ------------------------------------------------------------------ parser


def test_doc_parser_rejects_a_marker_without_its_blocks():
    with pytest.raises(ruledoc.DocError):
        ruledoc.rule_examples("<!-- bx-rule: RC1 -->\n```rust\nfn main() {}\n```\n")
    with pytest.raises(ruledoc.DocError):
        ruledoc.rule_examples("<!-- bx-rule: RC1 -->\n```rust\nfn main() {}\n")
    with pytest.raises(ruledoc.DocError):
        ruledoc.refusals("no table here")
    with pytest.raises(ruledoc.DocError):
        ruledoc.refusals(
            "<!-- bx-refusals -->\n\n| a | b |\n|---|---|\n| X1 | only two |\n"
        )
    with pytest.raises(ruledoc.DocError):
        ruledoc._code("not code")


def test_doc_parser_reads_cells_and_wraps_statements():
    rows = ruledoc.refusals(
        "<!-- bx-refusals -->\n\n| ID | c | e | r | f |\n|---|---|---|---|---|\n"
        "| X1 | closure | `let f = \\|a\\| a;` | `` unsupported: `x` `` | 3 / 4 |\n\nend\n"
    )
    assert rows == [
        {
            "id": "X1",
            "construct": "closure",
            "example": "let f = |a| a;",
            "refusal": "unsupported: `x`",
            "files": "3 / 4",
        }
    ]
    assert ruledoc.refusal_program("let a = 1;") == "fn main() {\n    let a = 1;\n}\n"
    assert ruledoc.refusal_program("enum E {}") == "enum E {}\n"
    assert ruledoc.refusal_program("#[x] struct S;") == "#[x] struct S;\n"
    assert ruledoc.with_helpers("fn main() {}\n") == "fn main() {}\n"
    assert "pub fn chr" in ruledoc.with_helpers("fn main() { bx::chr(65); }\n")


# ------------------------------------------------------------------ rules


@pytest.mark.parametrize("rule", RULES, ids=RULE_IDS)
def test_rule_rust_is_canonical_and_prints_the_documented_cpp(rule):
    prog = parse(rule)
    assert RSP.rs_print(prog) == ruledoc.with_helpers(rule["rust"])
    assert CP.cxx_print(prog) == rule["cpp"]


@needs_clang
@pytest.mark.parametrize("rule", RULES, ids=RULE_IDS)
def test_rule_cpp_imports_to_the_same_kernel(rule, tmp_path):
    """Law 1 on the C++ side for the documented text: the `cpp` block is in
    the subset (no residual) and is the same Kernel term as the `rust` block."""
    prog = parse(rule)
    src = tmp_path / (rule["id"] + ".cpp")
    src.write_text(rule["cpp"])
    back, errs = cli.load_cpp(str(src), "clang++")
    assert errs == []
    assert back == prog


@needs_clang
@needs_rustc
@pytest.mark.parametrize("rule", RULES, ids=RULE_IDS)
def test_rule_runs_identically(rule, tmp_path):
    """rustc and clang++ builds of the two blocks print the documented
    output (ASan/UBSan on the C++ side: the example must be UB-free)."""
    rs = tmp_path / "r.rs"
    rs.write_text(ruledoc.with_helpers(rule["rust"]))
    cx = tmp_path / "c.cpp"
    cx.write_text(rule["cpp"])
    subprocess.run(
        [
            "rustc",
            "-O",
            "--edition",
            "2021",
            "-A",
            "warnings",
            str(rs),
            "-o",
            str(tmp_path / "r"),
        ],
        check=True,
        capture_output=True,
    )
    subprocess.run(
        [
            "clang++",
            "-std=c++23",
            "-fsanitize=address,undefined",
            "-fno-sanitize-recover=all",
            str(cx),
            "-o",
            str(tmp_path / "c"),
        ],
        check=True,
        capture_output=True,
    )
    r = subprocess.run([str(tmp_path / "r")], capture_output=True, text=True)
    c = subprocess.run([str(tmp_path / "c")], capture_output=True, text=True)
    assert (r.returncode, c.returncode) == (0, 0), c.stderr
    assert r.stdout == rule["out"]
    assert c.stdout == rule["out"]


# ------------------------------------------------------------------ refusals


@pytest.mark.parametrize("row", REFUSALS, ids=[r["id"] for r in REFUSALS])
def test_refusal_is_located_and_worded_as_documented(row):
    prog, errs = RP.rs_parse_all(ruledoc.refusal_program(row["example"]))
    assert prog is None, "accepted: " + row["example"]
    assert errs, "accepted: " + row["example"]
    loc, msg = errs[0]
    assert loc is not None
    assert loc.line >= 1
    assert loc.col >= 1
    assert msg == row["refusal"]


# ------------------------------------------------------------------ coverage


def _all_nodes():
    out = []
    for rule in RULES:
        out.extend(K.walk(parse(rule)))
    return out


def _types(nodes):
    seen = set()

    def add(t):
        if isinstance(t, K.TYPE_CLASSES):
            seen.add(type(t))
            if isinstance(t, K.Prim):
                seen.add(t)
            for f in dataclasses.fields(t):
                v = getattr(t, f.name)
                for x in v if isinstance(v, tuple) else (v,):
                    add(x)

    for n in nodes:
        if not dataclasses.is_dataclass(n):
            continue
        for f in dataclasses.fields(n):
            add(getattr(n, f.name))
    return seen


def test_every_kernel_construct_has_a_rule():
    """Completeness: the closed sums of kernel.py, minus the Surface-IR
    seam (Residual*: never printed) and the Rust-surface `Borrow` (removed
    by normalization: its rule is RC15's `&x` spelling)."""
    nodes = _all_nodes()
    classes = {type(n) for n in nodes}
    surface_only = {K.ResidualExpr, K.ResidualStmt, K.Borrow}
    exprs = set(K.Expr.__args__) - surface_only
    stmts = set(K.Stmt.__args__) - surface_only
    assert exprs - classes == set()
    assert stmts - classes == set()
    assert {K.Func, K.StructDef, K.FieldDef, K.ConstItem, K.Param} <= classes
    assert {K.Text, K.Spec} <= classes

    seen_types = _types(nodes)
    assert set(K.TYPE_CLASSES) - seen_types == set()
    assert set(K.ALL_PRIMS + (K.UNIT,)) - seen_types == set()

    ops = {n.op for n in nodes if isinstance(n, K.Binary)} | {
        n.op for n in nodes if isinstance(n, (K.CompoundAssign, K.CompoundStore))
    }
    assert set(K.BINARY_OPS) - ops == set()
    assert {n.op for n in nodes if isinstance(n, K.Unary)} == set(K.UNARY_OPS)
    assert {n.op for n in nodes if isinstance(n, K.Alg)} == set(K.ALG_OPS)
    assert {n.op for n in nodes if isinstance(n, K.AlgStmt)} == set(K.ALG_STMT_OPS)
    assert {n.op for n in nodes if isinstance(n, K.MinMax)} == {"max", "min"}
    assert {n.mode for n in nodes if isinstance(n, K.ForEach)} == set(K.FOREACH_MODES)
    assert {n.kind for n in nodes if isinstance(n, K.Spec)} == set(K.SPEC_KINDS)
    assert {(n.op, n.post) for n in nodes if isinstance(n, K.IncDec)} >= {
        ("add", False),
        ("add", True),
        ("sub", False),
        ("sub", True),
    }
    recv = {n.recv for n in nodes if isinstance(n, K.Func)}
    assert recv >= set(K.RECV_KINDS) | {""}
    assert {n.move for n in nodes if isinstance(n, K.Closure)} == {True, False}
    assert {n.internal for n in nodes if isinstance(n, K.Func)} == {True, False}
