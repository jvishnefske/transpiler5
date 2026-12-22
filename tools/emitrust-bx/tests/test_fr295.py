# Pins FR-295: emitrust-bx's range-based for over a std::string by char
# COPY, `for (char c : s)` / `for (const char c : s)` <=> `for [mut] c in
# bx::bytes(&s)`.  The invariants, and why each is load-bearing:
#  * the loop variable is C++'s (signed) char, the Kernel's i8: `bx::bytes`
#    hands out each byte `as i8`, which is exact under the String ASCII
#    invariant (the same argument as FR-284's `bx::byte_at`);
#  * the round trip is the identity both ways: the C++ import, the Rust
#    printer, the Rust parser and the C++ printer agree on one Kernel term
#    (a ForEach over a STRING place in 'copy' mode), so `--check-roundtrip`
#    holds for programs that use it;
#  * a REFERENCE loop variable over a string (`const char&` / `char&`) has no
#    safe Rust image (a String's byte cannot be borrowed as an i8) and stays a
#    located refusal on both sides, as does `bx::bytes(&mut s)`;
#  * the body still may not modify the string it walks (C++ iterator
#    invalidation), the vector rule.
import shutil

import pytest

from emitrust_bx import cli
from emitrust_bx import cxx_print as CP
from emitrust_bx import kernel as K
from emitrust_bx import rs_parse as RP
from emitrust_bx import rs_print as RSP
from emitrust_bx import typecheck as TC

needs_clang = pytest.mark.skipif(
    shutil.which("clang++") is None, reason="clang++ not on PATH"
)

V = K.Var
HEAD = "#include <cstdio>\n#include <string>\n"


def walk(mutable, body=()):
    """`fn main` declaring `s` and walking it by char copy."""
    return K.Program(
        (
            K.Func(
                "main",
                (),
                K.UNIT,
                K.Block(
                    (
                        K.Let("s", K.STRING, True, K.StrFrom("ab")),
                        K.Let("n", K.I32, True, K.IntLit(0, K.I32)),
                        K.ForEach("c", mutable, "copy", V("s"), K.Block(tuple(body))),
                    )
                ),
            ),
        )
    )


def count(c):
    """`n += c as i32;` -- the loop variable read as an int."""
    return K.CompoundAssign("add", "n", K.Cast(K.I32, V(c)))


def test_kernel_element_of_a_string_is_a_signed_char():
    assert K.foreach_elem(K.STRING) == K.I8
    assert K.foreach_elem(K.VecT(K.I64)) == K.I64
    assert K.foreach_elem(K.I32) is None


def test_printers_spell_both_sides():
    p = walk(False, (count("c"),))
    assert TC.check(p) == []
    rust = RSP.rs_print(p)
    assert "for c in bx::bytes(&s) {" in rust
    assert "pub fn bytes(s: &str) -> Vec<i8> {" in rust
    assert "unsafe" not in rust
    cpp = CP.cxx_print(p)
    assert "for (const char c : s) {" in cpp
    mut = walk(True, (count("c"),))
    assert "for mut c in bx::bytes(&s) {" in RSP.rs_print(mut)
    assert "for (char c : s) {" in CP.cxx_print(mut)


def test_rust_round_trip_is_the_identity():
    for mutable in (False, True):
        rust = RSP.rs_print(walk(mutable, (count("c"),)))
        prog_, errs = RP.rs_parse_all(rust)
        assert errs == []
        assert RSP.rs_print(prog_) == rust


def test_helper_only_when_used():
    p = K.Program(
        (
            K.Func(
                "main",
                (),
                K.UNIT,
                K.Block((K.Let("s", K.STRING, False, K.StrFrom("ab")),)),
            ),
        )
    )
    assert "bx::bytes" not in RSP.rs_print(p)
    assert "fn bytes" not in RSP.rs_print(p)


def test_reference_mode_over_a_string_is_refused():
    p = K.Program(
        (
            K.Func(
                "main",
                (),
                K.UNIT,
                K.Block(
                    (
                        K.Let("s", K.STRING, False, K.StrFrom("ab")),
                        K.ForEach("c", False, "ref", V("s"), K.Block(())),
                    )
                ),
            ),
        )
    )
    assert [m for _, m in TC.check(p)] == [
        "unsupported: range-based for over a std::string by reference "
        "(only a char copy, `for (char c : s)`)"
    ]


def test_body_may_not_modify_the_walked_string():
    p = walk(False, (K.PushByte(V("s"), V("c")),))
    assert any("modifies 's'" in m for _, m in TC.check(p))


def test_rust_side_mutable_borrow_is_refused():
    src = (
        "fn main() {\n"
        '    let mut s: String = String::from("ab");\n'
        "    for c in bx::bytes(&mut s) {\n"
        '        print!("{}\\n", c as i32);\n'
        "    }\n"
        "}\n"
    )
    prog_, errs = RP.rs_parse_all(src)
    assert prog_ is None
    assert [m for _, m in errs] == [
        "unsupported: `bx::bytes(&mut ..)` (it reads the string)"
    ]


def imp(tmp_path, src):
    p = tmp_path / "t.cpp"
    p.write_text(src)
    return cli.load_cpp(str(p), "clang++")


@needs_clang
def test_cxx_import_reads_char_copies(tmp_path):
    prog_, errs = imp(
        tmp_path,
        HEAD + "int sum(const std::string& s) {\n"
        "    int t = 0;\n"
        "    for (const char c : s) {\n"
        "        t += c;\n"
        "    }\n"
        "    return t;\n"
        "}\n"
        "int main() {\n"
        '    std::string s = "ab";\n'
        "    for (char c : s) {\n"
        "        c = static_cast<char>(c + 1);\n"
        '        std::printf("%d\\n", static_cast<int>(c));\n'
        "    }\n"
        '    std::printf("%d\\n", sum(s));\n'
        "    return 0;\n}\n",
    )
    assert errs == []
    sum_, main = prog_.funcs()
    loop = sum_.body.stmts[1]
    assert isinstance(loop, K.ForEach)
    assert (loop.var, loop.mutable, loop.mode, loop.iterable) == (
        "c",
        False,
        "copy",
        V("s"),
    )
    loop = main.body.stmts[1]
    assert (loop.mutable, loop.mode) == (True, "copy")
    rust = RSP.rs_print(prog_)
    assert "for c in bx::bytes(s) {" in rust  # `s` is already a reference
    assert "for mut c in bx::bytes(&s) {" in rust
    back, errs = RP.rs_parse_all(rust)
    assert errs == []
    assert CP.cxx_print(back) == CP.cxx_print(prog_)


@needs_clang
@pytest.mark.parametrize("decl", ["const char& c", "char& c"])
def test_cxx_reference_loop_variable_is_located(tmp_path, decl):
    prog_, errs = imp(
        tmp_path,
        HEAD + "int main() {\n"
        '    std::string s = "ab";\n'
        "    int n = 0;\n"
        "    for (" + decl + " : s) {\n"
        "        n += c;\n"
        "    }\n"
        "    return 0;\n}\n",
    )
    assert prog_ is None
    assert [(str(ln), m) for ln, m in errs] == [
        (
            "6:5",
            "unsupported: range-based for over a std::string by reference (only a char copy, "
            "`for (char c : s)`)",
        )
    ]
