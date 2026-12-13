"""Fuzz the C++ spelling splitters of cxx_import.

Oracles:
* parse_cxx_type returns (Kernel type or None, bool) and never raises;
  a type it returns re-parses from its canonical spelling (cxx_print.cxx_ty)
  to the same type;
* _split_targs and _split_captures never raise, and no element they return
  holds a comma at the top level of its brackets.
"""

import sys

import _common
import atheris

_common.setup_environment()

with atheris.instrument_imports(include=["emitrust_bx"]):
    from emitrust_bx import cxx_import as CI
    from emitrust_bx import cxx_print as CP
    from emitrust_bx import kernel as K


def top_level_comma(part, opens, closes):
    depth = 0
    for ch in part:
        if ch in opens:
            depth += 1
        elif ch in closes:
            depth -= 1
        elif ch == "," and depth == 0:
            return True
    return False


def check_type(q):
    ty, const = CI.parse_cxx_type(q)
    assert isinstance(const, bool), const
    if ty is None:
        return
    assert not isinstance(ty, (K.StructT, K.FnT)), ty  # no struct resolver given
    again, _ = CI.parse_cxx_type(CP.cxx_ty(ty))
    assert again == ty, (q, ty, CP.cxx_ty(ty), again)


def test_one_input(data):
    text = data.decode("utf-8", "replace")
    check_type(text)
    for part in CI._split_targs(text):
        assert not top_level_comma(part, "<", ">"), (text, part)
    caps = CI._split_captures(text)
    if caps is not None:
        for part in caps:
            assert not top_level_comma(part, "([{", ")}]"), (text, part)


def main():
    atheris.Setup(sys.argv, test_one_input)
    atheris.Fuzz()


if __name__ == "__main__":
    main()
