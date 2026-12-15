# Pins scripts/bx-stage-c-corpus.py (FR-285), the instrument that makes the
# zlib / bzip2 measurement reproducible.  The invariants: every library
# translation unit of both projects is staged as a .cpp beside ALL of its
# project's headers (a missing header would turn a census row into a clang
# error and the file into NOT_A_PROGRAM); a missing library file is a hard
# error, never a silently smaller corpus; and an --out that already holds
# something is refused, so two measurements can never mix their staged files.
import importlib.util
import os

import pytest

import ruledoc

spec = importlib.util.spec_from_file_location(
    "bx_stage_c_corpus", os.path.join(ruledoc.REPO, "scripts", "bx-stage-c-corpus.py")
)
S = importlib.util.module_from_spec(spec)
spec.loader.exec_module(S)


def fake(tmp_path, name, units, headers):
    d = tmp_path / name
    d.mkdir()
    for u in units:
        (d / (u + ".c")).write_text("int %s_f(void) { return 0; }\n" % u)
    for h in headers:
        (d / h).write_text("/* %s */\n" % h)
    return str(d)


def test_stage_copies_headers_and_renames_units(tmp_path):
    src = fake(tmp_path, "z", ["a", "b"], ["x.h", "y.h"])
    out = str(tmp_path / "out")
    got = S.stage(src, out, ["a", "b"])
    assert [os.path.basename(g) for g in got] == ["a.cpp", "b.cpp"]
    assert sorted(os.listdir(out)) == ["a.cpp", "b.cpp", "x.h", "y.h"]
    assert "a_f" in open(got[0]).read()


def test_stage_refuses_a_tree_missing_a_unit(tmp_path):
    src = fake(tmp_path, "z", ["a"], ["x.h"])
    with pytest.raises(FileNotFoundError):
        S.stage(src, str(tmp_path / "out"), ["a", "missing"])


def test_unit_lists_match_the_pinned_projects():
    assert len(S.ZLIB) == 15
    assert len(S.BZIP2) == 8
    assert "adler32" in S.ZLIB
    assert "bzlib" in S.BZIP2
    assert len(set(S.ZLIB)) == 15
    assert len(set(S.BZIP2)) == 8


def test_main_stages_both_and_refuses_a_dirty_out(tmp_path, capsys):
    z = fake(tmp_path, "zl", S.ZLIB, ["zlib.h"])
    b = fake(tmp_path, "bz", S.BZIP2, ["bzlib.h"])
    out = str(tmp_path / "corpus")
    assert S.main(["--zlib", z, "--bzip2", b, "--out", out]) == 0
    printed = capsys.readouterr().out.split()
    assert len(printed) == 23
    assert all(p.endswith(".cpp") for p in printed)
    assert os.path.exists(os.path.join(out, "zlib", "zlib.h"))
    assert os.path.exists(os.path.join(out, "bzip2", "bzlib.h"))
    with pytest.raises(SystemExit):
        S.main(["--zlib", z, "--bzip2", b, "--out", out])
