//! emitrust-gx -- a bijective Ghidra-pseudo-C <=> safe-Rust path (FR-264).
//!
//! THIS FILE MUST STAY FIRST in the meson source list: meson's rust backend
//! takes the first `.rs` as the crate root and resolves the rest through `mod`
//! declarations, discovering them via rustc's `--emit=dep-info`. Measured in
//! FR-264's S1 spike: the other sources get NO ninja build-order edge, so a
//! GENERATED `.rs` in that list would race. Static `files()` only.
//!
//! FR-265 is the wiring increment: the CLI surface, locations and diagnostics
//! exist, and every input is refused with a located `unsupported:` diagnostic.
//! That is the honest floor -- the parsers DEFINE the subset (FR-249's rule),
//! so until FR-267 lands a parser, nothing is in the subset.

#![forbid(unsafe_code)]

mod loc;

use loc::{Diag, FileId, Loc};
use std::process::ExitCode;

// meson's rust backend runs rustc directly, so there is NO cargo environment and
// no CARGO_PKG_VERSION. Keep the version a plain const; FR-265 can wire it to a
// meson configure_file later if it ever needs to track project(version:).
const VERSION: &str = "0.1.0-fr265";

const USAGE: &str = "\
usage: emitrust-gx [options] SRC...

  --from=gc|rust            input language (default: gc)
  --emit=STAGE              unit|kernel|cfg|structure|rust|gc|crate (default: crate)
  -o PATH                   output file or crate directory
  --build                   cargo build --release --offline the emitted crate
  --check-roundtrip         check bijection laws 1 and 2 on the input
  --interp                  run the Kernel interpreter (law 3a reference leg)
  --recover                 unsupported items become unimplemented!() stubs + PORTING.md
  --allow-halt=panic        lower halt_baddata() to a loud panic! instead of refusing
  --check-addr-independence run the crate twice with different arena bases and diff
  --stats                   include counters (e.g. labels emitted per function)
  --version                 print version and exit
  --help                    print this message and exit
";

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
enum Emit {
    Unit,
    Kernel,
    Cfg,
    Structure,
    Rust,
    Gc,
    Crate,
}

impl Emit {
    fn parse(s: &str) -> Option<Emit> {
        Some(match s {
            "unit" => Emit::Unit,
            "kernel" => Emit::Kernel,
            "cfg" => Emit::Cfg,
            "structure" => Emit::Structure,
            "rust" => Emit::Rust,
            "gc" => Emit::Gc,
            "crate" => Emit::Crate,
            _ => return None,
        })
    }
}

#[derive(Default)]
struct Opts {
    inputs: Vec<std::ffi::OsString>,
    out: Option<std::ffi::OsString>,
    from_rust: bool,
    emit: Option<Emit>,
    build: bool,
    check_roundtrip: bool,
    interp: bool,
    recover: bool,
    stats: bool,
    allow_halt_panic: bool,
    check_addr_independence: bool,
}

/// Hand-rolled argument parsing, mirroring `tools/emitrust-bx/emitrust_bx/cli.py`
/// so the two tools are argv-siblings and `test/harness/ledger_runner.py` can
/// drive either. No `clap`: the crate is std-only by policy (FR-264), because
/// the flake provides only cargo/rustc and the one in-repo Cargo.toml that
/// pulls crates.io builds solely off ambient host registry state.
///
/// Reads `args_os`, never `args`. Measured in S4: `std::env::args()` PANICS on
/// non-UTF-8 argv, which aborted an emitted crate (rc 134) where the native
/// binary printed normally. C argv is bytes.
fn parse_args(argv: Vec<std::ffi::OsString>) -> Result<Opts, String> {
    let mut o = Opts::default();
    let mut it = argv.into_iter().skip(1);
    while let Some(a) = it.next() {
        let s = a.to_string_lossy().into_owned();
        match s.as_str() {
            "--help" | "-h" => {
                print!("{USAGE}");
                std::process::exit(0);
            }
            "--version" => {
                println!("emitrust-gx {VERSION}");
                std::process::exit(0);
            }
            "--build" => o.build = true,
            "--check-roundtrip" => o.check_roundtrip = true,
            "--interp" => o.interp = true,
            "--recover" => o.recover = true,
            "--stats" => o.stats = true,
            "--check-addr-independence" => o.check_addr_independence = true,
            "--allow-halt=panic" => o.allow_halt_panic = true,
            "-o" => o.out = Some(it.next().ok_or("-o requires a path")?),
            _ if s.starts_with("--from=") => match &s[7..] {
                "gc" => o.from_rust = false,
                "rust" => o.from_rust = true,
                other => return Err(format!("unknown --from value {other:?} (gc|rust)")),
            },
            _ if s.starts_with("--emit=") => {
                o.emit = Some(
                    Emit::parse(&s[7..]).ok_or_else(|| format!("unknown --emit stage {:?}", &s[7..]))?,
                );
            }
            _ if s.starts_with('-') && s != "-" => return Err(format!("unknown option {s:?}")),
            _ => o.inputs.push(a),
        }
    }
    if o.inputs.is_empty() {
        return Err("no input files".into());
    }
    Ok(o)
}

fn main() -> ExitCode {
    let opts = match parse_args(std::env::args_os().collect()) {
        Ok(o) => o,
        Err(e) => {
            eprintln!("emitrust-gx: error: {e}");
            eprint!("{USAGE}");
            return ExitCode::FAILURE;
        }
    };

    // FR-265 floor: the subset is empty until FR-267 lands a parser, so every
    // input is refused -- LOCATED, and with no output file written. "A located
    // rejection is an acceptable floor; silently wrong or silently unbuildable
    // is not."
    let mut failed = false;
    for (i, input) in opts.inputs.iter().enumerate() {
        let path = input.to_string_lossy();
        let lang = if opts.from_rust { "canonical Rust" } else { "Ghidra pseudo-C" };
        let mut diags = vec![Diag::unsupported(
            Loc { file: FileId(i as u32), line: 1, col: 1, addr: None },
            &format!(
                "{lang} input is not yet parsed; emitrust-gx has no Kernel subset until FR-267"
            ),
        )];
        eprint!("{}", loc::render(&path, &mut diags));
        failed = true;
    }

    // A refusal must leave NO output file -- pinned by test/Ghidra/Reject/*.
    debug_assert!(
        opts.out.as_ref().map_or(true, |p| !std::path::Path::new(p).exists()),
        "a rejected input must not have produced an output file"
    );

    if failed {
        ExitCode::FAILURE
    } else {
        ExitCode::SUCCESS
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::OsString;

    fn argv(xs: &[&str]) -> Vec<OsString> {
        std::iter::once(OsString::from("emitrust-gx"))
            .chain(xs.iter().map(OsString::from))
            .collect()
    }

    #[test]
    fn emit_stages_round_trip_their_spelling() {
        for s in ["unit", "kernel", "cfg", "structure", "rust", "gc", "crate"] {
            assert!(Emit::parse(s).is_some(), "stage {s} must parse");
        }
        assert!(Emit::parse("mlir").is_none(), "stages not in the ladder must be refused");
    }

    #[test]
    fn argv_siblings_with_emitrust_cc() {
        // The exact shape test/harness/ledger_runner.py invokes.
        let o = parse_args(argv(&["--emit=crate", "a.c", "-o", "d", "--build"])).unwrap();
        assert_eq!(o.emit, Some(Emit::Crate));
        assert!(o.build);
        assert_eq!(o.inputs.len(), 1);
        assert_eq!(o.out, Some(OsString::from("d")));
    }

    /// S4's measured divergence: argv is BYTES, not UTF-8. Parsing must not
    /// panic on a non-UTF-8 argument the way `std::env::args()` does.
    #[test]
    fn non_utf8_argv_is_accepted() {
        use std::os::unix::ffi::OsStringExt;
        let bad = OsString::from_vec(vec![b'1', b'2', 0xff, b'.', b'c']);
        let o = parse_args(vec![OsString::from("emitrust-gx"), bad.clone()]).unwrap();
        assert_eq!(o.inputs, vec![bad]);
    }

    #[test]
    fn unknown_options_and_empty_input_are_errors() {
        assert!(parse_args(argv(&["--nope", "a.c"])).is_err());
        assert!(parse_args(argv(&["--emit=bogus", "a.c"])).is_err());
        assert!(parse_args(argv(&["--from=cpp", "a.c"])).is_err());
        assert!(parse_args(argv(&[])).is_err(), "no inputs is an error, not a silent success");
        assert!(parse_args(argv(&["-o"])).is_err(), "-o needs its operand");
    }
}
