"""Kernel -> canonical C++23 (FR-250; FR-296 prints with C++23 std::print).

Canonical choices (the ONLY spelling the printer emits):

* `#include <print>` is the first include; a Print is `std::print(..)`, or
  `std::println(..)` when its text ends in a newline (dropped from the
  format), with `stderr` as the first argument for eprint (and then
  `<cstdio>` among the includes).  The format string is the std::format
  inverse of cxx_import's std_spec: `{}`, `{:W}` / `{:<W}` / `{:0W}` on
  integers, `{:f}` / `{:.Nf}` on double; a %c argument is a char
  (`static_cast<char>(n)` of an int); braces doubled.
* types: char, unsigned char, int, long long, unsigned, unsigned long long,
  std::size_t, double, bool, void.
* integer literals: `5`, `5LL`, `5U`, `5ULL`; an i8 literal is a char
  literal `'a'` when printable ASCII (not quote/backslash) else
  `static_cast<char>(N)`; u8 and usize literals are
  `static_cast<unsigned char>(N)` / `static_cast<std::size_t>(N)` (C++ has
  no such literal; cxx_import folds the cast back -- normal form N2).
* every Kernel Cast is `static_cast<T>(e)`; there are no implicit
  conversions in the printed program except the ones clang re-derives as
  identity (normal form N1).
* `!` on bool, `~` on integers (Kernel 'not').
* compound assignment `x op= e;`; `x += 1` of the variable's own integer
  type is spelled `++x;` (and `--x;`), the import of both `++x`/`x++`.
* parenthesization: same rule as the Rust printer (binary operands that
  are binary are parenthesized unless left operand of the same
  non-comparison operator; unary operands unless atomic).
* the counting loop: `for (T i = lo; i < hi; ++i) { .. }`.
* `int main() { ...; return 0; }`.
* a prototype is printed for every function that is called (by another
  function) before its definition.

FR-251 rows:

* includes: `<print>`, then `<string>` / `<utility>` / `<vector>` exactly
  when used (`<utility>` for std::move).
* types `std::vector<T>`, `std::string`; reference parameters
  `const T& x` / `T& x`; range-for `for (T x : v)`, `for (const T x : v)`,
  `for (const T& x : v)`, `for (T& x : v)`.
* declarations: `std::vector<T> v;` (empty literal), `std::vector<T> v =
  {a, b};`, `std::vector<T> v(n, x);`, `std::string s;`, `std::string s =
  "lit";`, otherwise `T v = e;`.  As expressions: `std::vector<T>{}`,
  `std::vector<T>{a, b}`, `std::vector<T>(n, x)`, `std::string{}`,
  `std::string("lit")`.  The value-initialized temporaries use BRACES:
  `std::vector<T>()[i]` and `(std::vector<T>())[i]` are declarator / cast
  ambiguities (a function type; a cast followed by a lambda) -- measured
  on clang 21 by the property test.
* a MOVE (a bare owned non-Copy variable in a consuming position) is
  `std::move(x)`, except `return x;` (C++17 implicit move); a Clone is the
  bare place (the copy constructor / copy assignment does it).
* `x.size()`, `x.empty()`, `v[i]`, `s[i]`, `s.substr(p, n)`,
  `std::to_string(x)`, `v.push_back(e);`, `v.pop_back();`, `x.clear();`,
  `v.resize(n, x);`, `s += t;`, `s.push_back(c);`, `++v[i];` for += 1,
  a string place (a variable, member or element) as a std::print `{}`
  argument, `x.c_str()` for any other string.

FR-261 rows (pointers): `const T*` / `T*` parameters and locals (top-level
const after the star: `T* const p`); `p[i]` (a literal index bare: `p[2]`),
`*p` for `p[0]` and `p->f` / `p->m(..)` / `p->size()` for its members
(normal form N16), `p + k`, `v.data()`, `v.data() + k`, `&x`, `this` (the
address of `*this`), `p += k;` / `++p;`.

FR-259 rows: `short` / `unsigned short` (i16 / u16; literals
`static_cast<short>(N)` / `static_cast<unsigned short>(N)`, folded back by
N2 like u8's); `c ? a : b` (a nested `?:` operand and a `?:` operand of a
unary or binary operator are parenthesized); `++x` / `x++` / `--x` / `x--`
as a value (parenthesized as a unary operand: `-(--x)` must not lex as
`---x`).  The typedef, `static` / `inline` and `auto` spellings clang reads
are normal forms N20-N22: the canonical C++ spells the builtin type, no
`static` / `inline` (an internal function is in `namespace {`), and every
declared type.

FR-257 rows (structs):

* layout: forward declarations `struct S;` (only for a struct named before
  its definition through a vector, a reference or a member-function
  signature), then every struct definition in normal-form-N15 order inside
  its namespace blocks -- data members, then member-function DECLARATIONS
  (`int get() const;`, `void add(int k);`, `static S mk(int z);`,
  `S(int a, int b);`) -- then prototypes, then every definition in item
  order, member functions OUT OF LINE (`int S::get() const {`,
  `S::S(int a, int b) : x(a), y(b) {}`) so a body may call anything.
* a struct type is bare in its own namespace, else `::a::S`; inside a
  member function every FREE function call is `::`-qualified (a member of
  the same name would hide it); `S::f(..)` / `S(..)` for static members and
  constructors.
* `self` is `*this`; a member through it is `this->f` / `this->m(..)`.
* aggregate init: `S s = {a, b};` as a declaration, `S{a, b}` elsewhere.

FR-252 rows (closures): `auto f = [k, v](int a) mutable -> int {` .. `};`
(captures by copy, or `[&acc]` by reference, in first-use order; `mutable`
exactly when a by-copy closure modifies its copy; `-> R` unless void; an
empty list `[]`), `f(a)`; a function with a callable parameter is `template
<typename F> R g(const F& f, ..)` (`F& f` for `&mut impl FnMut`), one line
(the prototype too), called `g(add, ..)`.

FR-253 rows (<algorithm> / <numeric> over whole containers, `<algorithm>`,
`<numeric>` and `<iterator>` included exactly when used):
`std::sort(v.begin(), v.end());`, `std::stable_sort(..);`, `std::reverse(..);`,
`std::fill(v.begin(), v.end(), x);`, `std::sort(v.begin(), v.end(), cmp);`,
`std::transform(v.begin(), v.end(), v.begin(), f);`, `std::transform(v.begin(),
v.end(), std::back_inserter(w), f);`, `std::for_each(v.begin(), v.end(), f);`;
values `std::find(v.begin(), v.end(), x) != v.end()` (`== v.end()` for its
negation, N26; parenthesized as an operand), `std::count(..)`,
`std::count_if(..)`, `std::any_of(..)`, `std::all_of(..)`, `std::none_of(..)`
(the negation of any_of, N25), `std::accumulate(v.begin(), v.end(), init[,
f])`, `*std::max_element(..)` / `*std::min_element(..)`, `std::max(a, b)` /
`std::min(a, b)`.  A callable argument is the closure's bare name.
"""

from . import fmt
from . import kernel as K
from . import typecheck as TC

CXX_TYPE = {
    "i8": "char",
    "u8": "unsigned char",
    "i32": "int",
    "i64": "long long",
    "u32": "unsigned",
    "u64": "unsigned long long",
    "usize": "std::size_t",
    "f64": "double",
    "bool": "bool",
    "()": "void",
    "i16": "short",
    "u16": "unsigned short",
}

CXX_BINOP = {
    "add": "+",
    "sub": "-",
    "mul": "*",
    "div": "/",
    "rem": "%",
    "band": "&",
    "bor": "|",
    "bxor": "^",
    "shl": "<<",
    "shr": ">>",
    "eq": "==",
    "ne": "!=",
    "lt": "<",
    "le": "<=",
    "gt": ">",
    "ge": ">=",
    "and": "&&",
    "or": "||",
}


class PrintError(Exception):
    pass


_CONST_PREFIX = "const "
_CONST_SUFFIX = " const"
_CANNOT_PRINT = "cannot print %r"
_CALL_FMT = "%s(%s)"
_ASSIGN_FMT = "%s = %s;"


def cxx_ty(t, ns=()):
    if isinstance(t, K.VecT):
        return "std::vector<%s>" % cxx_ty(t.elem, ns)
    if isinstance(t, K.StrT):
        return "std::string"
    if isinstance(t, K.RefT) and isinstance(t.inner, K.FnT):
        return "%sF&" % (
            "" if t.mutable else _CONST_PREFIX
        )  # FR-252: the one template parameter
    if isinstance(t, K.RefT):
        return "%s%s&" % ("" if t.mutable else _CONST_PREFIX, cxx_ty(t.inner, ns))
    if isinstance(t, K.StructT):
        return cxx_path(t.path, ns)
    if isinstance(t, K.PtrT):
        return "%s%s*" % ("" if t.mutable else _CONST_PREFIX, cxx_ty(t.inner, ns))
    return CXX_TYPE[t.name]


def cxx_path(path, ns):
    """FR-257: a struct of the SAME namespace is bare, any other is
    `::a::S` (never an enclosing-scope search, like FR-260's calls)."""
    sns, leaf = K.split_path(path)
    return leaf if sns == tuple(ns) else "::" + path


def cxx_int_lit(e):
    v = e.value
    t = e.ty.name
    if t == "i32":
        return str(v)
    if t == "i64":
        return "%dLL" % v
    if t == "u32":
        return "%dU" % v
    if t == "u64":
        return "%dULL" % v
    inner = str(v) if v <= 0x7FFFFFFF else "%dULL" % v
    if t == "usize":
        return "static_cast<std::size_t>(%s)" % inner
    if t == "u8":
        return "static_cast<unsigned char>(%s)" % inner
    if t in ("i16", "u16"):
        return "static_cast<%s>(%s)" % (CXX_TYPE[t], inner)
    if t == "i8":
        c = chr(v)
        if 0x20 <= v <= 0x7E and c not in "'\\":
            return "'%s'" % c
        return "static_cast<char>(%s)" % inner
    raise PrintError("literal of type %s" % t)


class _Printer:
    def __init__(self, program):
        self.sigs = TC.sigs_of(program)
        self.lines = []
        self.includes = set()
        self.ns = ()  # the namespace of the function being printed
        self.method = None  # FR-257: the member function being printed

    def callee(self, path):
        """FR-260: bare in the same namespace (unqualified lookup finds the
        innermost declaration first, and a prototype always precedes the
        use), otherwise global-qualified `::a::b::f` -- which never searches
        enclosing scopes and suppresses argument-dependent lookup."""
        if TC.recv_of(self.sigs).get(path):
            # FR-257: `S::f(..)` (a constructor call is `S(..)`)
            sp, leaf = path.rsplit("::", 1)
            head = cxx_path(sp, self.ns)
            return head if TC.recv_of(self.sigs)[path] == "ctor" else head + "::" + leaf
        ns, leaf = K.split_path(path)
        if ns == self.ns and self.method is None:
            # (inside a member function a member of the same name would
            # hide it, so there every free function is `::`-qualified)
            return leaf
        return "::" + path

    def ty(self, e, scope):
        return TC.type_of(e, scope, self.sigs)

    def note_ty(self, t):
        if isinstance(t, (K.RefT, K.PtrT)):
            t = t.inner
        if isinstance(t, K.VecT):
            self.includes.add("vector")
            self.note_ty(t.elem)
        elif isinstance(t, K.StrT):
            self.includes.add("string")

    def tyname(self, t):
        self.note_ty(t)
        return cxx_ty(t, self.ns)

    def is_deref(self, e, scope):
        """FR-261: Index(p, 0usize) on a pointer variable -- printed `*p`
        (normal form N16), a member of it `p->f`."""
        return (
            isinstance(e, K.Index)
            and e.index == K.IntLit(0, K.USIZE)
            and scope is not None
            and isinstance(self.ty(e.base, scope), K.PtrT)
        )

    def atomic(self, e, scope=None):
        if isinstance(e, K.Var) and e.name == "self":
            return False
        if self.is_deref(e, scope):
            return False
        if isinstance(e, K.Alg):
            return e.op not in (
                "contains",
                "max_element",
                "min_element",
            )  # `.. != v.end()`, `*std::..`
        if self.alg_not(e):
            return e.operand.op == "any_of"  # `std::none_of(..)`
        return isinstance(
            e,
            (
                K.IntLit,
                K.FloatLit,
                K.BoolLit,
                K.Var,
                K.ConstRef,
                K.Call,
                K.ClosureCall,
                K.Cast,
                K.StrLit,
                K.Index,
                K.ByteAt,
                K.Len,
                K.IsEmpty,
                K.VecLit,
                K.VecFill,
                K.StrNew,
                K.StrFrom,
                K.Substr,
                K.ToStr,
                K.Clone,
                K.Field,
                K.StructLit,
                K.MethodCall,
                K.MinMax,
            ),
        )

    @staticmethod
    def alg_not(e):
        """FR-253: Unary('not', contains / any_of) -- `std::find(..) ==
        v.end()` / `std::none_of(..)` (N25/N26)."""
        return (
            isinstance(e, K.Unary)
            and e.op == "not"
            and isinstance(e.operand, K.Alg)
            and e.operand.op in ("contains", "any_of")
        )

    def range_(self, base, scope):
        m = self.member(base, scope)
        return "%sbegin(), %send()" % (m, m)

    def alg(self, e, scope, negated=False):
        """An FR-253 algorithm value (``negated``: its N25/N26 negation)."""
        r = self.range_(e.src, scope)
        if e.op == "accumulate":
            self.includes.add("numeric")
        else:
            self.includes.add("algorithm")
        a = [self.expr(x, scope) for x in e.args]
        if e.op == "contains":
            return "std::find(%s, %s) %s %send()" % (
                r,
                a[0],
                "==" if negated else "!=",
                self.member(e.src, scope),
            )
        if e.op in ("max_element", "min_element"):
            return "*std::%s(%s)" % (e.op, r)
        name = "none_of" if negated else e.op
        return "std::%s(%s)" % (name, ", ".join([r] + a))

    def recv(self, e, scope):
        s = self.expr(e, scope)
        return s if self.atomic(e, scope) else "(" + s + ")"

    def consume(self, e, scope, is_return=False):
        """A consuming position: a bare owned non-Copy variable MOVES."""
        if isinstance(e, K.Var) and not is_return:
            v = scope.lookup(e.name)
            if v is not None and K.is_owned_nc(v[0]):
                self.includes.add("utility")
                return "std::move(%s)" % e.name
        return self.expr(e, scope)

    def member(self, base, scope):
        """`this->` for `self`, otherwise `base.`."""
        if isinstance(base, K.Var) and base.name == "self":
            return "this->"
        if self.is_deref(base, scope):
            return self.expr(base.base, scope) + "->"
        return self.recv(base, scope) + "."

    def offset_index(self, e, scope):
        """FR-261: a pointer index / offset (usize in the Kernel).  A literal
        is printed as a plain int literal -- C++ pointer arithmetic takes
        any integer, and cxx_import reads a non-negative int literal back as
        the usize one (N19)."""
        if isinstance(e, K.IntLit) and e.ty == K.USIZE and e.value <= 0x7FFFFFFF:
            return str(e.value)
        return self.expr(e, scope)

    def _nc_method_call(self, e, scope):
        rt = self.ty(e.recv, scope)
        sig = self.sigs[TC.method_path(rt.path, e.name)]
        return "%s%s(%s)" % (
            self.member(e.recv, scope),
            e.name,
            self.args(sig[0], e.args, scope),
        )

    def _nc_index(self, e, scope):
        if isinstance(self.ty(e.base, scope), K.PtrT):
            if self.is_deref(e, scope):
                return "*" + self.expr(e.base, scope)
            return "%s[%s]" % (
                self.expr(e.base, scope),
                self.offset_index(e.index, scope),
            )
        return self._nc_byte_at(e, scope)

    def _nc_byte_at(self, e, scope):
        return "%s[%s]" % (self.recv(e.base, scope), self.expr(e.index, scope))

    def _nc_offset(self, e, scope):
        if isinstance(self.ty(e.base, scope), K.PtrT):
            head = self.expr(e.base, scope)
        else:
            head = self.member(e.base, scope) + "data()"
        if e.start is None:
            return head
        st = self.offset_index(e.start, scope)
        return "%s + %s" % (
            head,
            "(" + st + ")" if isinstance(e.start, K.Binary) else st,
        )

    def _nc_addr_of(self, e, scope):
        if isinstance(e.place, K.Var) and e.place.name == "self":
            return "this"
        return "&" + self.expr(e.place, scope)

    def _nc_vec_lit(self, e, scope):
        t = self.tyname(K.VecT(e.elem))
        if not e.elems:
            return t + "{}"
        return "%s{%s}" % (t, ", ".join(self.expr(x, scope) for x in e.elems))

    def _nc_vec_fill(self, e, scope):
        t = self.tyname(self.ty(e, scope))
        return "%s(%s, %s)" % (
            t,
            self.expr(e.count, scope),
            self.expr(e.value, scope),
        )

    def _nc_str_new(self, e, scope):
        self.includes.add("string")
        return "std::string{}"

    def _nc_str_from(self, e, scope):
        self.includes.add("string")
        return 'std::string("%s")' % fmt.c_escape(e.value, False)

    def _nc_substr(self, e, scope):
        args = self.expr(e.pos, scope)
        if e.count is not None:
            args += ", " + self.expr(e.count, scope)
        return "%ssubstr(%s)" % (self.member(e.base, scope), args)

    def _nc_to_str(self, e, scope):
        self.includes.add("string")
        return "std::to_string(%s)" % self.expr(e.operand, scope)

    def _nc_struct_lit(self, e, scope):
        return "%s{%s}" % (cxx_path(e.path, self.ns), self.struct_values(e, scope))

    def nc_expr(self, e, scope):
        h = _NC_HANDLERS.get(type(e))
        if h is None:
            raise PrintError(_CANNOT_PRINT % (e,))
        return h(self, e, scope)

    def _x_const_ref(self, e, scope):
        # FR-277: like a callee -- bare in its own namespace (the checker
        # refuses a local of its name there), else `::`-qualified; inside
        # a member function a data member could hide it
        ns, leaf = K.split_path(e.path)
        return leaf if ns == self.ns and self.method is None else "::" + e.path

    def _x_call(self, e, scope):
        ptys = self.sigs[e.name][0]
        return _CALL_FMT % (self.callee(e.name), self.args(ptys, e.args, scope))

    def _x_closure_call(self, e, scope):
        return _CALL_FMT % (e.name, ", ".join(self.expr(a, scope) for a in e.args))

    def _x_cast(self, e, scope):
        return "static_cast<%s>(%s)" % (
            CXX_TYPE[e.ty.name],
            self.expr(e.operand, scope),
        )

    def _x_cond(self, e, scope):
        def arm(x):
            s = self.expr(x, scope)
            return "(" + s + ")" if isinstance(x, K.Cond) else s

        return "%s ? %s : %s" % (arm(e.cond), arm(e.then), arm(e.els))

    def _x_incdec(self, e, scope):
        sym = "++" if e.op == "add" else "--"
        return e.var.name + sym if e.post else sym + e.var.name

    def _x_alg(self, e, scope):
        return self.alg(e, scope)

    def _x_minmax(self, e, scope):
        self.includes.add("algorithm")
        return "std::%s(%s, %s)" % (
            e.op,
            self.expr(e.lhs, scope),
            self.expr(e.rhs, scope),
        )

    def _x_unary(self, e, scope):
        if self.alg_not(e):
            return self.alg(e.operand, scope, negated=True)
        t = self.ty(e.operand, scope)
        if e.op == "neg":
            sym = "-"
        else:
            sym = "!" if t == K.BOOL else "~"
        inner = self.expr(e.operand, scope)
        return sym + ("(" + inner + ")" if not self.atomic(e.operand, scope) else inner)

    def _x_binary(self, e, scope):
        consume = e.op == "add" and self.ty(e.lhs, scope) == K.STRING
        return "%s %s %s" % (
            self.operand(e, e.lhs, scope, True, consume),
            CXX_BINOP[e.op],
            self.operand(e, e.rhs, scope, False),
        )

    def expr(self, e, scope):
        h = _EXPR_HANDLERS.get(type(e))
        if h is None:
            if type(e) in _NC_HANDLERS:
                return self.nc_expr(e, scope)
            raise PrintError(_CANNOT_PRINT % (e,))
        return h(self, e, scope)

    def args(self, ptys, args, scope):
        return ", ".join(
            self.expr(a, scope) if isinstance(pt, K.RefT) else self.consume(a, scope)
            for pt, a in zip(ptys, args)
        )

    def struct_values(self, e, scope):
        return ", ".join(self.consume(v, scope) for v in e.values)

    def operand(self, parent, child, scope, is_lhs, consume=False):
        s = self.consume(child, scope) if consume else self.expr(child, scope)
        if (
            isinstance(child, K.Cond)
            or (isinstance(child, K.Alg) and child.op == "contains")
            or (self.alg_not(child) and child.operand.op == "contains")
        ):
            return (
                "(" + s + ")"
            )  # (FR-253: `std::find(..) != v.end()` is an equality expression)
        if isinstance(child, K.Binary):
            same = child.op == parent.op and is_lhs and parent.op not in K.CMP_OPS
            return s if same else "(" + s + ")"
        return s

    def emit(self, depth, text):
        self.lines.append("    " * depth + text)

    def block_body(self, b, scope, depth, same=False):
        inner = scope if same else scope.child()
        for s in b.stmts:
            self.stmt(s, inner, depth)

    def _s_block(self, s, scope, d):
        self.emit(d, "{")
        self.block_body(s, scope, d + 1)
        self.emit(d, "}")

    def _s_closure(self, s, scope, d):
        # FR-252: `auto f = [k, v](int a) mutable -> int {` .. `};`
        caps = ", ".join(("" if s.move else "&") + c for c in K.closure_captures(s))
        ps = ", ".join(
            "%s%s %s" % ("" if p.mutable else _CONST_PREFIX, self.tyname(p.ty), p.name)
            for p in s.params
        )
        mutable = " mutable" if s.move and s.name in self.fnmut else ""
        ret = "" if s.ret == K.UNIT else " -> " + self.tyname(s.ret)
        self.emit(d, "auto %s = [%s](%s)%s%s {" % (s.name, caps, ps, mutable, ret))
        inner = scope.child()
        for p in s.params:
            inner.declare(p.name, p.ty, p.mutable)
        self.block_body(s.body, inner, d + 1, same=True)
        self.emit(d, "};")
        scope.declare(s.name, K.FnT(tuple(p.ty for p in s.params), s.ret), True)

    def _let_head(self, s):
        if isinstance(s.ty, K.PtrT):
            # FR-261: top-level const follows the pointer (`T* const q`)
            return "%s%s %s" % (
                self.tyname(s.ty),
                "" if s.mutable else _CONST_SUFFIX,
                s.name,
            )
        return "%s%s %s" % (
            "" if s.mutable else _CONST_PREFIX,
            self.tyname(s.ty),
            s.name,
        )

    def _let_text(self, head, i, scope):
        if isinstance(i, K.VecLit) and not i.elems or isinstance(i, K.StrNew):
            return head + ";"
        if isinstance(i, K.VecLit):
            return "%s = {%s};" % (
                head,
                ", ".join(self.expr(x, scope) for x in i.elems),
            )
        if isinstance(i, K.VecFill):
            return "%s(%s, %s);" % (
                head,
                self.expr(i.count, scope),
                self.expr(i.value, scope),
            )
        if isinstance(i, K.StrFrom):
            return '%s = "%s";' % (head, fmt.c_escape(i.value, False))
        if isinstance(i, K.StructLit):
            return "%s = {%s};" % (head, self.struct_values(i, scope))
        return _ASSIGN_FMT % (head, self.consume(i, scope))

    def _s_let(self, s, scope, d):
        self.emit(d, self._let_text(self._let_head(s), s.init, scope))
        scope.declare(s.name, s.ty, s.mutable)

    def _s_assign(self, s, scope, d):
        self.emit(
            d,
            _ASSIGN_FMT
            % (
                "*this" if s.name == "self" else s.name,
                self.consume(s.value, scope),
            ),
        )

    @staticmethod
    def _is_unit_step(s, v, t):
        return (
            s.op in ("add", "sub")
            and isinstance(v, K.IntLit)
            and v.value == 1
            and v.ty == t
            and t in K.ARITH_INT
        )

    def _s_compound_assign(self, s, scope, d):
        t = K.deref(scope.lookup(s.name)[0])
        v = s.value
        if isinstance(t, K.PtrT):
            # FR-261: a forward re-slice `p += k;` / `++p;`
            if v == K.IntLit(1, K.USIZE):
                self.emit(d, "++%s;" % s.name)
            else:
                self.emit(d, "%s += %s;" % (s.name, self.offset_index(v, scope)))
        elif self._is_unit_step(s, v, t):
            self.emit(d, "%s%s;" % ("++" if s.op == "add" else "--", s.name))
        else:
            self.emit(d, "%s %s= %s;" % (s.name, CXX_BINOP[s.op], self.expr(v, scope)))

    def _s_store(self, s, scope, d):
        self.emit(
            d,
            _ASSIGN_FMT % (self.expr(s.target, scope), self.consume(s.value, scope)),
        )

    def _s_compound_store(self, s, scope, d):
        t = self.ty(s.target, scope)
        v = s.value
        tgt = self.expr(s.target, scope)
        if self._is_unit_step(s, v, t):
            self.emit(d, "%s%s;" % ("++" if s.op == "add" else "--", tgt))
        else:
            self.emit(d, "%s %s= %s;" % (tgt, CXX_BINOP[s.op], self.expr(v, scope)))

    def _s_push(self, s, scope, d):
        self.emit(
            d,
            "%spush_back(%s);"
            % (self.member(s.target, scope), self.consume(s.value, scope)),
        )

    def _s_pop(self, s, scope, d):
        self.emit(d, "%spop_back();" % self.member(s.target, scope))

    def _s_clear(self, s, scope, d):
        self.emit(d, "%sclear();" % self.member(s.target, scope))

    def _s_resize(self, s, scope, d):
        self.emit(
            d,
            "%sresize(%s, %s);"
            % (
                self.member(s.target, scope),
                self.expr(s.count, scope),
                self.expr(s.value, scope),
            ),
        )

    def _s_push_str(self, s, scope, d):
        self.emit(
            d, "%s += %s;" % (self.expr(s.target, scope), self.expr(s.value, scope))
        )

    def _s_push_byte(self, s, scope, d):
        self.emit(
            d,
            "%spush_back(%s);"
            % (self.member(s.target, scope), self.expr(s.value, scope)),
        )

    def _s_alg_stmt(self, s, scope, d):
        self.includes.add("algorithm")
        name = {"sort_by": "sort", "extend_map": "transform"}.get(s.op, s.op)
        parts = [
            self.range_(
                s.src if s.target is None or s.op == "extend_map" else s.target,
                scope,
            )
        ]
        if s.op == "transform":
            parts.append(self.member(s.target, scope) + "begin()")
        elif s.op == "extend_map":
            self.includes.add("iterator")
            parts.append("std::back_inserter(%s)" % self.expr(s.target, scope))
        parts += [self.expr(a, scope) for a in s.args]
        self.emit(d, "std::%s(%s);" % (name, ", ".join(parts)))

    def _s_for_each(self, s, scope, d):
        t = self.ty(s.iterable, scope)
        elem = K.foreach_elem(t)  # FR-295: a std::string's char
        el = self.tyname(elem)
        if s.mode == "copy":
            decl = "%s%s %s" % ("" if s.mutable else _CONST_PREFIX, el, s.var)
            vt, vm = elem, s.mutable
        else:
            decl = "%s%s& %s" % (
                _CONST_PREFIX if s.mode == "ref" else "",
                el,
                s.var,
            )
            vt, vm = K.RefT(t.elem, s.mode == "mut"), False
        self.emit(d, "for (%s : %s) {" % (decl, self.expr(s.iterable, scope)))
        inner = scope.child()
        inner.declare(s.var, vt, vm)
        self.block_body(s.body, inner, d + 1, same=True)
        self.emit(d, "}")

    def _s_expr_stmt(self, s, scope, d):
        self.emit(d, self.expr(s.expr, scope) + ";")

    def _print_seg(self, sg, scope):
        """(std::format text, argument or None) for one Print segment."""
        if isinstance(sg, K.Text):
            return fmt.std_escape(sg.text), None
        if sg.kind == "s":
            if isinstance(sg.arg, K.StrLit):
                return "{}", self.expr(sg.arg, scope)
            if self.is_place(sg.arg):
                return "{}", self.expr(sg.arg, scope)
            return "{}", self.member(sg.arg, scope) + "c_str()"
        argty = self.ty(sg.arg, scope)
        if sg.kind == "c":
            # std::format prints a char as a character; the Kernel's %c
            # argument is the promoted int (import folds the char back)
            if (
                isinstance(sg.arg, K.Cast)
                and sg.arg.ty == K.I32
                and self.ty(sg.arg.operand, scope) == K.I8
            ):
                return "{}", self.expr(sg.arg.operand, scope)
            return "{}", "static_cast<char>(%s)" % self.expr(sg.arg, scope)
        text = fmt.std_spec_text(sg, argty)
        return text, self.expr(sg.arg, scope)

    def is_place(self, e):
        """A named object std::format can take by reference: a variable,
        a member, an element (never a temporary)."""
        while isinstance(e, (K.Field, K.Index)):
            e = e.base
        return isinstance(e, K.Var) and e.name != "self"

    def _s_print(self, s, scope, d):
        """C++23 `std::print` / `std::println` (FR-292); a trailing newline
        is println's, stderr is the first argument."""
        text = []
        args = []
        for sg in s.segs:
            t, a = self._print_seg(sg, scope)
            text.append(t)
            if a is not None:
                args.append(a)
        body = "".join(text)
        name = "print"
        if body.endswith("\\n"):
            name, body = "println", body[: -len("\\n")]
        if s.err:
            self.includes.add("cstdio")
        self.emit(
            d,
            'std::%s(%s"%s"%s);'
            % (
                name,
                "stderr, " if s.err else "",
                body,
                "".join(", " + a for a in args),
            ),
        )

    def _s_if(self, s, scope, d):
        self.emit(d, "if (%s) {" % self.expr(s.cond, scope))
        self.block_body(s.then, scope, d + 1)
        self.else_part(s.els, scope, d)

    def _s_while(self, s, scope, d):
        self.emit(d, "while (%s) {" % self.expr(s.cond, scope))
        self.block_body(s.body, scope, d + 1)
        self.emit(d, "}")

    def _s_for(self, s, scope, d):
        t = self.ty(s.lo, scope)
        self.emit(
            d,
            "for (%s %s = %s; %s < %s; ++%s) {"
            % (
                CXX_TYPE[t.name],
                s.var,
                self.expr(s.lo, scope),
                s.var,
                self.expr(s.hi, scope),
                s.var,
            ),
        )
        inner = scope.child()
        inner.declare(s.var, t, True)
        self.block_body(s.body, inner, d + 1, same=True)
        self.emit(d, "}")

    def _s_break(self, s, scope, d):
        self.emit(d, "break;")

    def _s_continue(self, s, scope, d):
        self.emit(d, "continue;")

    def _s_return(self, s, scope, d):
        if s.value is None:
            self.emit(d, "return;")
        else:
            self.emit(d, "return %s;" % self.consume(s.value, scope, is_return=True))

    def stmt(self, s, scope, d):
        h = _STMT_HANDLERS.get(type(s))
        if h is None:
            raise PrintError(_CANNOT_PRINT % (s,))
        h(self, s, scope, d)

    def else_part(self, e, scope, d):
        if e is None:
            self.emit(d, "}")
            return
        if len(e.stmts) == 1 and isinstance(e.stmts[0], K.If):
            s = e.stmts[0]
            inner = scope.child()
            self.emit(d, "} else if (%s) {" % self.expr(s.cond, inner))
            self.block_body(s.then, inner, d + 1)
            self.else_part(s.els, inner, d)
            return
        self.emit(d, "} else {")
        self.block_body(e, scope, d + 1)
        self.emit(d, "}")

    def params(self, f):
        scope = TC.Scope()
        if f.recv in ("ref", "mut"):
            scope.declare(
                "self",
                K.RefT(K.StructT(K.path_of(f.ns, f.owner)), f.recv == "mut"),
                False,
            )
        ps = []
        for p in f.params:
            if isinstance(p.ty, K.RefT):
                ps.append("%s %s" % (self.tyname(p.ty), p.name))
            elif isinstance(p.ty, K.PtrT):
                ps.append(
                    "%s%s %s"
                    % (self.tyname(p.ty), "" if p.mutable else _CONST_SUFFIX, p.name)
                )
            else:
                ps.append(
                    "%s%s %s"
                    % ("" if p.mutable else _CONST_PREFIX, self.tyname(p.ty), p.name)
                )
            scope.declare(p.name, p.ty, p.mutable)
        return ", ".join(ps), scope

    def signature(self, f, in_class=False):
        """The declarator of ``f``.  FR-257: a member function is declared
        in its class (`int get() const;`, `static S mk(int z);`, `S(int a);`)
        and defined out of line (`int S::get() const {`, `S::S(int a) : ..`)."""
        ps, scope = self.params(f)
        if f.path == "main":
            return "int main()", scope
        if any(
            isinstance(p.ty, K.RefT) and isinstance(p.ty.inner, K.FnT) for p in f.params
        ):
            # FR-252: one callable parameter, the template's only parameter F
            return "template <typename F> %s %s(%s)" % (
                self.tyname(f.ret),
                f.name,
                ps,
            ), scope
        if f.recv == "ctor":
            return (
                _CALL_FMT % (f.owner, ps)
                if in_class
                else "%s::%s(%s)" % (f.owner, f.owner, ps)
            ), scope
        name = f.name if not f.owner or in_class else "%s::%s" % (f.owner, f.name)
        head = "%s %s(%s)" % (self.tyname(f.ret), name, ps)
        if f.recv == "static" and in_class:
            head = "static " + head
        if f.recv == "ref":
            head += _CONST_SUFFIX
        return head, scope

    def func(self, f):
        sig, scope = self.signature(f)
        self.fnmut = TC.closure_info(f.body, self.sigs)[1]
        self.method = f if f.owner else None
        try:
            if f.recv == "ctor":
                lit = f.body.stmts[0].value
                sd = TC.structs_of(self.sigs)[lit.path]
                inits = ", ".join(
                    _CALL_FMT % (fd.name, self.consume(v, scope))
                    for fd, v in zip(sd.fields, lit.values)
                )
                self.emit(0, "%s%s {}" % (sig, " : " + inits if inits else ""))
                return
            self.emit(0, sig + " {")
            self.block_body(f.body, scope, 1, same=True)
            if f.path == "main":
                self.emit(1, "return 0;")
            self.emit(0, "}")
        finally:
            self.method = None

    def struct(self, sd):
        """`struct S {` data members, then member-function declarations `};`"""
        self.emit(0, "struct %s {" % sd.name)
        for fd in sd.fields:
            self.emit(1, "%s %s;" % (self.tyname(fd.ty), fd.name))
        for m in sd.methods:
            self.emit(1, self.signature(m, in_class=True)[0] + ";")
        self.emit(0, "};")


_NC_HANDLERS = {
    K.Clone: lambda self, e, scope: self.expr(e.operand, scope),
    K.Field: lambda self, e, scope: self.member(e.base, scope) + e.name,
    K.StructLit: _Printer._nc_struct_lit,
    K.MethodCall: _Printer._nc_method_call,
    K.Index: _Printer._nc_index,
    K.ByteAt: _Printer._nc_byte_at,
    K.Offset: _Printer._nc_offset,
    K.AddrOf: _Printer._nc_addr_of,
    K.Len: lambda self, e, scope: self.member(e.base, scope) + "size()",
    K.IsEmpty: lambda self, e, scope: self.member(e.base, scope) + "empty()",
    K.VecLit: _Printer._nc_vec_lit,
    K.VecFill: _Printer._nc_vec_fill,
    K.StrNew: _Printer._nc_str_new,
    K.StrFrom: _Printer._nc_str_from,
    K.Substr: _Printer._nc_substr,
    K.ToStr: _Printer._nc_to_str,
}

_EXPR_HANDLERS = {
    K.IntLit: lambda self, e, scope: cxx_int_lit(e),
    K.FloatLit: lambda self, e, scope: e.text,
    K.BoolLit: lambda self, e, scope: "true" if e.value else "false",
    K.StrLit: lambda self, e, scope: '"' + fmt.c_escape(e.value, False) + '"',
    K.Var: lambda self, e, scope: "*this" if e.name == "self" else e.name,
    K.ConstRef: _Printer._x_const_ref,
    K.Call: _Printer._x_call,
    K.ClosureCall: _Printer._x_closure_call,
    K.Cast: _Printer._x_cast,
    K.Cond: _Printer._x_cond,
    K.IncDec: _Printer._x_incdec,
    K.Alg: _Printer._x_alg,
    K.MinMax: _Printer._x_minmax,
    K.Unary: _Printer._x_unary,
    K.Binary: _Printer._x_binary,
    **{t: _Printer.nc_expr for t in _NC_HANDLERS},
}

_STMT_HANDLERS = {
    K.Block: _Printer._s_block,
    K.Closure: _Printer._s_closure,
    K.Let: _Printer._s_let,
    K.Assign: _Printer._s_assign,
    K.CompoundAssign: _Printer._s_compound_assign,
    K.Store: _Printer._s_store,
    K.CompoundStore: _Printer._s_compound_store,
    K.Push: _Printer._s_push,
    K.Pop: _Printer._s_pop,
    K.Clear: _Printer._s_clear,
    K.Resize: _Printer._s_resize,
    K.PushStr: _Printer._s_push_str,
    K.PushByte: _Printer._s_push_byte,
    K.AlgStmt: _Printer._s_alg_stmt,
    K.ForEach: _Printer._s_for_each,
    K.ExprStmt: _Printer._s_expr_stmt,
    K.Print: _Printer._s_print,
    K.If: _Printer._s_if,
    K.While: _Printer._s_while,
    K.For: _Printer._s_for,
    K.Break: _Printer._s_break,
    K.Continue: _Printer._s_continue,
    K.Return: _Printer._s_return,
}


def definitions(program):
    """FR-257: the C++ definition sequence -- free functions, and in a
    StructDef's place its member functions (defined out of line)."""
    return program.all_funcs()


def needs_prototype(program):
    """Free functions called (by any definition, member functions too)
    before their own definition.  A member function never needs one: its
    class declares it."""
    defs = definitions(program)
    index = {f.path: i for i, f in enumerate(defs) if not f.owner}
    need = set()
    for i, f in enumerate(defs):
        for n in K.walk(f.body):
            if isinstance(n, K.Call) and n.name in index and index[n.name] > i:
                need.add(n.name)
    return [f for f in program.funcs() if f.path in need]


def struct_mentions(sd):
    """Struct paths a definition of ``sd`` names: data member and member-
    function signature types (by value, in a vector, or by reference)."""
    out = []

    def add(t):
        while isinstance(t, (K.VecT, K.RefT, K.PtrT)):
            t = t.elem if isinstance(t, K.VecT) else t.inner
        if isinstance(t, K.StructT) and t.path != sd.path and t.path not in out:
            out.append(t.path)

    for fd in sd.fields:
        add(fd.ty)
    for m in sd.methods:
        for p in m.params:
            add(p.ty)
        add(m.ret)
    return out


def forward_decls(structs):
    """The structs that need a forward declaration `struct S;`: those named
    by a struct printed before them (only through a vector, a reference or
    a member-function signature -- a by-value data member forces the
    contained struct earlier, normal form N15)."""
    pos = {sd.path: i for i, sd in enumerate(structs)}
    need = set()
    for i, sd in enumerate(structs):
        for p in struct_mentions(sd):
            if pos.get(p, -1) > i:
                need.add(p)
    return [sd for sd in structs if sd.path in need]


def _block_path(f):
    """The C++ block nesting of ``f``: its namespaces, then '' (an anonymous
    namespace) when it is internal."""
    return f.ns + (("",) if f.internal else ())


def _close_comment(name):
    return "}  // namespace" + (" " + name if name else "")


def _retarget_blocks(open_, want, line):
    """Close / open namespace blocks so the open path becomes ``want``."""
    common = 0
    while common < min(len(open_), len(want)) and open_[common] == want[common]:
        common += 1
    while len(open_) > common:
        line(_close_comment(open_[-1]))
        open_ = open_[:-1]
    while len(open_) < len(want):
        name = want[len(open_)]
        line("namespace %s{" % (name + " " if name else ""))
        open_ = open_ + (name,)
    return open_


def emit_nested(p, funcs, body, spaced):
    """Print ``funcs`` (in N13 order) opening and closing namespace blocks
    as the block path changes.  ``spaced``: a blank line around every item
    and block edge (definitions); none (prototypes)."""
    open_ = ()

    def line(text):
        if spaced and p.lines and p.lines[-1] != "":
            p.lines.append("")
        p.lines.append(text)

    for f in funcs:
        open_ = _retarget_blocks(open_, _block_path(f), line)
        p.ns = f.ns
        if spaced and p.lines and p.lines[-1] != "":
            p.lines.append("")
        body(f)
    while open_:
        line(_close_comment(open_[-1]))
        open_ = open_[:-1]


def cxx_print(program):
    """Canonical C++23 source for a residual-free, well-formed program."""
    if K.residuals(program, include_cascade=True):
        raise PrintError("program has residuals")
    errs = TC.check(program)
    if errs:
        loc, msg = errs[0]
        raise PrintError("ill-formed kernel at %s: %s" % (loc, msg))
    p = _Printer(program)
    structs = TC.struct_order(program.structs())  # N15: C++ defines before use
    fwd = forward_decls(structs)
    if fwd:
        p.lines.append("")
        emit_nested(p, fwd, lambda sd: p.emit(0, "struct %s;" % sd.name), spaced=False)
    if structs:
        p.lines.append("")
        emit_nested(p, structs, p.struct, spaced=True)
    consts = program.consts()  # FR-277: after the structs, before every function
    if consts:
        p.lines.append("")

        def const_(c):
            p.emit(
                0,
                "const %s %s = %s;"
                % (CXX_TYPE[c.ty.name], c.name, p.expr(c.value, TC.Scope())),
            )

        emit_nested(p, consts, const_, spaced=False)
    protos = needs_prototype(program)
    if protos:
        p.lines.append("")
        emit_nested(
            p, protos, lambda f: p.emit(0, p.signature(f)[0] + ";"), spaced=False
        )
    defs = definitions(program)
    if defs:
        p.lines.append("")
    emit_nested(p, defs, p.func, spaced=True)
    head = ["#include <print>"] + ["#include <%s>" % h for h in sorted(p.includes)]
    return "\n".join(head + p.lines) + "\n"
