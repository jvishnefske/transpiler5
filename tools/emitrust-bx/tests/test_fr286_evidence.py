# Pins docs/pmf/renormalize-2026-12-12/ (FR-286) to the chapter that quotes it.
#
# Section 7.6 of docs/design/cpp-subset.md answers two questions with a table:
# does stacking R1..R3 on R5 + R6 move a corpus, and does adding R5 + R6 to
# woff2 + brunsli move it past 31.  The table is only worth anything if it IS the
# recorded runs, so every cell is re-derived here from the saved reports (the
# closure headline, the census summary, the frontier's combined row) and the
# rendered table is compared with them; a hand-edited cell or a re-run that moved
# a number fails here.  The invariants the chapter argues from are checked
# directly too: plain is byte-stable across the two tool revisions, the clean set
# of corpus A is identical in every run, and the one function stacking adds on
# zlib + bzip2 is `bi_reverse`, refused for a different reason by each half.
import gzip
import json
import os
import re

import ruledoc

EVID = os.path.join(ruledoc.REPO, "docs", "pmf", "renormalize-2026-12-12")
SETS = ("plain", "plain-954d0fa", "r1-3", "r5-6", "all")
with open(os.path.join(ruledoc.REPO, "docs", "design", "cpp-subset.md")) as _f:
    TEXT = _f.read()
SEC = TEXT[TEXT.index("#### 7.6") :]


def read(*parts):
    with open(os.path.join(EVID, *parts), encoding="utf-8") as f:
        return f.read()


def closure(corpus, s):
    m = re.match(
        r"functions (\d+): no residual of their own (\d+), whole closure clean (\d+)",
        read(corpus, s, "closure.md"),
    )
    assert m, (corpus, s)
    return tuple(int(x) for x in m.groups())


def programs(corpus, s):
    m = re.search(
        r"programs analyzed: (\d+)\s+in subset: (\d+)", read(corpus, s, "summary.txt")
    )
    return int(m.group(1)), int(m.group(2))


def frontier(s):
    m = re.search(
        r"^\| \*\*combined\*\* \| \d+ \| \d+ \| (\d+) \| \d+ \| \d+ \| (\d+) \|",
        read("C-woff2-brunsli", s, "frontier.md"),
        re.M,
    )
    assert m, s
    return int(m.group(1)), int(m.group(2))


def census(corpus, s):
    with gzip.open(os.path.join(EVID, corpus, s, "census.json.gz"), "rt") as f:
        return json.load(f)


def clean_set(corpus, s):
    out = set()
    for r in census(corpus, s)["records"]:
        for fn in r.get("functions", []):
            if not fn["diags"] and not fn["container_diags"]:
                out.add((os.path.basename(r["path"]), fn["name"]))
    return out


def test_section76_table_is_the_recorded_runs():
    a = {s: (closure("A-local", s), programs("A-local", s)) for s in SETS}
    b = {s: closure("B-zlib-bzip2", s) for s in SETS}
    c = {s: frontier(s) for s in SETS}
    cols = ("plain", "r1-3", "r5-6", "all")
    assert all(a[s][0] == (2034, 50, 42) and a[s][1] == (148, 10) for s in SETS)
    assert [b[s][1] for s in cols] == [1, 1, 18, 19]
    assert [b[s][2] for s in cols] == [1, 1, 5, 6]
    assert all(b[s][0] == 196 for s in SETS)
    assert [c[s] for s in cols] == [(392, 19), (392, 31), (392, 19), (392, 31)]
    for row in (
        "| A local | functions with no residual of their own (of 2,034) | 50 | 50 | 50 | 50 |",
        "| A local | functions whose whole closure is clean | 42 | 42 | 42 | 42 |",
        "| A local | programs fully in the subset (of 148) | 10 | 10 | 10 | 10 |",
        "| B zlib + bzip2 | functions with no residual of their own (of 196) | 1 | 1 | 18 | **19** |",
        "| B zlib + bzip2 | functions whose whole closure is clean | 1 | 1 | 5 | **6** |",
        "| C woff2 + brunsli | EMIT functions (of 392) | 19 | **31** | 19 | **31** |",
    ):
        assert row in SEC, row


def test_plain_is_byte_stable_across_the_two_tool_revisions():
    assert closure("A-local", "plain") == closure("A-local", "plain-954d0fa")
    assert closure("B-zlib-bzip2", "plain") == closure("B-zlib-bzip2", "plain-954d0fa")
    assert frontier("plain") == frontier("plain-954d0fa") == (392, 19)
    assert "the plain numbers are identical (50 / 1 / 19)" in " ".join(SEC.split())


def test_corpus_a_clean_set_is_identical_in_every_run():
    base = clean_set("A-local", "plain")
    assert len(base) == 50
    for s in SETS:
        assert clean_set("A-local", s) == base, s


def test_stacking_adds_exactly_bi_reverse_and_each_half_refuses_it_differently():
    r56 = clean_set("B-zlib-bzip2", "r5-6")
    allr = clean_set("B-zlib-bzip2", "all")
    assert allr - r56 == {("trees.cpp", "bi_reverse")}
    assert r56 <= allr
    assert clean_set("B-zlib-bzip2", "r1-3") <= r56  # nothing R1..R3 clear is lost

    def reasons(s):
        out = []
        for r in census("B-zlib-bzip2", s)["records"]:
            if not r["path"].endswith("trees.cpp"):
                continue
            for fn in r.get("functions", []):
                if fn["name"] == "bi_reverse":
                    out += [r["diags"][i]["reason"] for i in fn["diags"]]
        return out

    assert reasons("r1-3") == ["unsupported: comma operator"]
    assert reasons("r5-6") == ["unsupported: do-while loop"]
    assert reasons("all") == []


def test_no_set_of_woff2_and_brunsli_beyond_31_and_the_gain_is_r1_to_r3():
    assert frontier("r1-3") == frontier("all") == (392, 31)
    assert frontier("r5-6") == frontier("plain") == (392, 19)


def test_next_blocker_claim_is_what_the_census_says():
    only = set()
    multi = 0
    for r in census("B-zlib-bzip2", "all")["records"]:
        for fn in r.get("functions", []):
            tags = {r["diags"][i]["tag"] for i in fn["diags"]}
            if tags == {"printf format feature"}:
                only.add(fn["name"])
            elif "printf format feature" in tags:
                multi += 1
    assert only == {
        "panic",
        "crcError",
        "mySignalCatcher",
        "outOfMemory",
        "license",
        "usage",
        "redundant",
    }
    assert multi == 14
    assert "only own tag of 7 functions" in " ".join(SEC.split()).replace(
        "ONLY", "only"
    )
    assert "appears in 14 more alongside other tags" in " ".join(SEC.split())


def test_readme_names_every_run_and_the_spike_patch_applies():
    readme = read("README.md")
    for s in SETS:
        assert "`%s`" % s in readme, s
    patch = read("r5-6-spike.patch")
    assert (
        patch.count("SPIKE_NO_R123") == 3
    )  # R3, R1 and R2 are the only things it touches
    assert "R5 (typedef) and R6 (statement comma) are not behind a flag" in readme
