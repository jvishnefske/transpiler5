# Pins scripts/_safe_paths: every path and argument the evaluators and
# census scripts take from argv is resolved and confined before it reaches
# open(), os.walk() or a child process. A name that resolves outside the
# allowed roots (symlinks followed), a value a child would parse as an
# option, or a program that is missing or lives outside both the roots and
# PATH stops the run with a SystemExit naming the value. (checked_file_in
# has its own tests in tools/emitrust-bx/tests/test_safe_paths.py.)
import os
import tempfile

import pytest

import scriptmod

S = scriptmod.load("_safe_paths.py")


def test_the_repo_root_is_this_checkout():
    assert S.REPO_ROOT == os.path.realpath(scriptmod.REPO)


def test_temp_roots_add_the_parent_of_a_nix_shell_tmpdir(monkeypatch, tmp_path):
    shell = tmp_path / "nix-shell.abc123"
    shell.mkdir()
    monkeypatch.setattr(tempfile, "gettempdir", lambda: str(shell))
    assert S.temp_roots() == [str(shell), str(tmp_path)]
    monkeypatch.setattr(tempfile, "gettempdir", lambda: str(tmp_path))
    assert S.temp_roots() == [str(tmp_path)]


def test_allowed_roots_include_the_env_list(monkeypatch, tmp_path):
    a, b = tmp_path / "a", tmp_path / "b"
    a.mkdir()
    b.mkdir()
    monkeypatch.setenv(S.ROOTS_ENV, os.pathsep.join([str(a), "", str(b)]))
    roots = S.allowed_roots()
    assert os.path.realpath(a) in roots and os.path.realpath(b) in roots
    assert S.REPO_ROOT in roots
    assert "/nix/store" in roots or os.path.realpath("/nix/store") in roots


def test_a_path_inside_a_root_resolves_to_its_real_path(tmp_path):
    f = tmp_path / "x.c"
    f.write_text("")
    assert S.checked_path(str(f)) == os.path.realpath(f)
    assert S.checked_path(f) == os.path.realpath(f)
    # a root itself is allowed
    assert S.checked_path(S.REPO_ROOT) == S.REPO_ROOT


@pytest.mark.parametrize("path", ["/etc/passwd", "/", "/proc/self"])
def test_a_path_outside_every_root_is_refused(path, monkeypatch):
    monkeypatch.delenv(S.ROOTS_ENV, raising=False)
    monkeypatch.chdir(scriptmod.REPO)
    with pytest.raises(SystemExit) as e:
        S.checked_path(path)
    assert "outside the allowed roots" in str(e.value)
    assert S.ROOTS_ENV in str(e.value)


def test_a_symlink_out_of_the_roots_is_refused(tmp_path, monkeypatch):
    monkeypatch.delenv(S.ROOTS_ENV, raising=False)
    monkeypatch.chdir(scriptmod.REPO)
    link = tmp_path / "etc"
    link.symlink_to("/etc")
    with pytest.raises(SystemExit):
        S.checked_path(str(link / "passwd"))


def test_a_sibling_sharing_a_roots_prefix_is_not_inside(tmp_path, monkeypatch):
    root = tmp_path / "corpus"
    root.mkdir()
    (tmp_path / "corpus-other").mkdir()
    roots = [os.path.realpath(root)]
    assert S._under(os.path.realpath(root), roots) == os.path.realpath(root)
    inside = os.path.join(os.path.realpath(root), "a.c")
    assert S._under(inside, roots) == inside
    with pytest.raises(SystemExit):
        S._under(os.path.realpath(tmp_path / "corpus-other"), roots)


@pytest.mark.parametrize("value", ["file.c", "a-b", "", "x=-1"])
def test_a_plain_argument_passes_unchanged(value):
    assert S.checked_arg(value) == value


@pytest.mark.parametrize("value", ["-o", "--output=/etc/x", "-"])
def test_an_option_like_argument_is_refused(value):
    with pytest.raises(SystemExit) as e:
        S.checked_arg(value)
    assert "must not start with '-'" in str(e.value)


def test_an_executable_on_path_resolves_to_its_absolute_path(tmp_path, monkeypatch):
    tool = tmp_path / "bin" / "mytool"
    tool.parent.mkdir()
    tool.write_text("#!/bin/sh\n")
    tool.chmod(0o755)
    monkeypatch.setenv("PATH", str(tool.parent))
    assert S.checked_executable("mytool") == str(tool)
    # an explicit path works too
    assert S.checked_executable(str(tool)) == str(tool)


def test_a_missing_program_is_refused(monkeypatch, tmp_path):
    monkeypatch.setenv("PATH", str(tmp_path))
    with pytest.raises(SystemExit) as e:
        S.checked_executable("no-such-program-here")
    assert "not found" in str(e.value)


def test_a_program_outside_the_roots_and_path_is_refused(monkeypatch, tmp_path):
    monkeypatch.delenv(S.ROOTS_ENV, raising=False)
    monkeypatch.chdir(scriptmod.REPO)
    monkeypatch.setenv("PATH", str(tmp_path))
    # /bin/sh exists on every runner and lies under no allowed root once PATH
    # no longer names /bin
    with pytest.raises(SystemExit) as e:
        S.checked_executable("/bin/sh")
    assert "outside the allowed roots" in str(e.value)


def test_an_option_is_refused_before_any_lookup():
    with pytest.raises(SystemExit) as e:
        S.checked_executable("-rf")
    assert "must not start with '-'" in str(e.value)
