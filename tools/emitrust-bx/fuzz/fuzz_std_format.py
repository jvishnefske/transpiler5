"""Fuzz fmt.parse_std_format, the FR-292 std::format string splitter.

Oracles:
* parse_std_format raises nothing but FormatError;
* an accepted string yields str pieces (never two in a row, never empty)
  and StdField fields, every field with an int arg_id, a fill that is one
  character other than a brace, and a width / precision of at most nine
  digits;
* re-spelling the result (text with its braces doubled, each field by
  StdField.spelling) parses back to the same pieces: the spelling is the
  parser's inverse.
"""

import sys

import _common
import atheris

_common.setup_environment()

with atheris.instrument_imports(include=["emitrust_bx"]):
    from emitrust_bx import fmt


def key(part):
    if isinstance(part, str):
        return part
    return tuple(getattr(part, slot) for slot in fmt.StdField.__slots__)


def respell(parts):
    out = []
    for part in parts:
        if isinstance(part, str):
            out.append(part.replace("{", "{{").replace("}", "}}"))
        else:
            out.append(part.spelling())
    return "".join(out)


def check_field(f):
    assert isinstance(f.arg_id, int) and f.arg_id >= 0, f.arg_id
    assert len(f.fill) == 1 and f.fill not in "{}", f.fill
    assert f.align in (None, "<", ">", "^"), f.align
    assert f.sign in (None, "+", "-", " "), f.sign
    for n in (f.width, f.prec):
        assert n is None or 0 <= n < 10**9, n
    assert f.type is None or f.type in fmt.STD_TYPES, f.type


def test_one_input(data):
    text = data.decode("utf-8", "replace")
    try:
        parts = fmt.parse_std_format(text)
    except fmt.FormatError:
        return
    prev_text = False
    for part in parts:
        if isinstance(part, str):
            assert part and not prev_text, parts
            prev_text = True
        else:
            check_field(part)
            prev_text = False
    again = fmt.parse_std_format(respell(parts))
    assert [key(p) for p in again] == [key(p) for p in parts], (text, respell(parts))


def main():
    atheris.Setup(sys.argv, test_one_input)
    atheris.Fuzz()


if __name__ == "__main__":
    main()
