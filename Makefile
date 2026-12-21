# Thin routing layer to the project's REAL oracle (this is a meson + lit
# project, not a cargo one): `make verify` must run the full lit suite --
# EndToEnd byte-diffs, the conformance ledgers (CTestSuite, Cpp17Suite,
# CppStdSuite), dialect round-trips, Driver goldens. `cargo build`
# success alone cannot see a miscompile.
#
# The checked-out build/ directory is meson-configured (tools land in
# build/tools/).

.PHONY: verify build
build:
	nix develop -c meson compile -C build
verify: build
	nix develop -c meson test -C build --print-errorlogs

# atheris fuzz targets for the emitrust-bx Python front end
# (tools/emitrust-bx/fuzz/README.md). Needs atheris (tools/emitrust-bx/fuzz/requirements.txt).
FUZZ_SECONDS ?= 60
FUZZ_TARGETS ?= lex rs_parse_surface rs_parse cxx_type std_format
PYTHON ?= python3
.PHONY: py-fuzz
py-fuzz:
	cd tools/emitrust-bx && for t in $(FUZZ_TARGETS); do \
	  mkdir -p fuzz/work/$$t fuzz/artifacts && \
	  $(PYTHON) fuzz/fuzz_$$t.py -max_total_time=$(FUZZ_SECONDS) \
	    -max_len=4096 -timeout=25 -artifact_prefix=fuzz/artifacts/$$t- \
	    fuzz/work/$$t fuzz/corpus/$$t || exit 1; \
	done
