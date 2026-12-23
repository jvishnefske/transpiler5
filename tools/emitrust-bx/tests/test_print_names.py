# Pins FR-296's name fence: the canonical C++ includes C++23 <print>, which on
# the pinned libstdc++ (15.2, glibc 2.42) declares most of the C library at
# global scope.  A Rust item spelled like one of those names printed to C++
# clang rejects (`int div(int, int)` beside stdlib's `div_t div(int, int)`:
# "functions that differ only in their return type cannot be overloaded",
# measured on the subset samples div_by_zero / rs_div_by_zero) or that a macro
# silently rewrites.  The invariants:
#  * the recorded lists are exactly what scripts/bx-print-names.py measures
#    on this toolchain (a toolchain bump that moves them fails here, loudly);
#  * a MACRO name is refused as ANY identifier, located;
#  * a GLOBAL name is refused only for a ROOT-namespace item (function,
#    constant, struct, namespace): a local, a parameter or an item inside a
#    namespace only shadows it, so it stays in the subset;
#  * the printed C++ of an accepted program still compiles (the fence is the
#    reason an accepted Rust `quot` / a namespaced `div` builds).
import importlib.util
import os
import shutil
import subprocess

import pytest

import ruledoc
from emitrust_bx import cxx_print as CP
from emitrust_bx import print_names as PN
from emitrust_bx import rs_parse as RP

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
    assert PN.PRINT_GLOBALS == frozenset(globs)
    # the two names the subset samples ran into, and a macro
    assert "div" in PN.PRINT_GLOBALS
    assert "abs" in PN.PRINT_GLOBALS
    assert "errno" in PN.PRINT_MACROS


def test_root_function_named_like_a_global_is_refused():
    _, errs = parse_errors(
        "fn div(a: i32, b: i32) -> i32 {\n    return a / b;\n}\n\n"
        'fn main() {\n    print!("{}\\n", div(7, 2));\n}\n'
    )
    assert errs == [
        "identifier 'div' is declared at global scope by the canonical <print> include"
    ]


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
