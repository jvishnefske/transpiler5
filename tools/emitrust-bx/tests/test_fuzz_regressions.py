# Pins the inputs the fuzz targets under tools/emitrust-bx/fuzz/ found: each
# once escaped the documented error channel (LexError / ParseError, the
# (loc, msg) list of rs_parse_all, or a None type from parse_cxx_type) as a
# bare ValueError or RecursionError.  rs_parse_all's contract is that it
# never raises; every rejection is located.
import pytest

from emitrust_bx import cxx_import as CI
from emitrust_bx import fmt
from emitrust_bx import kernel as K
from emitrust_bx import rs_parse as RP
from emitrust_bx.kernel import Loc
from emitrust_bx.rs_lex import LexError, lex, unescape_rust_str

LOC = Loc(1, 1)


@pytest.mark.parametrize(
    "body",
    [
        "\\u{zz}",  # not hex: int() raised ValueError
        "\\u{}",  # no digits
        "\\u{_1}",  # Rust: an underscore may not come first
        "\\u{1234567}",  # more than six hex digits
        "\\u{110000}",  # past the last code point: chr() raised ValueError
        "\\u{d800}",  # a surrogate is not a Rust char (was accepted)
        "\\u{DFFF}",
    ],
)
def test_bad_unicode_escape_is_a_lex_error(body):
    with pytest.raises(LexError):
        unescape_rust_str(body, LOC)


@pytest.mark.parametrize(
    "body, want",
    [
        ("\\u{41}", "A"),
        ("\\u{1_F6_00}", "\U0001f600"),
        ("\\u{10FFFF}", "\U0010ffff"),
        ("\\u{D7FF}", "퟿"),
        ("\\u{E000}", ""),
    ],
)
def test_good_unicode_escape(body, want):
    assert unescape_rust_str(body, LOC) == want


def test_non_ascii_digits_are_not_number_literals():
    # str.isdigit accepts both; int() raised on the first and read the
    # second as 3, which Rust would reject.
    with pytest.raises(LexError):
        lex("1²")
    with pytest.raises(LexError):
        lex("٣")
    assert [t.value for t in lex("12_3")[:-1]] == [123]


def _located_error(src):
    prog, errs = RP.rs_parse_all(src)
    assert prog is None
    assert errs
    assert all(isinstance(loc, Loc) for loc, _ in errs)
    return errs[0][1]


@pytest.mark.parametrize(
    "src",
    [
        "fn f() -> i32 { return 1²; }",
        'fn main() { println!("\\u{zz}"); }',
        'fn main() { println!("{:²}", 1i32); }',  # fmt width: int() raised
    ],
)
def test_rs_parse_all_reports_bad_literals(src):
    _located_error(src)


@pytest.mark.parametrize(
    "expr",
    [
        "(" * 200 + "1" + ")" * 200,  # parser recursion
        "-" * 2000 + "1",
        "+".join(["1"] * 3000),  # a loop-built chain: typecheck recursion
        "1i32" + ".abs()" * 3000,
        "1i32" + " as i64 as i32" * 1500,
        "{" * 2000 + "n",  # increment-block operand: incdec_block -> unary
    ],
)
def test_rs_parse_all_rejects_deep_nesting_with_a_location(expr):
    src = "fn f() -> i32 {\n    return %s;\n}\n" % expr
    assert _located_error(src) == "program nested too deeply"


def test_reasonable_nesting_still_parses():
    src = "fn f() -> i32 {\n    return %s;\n}\n" % ("(" * 30 + "1" + ")" * 30)
    assert RP.rs_parse(src).funcs()[0].body.stmts[0] == K.Return(K.IntLit(1, K.I32))
    RP.rs_parse("fn f() -> i32 {\n    return %s;\n}\n" % "+".join(["1"] * 150))


def test_rs_parse_surface_deep_increment_blocks_are_located():
    # fuzz_rs_parse_surface crash 20a07492 (CI run 53140786013): a run of
    # `{` in expression position raised RecursionError.
    src = "fn f(mut n: usize) -> i64 {\n    le< %sn {\n" % ("{" * 300)
    with pytest.raises(RP.ParseError) as ex:
        RP.rs_parse_surface(src)
    assert isinstance(ex.value.loc, Loc)
    assert ex.value.msg == "program nested too deeply"


def test_parse_cxx_type_deep_spellings_are_outside_the_subset():
    # Both raised RecursionError.
    assert CI.parse_cxx_type("int" + " &" * 3000) == (None, False)
    deep = "std::vector<" * 1000 + "int" + ">" * 1000
    assert CI.parse_cxx_type(deep) == (None, False)
    ok = "std::vector<" * 3 + "int" + ">" * 3
    assert CI.parse_cxx_type(ok)[0] == K.VecT(K.VecT(K.VecT(K.I32)))


def test_c_format_non_ascii_digit_is_not_a_width():
    with pytest.raises(fmt.FormatError):
        fmt.parse_c_format("%.²d")


@pytest.mark.parametrize(
    "sig",
    ["f: &impl Fn(i32) -> S", "f: &impl Fn(S) -> i32", "f: &mut impl FnMut(S)"],
)
def test_unknown_struct_in_a_callable_parameter_is_located(sig):
    # The struct path inside the Fn type was never resolved; the typecheck
    # then formatted the raw path and raised TypeError.
    src = "fn g(%s) -> i32 {\n    return 0;\n}\n" % sig
    assert _located_error(src) == "unsupported: type `S`"


def test_unknown_type_of_a_constant_is_located():
    # A constant's declared type was never resolved: `i33` stayed a raw
    # struct path and the typecheck raised TypeError formatting it.
    src = "const k: i33 = 10;\n\nfn main() {\n    let x: i32 = k + 1;\n}\n"
    assert _located_error(src) == "unsupported: type `i33`"
