# Pins that scripts/bx-census.py RECORDS which emitrust-bx arguments its numbers
# are for (FR-286).  Before this, a census run's `--normalize` lived only in the
# environment of the shell that started it and in the name of the output
# directory, so a plain figure and a normalized one were indistinguishable once
# the directory was renamed -- the exact confusion FR-285 found in the weekly
# frontier (a "frontier" that had never been told to normalize).  The program is
# one `do-while`, which is outside the plain subset and inside the normalized one,
# so the recorded argument is also checked against its observable effect.
import importlib.util
import json
import multiprocessing
import os
import sys
import types

import ruledoc

spec = importlib.util.spec_from_file_location(
    "bx_census_fr286", os.path.join(ruledoc.REPO, "scripts", "bx-census.py")
)
C = importlib.util.module_from_spec(spec)
sys.modules["bx_census_fr286"] = C  # the worker pool pickles census.analyze by name
spec.loader.exec_module(C)

BX = os.path.join(ruledoc.REPO, "tools", "emitrust-bx", "emitrust-bx.py")
PROG = """\
int count_down(int n) {
  int s = 0;
  do {
    s += n;
    n -= 1;
  } while (n > 0);
  return s;
}
"""


def run(tmp_path, monkeypatch, extra):
    # the census is a script: its pool workers re-import it as __main__.  Here it
    # is a module of the test process, so fork the workers (they inherit it)
    fork = types.SimpleNamespace(Pool=multiprocessing.get_context("fork").Pool)
    monkeypatch.setattr(C, "multiprocessing", fork)
    src = tmp_path / "p.cpp"
    src.write_text(PROG)
    out = tmp_path / ("out-" + (extra.strip("-") or "plain"))
    monkeypatch.setenv("BX_EXTRA_ARGS", extra)
    rc = C.main(["--bx", BX, "--out", str(out), "-j", "1", "--files", str(src)])
    assert rc == 0
    with open(out / "census.json") as f:
        data = json.load(f)
    with open(out / "summary.txt") as f:
        return data, f.read()


def clean_functions(data):
    return sum(
        1
        for r in data["records"]
        for fn in r.get("functions", [])
        if not fn["diags"] and not fn["container_diags"]
    )


def test_census_records_plain_and_the_effect_is_visible(tmp_path, monkeypatch, capsys):
    data, text = run(tmp_path, monkeypatch, "")
    capsys.readouterr()
    assert data["bx_extra_args"] == ""
    assert "bx args = none: the plain subset" in text.splitlines()[0]
    assert clean_functions(data) == 0


def test_census_records_normalize_and_the_effect_is_visible(
    tmp_path, monkeypatch, capsys
):
    data, text = run(tmp_path, monkeypatch, "--normalize")
    capsys.readouterr()
    assert data["bx_extra_args"] == "--normalize"
    assert "bx args = --normalize" in text.splitlines()[0]
    assert clean_functions(data) == 1


def test_from_json_rerender_keeps_the_recorded_arguments(tmp_path, monkeypatch, capsys):
    data, _ = run(tmp_path, monkeypatch, "--normalize")
    capsys.readouterr()
    src = tmp_path / "out-normalize" / "census.json"
    out2 = tmp_path / "again"
    # the re-render must report what the run recorded, not the current shell
    monkeypatch.setenv("BX_EXTRA_ARGS", "")
    assert C.main(["--from-json", str(src), "--out", str(out2)]) == 0
    capsys.readouterr()
    with open(out2 / "summary.txt") as f:
        assert "bx args = --normalize" in f.readline()
