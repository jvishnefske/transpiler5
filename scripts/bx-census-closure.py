#!/usr/bin/env python3
"""bx-census-closure: rank refusal reasons by FUNCTIONS blocked, transitive
callees counted.

INTENT.  bx-census.py's per-tag "functions blocked" column counts a function
only for the tags found in ITS OWN body.  A function is not translatable if
anything it calls is not, so the number a project owner needs is different:
a function is IN only when it and every function it reaches (same file, by
name -- the census records callee names, not resolved decls) has no residual.
This script reads a census.json and, for every function, takes the union of
the tags of its transitive callee closure, then reports per tag

  blocked   functions whose closure contains the tag
  sole      functions whose closure holds NOTHING but that tag (so supporting
            it would, at best, put them in -- an UPPER BOUND, as every census
            number is: a tag's removal exposes the next blocker)

and the headline counts: functions with no residual of their own, and
functions whose whole closure is clean.  Functions the census marks as HIDDEN
inside a rejected container (class templates and the like: bx never looked at
their bodies) are counted apart, never as clean.

    nix develop -c python3 scripts/bx-census-closure.py /tmp/census-c --top 10
"""

import argparse
import collections
import json
import sys
import os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from _safe_paths import checked_path


def _own_tags(f, diags):
    return {diags[i]["tag"] for i in f["diags"]}


def _callee_closure_tags(f, by_name, diags):
    tags = _own_tags(f, diags)
    seen, stack = {f["name"]}, [f]
    while stack:
        for c in stack.pop().get("callees", []):
            if c in seen or c not in by_name:
                continue
            seen.add(c)
            for g in by_name[c]:
                if g.get("container_diags"):
                    tags.add("(calls a function hidden in a rejected container)")
                else:
                    tags |= _own_tags(g, diags)
                    stack.append(g)
    return tags


def _tally_record(r, blocked, sole):
    diags = r["diags"]
    by_name = collections.defaultdict(list)
    for f in r["functions"]:
        by_name[f["name"]].append(f)

    clean_own = clean_closure = hidden = total = 0
    for f in r["functions"]:
        total += 1
        if f.get("container_diags"):
            hidden += 1
            continue
        own = _own_tags(f, diags)
        tags = _callee_closure_tags(f, by_name, diags)
        if not own:
            clean_own += 1
        if not tags:
            clean_closure += 1
        for t in tags:
            blocked[t] += 1
        if len(tags) == 1:
            sole[next(iter(tags))] += 1
    return clean_own, clean_closure, hidden, total


def closure_tags(records):
    """(clean_own, clean_closure, hidden, total, blocked, sole) over every
    record of a census.json ``records`` list.

    ``blocked`` / ``sole`` map tag -> number of functions.  Every function
    definition counts once; a callee is resolved by NAME (the census records
    names), so overloads and same-named methods share their callees' tags --
    exact for C, a conservative merge for C++."""
    blocked = collections.Counter()
    sole = collections.Counter()
    clean_own = clean_closure = hidden = total = 0
    for r in records:
        if r.get("status") not in ("BLOCKED", "IN_SUBSET"):
            continue
        co, cc, h, tot = _tally_record(r, blocked, sole)
        clean_own += co
        clean_closure += cc
        hidden += h
        total += tot
    return clean_own, clean_closure, hidden, total, blocked, sole


def render(census, top):
    c_own, c_clo, hidden, total, blocked, sole = closure_tags(census["records"])
    lines = [
        "functions %d: no residual of their own %d, whole closure clean %d, "
        "hidden in a rejected container %d" % (total, c_own, c_clo, hidden),
        "",
        "| Tag | Functions blocked (closure) | Sole blocker |",
        "|---|---|---|",
    ]
    for tag, n in sorted(blocked.items(), key=lambda kv: (-kv[1], kv[0]))[:top]:
        lines.append("| %s | %d | %d |" % (tag, n, sole.get(tag, 0)))
    return "\n".join(lines) + "\n"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument(
        "census", help="a bx-census.py --out directory (or its census.json)"
    )
    ap.add_argument("--top", type=int, default=10)
    a = ap.parse_args(argv)
    path = (
        a.census
        if a.census.endswith(".json")
        else a.census.rstrip("/") + "/census.json"
    )
    with open(checked_path(path)) as f:
        census = json.load(f)
    sys.stdout.write(render(census, a.top))
    return 0


if __name__ == "__main__":
    sys.exit(main())
