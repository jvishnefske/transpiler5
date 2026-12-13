"""Fuzz rs_lex.lex and rs_lex.unescape_rust_str.

Oracles:
* lex raises nothing but LexError, whose loc is a Loc;
* every str token's value is unescape_rust_str of its body, and the body
  holds no unescaped quote;
* every int token's value is its digits with underscores dropped, and its
  text is made of ASCII digits, underscores and an int suffix;
* unescape_rust_str on an arbitrary body raises nothing but LexError and
  never yields a surrogate (not a Rust char).
"""

import sys

import _common
import atheris

_common.setup_environment()

with atheris.instrument_imports(include=["emitrust_bx"]):
    from emitrust_bx.kernel import Loc
    from emitrust_bx.rs_lex import INT_SUFFIXES, LexError, lex, unescape_rust_str

LOC = Loc(1, 1)
DIGITS = frozenset("0123456789_")


def check_tokens(src):
    try:
        toks = lex(src)
    except LexError as ex:
        assert isinstance(ex.loc, Loc), ex.loc
        return
    assert toks[-1].kind == "eof"
    for t in toks[:-1]:
        if t.kind == "str":
            assert t.text[0] == t.text[-1] == '"', t
            assert unescape_rust_str(t.text[1:-1], t.loc) == t.value, t
        elif t.kind == "int":
            digits = t.text[: len(t.text) - len(t.suffix)]
            assert t.suffix in ("",) + INT_SUFFIXES, t
            assert digits and set(digits) <= DIGITS, t
            assert int(digits.replace("_", "")) == t.value, t
        elif t.kind == "float":
            assert isinstance(t.value, float), t


def test_one_input(data):
    text = data.decode("utf-8", "replace")
    check_tokens(text)
    try:
        out = unescape_rust_str(text, LOC)
    except LexError:
        return
    # the input (decoded UTF-8) has no surrogates, so none may come from \u
    assert not any(0xD800 <= ord(ch) <= 0xDFFF for ch in out), repr(out)


def main():
    atheris.Setup(sys.argv, test_one_input)
    atheris.Fuzz()


if __name__ == "__main__":
    main()
