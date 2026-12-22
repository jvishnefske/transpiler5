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
    # FR-295.  `for (char c : s)`: the string's bytes, each as C++'s
    # (signed) char -- exact under the String ASCII invariant, like byte_at.
    # The body cannot modify `s` (typecheck's range-for alias check), so a
    # copy of the bytes is what the C++ loop reads.
    "bytes": (
        "    pub fn bytes(s: &str) -> Vec<i8> {\n"
        "        let mut out: Vec<i8> = Vec::new();\n"
        "        for b in s.as_bytes().iter() {\n"
        "            out.push(*b as i8);\n"
        "        }\n"
        "        out\n"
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
    "bytes",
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


def _scan_chars(text, i, charset):
    n = len(text)
    start = i
    while i < n and text[i] in charset:
        i += 1
    return text[start:i], i


def _validate_c_width_prec(spec, conv, width, prec):
    w = int(width) if width else None
    if w is not None and not (1 <= w <= 99):
        raise FormatError("printf width in '%s'" % spec)
    if conv == "f" and prec is None:
        prec = 6
    if prec is not None and prec > 30:
        raise FormatError("printf precision in '%s'" % spec)
    return w, prec


def _validate_c_spec(spec, flags, width, prec, length, conv):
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
    w, prec = _validate_c_width_prec(spec, conv, width, prec)
    return (flags, w, prec, length, conv)


def _parse_c_spec(text, i):
    n = len(text)
    start = i - 1
    flags, i = _scan_chars(text, i, "-0+ #'")
    width, i = _scan_chars(text, i, DIGITS)
    if i < n and text[i] == "*":
        raise FormatError("printf '*' width")
    prec = None
    if i < n and text[i] == ".":
        i += 1
        p, i = _scan_chars(text, i, DIGITS)
        if i < n and text[i] == "*":
            raise FormatError("printf '*' precision")
        prec = int(p) if p else 0
    length, i = _scan_chars(text, i, "hlLqjzt")
    if i >= n:
        raise FormatError("printf format ends inside a conversion")
    conv = text[i]
    i += 1
    spec = text[start:i]
    return _validate_c_spec(spec, flags, width, prec, length, conv), i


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
        parsed, i = _parse_c_spec(text, i)
        if buf:
            out.append("".join(buf))
            buf = []
        out.append(parsed)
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


def std_spec_text(sg, argty):
    """FR-292: the std::format replacement field printing Spec ``sg`` (an
    integer or a double) the way printf's conversion does -- the inverse of
    cxx_import's std_spec_int / std_spec_float.  The integer's width and
    flag: `{:W}` right-aligns, `{:<W}` is '-', `{:0W}` is '0'."""
    if sg.kind == "f":
        return "{:f}" if sg.prec == 6 else "{:.%df}" % sg.prec
    if sg.width is None:
        return "{}"
    flag = {"": "", "-": "<", "0": "0"}[sg.flag]
    return "{:%s%d}" % (flag, sg.width)


def std_escape(text):
    """Escape literal ``text`` for a std::format string in a C++ string
    literal: braces doubled, a byte outside printable ASCII as a delimited
    `\\x{..}` escape (C++23)."""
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
        elif c in "{}":
            out.append(c + c)
        elif 0x20 <= o <= 0x7E:
            out.append(c)
        else:
            out.append("\\x{%x}" % o)
    return "".join(out)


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


_SIMPLE_C_ESCAPES = {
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


def _decode_delimited_escape(s, i):
    """C++23 delimited escapes (P2290): ``\\x{hh..}`` and ``\\o{oo..}``;
    ``s[i]`` is the ``x`` or ``o`` and ``s[i + 1]`` the ``{``."""
    e = s[i]
    j = s.find("}", i + 2)
    digits = s[i + 2 : j] if j > 0 else ""
    alphabet = "0123456789abcdefABCDEF" if e == "x" else "01234567"
    if not digits or digits.strip(alphabet):
        raise FormatError("string escape '\\%s{'" % e)
    return chr(int(digits, 16 if e == "x" else 8)), j + 1


def _decode_c_escape(s, i):
    n = len(s)
    e = s[i]
    if e in _SIMPLE_C_ESCAPES:
        return _SIMPLE_C_ESCAPES[e], i + 1
    if e in "01234567":
        j = i
        while j < n and j < i + 3 and s[j] in "01234567":
            j += 1
        return chr(int(s[i:j], 8)), j
    if e in "xo" and i + 1 < n and s[i + 1] == "{":
        return _decode_delimited_escape(s, i)
    if e == "x":
        j = i + 1
        while j < n and s[j] in "0123456789abcdefABCDEF":
            j += 1
        return chr(int(s[i + 1 : j], 16)), j
    raise FormatError("string escape '\\%s'" % e)


def _decode_c_quoted(s, i, out):
    n = len(s)
    while i < n and s[i] != '"':
        c = s[i]
        if c != "\\":
            out.append(c)
            i += 1
            continue
        ch, i = _decode_c_escape(s, i + 1)
        out.append(ch)
    return i + 1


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
        i = _decode_c_quoted(s, i + 1, out)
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


def _parse_rust_placeholder(inner):
    if inner == "":
        return "", None
    if not (inner.startswith(":") and len(inner) > 1):
        raise FormatError(_PLACEHOLDER_ERR % inner)
    flag = ""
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
    return flag, width


def _consume_rust_open_brace(text, i, buf, out):
    if i + 1 < len(text) and text[i + 1] == "{":
        buf.append("{")
        return i + 2
    j = text.find("}", i)
    if j < 0:
        raise FormatError("unterminated `{` in print! format")
    placeholder = _parse_rust_placeholder(text[i + 1 : j])
    if buf:
        out.append("".join(buf))
        buf.clear()
    out.append(placeholder)
    return j + 1


def parse_rust_format(text):
    """Split a print! format into str text and (flag, width) placeholders."""
    out = []
    buf = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == "{":
            i = _consume_rust_open_brace(text, i, buf, out)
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


# ---------------------------------------------------------------- std::format
#
# FR-292: C++23 `std::print` / `std::println` import into the same Kernel
# `Print` as printf.  `parse_std_format` splits a std::format string
# ([format.string], C++23) into Text strings and StdField replacement fields;
# cxx_import maps each field onto a Kernel Spec only where the printf twin is
# exact for the argument's type (the same rules as the emitrust-cc lowering,
# lib/ImportC/StdFormatString.cpp) and refuses the rest.

STD_TYPES = "cdeEfFgGosxX"


class StdField:
    """One parsed replacement field: ``{arg_id:fill align sign # 0 width
    .precision type}``.  Absent parts are None (``fill`` defaults to ' ',
    the flags to False)."""

    __slots__ = (
        "arg_id",
        "fill",
        "align",
        "sign",
        "alt",
        "zero",
        "width",
        "prec",
        "type",
    )

    def __init__(self):
        self.arg_id = None
        self.fill = " "
        self.align = None
        self.sign = None
        self.alt = False
        self.zero = False
        self.width = None
        self.prec = None
        self.type = None

    def spelling(self):
        """The canonical spelling of this field (the parser's inverse)."""
        spec = ""
        if self.align is not None:
            spec += self.fill + self.align
        spec += self.sign or ""
        spec += "#" if self.alt else ""
        spec += "0" if self.zero else ""
        spec += "" if self.width is None else str(self.width)
        spec += "" if self.prec is None else "." + str(self.prec)
        spec += self.type or ""
        head = "" if self.arg_id is None else str(self.arg_id)
        return "{" + head + (":" + spec if spec else "") + "}"


class _StdCursor:
    def __init__(self, text):
        self.text = text
        self.i = 0

    def peek(self, k=0):
        j = self.i + k
        return self.text[j] if j < len(self.text) else ""

    def number(self):
        j = self.i
        while self.peek() and self.peek() in DIGITS:
            self.i += 1
        digits = self.text[j : self.i]
        if not digits:
            raise FormatError("std::format number expected")
        if len(digits) > 9:
            raise FormatError("std::format number too large")
        return int(digits)


def _std_fill_align(cur, f):
    if cur.peek(1) in ("<", ">", "^") and cur.peek(1) and cur.peek() not in "{}":
        f.fill, f.align = cur.peek(), cur.peek(1)
        cur.i += 2
    elif cur.peek() and cur.peek() in "<>^":
        f.align = cur.peek()
        cur.i += 1


def _std_flags(cur, f):
    if cur.peek() and cur.peek() in "+- ":
        f.sign = cur.peek()
        cur.i += 1
    if cur.peek() == "#":
        f.alt = True
        cur.i += 1
    if cur.peek() == "0":
        f.zero = True
        cur.i += 1


def _std_width_prec(cur, f):
    if cur.peek() == "{":
        raise FormatError("std::format width taken from an argument")
    if cur.peek() and cur.peek() in DIGITS:
        f.width = cur.number()
    if cur.peek() == ".":
        cur.i += 1
        if cur.peek() == "{":
            raise FormatError("std::format precision taken from an argument")
        f.prec = cur.number()


def _std_field(cur):
    """Parse one replacement field; the cursor is just past its `{`."""
    f = StdField()
    if cur.peek() and cur.peek() in DIGITS:
        if cur.peek() == "0" and cur.peek(1) and cur.peek(1) in DIGITS:
            raise FormatError("std::format arg-id with a leading zero")
        f.arg_id = cur.number()
    if cur.peek() == ":":
        cur.i += 1
        _std_fill_align(cur, f)
        _std_flags(cur, f)
        _std_width_prec(cur, f)
        if cur.peek() == "L":
            raise FormatError("std::format locale-specific form 'L'")
        if cur.peek() and cur.peek() != "}":
            if cur.peek() not in STD_TYPES:
                raise FormatError("std::format presentation type '%s'" % cur.peek())
            f.type = cur.peek()
            cur.i += 1
    if cur.peek() != "}":
        raise FormatError("malformed std::format replacement field")
    cur.i += 1
    return f


def parse_std_format(text):
    """Split a std::format string into Text strings and StdField fields.

    Automatic and manual numbering are resolved: every returned field has an
    integer ``arg_id``.  Raises FormatError(reason) for a malformed string or
    a form outside what any importer maps (nested width/precision, 'L', the
    a A b B p P ? types)."""
    cur = _StdCursor(text)
    out = []
    buf = []
    numbering = _StdNumbering()
    while cur.i < len(text):
        c = text[cur.i]
        cur.i += 1
        if c in "{}" and cur.peek() == c:
            buf.append(c)
            cur.i += 1
            continue
        if c == "}":
            raise FormatError("unmatched '}' in std::format string")
        if c != "{":
            buf.append(c)
            continue
        f = numbering.resolve(_std_field(cur))
        if buf:
            out.append("".join(buf))
            buf = []
        out.append(f)
    if buf:
        out.append("".join(buf))
    return out


class _StdNumbering:
    """C++'s rule: a string numbers its fields automatically or manually,
    never both."""

    def __init__(self):
        self.next = 0
        self.manual = None

    def resolve(self, f):
        is_manual = f.arg_id is not None
        if self.manual is not None and self.manual != is_manual:
            raise FormatError(
                "std::format string mixing automatic and manual argument numbering"
            )
        self.manual = is_manual
        if not is_manual:
            f.arg_id = self.next
            self.next += 1
        return f
