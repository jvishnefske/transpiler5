# Pins FR-285's subset growth for diagnostic I/O: `std::fprintf(stderr, ..)`
# <=> `eprint!(..)` (K.Print with err=True).  The census named this the top
# blocker of real C code (bzip2 and zlib report errors with fprintf(stderr)),
# and the charybdis work listed "diagnostic I/O" among its few real-code
# blockers.  The invariants, and why each is load-bearing:
#  * ONLY stderr: `fprintf(fp, ..)` / `fprintf(stdout, ..)` keep the importer's
#    existing `call to library function 'fprintf'` refusal, WORDED as before
#    (the census keys on `libfn:fprintf`), and a printf-family call used as a
#    value is still refused: C returns a count, `eprint!` returns nothing;
#  * the format is checked exactly like printf's (the same conversions, the
#    same argument-type refusals), because the two share one importer path;
#  * the two streams never merge: a program printing to both is accepted, each
#    stream is emitted in its own program order, and the bijection holds in
#    both directions (rs_parse accepts `eprint!` / `eprintln!`, rs_print emits
#    `eprint!`, cxx_print `std::print(stderr, ..)` / `std::println(stderr, ..)`
#    since FR-296);
#  * evaluation order: a stderr print is a PRINTING call for FR-263's
#    unsequenced-order analysis (two prints in one statement are refused
#    whichever streams they use: the interleaving of the two C++ evaluations
#    would be unspecified, and a console shows both streams in one order);
#  * DOUBLE VALIDATION: the real program is run natively and as the emitted
#    Rust and BOTH streams are compared, separately and byte for byte.
import shutil
import subprocess

import pytest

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
HEAD = "#include <cstdio>\n"


def imp(tmp_path, src, name="t.cpp"):
    p = tmp_path / name
    p.write_text(HEAD + src)
    prog, es = cli.load_cpp(str(p), "clang++")
    return prog, [(loc.line - 1, loc.col, m) for loc, m in es]


SRC = """int check(int x) {
    if (x < 0) {
        std::fprintf(stderr, "negative: %d\\n", x);
        return 0;
    }
    std::printf("ok %d\\n", x);
    return x;
}

int main() {
    check(3);
    check(-4);
    std::fprintf(stderr, "done %d %c\\n", 7, 'x');
    return 0;
}
"""


@needs_clang
def test_fprintf_stderr_imports_as_an_err_print(tmp_path):
    prog, es = imp(tmp_path, SRC)
    assert es == [], es
    prints = [n for n in K.walk(prog) if isinstance(n, K.Print)]
    assert [p.err for p in prints] == [True, False, True]
    assert cli.check_roundtrip(prog, "clang++") == []
    rs = RSP.rs_print(prog)
    assert 'eprint!("negative: {}\\n", x);' in rs
    assert 'print!("ok {}\\n", x);' in rs
    assert 'eprint!("done {} {}\\n"' in rs
    cx = CP.cxx_print(prog)
    assert 'std::println(stderr, "negative: {}", x);' in cx
    assert 'std::println("ok {}", x);' in cx


@needs_clang
def test_cxx_text_is_a_fixed_point(tmp_path):
    prog, es = imp(tmp_path, SRC)
    out = tmp_path / "o.cpp"
    out.write_text(CP.cxx_print(prog))
    again, errs = cli.load_cpp(str(out), "clang++")
    assert errs == []
    assert again == prog
    assert CP.cxx_print(again) == out.read_text()


def test_rust_side_parses_eprint_and_eprintln():
    src = (
        "fn main() {\n"
        '    eprint!("a {}\\n", 1);\n'
        '    eprintln!("b {}", 2);\n'
        '    println!("c");\n'
        "}\n"
    )
    prog = RP.rs_parse(src)
    prints = [n for n in K.walk(prog) if isinstance(n, K.Print)]
    assert [p.err for p in prints] == [True, True, False]
    out = RSP.rs_print(prog)
    assert 'eprint!("a {}\\n", 1);' in out
    assert 'eprint!("b {}\\n", 2);' in out
    assert 'print!("c\\n");' in out
    assert "eprintln" not in out
    assert RP.rs_parse(out) == prog
    assert 'std::println(stderr, "a {}", 1);' in CP.cxx_print(prog)


def test_eprint_checks_its_format_like_print():
    with pytest.raises(RP.ParseError) as ei:
        RP.rs_parse('fn main() {\n    eprint!("{} {}\\n", 1);\n}\n')
    assert "2 placeholders and 1 arguments" in ei.value.msg
    with pytest.raises(RP.ParseError):
        RP.rs_parse("fn main() {\n    eprint!(3);\n}\n")


# ---------------------------------------------------------------- refusals


@needs_clang
@pytest.mark.parametrize(
    "stmt",
    [
        'std::fprintf(stdout, "x\\n");',
        'std::FILE* f = nullptr;\n    std::fprintf(f, "x\\n");',
    ],
)
def test_other_streams_keep_the_library_call_refusal(tmp_path, stmt):
    prog, es = imp(tmp_path, "int main() {\n    %s\n    return 0;\n}\n" % stmt)
    assert prog is None
    assert any(
        m == "unsupported: call to library function 'fprintf'" for _, _, m in es
    ), es


@needs_clang
def test_fprintf_result_used_as_a_value_is_refused(tmp_path):
    src = 'int main() {\n    int n = std::fprintf(stderr, "x\\n");\n    return n - n;\n}\n'
    prog, es = imp(tmp_path, src)
    assert prog is None
    assert any("fprintf" in m for _, _, m in es), es


@needs_clang
def test_fprintf_argument_types_are_checked_like_printf(tmp_path):
    src = 'int main() {\n    long long a = 5;\n    std::fprintf(stderr, "%d\\n", a);\n    return 0;\n}\n'
    prog, es = imp(tmp_path, src)
    assert prog is None
    assert any("printf argument of type 'long long' for '%d'" in m for _, _, m in es), (
        es
    )


@needs_clang
def test_two_prints_in_one_statement_are_refused_whatever_the_streams(tmp_path):
    src = """int say(int a) {
    std::fprintf(stderr, "say %d\\n", a);
    return a;
}

int main() {
    int s = say(1) - say(2);
    std::printf("%d\\n", s);
    return 0;
}
"""
    prog, es = imp(tmp_path, src)
    assert prog is None
    assert any("two calls that may print in one statement" in m for _, _, m in es), es


# ------------------------------------------------ both streams, separately


def run(cmd, **kw):
    return subprocess.run(cmd, check=True, capture_output=True, text=True, **kw)


@needs_clang
@needs_rustc
def test_both_streams_match_natively_and_as_rust(tmp_path):
    src = tmp_path / "e.cpp"
    src.write_text(HEAD + SRC)
    prog, es = cli.load_cpp(str(src), "clang++")
    assert es == []
    native = tmp_path / "native"
    run(["clang++", "-std=c++23", str(src), "-o", str(native)])
    rs = tmp_path / "e.rs"
    rs.write_text(RSP.rs_print(prog))
    exe = tmp_path / "rs"
    run(["rustc", "-O", "--edition", "2021", "-A", "warnings", str(rs), "-o", str(exe)])
    a, b = run([str(native)]), run([str(exe)])
    assert a.stdout == b.stdout == "ok 3\n"
    assert a.stderr == b.stderr == "negative: -4\ndone 7 x\n"
