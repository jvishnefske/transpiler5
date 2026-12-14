# Pins scripts/_safe_paths.checked_file_in: an output file name assembled
# from command-line values (bx-frontier's date and revision) is joined onto
# an already-checked directory only when it is one plain path component and
# the result, symlinks followed, stays inside that directory.  Anything else
# stops the run (SystemExit) before a file is opened.
import importlib.util
import os

import pytest

import ruledoc

spec = importlib.util.spec_from_file_location(
    "_safe_paths", os.path.join(ruledoc.REPO, "scripts", "_safe_paths.py")
)
S = importlib.util.module_from_spec(spec)
spec.loader.exec_module(S)


def test_plain_name_resolves_inside_the_directory(tmp_path):
    got = S.checked_file_in(str(tmp_path), "frontier-2026-12-12-abc1234.json")
    assert got == os.path.join(
        os.path.realpath(tmp_path), "frontier-2026-12-12-abc1234.json"
    )


@pytest.mark.parametrize("name", ["", ".", "..", "../x.json", "a/b.json", "/etc/x"])
def test_name_that_is_not_one_component_is_refused(tmp_path, name):
    with pytest.raises(SystemExit) as e:
        S.checked_file_in(str(tmp_path), name)
    assert "not a plain file name" in str(e.value)


def test_symlink_out_of_the_directory_is_refused(tmp_path):
    (tmp_path / "out").mkdir()
    (tmp_path / "out" / "x.json").symlink_to(tmp_path / "elsewhere.json")
    with pytest.raises(SystemExit) as e:
        S.checked_file_in(str(tmp_path / "out"), "x.json")
    assert "leaves the output directory" in str(e.value)


def test_sibling_sharing_the_prefix_is_not_inside(tmp_path):
    (tmp_path / "out").mkdir()
    (tmp_path / "out-other").mkdir()
    (tmp_path / "out" / "x.json").symlink_to(tmp_path / "out-other" / "x.json")
    with pytest.raises(SystemExit):
        S.checked_file_in(str(tmp_path / "out"), "x.json")
