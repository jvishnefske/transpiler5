# Pins scripts/printf-to-std-print.py (FR-292): every printf call site it
# rewrites must print the SAME BYTES as std::print / std::println, and every
# call it cannot rewrite faithfully must be left alone and reported with its
# reason. The oracle is the one the tool's docstring promises: the original
# program and the rewritten one are both built with clang++ -std=c++23 and
# their stdout and stderr are compared byte for byte. The unit tests below
# pin the pieces (literal decoding, the #include placement) whose failure
# the byte-diff could not localize.
import os
import subprocess

import pytest

import scriptmod

P = scriptmod.load("printf-to-std-print.py")

# Every rewrite the tool makes, one family per line. No #include: the
# declaration below is the only printf in scope, so the tool must drop it
# once every call is rewritten.
CONVERTIBLE = r"""// A program whose every printf the tool rewrites.
// Second comment line: the include goes after this block.

extern "C" int printf(const char *, ...);

int main() {
  int i = -42;
  unsigned u = 3000000000u;
  long l = -1234567890123L;
  unsigned long ul = 18446744073709551615UL;
  long long ll = -9;
  unsigned long long ull = 77;
  short sh = -7;
  signed char sc = -3;
  unsigned char uc = 250;
  char c = 'A';
  char neg = (char)-56;
  bool b = true;
  double d = 3.14159;
  float f = 2.5f;
  const char *s = "hello";
  char arr[] = "arr";
  printf("%d %i|%5d|%-5d|%05d|%+d|% d\n", i, i, i, i, i, i, i);
  printf("%u %u %d\n", u, i, u);
  printf("%ld %lu %lld %llu %ld\n", l, ul, ll, ull, ul);
  printf("%x %X %o %#o %x %x\n", u, u, u, u, i, neg);
  printf("%d %d %d %d %d %u\n", c, neg, b, sh, sc, uc);
  printf("%c%c|%3c|%-3c|\n", c, 66, c, c);
  printf("%s|%8s|%-8s|%.3s|%s|%.s|\n", s, s, s, s, arr, s);
  printf("%f %.2f %e %g %10.3f %-10.1f|%+f %E %G %.f\n", d, d, d, d, d, f, d, d,
         d, d);
  printf("100%% {braces} }{ \t tab\n");
  printf("a" "b%d" "c\n", i);
  printf("\x41\101\x{42}\o{103}\"\\\?\n");
  printf("%lu\n", sizeof(int));
  printf("no newline");
  printf("\n");
  auto lam = [&] { printf("%d in a lambda\n", i); };
  lam();
  return 0;
}
"""

# Calls the tool must keep, each for a stated reason, beside calls it still
# rewrites (so the declaration-drop rule sees kept > 0: nothing to drop here,
# <cstdio> declares printf). Several kept calls are undefined behaviour when
# run (a mismatched argument), so they sit in a function that is never
# called: only their rewriting is under test. main's calls all run.
MIXED = r"""#include <cstdio>
#include <cstring>

#define SHOW(x) printf("%d\n", x)

[[maybe_unused]] static void never_called(int i, long double ld,
                                          const char *fmt, FILE *out) {
  fprintf(out, "%d stream\n", i);
  printf("%Lf\n", ld);
  printf("%d\n", 5L);
  printf("%ld\n", i);
  printf("%+u\n", 3u);
  printf("%+c\n", 'x');
  printf("%+s\n", "s");
  printf("%s\n", i);
  printf("%d\n", 1.0);
  printf("%f\n", i);
  printf("%d %d\n", i);
  printf("%d\n", i, i);
  printf("%q\n");
  printf(fmt, i);
  printf("%d\n", &i);
}

int main() {
  int i = 7;
  std::printf("%d std\n", i);
  fprintf(stdout, "%d out\n", i);
  fprintf(stderr, "%d err\n", i);
  printf("%*d|\n", 3, i);
  printf("%hd|\n", (short)i);
  printf("%#x|\n", i);
  printf("%.3d|\n", i);
  printf("\e[0m|\n");
  SHOW(i);
  SHOW(i + 1);
  printf("caf\u00e9 %d\n", i);
  printf("café %d\n", i + 1);
  printf("%zu\n", std::strlen("four"));
  return 0;
}
"""

# (text that appears on exactly one line of MIXED, the reason reported)
MIXED_KEPT = [
    ('"%d stream', "fprintf to a stream other than stdout / stderr"),
    ('"%Lf', "argument of type 'long double'"),
    ("5L)", "a 64-bit argument under '%d'"),
    ('"%ld', "a 32-bit argument under '%ld'"),
    ('"%+u', "sign flag on an unsigned value in '%+u'"),
    ('"%+c', "'%+c'"),
    ('"%+s', "'%+s'"),
    ('"%s\\n", i', "'%s'"),
    ("1.0)", "'%d' of a float"),
    ('"%f', "'%f' of a non-double"),
    ('"%d %d', "fewer arguments than conversions"),
    ("i, i)", "more arguments than conversions"),
    ('"%q', "an unrecognized conversion"),
    ("(fmt", "a format that is not a string literal"),
    ("&i)", "argument of type 'int *'"),
    ('"%*d', "'%*d'"),
    ('"%hd', "'%hd'"),
    ('"%#x', "'%#x' (std::format writes 0x for zero too)"),
    ('"%.3d', "'%.3d'"),
    ("\\e", "escape '\\e'"),
    ("SHOW(i);", "inside a macro expansion"),
    ("SHOW(i + 1)", "inside a macro expansion"),
    ('\\u00e9 %d\\n", i)', "escape '\\u'"),
    ('\u00e9 %d\\n", i + 1)', "non-ASCII text in the format"),
]


def line_of(src, text):
    """The 1-based line of the one line of ``src`` that contains ``text``."""
    hits = [n for n, line in enumerate(src.splitlines(), 1) if text in line]
    assert len(hits) == 1, (text, hits)
    return hits[0]


def build_and_run(src, tmp_path, name):
    """(stdout, stderr) of ``src`` built with the tool's own compiler."""
    cpp = tmp_path / (name + ".cpp")
    exe = tmp_path / name
    cpp.write_text(src, encoding="utf-8")
    subprocess.run(
        ["clang++", "-std=c++23", "-w", "-o", str(exe), str(cpp)],
        check=True,
        capture_output=True,
    )
    run = subprocess.run([str(exe)], check=True, capture_output=True)
    return run.stdout, run.stderr


def convert(src, tmp_path, capfd, name="in"):
    """The tool's rewrite of ``src`` and the kept report it printed."""
    path = tmp_path / (name + ".cpp")
    path.write_text(src, encoding="utf-8")
    out = P.convert(P.checked_path(str(path)))
    return out, capfd.readouterr().err


def test_every_rewrite_prints_the_same_bytes(tmp_path, capfd):
    out, kept = convert(CONVERTIBLE, tmp_path, capfd)
    assert kept == ""
    assert "printf(" not in out
    assert P.PRINTF_DECL not in out
    # the include lands after the leading comment block, there being no
    # #include to follow
    head = out.splitlines()
    assert head[:4] == [
        "// A program whose every printf the tool rewrites.",
        "// Second comment line: the include goes after this block.",
        "",
        "#include <print>",
    ]
    assert build_and_run(out, tmp_path, "new") == build_and_run(
        CONVERTIBLE, tmp_path, "old"
    )


def test_the_casts_printf_performs_are_spelled_out(tmp_path, capfd):
    out, _ = convert(CONVERTIBLE, tmp_path, capfd)
    for text in (
        'std::println("{} {}|{:5}|{:<5}|{:05}|{:+}|{: }", i, i, i, i, i, i, i);',
        "static_cast<unsigned>(i)",
        "static_cast<int>(u)",
        "static_cast<long long>(ul)",
        "static_cast<unsigned>(neg)",
        "static_cast<int>(c)",
        "static_cast<int>(b)",
        "static_cast<char>(66)",
        'std::print("no newline");',
        'std::println("");',
        'std::println("100% {{braces}} }}{{ \\t tab");',
    ):
        assert text in out, text
    # the lambda body is in clang's AST twice; it must be rewritten once
    assert out.count("in a lambda") == 1
    assert 'std::println("{} in a lambda", i);' in out


def test_calls_that_cannot_be_rewritten_are_kept_and_reported(tmp_path, capfd):
    out, kept = convert(MIXED, tmp_path, capfd)
    path = P.checked_path(str(tmp_path / "in.cpp"))
    assert kept.splitlines() == [
        "%s:%d: kept: %s" % (path, line_of(MIXED, text), why)
        for text, why in MIXED_KEPT
    ]
    assert 'std::println("{} std", i);' in out
    assert 'std::println(stdout, "{} out", i);' in out
    assert 'std::println(stderr, "{} err", i);' in out
    assert 'std::println("{}", std::strlen("four"));' in out
    # the new include follows the last existing one
    assert "#include <cstring>\n#include <print>\n" in out
    assert build_and_run(out, tmp_path, "new") == build_and_run(MIXED, tmp_path, "old")


def test_main_prints_or_writes_the_rewrite(tmp_path, capfd):
    src = tmp_path / "m.cpp"
    src.write_text('#include <cstdio>\nint main() { printf("%d\\n", 1); }\n')
    assert P.main([str(src)]) == 0
    printed = capfd.readouterr().out
    assert printed == (
        '#include <cstdio>\n#include <print>\nint main() { std::println("{}", 1); }\n'
    )
    assert "printf" in src.read_text()
    assert P.main(["--write", str(src)]) == 0
    assert capfd.readouterr().out == ""
    assert src.read_text() == printed


def test_a_file_clang_rejects_stops_the_run(tmp_path):
    bad = tmp_path / "bad.cpp"
    bad.write_text("int main() { return undeclared; }\n")
    with pytest.raises(SystemExit) as e:
        P.main([str(bad)])
    assert "undeclared" in str(e.value)


def test_a_path_outside_the_allowed_roots_is_refused():
    with pytest.raises(SystemExit) as e:
        P.main(["/proc/self/status"])
    assert "outside the allowed roots" in str(e.value)


@pytest.mark.parametrize(
    "spelling, text",
    [
        (r'"plain"', "plain"),
        (r'"a" "b"', "ab"),
        (r'"\n\t\r\\\"\'\?\a\b\f\v"', "\n\t\r\\\"'?\a\b\f\v"),
        (r'"\x41\x4a"', "AJ"),
        (r'"\101\0"', "A\0"),
        (r'"\x{7e}\o{176}"', "~~"),
    ],
)
def test_string_literals_decode_to_their_bytes(spelling, text):
    assert P.decode_literal(spelling) == text


@pytest.mark.parametrize(
    "text, literal",
    [
        ("a\nb", r'"a\nb"'),
        ('q"b\\', r'"q\"b\\"'),
        ("\t\x01\x7f", r'"\t\x{1}\x{7f}"'),
    ],
)
def test_format_text_is_spelled_as_a_cxx_literal(text, literal):
    assert P.cxx_literal(text) == literal
    # and the spelling reads back as the same text
    assert P.decode_literal(literal) == text


@pytest.mark.parametrize(
    "source, expected",
    [
        (
            "#include <print>\nint x;\n",
            "#include <print>\nint x;\n",
        ),
        (
            "#include <a>\n#include <b>\nint x;\n",
            "#include <a>\n#include <b>\n#include <print>\nint x;\n",
        ),
        (
            "// RUN: x\n\nint x;\n",
            "// RUN: x\n\n#include <print>\nint x;\n",
        ),
        ("// only comments\n", "#include <print>\n// only comments\n"),
        ("int x;\n", "#include <print>\nint x;\n"),
    ],
)
def test_the_print_include_is_added_once_in_the_right_place(source, expected):
    assert P.add_include(source) == expected


def test_a_program_with_no_printf_is_unchanged(tmp_path, capfd):
    src = '#include <cstdio>\nint main() { puts("x"); }\n'
    out, kept = convert(src, tmp_path, capfd)
    assert (out, kept) == (src, "")


def test_the_tool_runs_as_a_script(tmp_path):
    src = tmp_path / "s.cpp"
    src.write_text('#include <cstdio>\nint main() { printf("%s\\n", "x"); }\n')
    run = subprocess.run(
        [
            "python3",
            os.path.join(scriptmod.SCRIPTS, "printf-to-std-print.py"),
            str(src),
        ],
        check=True,
        capture_output=True,
        text=True,
    )
    assert 'std::println("{}", "x");' in run.stdout
