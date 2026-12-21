# Fuzzing the emitrust-bx front end

Coverage-guided [atheris](https://github.com/google/atheris) targets for the
pure-Python half of the bijective C++/Rust path. (`test/Fuzz/` is the
separate differential fuzzing of the C++ pipeline.)

| target | entry points | oracle |
| --- | --- | --- |
| `lex` | `rs_lex.lex`, `rs_lex.unescape_rust_str` | only `LexError`, located; a str token's value is the unescaped body; an int token is ASCII digits with a known suffix; `\u{..}` never yields a surrogate |
| `rs_parse_surface` | `rs_parse.rs_parse_surface` | only `ParseError`, located |
| `rs_parse` | `rs_parse.rs_parse_all` (lex, parse, resolve, typecheck, normalize) | never raises; every error is `(Loc, str)`; an accepted program satisfies law 2: `print(parse(print(p))) == print(p)` |
| `cxx_type` | `cxx_import.parse_cxx_type`, `_split_targs`, `_split_captures` | never raises; a parsed type re-parses from its `cxx_print.cxx_ty` spelling to itself; no split element holds a top-level comma |
| `std_format` | `fmt.parse_std_format` (FR-292, the C++23 `std::print` format string) | only `FormatError`; fields carry an int arg-id and in-range parts; re-spelling the pieces (`StdField.spelling`, braces doubled) parses back to the same pieces |

Seeds in `corpus/<target>/` are the `.rs` files under `test/` (named by
path) and a few `gen.gen_program` programs; `lex` and `cxx_type` add
hand-written escapes, numbers and clang type spellings.

## Running

```sh
pip install --only-binary :all: --require-hashes -r tools/emitrust-bx/fuzz/requirements.txt
make py-fuzz                      # every target, FUZZ_SECONDS=60 each
make py-fuzz FUZZ_TARGETS=rs_parse FUZZ_SECONDS=600
```

or one target by hand, from `tools/emitrust-bx`:

```sh
mkdir -p fuzz/work/rs_parse
python fuzz/fuzz_rs_parse.py -max_total_time=300 -max_len=4096 \
  -artifact_prefix=fuzz/artifacts/rs_parse- fuzz/work/rs_parse fuzz/corpus/rs_parse
```

New inputs go to `fuzz/work/` (git-ignored), never into the seed corpus.
A crash writes `fuzz/artifacts/<target>-crash-*`; replay it with
`python fuzz/fuzz_<target>.py <file>`, fix the library, and pin the input
in `tests/test_fuzz_regressions.py`.

CI: `.github/workflows/fuzz.yml` runs every target for 60 s on pull
requests and pushes to main, 600 s nightly, and any length by
`workflow_dispatch`; crashing inputs are uploaded as artifacts.
