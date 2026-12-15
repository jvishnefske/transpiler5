# Pins the FR-286 decision: THE ROUTINE FRONTIER RUN IS NORMALIZED.
#
# docs/pmf/renormalize-2026-12-12/ measured that `--normalize` moves woff2 +
# brunsli from 19 to 31 EMIT functions and zlib + bzip2 from 1 to 19, and the
# weekly instrument had never passed it (FR-285 finding (a)).  A decision that
# lives only in prose is the one that gets lost, so the default is enforced in
# scripts/bx-frontier.py and these tests pin its four properties:
#   * with no flag, emitrust-bx receives --normalize;
#   * --plain is the only way to the baseline, and it is recorded (the JSON's
#     meta.bx_args, the file name) so a plain run is never mistaken for a
#     normalized one in a table;
#   * a contradictory request (--plain together with --bx-arg=--normalize) is
#     refused, not resolved silently in either direction;
#   * the documented standard command (docs/pmf/frontier/README.md) does not
#     contradict the default.
import importlib.util
import json
import os

import pytest

import ruledoc

spec = importlib.util.spec_from_file_location(
    "bx_frontier", os.path.join(ruledoc.REPO, "scripts", "bx-frontier.py")
)
F = importlib.util.module_from_spec(spec)
spec.loader.exec_module(F)


def test_default_run_is_normalized():
    assert F.resolve_bx_args([], plain=False) == ["--normalize"]


def test_explicit_normalize_is_not_duplicated():
    assert F.resolve_bx_args(["--normalize"], plain=False) == ["--normalize"]


def test_plain_is_the_baseline_and_adds_nothing():
    assert F.resolve_bx_args([], plain=True) == []


def test_other_arguments_survive_and_normalize_comes_first():
    assert F.resolve_bx_args(["--clang=x"], plain=False) == ["--normalize", "--clang=x"]
    assert F.resolve_bx_args(["--clang=x"], plain=True) == ["--clang=x"]


def test_plain_with_explicit_normalize_is_refused():
    with pytest.raises(SystemExit) as e:
        F.resolve_bx_args(["--normalize"], plain=True)
    assert "contradicts" in str(e.value)


@pytest.fixture
def stubbed_main(monkeypatch, tmp_path):
    """main() with the corpus work stubbed out: only the argument plumbing,
    the recorded metadata and the output name are under test."""
    seen = {}

    def run_variant(man, args, src, label):
        seen["env"] = os.environ.get("BX_EXTRA_ARGS")
        return {"label": label}

    monkeypatch.setattr(F, "check_pins", lambda man, src: None)
    monkeypatch.setattr(F, "run_variant", run_variant)
    monkeypatch.setattr(F, "render_md", lambda data, top: "report\n")
    monkeypatch.setenv("BX_EXTRA_ARGS", "")

    def run(*extra):
        out = tmp_path / ("out%d" % len(list(tmp_path.iterdir())))
        rc = F.main(
            [
                "--src",
                str(tmp_path),
                "--bx",
                "bx.py",
                "--bx-rev",
                "abc1234",
                "--clang",
                "python3",
                "--date",
                "2026-12-12",
                "--out",
                str(out),
            ]
            + list(extra)
        )
        assert rc == 0
        (name,) = [n for n in os.listdir(out) if n.endswith(".json")]
        with open(out / name) as f:
            return name, json.load(f), seen["env"]

    return run


def test_main_passes_normalize_by_default_and_records_it(stubbed_main, capsys):
    name, data, env = stubbed_main()
    capsys.readouterr()
    assert env == "--normalize"
    assert data["meta"]["bx_args"] == ["--normalize"]
    assert name == "frontier-2026-12-12-abc1234-normalize.json"


def test_main_plain_flag_is_the_recorded_baseline(stubbed_main, capsys):
    name, data, env = stubbed_main("--plain")
    capsys.readouterr()
    assert env == ""
    assert data["meta"]["bx_args"] == []
    assert name == "frontier-2026-12-12-abc1234-plain.json"


def test_documented_standard_command_matches_the_default():
    with open(
        os.path.join(ruledoc.REPO, "docs", "pmf", "frontier", "README.md"),
        encoding="utf-8",
    ) as f:
        text = f.read()
    block = text[text.index("## Reproduce") :]
    cmd = block[block.index("```sh") : block.index("```\n", block.index("```sh") + 5)]
    # the copy-pasteable command takes the default: no flag to forget ...
    assert "--bx-arg=--normalize" not in cmd
    assert "--plain" not in cmd
    # ... and the paragraph beside it states the default and the baseline flag
    assert "The routine run is normalized (FR-286)" in block
    assert "`--plain`" in block


# --bx-rev and --date become part of the output file names, so main() takes
# only the spellings those names are documented with (a git sha, an ISO
# date) and writes only inside --out.
@pytest.mark.parametrize("rev", ["../../etc/x", "abc", "ABC1234", "abc1234/..", ""])
def test_bx_rev_that_is_not_a_sha_is_refused(rev):
    with pytest.raises(SystemExit) as e:
        F.checked_rev(rev)
    assert "not a git sha" in str(e.value)


def test_bx_rev_short_and_full_sha_pass():
    assert F.checked_rev("abc1234") == "abc1234"
    assert F.checked_rev("0" * 40) == "0" * 40


@pytest.mark.parametrize("date", ["../x", "2026-13-01", "yesterday", ""])
def test_date_that_is_not_iso_is_refused(date):
    with pytest.raises(SystemExit) as e:
        F.checked_date(date)
    assert "not an ISO date" in str(e.value)


def test_date_is_recorded_in_canonical_form():
    assert F.checked_date("2026-12-12") == "2026-12-12"


def test_main_refuses_a_bad_rev_before_writing(tmp_path):
    out = tmp_path / "out"
    with pytest.raises(SystemExit) as e:
        F.main(
            [
                "--src",
                str(tmp_path),
                "--bx",
                "bx.py",
                "--bx-rev",
                "../escape",
                "--out",
                str(out),
            ]
        )
    assert "not a git sha" in str(e.value)
    assert not out.exists()
