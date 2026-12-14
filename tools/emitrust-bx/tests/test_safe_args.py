# Pins safe_args: every path and program emitrust-bx takes from argv is
# checked before it is read, written or run. A source or output outside the
# allowed roots (checkout, working directory, temp dir, /nix/store, and
# EMITRUST_PATH_ROOTS) is refused, also when a symlink inside a root points
# out of it; --clang must be a clang driver, never an arbitrary program or
# an option; and cli.main refuses before it creates or reads anything.
import os
import shutil
import tempfile

import pytest

from emitrust_bx import cli, safe_args

needs_clang = pytest.mark.skipif(
    shutil.which("clang++") is None, reason="clang++ not on PATH"
)


def test_relative_path_keeps_its_spelling(tmp_path, monkeypatch):
    # Diagnostics print the source as the caller named it (the subset doc
    # quotes `--check-subset test/BX/...` runs verbatim).
    monkeypatch.chdir(tmp_path)
    (tmp_path / "sub").mkdir()
    (tmp_path / "sub" / "a.rs").write_text("fn main() {\n}\n")
    assert safe_args.checked_path("sub/a.rs") == "sub/a.rs"
    assert safe_args.checked_path("./sub/../sub/a.rs") == "sub/a.rs"


def test_absolute_path_stays_absolute(tmp_path, monkeypatch):
    monkeypatch.chdir(tmp_path)
    (tmp_path / "a.rs").write_text("fn main() {\n}\n")
    assert safe_args.checked_path(str(tmp_path / "a.rs")) == str(tmp_path / "a.rs")


def test_path_outside_every_root_is_refused(monkeypatch):
    monkeypatch.delenv(safe_args.ROOTS_ENV, raising=False)
    monkeypatch.chdir(tempfile.gettempdir())
    with pytest.raises(safe_args.UnsafeArgument, match="outside the allowed roots"):
        safe_args.checked_path("/etc/passwd")


def test_dotdot_escape_is_refused(tmp_path, monkeypatch):
    monkeypatch.delenv(safe_args.ROOTS_ENV, raising=False)
    monkeypatch.chdir(tmp_path)
    escape = os.path.join(str(tmp_path), *[".."] * 40, "etc", "passwd")
    with pytest.raises(safe_args.UnsafeArgument):
        safe_args.checked_path(escape)


def test_symlink_out_of_a_root_is_refused(tmp_path, monkeypatch):
    monkeypatch.delenv(safe_args.ROOTS_ENV, raising=False)
    monkeypatch.chdir(tmp_path)
    link = tmp_path / "link.rs"
    link.symlink_to("/etc/passwd")
    with pytest.raises(safe_args.UnsafeArgument):
        safe_args.checked_path(str(link))


def test_extra_root_from_the_environment(tmp_path, monkeypatch):
    monkeypatch.chdir(tmp_path)
    monkeypatch.setenv(safe_args.ROOTS_ENV, "/etc")
    assert safe_args.checked_path("/etc/passwd") == "/etc/passwd"


@pytest.mark.parametrize("value", ["sh", "/bin/sh", "python3", "clang++;rm", "gcc"])
def test_clang_must_be_a_clang_driver(value):
    with pytest.raises(safe_args.UnsafeArgument, match="not a clang driver"):
        safe_args.checked_clang(value)


def test_clang_option_is_refused():
    with pytest.raises(safe_args.UnsafeArgument, match="must not start with '-'"):
        safe_args.checked_clang("-fplugin=x.so")


def test_missing_clang_is_refused(monkeypatch):
    monkeypatch.setenv("PATH", "")
    with pytest.raises(safe_args.UnsafeArgument, match="not found"):
        safe_args.checked_clang("clang++-999")


@needs_clang
def test_clang_on_path_resolves_absolute():
    got = safe_args.checked_clang("clang++")
    assert os.path.isabs(got)
    assert os.path.basename(got) == "clang++"


def test_main_refuses_an_output_outside_the_roots(tmp_path, monkeypatch, capsys):
    monkeypatch.delenv(safe_args.ROOTS_ENV, raising=False)
    monkeypatch.chdir(tmp_path)
    (tmp_path / "a.rs").write_text("fn main() {\n}\n")
    assert cli.main(["--emit=cpp", "-o", "/etc/emitrust-bx-test.cpp", "a.rs"]) == 1
    assert "outside the allowed roots" in capsys.readouterr().err
    assert not os.path.exists("/etc/emitrust-bx-test.cpp")


def test_main_refuses_a_crate_dir_outside_the_roots(tmp_path, monkeypatch, capsys):
    monkeypatch.delenv(safe_args.ROOTS_ENV, raising=False)
    monkeypatch.chdir(tmp_path)
    (tmp_path / "a.rs").write_text("fn main() {\n}\n")
    out = "/etc/emitrust-bx-test-crate"
    assert cli.main(["--emit=crate", "-o", out, "a.rs"]) == 1
    assert "outside the allowed roots" in capsys.readouterr().err
    assert not os.path.exists(out)


def test_main_refuses_a_non_clang_program(tmp_path, monkeypatch, capsys):
    monkeypatch.chdir(tmp_path)
    (tmp_path / "a.cpp").write_text("int main() { return 0; }\n")
    assert cli.main(["--clang=sh", "a.cpp"]) == 1
    assert "not a clang driver" in capsys.readouterr().err


def test_rust_only_run_needs_no_clang(tmp_path, monkeypatch, capsys):
    monkeypatch.chdir(tmp_path)
    monkeypatch.setenv("PATH", "")
    (tmp_path / "a.rs").write_text("fn main() {\n}\n")
    assert cli.main(["--emit=kernel", "a.rs"]) == 0
    assert capsys.readouterr().out


def test_stdout_output_is_not_a_path(tmp_path, monkeypatch, capsys):
    monkeypatch.chdir(tmp_path)
    (tmp_path / "a.rs").write_text("fn main() {\n}\n")
    assert cli.main(["--emit=cpp", "-o", "-", "a.rs"]) == 0
    assert "main" in capsys.readouterr().out


def test_sibling_sharing_a_roots_prefix_is_refused(tmp_path, monkeypatch):
    # /root-other must not pass as below the root /root.
    (tmp_path / "work").mkdir()
    (tmp_path / "work-other").mkdir()
    (tmp_path / "work-other" / "a.rs").write_text("fn main() {\n}\n")
    monkeypatch.chdir(tmp_path / "work")
    monkeypatch.setenv(safe_args.ROOTS_ENV, str(tmp_path / "work"))
    monkeypatch.setattr(safe_args, "_REPO_ROOT", str(tmp_path / "work"))
    monkeypatch.setattr(
        safe_args.tempfile, "gettempdir", lambda: str(tmp_path / "work")
    )
    with pytest.raises(safe_args.UnsafeArgument, match="outside the allowed roots"):
        safe_args.checked_path(str(tmp_path / "work-other" / "a.rs"))


def test_clang_in_a_subdirectory_of_a_path_entry_is_refused(tmp_path, monkeypatch):
    # From PATH only a program directly in one of its directories is taken.
    nested = tmp_path / "bin" / "nested"
    nested.mkdir(parents=True)
    fake = nested / "clang++"
    fake.write_text("#!/bin/sh\n")
    fake.chmod(0o755)
    monkeypatch.setenv("PATH", str(tmp_path / "bin"))
    monkeypatch.setattr(safe_args, "allowed_roots", lambda: ["/nonexistent-root"])
    with pytest.raises(safe_args.UnsafeArgument, match="not directly in a PATH"):
        safe_args.checked_clang(str(fake))


def test_clang_directly_in_a_path_entry_resolves(tmp_path, monkeypatch):
    (tmp_path / "bin").mkdir()
    fake = tmp_path / "bin" / "clang++-21"
    fake.write_text("#!/bin/sh\n")
    fake.chmod(0o755)
    monkeypatch.setenv("PATH", str(tmp_path / "bin"))
    monkeypatch.setattr(safe_args, "allowed_roots", lambda: ["/nonexistent-root"])
    assert safe_args.checked_clang("clang++-21") == str(fake)


def test_clang_under_a_root_but_off_path_is_refused(tmp_path, monkeypatch):
    # Only PATH directories supply the driver; an allowed root alone does not.
    (tmp_path / "tools").mkdir()
    (tmp_path / "bin").mkdir()
    fake = tmp_path / "tools" / "clang++"
    fake.write_text("#!/bin/sh\n")
    fake.chmod(0o755)
    monkeypatch.setenv("PATH", str(tmp_path / "bin"))
    monkeypatch.setattr(safe_args, "allowed_roots", lambda: [str(tmp_path)])
    with pytest.raises(safe_args.UnsafeArgument, match="not directly in a PATH"):
        safe_args.checked_clang(str(fake))


@pytest.mark.parametrize("value", ["clang++-21.1", "clang-2", "clang++-1000"])
def test_clang_name_outside_the_driver_list_is_refused(value):
    with pytest.raises(safe_args.UnsafeArgument, match="not a clang driver"):
        safe_args.checked_clang(value)


def test_absolute_clang_in_a_path_entry_resolves(tmp_path, monkeypatch):
    (tmp_path / "bin").mkdir()
    fake = tmp_path / "bin" / "clang"
    fake.write_text("#!/bin/sh\n")
    fake.chmod(0o755)
    monkeypatch.setenv("PATH", str(tmp_path / "bin"))
    assert safe_args.checked_clang(str(fake)) == str(fake)


def test_main_hands_clang_the_checked_driver_not_the_argv_value(tmp_path, monkeypatch):
    # cli.main must pass on what checked_clang built (a PATH directory joined
    # to a listed driver name), never the --clang text it was given.
    (tmp_path / "bin").mkdir()
    fake = tmp_path / "bin" / "clang++"
    fake.write_text("#!/bin/sh\n")
    fake.chmod(0o755)
    monkeypatch.setenv("PATH", str(tmp_path / "bin"))
    monkeypatch.chdir(tmp_path)
    (tmp_path / "a.cpp").write_text("int main() { return 0; }\n")
    seen = []

    def fake_load_cpp(path, clang, *rest):
        seen.append(clang)
        raise cli.ClangError("stop here")

    monkeypatch.setattr(cli, "load_cpp", fake_load_cpp)
    assert cli.main(["--clang=./bin/../bin/clang++", "a.cpp"]) == 1
    assert seen == [str(fake)]
