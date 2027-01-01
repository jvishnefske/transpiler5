# Pins scripts/tractor-census.py's readings of one `--recover --incremental`
# run: the blocker SET taken from emitrust-progress.json (the full
# diagnostic preferred over the coarse tag, ported items ignored), the two
# no-information classes kept apart (dropped-main, retried as a lib crate,
# and no-progress-json), and the EXPORT VERDICT for a `_lib` case. The
# verdict is where a wrong reading costs the most: "exports" must be decided
# by the exact symbol dlsym looks up, while the case-and-underscore fold may
# only ATTRIBUTE a refusal or a presence, and an ambiguous fold is reported,
# never guessed. emitrust-cc is replaced by a small fake that writes what a
# real run writes, so these run without a corpus.
import json
import os
import stat
import sys
import textwrap
from pathlib import Path

import pytest

import scriptmod

TC = scriptmod.load("tractor-census.py")
TE = TC.TE


def write(path: Path, text: str = "") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")
    return path


def make_case(tmp_path, name="crc16_lib", lib=True, symbol="crc16"):
    root = tmp_path / "corpus" / name
    src = write(root / "test_case" / "crc.c", "int crc16(int x) { return x; }\n")
    return TE.Case(
        rel_name="Public-Tests/B/" + name,
        root=root,
        is_library=lib,
        glob_sources=[str(src)],
        glob_include_dirs=[str(src.parent)],
        library="crc" if lib else None,
        symbol=symbol if lib else None,
        naming="explicit" if lib else "n/a",
        cmake_source_dir=root / "test_case",
        cache_vars={},
    )


# ------------------------------------------------------ the progress report


def test_progress_blockers_prefer_the_full_diagnostic():
    data = {
        "items": [
            {"status": "ported", "blocker": "never counted"},
            {"status": "stubbed", "blocker": "other", "diagnostic": "goto 'x'"},
            {"status": "dropped", "blocker": "libc:sqrtf"},
            {"status": "stubbed", "reason": "  reason text  "},
            {"status": "stubbed", "detail": "d" * 200},
            {"status": "stubbed"},
            "not a dict",
        ]
    }
    blockers, dropped = TC._parse_progress_blockers(data)
    assert blockers == {"goto 'x'", "libc:sqrtf", "reason text", "d" * 110}
    assert dropped == 5
    # an explicit totals block wins over counting the items
    data["totals"] = {"stubbed": "2", "dropped": 5}
    assert TC._parse_progress_blockers(data)[1] == 7
    assert TC._parse_progress_blockers({"entries": [{"blocker": "b"}]}) == ({"b"}, 0)
    assert TC._parse_progress_blockers({}) == (set(), 0)


@pytest.mark.parametrize(
    "raw, cls",
    [
        ("use of object 'buffer' after free", "use of object 'X' after free"),
        ("array of 128 elements", "array of N elements"),
        ("  plain  ", "plain"),
    ],
)
def test_normalize_folds_names_and_numbers(raw, cls):
    assert TC.normalize(raw) == cls


# ------------------------------------------------------ the export verdict


def crate_with(tmp_path, rust: str, items=None) -> Path:
    crate = tmp_path / "crate"
    write(crate / "src" / "lib.rs", textwrap.dedent(rust))
    if items is not None:
        write(crate / "emitrust-progress.json", json.dumps({"items": items}))
    return crate


REFUSAL = (
    "warning: no C-ABI export for '{}': {}; it stays a plain 'pub fn' and is "
    "not reachable by dlsym\n"
)


def test_a_no_mangle_function_of_the_exact_name_exports(tmp_path):
    crate = crate_with(
        tmp_path,
        """
        #[no_mangle]
        #[inline(never)]
        pub unsafe extern "C" fn crc16(x: i32) -> i32 { x }
        """,
    )
    case = make_case(tmp_path)
    v = TC.export_verdict(case, crate, "")
    assert (v["verdict"], v["via"]) == ("exports", "no_mangle")
    assert v["body_derived_risk"] is False
    assert v["exported_symbols"] == 1
    assert (crate / "export-warnings.txt").read_text() == ""


def test_a_wrapper_over_a_stub_is_flagged_as_body_derived(tmp_path):
    crate = crate_with(
        tmp_path,
        """
        #[export_name = "crc16"]
        pub extern "C" fn __emitrust_cabi_crc16(p: *const u8) -> i32 { 0 }
        """,
        items=[{"symbol": "CRC_16", "status": "stubbed"}],
    )
    v = TC.export_verdict(make_case(tmp_path), crate, "")
    assert (v["verdict"], v["via"], v["item_status"]) == (
        "exports",
        "wrapper",
        "stubbed",
    )
    assert v["body_derived_risk"] is True


def test_a_refusal_of_the_exact_symbol_is_the_export_wall(tmp_path):
    crate = crate_with(tmp_path, "pub fn crc16(p: &[u8]) -> i32 { 0 }\n")
    stderr = REFUSAL.format("crc16", "a slice parameter without a bound")
    stderr += REFUSAL.format("crc16", "a later duplicate is ignored")
    v = TC.export_verdict(make_case(tmp_path), crate, stderr)
    assert (v["verdict"], v["blocker"]) == (
        "refused",
        "a slice parameter without a bound",
    )
    assert (crate / "export-warnings.txt").read_text() == (
        "crc16\ta slice parameter without a bound\n"
    )


def test_a_refusal_of_the_renamed_item_is_attributed_through_the_fold(tmp_path):
    crate = crate_with(tmp_path, "pub fn spx_prf_addr() {}\n")
    stderr = REFUSAL.format("spx_prf_addr", "an out-parameter")
    case = make_case(tmp_path, symbol="SPX_prf_addr")
    v = TC.export_verdict(case, crate, stderr)
    assert v["verdict"] == "refused"
    assert v["matched_as"] == "renamed to 'spx_prf_addr'"
    assert v["blocker"] == "an out-parameter"


def test_an_ambiguous_fold_is_reported_not_guessed(tmp_path):
    crate = crate_with(tmp_path, "pub fn spx_prf() {}\npub fn spxprf() {}\n")
    stderr = REFUSAL.format("spx_prf", "a") + REFUSAL.format("spxprf", "b")
    v = TC.export_verdict(make_case(tmp_path, symbol="SPX_PRF"), crate, stderr)
    assert (v["verdict"], v["matched_as"]) == ("ambiguous", "ambiguous")


def test_an_emitted_item_with_no_export_and_no_refusal_is_unexported(tmp_path):
    crate = crate_with(tmp_path, "fn helper() {}\npub fn Crc_16() {}\n")
    v = TC.export_verdict(make_case(tmp_path), crate, "")
    assert (v["verdict"], v["matched_as"]) == ("unexported", "renamed to 'Crc_16'")
    crate = crate_with(tmp_path, "pub fn crc16() {}\n")
    # exact presence without an export attribute
    v = TC.export_verdict(make_case(tmp_path), crate, "")
    assert (v["verdict"], v["matched_as"]) == ("unexported", "exact")


def test_a_symbol_missing_from_the_module_is_absent(tmp_path):
    crate = crate_with(tmp_path, "pub fn other() {}\n")
    v = TC.export_verdict(make_case(tmp_path), crate, "")
    assert (v["verdict"], v["why"]) == (
        "absent",
        "the symbol is not in the emitted module",
    )
    v = TC.export_verdict(make_case(tmp_path), tmp_path / "no-crate", "")
    assert (v["verdict"], v["why"]) == (
        "absent",
        "no crate was written by the recover run",
    )


def test_an_exec_case_has_no_export_verdict(tmp_path):
    assert (
        TC.export_verdict(make_case(tmp_path, "sum", lib=False), tmp_path, "") is None
    )


def test_symbol_status_reads_the_progress_json(tmp_path):
    crate = tmp_path / "c"
    assert TC._read_symbol_status(crate, "x") == ""
    write(crate / "emitrust-progress.json", "{broken")
    assert TC._read_symbol_status(crate, "x") == ""
    write(
        crate / "emitrust-progress.json",
        json.dumps({"items": ["x", {"symbol": "Foo_Bar", "status": "ported"}]}),
    )
    assert TC._read_symbol_status(crate, "foobar") == "ported"
    assert TC._read_symbol_status(crate, "baz") == ""


# ---------------------------------------------- one recover run, end to end

FAKE_CC = r'''#!PYTHON
"""A stand-in for emitrust-cc --recover --incremental, steered by $FAKE_MODE."""
import json, os, sys, time
argv = sys.argv[1:]
with open(os.environ["FAKE_LOG"], "a") as log:
    log.write(json.dumps(argv) + "\n")
crate = argv[argv.index("-o") + 1]
mode = os.environ["FAKE_MODE"]
lib = "--crate-type=lib" in argv
def progress(doc):
    os.makedirs(crate, exist_ok=True)
    with open(os.path.join(crate, "emitrust-progress.json"), "w") as f:
        f.write(doc if isinstance(doc, str) else json.dumps(doc))
if mode == "progress" or (mode == "dropped-main" and lib):
    progress({"items": [{"status": "stubbed", "diagnostic": "goto in 'f'"}],
              "totals": {"stubbed": 1}})
    os.makedirs(os.path.join(crate, "src"), exist_ok=True)
    with open(os.path.join(crate, "src", "lib.rs"), "w") as f:
        f.write('#[no_mangle]\npub extern "C" fn crc16() {}\n')
elif mode == "dropped-main":
    sys.stderr.write("error: the input does not define a 'main' function\n")
    sys.exit(1)
elif mode == "parse-fail":
    sys.stderr.write("a.c:1: unsupported: computed goto\n"
                     "b.c:2: unsupported: computed goto\n"
                     "c.c:3: unsupported: inline asm\n")
    sys.exit(1)
elif mode == "unreadable":
    progress("{not json")
elif mode == "slow":
    time.sleep(30)
'''


@pytest.fixture
def fake_cc(tmp_path, monkeypatch):
    cc = tmp_path / "bin" / "emitrust-cc"
    write(cc, FAKE_CC.replace("PYTHON", sys.executable))
    cc.chmod(cc.stat().st_mode | stat.S_IXUSR)
    log = tmp_path / "cc.log"
    monkeypatch.setenv("FAKE_LOG", str(log))

    def runs():
        return [json.loads(line) for line in log.read_text().splitlines()]

    return cc, runs


def recover(tmp_path, monkeypatch, fake_cc, mode, lib=True):
    cc, runs = fake_cc
    monkeypatch.setenv("FAKE_MODE", mode)
    case = make_case(tmp_path, "crc16_lib" if lib else "sum", lib=lib)
    got = TC.recover_blockers(case, cc, tmp_path / "out", "-DX=1")
    return got, runs()


def test_a_recover_run_yields_its_blocker_set_and_verdict(
    tmp_path, monkeypatch, fake_cc
):
    (blockers, note, dropped, export), runs = recover(
        tmp_path, monkeypatch, fake_cc, "progress"
    )
    assert (blockers, note, dropped) == ({"goto in 'f'"}, "", 1)
    assert export["verdict"] == "exports"
    (argv,) = runs
    assert argv[:6] == [
        "--emit=crate",
        "--crate-name=crc",
        "--crate-type=lib",
        "--c-abi-exports",
        "--recover",
        "--incremental",
    ]
    # no CMake project: the globbed sources and their include dirs are used
    case = make_case(tmp_path)
    assert argv[-1] == case.glob_sources[0]
    assert argv[argv.index("-I") + 1] == case.glob_include_dirs[0]


def test_a_dropped_main_is_retried_as_a_lib_crate(tmp_path, monkeypatch, fake_cc):
    (blockers, note, dropped, export), runs = recover(
        tmp_path, monkeypatch, fake_cc, "dropped-main", lib=False
    )
    assert (blockers, note, dropped, export) == (
        {"goto in 'f'"},
        "dropped-main",
        1,
        None,
    )
    first, retry = runs
    assert "--crate-type=bin" in first
    assert "--crate-type=lib" in retry
    assert "--c-abi-exports" not in retry


def test_a_case_clang_cannot_parse_reports_its_unsupported_lines(
    tmp_path, monkeypatch, fake_cc
):
    (blockers, note, dropped, export), _ = recover(
        tmp_path, monkeypatch, fake_cc, "parse-fail"
    )
    assert blockers == {"computed goto", "inline asm"}
    assert (note, dropped) == ("no-progress-json", 0)
    assert export["verdict"] == "absent"


def test_an_unreadable_progress_report_is_named(tmp_path, monkeypatch, fake_cc):
    (blockers, note, dropped, _), _ = recover(
        tmp_path, monkeypatch, fake_cc, "unreadable"
    )
    assert (blockers, note, dropped) == (set(), "progress unreadable", 0)


def test_a_recover_run_that_times_out_is_recorded(tmp_path, monkeypatch, fake_cc):
    monkeypatch.setattr(TC, "RECOVER_TIMEOUT", 1)
    (blockers, note, dropped, export), _ = recover(
        tmp_path, monkeypatch, fake_cc, "slow"
    )
    assert (blockers, note, dropped) == (set(), "recover timed out", 0)
    assert export == {"verdict": "unknown", "blocker": "", "why": "recover timed out"}
    (_, note, _, export), _ = recover(tmp_path, monkeypatch, fake_cc, "slow", lib=False)
    assert (note, export) == ("recover timed out", None)


def test_a_cmake_project_passes_its_own_compile_database(
    tmp_path, monkeypatch, fake_cc
):
    case = make_case(tmp_path, "crc16_lib")
    write(
        case.root / "test_case" / "CMakeLists.txt",
        "cmake_minimum_required(VERSION 3.20)\nproject(crc C)\n"
        "add_library(crc SHARED crc.c)\n",
    )
    cc, runs = fake_cc
    monkeypatch.setenv("FAKE_MODE", "progress")
    TC.recover_blockers(case, cc, tmp_path / "out", "")
    (argv,) = runs()
    compdb = [a for a in argv if a.startswith("--compdb=")]
    assert compdb, argv
    entries = json.loads(Path(compdb[0].split("=", 1)[1]).read_text())
    assert [os.path.basename(e["file"]) for e in entries] == ["crc.c"]
    assert case.glob_sources[0] not in argv


# ------------------------------------------------------ the scorer's results


def test_scored_results_are_required(tmp_path, capsys):
    assert TC._load_scored_results(None) is None
    assert TC._load_scored_results(str(tmp_path / "absent.json")) is None
    assert "pass --results" in capsys.readouterr().err


def test_scored_results_are_joined_by_case(tmp_path):
    rows = [
        {"case": "a", "outcome": TE.PASS, "kind": "exec"},
        {"case": "b", "outcome": TE.EMIT_FAIL, "detail": "emit: x", "kind": "lib"},
    ]
    for doc in ({"cases": rows}, rows, {"cases": {"a": rows[0], "b": rows[1]}}):
        p = write(tmp_path / "r.json", json.dumps(doc))
        scored, passing, kinds = TC._load_scored_results(str(p))
        assert scored == {"a": (TE.PASS, ""), "b": (TE.EMIT_FAIL, "emit: x")}
        assert passing == {"a"}
        assert kinds == {"a": "exec", "b": "lib"}
