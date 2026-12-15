# Pins docs/design/cpp-subset.md (FR-284) to the repository: the chapter is a
# DEFINITION, so every statement in it that can be checked is checked here, the
# way test_rules_doc.py does for the Rust -> C++ rules.  The invariants:
#  * every `module:Name.attr` anchor resolves to a real object and every
#    repo path the chapter names in a code span exists (a renamed importer
#    check or a deleted test must fail this, not leave a dead pointer);
#  * the index of test/BX/Reject is COMPLETE: a reject test added without a
#    row in the chapter fails, so "the reject tests" never silently outgrows
#    the document that claims to index them;
#  * the counts the chapter quotes (samples, verdict classes, reject files and
#    CHECK lines) equal what the ledger and the directory say, and the probe
#    table is exactly what `bx-validate-subset.py --markdown` renders from the
#    samples and the ledger -- the chapter cannot claim a verdict the ledger
#    does not record;
#  * the three `--check-subset` runs quoted in section 1 are what the tool
#    prints today, byte for byte.
import importlib.util
import io
import os
import re
import shutil
from contextlib import redirect_stderr, redirect_stdout

import pytest

import ruledoc
from emitrust_bx import cli

needs_clang = pytest.mark.skipif(
    shutil.which("clang++") is None, reason="clang++ not on PATH"
)
DOC = os.path.join(ruledoc.REPO, "docs", "design", "cpp-subset.md")
TEXT = ruledoc.read(DOC)
SAMPLES = os.path.join(ruledoc.REPO, "test", "BX", "Inputs", "subset")


def load_validator():
    spec = importlib.util.spec_from_file_location(
        "bx_validate_subset_doc",
        os.path.join(ruledoc.REPO, "scripts", "bx-validate-subset.py"),
    )
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


V = load_validator()
LEDGER = V.read_ledger(os.path.join(SAMPLES, "outcomes.txt"))


def test_chapter_keeps_the_frozen_ledger_heading():
    # docs/plans/ledger.manifest and scripts/split-ledger.py open this chapter
    # on exactly this line; the merge-replay round trip depends on it
    assert TEXT.startswith("## C++ input (subset)\n")


@pytest.mark.parametrize("module,dotted", ruledoc.anchors(TEXT))
def test_code_anchor_resolves(module, dotted):
    assert ruledoc.resolve_anchor(module, dotted) is not None


def test_chapter_cites_many_anchors():
    assert len(ruledoc.anchors(TEXT)) >= 40


@pytest.mark.parametrize("path", ruledoc.paths(TEXT))
def test_cited_path_exists(path):
    assert os.path.exists(os.path.join(ruledoc.REPO, path)), path


def reject_files():
    d = os.path.join(ruledoc.REPO, "test", "BX", "Reject")
    return sorted(f for f in os.listdir(d) if f.endswith((".cpp", ".rs")))


def test_reject_index_is_complete_and_exact():
    files = reject_files()
    rows = re.findall(r"^\| `test/BX/Reject/([\w.-]+)` \| (FR-\d+) \|", TEXT, re.M)
    names = [n for n, _ in rows]
    assert sorted(names) == files, (
        sorted(set(files) - set(names)),
        sorted(set(names) - set(files)),
    )
    assert len(names) == len(set(names))


def test_reject_index_fr_matches_the_files_own_header():
    for name, fr in re.findall(
        r"^\| `test/BX/Reject/([\w.-]+)` \| (FR-\d+) \|", TEXT, re.M
    ):
        with open(os.path.join(ruledoc.REPO, "test", "BX", "Reject", name)) as f:
            head = f.read(600)
        if "FR-" in head:
            assert fr in head, (name, fr)


def test_quoted_reject_counts_are_true():
    files = reject_files()
    checks = 0
    for n in files:
        with open(os.path.join(ruledoc.REPO, "test", "BX", "Reject", n)) as f:
            checks += sum(1 for line in f if "CHECK" in line)
    assert "`test/BX/Reject` holds %d files" % len(files) in TEXT
    assert "(%d in all)" % checks in TEXT


def sample_names():
    return sorted(f for f in os.listdir(SAMPLES) if f.endswith((".cpp", ".rs")))


def test_every_sample_has_a_ledger_line_and_a_trap_header():
    names = sample_names()
    assert set(names) == set(LEDGER), set(names) ^ set(LEDGER)
    for n in names:
        V.trap_of(os.path.join(SAMPLES, n))


def test_sample_counts_in_the_chapter_equal_the_ledger():
    names = sample_names()
    cpp = [n for n in names if n.endswith(".cpp")]
    rs = [n for n in names if n.endswith(".rs")]
    assert "translator on %d samples" % len(names) in TEXT
    assert "(%d C++\nand %d Rust;" % (len(cpp), len(rs)) in TEXT
    assert "%d samples, 0 defects on this tree" % len(names) in TEXT
    counts = {}
    for verdict, _ in LEDGER.values():
        k = "refused:N" if verdict.startswith("refused:") else verdict
        counts[k] = counts.get(k, 0) + 1
    for k, n in counts.items():
        m = re.search(r"^\| `%s` \| [^|]+ \| (\d+) \|$" % re.escape(k), TEXT, re.M)
        assert m, "no verdict row for %s" % k
        assert int(m.group(1)) == n, (k, m.group(1), n)
    assert sum(counts.values()) == len(names)


def test_the_ledger_records_no_defect():
    for n, (verdict, _) in LEDGER.items():
        assert verdict not in V.DEFECTS, (n, verdict)
    hand = [n for n, (v, _) in LEDGER.items() if v == V.HAND_ONLY]
    assert hand == ["string_char_high.cpp"]
    assert LEDGER[hand[0]][1].startswith(V.KNOWN)


def test_probe_table_is_what_the_validator_renders():
    table = V.markdown(SAMPLES, os.path.join(SAMPLES, "outcomes.txt"))
    m = re.search(r"<!-- bx-probes -->\n(.*?)<!-- /bx-probes -->", TEXT, re.S)
    assert m
    assert m.group(1) == table


def test_scylla_trap_table_names_only_real_samples():
    # every backquoted `name_*` glob and `name_with_underscores` token in
    # section 6 is a sample (or a prefix of samples) unless it is ordinary C++
    stems = {n.rsplit(".", 1)[0] for n in sample_names()}
    sec = TEXT[TEXT.index("### 6.") : TEXT.index("<!-- bx-probes -->")]
    not_samples = {"uint8_t", "size_t"}
    checked = 0
    for tok in re.findall(r"`([a-z][a-z0-9]*(?:_[a-z0-9]+)+\*?)`", sec):
        if tok in not_samples:
            continue
        checked += 1
        if tok.endswith("*"):
            assert any(x.startswith(tok[:-1]) for x in stems), tok
        else:
            assert tok in stems, tok
    assert checked >= 15


@needs_clang
@pytest.mark.parametrize(
    "sample,status",
    [("div_negative.cpp", 0), ("bool_arith.cpp", 3), ("global_mutable.cpp", 1)],
)
def test_quoted_check_subset_runs_are_what_the_tool_prints(sample, status):
    rel = "test/BX/Inputs/subset/" + sample
    out, err = io.StringIO(), io.StringIO()
    old = os.getcwd()
    os.chdir(ruledoc.REPO)
    try:
        with redirect_stdout(out), redirect_stderr(err):
            rc = cli.main(["--check-subset", rel])
    finally:
        os.chdir(old)
    assert rc == status
    produced = out.getvalue() + err.getvalue()
    block = re.search(
        r"\$ emitrust-bx --check-subset %s\n(.*?)(?:\n\n|\n```)" % re.escape(rel),
        TEXT,
        re.S,
    )
    assert block, rel
    quoted = re.sub(r"\s+# exit \d$", "", block.group(1), flags=re.M)
    assert quoted.strip("\n").split("\n") == produced.strip("\n").split("\n")


def test_every_importer_normal_form_group_covers_n1_to_n26():
    # the table in section 4 must account for every normal form N1..N26
    sec = TEXT[TEXT.index("### 4.") : TEXT.index("### 5.")]
    covered = set()
    for lo, hi in re.findall(r"N(\d+)\.\.N?(\d+)", sec):
        covered |= set(range(int(lo), int(hi) + 1))
    covered |= {int(n) for n in re.findall(r"\bN(\d+)\b", sec)}
    assert set(range(1, 27)) <= covered, sorted(set(range(1, 27)) - covered)


# ------------------------------------------------ section 7: the normalizer

EVIDENCE = os.path.join(ruledoc.REPO, "docs", "pmf", "normalizer-2026-12-12")


def evidence(name):
    with open(os.path.join(EVIDENCE, name), encoding="utf-8") as f:
        return f.read()


def frontier_row(name):
    """(functions, EMIT functions) of the combined row of a frontier report."""
    m = re.search(
        r"^\| \*\*combined\*\* \| \d+ \| \d+ \| (\d+) \| \d+ \| \d+ \| (\d+) \|",
        evidence(name),
        re.M,
    )
    assert m, name
    return int(m.group(1)), int(m.group(2))


def closure_head(name):
    m = re.match(
        r"functions (\d+): no residual of their own (\d+), whole closure clean (\d+)",
        evidence(name),
    )
    assert m, name
    return tuple(int(x) for x in m.groups())


def census_head(name):
    t = evidence(name)
    own = re.search(
        r"main-file function definitions: (\d+)\s+no residual of their own: (\d+)", t
    )
    clo = re.search(r"transitively clean .*?: (\d+)", t)
    prog = re.search(r"programs analyzed: (\d+)\s+in subset: (\d+)", t)
    return tuple(int(x) for x in own.groups() + clo.groups() + prog.groups())


def test_section7_embeds_the_closure_tables_it_cites():
    for name in (
        "closure-zlib-bzip2-before.md",
        "closure-local-before.md",
        "closure-zlib-bzip2-after-normalize.md",
    ):
        assert evidence(name) in TEXT, name


def test_section7_frontier_numbers_are_the_recorded_ones():
    f0 = frontier_row("frontier-before-plain.md")
    f1 = frontier_row("frontier-before-normalize.md")
    f2 = frontier_row("frontier-after-normalize.md")
    assert f0 == (392, 19)
    assert f1 == (392, 31)
    assert f2 == (392, 31)
    assert (
        "| C woff2 + brunsli | EMIT functions | 19 of 392 (4.8%) | **31** (7.9%) | 31 |"
        in TEXT
    )
    assert round(100.0 * f0[1] / f0[0], 1) == 4.8
    assert round(100.0 * f1[1] / f1[0], 1) == 7.9


def test_section7_census_numbers_are_the_recorded_ones():
    # (functions, own-clean, closure-clean, programs, in subset)
    a0 = census_head("census-local-before.txt")
    a1 = census_head("census-local-after-normalize.txt")
    assert a0[:2] == (2034, 50)
    assert a1[:2] == (2034, 50)
    assert a0[3:] == (148, 10)
    assert a1[3:] == (148, 10)
    assert a0[2] == a1[2] == 42
    assert closure_head("closure-local-before.md") == (2034, 50, 42)
    assert closure_head("closure-local-after-normalize.md") == (2034, 50, 42)
    assert "| A local | programs fully in the subset | 10 of 148 | 10 | 10 |" in TEXT
    assert (
        "| A local | functions with no residual of their own | 50 of 2,034 | 50 | 50 |"
        in TEXT
    )
    assert "| A local | functions whose whole closure is clean | 42 | 42 | 42 |" in TEXT
    b0 = closure_head("closure-zlib-bzip2-before.md")
    b1 = closure_head("closure-zlib-bzip2-after-normalize.md")
    assert b0 == (196, 1, 1)
    assert b1 == (196, 19, 6)
    assert (
        "| B zlib + bzip2 | functions with no residual of their own | 1 of 196 | 1 | **19** |"
        in TEXT
    )
    assert (
        "| B zlib + bzip2 | functions whose whole closure is clean | 1 | 1 | **6** |"
        in TEXT
    )
    assert "1,484 of its 2,034 functions" in TEXT
    # zlib / bzip2: 23 files staged, 19 analysed, 196 functions
    t = evidence("census-zlib-bzip2-before.txt")
    assert re.search(r"explicit\s+23\s+0\s+19\s+4", t)
    assert "23 library files compile as C++17 unchanged; 19 are analysed" in TEXT


def test_section7_names_every_rule_and_its_tests():
    sec = TEXT[TEXT.index("#### 7.1") : TEXT.index("#### 7.2")]
    for rule in ("R1", "R2", "R3", "R4", "R5", "R6"):
        assert re.search(r"^\| %s `" % rule, sec, re.M), rule
    assert len(re.findall(r"^\| R\d `", sec, re.M)) == 6
    # the normalizer's own docstring documents every rule the chapter tabulates
    from emitrust_bx import normalize as NZ

    for rule in (
        "R1 for->while",
        "R2 do-while",
        "R3 post-incdec",
        "R5 typedef",
        "R6 comma-stmt",
    ):
        assert rule in NZ.__doc__, rule
    assert [r.name for r in NZ.RULES] == ["for->while", "do-while", "post-incdec"]


def test_section7_validated_slice_is_a_real_test():
    path = os.path.join(ruledoc.REPO, "test", "EndToEnd", "bx-zlib-slice.cpp")
    with open(path, encoding="utf-8") as f:
        src = f.read()
    for needle in (
        "compressBound_z",
        "compressBound(",
        "bi_reverse",
        "REQUIRES: cargo",
    ):
        assert needle in src, needle
    assert "`test/EndToEnd/bx-zlib-slice.cpp`" in TEXT
