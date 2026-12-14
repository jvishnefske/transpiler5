import json
import subprocess
import sys
import os

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from _spike_paths import FRONT_HEAD, FSRC

S = str(FSRC)
rows = json.load(open("rows.json"))
paths = sorted({r["path"] for r in rows})
inc = {
    "woff2": [
        "-I" + S + "/woff2/include",
        "-I" + S + "/woff2/src",
        "-I" + S + "/brotli/c/include",
    ],
    "brunsli": [
        "-I" + S + "/brunsli/c/include",
        "-I" + S + "/brunsli/c",
        "-I" + S + "/brotli/c/include",
        "-I" + str(FRONT_HEAD / "generated" / "brunsli"),
    ],
}
ext = {}
for p in paths:
    full = S + "/" + p
    mod = p.split("/")[0]
    out = subprocess.run(
        ["clang++", "-std=c++17", "-fsyntax-only", "-Xclang", "-ast-dump=json"]
        + inc[mod]
        + [full],
        capture_output=True,
        text=True,
    )
    if out.returncode:
        print("ERR", p, out.stderr[:300], file=sys.stderr)
    try:
        ast = json.loads(out.stdout)
    except Exception:
        print("JSONERR", p, file=sys.stderr)
        continue
    cur = {"file": None, "line": 0}

    def upd(ln):
        if not ln:
            return
        if "spellingLoc" in ln or "expansionLoc" in ln:
            upd(ln.get("spellingLoc"))
            upd(ln.get("expansionLoc"))
            return
        if "file" in ln:
            cur["file"] = ln["file"]
        if "line" in ln:
            cur["line"] = ln["line"]

    def walk(n, ns):
        k = n.get("kind")
        upd(n.get("loc"))
        r = n.get("range", {})
        b = r.get("begin", {})
        upd(b)
        bl = cur["line"]
        e = r.get("end", {})
        upd(e)
        el = cur["line"]
        ef = cur["file"]
        if (
            k
            in (
                "FunctionDecl",
                "CXXMethodDecl",
                "CXXConstructorDecl",
                "CXXDestructorDecl",
                "FunctionTemplateDecl",
            )
            and any(c.get("kind") == "CompoundStmt" for c in n.get("inner", []))
            and ef
            and ef.endswith("/" + p.split("/")[-1])
            and not n.get("isImplicit")
        ):
            ext.setdefault(p, []).append(
                dict(name=n.get("name"), kind=k, begin=bl, end=el)
            )
        for c in n.get("inner", []):
            walk(c, ns)

    walk(ast, "")
json.dump(ext, open("ext.json", "w"))
print(sum(len(v) for v in ext.values()))
