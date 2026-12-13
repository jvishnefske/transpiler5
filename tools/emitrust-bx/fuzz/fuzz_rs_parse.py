"""Fuzz rs_parse.rs_parse_all: the whole Rust-side front end.

Oracles:
* rs_parse_all never raises: it returns (program, []) or (None, errors),
  and every error is a (Loc, str) pair (rejections are located);
* law 2 (tests/test_property.py) on every accepted program: its canonical
  print re-parses, and printing that gives the same text again.
"""

import sys

import _common
import atheris

_common.setup_environment()

with atheris.instrument_imports(include=["emitrust_bx"]):
    from emitrust_bx import rs_parse as RP
    from emitrust_bx import rs_print as RSP
    from emitrust_bx.kernel import Loc


def test_one_input(data):
    src = data.decode("utf-8", "replace")
    prog, errs = RP.rs_parse_all(src)
    if prog is None:
        assert errs, "rejected without an error"
        for loc, msg in errs:
            assert isinstance(loc, Loc) and isinstance(msg, str), (loc, msg)
        return
    assert errs == [], errs
    once = RSP.rs_print(prog)
    back = RP.rs_parse(once)
    assert RSP.rs_print(back) == once, "print(parse(print(p))) is not a fixed point"


def main():
    atheris.Setup(sys.argv, test_one_input)
    atheris.Fuzz()


if __name__ == "__main__":
    main()
