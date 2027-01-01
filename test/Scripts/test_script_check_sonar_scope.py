# Pins scripts/check-sonar-scope.py: every file under test/ is indexed by
# SonarCloud exactly once, and its C and C++ files as main code, because the
# CFamily analyzer disregards sonar.tests. A file kept by both sets, by
# neither, or a C/C++ file kept only as test code is reported.
import scriptmod

C = scriptmod.load("check-sonar-scope.py")

SPLIT = """\
# a comment
sonar.sources=\\
  lib,\\
  test
sonar.tests=test
sonar.exclusions=test/**/*.py,\\
  test/**/*.txt
sonar.test.exclusions=test/**/*.c,test/**/*.h
"""


def make_repo(tmp_path, properties, files):
    (tmp_path / "sonar-project.properties").write_text(properties, encoding="utf-8")
    for name in files:
        path = tmp_path / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("", encoding="utf-8")
    return str(tmp_path)


def test_continuation_lines_and_comments_are_read():
    props = C.read_properties(SPLIT)
    assert C.split_list(props["sonar.sources"]) == ["lib", "test"]
    assert C.split_list(props["sonar.exclusions"]) == ["test/**/*.py", "test/**/*.txt"]
    assert "# a comment" not in props


def test_globs_follow_sonar_semantics():
    rx = C.glob_to_regex("test/**/*.c")
    assert rx.match("test/a.c")
    assert rx.match("test/x/y/a.c")
    assert not rx.match("test/a.cpp")
    assert not rx.match("lib/a.c")
    assert C.glob_to_regex("test/?.h").match("test/a.h")
    assert not C.glob_to_regex("test/*.h").match("test/x/a.h")
    assert C.glob_to_regex("test/**").match("test/x/a.h")


def test_a_clean_split_passes(tmp_path):
    repo = make_repo(
        tmp_path, SPLIT, ["test/a.c", "test/x/b.h", "test/x/run.py", "test/notes.txt"]
    )
    assert C.problems(repo) == []
    props = C.read_properties(SPLIT)
    assert C.classify("test/a.c", props) == ("main",)
    assert C.classify("test/x/run.py", props) == ("test",)


def test_a_file_in_both_sets_or_in_neither_is_reported(tmp_path):
    props = SPLIT.replace("test/**/*.txt", "test/**/*.py,test/**/*.md")
    repo = make_repo(tmp_path, props, ["test/keep.json", "test/drop.md"])
    assert C.problems(repo) == ["test/keep.json: indexed as both main and test code"]
    narrowed = props.replace("sonar.tests=test", "sonar.tests=other")
    repo = make_repo(tmp_path, narrowed, [])
    assert "test/drop.md: not indexed, so SonarCloud never analyses it" in C.problems(
        repo
    )


def test_bytecode_caches_are_skipped(tmp_path):
    repo = make_repo(
        tmp_path,
        SPLIT,
        ["test/a.c", "test/__pycache__/m.cpython-313.pyc", "test/x/m.pyc"],
    )
    assert C.files_under(repo, "test") == ["test/a.c"]


def test_c_left_in_the_test_set_is_reported(tmp_path):
    props = """\
sonar.sources=lib
sonar.tests=test
"""
    repo = make_repo(tmp_path, props, ["test/a.cpp", "test/run.py"])
    assert C.problems(repo) == [
        "test/a.cpp: C/C++ in the test set, which the CFamily analyzer skips"
    ]


def test_main_reports_and_sets_the_exit_status(tmp_path, monkeypatch, capsys):
    monkeypatch.setattr(C, "REPO", make_repo(tmp_path, SPLIT, ["test/a.c"]))
    assert C.main() == 0
    assert "indexed exactly once" in capsys.readouterr().out
    monkeypatch.setattr(
        C, "REPO", make_repo(tmp_path, SPLIT.replace("sonar.test.exclusions", "x"), [])
    )
    assert C.main() == 1
    assert "break the split" in capsys.readouterr().err


def test_this_repository_splits_test_cleanly():
    assert C.problems(scriptmod.REPO) == []
