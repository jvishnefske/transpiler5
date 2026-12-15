# Pins FR-285's first new normalizer rule (opt-in `--normalize`): R5 typedef
# elimination.  The invariants, and why each is load-bearing:
#  * DEFAULT OFF is unchanged: without --normalize a typedef keeps its
#    `unsupported: typedef` refusal (and the cascade it causes at every use),
#    because the Reject goldens and the census needles key on that wording;
#  * the rewrite is a SUBSTITUTION and is tested as one: the program with the
#    typedef names, normalized, is the SAME Kernel term as the program with the
#    underlying types written out -- so nothing downstream (typecheck, the
#    printers, FR-263 sequencing) can see that a typedef ever existed;
#  * every guard exists because the naive rewrite is wrong, and each is pinned
#    by an input that would be miscompiled or mis-typed without it:
#      - a POINTER typedef (`typedef unsigned char *PB; const PB p` is a const
#        pointer, not a pointer to const) and a struct / function / array
#        typedef are not scalars: they keep their refusal;
#      - a name that is also a record, an enum or a typedef of ANOTHER type
#        anywhere in the TU is not touched (a use could mean the other one);
#      - a <cstdint> name is N20's, never R5's;
#      - a namespace-scope or function-local typedef is not touched (its uses
#        are qualified or scoped, which the textual substitution does not see);
#      - a SYSTEM header's typedef is not touched, a PROJECT header's is (zlib's
#        `uLong` lives in zconf.h, not in the file that uses it);
#      - a type spelling that merely CONTAINS the name (a path, a qualified
#        name, a longer identifier) is not rewritten;
#  * the output obeys the bijection laws: the normalized program's C++
#    re-imports WITHOUT --normalize to the same Kernel (cli.check_roundtrip);
#  * DOUBLE VALIDATION (FR-254's contract for every rule): a seeded generator
#    of programs whose every parameter, local, return and cast goes through a
#    typedef (chained, `using`, every width and signedness, UB-free by
#    construction: all arithmetic is in `unsigned long long`, narrowed by a cast)
#    is compiled natively BEFORE normalization and as the emitted Rust, stdout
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
HEAD = "#include <cstdio>\n#include <vector>\n"


def imp(tmp_path, src, normalize=True, name="t.cpp", head=HEAD):
    p = tmp_path / name
    p.write_text(head + src)
    notes = []
    prog, es = cli.load_cpp(str(p), "clang++", normalize, notes)
    n = head.count("\n")
    return (
        prog,
        [(loc.line - n, loc.col, m) for loc, m in es],
        [(loc.line - n, loc.col, m) for loc, m in notes],
    )


SRC = """typedef unsigned long uLong;
typedef unsigned char Byte;
typedef Byte Bytef;
using Int32 = int;

uLong mix(uLong seed, const Bytef* buf, Int32 n) {
    uLong s = seed;
    for (Int32 i = 0; i < n; ++i) {
        s = s * 31 + buf[i];
    }
    return s;
}

int main() {
    std::vector<Bytef> data = {1, 2, 3, 4};
    std::printf("%lu\\n", static_cast<uLong>(mix(7, data.data(), 4)));
    return 0;
}
"""
SPELLED = (
    SRC.replace("typedef unsigned long uLong;\n", "")
    .replace("typedef unsigned char Byte;\n", "")
    .replace("typedef Byte Bytef;\n", "")
    .replace("using Int32 = int;\n\n", "")
    .replace("uLong", "unsigned long")
    .replace("Bytef", "unsigned char")
    .replace("Int32", "int")
)


@needs_clang
def test_default_off_keeps_every_refusal(tmp_path):
    prog, es, notes = imp(tmp_path, SRC, normalize=False)
    assert prog is None
    assert notes == []
    msgs = [m for _, _, m in es]
    assert "unsupported: typedef" in msgs
    assert "unsupported: type alias" in msgs
    assert any("return type 'uLong'" in m for m in msgs)


@needs_clang
def test_normalized_program_is_the_spelled_out_program(tmp_path):
    prog, es, notes = imp(tmp_path, SRC)
    assert es == [], es
    spelled, es2, notes2 = imp(tmp_path, SPELLED, name="spelled.cpp")
    assert es2 == []
    assert notes2 == []
    assert prog == spelled
    assert CP.cxx_print(prog) == CP.cxx_print(spelled)
    assert RSP.rs_print(prog) == RSP.rs_print(spelled)


@needs_clang
def test_each_eliminated_typedef_is_a_located_note(tmp_path):
    _, _, notes = imp(tmp_path, SRC)
    assert notes == [
        (1, 1, "normalized: typedef 'uLong' -> 'unsigned long'"),
        (2, 1, "normalized: typedef 'Byte' -> 'unsigned char'"),
        (3, 1, "normalized: typedef 'Bytef' -> 'unsigned char'"),
        (4, 1, "normalized: typedef 'Int32' -> 'int'"),
    ]


@needs_clang
def test_output_reimports_without_normalize_and_round_trips(tmp_path):
    prog, es, _ = imp(tmp_path, SRC)
    assert es == []
    assert cli.check_roundtrip(prog, "clang++") == []
    out = tmp_path / "out.cpp"
    out.write_text(CP.cxx_print(prog))
    again, errs = cli.load_cpp(str(out), "clang++")
    assert errs == []
    assert again == prog


@needs_clang
def test_uses_in_every_position(tmp_path):
    src = """typedef unsigned short U16;
typedef long long I64;
typedef bool Flag;

I64 widen(U16 a, Flag f) {
    const I64 b = static_cast<I64>(a);
    std::vector<U16> v = {a, a};
    U16 c = v[1];
    if (f) {
        return b + static_cast<I64>(c);
    }
    return b;
}

int main() {
    std::printf("%lld\\n", widen(static_cast<U16>(300), true));
    return 0;
}
"""
    prog, es, notes = imp(tmp_path, src)
    assert es == [], es
    assert len(notes) == 3
    spelled = (
        src.split("typedef bool Flag;\n\n")[1]
        .replace("U16", "unsigned short")
        .replace("I64", "long long")
        .replace("Flag", "bool")
    )
    want, es2, _ = imp(tmp_path, spelled, name="s.cpp")
    assert es2 == []
    assert prog == want


# ----------------------------------------------------------------- guards


@needs_clang
def test_pointer_typedef_is_not_a_scalar_and_keeps_its_refusal(tmp_path):
    src = """typedef unsigned char* PB;

int first(const PB p) {
    return p[0];
}

int main() {
    unsigned char c = 5;
    std::printf("%d\\n", first(&c));
    return 0;
}
"""
    prog, es, notes = imp(tmp_path, src)
    assert prog is None
    assert notes == []
    assert (4, 1, "unsupported: typedef") in es or any(
        m == "unsupported: typedef" for _, _, m in es
    )


@needs_clang
def test_struct_typedef_keeps_its_refusal(tmp_path):
    src = """struct S {
    int x;
};
typedef S Alias;

int get(const Alias& a) {
    return a.x;
}

int main() {
    Alias a = {3};
    std::printf("%d\\n", get(a));
    return 0;
}
"""
    prog, es, notes = imp(tmp_path, src)
    assert notes == []
    assert any(m == "unsupported: typedef" for _, _, m in es), es


@needs_clang
def test_name_that_is_also_a_record_is_not_touched(tmp_path):
    src = """namespace a {
struct Id {
    int x;
};
}  // namespace a
typedef int Id;

int main() {
    Id v = 3;
    std::printf("%d\\n", v);
    return 0;
}
"""
    prog, es, notes = imp(tmp_path, src)
    assert notes == [], notes
    assert prog is None  # the typedef keeps its refusal; nothing was substituted


@needs_clang
def test_name_with_two_different_typedefs_is_not_touched(tmp_path):
    src = """typedef int T;

int f(T a) {
    typedef long T;
    T b = a;
    return static_cast<int>(b);
}

int main() {
    std::printf("%d\\n", f(2));
    return 0;
}
"""
    prog, es, notes = imp(tmp_path, src)
    assert notes == [], notes
    assert prog is None


@needs_clang
def test_namespace_and_local_typedefs_are_not_touched(tmp_path):
    src = """namespace ns {
typedef int Count;
int twice(Count c) {
    return c * 2;
}
}  // namespace ns

int main() {
    typedef long Wide;
    Wide w = 4;
    std::printf("%d\\n", ns::twice(static_cast<int>(w)));
    return 0;
}
"""
    prog, es, notes = imp(tmp_path, src)
    assert notes == [], notes
    assert prog is None


@needs_clang
def test_cstdint_names_stay_n20s(tmp_path):
    src = """#include <cstdint>
typedef std::uint8_t Byte8;

int main() {
    Byte8 b = 200;
    uint8_t c = static_cast<uint8_t>(b + 100);
    std::printf("%d %d\\n", static_cast<int>(b), static_cast<int>(c));
    return 0;
}
"""
    prog, es, notes = imp(tmp_path, src)
    assert es == [], es
    assert [n[2] for n in notes] == ["normalized: typedef 'Byte8' -> 'unsigned char'"]


@needs_clang
def test_system_header_typedef_is_not_touched(tmp_path):
    src = """int main() {
    std::size_t n = 3;
    std::printf("%zu\\n", n);
    return 0;
}
"""
    prog, es, notes = imp(tmp_path, src, head=HEAD + "#include <cstddef>\n")
    assert es == [], es
    assert notes == []


@needs_clang
def test_project_header_typedef_is_eliminated_and_noted_in_the_header(tmp_path):
    (tmp_path / "zc.h").write_text(
        "typedef unsigned long uLong;\ntypedef uLong uLongf;\n"
    )
    main = tmp_path / "m.cpp"
    main.write_text(
        '#include <cstdio>\n#include "zc.h"\n\n'
        "uLongf twice(uLong x) {\n    return x * 2;\n}\n\n"
        "int main() {\n"
        '    std::printf("%lu\\n", twice(21));\n    return 0;\n}\n'
    )
    notes = []
    prog, es = cli.load_cpp(str(main), "clang++", True, notes)
    assert es == [], es
    assert [
        (loc.file is not None and loc.file.endswith("zc.h"), m) for loc, m in notes
    ] == [
        (True, "normalized: typedef 'uLong' -> 'unsigned long'"),
        (True, "normalized: typedef 'uLongf' -> 'unsigned long'"),
    ]
    assert "std::size_t twice(std::size_t x)" in CP.cxx_print(prog)


# ----------------------------------------------------- the pure functions


def test_substitute_text_replaces_whole_identifiers_only():
    known = {"Byte": "unsigned char", "uLong": "unsigned long"}
    f = NZ.substitute_text
    assert f("const Byte *", known) == "const unsigned char *"
    assert (
        f("uLong (uLong, Byte)", known)
        == "unsigned long (unsigned long, unsigned char)"
    )
    assert f("std::vector<Byte>", known) == "std::vector<unsigned char>"
    assert f("a::Byte", known) == "a::Byte"  # qualified: another entity
    assert f("Bytes", known) == "Bytes"
    assert f("MyByte", known) == "MyByte"
    assert (
        f("(lambda at /home/Byte/f.cpp:3:5)", known)
        == "(lambda at /home/Byte/f.cpp:3:5)"
    )
    assert f("int", {}) == "int"
    assert f(None, known) is None


def test_substitute_types_rewrites_every_type_field_in_place():
    ast = {
        "kind": "X",
        "type": {"qualType": "Byte", "desugaredQualType": "Byte"},
        "inner": [{"type": {"qualType": "Byte *"}, "name": "Byte"}],
    }
    NZ.substitute_types(ast, {"Byte": "unsigned char"})
    assert ast["type"] == {
        "qualType": "unsigned char",
        "desugaredQualType": "unsigned char",
    }
    assert ast["inner"][0]["type"]["qualType"] == "unsigned char *"
    assert ast["inner"][0]["name"] == "Byte"  # a NAME is not a type spelling
    NZ.substitute_types(ast, {})


def _decl(kind, name, i, q=None):
    d = {"kind": kind, "name": name, "id": i}
    if q is not None:
        d["type"] = {"qualType": q}
    return d


def test_typedef_plan_guards():
    def scalar(t):
        return t in ("int", "unsigned char", "long")

    ident = lambda t: t  # noqa: E731
    always = lambda f: True  # noqa: E731
    a = _decl("TypedefDecl", "A", 1, "int")
    b = _decl("TypeAliasDecl", "B", 2, "A")
    p = _decl("TypedefDecl", "P", 3, "int *")
    c1 = _decl("TypedefDecl", "C", 4, "int")
    c2 = _decl("CXXRecordDecl", "C", 5)
    d1 = _decl("TypedefDecl", "D", 6, "int")
    d2 = _decl("TypedefDecl", "D", 7, "long")
    inner = _decl("TypedefDecl", "E", 8, "int")
    sysd = _decl("TypedefDecl", "F", 9, "int")
    res = _decl("TypedefDecl", "uint8_t", 10, "unsigned char")
    decls = [(x, "f.cpp") for x in (a, b, p, c1, c2, d1, d2, inner, res)]
    decls.append((sysd, "/usr/include/x.h"))
    top = {1, 2, 3, 4, 5, 6, 7, 9, 10}  # id 8 is not directly under the TU
    known, done = NZ.typedef_plan(
        decls, top, lambda f: not f.startswith("/usr"), scalar, ident, ("uint8_t",)
    )
    assert known == {"A": "int", "B": "int"}  # chain resolved; the rest guarded
    assert [n["name"] for n, _ in done] == ["A", "B"]
    # a redeclaration of the same type is eliminated too
    again = _decl("TypedefDecl", "A", 11, "int")
    known, done = NZ.typedef_plan(
        [(a, "f.cpp"), (again, "f.cpp")], {1, 11}, always, scalar, ident
    )
    assert known == {"A": "int"}
    assert len(done) == 2
    # no typed declaration, no rewrite
    assert NZ.typedef_plan(
        [(_decl("TypedefDecl", "Z", 1), "f.cpp")], {1}, always, scalar, ident
    ) == ({}, [])


# ------------------------------------------------- seeded differential test

BASES = [
    "char",
    "unsigned char",
    "short",
    "unsigned short",
    "int",
    "unsigned",
    "long long",
    "unsigned long long",
]


def generate(seed, count, spelled=False):
    """A TU whose every parameter, local, return and cast goes through a
    typedef (``spelled=True``: the underlying type written out instead).  All
    arithmetic is in `unsigned long long` and narrowed by a cast, so the
    program is UB-free and a wrong substitution changes the printed numbers."""
    rng = random.Random(seed)
    defs, names = [], {}
    for k in range(count):
        under = rng.choice(BASES)
        if names and rng.random() < 0.3:  # a chained typedef
            prev = rng.choice(sorted(names))
            names["T%d" % k] = names[prev]
            defs.append(
                "typedef %s T%d;\n" % (prev, k)
                if rng.random() < 0.5
                else "using T%d = %s;\n" % (k, prev)
            )
        else:
            names["T%d" % k] = under
            defs.append(
                "typedef %s T%d;\n" % (under, k)
                if rng.random() < 0.5
                else "using T%d = %s;\n" % (k, under)
            )
    ty = (lambda n: names[n]) if spelled else (lambda n: n)
    out = [HEAD]
    if not spelled:
        out.append("".join(defs))
    out.append("\n")
    keys = sorted(names)
    for k in range(count):
        ta, tb, tr = (rng.choice(keys) for _ in range(3))
        mul, add = rng.randint(2, 9), rng.randint(0, 99)
        out.append(
            "%s f%d(%s a, %s b) {\n"
            "    %s r = static_cast<%s>(a);\n"
            "    for (int i = 0; i < 6; ++i) {\n"
            "        r = static_cast<%s>(static_cast<unsigned long long>(r) * %dull + "
            "static_cast<unsigned long long>(b) + %dull + static_cast<unsigned long long>(i));\n"
            "    }\n"
            "    return r;\n}\n\n"
            % (ty(tr), k, ty(ta), ty(tb), ty(tr), ty(tr), ty(tr), mul, add)
        )
        out.append("")
    out.append("int main() {\n")
    for k in range(count):
        ta, tb = (rng.choice(keys) for _ in range(2))
        # operands of a width the signature narrows: -5 and 300 exercise it
        for x, y in ((0, 0), (-5, 300), (200, 77)):
            out.append(
                '    std::printf("f%d %%lld\\n", static_cast<long long>(f%d(static_cast<%s>(%d), '
                "static_cast<%s>(%d))));\n" % (k, k, ty(ta), x, ty(tb), y)
            )
    out.append("    return 0;\n}\n")
    return "".join(out)


def _run_cxx(tmp_path, name, text):
    src = tmp_path / (name + ".cpp")
    src.write_text(text)
    exe = tmp_path / name
    subprocess.run(
        ["clang++", "-std=c++17", "-O1", str(src), "-o", str(exe)],
        check=True,
        capture_output=True,
    )
    return subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout


def test_generator_is_deterministic_and_covers_the_forms():
    text = generate(285, 40)
    assert text == generate(285, 40)
    for needle in (
        "typedef char ",
        "using T",
        "typedef unsigned long long ",
        "typedef T",
    ):
        assert needle in text, needle
    assert "typedef" not in generate(285, 40, spelled=True)


@needs_clang
@needs_rustc
def test_generated_programs_byte_identical_before_and_after(tmp_path):
    count = 40
    text = generate(285, count)
    orig = tmp_path / "orig.cpp"
    orig.write_text(text)
    _, es0 = cli.load_cpp(str(orig), "clang++")
    assert es0
    assert any(m == "unsupported: typedef" for _, m in es0)
    notes = []
    prog, es = cli.load_cpp(str(orig), "clang++", True, notes)
    assert es == [], es[:3]
    assert len(notes) == count
    want = _run_cxx(tmp_path, "orig", text)
    assert want.count("\n") == count * 3
    # the typedef program, normalized, is the program with the types spelled out
    sp = tmp_path / "spelled.cpp"
    sp.write_text(generate(285, count, spelled=True))
    sprog, es2 = cli.load_cpp(str(sp), "clang++")
    assert es2 == []
    assert sprog == prog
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
