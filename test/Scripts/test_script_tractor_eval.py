# Pins scripts/tractor-eval.py's bookkeeping: how it finds the TRACTOR
# corpus's cases, which sources make up each case's ONE artifact, and how it
# folds the corpus runner's JUnit verdict into an outcome. These are the
# places a wrong answer would silently move the criterion-(a) number: a case
# dropped from the denominator, a translation unit handed over twice, a
# has_ub-skipped case counted as a pass, or a missing export reported as a
# miscompile. The corpus and cmake's file API reply are synthetic trees in
# tmp_path; the one real tool run is `nm` over a shared object clang builds.
import json
import subprocess
import xml.etree.ElementTree as ET
from pathlib import Path

import pytest

import scriptmod

TE = scriptmod.load("tractor-eval.py")


def write(path: Path, text: str = "") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")
    return path


# ---------------------------------------------------------------- discovery


@pytest.fixture
def corpus(tmp_path):
    root = tmp_path / "corpus"
    pub = root / "Public-Tests"
    # an exec case with a nested include dir and a build dir to ignore
    ex = pub / "B01" / "sum"
    write(ex / "test_vectors" / "v1.json", "{}")
    write(ex / "test_case" / "src" / "main.c", "int main(void){return 0;}\n")
    write(ex / "test_case" / "include" / "sum.h")
    write(ex / "test_case" / "build" / "generated.c")
    # a _lib case naming its library and symbol explicitly
    lib = pub / "B01" / "crc16_lib"
    write(lib / "test_vectors" / "v1.json", "{}")
    write(lib / "test_case" / "crc.c", "int crc(void){return 0;}\n")
    write(
        lib / "runner" / "src" / "main.rs",
        'harness!(\n    library: "crc",\n    symbol: "crc16_ccitt",\n);\n',
    )
    # a _lib case with only the short harness form: names are derived
    short = pub / "B02" / "blake_lib"
    write(short / "test_vectors" / "v1.json", "{}")
    write(short / "test_case" / "b.c")
    write(short / "runner" / "src" / "main.rs", "harness!();\n")
    # a case whose test_case is a symlink into a sibling's tree
    link = pub / "B02" / "linked"
    write(link / "test_vectors" / "v.json", "{}")
    (link / "test_case").symlink_to(ex / "test_case")
    # a case with a CMake wrapper and presets
    wrap = pub / "B02" / "sphincs_lib"
    write(wrap / "test_vectors" / "v.json", "{}")
    write(wrap / "test_case" / "s.c")
    write(wrap / "CMakeLists.txt", "project(x C)\n")
    write(
        wrap / "CMakePresets.json",
        json.dumps(
            {
                "configurePresets": [
                    {"name": "base", "cacheVariables": {"SECPAR": 128, "T": "a"}},
                    {"name": "mid", "inherits": "base", "cacheVariables": {"T": "b"}},
                    {
                        "name": "test",
                        "inherits": ["mid", "missing"],
                        "cacheVariables": {"HASH_BACKEND": "sha2"},
                    },
                ]
            }
        ),
    )
    # not a case (no test_vectors), and a case that ships no sources
    write(pub / "B02" / "notes" / "README")
    write(pub / "B03" / "empty" / "test_vectors" / "v.json", "{}")
    (pub / "B03" / "empty" / "test_case").mkdir()
    write(pub / "stray-file")
    return root


def test_discover_finds_every_evaluable_case(corpus):
    cases, skipped = TE.discover(corpus)
    names = [c.rel_name for c in cases]
    assert names == [
        "Public-Tests/B01/crc16_lib",
        "Public-Tests/B01/sum",
        "Public-Tests/B02/blake_lib",
        "Public-Tests/B02/linked",
        "Public-Tests/B02/sphincs_lib",
    ]
    assert skipped == ["Public-Tests/B03/empty"]
    by = {c.rel_name.split("/")[-1]: c for c in cases}

    ex = by["sum"]
    assert (ex.is_library, ex.naming, ex.crate_name) == (False, "n/a", "driver")
    assert ex.glob_sources == [
        str(corpus / "Public-Tests/B01/sum/test_case/src/main.c")
    ]
    assert (
        str(corpus / "Public-Tests/B01/sum/test_case/include") in ex.glob_include_dirs
    )
    assert ex.cmake_source_dir == ex.root / "test_case"
    assert ex.crate_dir == ex.root / "translated_rust"
    assert ex.cache_vars == {}

    crc = by["crc16_lib"]
    assert (crc.library, crc.symbol, crc.naming) == ("crc", "crc16_ccitt", "explicit")
    assert crc.crate_name == "crc"
    blake = by["blake_lib"]
    assert (blake.library, blake.symbol, blake.naming) == (
        "blake_lib",
        "blake",
        "derived",
    )
    # a symlinked test_case is followed, not reported sourceless
    assert by["linked"].glob_sources

    sph = by["sphincs_lib"]
    assert sph.cmake_source_dir == sph.root
    assert sph.cache_vars == {"SECPAR": "128", "T": "b", "HASH_BACKEND": "sha2"}


def test_lib_naming_without_a_runner_is_derived(tmp_path):
    assert TE.parse_lib_naming(tmp_path / "x_lib") == ("x_lib", "x", "derived")
    assert TE.parse_lib_naming(tmp_path / "plain") == ("plain", "plain", "derived")


def test_unreadable_presets_give_no_cache_vars(tmp_path):
    write(tmp_path / "CMakePresets.json", "{not json")
    assert TE.preset_cache_vars(tmp_path) == {}
    write(tmp_path / "CMakePresets.json", json.dumps({"configurePresets": []}))
    assert TE.preset_cache_vars(tmp_path) == {}


def test_a_tree_that_is_not_a_corpus_is_refused(tmp_path):
    with pytest.raises(SystemExit) as e:
        TE.discover(tmp_path)
    assert "is " + str(tmp_path) + " a TRACTOR corpus" in str(e.value)


def test_missing_test_case_dir_has_no_sources(tmp_path):
    assert TE._find_c_sources(tmp_path / "absent") == []


# ------------------------------------------------ cmake file API and compdb


def file_api(build: Path, targets: list) -> Path:
    """A cmake file-API reply: index -> codemodel -> one json per target."""
    reply = build / TE.CMAKE_DIR / "api" / "v1" / "reply"
    entries = []
    for t in targets:
        name = "target-%s.json" % t["name"]
        write(reply / name, json.dumps(t))
        entries.append({"id": t["id"], "jsonFile": name})
    write(
        reply / "codemodel-v2.json",
        json.dumps(
            {
                "paths": {"source": str(build / "src")},
                "configurations": [{"targets": entries}],
            }
        ),
    )
    write(reply / "index-1.json", json.dumps({"objects": []}))
    write(
        reply / "index-2.json",
        json.dumps(
            {"objects": [{"kind": "codemodel", "jsonFile": "codemodel-v2.json"}]}
        ),
    )
    return reply


def test_target_closure_follows_link_dependencies(tmp_path):
    src = tmp_path / "src"
    file_api(
        tmp_path,
        [
            {
                "id": "blake::1",
                "name": "blake",
                "sources": [{"path": "hash/blake.c"}, {"path": "hash/blake.h"}],
                "dependencies": [{"id": "utils::1"}, {"id": "gone::1"}],
            },
            {
                "id": "utils::1",
                "name": "utils",
                "sources": [{"path": str(src / "utils.c")}],
                "dependencies": [{"id": "blake::1"}],
            },
            {"id": "docs::1", "name": "docs", "sources": [{"path": "README.md"}]},
        ],
    )
    got, err = TE.target_closure(tmp_path, "blake")
    assert err == ""
    assert got == {str(src / "hash/blake.c"), str(src / "utils.c")}
    assert TE.target_closure(tmp_path, "docs") == (
        None,
        "cmake target 'docs' has no C sources",
    )
    none, err = TE.target_closure(tmp_path, "nope")
    assert none is None
    assert err == "cmake target 'nope' not found (have: blake, docs, utils)"


def test_target_closure_reports_a_missing_reply(tmp_path):
    assert TE.target_closure(tmp_path, "x") == (
        None,
        "cmake file API produced no index",
    )
    reply = tmp_path / TE.CMAKE_DIR / "api" / "v1" / "reply"
    write(reply / "index-1.json", json.dumps({"objects": [{"kind": "cache"}]}))
    assert TE.target_closure(tmp_path, "x") == (
        None,
        "cmake file API produced no codemodel",
    )


def test_filtered_compdb_keeps_one_entry_per_source(tmp_path):
    a = write(tmp_path / "a.c")
    u = write(tmp_path / "utils.c")
    db = [
        {"file": str(u), "output": "CMakeFiles/core.dir/utils.c.o", "command": "cc 1"},
        {"file": str(a), "command": "cc -o CMakeFiles/blake.dir/a.c.o a.c"},
        {"file": str(u), "output": "CMakeFiles/blake.dir/utils.c.o", "command": "cc 2"},
        {"file": str(u), "output": "CMakeFiles/other.dir/utils.c.o", "command": "cc 3"},
        {"file": str(tmp_path / "unrelated.c"), "command": "cc 4"},
    ]
    write(tmp_path / "compile_commands.json", json.dumps(db))
    out, err = TE.filtered_compdb(
        tmp_path, {str(a), str(u)}, "blake", tmp_path / "out" / "cdb.json"
    )
    assert err == ""
    entries = json.loads(out.read_text())
    assert sorted(e["command"] for e in entries) == [
        "cc -o CMakeFiles/blake.dir/a.c.o a.c",
        "cc 2",
    ]
    # without a matching target the first entry wins
    out, _ = TE.filtered_compdb(tmp_path, {str(u)}, "zzz", tmp_path / "o2.json")
    assert [e["command"] for e in json.loads(out.read_text())] == ["cc 1"]
    none, err = TE.filtered_compdb(
        tmp_path, {str(tmp_path / "b.c")}, "blake", tmp_path / "o3.json"
    )
    assert (none, err) == (None, "no compile command for b.c")


# ------------------------------------------------------- diagnostics text


def test_tail_keeps_the_last_nonblank_lines():
    assert TE.tail("a\n\nb\n  \nc\n", 2) == "b\nc"
    assert TE.tail(None) == ""


def test_emit_diagnostics_drops_progress_and_prefers_errors():
    stderr = (
        "[1/3] Processing file a.c\n"
        "a.c:3:1: error: unsupported goto\n"
        "[2/3] Processing file b.c\n"
        "b.c:1:9: fatal error: 'x.h' file not found\n"
        "error: failed to parse one or more C inputs\n"
    )
    assert TE.emit_diagnostics(stderr, 2) == (
        "a.c:3:1: error: unsupported goto\nb.c:1:9: fatal error: 'x.h' file not found"
    )
    assert TE.emit_diagnostics("[1/1] Processing file a.c\nwarn 1\nwarn 2\n") == (
        "warn 1\nwarn 2"
    )


@pytest.mark.parametrize(
    "stderr, bucket",
    [
        (
            "error: failed to parse one or more C inputs\n"
            "a.c:1:1: error: unsupported construct: goto\n",
            "emit: unsupported construct: goto",
        ),
        (
            "a.c:1:10: fatal error: 'gmp.h' file not found\n",
            "emit: missing header (gmp.h)",
        ),
        ("fatal error: file not found\n", "emit: missing header"),
        ("warning: nothing fatal\n", "emit: rejected"),
        ("error: " + "x" * 300, "emit: " + "x" * 160),
    ],
)
def test_emit_failures_are_bucketed(stderr, bucket):
    assert TE.classify_emit_failure(stderr) == bucket


# ------------------------------------------------- the corpus's JUnit verdict

JUNIT = """<?xml version="1.0"?>
<testsuites>
  <testsuite name="Public-Tests/B01/pass">
    <testcase name="configure"/>
    <testcase name="build"/>
    <testcase name="v1"/>
    <testcase name="v2"><skipped message="has_ub"/></testcase>
  </testsuite>
  <testsuite name="Public-Tests/B01/buildfail">
    <testcase name="build"><error message="Command exited 101"/></testcase>
  </testsuite>
  <testsuite name="Public-Tests/B01/libharness">
    <testcase name="build_lib_harness"><error/></testcase>
  </testsuite>
  <testsuite name="Public-Tests/B01/timeout">
    <testcase name="build"/>
    <testcase name="execution"><error message="test timed out after 120s"/></testcase>
  </testsuite>
  <testsuite name="Public-Tests/B01/vecerr">
    <testcase name="v1"><error message="libloading: cannot open shared object"/></testcase>
  </testsuite>
  <testsuite name="Public-Tests/B01/wrong">
    <testcase name="v1"/>
    <testcase name="v2"><failure message="stdout differs&#10;-1&#10;+2"/></testcase>
  </testsuite>
  <testsuite name="Public-Tests/B01/vacuous">
    <testcase name="v1"><skipped message="has_ub"/></testcase>
  </testsuite>
  <testsuite name="Public-Tests/B01/novectors">
    <testcase name="build"/>
  </testsuite>
  <testsuite name="Public-Tests/B01/exec"><testcase name="execution"><error/></testcase></testsuite>
</testsuites>
"""


def test_parse_junit_reads_phases_and_vectors(tmp_path):
    got = TE.parse_junit(write(tmp_path / "junit.xml", JUNIT))
    assert got["Public-Tests/B01/pass"] == {
        "build": None,
        "execution": None,
        "vectors": [("v1", "passed", ""), ("v2", "skipped", "has_ub")],
    }
    assert got["Public-Tests/B01/buildfail"]["build"] == "Command exited 101"
    assert got["Public-Tests/B01/libharness"]["build"] == "build failed"
    assert got["Public-Tests/B01/timeout"]["execution"] == "test timed out after 120s"
    assert got["Public-Tests/B01/vecerr"]["execution"] == (
        "libloading: cannot open shared object"
    )
    assert got["Public-Tests/B01/exec"]["execution"] == "execution failed"
    assert got["Public-Tests/B01/wrong"]["vectors"][1] == (
        "v2",
        "failed",
        "stdout differs\n-1\n+2",
    )
    assert TE.parse_junit(tmp_path / "absent.xml") == {}


def make_case(tmp_path, name="c", lib=False):
    root = tmp_path / name
    return TE.Case(
        rel_name="Public-Tests/B/" + name,
        root=root,
        is_library=lib,
        glob_sources=[],
        glob_include_dirs=[],
        library="crc" if lib else None,
        symbol="crc16" if lib else None,
        naming="explicit" if lib else "n/a",
        cmake_source_dir=root,
        cache_vars={},
    )


def classified(tmp_path, junit, name, lib=False, **fields):
    res = TE.Result(case=make_case(tmp_path, name, lib), outcome="", **fields)
    TE.classify(res, junit.get("Public-Tests/B01/" + name))
    return res


def test_classify_folds_every_verdict(tmp_path):
    j = TE.parse_junit(write(tmp_path / "junit.xml", JUNIT))
    r = classified(tmp_path, j, "pass", detail_prefix="[glob] ")
    assert (r.outcome, r.detail, r.vectors_passed, r.vectors_skipped) == (
        TE.PASS,
        "[glob] ",
        1,
        1,
    )
    r = classified(tmp_path, j, "buildfail")
    assert (r.outcome, r.detail) == (TE.BUILD_FAIL, "cargo: Command exited 101")
    r = classified(tmp_path, j, "timeout")
    assert (r.outcome, r.detail) == (
        TE.HARNESS_ERROR,
        "timeout: test timed out after 120s",
    )
    r = classified(tmp_path, j, "vecerr")
    assert r.detail.startswith("dlopen failure: ")
    r = classified(tmp_path, j, "novectors")
    assert (r.outcome, r.detail) == (TE.HARNESS_ERROR, "no test vectors were run")
    r = classified(tmp_path, j, "vacuous")
    assert r.outcome == TE.VACUOUS_PASS
    assert r.detail == (
        "all 1 vector(s) are has_ub and were skipped; nothing was executed"
    )
    r = classified(tmp_path, j, "missing")
    assert r.outcome == TE.NOT_DISCOVERED


def test_a_failed_vector_is_a_miscompile_only_when_the_export_exists(tmp_path):
    j = TE.parse_junit(write(tmp_path / "junit.xml", JUNIT))
    r = classified(tmp_path, j, "wrong", artifact="/x/driver")
    assert (r.outcome, r.detail) == (TE.VECTOR_FAIL, "1 vector(s) mismatched")
    assert r.vector_failures == [("v2", "stdout differs\n-1\n+2")]
    r = classified(
        tmp_path, j, "wrong", lib=True, artifact="/x/libcrc.so", symbol_present=False
    )
    assert r.outcome == TE.SYMBOL_MISSING
    assert r.detail == "the emitted libcrc.so defines no symbol 'crc16'"
    r = classified(tmp_path, j, "wrong")
    assert (r.outcome, r.detail) == (
        TE.SYMBOL_MISSING,
        "the expected build artifact does not exist",
    )


def test_an_emit_failure_keeps_its_own_verdict(tmp_path):
    res = TE.Result(case=make_case(tmp_path), detail="emit: x", detail_prefix="p: ")
    TE.classify(res, {"build": "ignored", "execution": None, "vectors": []})
    assert (res.outcome, res.detail) == (TE.EMIT_FAIL, "p: emit: x")


@pytest.mark.parametrize(
    "msg, prefix",
    [
        ("Test timed out", "timeout"),
        ("cannot open shared object file", "dlopen failure"),
        ("undefined symbol: crc16", "dlsym failure"),
        ("No such file or directory", "subject binary missing"),
        ("spawn failed", "runner error"),
    ],
)
def test_execution_errors_are_named(msg, prefix):
    assert TE._execution_error_detail(msg) == prefix + ": " + msg


# ---------------------------------------------------------------- artifacts


def test_check_artifacts_reads_the_real_exports(tmp_path):
    case = make_case(tmp_path, "lib", lib=True)
    rel = case.crate_dir / "target" / "release"
    rel.mkdir(parents=True)
    src = write(tmp_path / "crc.c", "int crc16(int x) { return x + 1; }\n")
    subprocess.run(
        ["clang", "-shared", "-fPIC", "-o", str(rel / "libcrc.so"), str(src)],
        check=True,
    )
    res = TE.Result(case=case)
    TE.check_artifacts(res)
    assert res.artifact == str(rel / "libcrc.so")
    assert res.symbol_present is True
    case.symbol = "crc32"
    res = TE.Result(case=case)
    TE.check_artifacts(res)
    assert res.symbol_present is False

    exe_case = make_case(tmp_path, "exe")
    res = TE.Result(case=exe_case)
    TE.check_artifacts(res)
    assert res.artifact == ""
    write(exe_case.crate_dir / "target" / "release" / "driver")
    TE.check_artifacts(res)
    assert res.artifact.endswith("target/release/driver")


# ---------------------------------------------------------------- reporting


def results_for_report(tmp_path):
    def r(name, outcome, lib=False, **kw):
        return TE.Result(case=make_case(tmp_path, name, lib), outcome=outcome, **kw)

    return [
        r("p1", TE.PASS, vectors_passed=3),
        r("p2", TE.PASS, lib=True, vectors_passed=1, source_mode="glob"),
        r("v", TE.VACUOUS_PASS, vectors_skipped=2, detail="all skipped"),
        r(
            "w",
            TE.VECTOR_FAIL,
            vectors_passed=1,
            vectors_failed=1,
            vector_failures=[("v9", "-a\n+b")],
            detail="1 vector(s) mismatched",
        ),
        r("e1", TE.EMIT_FAIL, detail="emit: goto\nmore"),
        r("e2", TE.EMIT_FAIL, lib=True, detail="emit: goto"),
    ]


def test_write_reports_records_every_case(tmp_path):
    results = results_for_report(tmp_path)
    results[4].detail = "tab\there\nnewline"
    TE.write_reports(tmp_path, results, ["Public-Tests/B/skip"], 4)
    payload = json.loads((tmp_path / "results.json").read_text())
    assert payload["denominator"] == 6
    assert payload["non_evaluable_cases"] == ["Public-Tests/B/skip"]
    assert payload["discovered_by_corpus_runner"] == 4
    assert payload["cases"][3]["vector_failures"] == [
        {"vector": "v9", "message": "-a\n+b"}
    ]
    assert payload["cases"][1]["kind"] == "lib"
    rows = (tmp_path / "results.tsv").read_text().splitlines()
    assert rows[0].split("\t")[:3] == ["case", "kind", "outcome"]
    assert rows[5] == "Public-Tests/B/e1\texec\tEMIT_FAIL\t0\t0\t0\ttab here newline"


def test_summarize_reports_the_criterion_and_the_miscompiles(tmp_path, capsys):
    TE.summarize(results_for_report(tmp_path), ["s1", "s2"], tmp_path)
    out = capsys.readouterr().out
    assert "denominator: 6 evaluable cases (2 case dirs excluded" in out
    assert "CASES PASSING ALL VECTORS: 2/6 (33.3%)" in out
    assert "  exec: 1/4" in out
    assert "  _lib: 1/2" in out
    assert "(excludes 1 case(s) the corpus does not fail" in out
    assert "VECTORS: passed=5 failed=1 skipped(has_ub)=2" in out
    assert "NOTE: 1 case(s) fell back to globbed sources" in out
    assert "  EMIT_FAIL           2   (exec 1, lib 1)" in out
    assert "     2  EMIT_FAIL      emit: goto" in out
    assert "!! 1 CASE(S) BUILT, RAN, AND PRODUCED WRONG OUTPUT" in out
    assert "    vector v9:\n      -a\n      +b" in out


def test_summarize_without_miscompiles_prints_no_banner(tmp_path, capsys):
    results = [r for r in results_for_report(tmp_path) if r.outcome != TE.VECTOR_FAIL]
    TE.summarize(results, [], tmp_path)
    assert "WRONG OUTPUT" not in capsys.readouterr().out


def test_junit_fixture_is_well_formed():
    # the fixture above is parsed by the real parser; keep it valid XML so a
    # typo there cannot turn into an empty dict and pass vacuously
    assert len(ET.fromstring(JUNIT.split("?>", 1)[1]).findall("testsuite")) == 9
