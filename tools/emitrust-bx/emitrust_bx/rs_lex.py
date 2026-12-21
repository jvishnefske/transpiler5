"""Lexer for the canonical Rust subset (FR-250).

Exactly the tokens rs_print can emit, plus whitespace and comments.  A
character outside that set is a located error, not a guess.
"""

from .kernel import Loc


class LexError(Exception):
    def __init__(self, loc, msg):
        Exception.__init__(self, msg)
        self.loc = loc
        self.msg = msg


class Tok:
    __slots__ = ("kind", "text", "loc", "value", "suffix")

    def __init__(self, kind, text, loc, value=None, suffix=""):
        self.kind = kind  # 'ident' 'int' 'float' 'str' 'punct' 'eof'
        self.text = text
        self.loc = loc
        self.value = value
        self.suffix = suffix

    def __repr__(self):
        return "Tok(%s %r @%s)" % (self.kind, self.text, self.loc)


PUNCT = [
    "<<=",
    ">>=",
    "...",
    "..=",
    "::",
    "->",
    "=>",
    "==",
    "!=",
    "<=",
    ">=",
    "&&",
    "||",
    "<<",
    ">>",
    "+=",
    "-=",
    "*=",
    "/=",
    "%=",
    "&=",
    "|=",
    "^=",
    "..",
    "{",
    "}",
    "(",
    ")",
    "[",
    "]",
    ",",
    ";",
    ":",
    "=",
    "<",
    ">",
    "+",
    "-",
    "*",
    "/",
    "%",
    "&",
    "|",
    "^",
    "!",
    ".",
    "#",
    "?",
    "@",
    "'",
    "$",
    "~",
]
INT_SUFFIXES = (
    "i8",
    "u8",
    "i16",
    "u16",
    "i32",
    "u32",
    "i64",
    "u64",
    "i128",
    "u128",
    "isize",
    "usize",
)


_HEX_DIGITS = frozenset("0123456789abcdefABCDEF")


def is_digit(c):
    """True for an ASCII decimal digit: the only digits a Rust literal has.

    str.isdigit also accepts '²' and '٣', which int() then rejects or reads
    as a number Rust would not.
    """
    return "0" <= c <= "9"


def _unicode_escape(digits, loc):
    """The character of the body of a \\u{...} escape, as Rust reads it.

    One to six hex digits (underscores allowed, not first) naming a Unicode
    scalar value: at most 10FFFF and not a surrogate.
    """
    hexits = digits.replace("_", "")
    if (
        not hexits
        or digits.startswith("_")
        or len(hexits) > 6
        or any(ch not in _HEX_DIGITS for ch in hexits)
    ):
        raise LexError(loc, "bad \\u escape")
    value = int(hexits, 16)
    if value > 0x10FFFF or 0xD800 <= value <= 0xDFFF:
        raise LexError(loc, "invalid unicode character escape")
    return chr(value)


_SIMPLE_ESCAPES = {
    "n": "\n",
    "t": "\t",
    "r": "\r",
    "\\": "\\",
    '"': '"',
    "'": "'",
    "0": "\0",
}


def _hex_escape(body, i, loc):
    h = body[i + 1 : i + 3]
    if len(h) != 2 or any(ch not in _HEX_DIGITS for ch in h):
        raise LexError(loc, "bad \\x escape")
    val = int(h, 16)
    if val > 0x7F:
        raise LexError(loc, "bad \\x escape")
    return chr(val), i + 3


def _read_escape(body, i, loc):
    n = len(body)
    if i >= n:
        raise LexError(loc, "unterminated escape")
    e = body[i]
    if e in _SIMPLE_ESCAPES:
        return _SIMPLE_ESCAPES[e], i + 1
    if e == "x":
        return _hex_escape(body, i, loc)
    if e == "u":
        j = body.find("}", i)
        if body[i + 1 : i + 2] != "{" or j < 0:
            raise LexError(loc, "bad \\u escape")
        return _unicode_escape(body[i + 2 : j], loc), j + 1
    if e == "\n":
        # line continuation: skip the newline and leading whitespace
        i += 1
        while i < n and body[i] in " \t\n\r":
            i += 1
        return "", i
    raise LexError(loc, "unsupported string escape '\\%s'" % e)


def unescape_rust_str(body, loc):
    out = []
    i = 0
    n = len(body)
    while i < n:
        c = body[i]
        if c != "\\":
            out.append(c)
            i += 1
            continue
        piece, i = _read_escape(body, i + 1, loc)
        if piece:
            out.append(piece)
    return "".join(out)


def _scan_digits(src, j):
    n = len(src)
    while j < n and (is_digit(src[j]) or src[j] == "_"):
        j += 1
    return j


def _scan_exponent(src, j):
    n = len(src)
    if j >= n or src[j] not in "eE":
        return j, False
    k = j + 1
    if k < n and src[k] in "+-":
        k += 1
    if k < n and is_digit(src[k]):
        return _scan_digits(src, k), True
    return j, False


def _build_number_tok(src, i, num, suffix, text, is_float, loc):
    if src.startswith(("0x", "0o", "0b"), i):
        raise LexError(loc, "unsupported: non-decimal integer literal")
    if is_float or suffix in ("f64", "f32"):
        if suffix not in ("", "f64"):
            raise LexError(loc, "unsupported: f32 literal")
        return Tok("float", text, loc, float(num.replace("_", "")), suffix)
    if suffix and suffix not in INT_SUFFIXES:
        raise LexError(loc, "bad literal suffix '%s'" % suffix)
    return Tok("int", text, loc, int(num.replace("_", "")), suffix)


class _Scanner:
    __slots__ = ("src", "n", "i", "line", "col")

    def __init__(self, src):
        self.src = src
        self.n = len(src)
        self.i = 0
        self.line = 1
        self.col = 1

    def loc(self):
        return Loc(self.line, self.col)

    def adv(self, k):
        src = self.src
        i = self.i
        line = self.line
        col = self.col
        for _ in range(k):
            if src[i] == "\n":
                line += 1
                col = 1
            else:
                col += 1
            i += 1
        self.i = i
        self.line = line
        self.col = col

    def _skip_block_comment(self):
        depth = 0
        start = self.loc()
        while True:
            if self.i >= self.n:
                raise LexError(start, "unterminated block comment")
            if self.src.startswith("/*", self.i):
                depth += 1
                self.adv(2)
            elif self.src.startswith("*/", self.i):
                depth -= 1
                self.adv(2)
                if depth == 0:
                    return
            else:
                self.adv(1)

    def skip_trivia(self):
        while self.i < self.n:
            c = self.src[self.i]
            if c in " \t\r\n":
                self.adv(1)
            elif self.src.startswith("//", self.i):
                while self.i < self.n and self.src[self.i] != "\n":
                    self.adv(1)
            elif self.src.startswith("/*", self.i):
                self._skip_block_comment()
            else:
                return

    def _lex_ident(self, loc):
        src = self.src
        n = self.n
        i = self.i
        j = i
        while j < n and (src[j].isalnum() or src[j] == "_"):
            j += 1
        self.adv(j - i)
        return Tok("ident", src[i:j], loc)

    def _lex_number(self, loc):
        src = self.src
        n = self.n
        i = self.i
        j = _scan_digits(src, i)
        is_float = False
        if j + 1 < n and src[j] == "." and is_digit(src[j + 1]):
            is_float = True
            j = _scan_digits(src, j + 1)
        j, has_exp = _scan_exponent(src, j)
        is_float = is_float or has_exp
        num = src[i:j]
        k = j
        while k < n and (src[k].isalnum() or src[k] == "_"):
            k += 1
        tok = _build_number_tok(src, i, num, src[j:k], src[i:k], is_float, loc)
        self.adv(k - i)
        return tok

    def _lex_string(self, loc):
        src = self.src
        n = self.n
        i = self.i
        j = i + 1
        while j < n and src[j] != '"':
            if src[j] == "\\":
                j += 1
            j += 1
        if j >= n:
            raise LexError(loc, "unterminated string literal")
        body = src[i + 1 : j]
        tok = Tok("str", src[i : j + 1], loc, unescape_rust_str(body, loc))
        self.adv(j + 1 - i)
        return tok

    def _lex_punct(self, loc):
        for p in PUNCT:
            if self.src.startswith(p, self.i):
                self.adv(len(p))
                return Tok("punct", p, loc)
        raise LexError(loc, "unexpected character %r" % self.src[self.i])

    def next_token(self):
        loc = self.loc()
        c = self.src[self.i]
        if c.isalpha() or c == "_":
            return self._lex_ident(loc)
        if is_digit(c):
            return self._lex_number(loc)
        if c == '"':
            return self._lex_string(loc)
        return self._lex_punct(loc)


def lex(src):
    toks = []
    sc = _Scanner(src)
    while True:
        sc.skip_trivia()
        if sc.i >= sc.n:
            break
        toks.append(sc.next_token())
    toks.append(Tok("eof", "", sc.loc()))
    return toks
