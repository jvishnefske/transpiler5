#!/usr/bin/env python3
"""bx-print-names: measure the names `#include <print>` puts in a C++
translation unit's global scope, for emitrust-bx's canonical C++.

FR-292 made the canonical C++ print with C++23 `std::print` /
`std::println`, so every printed program includes <print>.  On the pinned
libstdc++ (15.2, glibc 2.42) <print> includes <format>, which brings in
most of the C library: `div`, `abs`, `time`, `tm`, `errno`, `alloca`, ...
A Rust item spelled like one of them prints to C++ that clang rejects
(`int div(int, int)` differs from stdlib's `div_t div(int, int)` only in
its return type) or that silently means something else (an identifier
spelled like a macro).  The checker therefore refuses, located:

  * a MACRO name as any identifier (a macro rewrites every use);
  * a GLOBAL name as the name of a root-namespace item only where the C++
    rules make the two one entity or a conflict (a local or a member of
    that name only shadows it):
      - a struct or a namespace: any global of that name (a redefinition,
        or a class name a same-named function hides from the printed uses);
      - a constant: any global but a struct/union/enum TAG (a variable
        hides a class name; anything else is a redefinition);
      - a free function: a variable, typedef, enumerator or namespace of
        that name (a redefinition as a different kind of symbol), or a
        library FUNCTION with the same parameter types (a redeclaration:
        `div_t div(int, int)` vs `int div(int, int)` "differ only in their
        return type"; `int abs(int)` defines the C library's own abs, which
        clang -O2 still folds as the builtin).  A library function with
        other parameter types is an overload the printed calls never pick:
        every printed argument has exactly its parameter's type (normal
        form N1), and an identity conversion beats any other.

FUNCTIONS records each library function's parameter types as clang's
canonical spelling with the top-level qualifiers and array/function decay a
function type drops (and `restrict`, which only makes two lists compare
equal more often, i.e. refuses more).

Names <cstdio> declares are typecheck.RESERVED already and are left out.
This script writes tools/emitrust-bx/emitrust_bx/print_names.py; run it
inside `nix develop` and commit the result (test_print_names.py re-measures
and compares, so a toolchain bump that moves the list fails loudly).

    nix develop -c python3 scripts/bx-print-names.py            # print
    nix develop -c python3 scripts/bx-print-names.py --write    # record
"""

import argparse
import json
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from _safe_paths import checked_executable  # noqa: E402

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(REPO, "tools", "emitrust-bx", "emitrust_bx", "print_names.py")
IDENT = re.compile(r"[A-Za-z]\w*\Z", re.ASCII)
DECL_KINDS = (
    "FunctionDecl",
    "VarDecl",
    "TypedefDecl",
    "TypeAliasDecl",
    "RecordDecl",
    "CXXRecordDecl",
    "EnumDecl",
    "EnumConstantDecl",
    "NamespaceDecl",
)


def _clang(args, src):
    with tempfile.TemporaryDirectory() as d:
        path = os.path.join(d, "t.cpp")
        with open(path, "w", encoding="utf-8") as f:
            f.write(src)
        cmd = [checked_executable("clang++"), "-std=c++23", "-w"] + args + [path]
        return subprocess.run(
            cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, check=True
        ).stdout


TAG_KINDS = ("RecordDecl", "CXXRecordDecl", "EnumDecl")
TOP_QUAL = re.compile(r"(?:\s*\b(?:const|volatile)\b)+\Z")
LEAD_QUAL = re.compile(r"\A(?:(?:const|volatile)\s+)+")
ARRAY = re.compile(r"\s*\[[^\]]*\]\Z")


ARITH = re.compile(
    r"(?:(?:unsigned|signed|char|short|int|long|float|double|bool|wchar_t|"
    r"char8_t|char16_t|char32_t|__int128)\s*)+\Z"
)
NAME = re.compile(r"(?<![\w:])((?:struct|union|enum)\s+)?((?:std::)?[A-Za-z_]\w*)")


def typedef_map(tu):
    """Typedef name -> its builtin arithmetic type, for every typedef at
    global scope or in namespace std (``std::size_t``) whose type resolves
    to one.  clang's JSON desugars only a TOP-level typedef
    (`desugaredQualType`), so `const size_t *` keeps its spelling: the
    parameter lists resolve these names themselves."""
    raw = {}

    def collect(nodes, prefix):
        for n in nodes:
            k = n.get("kind")
            if k == "LinkageSpecDecl":
                collect(n.get("inner", []), prefix)
            elif k == "NamespaceDecl" and n.get("name") == "std" and not prefix:
                collect(n.get("inner", []), "std::")
            elif k in ("TypedefDecl", "TypeAliasDecl") and n.get("name"):
                t = n.get("type", {})
                raw[prefix + n["name"]] = t.get("desugaredQualType") or t.get(
                    "qualType", ""
                )

    collect(tu.get("inner", []), "")
    out = {}
    for name in raw:
        seen, t = set(), raw[name]
        while t in raw and t not in seen:
            seen.add(t)
            t = raw[t]
        if ARITH.match(t):
            out[name] = t
    return out


def param_type(t, tdefs):
    """A ParmVarDecl's type as the function type sees it: canonical (each
    arithmetic typedef resolved), no `restrict`, no top-level
    const/volatile, a top-level array decayed to a pointer."""
    s = t.get("desugaredQualType") or t.get("qualType") or ""
    s = re.sub(r"\s*\b(?:__restrict__|__restrict|restrict)\b", "", s)
    s = NAME.sub(
        lambda m: m.group(0) if m.group(1) else tdefs.get(m.group(2), m.group(2)), s
    )
    s = " ".join(s.split())
    if ARRAY.search(s):
        s = ARRAY.sub("", s)
        return s + ("*" if s.endswith("*") else " *")
    if "*" in s or "&" in s:
        return TOP_QUAL.sub("", s)
    return LEAD_QUAL.sub("", s)


def _globals(header):
    """name -> (kinds, set of parameter-type tuples) for every named
    declaration at global scope: kind "function", "tag" or "other"."""
    tu = json.loads(_clang(["-fsyntax-only", "-Xclang", "-ast-dump=json"], header))
    tdefs = typedef_map(tu)
    out = {}

    def add(n):
        name = n.get("name") or ""
        if not IDENT.match(name):
            return
        kinds, params = out.setdefault(name, (set(), set()))
        k = n.get("kind")
        if k == "FunctionDecl":
            kinds.add("function")
            params.add(
                tuple(
                    param_type(p.get("type", {}), tdefs)
                    for p in n.get("inner", [])
                    if p.get("kind") == "ParmVarDecl"
                )
            )
        else:
            kinds.add("tag" if k in TAG_KINDS else "other")

    def visit(nodes):
        for n in nodes:
            if n.get("kind") == "LinkageSpecDecl":
                visit(n.get("inner", []))
                continue
            if n.get("kind") == "EnumDecl":
                visit(n.get("inner", []))
            if n.get("kind") in DECL_KINDS and not n.get("isImplicit"):
                add(n)

    visit(tu.get("inner", []))
    return out


def _macros(header):
    text = _clang(["-E", "-dM"], header).decode("utf-8", "replace")
    out = set()
    for line in text.splitlines():
        m = re.match(r"#define ([A-Za-z]\w*)", line, re.ASCII)
        if m:
            out.add(m.group(1))
    return out


def measure():
    sys.path.insert(0, os.path.join(REPO, "tools", "emitrust-bx"))
    from emitrust_bx import typecheck as TC

    known = set(TC.RESERVED) | set(TC.CXX_KEYWORDS)
    base = "#include <cstdio>\n"
    head = "#include <print>\n"
    macros = (_macros(head) - _macros(base)) - known
    have = _globals(head)
    drop = set(_globals(base)) | known | macros
    globs = {k: v for k, v in have.items() if k not in drop}
    return sorted(macros), globs


def render(macros, globs):
    def block(name, items, doc):
        lines = ["# %s" % doc, "%s = frozenset(" % name, "    {"]
        lines += ['        "%s",' % x for x in items]
        lines += ["    }", ")", ""]
        return lines

    funcs = sorted(k for k, (kinds, _) in globs.items() if "function" in kinds)
    out = [
        '"""Names `#include <print>` declares at global scope (FR-292).',
        "",
        "GENERATED by scripts/bx-print-names.py on the pinned toolchain; do not",
        "edit.  typecheck refuses a MACRO name as any identifier and a GLOBAL",
        "name as a root-namespace item where C++ makes the two collide (see",
        'the script\'s docstring)."""',
        "",
    ]
    out += block("PRINT_MACROS", macros, "object-like and function-like macros")
    out.append("")
    out += [
        "# library functions: name -> the parameter-type lists of its declarations",
        "PRINT_FUNCTIONS = {",
    ]
    for k in funcs:
        out.append('    "%s": frozenset(' % k)
        out.append("        {")
        for ps in sorted(globs[k][1]):
            inner = ", ".join('"%s"' % p for p in ps)
            line = "            (%s%s)," % (inner, "," if len(ps) == 1 else "")
            if len(line) <= 88:
                out.append(line)
                continue
            # the layout `ruff format` gives a tuple too long for one line
            out.append("            (")
            out += ['                "%s",' % p for p in ps]
            out.append("            ),")
        out.append("        }")
        out.append("    ),")
    out += ["}", ""]
    out += block(
        "PRINT_TAGS",
        sorted(k for k, (kinds, _) in globs.items() if "tag" in kinds),
        "struct / union / enum tags",
    )
    out.append("")
    out += block(
        "PRINT_OTHERS",
        sorted(k for k, (kinds, _) in globs.items() if "other" in kinds),
        "variables, typedefs, enumerators, namespaces",
    )
    out.append("")
    out += [
        "# every global name",
        "PRINT_GLOBALS = frozenset(PRINT_FUNCTIONS) | PRINT_TAGS | PRINT_OTHERS",
    ]
    return "\n".join(out).rstrip("\n") + "\n"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--write", action="store_true")
    a = ap.parse_args(argv)
    text = render(*measure())
    if a.write:
        with open(OUT, "w", encoding="utf-8") as f:
            f.write(text)
    else:
        sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
