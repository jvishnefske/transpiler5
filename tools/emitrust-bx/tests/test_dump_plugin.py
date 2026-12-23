# Pins FR-296's dump plugin (tools/emitrust-bx-dump): with
# $EMITRUST_BX_CLANG_PLUGIN set (test/lit.cfg.py sets it to the built
# plugin), cxx_import reads clang's JSON AST WITHOUT the bodies of functions
# declared in system headers. The invariants, and why each is load-bearing:
#  * the import is THE SAME: for programs that use what the subset reads from
#    the library (std::print/println, std::vector, std::string, a std::sort
#    instantiated with a lambda, a function template, a struct method, a
#    refused construct, a project header imported by --normalize
#    --project-root), the program, the refusals and the notes are equal with
#    and without the plugin -- the plugin only drops what the import never
#    reads, so it may only make it cheaper;
#  * it drops exactly the library bodies: the main file keeps its body;
#  * the environment variable names only the built plugin by absolute path
#    (a library loaded into clang), anything else is an error, never ignored.
import os
import shutil

import pytest

from emitrust_bx import cli
from emitrust_bx import cxx_import as CI

needs_plugin = pytest.mark.skipif(
    shutil.which("clang++") is None or not os.environ.get(CI.DUMP_PLUGIN_ENV),
    reason="clang++ or the built emitrust-bx-dump plugin (lit sets %s)"
    % CI.DUMP_PLUGIN_ENV,
)

RICH = """#include <algorithm>
#include <print>
#include <string>
#include <vector>

struct Acc {
    int total;
    int add(int x) {
        total += x;
        return total;
    }
};

template <typename T>
T twice(T x) {
    return x + x;
}

int main() {
    std::vector<int> v = {3, 1, 2};
    std::sort(v.begin(), v.end(), [](int a, int b) { return a > b; });
    std::string s = "ab";
    Acc a{0};
    for (const int x : v) {
        a.add(twice(x));
    }
    std::println("{} {} {}", a.total, s, v[0]);
    int* p = nullptr;
    std::print("{}\\n", s.size());
    return p == nullptr ? 0 : 1;
}
"""

HEADER = """#pragma once
typedef int count_t;
inline count_t Twice(count_t x) {
    return x + x;
}
"""

USES_HEADER = """#include <print>
#include "lib.h"

int main() {
    count_t n = Twice(4);
    std::println("{}", n);
    return 0;
}
"""


def load_both(monkeypatch, path, normalize=False, root=None):
    """(with the plugin, without it): each (program, refusals, notes)."""
    out = []
    for keep in (True, False):
        if not keep:
            monkeypatch.delenv(CI.DUMP_PLUGIN_ENV)
        notes = []
        prog, errs = cli.load_cpp(str(path), "clang++", normalize, notes, root)
        out.append((prog, errs, notes))
    return out


@needs_plugin
def test_rich_program_imports_the_same(tmp_path, monkeypatch):
    p = tmp_path / "rich.cpp"
    p.write_text(RICH)
    with_plugin, without = load_both(monkeypatch, p)
    assert with_plugin == without
    assert with_plugin[1], "the raw pointer is a located refusal on both paths"


@needs_plugin
def test_project_header_import_is_the_same(tmp_path, monkeypatch):
    (tmp_path / "lib.h").write_text(HEADER)
    p = tmp_path / "main.cpp"
    p.write_text(USES_HEADER)
    with_plugin, without = load_both(monkeypatch, p, True, str(tmp_path))
    assert with_plugin == without
    prog, errs, notes = with_plugin
    assert errs == []
    assert notes


def kinds(node, kind):
    stack, n = [node], 0
    while stack:
        x = stack.pop()
        if isinstance(x, dict):
            n += x.get("kind") == kind
            stack.extend(x.values())
        elif isinstance(x, list):
            stack.extend(x)
    return n


@needs_plugin
def test_only_library_bodies_are_dropped(tmp_path, monkeypatch):
    p = tmp_path / "m.cpp"
    p.write_text(
        "#include <utility>\n\nint main() {\n    int a = 1;\n    return std::move(a);\n}\n"
    )
    stripped = CI.run_clang(str(p))
    monkeypatch.delenv(CI.DUMP_PLUGIN_ENV)
    full = CI.run_clang(str(p))
    assert kinds(stripped, "CompoundStmt") == 1  # main's own body
    assert kinds(full, "CompoundStmt") > 1  # std::move's and the rest


def test_dump_flags(monkeypatch, tmp_path):
    monkeypatch.delenv(CI.DUMP_PLUGIN_ENV, raising=False)
    assert CI.dump_flags() == ["-Xclang", "-ast-dump=json"]
    built = tmp_path / CI.DUMP_PLUGIN_NAME
    built.write_bytes(b"")
    monkeypatch.setenv(CI.DUMP_PLUGIN_ENV, str(built))
    assert CI.dump_flags() == [
        "-fplugin=" + str(built),
        "-Xclang",
        "-add-plugin",
        "-Xclang",
        "bx-json",
    ]
    other = tmp_path / "other.so"
    other.write_bytes(b"")
    for bad in (
        CI.DUMP_PLUGIN_NAME,
        str(other),
        str(tmp_path / "x" / CI.DUMP_PLUGIN_NAME),
    ):
        monkeypatch.setenv(CI.DUMP_PLUGIN_ENV, bad)
        with pytest.raises(CI.ClangError, match=CI.DUMP_PLUGIN_ENV):
            CI.dump_flags()
