"""Fuzz rs_parse.rs_parse_surface: lexer, parser and name resolution.

Oracle: the only exception is ParseError, located (its loc is a Loc).
Cheaper than fuzz_rs_parse, so it explores the grammar faster.
"""

import sys

import _common
import atheris

_common.setup_environment()

with atheris.instrument_imports(include=["emitrust_bx"]):
    from emitrust_bx import rs_parse as RP
    from emitrust_bx.kernel import Loc


def test_one_input(data):
    src = data.decode("utf-8", "replace")
    try:
        RP.rs_parse_surface(src)
    except RP.ParseError as ex:
        assert isinstance(ex.loc, Loc), ex.loc


def main():
    atheris.Setup(sys.argv, test_one_input)
    atheris.Fuzz()


if __name__ == "__main__":
    main()
