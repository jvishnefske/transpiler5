# Pins FR-284: the executable definition of the C++ subset (`--check-subset`,
# subset.py), the validation script's bookkeeping (scripts/bx-validate-
# subset.py), and the three soundness repairs the validation found.  The
# invariants, and why each is load-bearing:
#  * a verdict is one of canonical / normal-form / out / clang / law, and the
#    exit status of `emitrust-bx --check-subset` is a function of it alone
#    (0 / 3 / 1 / 1 / 2): `law` is a failure of the TOOL (the importer
#    accepted a program whose Kernel term does not round-trip) and must never
#    share a status with an ordinary "outside";
#  * "canonical" is decided by TOKENS (comments and whitespace are the
#    formatter's), so a reformatted file is still in and a renamed one is not,
#    and a non-canonical file is LOCATED by its first differing token;
#  * FR-284's repairs: `v.pop_back()` on an empty vector and `static_cast<T>`
#    of an out-of-range double are UNDEFINED in C++, so the Rust image must
#    PANIC there (`v.pop().unwrap()`, `bx::f64_to_T`) instead of the silent
#    defined answer a bare `v.pop()` / `as` gives; `s[s.size()]` is DEFINED
#    in C++ (reads '\0'), so the Rust image (`bx::byte_at`) must return 0, not
#    panic.  The old spellings are located refusals, never silently accepted;
#  * the validation ledger is a ratchet in both directions and refuses to
#    record a defect or an unexplained `diverges-loud`.
import importlib.util
import os
import shutil

import pytest

from emitrust_bx import cli
from emitrust_bx import cxx_print as CP
from emitrust_bx import kernel as K
from emitrust_bx import rs_parse as RP
from emitrust_bx import rs_print as RSP
from emitrust_bx import subset as S

needs_clang = pytest.mark.skipif(
    shutil.which("clang++") is None, reason="clang++ not on PATH"
)
REPO = os.path.dirname(
    os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
)

CANON = """#include <cstdio>

int add(int a, int b) {
    return a + b;
}

int main() {
    std::printf("%d\\n", add(1, 2));
    return 0;
}
"""


def write(tmp_path, src, name="t.cpp"):
    p = tmp_path / name
    p.write_text(src)
    return str(p)


def load_validator():
    spec = importlib.util.spec_from_file_location(
        "bx_validate_subset", os.path.join(REPO, "scripts", "bx-validate-subset.py")
    )
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


# ------------------------------------------------------------------ tokens


def test_cxx_tokens_ignore_whitespace_and_comments():
    a = S.cxx_tokens("int  x = 1; // note\n/* b */ int y;\n")
    b = S.cxx_tokens("int x=1;int y;")
    assert [t[0] for t in a] == [t[0] for t in b]
    assert a[0] == ("int", 1, 1)
    assert S.first_difference(a, b) is None


def test_cxx_tokens_keep_strings_numbers_and_operators_whole():
    toks = [t[0] for t in S.cxx_tokens("x <<= 0x1F; s = \"a//b\"; c = '\\n'; 1.5e+3;")]
    assert toks == [
        "x",
        "<<=",
        "0x1F",
        ";",
        "s",
        "=",
        '"a//b"',
        ";",
        "c",
        "=",
        "'\\n'",
        ";",
        "1.5e+3",
        ";",
    ]


def test_cxx_tokens_reject_a_stray_character():
    with pytest.raises(S.TokenError):
        S.cxx_tokens("int x = `;")


def test_rust_tokens_use_the_tools_lexer():
    assert [t[0] for t in S.rust_tokens("fn main() { }")] == [
        "fn",
        "main",
        "(",
        ")",
        "{",
        "}",
    ]


def test_first_difference_locates_in_the_source():
    src = S.cxx_tokens("int a;\nint  b;\n")
    can = S.cxx_tokens("int a;\nint c;\n")
    assert S.first_difference(src, can) == (2, 6, "b", "c")


def test_first_difference_when_one_side_is_a_prefix():
    longer = S.cxx_tokens("int a; int b;")
    shorter = S.cxx_tokens("int a;")
    assert S.first_difference(longer, shorter) == (1, 8, "int", "<end of file>")
    assert S.first_difference(shorter, longer) == (1, 6, "<end of file>", "int")
    assert S.first_difference([], longer)[2] == "<end of file>"


# ------------------------------------------------------------------ verdicts


@needs_clang
def test_canonical_file_is_in(tmp_path):
    p = write(tmp_path, CANON)
    v = S.check_cpp(p)
    assert v.status == S.CANONICAL
    assert v.accepted
    assert v.diff is None
    assert S.summary(p, v).endswith("in the subset (canonical)")


@needs_clang
def test_reformatted_canonical_file_is_still_canonical(tmp_path):
    squashed = CANON.replace("\n\n", "\n").replace("    ", "  ") + "// trailing\n"
    assert S.check_cpp(write(tmp_path, squashed)).status == S.CANONICAL


@needs_clang
def test_implicit_conversion_is_accepted_but_not_canonical(tmp_path):
    src = CANON.replace("return a + b;", "unsigned char c = a + b;\n    return c;")
    v = S.check_cpp(write(tmp_path, src))
    assert v.status == S.NORMAL_FORM
    assert v.accepted
    line, col, found, canon = v.diff
    assert found != canon
    assert line >= 1
    assert col >= 1
    assert "accepted, not canonical" in S.summary("f.cpp", v)
    # the canonical member is itself in the subset
    assert S.check_cpp(write(tmp_path, v.canonical, "c.cpp")).status == S.CANONICAL


@needs_clang
def test_outside_the_subset_reports_every_located_reason(tmp_path):
    src = CANON.replace("return a + b;", "goto out;\nout:\n    return a + b;").replace(
        "int main() {", "int g = 0;\nint main() {"
    )
    v = S.check_cpp(write(tmp_path, src))
    assert v.status == S.OUT
    assert not v.accepted
    assert len(v.errs) >= 2
    assert all(loc is not None and m.startswith("unsupported:") for loc, m in v.errs)
    assert "outside the subset (%d located reasons)" % len(v.errs) in S.summary("f", v)


@needs_clang
def test_a_single_reason_is_not_pluralised(tmp_path):
    v = S.check_cpp(write(tmp_path, CANON.replace("return 0;", "return 3;")))
    assert v.status == S.OUT
    assert len(v.errs) == 1
    assert "(1 located reason)" in S.summary("f", v)


@needs_clang
def test_clang_failure_is_its_own_verdict(tmp_path):
    v = S.check_cpp(write(tmp_path, "int main( {\n"))
    assert v.status == S.CLANG
    assert "not C++ that clang accepts" in S.summary("f", v)


@needs_clang
def test_a_failing_round_trip_law_is_a_tool_defect(tmp_path, monkeypatch):
    monkeypatch.setattr(cli, "check_roundtrip", lambda prog, clang: ["rust: boom"])
    p = write(tmp_path, CANON)
    v = S.check_cpp(p)
    assert v.status == S.LAW
    assert not v.accepted
    assert "ROUND-TRIP LAW FAILURE" in S.summary(p, v)
    assert S.EXIT[S.LAW] == 2
    assert len({S.EXIT[S.LAW], S.EXIT[S.OUT]}) == 2


def test_exit_statuses_distinguish_every_verdict_class():
    assert S.EXIT == {
        S.CANONICAL: 0,
        S.NORMAL_FORM: 3,
        S.OUT: 1,
        S.CLANG: 1,
        S.LAW: 2,
    }


@needs_clang
def test_rust_side_canonical_and_refused(tmp_path):
    rs = 'fn main() {\n    let a: i32 = 1;\n    print!("{}\\n", a);\n}\n'
    assert S.check(write(tmp_path, rs, "a.rs"), "rust").status == S.CANONICAL
    loose = rs.replace("    let", "      let")
    assert S.check(write(tmp_path, loose, "b.rs"), "rust").status == S.CANONICAL
    bad = S.check(write(tmp_path, "fn main() { loop { } }\n", "c.rs"), "rust")
    assert bad.status == S.OUT
    assert bad.errs[0][0] is not None


@needs_clang
def test_rust_side_normal_form_is_located(tmp_path):
    rs = 'fn main() {\n    let a: i32 = (1);\n    print!("{}\\n", a);\n}\n'
    v = S.check(write(tmp_path, rs, "n.rs"), "rust")
    assert v.status in (S.NORMAL_FORM, S.OUT)
    if v.status == S.NORMAL_FORM:
        assert v.diff[0] == 2


# ------------------------------------------------------------------ the CLI


@needs_clang
def test_cli_check_subset_exit_statuses(tmp_path, capsys):
    ok = write(tmp_path, CANON, "ok.cpp")
    assert cli.main(["--check-subset", ok]) == 0
    assert "in the subset (canonical)" in capsys.readouterr().out
    nf = write(
        tmp_path,
        CANON.replace("return a + b;", "unsigned char c = a + b;\n    return c;"),
        "nf.cpp",
    )
    assert cli.main(["--check-subset", nf]) == 3
    cap = capsys.readouterr()
    assert "accepted, not canonical" in cap.out
    assert "note: the canonical spelling has" in cap.err
    bad = write(tmp_path, CANON.replace("return 0;", "return 3;"), "bad.cpp")
    assert cli.main(["--check-subset", bad]) == 1
    cap = capsys.readouterr()
    assert "outside the subset" in cap.out
    assert "bad.cpp:" in cap.err
    assert "error:" in cap.err
    broken = write(tmp_path, "int main( {\n", "broken.cpp")
    assert cli.main(["--check-subset", broken]) == 1
    assert "not C++ that clang accepts" in capsys.readouterr().out


@needs_clang
def test_cli_check_subset_reports_a_law_failure_with_status_2(
    tmp_path, monkeypatch, capsys
):
    monkeypatch.setattr(cli, "check_roundtrip", lambda prog, clang: ["c++: boom"])
    assert cli.main(["--check-subset", write(tmp_path, CANON)]) == 2
    assert "round-trip law failed: c++: boom" in capsys.readouterr().err


def test_cli_check_subset_rejects_other_modes_and_missing_files(tmp_path, capsys):
    p = write(tmp_path, CANON)
    for extra in (["--normalize"], ["--emit=rust"], ["-o", str(tmp_path / "x")]):
        assert cli.main(["--check-subset", *extra, p]) == 1
        assert "only answers in/out" in capsys.readouterr().err
    assert cli.main(["--check-subset", str(tmp_path / "missing.rs")]) == 1
    assert "error:" in capsys.readouterr().err


# ---------------------------------------------- FR-284: the three repairs


def rs_ok(body, extra=""):
    src = "fn main() {\n" + body + "}\n" + extra
    return RP.rs_parse_all(src)


def test_bare_pop_is_refused_and_unwrap_pop_is_the_spelling():
    prog, errs = rs_ok("    let mut v: Vec<i32> = vec![1];\n    v.pop();\n")
    assert prog is None
    assert "`.pop()` without `.unwrap()`" in errs[0][1]
    assert errs[0][0] is not None
    prog, errs = rs_ok("    let mut v: Vec<i32> = vec![1];\n    v.pop().unwrap();\n")
    assert errs == []
    assert any(isinstance(n, K.Pop) for n in K.walk(prog))
    assert "v.pop().unwrap();" in RSP.rs_print(prog)
    assert "v.pop_back();" in CP.cxx_print(prog)


def test_pop_unwrap_must_be_a_statement():
    prog, errs = rs_ok(
        "    let mut v: Vec<i32> = vec![1];\n    let a: i32 = v.pop().unwrap();\n"
    )
    assert prog is None
    assert errs


def test_as_bytes_is_refused_in_favour_of_byte_at():
    prog, errs = rs_ok(
        "    let s: String = String::new();\n    let c: i8 = s.as_bytes()[0usize] as i8;\n"
    )
    assert prog is None
    assert "bx::byte_at(&s, i)" in errs[0][1]


def test_byte_at_round_trips_and_prints_s_index():
    src = (
        'fn main() {\n    let s: String = String::from("ab");\n'
        "    let c: i8 = bx::byte_at(&s, 2usize);\n"
        '    print!("{}\\n", c as i32);\n}\n'
    )
    prog, errs = RP.rs_parse_all(src + HELPER_BYTE_AT)
    assert errs == [], errs
    assert "bx::byte_at" not in CP.cxx_print(prog)
    assert "s[2]" in CP.cxx_print(
        prog
    ) or "s[static_cast<std::size_t>(2)]" in CP.cxx_print(prog)
    assert "bx::byte_at(&s, 2usize)" in RSP.rs_print(prog)


HELPER_BYTE_AT = """
mod bx {
    pub fn byte_at(s: &str, i: usize) -> i8 {
        if i == s.len() {
            return 0;
        }
        s.as_bytes()[i] as i8
    }
}
"""


def test_f64_as_integer_is_refused_and_the_helper_is_the_spelling():
    prog, errs = rs_ok("    let e: f64 = 2.5;\n    let f: i32 = e as i32;\n")
    assert prog is None
    assert "`as i32` of an f64" in errs[0][1]
    assert "bx::f64_to_i32(..)" in errs[0][1]
    helper = (
        "\nmod bx {\n    pub const fn f64_to_i32(x: f64) -> i32 {\n"
        "        let t: f64 = x.trunc();\n"
        '        assert!(t >= -2147483648.0 && t < 2147483648.0, "bx::f64_to_i32: the value does not fit (undefined behaviour in C++)");\n'
        "        t as i32\n    }\n}\n"
    )
    prog, errs = rs_ok(
        "    let e: f64 = 2.5;\n    let f: i32 = bx::f64_to_i32(e);\n", helper
    )
    assert errs == [], errs
    assert [n for n in K.walk(prog) if isinstance(n, K.Cast)]
    assert "static_cast<int>" in CP.cxx_print(prog)
    assert "bx::f64_to_i32(e)" in RSP.rs_print(prog)


def test_f64_helper_of_a_non_float_operand_is_refused():
    helper = (
        "\nmod bx {\n    pub const fn f64_to_i32(x: f64) -> i32 {\n"
        "        let t: f64 = x.trunc();\n"
        '        assert!(t >= -2147483648.0 && t < 2147483648.0, "bx::f64_to_i32: the value does not fit (undefined behaviour in C++)");\n'
        "        t as i32\n    }\n}\n"
    )
    prog, errs = rs_ok(
        "    let e: i64 = 2;\n    let f: i32 = bx::f64_to_i32(e);\n", helper
    )
    assert prog is None
    assert any("not an f64" in m or "f64" in m for _, m in errs)


@needs_clang
def test_cpp_float_to_int_imports_as_the_helper_and_round_trips(tmp_path):
    src = (
        "#include <cstdio>\n\nint main() {\n    double d = 2.75;\n"
        "    int t = static_cast<int>(d);\n"
        '    std::printf("%d\\n", t);\n    return 0;\n}\n'
    )
    prog, errs = cli.load_cpp(write(tmp_path, src), "clang++")
    assert errs == []
    assert "bx::f64_to_i32(d)" in RSP.rs_print(prog)
    assert cli.check_roundtrip(prog, "clang++") == []


@needs_clang
def test_cpp_pop_back_and_string_index_round_trip(tmp_path):
    src = (
        "#include <cstdio>\n#include <string>\n#include <vector>\n\nint main() {\n"
        "    std::vector<int> v;\n    v.push_back(1);\n    v.pop_back();\n"
        '    std::string s = "ab";\n'
        '    std::printf("%zu %d\\n", v.size(), static_cast<int>(s[s.size()]));\n'
        "    return 0;\n}\n"
    )
    p = write(tmp_path, src)
    prog, errs = cli.load_cpp(p, "clang++")
    assert errs == []
    rs = RSP.rs_print(prog)
    assert "v.pop().unwrap();" in rs
    assert "bx::byte_at(&s, s.len())" in rs
    assert cli.check_roundtrip(prog, "clang++") == []
    assert S.check_cpp(p).accepted


# ------------------------------------------------------------ the validator


V = load_validator()


def test_validator_ledger_round_trip(tmp_path):
    led = str(tmp_path / "outcomes.txt")
    rows = {"a.cpp": ("canonical", "'1\\n'"), "b.cpp": ("refused:2", "3:5: x")}
    V.write_ledger(led, rows, {})
    got = V.read_ledger(led)
    assert got == rows
    assert V.read_ledger(str(tmp_path / "none.txt")) == {}


def test_validator_keeps_hand_written_reason_for_diverges_loud(tmp_path):
    led = str(tmp_path / "o.txt")
    old = {"s.cpp": (V.HAND_ONLY, V.KNOWN + " because")}
    V.write_ledger(led, {"s.cpp": (V.HAND_ONLY, "c++ prints 'x'")}, old)
    assert V.read_ledger(led)["s.cpp"] == (V.HAND_ONLY, V.KNOWN + " because")


def test_validator_compare_is_a_ratchet_in_both_directions():
    rows = {
        "ok.cpp": ("canonical", "d"),
        "new.cpp": ("canonical", "d"),
        "worse.cpp": ("MISCOMPILED", "x"),
        "better.cpp": ("canonical", "d"),
        "loud.cpp": (V.HAND_ONLY, "c++ prints"),
        "loud2.cpp": (V.HAND_ONLY, "c++ prints"),
    }
    old = {
        "ok.cpp": ("canonical", "d"),
        "worse.cpp": ("canonical", "d"),
        "better.cpp": ("refused:1", "r"),
        "loud.cpp": (V.HAND_ONLY, V.KNOWN + " why"),
        "loud2.cpp": (V.HAND_ONLY, "no reason"),
    }
    probs = V.compare(rows, old, sorted(rows))
    text = "\n".join(probs)
    assert "ok.cpp" not in text
    assert "loud.cpp:" not in text
    assert "new.cpp: not in the ledger" in text
    assert "worse.cpp: MISCOMPILED" in text
    assert "better.cpp: ledger says" in text
    assert "loud2.cpp" in text
    assert "KNOWN:" in text
    assert len(probs) == 4


def test_validator_tally_folds_refusal_counts():
    rows = {
        "a": ("refused:1", ""),
        "b": ("refused:3", ""),
        "c": ("canonical", ""),
    }
    assert V.tally(rows) == {"refused": 2, "canonical": 1}


def test_validator_sample_files_and_shards(tmp_path):
    for n in ("b.cpp", "a.rs", "outcomes.txt", ".hidden.cpp", "c.cpp"):
        (tmp_path / n).write_text("")
    names = [os.path.basename(p) for p in V.sample_files(str(tmp_path))]
    assert names == ["a.rs", "b.cpp", "c.cpp"]
    s0 = [os.path.basename(p) for p in V.sample_files(str(tmp_path), (0, 2))]
    s1 = [os.path.basename(p) for p in V.sample_files(str(tmp_path), (1, 2))]
    assert sorted(s0 + s1) == names
    assert not set(s0) & set(s1)


def test_validator_helpers():
    assert V.first_line("\n  \nhello\nworld") == "hello"
    assert V.first_line("") == ""
    assert V._located((K.Loc(3, 7), "msg")) == "3:7: msg"
    assert V._located((None, "msg")) == "?:?: msg"


@needs_clang
@pytest.mark.skipif(shutil.which("rustc") is None, reason="rustc not on PATH")
def test_validator_classifies_one_accepted_one_refused_and_one_ub(tmp_path):
    d = tmp_path / "s"
    d.mkdir()
    (d / "good.cpp").write_text(CANON)
    (d / "refused.cpp").write_text(CANON.replace("return 0;", "return 3;"))
    (d / "ub.cpp").write_text(
        "#include <cstdio>\n#include <vector>\n\nint main() {\n"
        "    std::vector<int> v;\n    v.pop_back();\n"
        '    std::printf("%zu\\n", v.size());\n    return 0;\n}\n'
    )
    work = str(tmp_path / "w")
    os.makedirs(work)
    v1, _ = V.classify(str(d / "good.cpp"), work)
    v2, _ = V.classify(str(d / "refused.cpp"), work)
    v3, _ = V.classify(str(d / "ub.cpp"), work)
    assert v1 == "canonical"
    assert v2 == "refused:1"
    assert v3 == "ub-input/rust-panics"
    led = str(d / "outcomes.txt")
    assert V.main(["--samples", str(d), "--ledger", led, "--update", "-j", "1"]) == 0
    assert V.main(["--samples", str(d), "--ledger", led, "-j", "1"]) == 0
    (d / "extra.cpp").write_text(CANON)
    assert V.main(["--samples", str(d), "--ledger", led, "-j", "1"]) == 1
    assert (
        V.main(["--samples", str(d), "--ledger", led, "-j", "1", "--shard", "0/2"]) == 1
    )


def test_validator_update_refuses_a_new_hand_only_verdict(
    tmp_path, monkeypatch, capsys
):
    d = tmp_path / "s"
    d.mkdir()
    (d / "x.cpp").write_text("int main() { return 0; }\n")
    monkeypatch.setattr(V, "_job", lambda a: ("x.cpp", V.HAND_ONLY, "c++ prints"))
    monkeypatch.setattr(V.multiprocessing, "Pool", None)
    led = str(d / "outcomes.txt")
    assert V.main(["--samples", str(d), "--ledger", led, "--update", "-j", "1"]) == 1
    assert "REFUSING to record x.cpp" in capsys.readouterr().out
    assert not os.path.exists(led)


def test_validator_shard_argument_is_validated(tmp_path):
    d = tmp_path / "s"
    d.mkdir()
    (d / "x.cpp").write_text("")
    with pytest.raises(SystemExit):
        V.main(["--samples", str(d), "--shard", "3/2"])
    with pytest.raises(SystemExit):
        V.main(["--samples", str(d), "--shard", "0/2", "--update"])
    (tmp_path / "empty").mkdir()
    with pytest.raises(SystemExit):
        V.main(["--samples", str(tmp_path / "empty")])
