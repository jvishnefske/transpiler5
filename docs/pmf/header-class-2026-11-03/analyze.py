import importlib.util
import json
import re
import sys
import collections
import os

sys.path.insert(
    0,
    os.path.join(
        os.path.dirname(
            os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
        ),
        "scripts",
    ),
)
from _safe_paths import checked_path

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from _spike_paths import FRONT_HEAD, HC_WORKTREE, SPIKE_ROOT

R = json.load(open(checked_path(sys.argv[1])))
B = json.load(open(FRONT_HEAD / "frontier-2026-11-03-4f2a2f5-normalize.json"))[
    "frontier"
]["records"]
TARGET_TAGS = {"member function", "CXXConstructorDecl", "CXXDestructorDecl"}
targets = set()
for mod, tus in B.items():
    for tu in tus:
        D = tu["diags"]
        occ = collections.Counter()
        for f in tu["functions"]:
            key = (f["name"], f["kind"])
            i = occ[key]
            occ[key] += 1
            tags = {D[j]["tag"] for j in f["diags"]} | {
                D[j]["tag"] for j in f.get("container_diags", [])
            }
            if tags and tags <= TARGET_TAGS:
                targets.add((tu["path"].split("fsrc/")[1], f["name"], f["kind"], i))


_CROW_EXACT = {
    "private or protected member": "C:private",
    "default member initializer": "C:NSDMI",
    "const data member": "C:const-field",
    "static data member": "C:static-data-member",
    "nested class": "C:nested-class",
    "enum inside a class": "C:enum-in-class",
    "user-declared destructor": "C:destructor",
    "overloaded constructor": "C:ctor-overload/copy",
    "user-declared copy or move constructor": "C:ctor-overload/copy",
    "member function declared but not defined": "C:method-defined-in-another-TU",
}


def _crow_data_member(raw_type):
    t = re.sub(r"\s*const$", "", raw_type)
    if t.split("::")[-1] in ENUMS:
        return "C:enum-field"
    if re.search(r"\[\d+\]$", t):
        return "C:array-field"
    if t.endswith("*"):
        return "C:pointer-field"
    for substr, label in (
        ("unique_ptr", "C:unique_ptr-field"),
        ("std::map", "C:map-field"),
        ("std::vector", "C:vector<non-kernel>-field"),
    ):
        if substr in t:
            return label
    return "C:field-of-unimported-class"


def crow(msg):
    """class-level row (header)"""
    m = msg.replace("unsupported: ", "")
    if m.startswith(("struct with members outside", "use of a rejected data member")):
        return None
    if m in _CROW_EXACT:
        return _CROW_EXACT[m]
    if m.startswith("class with a base class"):
        return "C:inheritance"
    mm = re.match(r"data member of type '(.*)'", m)
    if mm:
        return _crow_data_member(mm.group(1))
    if "whose body is not a member-initializer" in m or "constructor whose body" in m:
        return "C:ctor-body(inline)"
    if m.startswith("enumerator"):
        return "C:enum-in-class"
    if "expression statement that is not a call" in m or "may reach its end" in m:
        return None  # instrument artifact
    return "C:inline-body:" + census_tag(m)


sys.path.insert(0, str(SPIKE_ROOT / "hc"))

spec = importlib.util.spec_from_file_location(
    "census", HC_WORKTREE / "scripts" / "bx-census.py"
)
census = importlib.util.module_from_spec(spec)
spec.loader.exec_module(census)


def census_tag(m):
    return census.classify(m)[0]


_OROW_EXACT = {
    "member access": "B:member access (base of an unimported/rejected class)",
    "delegating or base-class constructor initializer": "C:inheritance",
    "array subscript": "B:array-subscript",
}


def _is_orow_ignored(m, kind):
    if kind in ("CXXConstructorDecl",) and (
        "expression statement that is not a call" in m or "may reach its end" in m
    ):
        return True  # instrument artifact
    if kind == "CXXDestructorDecl" and (
        m.startswith("identifier '~") or m == "exception specification"
    ):
        return True  # instrument artifact (dtor imported as a method)
    return (
        m.startswith("use of a rejected data member")
        or m == "return with a value in a void function"
    )


def orow(msg, kind):
    m = msg.replace("unsupported: ", "")
    if _is_orow_ignored(m, kind):
        return None
    if m in _OROW_EXACT:
        return _OROW_EXACT[m]
    if "whose body is not a member-initializer" in m:
        return "B:ctor-body"
    if re.match(r"member function '.*' defined twice", m) or re.match(
        r"'.*' takes \d+ arguments, \d+ given", m
    ):
        return "B:method-overloading"
    if m.startswith("call to library function"):
        mm = re.search(r"'(\w+)'", m)
        return "B:libcall:" + (mm.group(1) if mm else "?")
    if m.startswith("call of a rejected header function"):
        return "B:hdr-fn-rejected"
    return "B:" + census_tag(m)


def fn_key(t, f, occ):
    k = (f["name"], f["kind"])
    i = occ[k]
    occ[k] += 1
    return (t["path"], f["name"], f["kind"], i)


ENUMS = set()
for t in R:
    ENUMS |= set(t["enums"])
rows = {}  # begin-key -> set
info = {}
for t in R:
    occ = collections.Counter()
    # class rows by class name
    for f in t["funcs"]:
        key = fn_key(t, f, occ)
        own = {orow(m, f["kind"]) for _, m in f["own"]} - {None}
        cls = {crow(m) for _, m in f["class_rows"]} - {None}
        info[(t["path"], f["begin"])] = dict(
            key=key, own=own, cls=cls, clsname=f["class"], refs=f["refs"]
        )


def _close_class_rows(nm, by_name, deps, seen=None):
    seen = seen if seen is not None else set()
    out = set(by_name.get(nm, set()))
    for d in deps.get(nm, ()):
        if d not in seen:
            seen.add(d)
            out |= _close_class_rows(d, by_name, deps, seen)
    return out


# class field dependency closure (by class name within TU) + callee closure
def class_rows_closure(t):
    rf = t["rec_fields"]
    by_name = {}
    for f in t["funcs"]:
        if f["class"]:
            by_name.setdefault(f["class"], set()).update(
                {crow(m) for _, m in f["class_rows"]} - {None}
            )
    deps = {}
    for v in rf.values():
        nm, ftys = v[0], v[1:]
        if nm in by_name:
            deps[nm] = {
                o
                for o in by_name
                if o != nm and any(re.search(r"\b%s\b" % o, ft) for ft in ftys)
            }
    return {nm: _close_class_rows(nm, by_name, deps) for nm in by_name}, deps


full = {}
for t in R:
    cc, deps = class_rows_closure(t)
    d2d = t["decl2def"]
    loc = {f["begin"]: f for f in t["funcs"]}

    def base(b):
        f = loc[b]
        i = info[(t["path"], b)]
        return i["own"] | (cc.get(f["class"], set()) if f["class"] else set())

    for f in t["funcs"]:
        i = info[(t["path"], f["begin"])]
        if i["key"] not in targets:
            continue
        # callee closure: main-file defs in this TU reached through refs
        seen = {f["begin"]}
        st = [f["begin"]]
        callees = []
        while st:
            b = st.pop()
            for r in loc[b]["refs"]:
                cb = d2d.get(r)
                if cb is not None and cb not in seen:
                    seen.add(cb)
                    st.append(cb)
                    callees.append(cb)
        trans = set(base(f["begin"]))
        for cb in callees:
            trans |= {("T:" + x[2:]) if False else x for x in base(cb)}
        full[i["key"]] = dict(
            own=sorted(i["own"]),
            cls=sorted(cc.get(f["class"], set()) if f["class"] else []),
            strict=sorted(base(f["begin"])),
            trans=sorted(trans),
            callees=[loc[c]["name"] for c in callees],
            clsname=f["class"],
            deps=sorted(deps.get(f["class"], [])) if f["class"] else [],
        )
missing = targets - set(full)
print("targets", len(targets), "measured", len(full), "missing", sorted(missing))
json.dump(
    {"|".join(map(str, k)): v for k, v in full.items()},
    open(checked_path(sys.argv[2]), "w"),
    indent=1,
)
