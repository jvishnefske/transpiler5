"""printf <=> print! mapping (FR-250).

PROBE RESULTS (2026-11-01, glibc in the nix flake vs rustc 1.96.1; the
mandatory probe the FR-250 spec requires before committing to a mapping):

  value        %.2f / {:.2}   %.1f / {:.1}  %.0f / {:.0}   %f / {:.6}
  0.125        0.12 = 0.12    0.1 = 0.1     0 = 0          same
  0.25         0.25 = 0.25    0.2 = 0.2     0 = 0          same
  2.5          same           same          2 = 2          same
  0.5          same           same          0 = 0          same
  1.5 / 3.5 / -2.5            ties to even in BOTH (exact-decimal rounding)
  1e300        identical 301-digit expansions in both
  inf / -inf   inf / -inf     IDENTICAL
  nan          "nan"   vs Rust "NaN"            DIFFERS
  -nan         "-nan"  vs Rust "NaN"            DIFFERS
  -0.0         -0.00 = -0.00                    same
  1e-320 / -1e-5  0.00 / -0.00 identical

  integers: %5d %-5d %05d (incl. -42 -> "-0042") %-5u %3d (overflowing
  width) %5lld (-9) %05zu all byte-identical to {:5} {:<5} {:05}.
  %c with a byte >= 0x80: C writes the raw byte; a Rust `char` would write
  its 2-byte UTF-8 encoding -- DIFFERS.

Consequences (the canonical forms):

* %.Nf goes through ``bx::fmt_f(x, N)`` (a `{}` argument), a safe helper
  that spells NaN the glibc way ("nan"/"-nan" by sign bit) and otherwise
  defers to ``format!("{:.*}", N, x)``, which matched glibc everywhere else.
  %f is %.6f.
* %c goes through ``bx::chr(x)``: `(x as u8) as char` for ASCII; for a
  byte >= 0x80 it PANICS (exit 101) instead of writing a different byte
  sequence -- a loud failure, never a silent mismatch.  (Exact non-ASCII %c
  needs byte-level stdout and is left to a later FR.)
* integer conversions map to `{}` with the probed width/flag forms; the
  conversion letter is NOT stored in the Kernel, it is derived from the
  argument type: i32 %d, i64 %lld, u32 %u, u64 %llu, usize %zu.  On
  import %i == %d, %ld == %lld (long and long long are both i64) and
  %lu == %zu (`unsigned long` IS size_t on LP64; cxx_import maps it to
  usize, keeping u64 for `unsigned long long`).
* %s takes a string LITERAL argument only (FR-250).
* only the '-' and '0' flags, only on integer conversions, never both.
"""

from . import kernel as K

_PLACEHOLDER_ERR = "print! placeholder `{%s}`"

C_CONV_FOR = {"i32": "d", "i64": "lld", "u32": "u", "u64": "llu", "usize": "zu"}

# conv letter + length modifier -> required Kernel argument type
C_ARG_TYPE = {
    ("d", ""): K.I32,
    ("i", ""): K.I32,
    ("d", "l"): K.I64,
    ("i", "l"): K.I64,
    ("d", "ll"): K.I64,
    ("i", "ll"): K.I64,
    ("u", ""): K.U32,
    ("u", "l"): K.USIZE,
    ("u", "ll"): K.U64,
    ("u", "z"): K.USIZE,
    ("f", ""): K.F64,
    ("f", "l"): K.F64,
    ("c", ""): K.I32,
    ("s", ""): K.STR,
}

BX_HELPERS = {
    "fmt_f": (
        "    pub fn fmt_f(x: f64, prec: usize) -> String {\n"
        "        if x.is_nan() {\n"
        "            if x.is_sign_negative() {\n"
        '                return String::from("-nan");\n'
        "            }\n"
        '            return String::from("nan");\n'
        "        }\n"
        '        format!("{:.*}", prec, x)\n'
        "    }\n"
    ),
    "chr": (
        "    pub fn chr(x: i32) -> char {\n"
        "        let b: u8 = x as u8;\n"
        '        assert!(b < 128, "bx::chr: printf %c of a non-ASCII byte is outside the subset");\n'
        "        b as char\n"
        "    }\n"
    ),
    # FR-251.  The String ASCII invariant: every byte pushed is < 0x80, so
    # byte slicing (substr) never splits a UTF-8 character and
    # `s.as_bytes()[i] as i8` is exactly C++'s (signed) char.
    "push_byte": (
        "    pub fn push_byte(s: &mut String, c: i8) {\n"
        "        let b: u8 = c as u8;\n"
        '        assert!(b < 128, "bx::push_byte: a byte >= 0x80 would break the String ASCII invariant");\n'
        "        s.push(b as char);\n"
        "    }\n"
    ),
    # FR-284.  std::string::operator[](pos) is DEFINED at pos == size():
    # it reads the terminating '\\0'.  Only pos > size() is undefined, and
    # only there does the helper panic (a slice index would panic one early).
    "byte_at": (
        "    pub fn byte_at(s: &str, i: usize) -> i8 {\n"
        "        if i == s.len() {\n"
        "            return 0;\n"
        "        }\n"
        "        s.as_bytes()[i] as i8\n"
        "    }\n"
    ),
    # std::string::substr(pos, n): n is clamped to size() - pos; pos >
    # size() throws std::out_of_range in C++ (an uncaught exception
    # terminates, exit 134) -- the helper panics (exit 101): both loud,
    # and the subset's tests keep away from it.
    "substr": (
        "    pub fn substr(s: &str, pos: usize, n: usize) -> String {\n"
        '        assert!(pos <= s.len(), "bx::substr: position past the end (std::out_of_range in C++)");\n'
        "        let end: usize = pos + std::cmp::min(n, s.len() - pos);\n"
        "        String::from(&s[pos..end])\n"
        "    }\n"
    ),
    "substr_from": (
        "    pub fn substr_from(s: &str, pos: usize) -> String {\n"
        '        assert!(pos <= s.len(), "bx::substr_from: position past the end (std::out_of_range in C++)");\n'
        "        String::from(&s[pos..])\n"
        "    }\n"
    ),
    # FR-253.  std::count / std::count_if return the iterator difference
    # type (ptrdiff_t: long, the Kernel's i64), not usize.
    "count": (
        "    pub fn count<T: PartialEq>(v: &[T], x: &T) -> i64 {\n"
        "        let mut n: i64 = 0;\n"
        "        for e in v.iter() {\n"
        "            if *e == *x {\n"
        "                n += 1;\n"
        "            }\n"
        "        }\n"
        "        n\n"
        "    }\n"
    ),
    "count_if": (
        "    pub fn count_if<T: Copy>(v: &[T], mut p: impl FnMut(T) -> bool) -> i64 {\n"
        "        let mut n: i64 = 0;\n"
        "        for e in v.iter() {\n"
        "            if p(*e) {\n"
        "                n += 1;\n"
        "            }\n"
        "        }\n"
        "        n\n"
        "    }\n"
    ),
    # std::transform(b, e, b, f): `*b = f(*b)` front to back.
    "transform": (
        "    pub fn transform<T: Copy>(v: &mut [T], mut f: impl FnMut(T) -> T) {\n"
        "        for e in v.iter_mut() {\n"
        "            *e = f(*e);\n"
        "        }\n"
        "    }\n"
    ),
    # std::sort(b, e, cmp): a safe port of libstdc++-15's introsort
    # (stl_algo.h __introsort_loop / __unguarded_partition_pivot /
    # __final_insertion_sort, stl_heap.h __adjust_heap / __push_heap for the
    # depth-limit __partial_sort), so a comparator whose equivalence classes
    # hold distinguishable values orders them EXACTLY as libstdc++ does --
    # Rust's sort_unstable_by does not (FR-249 spike (e), measured).  The
    # comparator is called with the same arguments in the same order; a
    # comparator that is not a strict weak order is UB in C++ (excluded): the
    # port then panics on an index out of bounds instead of running off the end.
    "sort_by_less": (
        "    pub fn sort_by_less<T: Copy>(v: &mut [T], mut less: impl FnMut(T, T) -> bool) {\n"
        "        let n: usize = v.len();\n"
        "        if n == 0 {\n"
        "            return;\n"
        "        }\n"
        "        let depth: usize = 2 * (usize::BITS - 1 - n.leading_zeros()) as usize;\n"
        "        sbl_loop(v, 0, n, depth, &mut less);\n"
        "        if n > 16 {\n"
        "            sbl_insertion(v, 0, 16, &mut less);\n"
        "            for i in 16..n {\n"
        "                sbl_linear_insert(v, i, &mut less);\n"
        "            }\n"
        "        } else {\n"
        "            sbl_insertion(v, 0, n, &mut less);\n"
        "        }\n"
        "    }\n"
        "\n"
        "    fn sbl_loop<T: Copy, F: FnMut(T, T) -> bool>(v: &mut [T], first: usize, mut last: usize, mut depth: usize,\n"
        "                                                less: &mut F) {\n"
        "        while last - first > 16 {\n"
        "            if depth == 0 {\n"
        "                sbl_heap_sort(v, first, last, less);\n"
        "                return;\n"
        "            }\n"
        "            depth -= 1;\n"
        "            let mid: usize = first + (last - first) / 2;\n"
        "            sbl_median_to_first(v, first, first + 1, mid, last - 1, less);\n"
        "            let cut: usize = sbl_partition(v, first + 1, last, first, less);\n"
        "            sbl_loop(v, cut, last, depth, less);\n"
        "            last = cut;\n"
        "        }\n"
        "    }\n"
        "\n"
        "    fn sbl_median_to_first<T: Copy, F: FnMut(T, T) -> bool>(v: &mut [T], r: usize, a: usize, b: usize,\n"
        "                                                           c: usize, less: &mut F) {\n"
        "        if less(v[a], v[b]) {\n"
        "            if less(v[b], v[c]) {\n"
        "                v.swap(r, b);\n"
        "            } else if less(v[a], v[c]) {\n"
        "                v.swap(r, c);\n"
        "            } else {\n"
        "                v.swap(r, a);\n"
        "            }\n"
        "        } else if less(v[a], v[c]) {\n"
        "            v.swap(r, a);\n"
        "        } else if less(v[b], v[c]) {\n"
        "            v.swap(r, c);\n"
        "        } else {\n"
        "            v.swap(r, b);\n"
        "        }\n"
        "    }\n"
        "\n"
        "    fn sbl_partition<T: Copy, F: FnMut(T, T) -> bool>(v: &mut [T], mut first: usize, mut last: usize,\n"
        "                                                     pivot: usize, less: &mut F) -> usize {\n"
        "        loop {\n"
        "            while less(v[first], v[pivot]) {\n"
        "                first += 1;\n"
        "            }\n"
        "            last -= 1;\n"
        "            while less(v[pivot], v[last]) {\n"
        "                last -= 1;\n"
        "            }\n"
        "            if first >= last {\n"
        "                return first;\n"
        "            }\n"
        "            v.swap(first, last);\n"
        "            first += 1;\n"
        "        }\n"
        "    }\n"
        "\n"
        "    fn sbl_linear_insert<T: Copy, F: FnMut(T, T) -> bool>(v: &mut [T], mut last: usize, less: &mut F) {\n"
        "        let val: T = v[last];\n"
        "        let mut next: usize = last - 1;\n"
        "        while less(val, v[next]) {\n"
        "            v[last] = v[next];\n"
        "            last = next;\n"
        "            next -= 1;\n"
        "        }\n"
        "        v[last] = val;\n"
        "    }\n"
        "\n"
        "    fn sbl_insertion<T: Copy, F: FnMut(T, T) -> bool>(v: &mut [T], first: usize, last: usize, less: &mut F) {\n"
        "        if first == last {\n"
        "            return;\n"
        "        }\n"
        "        for i in first + 1..last {\n"
        "            if less(v[i], v[first]) {\n"
        "                v[first..=i].rotate_right(1);\n"
        "            } else {\n"
        "                sbl_linear_insert(v, i, less);\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "\n"
        "    fn sbl_adjust_heap<T: Copy, F: FnMut(T, T) -> bool>(v: &mut [T], base: usize, mut hole: usize, len: usize,\n"
        "                                                       value: T, less: &mut F) {\n"
        "        let top: usize = hole;\n"
        "        let mut second: usize = hole;\n"
        "        while len >= 1 && second < (len - 1) / 2 {\n"
        "            second = 2 * (second + 1);\n"
        "            if less(v[base + second], v[base + second - 1]) {\n"
        "                second -= 1;\n"
        "            }\n"
        "            v[base + hole] = v[base + second];\n"
        "            hole = second;\n"
        "        }\n"
        "        if len & 1 == 0 && len >= 2 && second == (len - 2) / 2 {\n"
        "            second = 2 * (second + 1);\n"
        "            v[base + hole] = v[base + second - 1];\n"
        "            hole = second - 1;\n"
        "        }\n"
        "        let mut parent: usize = hole.wrapping_sub(1) / 2;\n"
        "        while hole > top && less(v[base + parent], value) {\n"
        "            v[base + hole] = v[base + parent];\n"
        "            hole = parent;\n"
        "            parent = hole.wrapping_sub(1) / 2;\n"
        "        }\n"
        "        v[base + hole] = value;\n"
        "    }\n"
        "\n"
        "    fn sbl_heap_sort<T: Copy, F: FnMut(T, T) -> bool>(v: &mut [T], first: usize, last: usize, less: &mut F) {\n"
        "        let len: usize = last - first;\n"
        "        if len >= 2 {\n"
        "            let mut parent: usize = (len - 2) / 2;\n"
        "            loop {\n"
        "                let value: T = v[first + parent];\n"
        "                sbl_adjust_heap(v, first, parent, len, value, less);\n"
        "                if parent == 0 {\n"
        "                    break;\n"
        "                }\n"
        "                parent -= 1;\n"
        "            }\n"
        "        }\n"
        "        let mut l: usize = last;\n"
        "        while l - first > 1 {\n"
        "            l -= 1;\n"
        "            let value: T = v[l];\n"
        "            v[l] = v[first];\n"
        "            sbl_adjust_heap(v, first, 0, l - first, value, less);\n"
        "        }\n"
        "    }\n"
    ),
}

# FR-284.  static_cast<T>(double) truncates toward zero and is UNDEFINED
# when the truncated value does not fit T (NaN included); Rust's `x as T`
# saturates instead.  One helper per integer type panics exactly where C++
# is undefined, so no accepted program has a defined Rust answer for an
# input its C++ has no answer for.  `const fn`: a namespace-scope constant
# may be initialized by one (the panic is then a compile error).  The
# bounds are exact in f64: [lo, hi) with hi = 2**bits (unsigned) or
# 2**(bits-1) (signed).
F64_TO_BOUNDS = {
    "i8": ("-128.0", "128.0"),
    "u8": ("0.0", "256.0"),
    "i16": ("-32768.0", "32768.0"),
    "u16": ("0.0", "65536.0"),
    "i32": ("-2147483648.0", "2147483648.0"),
    "u32": ("0.0", "4294967296.0"),
    "i64": ("-9223372036854775808.0", "9223372036854775808.0"),
    "u64": ("0.0", "18446744073709551616.0"),
    "usize": ("0.0", "18446744073709551616.0"),
}
F64_TO = tuple("f64_to_" + t for t in F64_TO_BOUNDS)
for _t, (_lo, _hi) in F64_TO_BOUNDS.items():
    BX_HELPERS["f64_to_" + _t] = (
        "    pub const fn f64_to_%s(x: f64) -> %s {\n"
        "        let t: f64 = x.trunc();\n"
        '        assert!(t >= %s && t < %s, "bx::f64_to_%s: the value does not fit (undefined behaviour in C++)");\n'
        "        t as %s\n"
        "    }\n" % (_t, _t, _lo, _hi, _t, _t)
    )

BX_ORDER = (
    "fmt_f",
    "chr",
    "push_byte",
    "byte_at",
    "substr",
    "substr_from",
    "count",
    "count_if",
    "transform",
    "sort_by_less",
) + F64_TO


def bx_module(used):
    """The canonical `mod bx` text holding exactly the helpers in ``used``."""
    names = [n for n in BX_ORDER if n in used]
    if not names:
        return ""
    return "mod bx {\n" + "\n".join(BX_HELPERS[n] for n in names) + "}\n"


# ---------------------------------------------------------------- C side


# ASCII only: str.isdigit also accepts '²', which int() rejects.
DIGITS = "0123456789"


class FormatError(Exception):
    pass


def parse_c_format(text):
    """Split a printf format into Text strings and spec tuples.

    Returns a list whose items are either ``str`` (literal text) or
    ``(flag, width, prec, length, conv)``.  Raises FormatError(reason) for
    anything outside the subset, the reason phrased in C++ terms.
    """
    out = []
    buf = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c != "%":
            buf.append(c)
            i += 1
            continue
        i += 1
        if i < n and text[i] == "%":
            buf.append("%")
            i += 1
            continue
        start = i - 1
        flags = ""
        while i < n and text[i] in "-0+ #'":
            flags += text[i]
            i += 1
        width = ""
        while i < n and text[i] in DIGITS:
            width += text[i]
            i += 1
        if i < n and text[i] == "*":
            raise FormatError("printf '*' width")
        prec = None
        if i < n and text[i] == ".":
            i += 1
            p = ""
            while i < n and text[i] in DIGITS:
                p += text[i]
                i += 1
            if i < n and text[i] == "*":
                raise FormatError("printf '*' precision")
            prec = int(p) if p else 0
        length = ""
        while i < n and text[i] in "hlLqjzt":
            length += text[i]
            i += 1
        if i >= n:
            raise FormatError("printf format ends inside a conversion")
        conv = text[i]
        i += 1
        spec = text[start:i]
        if (conv, length) not in C_ARG_TYPE:
            raise FormatError("printf conversion '%s'" % spec)
        if flags not in ("", "-", "0"):
            raise FormatError("printf flags '%s' in '%s'" % (flags, spec))
        if conv in "fcs" and (flags or width):
            raise FormatError("printf width/flags on '%s'" % spec)
        if conv not in "f" and prec is not None:
            raise FormatError("printf precision on '%s'" % spec)
        if flags and not width:
            raise FormatError("printf flag without width in '%s'" % spec)
        w = int(width) if width else None
        if w is not None and not (1 <= w <= 99):
            raise FormatError("printf width in '%s'" % spec)
        if conv == "f" and prec is None:
            prec = 6
        if prec is not None and prec > 30:
            raise FormatError("printf precision in '%s'" % spec)
        if buf:
            out.append("".join(buf))
            buf = []
        out.append((flags, w, prec, length, conv))
    if buf:
        out.append("".join(buf))
    return out


def c_spec_text(sg, argty):
    if sg.kind == "s":
        return "%s"
    if sg.kind == "c":
        return "%c"
    if sg.kind == "f":
        return "%f" if sg.prec == 6 else "%%.%df" % sg.prec
    return (
        "%"
        + sg.flag
        + ("" if sg.width is None else str(sg.width))
        + C_CONV_FOR[argty.name]
    )


def c_escape(text, fmt):
    """Escape ``text`` for a C++ string literal (``fmt``: double '%')."""
    out = []
    for c in text:
        o = ord(c)
        if c == "\\":
            out.append("\\\\")
        elif c == '"':
            out.append('\\"')
        elif c == "\n":
            out.append("\\n")
        elif c == "\t":
            out.append("\\t")
        elif c == "%" and fmt:
            out.append("%%")
        elif 0x20 <= o <= 0x7E:
            out.append(c)
        else:
            out.append("\\%03o" % o)
    return "".join(out)


def c_unescape_literal(spelling):
    """Decode clang's JSON StringLiteral ``value`` (C++ source spelling).

    Returns the string, or raises FormatError for prefixes/encodings outside
    the subset.  Handles adjacent-literal concatenation ("a" "b").
    """
    s = spelling.strip()
    out = []
    i = 0
    n = len(s)
    while i < n:
        if s[i].isspace():
            i += 1
            continue
        if s[i] != '"':
            raise FormatError("string literal with an encoding prefix")
        i += 1
        while i < n and s[i] != '"':
            c = s[i]
            if c != "\\":
                out.append(c)
                i += 1
                continue
            i += 1
            e = s[i]
            simple = {
                "n": "\n",
                "t": "\t",
                "r": "\r",
                "\\": "\\",
                '"': '"',
                "'": "'",
                "?": "?",
                "a": "\a",
                "b": "\b",
                "f": "\f",
                "v": "\v",
            }
            if e in simple:
                out.append(simple[e])
                i += 1
            elif e in "01234567":
                j = i
                while j < n and j < i + 3 and s[j] in "01234567":
                    j += 1
                out.append(chr(int(s[i:j], 8)))
                i = j
            elif e == "x":
                j = i + 1
                while j < n and s[j] in "0123456789abcdefABCDEF":
                    j += 1
                out.append(chr(int(s[i + 1 : j], 16)))
                i = j
            else:
                raise FormatError("string escape '\\%s'" % e)
        i += 1
    return "".join(out)


# ---------------------------------------------------------------- Rust side


def rust_placeholder(sg):
    if sg.kind != "d" or sg.width is None:
        return "{}"
    return "{:" + {"": "", "-": "<", "0": "0"}[sg.flag] + str(sg.width) + "}"


def rust_escape(text, fmt):
    out = []
    for c in text:
        o = ord(c)
        if c == "\\":
            out.append("\\\\")
        elif c == '"':
            out.append('\\"')
        elif c == "\n":
            out.append("\\n")
        elif c == "\t":
            out.append("\\t")
        elif c == "\r":
            out.append("\\r")
        elif fmt and c == "{":
            out.append("{{")
        elif fmt and c == "}":
            out.append("}}")
        elif 0x20 <= o <= 0x7E:
            out.append(c)
        else:
            out.append("\\x%02x" % o)
    return "".join(out)


def parse_rust_format(text):
    """Split a print! format into str text and (flag, width) placeholders."""
    out = []
    buf = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == "{":
            if i + 1 < n and text[i + 1] == "{":
                buf.append("{")
                i += 2
                continue
            j = text.find("}", i)
            if j < 0:
                raise FormatError("unterminated `{` in print! format")
            inner = text[i + 1 : j]
            i = j + 1
            flag, width = "", None
            if inner == "":
                pass
            elif inner.startswith(":") and len(inner) > 1:
                body = inner[1:]
                if body[0] == "<":
                    flag, body = "-", body[1:]
                elif body[0] == "0" and len(body) > 1:
                    flag, body = "0", body[1:]
                if not body or body.strip(DIGITS) or body.startswith("0"):
                    raise FormatError(_PLACEHOLDER_ERR % inner)
                width = int(body)
                if not (1 <= width <= 99):
                    raise FormatError(_PLACEHOLDER_ERR % inner)
            else:
                raise FormatError(_PLACEHOLDER_ERR % inner)
            if buf:
                out.append("".join(buf))
                buf = []
            out.append((flag, width))
            continue
        if c == "}":
            if i + 1 < n and text[i + 1] == "}":
                buf.append("}")
                i += 2
                continue
            raise FormatError("unmatched `}` in print! format")
        buf.append(c)
        i += 1
    if buf:
        out.append("".join(buf))
    return out
