# Pins scripts/bx-census-closure.py (FR-285), the instrument that ranks refusal
# reasons by FUNCTIONS blocked with their transitive callees counted.  The
# invariants, and why each is load-bearing:
#  * a function is clean only when it AND everything it reaches is clean: a
#    clean caller of a blocked callee is blocked by the callee's tags (the
#    per-function census column misses exactly this, and FR-285's headline
#    numbers are quoted from here);
#  * a function inside a rejected container is HIDDEN (bx never read its body):
#    it is counted apart and never as clean, and a caller of one is marked;
#  * "sole blocker" counts functions whose whole closure holds nothing else --
#    the upper bound of what supporting a tag could clear, never a prediction;
#  * recursion terminates, a callee outside the file is ignored (the census
#    cannot see it), and same-named functions each count once.
import importlib.util
import json
import os

import ruledoc

spec = importlib.util.spec_from_file_location(
    "bx_census_closure", os.path.join(ruledoc.REPO, "scripts", "bx-census-closure.py")
)
C = importlib.util.module_from_spec(spec)
spec.loader.exec_module(C)


def fn(name, diags=(), callees=(), hidden=False):
    return {
        "name": name,
        "diags": list(diags),
        "callees": list(callees),
        "container_diags": [0] if hidden else [],
    }


RECORD = {
    "status": "BLOCKED",
    "diags": [{"tag": "T1"}, {"tag": "T2"}],
    "functions": [
        fn("clean"),
        fn("calls_clean", callees=["clean"]),
        fn("blocked", diags=[0]),
        fn("calls_blocked", callees=["blocked", "extern_fn"]),
        fn("two", diags=[0, 1]),
        fn("hidden", hidden=True),
        fn("calls_hidden", callees=["hidden"]),
        fn("rec_a", callees=["rec_b"]),
        fn("rec_b", callees=["rec_a", "blocked"]),
    ],
}


def test_closure_counts():
    own, clo, hidden, total, blocked, sole = C.closure_tags([RECORD])
    assert total == 9
    assert hidden == 1
    assert own == 6  # everything but blocked, two and hidden; calls_hidden is own-clean
    assert clo == 2  # clean, calls_clean -- a caller of anything blocked is not
    assert blocked["T1"] == 5  # blocked, calls_blocked, two, rec_a, rec_b
    assert blocked["T2"] == 1
    assert blocked["(calls a function hidden in a rejected container)"] == 1
    assert sole["T1"] == 4  # two has T1 and T2
    assert sole["T2"] == 0


def test_in_subset_records_count_as_clean_and_others_are_skipped():
    recs = [
        {"status": "IN_SUBSET", "diags": [], "functions": [fn("main")]},
        {"status": "NOT_A_PROGRAM", "functions": []},
        {"status": "TIMEOUT"},
    ]
    assert C.closure_tags(recs)[:4] == (1, 1, 0, 1)


def test_same_named_functions_each_count_once_and_share_callee_tags():
    rec = {
        "status": "BLOCKED",
        "diags": [{"tag": "T1"}],
        "functions": [
            fn("m", callees=["x"]),
            fn("m", callees=["y"]),
            fn("x", diags=[0]),
            fn("y"),
        ],
    }
    own, clo, hidden, total, blocked, sole = C.closure_tags([rec])
    assert total == 4
    assert own == 3
    assert blocked["T1"] == 2
    assert clo == 2  # the m that reaches x, and y


def test_render_and_main(tmp_path, capsys):
    cen = tmp_path / "census.json"
    cen.write_text(json.dumps({"records": [RECORD]}))
    out = C.render(json.loads(cen.read_text()), 2)
    assert out.splitlines()[0].startswith("functions 9: no residual of their own 6")
    assert "| T1 | 5 | 4 |" in out
    assert out.count("\n| ") == 2 + 1  # header, separator, two rows: counted by '\n| '
    assert C.main([str(tmp_path), "--top", "1"]) == 0
    assert "| T1 | 5 | 4 |" in capsys.readouterr().out
    assert C.main([str(cen)]) == 0
