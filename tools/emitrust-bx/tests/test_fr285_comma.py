# Pins FR-285's R6 comma-stmt (opt-in `--normalize`): a comma expression in
# STATEMENT position is the two statements.  The invariants, and why each is
# load-bearing:
#  * DEFAULT OFF is unchanged: without --normalize a statement-level comma
#    keeps its `unsupported: comma operator` refusal (the census keys on it);
#  * the rewrite is a SUBSTITUTION and is tested as one: `a, b;` normalized is
#    the SAME Kernel term as `a; b;` -- the comma operator sequences its left
#    operand before its right and a statement discards both values, so nothing
#    downstream can tell;
#  * a comma in VALUE position (an argument, a condition, an initializer, an
#    array index) is not a statement and keeps its refusal: its left operand's
#    value is discarded but the right is used, which no statement spells;
#  * it composes: the step of a non-canonical `for` is a statement of R1's
#    while body, so `for (..; ..; i++, j--)` needs R1 and R6 together, and a
#    do-while body's `x >>= 1, y <<= 1;` needs R2 and R6 -- the two shapes zlib
#    and bzip2 actually contain (trees.c `bi_reverse`);
#  * the output obeys the bijection laws (re-imports WITHOUT --normalize);
#  * DOUBLE VALIDATION: a seeded generator of comma statements, comma steps
#    and nested commas (UB-free: unsigned arithmetic, bounded counters) is
#    compiled natively BEFORE normalization and as the emitted Rust, stdout
#    byte-identical.
import random
import shutil
import subprocess

import pytest

from emitrust_bx import cli
from emitrust_bx import cxx_print as CP
from emitrust_bx import normalize as NZ
from emitrust_bx import rs_print as RSP

needs_clang = pytest.mark.skipif(
    shutil.which("clang++") is None, reason="clang++ not on PATH"
)
needs_rustc = pytest.mark.skipif(
    shutil.which("rustc") is None, reason="rustc not on PATH"
)
HEAD = "#include <cstdio>\n"


def imp(tmp_path, src, normalize=True, name="t.cpp"):
    p = tmp_path / name
    p.write_text(HEAD + src)
    notes = []
    prog, es = cli.load_cpp(str(p), "clang++", normalize, notes)
    return (
        prog,
        [(loc.line - 1, loc.col, m) for loc, m in es],
        [(loc.line - 1, loc.col, m) for loc, m in notes],
    )


COMMA = """int f(int a) {
    int x = a;
    int y = 2;
    x += 1, y *= x;
    return x + y;
}

int main() {
    std::printf("%d\\n", f(3));
    return 0;
}
"""
SPLIT = COMMA.replace("x += 1, y *= x;", "x += 1;\n    y *= x;")


@needs_clang
def test_default_off_keeps_the_refusal(tmp_path):
    prog, es, notes = imp(tmp_path, COMMA, normalize=False)
    assert prog is None
    assert notes == []
    assert [e for e in es if e[2] == "unsupported: comma operator"] == [
        (4, 5, "unsupported: comma operator")
    ]


@needs_clang
def test_comma_statement_is_the_two_statements(tmp_path):
    prog, es, notes = imp(tmp_path, COMMA)
    assert es == [], es
    assert [n[2] for n in notes] == ["normalized: comma-stmt"]
    split, es2, notes2 = imp(tmp_path, SPLIT, name="s.cpp")
    assert es2 == []
    assert notes2 == []
    assert prog == split
    assert RSP.rs_print(prog) == RSP.rs_print(split)
    assert CP.cxx_print(prog) == CP.cxx_print(split)


@needs_clang
def test_nested_commas_split_left_to_right(tmp_path):
    src = """int f(int a) {
    int x = a;
    int y = 0;
    int z = 0;
    x += 1, y = x * 2, z = y + x;
    return x + y + z;
}

int main() {
    std::printf("%d\\n", f(3));
    return 0;
}
"""
    prog, es, notes = imp(tmp_path, src)
    assert es == [], es
    assert [n[2] for n in notes] == ["normalized: comma-stmt"] * 2
    want, es2, _ = imp(
        tmp_path,
        src.replace(
            "x += 1, y = x * 2, z = y + x;", "x += 1;\n    y = x * 2;\n    z = y + x;"
        ),
        name="w.cpp",
    )
    assert es2 == []
    assert prog == want


@needs_clang
def test_comma_in_an_unbraced_if_body(tmp_path):
    src = """int f(int a) {
    int x = a;
    int y = 0;
    if (a > 1)
        x += 1, y += 2;
    return x + y;
}

int main() {
    std::printf("%d\\n", f(3));
    return 0;
}
"""
    prog, es, notes = imp(tmp_path, src)
    assert es == [], es
    assert "if a > 1 {" in RSP.rs_print(prog)


@needs_clang
def test_comma_step_of_a_for_needs_r1_and_r6_together(tmp_path):
    src = """int f(int n) {
    int s = 0;
    for (int i = 0, j = n; i < j; i += 2, j--) {
        s += i * j;
    }
    return s;
}

int main() {
    std::printf("%d\\n", f(20));
    return 0;
}
"""
    prog, es, notes = imp(tmp_path, src)
    assert es == [], es
    assert [n[2] for n in notes] == [
        "normalized: for->while",
        "normalized: comma-stmt",
    ]
    assert cli.check_roundtrip(prog, "clang++") == []
    rs = RSP.rs_print(prog)
    assert "i += 2;" in rs
    assert "j -= 1;" in rs


@needs_clang
@pytest.mark.parametrize(
    "stmt",
    [
        "int y = (x += 1, x * 2);",
        "int y = 0;\n    y = (x += 1, x * 2);",
        "if ((x += 1, x) > 3) {\n        x = 0;\n    }",
        'std::printf("%d\\n", (x += 1, x));',
    ],
)
def test_comma_as_a_value_keeps_its_refusal(tmp_path, stmt):
    prog, es, notes = imp(
        tmp_path, "int main() {\n    int x = 1;\n    %s\n    return 0;\n}\n" % stmt
    )
    assert prog is None
    assert any(m == "unsupported: comma operator" for _, _, m in es), es


@needs_clang
def test_output_reimports_without_normalize(tmp_path):
    prog, es, _ = imp(tmp_path, COMMA)
    assert es == []
    assert cli.check_roundtrip(prog, "clang++") == []
    out = tmp_path / "o.cpp"
    out.write_text(CP.cxx_print(prog))
    again, errs = cli.load_cpp(str(out), "clang++")
    assert errs == []
    assert again == prog


def test_comma_parts_matches_only_a_binary_comma():
    a, b = {"kind": "X"}, {"kind": "Y"}
    assert NZ.comma_parts(
        {"kind": "BinaryOperator", "opcode": ",", "inner": [a, b]}
    ) == (a, b)
    assert (
        NZ.comma_parts({"kind": "BinaryOperator", "opcode": "+", "inner": [a, b]})
        is None
    )
    assert NZ.comma_parts({"kind": "CXXOperatorCallExpr", "inner": [a, b]}) is None
    assert (
        NZ.comma_parts({"kind": "BinaryOperator", "opcode": ",", "inner": [a]}) is None
    )


# ------------------------------------------------- seeded differential test


def generate(seed, count):
    rng = random.Random(seed)
    out = [HEAD]
    for k in range(count):
        a, b, m = rng.randint(1, 9), rng.randint(1, 9), rng.randint(2, 7)
        shape = rng.randrange(5)
        if shape == 0:  # plain comma statement chain
            body = (
                "    unsigned x = n, y = %d, z = 1;\n"
                "    x = x * %du + 1u, y += x, z ^= y, x %%= 10007u;\n"
                "    return (x + y + z) %% 10007u;\n" % (a, m)
            )
        elif shape == 1:  # comma step: R1 + R6
            body = (
                "    unsigned s = 0;\n"
                "    for (unsigned i = 0, j = n %% 40u; i < j; i += %du, j -= 1u) {\n"
                "        s = (s * 31u + i * j + %du) %% 10007u;\n"
                "    }\n"
                "    return s;\n" % (m, a)
            )
        elif shape == 2:  # do-while body with a comma: R2 + R6
            body = (
                "    unsigned c = n %% 5000u + 1u, r = %du;\n"
                "    int len = %d;\n"
                "    do {\n"
                "        r |= c & 1u;\n"
                "        c >>= 1, r <<= 1;\n"
                "    } while (--len > 0);\n"
                "    return (r >> 1) %% 10007u;\n" % (a, b + 2)
            )
        elif shape == 3:  # unbraced if/else with commas
            body = (
                "    unsigned x = n, y = 0;\n"
                "    if (n %% 2u == 0u)\n"
                "        x += %du, y += x;\n"
                "    else\n"
                "        x ^= %du, y ^= x;\n"
                "    return (x * 3u + y) %% 10007u;\n" % (a, b)
            )
        else:  # a comma step that touches a counter the body also reads
            body = (
                "    unsigned s = 1;\n"
                "    for (unsigned i = 1; i < 30u; i += 3u, s += i) {\n"
                "        s = (s * %du + i + n) %% 10007u;\n"
                "    }\n"
                "    return s;\n" % (m + 1)
            )
        out.append("unsigned g%d(unsigned n) {\n%s}\n\n" % (k, body))
    out.append("int main() {\n")
    for k in range(count):
        for n in (0, 1, 7, 100, 4099):
            out.append(
                '    std::printf("g%d(%d) = %%u\\n", g%d(%du));\n' % (k, n, k, n)
            )
    out.append("    return 0;\n}\n")
    return "".join(out)


def _run_cxx(tmp_path, name, text):
    src = tmp_path / (name + ".cpp")
    src.write_text(text)
    exe = tmp_path / name
    subprocess.run(
        ["clang++", "-std=c++23", "-O1", str(src), "-o", str(exe)],
        check=True,
        capture_output=True,
    )
    return subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout


def test_generator_covers_every_shape():
    text = generate(2856, 40)
    assert text == generate(2856, 40)
    for needle in (
        ", y += x, z ^= y",
        "i += ",
        "c >>= 1, r <<= 1;",
        "else\n",
        "s += i)",
    ):
        assert needle in text, needle


@needs_clang
@needs_rustc
def test_generated_programs_byte_identical_before_and_after(tmp_path):
    count = 40
    text = generate(2856, count)
    orig = tmp_path / "orig.cpp"
    orig.write_text(text)
    _, es0 = cli.load_cpp(str(orig), "clang++")
    assert es0  # outside the subset without --normalize
    notes = []
    prog, es = cli.load_cpp(str(orig), "clang++", True, notes)
    assert es == [], es[:3]
    kinds = {n[1] for n in notes}
    assert {
        "normalized: comma-stmt",
        "normalized: for->while",
        "normalized: do-while",
    } <= kinds
    assert cli.check_roundtrip(prog, "clang++") == []
    want = _run_cxx(tmp_path, "orig", text)
    assert want.count("\n") == count * 5
    assert _run_cxx(tmp_path, "norm", CP.cxx_print(prog)) == want
    rs = tmp_path / "norm.rs"
    rs.write_text(RSP.rs_print(prog))
    assert "unsafe" not in rs.read_text()
    exe = tmp_path / "norm_rs"
    subprocess.run(
        ["rustc", "-O", "--edition", "2021", "-A", "warnings", str(rs), "-o", str(exe)],
        check=True,
        capture_output=True,
    )
    assert (
        subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout
        == want
    )
