# Every rule set, re-measured (FR-286)

Evidence for `docs/design/cpp-subset.md` section 7.6. Stage is **EMIT** throughout: a
function counts when emitrust-bx reports no residual in it. Every blocker set is a lower bound
and every yield an upper bound. Not a translation result, and not comparable to a
runtime-checked one.

Three corpora, five runs of each, 2026-12-12, clang 21.1.8 on the dev shell, x86-64 Linux.

| Corpus | What | Instrument |
|---|---|---|
| `A-local` | the 158 local programs (test/Cpp17Suite, test/CppStdSuite, llvm-test-suite SingleSource at `4b2c892`), 2,034 functions | `scripts/bx-census.py` |
| `B-zlib-bzip2` | zlib 1.3.2 and bzip2 1.0.8 as C++ (23 files staged, 19 analysed), 196 functions | `scripts/bx-stage-c-corpus.py`, `scripts/bx-census.py` |
| `C-woff2-brunsli` | the PMF frontier (pins in `docs/pmf/frontier/modules.toml`), 392 functions | `scripts/bx-frontier.py` |

## The five rule sets

R5 (typedef) and R6 (statement comma) are not behind a flag of their own: both run under
`--normalize` together with R1..R3 (`for->while`, `do-while`, `post-incdec`). So "R5 and R6
alone" is not something the CLI can ask for, and the four non-plain columns are four tools:

| dir | tool | arguments | rules active |
|---|---|---|---|
| `plain` | `9033d83` (this change's parent) | none | none |
| `plain-954d0fa` | `954d0fa` (FR-284) | none | none (byte-stability check: must equal `plain`) |
| `r1-3` | `954d0fa` (FR-284) | `--normalize` | R1, R2, R3 |
| `r5-6` | `9033d83` + `r5-6-spike.patch` | `--normalize`, env `SPIKE_NO_R123=1` | R5, R6 (R1..R3 switched off by the spike patch) |
| `all` | `9033d83` | `--normalize` | R1, R2, R3, R5, R6 (+ the stderr print, which is in the subset, not a rule) |

R4 needs `--project-root`, which none of the instruments passes: outside every number.
`r5-6-spike.patch` is a throwaway experiment on a snapshot, never merged.

## The table (all runs made for this section)

| Corpus | Measure | plain | R1..R3 only | R5+R6 only | all rules |
|---|---|---:|---:|---:|---:|
| A local | functions with no residual of their own (of 2,034) | 50 | 50 | 50 | 50 |
| A local | functions whose whole closure is clean | 42 | 42 | 42 | 42 |
| A local | programs fully in the subset (of 148) | 10 | 10 | 10 | 10 |
| B zlib + bzip2 | functions with no residual of their own (of 196) | 1 | 1 | 18 | 19 |
| B zlib + bzip2 | functions whose whole closure is clean | 1 | 1 | 5 | 6 |
| C woff2 + brunsli | EMIT functions (of 392) | 19 | 31 | 19 | 31 |

`plain-954d0fa` equals `plain` on all of them (50 / 1 / 19). The same 50 functions of A are
clean in all five runs (compared as a set). The one function stacking adds on B is zlib's
`bi_reverse` (a `do-while` whose body ends in a comma statement: R1..R3 alone stop at the comma,
R5+R6 alone stop at the loop).

## Commands

Snapshots (the tool is frozen so a later edit cannot change a run):

```sh
git archive 9033d83 tools/emitrust-bx | tar -x -C /tmp/renorm/snap-new
git archive 954d0fa tools/emitrust-bx | tar -x -C /tmp/renorm/snap-old
cp -r /tmp/renorm/snap-new /tmp/renorm/snap-r56   # then apply r5-6-spike.patch to
                                                  # tools/emitrust-bx/emitrust_bx/cxx_import.py
```

Corpus B staging (sources: the nixpkgs fetchurl tarballs of zlib 1.3.2 and bzip2 1.0.8):

```sh
nix develop -c python3 scripts/bx-stage-c-corpus.py --zlib ZSRC --bzip2 BSRC --out /tmp/renorm/corpus-c
```

Per run, `SNAP` one of the snapshots, `ARGS` empty or `--normalize`, `OUT` a private directory
(`SPIKE_NO_R123=1` exported for `r5-6` only):

```sh
# B
BX_EXTRA_ARGS="$ARGS" nix develop -c python3 scripts/bx-census.py \
    --bx $SNAP/tools/emitrust-bx/emitrust-bx.py --out $OUT -j 3 \
    --files /tmp/renorm/corpus-c/zlib/*.cpp /tmp/renorm/corpus-c/bzip2/*.cpp
nix develop -c python3 scripts/bx-census-closure.py $OUT --top 12 > $OUT/closure.md
# A (no --files: the default corpus)
BX_EXTRA_ARGS="$ARGS" nix develop -c python3 scripts/bx-census.py \
    --bx $SNAP/tools/emitrust-bx/emitrust-bx.py --out $OUT -j 3
nix develop -c python3 scripts/bx-census-closure.py $OUT --top 12 > $OUT/closure.md
# C (these were run before FR-286 made --normalize the default, so the arguments were explicit;
#    with the current script the normalized run is the bare command and the plain one adds --plain)
nix develop -c python3 scripts/bx-frontier.py --src /tmp/renorm/src-c --fetch \
    --bx $SNAP/tools/emitrust-bx/emitrust-bx.py --bx-rev $REV --out $OUT -j 3 \
    [--bx-arg=--normalize]
```

Layout: `A-local/<set>/` and `B-zlib-bzip2/<set>/` hold `census.json.gz` (gzipped, the raw
per-function records), `summary.txt` (the census report) and `closure.md` (the
closure-counted ranking); `C-woff2-brunsli/<set>/` holds `frontier.json` and `frontier.md`.
The census.json files of A and B record no `bx_extra_args`, and the C reports are titled with
the snapshot revision only: both predate FR-286's recording of the arguments, so the table above is the
record of which directory is which set.

NOT CHECKED: load on the host was ~35 during these runs; the numbers are counts, not timings.
