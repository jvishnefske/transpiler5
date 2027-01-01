#!/usr/bin/env python3
"""printf-to-std-print: rewrite C++ printf call sites as C++23 std::print.

FR-292.  Rewrites every `printf(..)`, `std::printf(..)` and
`fprintf(stderr|stdout, ..)` call of a C++ source whose format is a string
literal into `std::print` / `std::println` with a std::format string that
prints the SAME BYTES, and leaves every other call alone, reported as
`file:line: kept: <reason>`.  The rewrite is keyed on each argument's
UNPROMOTED type, read from clang's AST, because std::format formats by type
where printf formats by conversion letter:

  * `%d %i %u %ld %lld %lu %llu %zu` of an argument of the matching
    signedness and width become `{}`; a plain `char` or a `bool` printed
    with `%d` is wrapped in `static_cast<int>` (std::format prints `char` as a
    character, and `{:d}` of a char as its UNSIGNED CHAR value), and a
    mismatched signedness in the `static_cast` printf's conversion performs
    (`%u` of an `int` is `static_cast<unsigned>(x)`);
  * `%x %X %o` print the bit pattern, so a signed argument is cast to its
    unsigned twin (std::format would print sign and magnitude); `%#x` is
    kept (std::format writes "0x0" for zero);
  * `%c` of a `char` is `{}`, of an int `static_cast<char>(x)`;
  * `%s` is `{}`, `%.Ns` `{:.N}`, a width right-aligns (`%8s` is `{:>8}`);
  * `%f %e %g` keep their letters (`%f` is `{:f}`, `%.2f` `{:.2f}`);
  * flags: `-` is `<`, `0`, `+`, ` ` and `#` keep their meaning;
  * a trailing `\\n` becomes println; `%%` is `%`; `{` / `}` are doubled.

Kept (reported): `*` widths, `%p %n %a`, long double, a 64-bit argument
under a 32-bit conversion or the reverse, an argument of any other type,
and any call inside a macro expansion.

Usage:
  scripts/printf-to-std-print.py [--write] FILE...

Without --write it prints the rewritten source of each file to stdout.  It
adds `#include <print>` after the last #include and drops a now-unused
`extern "C" int printf(const char *, ...);` declaration.  Run it inside
`nix develop` (clang++ -std=c++23 with the flake's libstdc++).
"""

import argparse
import json
import re
import subprocess
import sys

from _safe_paths import checked_executable, checked_path

PRINTF_DECL = 'extern "C" int printf(const char *, ...);'
SIGNED = {"signed char": 8, "short": 16, "int": 32, "long": 64, "long long": 64}
UNSIGNED = {
    "unsigned char": 8,
    "unsigned short": 16,
    "unsigned int": 32,
    "unsigned long": 64,
    "unsigned long long": 64,
}
UNSIGNED_TWIN = {32: "unsigned", 64: "unsigned long long"}
DIRECTIVE = re.compile(
    r"%(?P<flags>[-+ #0]*)(?P<width>\d+|\*)?(?:\.(?P<prec>\d*|\*))?"
    r"(?P<length>hh|h|ll|l|z|j|t|L)?(?P<conv>[diouxXcsfFeEgGaApn%])"
)
SIMPLE_ESCAPES = {
    "n": "\n",
    "t": "\t",
    "r": "\r",
    "\\": "\\",
    '"': '"',
    "'": "'",
    "?": "?",
    "a": "\a",
    "b": "\b",
    "f": "\f",
    "v": "\v",
}


class Kept(Exception):
    """A call site the rewrite leaves alone; the message says why."""


def run_clang(path):
    """clang's JSON AST of ``path`` (an already-checked path)."""
    cmd = [checked_executable("clang++"), "-std=c++23", "-fsyntax-only"]
    cmd += ["-Xclang", "-ast-dump=json", "--", path]
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if proc.returncode != 0:
        raise SystemExit(proc.stderr.decode("utf-8", "replace"))
    return json.loads(proc.stdout)


# ------------------------------------------------------------------ the AST


def main_file_calls(tu, path):
    """Pre-order walk yielding the CallExpr nodes clang places in ``path``.

    clang's JSON prints a location's file only when it differs from the
    previous one, so the current file is tracked in document order."""
    state = {"file": None}

    def note(loc):
        if not isinstance(loc, dict):
            return
        for sub in ("spellingLoc", "expansionLoc"):
            note(loc.get(sub))
        if "file" in loc:
            state["file"] = loc["file"]

    stack = [tu]
    while stack:
        node = stack.pop()
        if not isinstance(node, dict):
            continue
        note(node.get("loc"))
        rng = node.get("range", {})
        note(rng.get("begin"))
        in_main = state["file"] == path
        note(rng.get("end"))
        if in_main and node.get("kind") == "CallExpr":
            yield node
        stack.extend(reversed(node.get("inner", [])))


def strip(node, kinds=("LValueToRValue", "NoOp", "ArrayToPointerDecay")):
    while (
        node.get("kind") in ("ImplicitCastExpr", "ParenExpr")
        and node.get("castKind", "NoOp") in kinds
    ):
        node = node["inner"][0]
    return node


def callee_name(call):
    ref = strip(call["inner"][0], ("FunctionToPointerDecay",))
    if ref.get("kind") != "DeclRefExpr":
        return None
    return ref.get("referencedDecl", {}).get("name")


def call_offset(call):
    """Byte offset where ``call`` starts in the main file. A call inside a
    macro expansion has no offset of its own; its expansion location (the
    macro's use) stands in, so each use is reported at its own line."""
    begin = call["range"]["begin"]
    if "offset" in begin:
        return begin["offset"]
    return begin.get("expansionLoc", {}).get("offset", 0)


def span(node):
    """(begin offset, end offset) of a node's source text; Kept for a macro."""
    rng = node.get("range", {})
    begin, end = rng.get("begin", {}), rng.get("end", {})
    for loc in (begin, end):
        if "spellingLoc" in loc or "expansionLoc" in loc:
            raise Kept("inside a macro expansion")
    return begin["offset"], end["offset"] + end["tokLen"]


def arg_kind(arg):
    """(kind, bits) of a printf argument BEFORE the default promotions."""
    node = strip(arg)
    if node.get("kind") == "ImplicitCastExpr" and node.get("castKind") in (
        "IntegralCast",
        "FloatingCast",
    ):
        node = strip(node["inner"][0])
    ty = node.get("type", {})
    spelled = ty.get("desugaredQualType", ty.get("qualType", ""))
    spelled = spelled.replace("const ", "").replace("volatile ", "").strip()
    if spelled in SIGNED:
        return "signed", SIGNED[spelled]
    if spelled in UNSIGNED:
        return "unsigned", UNSIGNED[spelled]
    if spelled in ("char", "bool"):
        return spelled, 8
    if spelled in ("float", "double"):
        return "float", 64
    if re.fullmatch(r"char ?(\*|\[\d+\])", spelled):
        return "string", 0
    raise Kept("argument of type '%s'" % spelled)


# --------------------------------------------------------- the conversions


def align(flags, default_left):
    if "-" in flags:
        return "<"
    return "" if not default_left else ">"


WIDE_LENGTHS = ("l", "ll", "z", "j", "t")


def int_cast(m, kind, bits, want64):
    """The static_cast printf's integer conversion performs, or None."""
    conv = m["conv"]
    twin = UNSIGNED_TWIN[64 if want64 else 32]
    if conv in "xXo":
        if "#" in m["flags"] and conv != "o":
            raise Kept("'%s' (std::format writes 0x for zero too)" % m.group(0))
        return twin if kind in ("signed", "char", "bool") else None
    if conv == "u":
        return None if kind == "unsigned" else twin
    # std::format prints a char under an integer presentation as its
    # UNSIGNED CHAR value (P2909, libstdc++ 14+): `{:d}` of (char)-56 is
    # "200" where printf's `%d` of the promoted char is "-56"
    # an unsigned value under a signed conversion is reinterpreted by printf
    # (`%ld` of ULONG_MAX is "-1"), so it is cast to the signed type the
    # conversion reads; int_spec has already refused a width mismatch
    if kind in ("bool", "char", "unsigned"):
        return "long long" if want64 else "int"
    return None


def int_spec(m, kind, bits):
    """(std::format spec, static_cast target or None) of an integer field."""
    flags = m["flags"]
    want64 = (m["length"] or "") in WIDE_LENGTHS
    if kind in ("signed", "unsigned") and (bits == 64) != want64:
        raise Kept("a %d-bit argument under '%s'" % (bits, m.group(0)))
    if (m["length"] or "") in ("h", "hh") or m["prec"] is not None:
        raise Kept("'%s'" % m.group(0))
    cast = int_cast(m, kind, bits, want64)
    if kind == "unsigned" and cast is None and ("+" in flags or " " in flags):
        raise Kept("sign flag on an unsigned value in '%s'" % m.group(0))
    letter = m["conv"] if m["conv"] in "xXo" else ""
    return align(flags, False) + sign_alt_zero(flags) + (
        m["width"] or ""
    ) + letter, cast


def sign_alt_zero(flags):
    out = ""
    if "+" in flags:
        out += "+"
    elif " " in flags:
        out += " "
    if "#" in flags:
        out += "#"
    if "0" in flags and "-" not in flags:
        out += "0"
    return out


def float_field(m, kind, _bits):
    if kind != "float" or (m["length"] or "") not in ("", "l"):
        raise Kept("'%s' of a non-double" % m.group(0))
    prec = "" if m["prec"] is None else "." + (m["prec"] or "0")
    flags = m["flags"]
    return align(flags, False) + sign_alt_zero(flags) + (m["width"] or "") + prec + m[
        "conv"
    ], None


def string_field(m, kind, _bits):
    if kind != "string" or m["flags"].strip("-"):
        raise Kept("'%s'" % m.group(0))
    width = m["width"] or ""
    prec = "" if m["prec"] is None else "." + (m["prec"] or "0")
    return (align(m["flags"], True) if width else "") + width + prec, None


def char_field(m, kind, _bits):
    if m["flags"].strip("-") or m["length"]:
        raise Kept("'%s'" % m.group(0))
    width = m["width"] or ""
    cast = None if kind == "char" else "char"
    return (align(m["flags"], True) if width else "") + width, cast


def integer_field(m, kind, bits):
    if kind in ("float", "string"):
        raise Kept("'%s' of a %s" % (m.group(0), kind))
    return int_spec(m, kind, bits)


FIELDS = {"f": float_field, "s": string_field, "c": char_field}
FIELDS.update(dict.fromkeys("FeEgG", float_field))


def field(m, kind, bits):
    """The replacement field text and the static_cast target (or None)."""
    if (m["width"] or "") == "*" or m["prec"] == "*" or m["conv"] in "aApn":
        raise Kept("'%s'" % m.group(0))
    return FIELDS.get(m["conv"], integer_field)(m, kind, bits)


def cxx_literal(text):
    out = []
    for ch in text:
        o = ord(ch)
        if ch == "\n":
            out.append("\\n")
        elif ch == "\t":
            out.append("\\t")
        elif ch in '"\\':
            out.append("\\" + ch)
        elif 0x20 <= o <= 0x7E:
            out.append(ch)
        else:
            out.append("\\x{%x}" % o)
    return '"' + "".join(out) + '"'


def decode_literal(spelling):
    """The bytes a (possibly concatenated) ordinary C++ string literal holds."""
    out = []
    for piece in re.findall(r'"((?:[^"\\]|\\.)*)"', spelling):
        i = 0
        while i < len(piece):
            if ord(piece[i]) > 0x7E:
                raise Kept("non-ASCII text in the format")
            if piece[i] != "\\":
                out.append(piece[i])
                i += 1
                continue
            i = decode_escape(piece, i + 1, out)
    return "".join(out)


def decode_escape(piece, i, out):
    e = piece[i]
    if e in SIMPLE_ESCAPES:
        out.append(SIMPLE_ESCAPES[e])
        return i + 1
    delimited = re.match(r"([xo])\{([0-9a-fA-F]+)\}", piece[i:])
    if delimited:
        out.append(chr(int(delimited[2], 16 if delimited[1] == "x" else 8)))
        return i + delimited.end()
    m = re.match(r"x([0-9a-fA-F]+)|([0-7]{1,3})", piece[i:])
    if not m:
        raise Kept("escape '\\%s'" % e)
    out.append(chr(int(m[1], 16) if m[1] else int(m[2], 8)))
    return i + m.end()


def std_format(text, args):
    """The std::format string and per-argument casts for printf ``text``."""
    pieces, casts, pos, k = [], [], 0, 0
    for m in DIRECTIVE.finditer(text):
        pieces.append(literal_text(text[pos : m.start()]))
        pos = m.end()
        if m["conv"] == "%":
            pieces.append("%")
            continue
        if k >= len(args):
            raise Kept("fewer arguments than conversions")
        spec, cast = field(m, *arg_kind(args[k]))
        pieces.append("{" + (":" + spec if spec else "") + "}")
        casts.append(cast)
        k += 1
    if k != len(args):
        raise Kept("more arguments than conversions")
    pieces.append(literal_text(text[pos:]))
    return "".join(pieces), casts


def literal_text(text):
    """Literal format text: braces doubled; a stray '%' is a conversion the
    directive pattern did not recognize."""
    if "%" in text:
        raise Kept("an unrecognized conversion")
    return text.replace("{", "{{").replace("}", "}}")


def rewrite_call(call, source):
    """The (begin, end, text) edits that turn ``call`` into std::print."""
    name = callee_name(call)
    args = call["inner"][1:]
    stream = None
    if name == "fprintf":
        if not args or strip(args[0]).get("kind") != "DeclRefExpr":
            raise Kept("fprintf to a stream other than stdout / stderr")
        stream = strip(args[0]).get("referencedDecl", {}).get("name")
        if stream not in ("stdout", "stderr"):
            raise Kept("fprintf to a stream other than stdout / stderr")
        args = args[1:]
    literal = strip(args[0]) if args else {}
    if literal.get("kind") != "StringLiteral":
        raise Kept("a format that is not a string literal")
    lit_begin, lit_end = span(literal)
    text = decode_literal(source[lit_begin:lit_end].decode("utf-8"))
    fmt, casts = std_format(text, args[1:])
    func = "std::print"
    if fmt.endswith("\n"):
        func, fmt = "std::println", fmt[:-1]
    edits = [span(call["inner"][0]) + (func,), (lit_begin, lit_end, cxx_literal(fmt))]
    for arg, cast in zip(args[1:], casts):
        if cast is not None:
            a_begin, a_end = span(arg)
            edits.append((a_begin, a_begin, "static_cast<%s>(" % cast))
            edits.append((a_end, a_end, ")"))
    return edits


def leading_comment_end(source):
    """Offset of the first line that is neither a // comment nor blank."""
    at = 0
    for line in source.splitlines(keepends=True):
        if line.strip() and not line.startswith("//"):
            return at
        at += len(line)
    return 0


def add_include(source):
    if re.search(r"^#include <print>", source, re.M):
        return source
    last = None
    for m in re.finditer(r"^#include .*\n", source, re.M):
        last = m
    if last:
        at = last.end()
    else:
        # after the leading comment block (the test's RUN lines and intent)
        at = leading_comment_end(source)
    return source[:at] + "#include <print>\n" + source[at:]


def convert(path):
    """The rewritten source of ``path`` (an already-checked path)."""
    # clang's JSON offsets count BYTES: edit the UTF-8 bytes, not the str
    # (a comment's em dash would otherwise shift every later edit)
    with open(path, "rb") as f:
        source = f.read()
    edits, kept, seen = [], 0, set()
    for call in main_file_calls(run_clang(path), path):
        if callee_name(call) not in ("printf", "fprintf"):
            continue
        # a lambda's body is in the AST twice (the closure's operator() and
        # the LambdaExpr itself): rewrite each call site once
        where = call_offset(call)
        if where in seen:
            continue
        seen.add(where)
        try:
            edits.extend(rewrite_call(call, source))
        except Kept as why:
            kept += 1
            line = source.count(b"\n", 0, where) + 1
            print("%s:%d: kept: %s" % (path, line, why), file=sys.stderr)
    for begin, end, text in sorted(edits, key=lambda e: (e[0], e[1]), reverse=True):
        source = source[:begin] + text.encode("utf-8") + source[end:]
    source = source.decode("utf-8")
    if edits:
        source = add_include(source)
        if kept == 0:
            source = source.replace(PRINTF_DECL + "\n", "")
    return source


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--write", action="store_true", help="rewrite the files in place")
    ap.add_argument("files", nargs="+")
    ns = ap.parse_args(sys.argv[1:] if argv is None else argv)
    for name in ns.files:
        path = checked_path(name)
        out = convert(path)
        if ns.write:
            with open(path, "w", encoding="utf-8") as f:
                f.write(out)
        else:
            sys.stdout.write(out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
