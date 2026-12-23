# Pins FR-296's name fence: the canonical C++ includes C++23 <print>, which on
# the pinned libstdc++ (15.2, glibc 2.42) declares most of the C library at
# global scope.  A Rust item spelled like one of those names printed to C++
# clang rejects (`int div(int, int)` beside stdlib's `div_t div(int, int)`:
# "functions that differ only in their return type cannot be overloaded",
# measured on the subset samples div_by_zero / rs_div_by_zero), that defines
# the C library's own function (`int abs(int)`: clang -O2 folds the call as
# the builtin, so the printed program prints other bytes) or that a macro
# silently rewrites.  The invariants:
#  * the recorded lists are exactly what scripts/bx-print-names.py measures
#    on this toolchain (a toolchain bump that moves them fails here, loudly),
#    and a printed parameter's type is spelled as clang spells the library's;
#  * a MACRO name is refused as ANY identifier, located;
#  * a GLOBAL name is refused only for a ROOT-namespace item that collides
#    with it in C++: a struct or namespace with any global, a constant with
#    any global but a struct tag, a free function with a variable / typedef /
#    enumerator / namespace or a library function of the SAME parameter
#    types.  A free function overloading a library function with other
#    parameter types (bx-auto-static.cpp's `static int clone(int)` beside
#    glibc's 4-argument variadic clone) is valid C++ with <print> included
#    and stays in the subset: every printed argument has exactly its
#    parameter's type, so no printed call picks the library function.  A
#    local, a parameter or an item inside a namespace only shadows it;
#  * the printed C++ of an accepted program still compiles and prints what
#    the input prints; each refusal is a program that would not compile or
#    would print other bytes.
import importlib.util
import json
import os
import shutil
import subprocess

import pytest

import ruledoc
from emitrust_bx import cli
from emitrust_bx import cxx_print as CP
from emitrust_bx import kernel as K
from emitrust_bx import print_names as PN
from emitrust_bx import rs_parse as RP
from emitrust_bx import typecheck as TC

needs_clang = pytest.mark.skipif(
    shutil.which("clang++") is None, reason="clang++ not on PATH"
)


def load_script():
    spec = importlib.util.spec_from_file_location(
        "bx_print_names",
        os.path.join(ruledoc.REPO, "scripts", "bx-print-names.py"),
    )
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def parse_errors(src):
    prog, errs = RP.rs_parse_all(src)
    return prog, [m for _, m in errs]


@needs_clang
def test_recorded_lists_are_the_measured_ones():
    macros, globs = load_script().measure()
    assert PN.PRINT_MACROS == frozenset(macros)
    assert PN.PRINT_FUNCTIONS == {
        k: frozenset(ps) for k, (kinds, ps) in globs.items() if "function" in kinds
    }
    assert PN.PRINT_TAGS == frozenset(k for k, (kd, _) in globs.items() if "tag" in kd)
    assert PN.PRINT_OTHERS == frozenset(
        k for k, (kd, _) in globs.items() if "other" in kd
    )
    assert PN.PRINT_GLOBALS == frozenset(globs)
    # the names the subset samples and bx-auto-static.cpp ran into, and a macro
    assert PN.PRINT_FUNCTIONS["div"] == {("int", "int")}
    assert PN.PRINT_FUNCTIONS["abs"] == {("int",)}
    assert PN.PRINT_FUNCTIONS["clone"] == {
        ("int (*)(void *)", "void *", "int", "void *")
    }
    assert "tm" in PN.PRINT_TAGS
    assert "tm" not in PN.PRINT_FUNCTIONS
    assert "tm" not in PN.PRINT_OTHERS
    assert {"daylight", "div_t"} <= PN.PRINT_OTHERS
    assert "errno" in PN.PRINT_MACROS


@needs_clang
def test_printed_parameter_types_are_clangs_spelling(tmp_path):
    # every Kernel parameter type that can equal a C library one, printed by
    # cxx_print's spelling, read back through the script's normalization
    script = load_script()
    cases = []
    for name in TC.CANON_PARAM:
        t = K.Prim(name)
        cases.append(t)
        cases += [K.PtrT(t, False), K.PtrT(t, True)]
    decls = []
    for i, t in enumerate(cases):
        if isinstance(t, K.PtrT):
            decls.append("void f%d(%s const p);" % (i, CP.cxx_ty(t)))
        else:
            decls.append("void f%d(const %s x);" % (i, CP.cxx_ty(t)))
    src = tmp_path / "p.cpp"
    src.write_text("#include <cstddef>\n" + "\n".join(decls) + "\n")
    tu = json.loads(
        subprocess.run(
            ["clang++", "-std=c++23", "-fsyntax-only", "-Xclang", "-ast-dump=json"]
            + [str(src)],
            check=True,
            capture_output=True,
        ).stdout
    )
    tdefs = script.typedef_map(tu)
    assert tdefs["std::size_t"] == "unsigned long"
    got = {
        n["name"]: [
            script.param_type(p["type"], tdefs)
            for p in n.get("inner", [])
            if p.get("kind") == "ParmVarDecl"
        ]
        for n in tu["inner"]
        if n.get("kind") == "FunctionDecl" and n.get("name", "").startswith("f")
    }
    for i, t in enumerate(cases):
        assert got["f%d" % i] == [TC.canon_param(t)], t


def test_root_function_with_a_library_functions_parameters_is_refused():
    # other return type: clang rejects the printed C++ (test below)
    _, errs = parse_errors(
        "fn div(a: i32, b: i32) -> i32 {\n    return a / b;\n}\n\n"
        'fn main() {\n    print!("{}\\n", div(7, 2));\n}\n'
    )
    assert errs == [
        "function 'div(int, int)' has the parameter types of the C library function "
        "the canonical <print> include declares at global scope (one function)"
    ]
    # same return type: the printed C++ defines the C library's abs
    _, errs = parse_errors(
        "fn abs(x: i32) -> i32 {\n    return x + 1;\n}\n\n"
        'fn main() {\n    print!("{}\\n", abs(4));\n}\n'
    )
    assert errs == [
        "function 'abs(int)' has the parameter types of the C library function "
        "the canonical <print> include declares at global scope (one function)"
    ]


def run_cxx(tmp_path, name, text, flags=("-O2",)):
    src = tmp_path / (name + ".cpp")
    src.write_text(text)
    exe = tmp_path / name
    r = subprocess.run(
        ["clang++", "-std=c++23", *flags, str(src), "-o", str(exe)],
        capture_output=True,
        text=True,
    )
    if r.returncode != 0:
        return None, r.stderr
    return subprocess.run([str(exe)], check=True, capture_output=True).stdout, ""


@needs_clang
def test_the_same_signature_refusals_are_genuine(tmp_path):
    # the canonical spelling the printer would give the two refused programs
    out, err = run_cxx(
        tmp_path,
        "div",
        "#include <print>\n\nint div(const int a, const int b) {\n    return a / b;\n}\n\n"
        'int main() {\n    std::println("{}", div(7, 2));\n    return 0;\n}\n',
    )
    assert out is None
    assert "functions that differ only in their return type" in err
    out, err = run_cxx(
        tmp_path,
        "abs",
        "#include <print>\n\nint abs(const int x) {\n    return x + 1;\n}\n\n"
        'int main() {\n    std::println("{}", abs(4));\n    return 0;\n}\n',
    )
    assert err == ""
    assert out == b"4\n"  # the builtin abs, not the program's (Rust prints 5)


def test_root_function_beside_a_library_variable_or_typedef_is_refused():
    for name in ("daylight", "div_t"):
        _, errs = parse_errors(
            "fn %s(x: i32) -> i32 {\n    return x;\n}\n\n"
            'fn main() {\n    print!("{}\\n", %s(4));\n}\n' % (name, name)
        )
        assert errs == [
            "identifier '%s' is declared at global scope by the canonical <print> include"
            % name
        ]


@needs_clang
def test_the_different_kind_refusals_are_genuine(tmp_path):
    for name in ("daylight", "div_t"):
        out, err = run_cxx(
            tmp_path,
            name,
            "#include <print>\n\nint %s(const int x) {\n    return x;\n}\n\n"
            "int main() {\n    return 0;\n}\n" % name,
        )
        assert out is None
        assert "redefinition of '%s' as different kind of symbol" % name in err


def test_root_const_and_struct_collisions():
    # a constant beside a library function: a redefinition
    _, errs = parse_errors(
        'const clone: i32 = 3;\n\nfn main() {\n    print!("{}\\n", clone);\n}\n'
    )
    assert errs == [
        "identifier 'clone' is declared at global scope by the canonical <print> include"
    ]
    # a constant beside a struct tag only hides it (C++ lets a variable hide
    # a class name): accepted, and its printed C++ compiles (test below)
    _, errs = parse_errors(TM_CONST)
    assert errs == []
    # a struct beside a tag is a redefinition; beside a function the
    # function hides the class name from the printed uses
    for name in ("tm", "clone"):
        _, errs = parse_errors(
            "#[derive(Clone)]\nstruct %s {\n    pub a: i32,\n}\n\nfn main() {\n}\n"
            % name
        )
        assert errs == [
            "struct name: identifier '%s' is declared at global scope by the "
            "canonical <print> include" % name
        ]


TM_CONST = (
    "const tm: i32 = 3;\n\nfn tm_plus(x: i32) -> i32 {\n    return x + tm;\n}\n\n"
    'fn main() {\n    print!("{}\\n", tm_plus(1));\n}\n'
)
OVERLOADS = (
    "#include <print>\n\n"
    "static int clone(const int x) {\n    return x * 5;\n}\n\n"
    "int tm(const int x) {\n    return clone(x) + 1;\n}\n\n"
    'int main() {\n    std::println("{} {}", clone(4), tm(2));\n    return 0;\n}\n'
)


@needs_clang
def test_overloading_a_library_function_stays_in_the_subset(tmp_path):
    # bx-auto-static.cpp's case: `clone(int)` overloads glibc's 4-argument
    # variadic clone, `tm(int)` hides `struct tm`; valid C++ with <print>
    src = tmp_path / "in.cpp"
    src.write_text(OVERLOADS)
    prog, errs = cli.load_cpp(str(src), "clang++")
    assert errs == []
    text = CP.cxx_print(prog)
    assert "int clone(const int x) {" in text
    assert "int tm(const int x) {" in text
    native, err = run_cxx(tmp_path, "native", OVERLOADS)
    assert err == ""
    printed, err = run_cxx(tmp_path, "printed", text)
    assert err == ""
    assert native == b"20 11\n"
    assert printed == native
    # and from Rust, the same program
    rprog, rerrs = parse_errors(
        "fn clone(x: i32) -> i32 {\n    return x * 5;\n}\n\n"
        "fn tm(x: i32) -> i32 {\n    return clone(x) + 1;\n}\n\n"
        'fn main() {\n    print!("{} {}\\n", clone(4), tm(2));\n}\n'
    )
    assert rerrs == []
    assert CP.cxx_print(rprog) == text


@needs_clang
def test_const_hiding_a_tag_compiles(tmp_path):
    prog, errs = parse_errors(TM_CONST)
    assert errs == []
    out, err = run_cxx(tmp_path, "tm", CP.cxx_print(prog))
    assert err == ""
    assert out == b"4\n"


def test_local_and_namespaced_globals_only_shadow():
    prog, errs = parse_errors(
        "mod m {\n    pub fn div(a: i32, b: i32) -> i32 {\n        return a / b;\n    }\n}\n\n"
        "fn main() {\n    let time: i32 = m::div(7, 2);\n"
        '    print!("{}\\n", time);\n}\n'
    )
    assert errs == []
    assert "int div(const int a, const int b)" in CP.cxx_print(prog)


def test_macro_name_is_refused_anywhere():
    _, errs = parse_errors(
        'fn main() {\n    let errno: i32 = 1;\n    print!("{}\\n", errno);\n}\n'
    )
    assert errs == ["identifier 'errno' is reserved by the canonical spelling"]


@needs_clang
def test_shadowing_program_compiles(tmp_path):
    prog, errs = parse_errors(
        "mod m {\n    pub fn div(a: i32, b: i32) -> i32 {\n        return a / b;\n    }\n}\n\n"
        "fn main() {\n    let time: i32 = m::div(7, 2);\n"
        '    print!("{}\\n", time);\n}\n'
    )
    assert errs == []
    src = tmp_path / "t.cpp"
    src.write_text(CP.cxx_print(prog))
    subprocess.run(
        ["clang++", "-std=c++23", "-fsyntax-only", str(src)],
        check=True,
        capture_output=True,
    )
