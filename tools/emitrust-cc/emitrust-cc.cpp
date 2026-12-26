//===- emitrust-cc.cpp - C-to-Rust transpiler driver ----------*- C++ -*-===//
//
// Part of the EmitRust project.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
/// \file
/// This file is the imperative shell of emitrust-cc, the end-to-end C-to-Rust
/// transpiler driver. It parses the command line, imports the C input with
/// the ImportC library, runs the pinned pass pipeline
/// (mem2reg, canonicalize, lift-cf-to-scf, canonicalize,
/// convert-to-emitrust; --check-range-refinement additionally runs the
/// observational emitrust-range-refinement-check pass on the
/// pre-conversion stage), and emits one of:
///   --emit=item-graph
///                  the FR-40 whole-project program item graph, computed
///                  from the clang ASTs alone — no import, no pass, no
///                  emission — so it is available even for projects the
///                  importer rejects;
///   --emit=coloring
///                  the FR-41 three-color lattice over that graph (which
///                  items are inside the supported subset, which are only
///                  blocked by a stubbable callee, and which are blocked
///                  outright, each with the chain of items to blame), also
///                  pure-AST and for the same reason;
///   --emit=import  the raw imported MLIR module, before any pass;
///   --emit=mlir    the MLIR module after the full pass pipeline;
///   --emit=rust    Rust source text, identical to the crate root
///                  --emit=crate would write (src/main.rs when the input
///                  defines main, else src/lib.rs);
///   --emit=crate   a complete cargo crate directory (the default) — a
///                  BINARY crate when the input defines main and a LIBRARY
///                  crate when it does not (FR-51; --crate-type overrides
///                  the choice) — with --build optionally invoking
///                  `cargo build --release --offline` on the result, and
///                  --incremental (FR-44) additionally recovering from
///                  unsupported items and writing PORTING.md /
///                  emitrust-progress.json beside the crate;
///   --emit=search  the FR-43 frontier-search trace alone — which candidate
///                  subsets were tried, what each import attempt learned,
///                  and which subset won — for a project that need not
///                  define main.
/// With --search, --emit=crate --incremental picks the crate's item set with
/// that same search instead of taking whatever the first recovering import
/// happened to accept.
/// With --link (FR-58 slice 1) there is no import and no pass pipeline at
/// all: the positional inputs are OBJECT files carrying per-TU emitrust
/// shards (`.emitrust` section, `.emitrust.mlirbc` sidecar fallback) or
/// shard files named directly, which are merged in link-line order by the
/// functional core in LinkMerge.h and fed to the same --emit=rust/crate
/// emission below.
/// The inputs are either positional source paths with hand-passed
/// -I/-isystem/--extra-arg flags (the historical surface), or, with
/// --compdb <dir-or-file>, a real compile_commands.json that supplies both
/// the source list and each file's flags and language (FR-45); the two
/// combine, a positional list with --compdb selecting a subset of the
/// database's files.
/// All content rendering is delegated to the pure functions in
/// CrateEmitter.h; this file owns diagnostics, filesystem writes, and
/// process invocation. Any failure produces a located diagnostic and a
/// nonzero exit code; no partial output is ever kept.
//
//===----------------------------------------------------------------------===//

#include "ActorLiftPlan.h"
#include "ActorPlan.h"
#include "CrateEmitter.h"
#include "LinkMerge.h"
#include "Partition.h"
#include "ProgressReport.h"
#include "RatchetReport.h"

#include "EmitRust/CSymbolNaming.h"
#include "EmitRust/Conversion/ActorLift.h"
#include "EmitRust/Conversion/ActorThread.h"
#include "EmitRust/Conversion/ConvertToEmitRust.h"
#include "EmitRust/Conversion/LowerContainers.h"
#include "EmitRust/Conversion/LowerExternalRequirements.h"
#include "EmitRust/Conversion/LoweringPipeline.h"
#include "EmitRust/Conversion/RangeRefinementCheck.h"
#include "EmitRust/EmitRustDialect.h"
#include "EmitRust/EmitRustOps.h"
#include "EmitRust/ImportC.h"
#include "EmitRust/Project/FrontierSearch.h"
#include "EmitRust/Project/ItemColoring.h"
#include "EmitRust/Project/ItemGraph.h"
#include "EmitRust/Project/SectionTable.h"
#include "EmitRust/ShardMetadata.h"

#include "mlir/Conversion/ControlFlowToSCF/ControlFlowToSCF.h"
#include "mlir/Dialect/SCF/IR/SCF.h"
#include "mlir/Dialect/UB/IR/UBOps.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/Location.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/IR/OwningOpRef.h"
#include "mlir/IR/Verifier.h"
#include "mlir/Parser/Parser.h"
#include "mlir/Pass/PassManager.h"
#include "mlir/Support/FileUtilities.h"
#include "mlir/Transforms/Passes.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/ErrorOr.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/InitLLVM.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Program.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/ToolOutputFile.h"
#include "llvm/Support/raw_ostream.h"

#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

namespace {

/// The output kinds selectable with --emit.
///
/// `ItemGraph`, `Coloring` and `ActorPlan` are the odd ones out: every other
/// kind is a stage of the import-and-lower pipeline, while those three are
/// parallel, pure-AST analyses that never build a module. They are handled
/// before the import for exactly that reason — all are meant to be
/// obtainable for a project the importer cannot yet translate, which for the
/// coloring is the whole point (an all-Green project needs no coloring).
enum class EmitKind {
  ItemGraph,
  Coloring,
  Import,
  MLIR,
  Rust,
  Crate,
  Search,
  RejectionReport,
  Ratchet,
  ActorPlan,
};

/// Whether `kind` is one of the pure-AST project analyses, i.e. produced
/// without an MLIR context, an import, or a pass. `ActorPlan` qualifies
/// because it is a pure function of the FR-40 item graph: in source mode
/// the graph is built from the clang ASTs, and no import runs.
///
/// `Search` is deliberately NOT one of them even though it prints an
/// analysis: FR-43's whole method is to IMPORT candidate subsets, so it needs
/// the same machinery an ordinary compile does and simply keeps no module at
/// the end.
bool isProjectAnalysis(EmitKind kind) {
  return kind == EmitKind::ItemGraph || kind == EmitKind::Coloring ||
         kind == EmitKind::ActorPlan;
}

} // namespace

// Not `cl::OneOrMore`: with --compdb the database may supply the whole
// source list, so "no positional inputs" is legal there. The historical
// requirement is enforced explicitly in main() instead, which keeps the
// no---compdb command line exactly as strict as it was.
static llvm::cl::list<std::string>
    inputFilenames(llvm::cl::Positional, llvm::cl::desc("<input C files>"));

static llvm::cl::opt<std::string> compilationDatabasePath(
    "compdb",
    llvm::cl::desc(
        "Take the clang command line for each input from a "
        "compile_commands.json: <path> is either the database file itself "
        "or a directory containing one. Each file's flags -- include "
        "paths, macros, and its language (the entry's -x/-std) -- come "
        "from its database entry, resolved against that entry's "
        "'directory'; driver-only arguments (-c, -o, -M*) are filtered "
        "out. With no positional inputs, every file in the database is "
        "imported; with positional inputs, only those are, still with the "
        "database's flags. --extra-arg is appended after the database's "
        "arguments"),
    llvm::cl::value_desc("dir-or-file"), llvm::cl::init(""));

static llvm::cl::list<std::string>
    includeDirs("I", llvm::cl::Prefix,
                llvm::cl::desc("Add a directory to the include search path"),
                llvm::cl::value_desc("dir"));

static llvm::cl::list<std::string> systemIncludeDirs(
    "isystem",
    llvm::cl::desc("Add a directory to the system include search path"),
    llvm::cl::value_desc("dir"));

static llvm::cl::list<std::string>
    extraArgs("extra-arg",
              llvm::cl::desc("Additional clang argument, passed verbatim "
                             "(repeatable)"),
              llvm::cl::value_desc("arg"));

static llvm::cl::opt<std::string> crateNameOpt(
    "crate-name",
    llvm::cl::desc("Name of the emitted cargo crate (defaults to the single "
                   "input's stem, or the -o directory stem for several "
                   "inputs)"),
    llvm::cl::value_desc("name"), llvm::cl::init(""));

static llvm::cl::opt<EmitKind> emitKind(
    "emit", llvm::cl::desc("Output kind"),
    llvm::cl::values(
        clEnumValN(EmitKind::ItemGraph, "item-graph",
                   "Whole-project program item graph (FR-40): one 'node' "
                   "line per function/record/enum/global and one 'edge' "
                   "line per dependency, both sorted; computed from the "
                   "clang ASTs without importing"),
        clEnumValN(EmitKind::Coloring, "coloring",
                   "Three-color lattice over the item graph (FR-41): one "
                   "'item' line per function/record/enum/global giving its "
                   "color (green = it and its whole type closure are inside "
                   "the supported subset, yellow = it compiles but calls a "
                   "stubbed function, red = it cannot be emitted), the reason, "
                   "and for a non-green item the chain of items to blame down "
                   "to the one construct at fault; then a tally line. Also "
                   "computed from the clang ASTs without importing"),
        clEnumValN(EmitKind::Import, "import",
                   "Raw imported MLIR module, before any pass (debugging)"),
        clEnumValN(EmitKind::MLIR, "mlir",
                   "MLIR module after the full pass pipeline, i.e. the "
                   "emitter's input (debugging)"),
        clEnumValN(EmitKind::Rust, "rust",
                   "Rust source text, byte-identical to the crate root "
                   "--emit=crate would write: src/main.rs when the input "
                   "defines main (allow-header, translation, fn main "
                   "wrapper), else src/lib.rs (allow-header and the "
                   "translation with its exported items marked pub). "
                   "--crate-type applies here too"),
        clEnumValN(EmitKind::Crate, "crate",
                   "Complete cargo crate directory; -o names the crate "
                   "directory. An input that defines main emits a binary "
                   "crate, one that does not emits a library crate; see "
                   "--crate-type"),
        clEnumValN(EmitKind::Search, "search",
                   "FR-43 frontier-search trace: the candidate item subsets "
                   "the search tried, what each import attempt learned, the "
                   "subset that won and why every other item is out. Implies "
                   "--search; no crate and no module is written, and the "
                   "project need not define main"),
        clEnumValN(EmitKind::RejectionReport, "rejection-report",
                   "FR-60: aggregate the shard artifacts' FR-57d rejection "
                   "ledgers into the per-construct report that ranks what "
                   "semantic work buys the most frontier -- grouped by the "
                   "classifyBlocker tag, wordings tabulated with quoted "
                   "names normalized, deterministic. Requires --link; no "
                   "merge and no re-import runs, so it stays a pure "
                   "artifact query at kernel scale"),
        clEnumValN(EmitKind::Ratchet, "ratchet",
                   "FR-60: the per-project ratchet manifest -- admitted "
                   "items per shard and total, the FR-59 crate facts "
                   "(with --partition), and the per-tag rejection "
                   "snapshot. With --ratchet-baseline the manifest is "
                   "compared first: an admitted shrink or a condensation "
                   "growth is an error; growth passes, and the written "
                   "manifest is the update. Requires --link"),
        clEnumValN(EmitKind::ActorPlan, "actor-plan",
                   "FR-62: the actor decomposition plan -- one 'actor' line "
                   "per planned actor with its owned global cluster (plus "
                   "the '@stdout' pseudo-global for hosted output sinks), "
                   "one 'fn' line per defined function with its role "
                   "(arm/driver/free/cross), and a 'note' line per "
                   "condensation the decomposition forced. A pure function "
                   "of the FR-40 item graph: computed from the clang ASTs "
                   "without importing, or under --link from the shards' "
                   "stored FR-57d item-graph texts. --actor-map overrides "
                   "the default co-access clustering")),
    llvm::cl::init(EmitKind::Crate));

static llvm::cl::opt<emitrustcc::CrateTypeRequest> crateTypeOpt(
    "crate-type", llvm::cl::desc("Shape of the emitted crate (FR-51)"),
    llvm::cl::values(
        clEnumValN(emitrustcc::CrateTypeRequest::Auto, "auto",
                   "Decide from the input (the default): a project that "
                   "defines 'main' emits a BINARY crate -- src/main.rs and a "
                   "fn main wrapper, byte-identical to every crate emitted "
                   "before this flag existed -- and one that does not emits a "
                   "LIBRARY crate: src/lib.rs, a [lib] manifest section, no "
                   "wrapper, and 'pub' on the external-linkage items a caller "
                   "outside the crate must be able to reach"),
        clEnumValN(emitrustcc::CrateTypeRequest::Bin, "bin",
                   "Force a binary crate. An input that defines no 'main' is "
                   "a located error rather than a crate that cannot link"),
        clEnumValN(emitrustcc::CrateTypeRequest::Lib, "lib",
                   "Force a library crate even for an input that defines "
                   "'main', which then becomes an ordinary exported function "
                   "('c_main') rather than the crate's entry point")),
    llvm::cl::init(emitrustcc::CrateTypeRequest::Auto));

static llvm::cl::opt<bool> cAbiExportsFlag(
    "c-abi-exports",
    llvm::cl::desc(
        "FR-139: make the emitted LIBRARY crate reachable from a C host. "
        R"(Adds crate-type = ["cdylib"] to the [lib] section so cargo builds )"
        "a real shared object, and emits every ALL-SCALAR exported function "
        R"(as '#[no_mangle] pub extern "C" fn' so there is a bare symbol to )"
        "dlsym. All-scalar means every parameter and result is a builtin "
        "integer or floating-point type -- the subset that crosses the C ABI "
        "with no 'unsafe' and no shim. An exported function that is NOT "
        "all-scalar keeps its plain 'pub fn' and is reported with a located "
        "warning; it is never given a C signature it does not match, because "
        "rustc accepts the mismatch with only a warning and then miscompiles "
        "across the boundary. Off by default: with the flag absent every "
        "emitted crate is byte-identical to before it existed"),
    llvm::cl::init(false));

static llvm::cl::list<std::string> testEntryFlag(
    "test-entry",
    llvm::cl::desc(
        "FR-160: wrap this function in a generated '#[test]', so a C "
        "project's own test suite becomes a DIFFERENTIAL oracle -- 'cargo "
        "test' green means the C suite's assertions hold in the transpiled "
        "code. Repeatable. An entry returning an integer becomes "
        "assert_eq!(sym(), 0), the exit-code criterion meson and CTest "
        "already use; one returning nothing is run for its panics, which is "
        "how a transpiled body fails. An entry that cannot be called -- it "
        "takes arguments, it is generic over the Externals trait (link the "
        "shards first), it rendered as a method of an impl block, or it "
        "returns something that is not an exit code -- is NOT wrapped and is "
        "reported with a located warning, because a test that cannot fail is "
        "worse than no test. A recovered STUB is wrapped and '#[ignore]'d "
        "with its rejection diagnostic, so the gap is named in 'cargo test' "
        "output instead of being silently absent. Off by default: with no "
        "entry requested every emitted crate is byte-identical"),
    llvm::cl::value_desc("symbol"));

static llvm::cl::opt<std::string> testEntriesFlag(
    "test-entries",
    llvm::cl::desc(
        "FR-160: read --test-entry symbols from <file>, one per line; '#' "
        "starts a comment and anything after the first whitespace is "
        "ignored, so a discovery adapter can carry its provenance on the "
        "line. A symbol this module does not define is skipped SILENTLY "
        "(a file describes a whole project and is applied one translation "
        "unit at a time), whereas a symbol named by an explicit "
        "--test-entry is always reported. scripts/test-entries-meson.py "
        "generates this from a meson project's test registry"),
    llvm::cl::value_desc("file"), llvm::cl::init(""));

static llvm::cl::opt<std::string> testEntrySectionFlag(
    "test-entry-section",
    llvm::cl::desc(
        "FR-160: derive the --test-entry list from the project's own "
        "SECTION-REGISTERED test table, so a table-driven C suite needs no "
        "build system and no hand-written symbol list. Scans the sources "
        "again -- a second, purely analytical parse, exactly as the FR-40 "
        "item graph takes -- for file-scope objects carrying "
        "__attribute__((section(<name>))) and wraps every function whose "
        "address their initializers mention; systemd's "
        "_section_(\"SYSTEMD_TEST_TABLE\") registry is the motivating "
        "shape. The registration cannot be read back out of the converted "
        "module: the entry objects either sink into 'c_main' as locals or "
        "are eaten by the FR-62 actor lift, and the section name -- the "
        "only stable key, since the entry object's own name is "
        "macro-generated -- survives neither. Derived symbols join the "
        "--test-entry list and take all of its policy unchanged. A section "
        "no object carries is a located warning, never a silent success. "
        "Off by default: with no section requested every emitted crate is "
        "byte-identical"),
    llvm::cl::value_desc("name"), llvm::cl::init(""));

static llvm::cl::opt<std::string>
    outputPath("o",
               llvm::cl::desc("Output file for --emit=import/mlir/rust "
                              "('-' means stdout); output crate directory "
                              "for --emit=crate (required)"),
               llvm::cl::value_desc("path"), llvm::cl::init("-"));

static llvm::cl::opt<bool> linkFlag(
    "link",
    llvm::cl::desc(
        "FR-58 link step: the positional inputs are OBJECT files produced "
        "by the emitrust-clang shim (their `.emitrust` section carries the "
        "per-TU emitrust shard as MLIR bytecode; an object without the "
        "section falls back to the `<object>.emitrust.mlirbc` sidecar next "
        "to it) or `.mlirbc` shard files named directly, in any mix. The "
        "shards are merged in link-line order per the spike-proven FR-58 "
        "algorithm -- drop each `emitrust.extern_decl` declaration some "
        "shard defines (an obligation nobody defines is the "
        "undefined-symbol link error), dedup shared struct/enum/global "
        "definitions by symbol with first occurrence winning (a "
        "same-symbol shape mismatch is the shape-conflict link error), "
        "alpha-rename per-TU internal-linkage `tu0_` tags to link-line "
        "ordinals, concatenate -- and the merged module feeds the ordinary "
        "crate-emission path. No C source is parsed and no pass pipeline "
        "runs: the shards are already fully converted, which is the whole "
        "point (only --emit=rust and --emit=crate apply)"),
    llvm::cl::init(false));

static llvm::cl::opt<bool> partitionFlag(
    "partition",
    llvm::cl::desc(
        "FR-59: partition the --link result into a Cargo WORKSPACE of "
        "crates instead of one crate -- one library member per source "
        "directory by default (each shard's recorded `emitrust.source` "
        "path decides), the binary member holding the TU that defines "
        "`main`, path dependencies and `use <dep>::*;` imports wiring the "
        "members together through the FR-51 export rules. Boundaries the "
        "packaging cannot express CONDENSE with a warning instead of "
        "failing: dependency cycles (an SCC lands whole in one crate), "
        "globals referenced across the boundary (never exported), impl "
        "blocks away from their type's crate, and crates referencing into "
        "the binary member. Requires --link --emit=crate; without this "
        "flag the single-crate output is byte-identical to before FR-59"),
    llvm::cl::init(false));

static llvm::cl::opt<std::string> partitionMapPath(
    "partition-map",
    llvm::cl::desc("FR-59: override file for --partition. One `<path-prefix> "
                   "<crate-name>` pair per line; the LONGEST prefix matching a "
                   "shard's recorded source path assigns it to that crate, and "
                   "unmatched shards keep the per-directory default"),
    llvm::cl::value_desc("file"), llvm::cl::init(""));

static llvm::cl::opt<std::string> actorMapPath(
    "actor-map",
    llvm::cl::desc(
        "FR-62: override file for --emit=actor-plan. One `<symbol-prefix> "
        "<actor-name>` pair per line; the LONGEST prefix matching a "
        "global's symbol pins it to that actor (an exact symbol is just "
        "the longest possible prefix), and unmatched globals keep the "
        "co-access cluster default. Condensation runs after pinning, so "
        "an override can widen an actor but never split a cluster the "
        "writer/SCC rules require whole"),
    llvm::cl::value_desc("file"), llvm::cl::init(""));

static llvm::cl::opt<bool> verifyItemGraphRoundtripFlag(
    "verify-item-graph-roundtrip", llvm::cl::Hidden,
    llvm::cl::desc(
        "FR-62 F1a test oracle: after computing --emit=item-graph's text, "
        "parse it back through parseItemGraphText and require the re-print "
        "to be byte-identical; any mismatch (or parse failure) is an "
        "error. Output is unchanged when the check passes"),
    llvm::cl::init(false));

static llvm::cl::opt<bool> actorLiftFlag(
    "actor-lift",
    llvm::cl::desc(
        "FR-62 slice 4 (stage B, default ON; disable with "
        "--actor-lift=false): run the emitrust-actor-lift "
        "pass at the tail of the pipeline. Each certified actor cluster's "
        "mutable globals become fields of a synthesized struct owned by "
        "c_main, its arms become &mut-self methods, cross-actor clients "
        "thread one &mut parameter per actor, and driver-only globals "
        "become named main locals — no thread_local survives for any "
        "lifted global. Demoted actors (address-taken arms, poison "
        "merges, variadic monomorphs, library units) keep today's form "
        "with a printed warning. Under --link the lift runs on the "
        "merged module from the shards' stored item-graph metadata "
        "(FR-62 F1a, same-thread only); a link line with a metadata-less "
        "shard demotes every actor — with a note when the flag is "
        "explicit, silently under the default. Applies with --emit=mlir, "
        "--emit=rust and --emit=crate; the default is inert elsewhere"),
    llvm::cl::init(true));

/// FR-62 slice 5b: the actor RUNTIME flavor, applied to every eligible
/// lifted actor; F3's `--actor-mode-map` overrides it per actor (the
/// anchor op carries mode per actor, so the plumbing is driver-only).
enum class ActorModeRequest { SameThread, Threaded, Async };

static llvm::cl::opt<ActorModeRequest> actorModeFlag(
    "actor-mode",
    llvm::cl::desc("FR-62 slice 5b: the runtime flavor of the lifted actors"),
    llvm::cl::values(
        clEnumValN(ActorModeRequest::SameThread, "same-thread",
                   "the lift's default shape: actors are plain structs "
                   "owned by c_main, calls are direct method calls"),
        clEnumValN(ActorModeRequest::Threaded, "threaded",
                   "each eligible actor's state moves to a spawned "
                   "std::thread behind an mpsc mailbox; every call is a "
                   "message with a per-call typed reply channel, so "
                   "effect order equals program order. Requires the "
                   "actor lift (ownership lift is a MANDATORY "
                   "precondition: a threaded actor must own its state). "
                   "Thread-ineligible actors stay lifted same-thread "
                   "with a warning; lift-demoted actors keep today's "
                   "form silently"),
        clEnumValN(ActorModeRequest::Async, "async",
                   "the tokio task flavor (E4): each eligible actor's "
                   "state moves to a tokio task behind an unbounded "
                   "mailbox on a current_thread runtime; every call is "
                   "an async wrapper awaited IMMEDIATELY, so effect "
                   "order equals program order. A SEPARATELY EMITTED "
                   "crate flavor, never a cargo feature: the manifest "
                   "carries an unconditional tokio dependency and its "
                   "offline build fails loudly at resolution. Same "
                   "lift precondition and veto UX as threaded")),
    llvm::cl::init(ActorModeRequest::SameThread));

static llvm::cl::opt<std::string> actorModeMapPath(
    "actor-mode-map",
    llvm::cl::desc(
        "FR-62 F3: per-actor mode override file for the actor lift. One "
        "`<actor-name> <mode>` pair per line, where <actor-name> is the "
        "LIFTED actor type name (e.g. CounterActor) and <mode> is "
        "`threaded`, `async` or `same-thread`; an entry overrides the "
        "global --actor-mode for exactly that actor, and `same-thread` "
        "keeps it a plain lifted struct (no runtime anchor). A name "
        "matching no lifted actor warns and is ignored; a per-module "
        "threaded+async mix is a located error (one crate carries one "
        "actor_rt runtime flavor)"),
    llvm::cl::value_desc("file"), llvm::cl::init(""));

static llvm::cl::opt<std::string> ratchetBaselinePath(
    "ratchet-baseline",
    llvm::cl::desc(
        "FR-60: a committed ratchet manifest to compare --emit=ratchet's "
        "result against BEFORE writing it. An admitted-item shrink (total, "
        "per shard, or a shard vanishing) or a condensation-warning growth "
        "is an error; admitted growth passes with a note, and the written "
        "manifest is the update"),
    llvm::cl::value_desc("file"), llvm::cl::init(""));

static llvm::cl::opt<bool> buildFlag(
    "build",
    llvm::cl::desc("After writing the crate, run 'cargo build --release "
                   "--offline' on it (only valid with --emit=crate)"),
    llvm::cl::init(false));

static llvm::cl::opt<bool> recoverFlag(
    "recover",
    llvm::cl::desc(
        "Recoverable import (FR-42): instead of failing the whole compile at "
        "the first unsupported top-level declaration, record it, report it as "
        "a warning, and keep importing the rest. A rejected function whose "
        "signature still maps is replaced by a stub with that signature and "
        "an unimplemented!() body so its callers still compile; anything else "
        "is dropped. A summary of the recovered rejections is printed to "
        "stderr. Off by default, in which case the compile is byte-identical "
        "to one built without this flag"),
    llvm::cl::init(false));

static llvm::cl::opt<bool> preserveCNamesFlag(
    "preserve-c-names",
    llvm::cl::desc(
        "Emit C symbol spellings verbatim instead of renaming them to Rust "
        "convention. By default (FR-53) the emitted crate is renamed to "
        "idiomatic Rust -- functions and struct fields to snake_case, globals, "
        "statics, consts and enum variants to SCREAMING_SNAKE_CASE, and struct "
        "and enum types to UpperCamelCase -- so it compiles clean under the "
        "standard naming lints. This flag restores the historical verbatim "
        "spelling. A rename that would fold two distinct C names onto one Rust "
        "name is rejected with a located diagnostic; --preserve-c-names avoids "
        "it."),
    llvm::cl::init(false));

static llvm::cl::opt<bool> namespaceModulesFlag(
    "namespace-modules",
    llvm::cl::desc(
        "Emit each C++ namespace as a Rust `mod` instead of flattening it "
        "into a name prefix (FR-231). By default `namespace geo { namespace "
        "inner { int twice(int); } }` emits the single item "
        "`ns_geo_ns_inner_twice`, a spelling that degrades with nesting "
        "depth; under this flag the same input emits `mod geo { mod inner { "
        "fn twice(..) } }` and every use site spells `crate::geo::inner::"
        "twice`. Namespace REOPENING composes for free -- blocks are bucketed "
        "by path, so a namespace split across a header and an implementation "
        "file lands in ONE `mod`. An anonymous namespace becomes `mod anon`. "
        "Off by default, in which case the compile is byte-identical to one "
        "built without this flag"),
    llvm::cl::init(false));

static llvm::cl::opt<bool> deferExternalsFlag(
    "defer-externals",
    llvm::cl::desc(
        "Deferred-externals import mode (FR-57a), the per-TU import mode for "
        "the FR-56/FR-57 shim path: a referenced external symbol that no "
        "imported translation unit defines becomes a declaration stub marked "
        "'emitrust.extern_decl' -- an undefined extern global materializes "
        "as a declaration-only emitrust.global, and a referenced body-less "
        "function keeps its declaration -- instead of failing the import. "
        "The emitted module carries those stubs as link-time obligations the "
        "FR-58 link step must resolve, so this mode is incompatible with "
        "direct crate emission: the Rust emitter refuses a module still "
        "carrying a stub with a located error. Off by default, in which case "
        "the compile is byte-identical to one built without this flag"),
    llvm::cl::init(false));

static llvm::cl::opt<bool> incrementalFlag(
    "incremental",
    llvm::cl::desc(
        "Incremental crate output (FR-44, only valid with --emit=crate): "
        "IMPLIES --recover, so a project only partially inside the supported "
        "subset still yields a crate that BUILDS, and additionally writes two "
        "progress artifacts into the crate directory -- PORTING.md, a "
        "human-readable table of every project item with its porting status, "
        "blocker tag and source location, ranked by blocker; and "
        "emitrust-progress.json, the same data machine-readable with totals, "
        "so two runs can be diffed item by item. The item inventory is the "
        "FR-40 project item graph, so the denominator counts what the project "
        "HAS, not just what the importer reached. Without this flag the "
        "compile is byte-identical to one built without it"),
    llvm::cl::init(false));

static llvm::cl::opt<bool> searchFlag(
    "search",
    llvm::cl::desc(
        "Frontier tree search (FR-43, only valid with --emit=crate "
        "--incremental, and implied by --emit=search): instead of keeping "
        "whatever the first recovering import happens to accept, search over "
        "SETS of admitted items for the largest subset that really imports. "
        "The root candidate is every item the FR-41 coloring calls Green or "
        "Yellow; each candidate is probed by a real recovering import, every "
        "rejection it reports is a fact the next candidate accounts for, and "
        "candidates are scored lexicographically by items emitted for real, "
        "then stub count, then representation cost. Bounded by "
        "--max-search-nodes and reproducible run to run. This matters most "
        "when a recovering import FAILS outright -- one item dropped can "
        "leave the project referencing a symbol nobody defines, which is a "
        "whole-program error no per-item recovery can undo -- where without "
        "it --incremental produces no crate at all"),
    llvm::cl::init(false));

static llvm::cl::opt<unsigned> maxSearchNodes(
    "max-search-nodes",
    llvm::cl::desc("Maximum number of candidate subsets the FR-43 search may "
                   "IMPORT (default 8). The import dominates the cost, so "
                   "this is the bound that bounds the run time; a project "
                   "whose coloring is exact converges after one"),
    llvm::cl::value_desc("n"), llvm::cl::init(8));

static llvm::cl::opt<std::string> searchTracePath(
    "search-trace",
    llvm::cl::desc("Write the FR-43 search trace to <path> ('-' means "
                   "stderr): one line per candidate probed, per fact learned, "
                   "per candidate pruned, then the winning item set and the "
                   "reason every other item is out. This is how \"why did it "
                   "stop there\" is answered. With --emit=search the trace is "
                   "the output and this flag is unnecessary"),
    llvm::cl::value_desc("path"), llvm::cl::init(""));

static llvm::cl::opt<bool> checkCanonicalRoundTrip(
    "check-canonical-roundtrip",
    llvm::cl::desc(
        "Run the emitrust-canonical-roundtrip verification pass FIRST, on "
        "the front end's module before any lowering stage: prints it to "
        "MLIR's canonical generic form, parses that back into a fresh "
        "context, re-prints it, and fails the compile with a located "
        "diagnostic naming the first differing line if the two texts are "
        "not identical. Mutates nothing, so it can only pass silently or "
        "fail loudly -- emitted Rust is byte-identical either way (off by "
        "default)"),
    llvm::cl::init(false));

static llvm::cl::opt<bool> checkRangeRefinement(
    "check-range-refinement",
    llvm::cl::desc(
        "Run the emitrust-range-refinement-check verification pass on the "
        "pre-conversion stage of the pipeline (after lift-cf-to-scf and its "
        "canonicalize, i.e. on the exact input of convert-to-emitrust, the "
        "stage the checker analyzes by design): it clones that stage, "
        "converts the clone internally, and fails the compile with a "
        "located 'range refinement violation' diagnostic if any observable "
        "value's pre- and post-conversion integer ranges are disjoint (off "
        "by default)"),
    llvm::cl::init(false));

/// Prints one diagnostic (and its notes) to stderr as
/// `file:line:col: severity: message`, matching the format the lit tests
/// assert on. Diagnostics without a file location omit the prefix.
static void printDiagnostic(mlir::Diagnostic &diag) {
  auto printOne = [](mlir::Location loc, llvm::StringRef severity,
                     llvm::StringRef message) {
    if (auto fileLoc = llvm::dyn_cast<mlir::FileLineColLoc>(loc))
      llvm::errs() << fileLoc.getFilename().getValue() << ":"
                   << fileLoc.getLine() << ":" << fileLoc.getColumn() << ": ";
    llvm::errs() << severity << ": " << message << "\n";
  };
  llvm::StringRef severity = "error";
  switch (diag.getSeverity()) {
  case mlir::DiagnosticSeverity::Error:
    severity = "error";
    break;
  case mlir::DiagnosticSeverity::Warning:
    severity = "warning";
    break;
  case mlir::DiagnosticSeverity::Note:
    severity = "note";
    break;
  case mlir::DiagnosticSeverity::Remark:
    severity = "remark";
    break;
  }
  printOne(diag.getLocation(), severity, diag.str());
  for (mlir::Diagnostic &note : diag.getNotes())
    printOne(note.getLocation(), "note", note.str());
}

/// Runs the pinned lowering pipeline on `module`:
/// mem2reg -> canonicalize -> lift-cf-to-scf -> canonicalize ->
/// convert-to-emitrust. Pass verification catches any invalid intermediate
/// state; failures carry located diagnostics through the context.
///
/// With --check-range-refinement, the emitrust-range-refinement-check pass
/// is inserted right after the second canonicalize, i.e. immediately
/// before convert-to-emitrust — the exact "before" stage the checker's
/// primary mode is designed for (its internal clone pipeline runs only
/// convert-to-emitrust, so it must see post-lift IR: unlifted cf ops
/// cannot be legalized by the conversion alone). The pass is purely
/// observational — it clones the module and runs the conversion on the
/// clone internally — so the main pipeline continues unchanged after it;
/// a violation fails the compile with the pass's located diagnostic.
///
/// \param module the imported module to lower in place.
/// \returns success if every pass succeeded.
static mlir::LogicalResult runPipeline(mlir::ModuleOp module) {
  mlir::PassManager pm(module.getContext(), mlir::ModuleOp::getOperationName());
  // FR-130: the stage list lives in ONE place (buildLoweringPipeline); this
  // driver's only say over it is the two option fields.
  mlir::emitrust::LoweringPipelineOptions options;
  options.canonicalRoundTrip = checkCanonicalRoundTrip;
  options.checkRangeRefinement = checkRangeRefinement;
  // emitrust-cc emits a FINAL crate, so FR-52 resolves its unresolved
  // externals here rather than deferring them to a link step.
  options.lowerExternalRequirements = true;
  mlir::emitrust::buildLoweringPipeline(pm, options);
  return pm.run(module);
}

/// FR-52: the unresolved-external policy implied by `--crate-type`.
///
/// The mapping is the whole decision, stated once:
///  - `bin` — REJECT. A binary crate's `fn main` is not generic and has no
///    caller to supply an impl, so a requirement it cannot satisfy is a
///    compile-time error, exactly as before. Emitting a `todo!()` default
///    impl instead would turn that into a RUNTIME panic and would let FR-44
///    score an unrunnable crate as fully ported — the differential oracle
///    this project rests on would stop being able to tell the difference.
///  - `auto` — REJECT for a module that defines `c_main` (which `auto` turns
///    into a binary crate, so the reasoning above applies verbatim), and
///    TRAIT for one that does not. The importer applies the same `c_main`
///    predicate `selectCrateType` does, so the two cannot disagree.
///  - `lib` — TRAIT unconditionally. The user has already said the output is
///    a library; a library's whole job is to be linked against something,
///    and `c_main` in it is an ordinary exported function that a caller can
///    instantiate like any other.
static mlir::emitrust::ExternalRequirements externalRequirementsPolicy() {
  switch (crateTypeOpt) {
  case emitrustcc::CrateTypeRequest::Bin:
    return mlir::emitrust::ExternalRequirements::Reject;
  case emitrustcc::CrateTypeRequest::Lib:
    return mlir::emitrust::ExternalRequirements::Trait;
  case emitrustcc::CrateTypeRequest::Auto:
    return mlir::emitrust::ExternalRequirements::TraitWhenLibrary;
  }
  llvm_unreachable("covered switch");
}

/// Writes `content` to `path` ('-' means stdout) atomically with respect to
/// failure: the file is only kept once the full content has been written.
///
/// \param path the output file path or '-'.
/// \param content the complete file contents.
/// \returns success if the file was written and kept.
static mlir::LogicalResult writeFile(llvm::StringRef path,
                                     llvm::StringRef content) {
  std::string errorMessage;
  std::unique_ptr<llvm::ToolOutputFile> output =
      mlir::openOutputFile(path, &errorMessage);
  if (!output) {
    llvm::errs() << "error: " << errorMessage << "\n";
    return mlir::failure();
  }
  output->os() << content;
  output->keep();
  return mlir::success();
}

/// Prints `module` as MLIR text to `path` ('-' means stdout).
///
/// \param module the module to print.
/// \param path the output file path or '-'.
/// \returns success if the file was written.
static mlir::LogicalResult writeModule(mlir::ModuleOp module,
                                       llvm::StringRef path) {
  std::string text;
  llvm::raw_string_ostream os(text);
  // FR-135: not `module.print(os)`. Everything we write as MLIR text has to
  // be readable back by `emitrust-opt`, and the custom `cf.switch` assembly
  // cannot spell a case label above `i64::MAX`; see
  // `printRoundTrippableModule`.
  mlir::emitrust::printRoundTrippableModule(module, os);
  os << "\n";
  return writeFile(path, text);
}

/// Emits the cargo crate for `module` into the directory `outDir`: renders
/// `Cargo.toml` and the crate root first (pure, no partial output on a
/// translation failure), then creates the directories and writes both files.
///
/// FR-51: `type` decides the crate's shape and therefore the root's NAME —
/// `src/main.rs` for a binary crate, `src/lib.rs` for a library one. Both
/// files come from the pure renderers, so a library crate is not a special
/// case here beyond the file name.
///
/// \param module the fully converted module; must define `c_main` when
///        `type` is `CrateType::Bin`.
/// \param outDir the crate directory to create and populate.
/// \param crateName the cargo package name.
/// \param type the crate shape to emit.
/// \param cAbiExports FR-139: emit the cdylib manifest and give the
///        all-scalar exports the C ABI. Already validated to be false unless
///        `type` is `CrateType::Lib`.
/// \returns success if the whole crate was written.
/// FR-160: the requested test entry points, `--test-entry` first, then the
/// `--test-entries` file's. `fromFile` receives the file's symbols, which are
/// skipped silently when this module does not define them.
/// FR-160 Phase C: the symbols `--test-entry-section` derived from the
/// project's registration table, resolved ONCE in `main` (where the input
/// list and the clang arguments live) and read here, because both
/// `appendTestModule` call sites see only a `ModuleOp`. Empty when the flag
/// was not given, or when the scan matched no object.
static llvm::SmallVector<std::string> sectionTestEntries;
/// The number of objects that carried the requested section. Zero with the
/// flag given is the "no such table" warning: the caller asked for a table
/// and there is none, which is exactly the vacuous pass FR-160 forbids.
static unsigned sectionTestObjects = 0;

static llvm::SmallVector<std::string>
collectTestEntries(llvm::StringSet<> &fromFile) {
  llvm::SmallVector<std::string> entries;
  // DEDUP, on first occurrence, across all three sources. Not tidiness: two
  // identically named `fn` items in the generated module is an unbuildable
  // crate (rustc E0428). A section table arrives here already deduplicated,
  // but the same function can be named by hand AND registered, and clang's
  // double `InitListExpr` traversal plus FR-53 name folding both collapse
  // distinct AST references onto one emitted symbol.
  llvm::StringSet<> seen;
  auto append = [&](llvm::StringRef symbol) {
    if (seen.insert(symbol).second)
      entries.push_back(symbol.str());
  };
  for (const std::string &symbol : testEntryFlag)
    append(symbol);
  for (const std::string &symbol : sectionTestEntries)
    append(symbol);
  if (testEntriesFlag.empty())
    return entries;
  llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> buffer =
      llvm::MemoryBuffer::getFile(testEntriesFlag);
  if (!buffer) {
    llvm::errs() << "error: cannot read --test-entries file '"
                 << testEntriesFlag << "': " << buffer.getError().message()
                 << "\n";
    return entries;
  }
  llvm::SmallVector<llvm::StringRef> lines;
  (*buffer)->getBuffer().split(lines, '\n');
  for (llvm::StringRef line : lines) {
    llvm::StringRef symbol = line.split('#').first.trim();
    symbol = symbol.split(' ').first.split('\t').first;
    if (symbol.empty())
      continue;
    fromFile.insert(symbol);
    append(symbol);
  }
  return entries;
}

/// FR-160: was a generated test module requested at all?
///
/// The byte-identity guard for every emission path: with nothing requested,
/// no entry list is collected and no crate root is touched, which is what
/// keeps a run without the flags byte-identical to the run before this FR.
static bool testEntriesRequested() {
  return !testEntryFlag.empty() || !testEntriesFlag.empty() ||
         !testEntrySectionFlag.empty();
}

/// FR-160: turns the collected per-entry reports into LOCATED warnings.
///
/// FR-160 slice 1 split this out of `appendTestModule` because under
/// `--partition` the decision is per MEMBER while the judgement is
/// whole-WORKSPACE. An entry-point symbol lives in exactly one member (every
/// non-header op MOVES to exactly one crate module; only `emitrust.use` and
/// `emitrust.verbatim` are cloned), so applying the entry list to every
/// member and reporting per member would emit N-1 "no function of that name
/// in this crate" warnings for a symbol that is perfectly fine. The fold is
/// three tiers, keyed by symbol in ENTRY order so the output is a function of
/// the request and not of member order:
///
///   T1 wrapped somewhere -- no warning at all.
///   T2 else, found in some module but unwrappable -- one warning, against
///      THAT definition's own location. At most one module can define the
///      symbol; FR-160b's rename HINT can in principle point at a candidate
///      in more than one member, and the first in report order wins, so the
///      output is still exactly one warning.
///   T3 else, nothing in any module bears on the request -- silent when the
///      symbol came from a `--test-entries` file (a whole-project registry
///      names every unit's tests), otherwise ONE warning at `foldLoc`.
///
/// \param foldLoc where a found-nowhere symbol is reported. Under
///        `--partition` this must be the MERGED module's location: a member
///        module is created with `UnknownLoc` and renders as `<unknown>:0:`,
///        which is not located in any useful sense.
/// \param entries the requested symbols, in request order.
/// \param fromFile the symbols a `--test-entries` file contributed.
/// \param reports every report from every module rendered, in any order.
static void
reportTestEntries(mlir::Location foldLoc, llvm::ArrayRef<std::string> entries,
                  const llvm::StringSet<> &fromFile,
                  llvm::ArrayRef<emitrustcc::TestEntryReport> reports) {
  for (const std::string &entry : entries) {
    const emitrustcc::TestEntryReport *located = nullptr;
    const emitrustcc::TestEntryReport *absent = nullptr;
    bool wrapped = false;
    for (const emitrustcc::TestEntryReport &report : reports) {
      if (report.symbol != entry)
        continue;
      if (report.skipReason.empty()) {
        wrapped = true;
        break;
      }
      if (report.op && !located)
        located = &report;
      else if (!report.op && !absent)
        absent = &report;
    }
    if (wrapped)
      continue;
    if (located) {
      mlir::emitWarning(located->op->getLoc())
          << "FR-160: no test emitted for '" << entry
          << "': " << located->skipReason;
      continue;
    }
    if (!absent)
      continue;
    // A whole-project entries file names every unit's tests; only the ones
    // the caller asked for by hand are worth a diagnostic when absent.
    //
    // FR-160b: this suppression is reached ONLY when no module had anything to
    // say about the symbol (a located report takes the branch above). That is
    // the fix for the worst of the silent request-ignores: a registry written
    // in C spellings -- which is what scripts/test-entries-meson.py's default
    // mode produces -- used to yield zero coverage and zero words for every
    // renamed symbol, because the file source suppressed even the warning.
    if (fromFile.contains(entry))
      continue;
    mlir::emitWarning(foldLoc) << "FR-160: no test emitted for '" << entry
                               << "': " << absent->skipReason;
  }
}

/// FR-160: appends the generated `#[cfg(test)] mod` to `source` and reports
/// every entry point that could not be wrapped.
///
/// The single-module shape: render and fold over exactly one module, so the
/// fold above degenerates to "one report per entry" and the diagnostics are
/// what Phase A emitted. The workspace shape lives in
/// `emitPartitionedWorkspace`, which renders per member and folds once.
///
/// With no entry requested this returns before touching `source`, which is
/// what keeps every crate emitted without the flag byte-identical.
static void appendTestModule(mlir::ModuleOp module, std::string &source) {
  if (!testEntriesRequested())
    return;
  // FR-160 Phase C: a requested table that no object carries produces no
  // report to hang a diagnostic on, so it gets its own. Reported here rather
  // than at the scan so it is located in the module, like every other FR-160
  // diagnostic. Deliberately NOT in the shared fold: the section flag is
  // rejected under `--link`, and `--partition` requires `--link`, so this
  // warning cannot arise on the workspace path at all.
  if (!testEntrySectionFlag.empty() && sectionTestObjects == 0)
    mlir::emitWarning(module->getLoc())
        << "FR-160: --test-entry-section='" << testEntrySectionFlag
        << "' matched no object; no test entry point was registered in that "
           "section";
  llvm::StringSet<> fromFile;
  llvm::SmallVector<std::string> entries = collectTestEntries(fromFile);
  llvm::SmallVector<emitrustcc::TestEntryReport> reports;
  source += emitrustcc::renderTestModule(module, entries, reports);
  reportTestEntries(module->getLoc(), entries, fromFile, reports);
}

static mlir::LogicalResult emitCrate(mlir::ModuleOp module,
                                     llvm::StringRef outDir,
                                     llvm::StringRef crateName,
                                     emitrustcc::CrateType type,
                                     bool cAbiExports) {
  mlir::FailureOr<std::string> rootRs =
      emitrustcc::renderCrateRoot(module, type, cAbiExports);
  if (mlir::failed(rootRs))
    return mlir::failure();
  appendTestModule(module, *rootRs);
  // FR-62 slice 5c: an async actor runtime anchor selects the tokio
  // manifest flavor (unconditional dependency, E4); the manifest tracks
  // the module, so a run whose every actor demoted keeps the default,
  // offline-buildable manifest.
  std::string cargoToml = emitrustcc::renderCargoToml(
      crateName, type, emitrustcc::hasAsyncActorRuntime(module), cAbiExports);

  llvm::SmallString<256> srcDir(outDir);
  llvm::sys::path::append(srcDir, "src");
  if (std::error_code ec = llvm::sys::fs::create_directories(srcDir)) {
    llvm::errs() << "error: cannot create directory '" << srcDir
                 << "': " << ec.message() << "\n";
    return mlir::failure();
  }

  llvm::SmallString<256> tomlPath(outDir);
  llvm::sys::path::append(tomlPath, "Cargo.toml");
  llvm::SmallString<256> rootPath(srcDir);
  llvm::sys::path::append(rootPath, emitrustcc::crateRootFileName(type));
  if (mlir::failed(writeFile(tomlPath, cargoToml)))
    return mlir::failure();
  return writeFile(rootPath, *rootRs);
}

/// Reports the one invalid FR-51 crate shape: a BINARY crate for a module
/// that defines no `c_main`.
///
/// `--crate-type=auto` can never reach this — it selects `Lib` in exactly
/// that case — so the diagnostic is only ever produced by an explicit
/// `--crate-type=bin`. It is deliberately kept as an error rather than being
/// silently downgraded to a library: the user asked for an executable, and a
/// binary crate with no entry point does not link, so quietly handing back
/// something else would answer a question that was not asked.
///
/// \param module the fully converted module.
/// \param type the selected crate shape.
/// \returns success unless a binary crate was requested without a `main`.
static mlir::LogicalResult diagnoseCrateType(mlir::ModuleOp module,
                                             emitrustcc::CrateType type) {
  if (type != emitrustcc::CrateType::Bin || emitrustcc::hasCMain(module))
    return mlir::success();
  module.emitError()
      << "cannot emit a binary crate: the input does not define a 'main' "
         "function (imported as 'c_main'). Drop --crate-type=bin to emit a "
         "library crate instead";
  return mlir::failure();
}

/// FR-139: reports `--c-abi-exports` asked of a BINARY crate.
///
/// A binary crate exports nothing at all — FR-51 keeps every one of its items
/// private, which is what makes the pre-FR-51 output byte-identical — so there
/// is no surface for a C-ABI symbol to sit on, and the cdylib manifest line
/// has no `[lib]` section to join. Silently ignoring the flag would hand back
/// an executable and let the user discover at dlsym time, in some other
/// harness, that nothing was exported; so this is an error, located on the
/// module, that names the way out.
///
/// The flag's mode-level validation (`--emit=crate`/`--emit=rust`, and the
/// `--partition` conflict) has already run on the command line; only the
/// shape, which needs the module, is left to here.
///
/// \param module the fully converted module.
/// \param type the selected crate shape.
/// \param cAbiExports whether `--c-abi-exports` was requested.
/// \returns success unless a C-ABI export set was asked of a binary crate.
static mlir::LogicalResult diagnoseCAbiExports(mlir::ModuleOp module,
                                               emitrustcc::CrateType type,
                                               bool cAbiExports) {
  if (!cAbiExports || type != emitrustcc::CrateType::Bin)
    return mlir::success();
  module.emitError()
      << "--c-abi-exports needs a library crate, but this input emits a "
         "BINARY one. Pass --crate-type=lib to export its functions instead";
  return mlir::failure();
}

/// Writes the two FR-44 progress artifacts into the crate directory that
/// `emitCrate` has already created: `PORTING.md` and
/// `emitrust-progress.json`. Both are rendered by the pure functions in
/// ProgressReport.h; this function only names the files and writes them.
///
/// They live INSIDE the crate directory on purpose: the report describes that
/// exact crate, and cargo ignores unknown files at a package root, so the
/// crate still builds with them present.
///
/// \param outDir the crate directory written by emitCrate.
/// \param report the joined per-item report.
/// \returns success if both files were written.
static mlir::LogicalResult
writeProgressArtifacts(llvm::StringRef outDir,
                       const emitrustcc::ProgressReport &report) {
  llvm::SmallString<256> portingPath(outDir);
  llvm::sys::path::append(portingPath, "PORTING.md");
  llvm::SmallString<256> jsonPath(outDir);
  llvm::sys::path::append(jsonPath, "emitrust-progress.json");
  if (mlir::failed(
          writeFile(portingPath, emitrustcc::renderPortingMarkdown(report))))
    return mlir::failure();
  return writeFile(jsonPath, emitrustcc::renderProgressJson(report));
}

/// Runs `cargo build --release --offline` on the crate in `outDir` by
/// pointing cargo at its manifest (equivalent to running in the crate
/// directory: the target directory lands in `<outDir>/target`). Cargo is
/// located on PATH; a clear error is produced when it is absent or the
/// build fails.
///
/// \param outDir the crate directory written by emitCrate.
/// \returns success if the build completed with exit code zero.
static mlir::LogicalResult buildCrate(llvm::StringRef outDir) {
  llvm::ErrorOr<std::string> cargo = llvm::sys::findProgramByName("cargo");
  if (!cargo) {
    llvm::errs() << "error: cannot find 'cargo' on PATH: "
                 << cargo.getError().message() << "\n";
    return mlir::failure();
  }

  llvm::SmallString<256> manifestPath(outDir);
  llvm::sys::path::append(manifestPath, "Cargo.toml");
  llvm::SmallVector<llvm::StringRef, 8> args = {
      "cargo",     "build",           "--release",
      "--offline", "--manifest-path", manifestPath};

  std::string errMsg;
  bool executionFailed = false;
  int result =
      llvm::sys::ExecuteAndWait(*cargo, args, /*Env=*/std::nullopt,
                                /*Redirects=*/{}, /*SecondsToWait=*/0,
                                /*MemoryLimit=*/0, &errMsg, &executionFailed);
  if (executionFailed || result != 0) {
    llvm::errs() << "error: cargo build failed";
    if (result > 0)
      llvm::errs() << " with exit code " << result;
    if (!errMsg.empty())
      llvm::errs() << ": " << errMsg;
    llvm::errs() << "\n";
    return mlir::failure();
  }
  return mlir::success();
}

//===----------------------------------------------------------------------===//
// FR-58 -- the link step's imperative shell
//===----------------------------------------------------------------------===//

/// One parsed link-line shard plus the name that attributes it in
/// link-step reporting: the input path itself, or `<archive>(<member>)`
/// for an expanded archive member.
struct LoadedShard {
  mlir::OwningOpRef<mlir::ModuleOp> module;
  std::string name;
};

/// Parses one shard payload — copied into its own buffer named `bufferName`,
/// because payloads point into files that die before the parsed module's
/// string attrs and parser diagnostics do — and appends it to `shards`.
static mlir::LogicalResult
parseLoadedShard(llvm::StringRef payload, const llvm::Twine &bufferName,
                 mlir::MLIRContext &context,
                 llvm::SmallVectorImpl<LoadedShard> &shards) {
  std::string name = bufferName.str();
  llvm::SourceMgr sourceMgr;
  sourceMgr.AddNewSourceBuffer(
      llvm::MemoryBuffer::getMemBufferCopy(payload, name), llvm::SMLoc());
  mlir::ParserConfig parserConfig(&context);
  mlir::OwningOpRef<mlir::ModuleOp> shard =
      mlir::parseSourceFile<mlir::ModuleOp>(sourceMgr, parserConfig);
  if (!shard)
    return mlir::failure();
  shards.push_back(LoadedShard{std::move(shard), std::move(name)});
  return mlir::success();
}

/// FR-58 slice 2: expands a static archive in place, members in archive order,
/// exactly as if they had been listed here on the link line.
static bool loadArchiveLinkShards(const llvm::MemoryBuffer &file,
                                  llvm::StringRef path,
                                  mlir::MLIRContext &context,
                                  llvm::SmallVectorImpl<LoadedShard> &shards) {
  std::string archiveError;
  mlir::FailureOr<emitrustcc::ArchivePayloads> expanded =
      emitrustcc::findArchivePayloads(file, archiveError);
  if (mlir::failed(expanded)) {
    llvm::errs() << "error: cannot expand archive '" << path
                 << "': " << archiveError << "\n";
    return false;
  }
  for (const std::string &member : expanded->skippedMembers)
    llvm::errs() << "warning: archive member '" << member << "' of '" << path
                 << "' has no .emitrust payload; skipped\n";
  for (const emitrustcc::ArchiveMemberPayload &member : expanded->payloads)
    if (mlir::failed(parseLoadedShard(member.payload,
                                      path + "(" + member.memberName + ")",
                                      context, shards)))
      return false;
  return true;
}

/// FR-57b keeps the sidecar as the non-ELF fallback; honoring it here is what
/// makes the pair round-trip without objcopy cooperation.
static bool loadSidecarLinkShard(llvm::StringRef path, bool skipMissingPayloads,
                                 mlir::MLIRContext &context,
                                 llvm::SmallVectorImpl<LoadedShard> &shards) {
  std::string sidecar = (path + ".emitrust.mlirbc").str();
  llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> side =
      llvm::MemoryBuffer::getFile(sidecar);
  if (!side) {
    if (skipMissingPayloads) {
      llvm::errs() << "warning: '" << path
                   << "' carries no .emitrust payload; skipped\n";
      return true;
    }
    llvm::errs() << "error: object '" << path
                 << "' has no .emitrust section and its sidecar '" << sidecar
                 << "' cannot be read: " << side.getError().message() << "\n";
    return false;
  }
  return mlir::succeeded(
      parseLoadedShard((*side)->getBuffer(), sidecar, context, shards));
}

/// Loads one positional link-line input (archive, object with `.emitrust`
/// section, direct shard file, or sidecar fallback) into `shards`.
static bool loadSingleLinkInput(llvm::StringRef path, bool skipMissingPayloads,
                                mlir::MLIRContext &context,
                                llvm::SmallVectorImpl<LoadedShard> &shards) {
  llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> file =
      llvm::MemoryBuffer::getFile(path);
  if (!file) {
    llvm::errs() << "error: cannot read '" << path
                 << "': " << file.getError().message() << "\n";
    return false;
  }
  if (emitrustcc::isStaticArchive(**file))
    return loadArchiveLinkShards(**file, path, context, shards);
  std::string sectionError;
  mlir::FailureOr<std::optional<llvm::StringRef>> payload =
      emitrustcc::findShardPayload(**file, sectionError);
  if (mlir::failed(payload)) {
    llvm::errs() << "error: cannot read the .emitrust section of '" << path
                 << "': " << sectionError << "\n";
    return false;
  }
  if (*payload)
    return mlir::succeeded(parseLoadedShard(**payload, path, context, shards));
  return loadSidecarLinkShard(path, skipMissingPayloads, context, shards);
}

/// Loads, extracts, and parses the link-line `inputs` into per-TU shard
/// modules, in link-line order (FR-58 slices 1 and 2, `--link`). The
/// functional core is `emitrustcc::findShardPayload` (payload location
/// inside one input) and `emitrustcc::findArchivePayloads` (static-archive
/// expansion); this function owns the file reads and the parse. Each input
/// is an object file whose `.emitrust` section carries the shard, an
/// object falling back to its `<object>.emitrust.mlirbc` sidecar, a static
/// archive whose members are expanded in archive order as if listed loose
/// at the archive's position (a payload-less member warns and is skipped —
/// members have no sidecar to fall back to), or a shard file named
/// directly — `parseSourceFile` handles MLIR bytecode and text alike.
/// Every failure path has printed a diagnostic by the time this returns
/// false.
///
/// \param inputs the link-line object/archive/shard paths, in link order.
/// \param context the context to parse in; the EmitRust dialect is loaded
///        here because no import will do it.
/// \param shards receives one named shard per payload, in link-line order.
/// \param skipMissingPayloads FR-60: when true, an object with neither a
///        `.emitrust` section nor a sidecar is SKIPPED with a warning
///        instead of failing the load — the artifact queries must
///        aggregate a kernel link line where import-failed TUs have no
///        artifact at all. The merge path keeps the hard error: linking
///        REQUIRES every shard.
/// \returns true when every input yielded its shards (or was skipped).
static bool loadLinkShards(llvm::ArrayRef<std::string> inputs,
                           mlir::MLIRContext &context,
                           llvm::SmallVectorImpl<LoadedShard> &shards,
                           bool skipMissingPayloads = false) {
  context.loadDialect<mlir::emitrust::EmitRustDialect>();
  for (const std::string &path : inputs)
    if (!loadSingleLinkInput(path, skipMissingPayloads, context, shards))
      return false;
  return true;
}

/// Prints each shard's recorded rejection-ledger summary (FR-57d).
static void printShardRejections(llvm::ArrayRef<LoadedShard> shards) {
  for (const LoadedShard &shard : shards) {
    llvm::SmallVector<mlir::emitrust::RejectedItem> rejections =
        mlir::emitrust::getShardRejections(*shard.module);
    if (rejections.empty())
      continue;
    mlir::emitrust::RejectionLedger shardLedger;
    for (mlir::emitrust::RejectedItem &item : rejections)
      shardLedger.record(std::move(item));
    llvm::errs() << "shard '" << shard.name << "': ";
    shardLedger.printSummary(llvm::errs());
  }
}

/// True when `name` carries a per-TU tag (`tu<N>_` / `TU<N>_`, the format
/// LinkMerge's `parseTuTag` owns). A tagged symbol is INTERNAL to one
/// translation unit and is numbered group-relatively in a re-imported group
/// module, so its name is not comparable against a solo shard's.
static bool hasPerTuTag(llvm::StringRef name) {
  if (!name.consume_front("tu") && !name.consume_front("TU"))
    return false;
  size_t digits = 0;
  while (digits < name.size() && llvm::isDigit(name[digits]))
    ++digits;
  return digits > 0 && digits < name.size() && name[digits] == '_';
}

/// Collects the EXTERNAL-linkage function and global symbols `module`
/// DEFINES (a body-less `emitrust.extern_decl` is an obligation, not a
/// definition). Nested definitions count: the FR-40 owner lift moves a
/// function into an `impl` block without changing what it defines.
/// Deliberately functions and globals only -- those are what the link
/// resolves, and a record's generated name can legitimately differ between
/// a solo and a joint import.
static void
collectExternalDefinitions(mlir::ModuleOp module,
                           std::set<std::string, std::less<>> &into) {
  module.walk([&](mlir::Operation *op) {
    if (op->hasAttr(mlir::emitrust::kExternDeclAttrName))
      return;
    if (!llvm::isa<mlir::FunctionOpInterface, mlir::emitrust::GlobalOp>(op))
      return;
    mlir::StringAttr symbol = mlir::SymbolTable::getSymbolName(op);
    if (!symbol || hasPerTuTag(symbol.getValue()))
      return;
    into.insert(symbol.getValue().str());
  });
}

static unsigned findDisjointRoot(llvm::MutableArrayRef<unsigned> parent,
                                 unsigned x) {
  while (parent[x] != x) {
    parent[x] = parent[parent[x]];
    x = parent[x];
  }
  return x;
}

/// Indexed definer discovery (measured at 10^3 shards, design.md FR-58):
/// one pass over every shard's graph text builds the emitted-symbol ->
/// defining-shards map, so each starved name is a hash lookup instead of
/// a text scan of every shard's whole graph.
static llvm::StringMap<llvm::SmallVector<unsigned, 1>>
indexShardGlobalDefiners(llvm::ArrayRef<LoadedShard> shards) {
  llvm::StringMap<llvm::SmallVector<unsigned, 1>> globalDefiners;
  for (unsigned j = 0; j < shards.size(); ++j)
    if (std::optional<llvm::StringRef> graph =
            mlir::emitrust::getShardItemGraph(*shards[j].module))
      for (llvm::StringRef symbol : emitrustcc::itemGraphGlobalDefs(*graph))
        globalDefiners[symbol].push_back(j);
  return globalDefiners;
}

static bool uniteStarvedDefiners(
    unsigned shardIndex, const mlir::emitrust::RejectedItem &item,
    const llvm::StringMap<llvm::SmallVector<unsigned, 1>> &globalDefiners,
    llvm::MutableArrayRef<unsigned> parent) {
  if (!emitrustcc::isFactStarvedDiagnostic(item.diagnostic))
    return false;
  bool grouped = false;
  for (const std::string &name :
       emitrustcc::factStarvedObjectNames(item.symbol, item.diagnostic)) {
    auto it = globalDefiners.find(mlir::emitrust::globalRustName(name));
    if (it == globalDefiners.end())
      continue;
    for (unsigned j : it->second) {
      if (j == shardIndex)
        continue;
      parent[findDisjointRoot(parent, shardIndex)] =
          findDisjointRoot(parent, j);
      grouped = true;
    }
  }
  return grouped;
}

static bool groupFactStarvedShards(
    llvm::ArrayRef<LoadedShard> shards,
    const llvm::StringMap<llvm::SmallVector<unsigned, 1>> &globalDefiners,
    llvm::MutableArrayRef<unsigned> parent) {
  bool anyGroup = false;
  for (unsigned i = 0; i < shards.size(); ++i)
    for (const mlir::emitrust::RejectedItem &item :
         mlir::emitrust::getShardRejections(*shards[i].module))
      anyGroup |= uniteStarvedDefiners(i, item, globalDefiners, parent);
  return anyGroup;
}

/// Second detection axis: signature-starved extern declarations — a body-less
/// `extern_decl` function whose declared type disagrees with the defining
/// shard's. The declaring shard shaped its call sites from the bare prototype
/// (its ledger is silent), so only this whole-program comparison can see the
/// divergence; dropping the declaration for the definition, as the merge does
/// for matching signatures, would leave those call sites shaped for a type the
/// definition does not have.
static bool
groupSignatureStarvedShards(llvm::ArrayRef<LoadedShard> shards,
                            llvm::MutableArrayRef<unsigned> parent) {
  llvm::SmallVector<mlir::ModuleOp> modules;
  modules.reserve(shards.size());
  for (const LoadedShard &shard : shards)
    modules.push_back(*shard.module);
  bool anyGroup = false;
  for (const emitrustcc::SignatureStarvation &starvation :
       emitrustcc::findSignatureStarvedDecls(modules)) {
    parent[findDisjointRoot(parent, starvation.declShard)] =
        findDisjointRoot(parent, starvation.defShard);
    anyGroup = true;
  }
  return anyGroup;
}

static bool collectGroupImportInputs(llvm::ArrayRef<LoadedShard> shards,
                                     llvm::ArrayRef<unsigned> group,
                                     std::vector<std::string> &paths,
                                     std::vector<std::string> &args,
                                     std::string &groupLabel) {
  for (unsigned position : group) {
    std::optional<mlir::emitrust::ShardSource> source =
        mlir::emitrust::getShardSource(*shards[position].module);
    if (!source) {
      llvm::errs() << "warning: cannot re-import fact-starved group: '"
                   << shards[position].name
                   << "' records no source facts; keeping its stubs\n";
      return false;
    }
    if (paths.empty()) {
      args = source->args;
    } else if (args != source->args) {
      llvm::errs() << "warning: cannot re-import fact-starved group: "
                      "members' recorded import args differ ('"
                   << shards[position].name << "'); keeping the stubs\n";
      return false;
    }
    paths.push_back(source->path);
    groupLabel += (groupLabel.empty() ? "" : " + ") + source->path;
  }
  return true;
}

/// FR-158 phase 2: the joint re-import feeds the group's sources to the
/// importer in LINK-LINE order, and that order is observable. With a caller TU
/// ahead of the definition, the calls are imported from the bare prototype and
/// the definition is then REFUSED the pointer-model refinement under them
/// ("was called as ... before its definition refined the signature"); under the
/// recovering import that DROPS the definition, and the merge fails with an
/// unresolved external for a symbol the original shards define. Measured:
/// `--link mn.o d.o u.o` links clean while `--link mn.o u.o d.o` does not.
///
/// The predicate is the LOSS itself, not the wording that caused it: a group
/// module that stops defining a symbol its members defined is strictly worse
/// than the shards it replaces, whatever dropped it. Keep the originals; the
/// merge's own slice-model reconciliation (phase 1) handles the divergence
/// order-free.
static bool reimportLostDefinitions(llvm::ArrayRef<LoadedShard> shards,
                                    llvm::ArrayRef<unsigned> group,
                                    mlir::ModuleOp module,
                                    llvm::StringRef groupLabel) {
  std::set<std::string, std::less<>> before;
  std::set<std::string, std::less<>> after;
  for (unsigned position : group)
    collectExternalDefinitions(*shards[position].module, before);
  collectExternalDefinitions(module, after);
  llvm::SmallVector<llvm::StringRef> lost;
  for (const std::string &symbol : before)
    if (!after.count(symbol))
      lost.push_back(symbol);
  if (lost.empty())
    return false;
  llvm::errs() << "warning: link-time re-import of " << groupLabel
               << " no longer defines ";
  llvm::interleaveComma(lost, llvm::errs(), [](llvm::StringRef symbol) {
    llvm::errs() << "'" << symbol << "'";
  });
  llvm::errs() << "; keeping the original shards\n";
  return true;
}

static std::optional<LoadedShard>
tryReimportShardGroup(llvm::ArrayRef<LoadedShard> shards,
                      llvm::ArrayRef<unsigned> group,
                      mlir::MLIRContext &context) {
  std::vector<std::string> paths;
  std::vector<std::string> args;
  std::string groupLabel;
  if (!collectGroupImportInputs(shards, group, paths, args, groupLabel))
    return std::nullopt;

  llvm::errs() << "link-time re-import: " << groupLabel << "\n";
  mlir::emitrust::RejectionLedger reimportLedger;
  mlir::emitrust::ImportOptions options;
  options.recover = true;
  options.deferExternals = true;
  options.ledger = &reimportLedger;
  mlir::OwningOpRef<mlir::ModuleOp> module =
      mlir::emitrust::importCProject(paths, args, options, context);
  if (!module || mlir::failed(runPipeline(*module))) {
    llvm::errs() << "warning: link-time re-import of " << groupLabel
                 << " failed; keeping the original shards\n";
    return std::nullopt;
  }
  if (!reimportLedger.empty()) {
    llvm::errs() << "link-time re-import of " << groupLabel << ": ";
    reimportLedger.printSummary(llvm::errs());
  }
  if (reimportLostDefinitions(shards, group, *module, groupLabel))
    return std::nullopt;
  return LoadedShard{std::move(module), ("re-import(" + groupLabel + ")")};
}

static void replaceGroupedShards(
    llvm::SmallVectorImpl<LoadedShard> &shards,
    llvm::MutableArrayRef<unsigned> parent,
    llvm::ArrayRef<llvm::SmallVector<unsigned>> members,
    llvm::MutableArrayRef<std::optional<LoadedShard>> groupModule,
    llvm::ArrayRef<bool> grouped,
    llvm::SmallVectorImpl<llvm::SmallVector<unsigned>> &ordinalMaps) {
  llvm::SmallVector<LoadedShard> result;
  for (unsigned position = 0; position < shards.size(); ++position) {
    unsigned root = findDisjointRoot(parent, position);
    if (grouped[position]) {
      // The group module stands at its FIRST member's position and carries
      // its members' link-line positions as the tag-ordinal map.
      if (position == members[root].front()) {
        result.push_back(std::move(*groupModule[root]));
        ordinalMaps.push_back(members[root]);
      }
      continue;
    }
    result.push_back(std::move(shards[position]));
    ordinalMaps.push_back({position});
  }
  // Move the elements through the SmallVectorImpl interface rather than
  // assigning the concrete SmallVector into it: the same ownership transfer
  // (LoadedShard is move-only), with no slicing of `result`.
  shards.clear();
  shards.append(std::make_move_iterator(result.begin()),
                std::make_move_iterator(result.end()));
}

/// FR-58 selective re-import of fact-starved items. A solo shard whose
/// ledger carries a MEASURED fact-starvation rejection (an extern pointer
/// global the solo import could not type; see design.md FR-58 SPIKE 2 and
/// the re-import spike) is grouped with every shard whose ITEM GRAPH
/// defines the missing global — the graph records the definition even when
/// the defining shard's module never materialized the item — and each
/// group's member SOURCES (recorded in the artifacts' `emitrust.source`)
/// are re-imported JOINTLY at link time through the same recover +
/// defer-externals import and pinned pipeline the shim runs. The group
/// module then stands in for its member shards, with an ordinal map
/// carrying its members' link-line positions so the merge renames its
/// group-relative `tu<k>_` tags onto the ordinals the whole-project joint
/// import would have used.
///
/// Every failure DEGRADES rather than fails: a shard with no recorded
/// source, group members whose recorded import args differ (a joint
/// `importCProject` applies ONE arg list to all TUs), or a re-import/
/// pipeline failure each warn and leave the original shards — the link
/// then produces exactly what it produced before selective re-import
/// existed (ledgered stubs that fail loudly if executed).
///
/// \param shards the loaded link-line shards; group members are replaced
///        in place (the group module lands at its first member's position,
///        later members are dropped).
/// \param context the context every module lives in.
/// \param ordinalMaps receives one tag-ordinal map per surviving shard,
///        parallel to the updated `shards`.
static void reimportFactStarvedGroups(
    llvm::SmallVectorImpl<LoadedShard> &shards, mlir::MLIRContext &context,
    llvm::SmallVectorImpl<llvm::SmallVector<unsigned>> &ordinalMaps) {
  size_t count = shards.size();
  llvm::SmallVector<unsigned> parent(count);
  for (unsigned i = 0; i < count; ++i)
    parent[i] = i;

  llvm::StringMap<llvm::SmallVector<unsigned, 1>> globalDefiners =
      indexShardGlobalDefiners(shards);
  bool anyGroup = groupFactStarvedShards(shards, globalDefiners, parent);
  anyGroup |= groupSignatureStarvedShards(shards, parent);

  if (!anyGroup) {
    for (unsigned i = 0; i < count; ++i)
      ordinalMaps.push_back({i});
    return;
  }

  // Root -> sorted member positions; only multi-member components form
  // re-import groups (a starved shard with no discovered definer has no
  // facts to gain).
  llvm::SmallVector<llvm::SmallVector<unsigned>> members(count);
  for (unsigned i = 0; i < count; ++i)
    members[findDisjointRoot(parent, i)].push_back(i);

  // Attempt each group's joint re-import; a failed group degrades to its
  // original member shards.
  llvm::SmallVector<std::optional<LoadedShard>> groupModule(count);
  llvm::SmallVector<bool> grouped(count, false);
  for (unsigned root = 0; root < count; ++root) {
    llvm::SmallVector<unsigned> &group = members[root];
    if (group.size() < 2)
      continue;
    llvm::sort(group);
    std::optional<LoadedShard> reimported =
        tryReimportShardGroup(shards, group, context);
    if (!reimported)
      continue;
    groupModule[root] = std::move(reimported);
    for (unsigned position : group)
      grouped[position] = true;
  }

  replaceGroupedShards(shards, parent, members, groupModule, grouped,
                       ordinalMaps);
}

/// `loadLinkShards` + FR-57d surfacing + FR-58 selective re-import + the
/// FR-58 merge: the full `--link` module path. Before the shards are
/// consumed by the merge, each shard's rejection-ledger entries (recorded
/// by the shim's recovering import and carried in the artifact, see
/// EmitRust/ShardMetadata.h) are printed in the same summary format the
/// joint import uses, prefixed with the shard they came from; the
/// fact-starved subset then drives `reimportFactStarvedGroups`. The merge
/// itself strips the metadata, keeping the merged module byte-comparable
/// to the joint import's.
///
/// \param inputs the link-line object/archive/shard paths, in link order.
/// \param context the context to parse and merge in.
/// \returns the merged, verified whole-program module, or null after a
///          printed diagnostic.
static mlir::OwningOpRef<mlir::ModuleOp>
loadAndMergeShards(llvm::ArrayRef<std::string> inputs,
                   mlir::MLIRContext &context) {
  llvm::SmallVector<LoadedShard> shards;
  if (!loadLinkShards(inputs, context, shards))
    return nullptr;
  printShardRejections(shards);
  llvm::SmallVector<llvm::SmallVector<unsigned>> ordinalMaps;
  reimportFactStarvedGroups(shards, context, ordinalMaps);
  llvm::SmallVector<mlir::OwningOpRef<mlir::ModuleOp>> modules;
  modules.reserve(shards.size());
  for (LoadedShard &shard : shards)
    modules.push_back(std::move(shard.module));
  mlir::FailureOr<mlir::OwningOpRef<mlir::ModuleOp>> merged =
      emitrustcc::mergeLinkShards(modules, ordinalMaps);
  if (mlir::failed(merged))
    return nullptr;
  return std::move(*merged);
}

/// `--link --emit=item-graph`: dumps each shard's STORED item-graph text
/// (FR-57d, `emitrust.item_graph`), one `shard <i> '<name>'` header per
/// shard in link-line order, from the artifacts alone — no C is parsed.
/// Deliberately NOT a merged graph: merging the shards' graphs
/// (alpha-renaming `tu0_` tags, deduplicating shared nodes) is FR-58's own
/// open item, and printing a naive concatenation AS IF merged would be
/// silently wrong; the per-shard dump is the honest surface the artifacts
/// support today. A shard carrying no graph (an artifact from before
/// metadata support) is a located error, not an empty section — the caller
/// asked for facts the artifact cannot supply.
///
/// \param inputs the link-line object/archive/shard paths, in link order.
/// \param outputPath the `-o` destination (`-` for stdout).
/// \returns the process exit code.
static int emitLinkShardItemGraphs(llvm::ArrayRef<std::string> inputs,
                                   llvm::StringRef outputPath) {
  mlir::MLIRContext context;
  context.getDiagEngine().registerHandler(
      [](mlir::Diagnostic &diag) { printDiagnostic(diag); });
  llvm::SmallVector<LoadedShard> shards;
  if (!loadLinkShards(inputs, context, shards))
    return 1;
  std::string text;
  llvm::raw_string_ostream os(text);
  for (auto [index, shard] : llvm::enumerate(shards)) {
    std::optional<llvm::StringRef> graph =
        mlir::emitrust::getShardItemGraph(*shard.module);
    if (!graph) {
      llvm::errs() << "error: shard '" << shard.name
                   << "' carries no item-graph metadata (artifact predates "
                      "FR-57d?)\n";
      return 1;
    }
    // A present-but-empty graph is a TU that contributes no items (FR-56's
    // whole-TU target/ABI rejection): the header still prints, the body is
    // legitimately empty.
    os << "shard " << index << " '" << shard.name << "'\n" << *graph;
  }
  return mlir::failed(writeFile(outputPath, text)) ? 1 : 0;
}

/// Parses the `--actor-map` file (when given) into (symbol prefix, actor
/// name) override entries for FR-62's `planActors` — the exact analogue of
/// `loadPartitionOverrides`, but over SYMBOL prefixes rather than path
/// prefixes, and with the actor name kept verbatim (it names a plan-text
/// actor, not a cargo package). An actor name must be one whole token —
/// the plan format's grep contract — so an embedded space is malformed.
///
/// \param overrides receives the entries, in file order.
/// \returns true on success; false after a printed error.
static bool loadActorOverrides(
    std::vector<std::pair<std::string, std::string>> &overrides) {
  if (actorMapPath.empty())
    return true;
  llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> map =
      llvm::MemoryBuffer::getFile(actorMapPath);
  if (!map) {
    llvm::errs() << "error: cannot read --actor-map '" << actorMapPath
                 << "': " << map.getError().message() << "\n";
    return false;
  }
  for (llvm::StringRef line : llvm::split((*map)->getBuffer(), '\n')) {
    line = line.trim();
    if (line.empty() || line.starts_with("#"))
      continue;
    auto [prefix, actor] = line.split(' ');
    actor = actor.trim();
    if (prefix.empty() || actor.empty() || actor.contains(' ')) {
      llvm::errs() << "error: malformed --actor-map line: '" << line
                   << "' (expected '<symbol-prefix> <actor-name>')\n";
      return false;
    }
    overrides.emplace_back(prefix.str(), actor.str());
  }
  return true;
}

/// Renders the item graph (or, for `--emit=actor-plan` in source mode, the
/// actor plan over it) into `text`, running the FR-62 F1a round-trip oracle
/// when requested.
///
/// \returns 0 on success, 1 after a printed error.
static int renderProjectGraphText(const mlir::emitrust::ItemGraph &graph,
                                  EmitKind emitKind,
                                  llvm::ArrayRef<std::string> inputs,
                                  std::string &text) {
  if (emitKind == EmitKind::ActorPlan) {
    // FR-62 source mode: the whole project is ONE planning unit —
    // the joint graph already keys each TU's file-statics with its
    // own `tu<i>_` tag, so no per-unit retagging is needed.
    std::vector<std::pair<std::string, std::string>> overrides;
    if (!loadActorOverrides(overrides))
      return 1;
    emitrustcc::ActorUnit unit;
    unit.sourcePaths.assign(inputs.begin(), inputs.end());
    unit.graphTexts.push_back(graph.print());
    emitrustcc::ActorPlan plan = emitrustcc::planActors(unit, overrides);
    for (const std::string &note : plan.notes)
      llvm::errs() << "warning: actor plan: " << note << "\n";
    text = emitrustcc::renderActorPlan(plan);
  } else {
    text = graph.print();
    // FR-62 F1a: the parser round-trip oracle. print -> parse ->
    // print must be byte-identity; checked here, where the real
    // printer output exists, so every --emit=item-graph test input
    // can pin it with one extra flag.
    if (verifyItemGraphRoundtripFlag) {
      std::string parseError;
      mlir::FailureOr<mlir::emitrust::ItemGraph> reparsed =
          mlir::emitrust::parseItemGraphText(text, parseError);
      if (mlir::failed(reparsed)) {
        llvm::errs() << "error: item-graph round-trip parse failed: "
                     << parseError << "\n";
        return 1;
      }
      if (reparsed->print() != text) {
        llvm::errs() << "error: item-graph round-trip re-print is "
                        "not byte-identical to the original\n";
        return 1;
      }
    }
  }
  return 0;
}

/// Parses the `--actor-mode-map` file (when given) into (lifted actor
/// type name, mode) entries for FR-62 F3's per-actor mode selection —
/// `loadActorOverrides`'s sibling, but keyed by the LIFTED actor type
/// name (the exact spelling in the emitted struct, the thread-pass
/// warnings and the `emitrust.actor_runtime` anchor) and with the mode
/// constrained to the --actor-mode vocabulary. A later line for the same
/// actor overrides an earlier one; the entries keep first-occurrence
/// order so the unknown-name warnings print deterministically.
///
/// \param overrides receives the (name, mode) entries, names unique.
/// \returns true on success; false after a printed error.
static bool loadActorModeOverrides(
    std::vector<std::pair<std::string, std::string>> &overrides) {
  if (actorModeMapPath.empty())
    return true;
  llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> map =
      llvm::MemoryBuffer::getFile(actorModeMapPath);
  if (!map) {
    llvm::errs() << "error: cannot read --actor-mode-map '" << actorModeMapPath
                 << "': " << map.getError().message() << "\n";
    return false;
  }
  for (llvm::StringRef line : llvm::split((*map)->getBuffer(), '\n')) {
    line = line.trim();
    if (line.empty() || line.starts_with("#"))
      continue;
    auto [actor, mode] = line.split(' ');
    mode = mode.trim();
    if (actor.empty() || mode.empty() || mode.contains(' ')) {
      llvm::errs() << "error: malformed --actor-mode-map line: '" << line
                   << "' (expected '<actor-name> <mode>')\n";
      return false;
    }
    if (mode != "threaded" && mode != "async" && mode != "same-thread") {
      llvm::errs() << "error: malformed --actor-mode-map line: '" << line
                   << "' (mode must be 'threaded', 'async' or "
                      "'same-thread')\n";
      return false;
    }
    llvm::StringRef actorName = actor;
    auto existing = llvm::find_if(overrides, [actorName](const auto &entry) {
      return entry.first == actorName;
    });
    if (existing != overrides.end())
      existing->second = mode.str();
    else
      overrides.emplace_back(actor.str(), mode.str());
  }
  return true;
}

/// `--link --emit=actor-plan`: plans the FR-62 actor decomposition from
/// the shards' STORED item-graph texts (FR-57d), one `ActorUnit` per shard
/// in link-line order — a pure artifact query like the per-shard
/// item-graph dump above: no merge, no re-import, no C parsed. A shard
/// carrying no graph is a located error for the same reason as there.
///
/// \param inputs the link-line object/archive/shard paths, in link order.
/// \param outputPath the `-o` destination (`-` for stdout).
/// \returns the process exit code.
/// Collects one `ActorUnit` per link-line shard from the shards' stored
/// FR-57d item-graph texts (shared by `--emit=actor-plan` and the F1a
/// `--actor-lift --link` lift). One unit holds exactly ONE graph text at
/// its link-line position — the shape that makes the planner's running
/// TU-ordinal retag coincide with the FR-58 merge's per-position
/// alpha-rename (LinkMerge's renameShardTags), so the plan's symbols ARE
/// the merged module's symbols by construction. A shard carrying no graph
/// is a printed error when `missingShard` is null; otherwise the first
/// such shard's name is reported there and the load still succeeds (the
/// F1a caller demotes every actor instead of failing the link).
///
/// \returns true on success.
static bool
collectLinkActorUnits(llvm::ArrayRef<std::string> inputs,
                      mlir::MLIRContext &context,
                      llvm::SmallVectorImpl<emitrustcc::ActorUnit> &units,
                      std::string *missingShard = nullptr) {
  llvm::SmallVector<LoadedShard> shards;
  if (!loadLinkShards(inputs, context, shards))
    return false;
  units.resize(shards.size());
  for (auto [i, shard] : llvm::enumerate(shards)) {
    std::optional<llvm::StringRef> graph =
        mlir::emitrust::getShardItemGraph(*shard.module);
    if (!graph) {
      if (missingShard && missingShard->empty())
        *missingShard = shard.name;
      if (missingShard)
        continue;
      llvm::errs() << "error: shard '" << shard.name
                   << "' carries no item-graph metadata (artifact predates "
                      "FR-57d?)\n";
      return false;
    }
    std::optional<mlir::emitrust::ShardSource> source =
        mlir::emitrust::getShardSource(*shard.module);
    units[i].sourcePaths.push_back(source ? source->path : shard.name);
    units[i].graphTexts.push_back(graph->str());
  }
  return true;
}

using SymbolRenameMap = std::map<std::string, std::string, std::less<>>;
using MergedNodeMap =
    std::map<std::string, mlir::emitrust::ItemNode, std::less<>>;
using MergedEdgeSet =
    std::set<std::tuple<std::string, mlir::emitrust::EdgeKind, std::string>>;

static std::string applySymbolRename(const SymbolRenameMap &rename,
                                     const std::string &symbol) {
  auto it = rename.find(symbol);
  return it == rename.end() ? symbol : it->second;
}

static SymbolRenameMap
buildUnitInternalRename(const mlir::emitrust::ItemGraph &parsed,
                        unsigned ordinal, bool retagInternal) {
  SymbolRenameMap rename;
  if (!retagInternal)
    return rename;
  for (const mlir::emitrust::ItemNode &node : parsed.nodes)
    if (node.linkage == mlir::emitrust::ItemLinkage::Internal)
      rename.emplace(node.symbol,
                     mlir::emitrust::retagInternalSymbol(node.symbol, ordinal));
  return rename;
}

static mlir::LogicalResult
mergeOneUnitGraphText(const std::string &text, unsigned ordinal,
                      bool retagInternal, MergedNodeMap &nodes,
                      MergedEdgeSet &edges, std::string &error) {
  mlir::FailureOr<mlir::emitrust::ItemGraph> parsed =
      mlir::emitrust::parseItemGraphText(text, error);
  if (mlir::failed(parsed))
    return mlir::failure();
  // Single-member links keep the graph's own spellings, exactly like the
  // planner's single-member plan (and like the merge, whose identity ordinal
  // map renames nothing there).
  SymbolRenameMap rename =
      buildUnitInternalRename(*parsed, ordinal, retagInternal);
  for (mlir::emitrust::ItemNode node : parsed->nodes) {
    node.symbol = applySymbolRename(rename, node.symbol);
    node.tuIndex = ordinal;
    auto [it, inserted] = nodes.emplace(node.symbol, node);
    if (!inserted && node.isDefinition && !it->second.isDefinition)
      it->second = std::move(node);
  }
  for (const mlir::emitrust::ItemEdge &edge : parsed->edges)
    edges.emplace(applySymbolRename(rename, edge.from), edge.kind,
                  edge.to.empty() ? std::string()
                                  : applySymbolRename(rename, edge.to));
  return mlir::success();
}

/// FR-62 F1a: parses and merges the link units' stored graph texts into
/// ONE `ItemGraph` keyed exactly as `planActors` keys its access index:
/// each unit is one link-line position holding one graph text, and
/// internal-linkage symbols retag by that running ordinal through the
/// SAME `retagInternalSymbol` the planner uses — the FR-58 merge's
/// alpha-rename, so the merged graph's node keys are the MERGED module's
/// emitted symbols. Nodes dedup by symbol with definition-wins (the FR-58
/// first-definer dedup and the plan's owner expectations provably agree;
/// a shape disagreement is a hard link error before this ever runs) so
/// the rule-1 remark locates at the definer; edges dedup as a set. Both
/// re-sort into the published `ItemGraph` order.
///
/// \param units the link-line actor units, one graph text each.
/// \param error receives the first parse failure's reason.
/// \returns the merged graph, or failure with `error` set.
static mlir::FailureOr<mlir::emitrust::ItemGraph>
mergeLinkUnitGraphs(llvm::ArrayRef<emitrustcc::ActorUnit> units,
                    std::string &error) {
  unsigned totalMembers = 0;
  for (const emitrustcc::ActorUnit &unit : units)
    totalMembers += unit.graphTexts.size();
  const bool retagInternal = totalMembers > 1;
  MergedNodeMap nodes;
  MergedEdgeSet edges;
  unsigned ordinal = 0;
  for (const emitrustcc::ActorUnit &unit : units) {
    for (const std::string &text : unit.graphTexts) {
      if (mlir::failed(mergeOneUnitGraphText(text, ordinal, retagInternal,
                                             nodes, edges, error)))
        return mlir::failure();
      ++ordinal;
    }
  }
  mlir::emitrust::ItemGraph graph;
  for (auto &[symbol, node] : nodes)
    graph.nodes.push_back(std::move(node));
  for (const auto &[from, kind, to] : edges)
    graph.edges.push_back({from, to, kind});
  return graph;
}

static int emitLinkActorPlan(llvm::ArrayRef<std::string> inputs,
                             llvm::StringRef outputPath) {
  mlir::MLIRContext context;
  context.getDiagEngine().registerHandler(
      [](mlir::Diagnostic &diag) { printDiagnostic(diag); });
  llvm::SmallVector<emitrustcc::ActorUnit> units;
  if (!collectLinkActorUnits(inputs, context, units))
    return 1;
  std::vector<std::pair<std::string, std::string>> overrides;
  if (!loadActorOverrides(overrides))
    return 1;
  emitrustcc::ActorPlan plan = emitrustcc::planActors(units, overrides);
  for (const std::string &note : plan.notes)
    llvm::errs() << "warning: actor plan: " << note << "\n";
  return mlir::failed(writeFile(outputPath, emitrustcc::renderActorPlan(plan)))
             ? 1
             : 0;
}

static void
reportActorLiftAttachment(mlir::MLIRContext &context,
                          const emitrustcc::ActorLiftAttachment &attachment) {
  for (const emitrustcc::ActorLiftDemotion &demotion : attachment.demotions) {
    llvm::errs() << "warning: actor plan: demoted " << demotion.actor << ": "
                 << demotion.reason << "\n";
    if (!demotion.remarkText.empty())
      mlir::emitRemark(mlir::FileLineColLoc::get(&context, demotion.remarkFile,
                                                 demotion.remarkLine,
                                                 demotion.remarkColumn))
          << demotion.remarkText;
  }
  // FR-62 F2: a library unit's certified actors export as owner handles (rule
  // 4 no longer demotes them); one note per export so the intentional API
  // change — new() plus &mut-threaded functions — is visible on the compile
  // line.
  for (const emitrustcc::ActorLiftExport &exported : attachment.exports)
    llvm::errs() << "note: actor plan: exported " << exported.actor
                 << ": owner handle '" << exported.typeName
                 << "' (construct with " << exported.typeName << "::new())\n";
}

struct ActorModeSelection {
  llvm::StringSet<> knownActors;
  llvm::SmallVector<mlir::Attribute> selected;
  llvm::StringRef firstName;
  llvm::StringRef firstMode;
  llvm::StringRef clashName;
};

static llvm::StringRef resolveActorModeOverride(
    llvm::StringRef actorName, llvm::StringRef globalMode,
    llvm::ArrayRef<std::pair<std::string, std::string>> actorModeOverrides) {
  llvm::StringRef mode = globalMode;
  for (const auto &override_ : actorModeOverrides)
    if (override_.first == actorName)
      mode = override_.second;
  return mode;
}

static void collectSelectedActorMode(
    mlir::Attribute entry, mlir::MLIRContext &context,
    llvm::StringRef globalMode,
    llvm::ArrayRef<std::pair<std::string, std::string>> actorModeOverrides,
    ActorModeSelection &selection) {
  auto dict = llvm::dyn_cast<mlir::DictionaryAttr>(entry);
  if (!dict)
    return;
  auto name = dict.getAs<mlir::StringAttr>("name");
  if (!name)
    return;
  selection.knownActors.insert(name.getValue());
  // FR-62 F2: an exported owner (library unit) has no driver to own a reified
  // handle — it keeps the same-thread owner form regardless of --actor-mode or
  // a map entry (the skip mirrors the same-thread exclusion, silently by
  // design).
  if (dict.get("export"))
    return;
  llvm::StringRef mode =
      resolveActorModeOverride(name.getValue(), globalMode, actorModeOverrides);
  if (mode == "same-thread")
    return;
  if (selection.firstMode.empty()) {
    selection.firstName = name.getValue();
    selection.firstMode = mode;
  } else if (mode != selection.firstMode && selection.clashName.empty()) {
    selection.clashName = name.getValue();
  }
  selection.selected.push_back(mlir::DictionaryAttr::get(
      &context,
      {mlir::NamedAttribute(mlir::StringAttr::get(&context, "name"), name),
       mlir::NamedAttribute(mlir::StringAttr::get(&context, "mode"),
                            mlir::StringAttr::get(&context, mode))}));
}

/// FR-62 slice 5b/5c + F3: each certified actor's runtime mode is the global
/// --actor-mode unless an --actor-mode-map entry names it; actors whose
/// effective mode is same-thread are EXCLUDED from the emitrust-actor-thread
/// selection (they keep the slice-4 struct shape — exclusion by choice,
/// exactly the shape of the pass's cross-client veto). The list is computed
/// HERE, beside the lift attachment, because the lift pass strips its own
/// attributes: the actor names are read from the attribute contract before the
/// pipeline consumes it. Actors the lift pass itself demotes (its IR-level
/// safety-net veto) leave no struct_def behind, and the thread pass skips
/// those SILENTLY -- demoted actors were never lifted, so they keep today's
/// form; reification-INELIGIBLE lifted actors get the pass's located
/// stays-same-thread warning instead. A map name matching no lifted actor
/// warns and is ignored (fail-toward-noop); a threaded+async mix among the
/// selected actors is a located error here, because one crate carries one
/// actor_rt runtime flavor (the emission rejection in
/// actor-runtime-mixed-modes-invalid.mlir stays as backstop for hand-written
/// modules).
static mlir::LogicalResult configureActorThreadModes(
    mlir::ModuleOp module, mlir::MLIRContext &context,
    llvm::StringRef globalMode,
    llvm::ArrayRef<std::pair<std::string, std::string>> actorModeOverrides,
    bool &threadActors) {
  ActorModeSelection selection;
  if (auto actorsAttr = module->getAttrOfType<mlir::ArrayAttr>(
          mlir::emitrust::kActorLiftActorsAttrName))
    for (mlir::Attribute entry : actorsAttr)
      collectSelectedActorMode(entry, context, globalMode, actorModeOverrides,
                               selection);
  for (const auto &override_ : actorModeOverrides)
    if (!selection.knownActors.contains(override_.first))
      llvm::errs() << "warning: --actor-mode-map: actor '" << override_.first
                   << "' matches no lifted actor; entry ignored\n";
  if (!selection.clashName.empty()) {
    mlir::emitError(module->getLoc())
        << "actor '" << selection.clashName << "' mode disagrees with actor '"
        << selection.firstName
        << "': one crate carries one actor_rt runtime flavor";
    return mlir::failure();
  }
  if (!selection.selected.empty()) {
    module->setAttr(mlir::emitrust::kActorThreadAttrName,
                    mlir::ArrayAttr::get(&context, selection.selected));
    threadActors = true;
  }
  return mlir::success();
}

/// FR-62 F1a: the lift tail shared by the source path and the `--link`
/// path — prints the plan notes, certifies and attaches the actor-lift
/// attribute contract on `module` (`attachActorLiftAttributes`, the one
/// real spelling of those attributes), prints the demotion warnings and
/// rule-1's located remarks, composes the slice-5b/5c + F3 actor-mode
/// selection, and runs the lift (and thread) passes when anything was
/// attached. `allowReifiedModes` is true on the source path only: under
/// `--link` actor MODE is a recorded later stage — the early link
/// warnings have already said a reifying mode reifies nothing there — so
/// the link lift is same-thread and the whole selection block is skipped.
///
/// \param module the post-pipeline (or merged) module to lift in place.
/// \param context the module's context (remark/pass plumbing).
/// \param graph the item graph whose keys are `module`'s emitted symbols.
/// \param plan the actor plan over that same graph.
/// \param allowReifiedModes whether --actor-mode/--actor-mode-map may
///        select actors for a reified runtime here.
/// \param reifyingActorMode whether the global --actor-mode is reifying.
/// \param actorModeName the global mode's spelling (valid when reifying).
/// \param actorModeOverrides F3's per-actor (name, mode) entries.
/// \param preDemotions FR-62 F1b's rule-0 entries: (plan actor index,
///        reason) pairs certification demotes before any table rule —
///        the partition path's not-bin-local demotions.
/// \returns failure after a printed error (mode clash or pass failure).
static mlir::LogicalResult runActorLiftTail(
    mlir::ModuleOp module, mlir::MLIRContext &context,
    const mlir::emitrust::ItemGraph &graph, const emitrustcc::ActorPlan &plan,
    bool allowReifiedModes, bool reifyingActorMode,
    llvm::StringRef actorModeName,
    llvm::ArrayRef<std::pair<std::string, std::string>> actorModeOverrides,
    llvm::ArrayRef<std::pair<unsigned, std::string>> preDemotions = {}) {
  for (const std::string &note : plan.notes)
    llvm::errs() << "warning: actor plan: " << note << "\n";
  emitrustcc::ActorLiftAttachment attachment =
      emitrustcc::attachActorLiftAttributes(module, graph, plan,
                                            preserveCNamesFlag, preDemotions);
  reportActorLiftAttachment(context, attachment);
  bool threadActors = false;
  if (allowReifiedModes && (reifyingActorMode || !actorModeOverrides.empty())) {
    llvm::StringRef globalMode =
        reifyingActorMode ? actorModeName : "same-thread";
    if (mlir::failed(configureActorThreadModes(
            module, context, globalMode, actorModeOverrides, threadActors)))
      return mlir::failure();
  }
  if (attachment.attachedAny) {
    mlir::PassManager pm(&context, mlir::ModuleOp::getOperationName());
    pm.addPass(mlir::emitrust::createEmitRustActorLift());
    if (threadActors)
      pm.addPass(mlir::emitrust::createEmitRustActorThread());
    if (mlir::failed(pm.run(module)))
      return mlir::failure();
  }
  return mlir::success();
}

//===----------------------------------------------------------------------===//
// FR-43 -- the frontier search's probe
//===----------------------------------------------------------------------===//

/// Runs ONE candidate subset through the real compiler and reports what came
/// out: the imperative shell of FR-43, whose functional core is
/// `mlir::emitrust::frontierSearch`.
///
/// Everything expensive about the search is here, and it is deliberately the
/// SAME path an ordinary `--emit=crate --incremental` compile takes — a
/// recovering `importCProject` with the state's complement excluded, then the
/// pinned lowering pipeline, then FR-44's join of graph, ledger and emitted
/// symbol table. Scoring a candidate by anything cheaper would score a
/// different compiler than the one that will produce the crate.
///
/// Three shell concerns live here and nowhere else:
///
///  - A FRESH `MLIRContext` per probe. A module is owned by its context and a
///    probe may leave a half-built one behind; a fresh context makes each
///    attempt independent by construction rather than by cleanup.
///  - DIAGNOSTIC CAPTURE. A probe is a hypothesis, not a compile: its
///    warnings are noise (the corpus's projects produce dozens each) and its
///    error is data. The handler swallows both and keeps the first error,
///    which is the one that killed the import and therefore the one the
///    search must attribute.
///  - The MISSING-SYMBOL parse. `finalizeProject`'s "'g' is referenced but
///    not defined in any translation unit" is the canonical whole-program
///    failure a per-item recovery cannot undo, and the symbol it names is the
///    single most useful fact the search can get, so it is lifted out of the
///    message text into `ProbeOutcome::failureSymbol`.
///
/// \param inputs the project analyses, parsed once for the whole search.
/// \param paths the source files.
/// \param extra the clang arguments.
/// \param crateName the sanitized package name, for the report join only.
/// \param state the candidate subset to probe.
/// \returns what the attempt produced.
static mlir::emitrust::ProbeOutcome
probeSearchState(const mlir::emitrust::SearchInputs &inputs,
                 llvm::ArrayRef<std::string> paths,
                 llvm::ArrayRef<std::string> extra, llvm::StringRef crateName,
                 const mlir::emitrust::SearchState &state) {
  mlir::emitrust::ProbeOutcome outcome;

  mlir::MLIRContext context;
  bool haveFailure = false;
  context.getDiagEngine().registerHandler([&](mlir::Diagnostic &diag) {
    if (diag.getSeverity() != mlir::DiagnosticSeverity::Error || haveFailure)
      return;
    haveFailure = true;
    outcome.failure = diag.str();
    if (auto fileLoc =
            llvm::dyn_cast<mlir::FileLineColLoc>(diag.getLocation())) {
      outcome.failureFile = fileLoc.getFilename().getValue().str();
      outcome.failureLine = fileLoc.getLine();
    }
    // `unsupported: function 'f' is referenced but not defined in any
    // translation unit` and its extern-global twin: the quoted run between
    // the last `'` pair before the fixed suffix is the missing symbol.
    static constexpr llvm::StringLiteral kSuffix =
        "' is referenced but not defined in any translation unit";
    llvm::StringRef message(outcome.failure);
    if (size_t end = message.find(kSuffix); end != llvm::StringRef::npos) {
      llvm::StringRef head = message.take_front(end);
      if (size_t start = head.rfind('\''); start != llvm::StringRef::npos)
        outcome.failureSymbol = head.drop_front(start + 1).str();
    }
  });
  context.loadDialect<mlir::scf::SCFDialect, mlir::ub::UBDialect>();

  mlir::emitrust::RejectionLedger ledger;
  mlir::emitrust::ImportOptions options;
  options.recover = true;
  options.ledger = &ledger;
  options.compilationDatabasePath = compilationDatabasePath;
  options.excludedItems = mlir::emitrust::excludedItemsFor(inputs.graph, state);
  // FR-52: the probe must compile the SAME project the final run will, or it
  // would score a compiler that is not the one producing the crate — which is
  // the whole reason the probe is a real import in the first place.
  options.externalRequirements = externalRequirementsPolicy();
  // FR-57a: same same-project reasoning as the FR-52 policy above.
  options.deferExternals = deferExternalsFlag;

  mlir::OwningOpRef<mlir::ModuleOp> module =
      mlir::emitrust::importCProject(paths, extra, options, context);
  // The rejections are facts whether or not the import survived: an item the
  // coloring called Green and the importer refused is a learned fact even on
  // a run that later died for an unrelated reason.
  for (const mlir::emitrust::RejectedItem &item : ledger.getItems())
    outcome.rejections.push_back({item.symbol, item.stubbed, item.blockerTag});
  if (!module) {
    if (outcome.failure.empty())
      outcome.failure = "the import failed without a located diagnostic";
    return outcome;
  }
  // Lowering is part of the probe because it is part of producing a crate: a
  // subset that imports but does not lower yields no output, and scoring it
  // as if it did would send the search down a branch that cannot pay off.
  if (mlir::failed(runPipeline(*module))) {
    if (outcome.failure.empty())
      outcome.failure = "the lowering pipeline failed";
    return outcome;
  }

  llvm::StringSet<> emitted = emitrustcc::collectEmittedSymbols(*module);
  emitrustcc::ProgressReport report = emitrustcc::buildProgressReport(
      crateName, &inputs.graph, &inputs.coloring, ledger.getItems(), emitted);
  outcome.imported = true;
  outcome.ported = report.count(emitrustcc::ItemStatus::Ported);
  outcome.stubbed = report.count(emitrustcc::ItemStatus::Stubbed);
  outcome.dropped = report.count(emitrustcc::ItemStatus::Dropped);
  return outcome;
}

/// The cargo package name for this invocation: `--crate-name` when given;
/// otherwise, for a single input its stem (historical behavior), and for
/// several inputs the `-o` crate-directory stem (the input stems are
/// ambiguous). A `--compdb` run with no positional inputs takes the same
/// crate-directory stem: the database's file list is a project, not one
/// nameable input.
///
/// FR-139: an EXPLICIT `--crate-name` that is already a usable name is taken
/// VERBATIM; every derived name, and every explicit name that is not usable,
/// still goes through `sanitizeCrateName`. The sanitizer lowercases, so
/// `--crate-name=Sieve` used to become `sieve` and the `libSieve.so` a
/// dlopen host asks for by name could not be produced at all. Nothing that
/// exists today shifts: every name the sanitizer already accepts unchanged
/// is by construction usable, so the two paths agree on it.
static std::string deducedCrateName(llvm::ArrayRef<std::string> inputs) {
  if (!crateNameOpt.empty() && emitrustcc::isUsableCrateName(crateNameOpt))
    return crateNameOpt.getValue();
  llvm::StringRef stem;
  if (!crateNameOpt.empty())
    stem = llvm::StringRef(crateNameOpt);
  else if (inputs.size() == 1)
    stem = llvm::sys::path::stem(inputs.front());
  else
    stem = llvm::sys::path::stem(outputPath);
  return emitrustcc::sanitizeCrateName(stem);
}

/// Collects the `-I`, `-isystem`, and `--extra-arg` options into one clang
/// argument list, interleaved by command-line position so the include search
/// order matches what the user wrote.
static std::vector<std::string> collectExtraClangArgs() {
  std::vector<std::pair<unsigned, std::vector<std::string>>> items;
  for (unsigned i = 0, e = includeDirs.size(); i != e; ++i)
    items.push_back({includeDirs.getPosition(i), {"-I" + includeDirs[i]}});
  for (unsigned i = 0, e = systemIncludeDirs.size(); i != e; ++i)
    items.push_back(
        {systemIncludeDirs.getPosition(i), {"-isystem", systemIncludeDirs[i]}});
  for (unsigned i = 0, e = extraArgs.size(); i != e; ++i)
    items.push_back({extraArgs.getPosition(i), {extraArgs[i]}});
  llvm::stable_sort(
      items, [](const auto &a, const auto &b) { return a.first < b.first; });
  std::vector<std::string> args;
  for (const auto &item : items)
    args.insert(args.end(), item.second.begin(), item.second.end());
  return args;
}

//===----------------------------------------------------------------------===//
// FR-59 -- workspace partitioning
//===----------------------------------------------------------------------===//

/// Parses the `--partition-map` file (when given) into (prefix, crate)
/// override entries, crate names sanitized. Shared by the FR-59 workspace
/// path and FR-60's ratchet (whose manifest records the partition facts).
///
/// \param overrides receives the entries, in file order.
/// \returns true on success; false after a printed error.
static bool loadPartitionOverrides(
    std::vector<std::pair<std::string, std::string>> &overrides) {
  if (partitionMapPath.empty())
    return true;
  llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> map =
      llvm::MemoryBuffer::getFile(partitionMapPath);
  if (!map) {
    llvm::errs() << "error: cannot read --partition-map '" << partitionMapPath
                 << "': " << map.getError().message() << "\n";
    return false;
  }
  for (llvm::StringRef line : llvm::split((*map)->getBuffer(), '\n')) {
    line = line.trim();
    if (line.empty() || line.starts_with("#"))
      continue;
    auto [prefix, crate] = line.split(' ');
    crate = crate.trim();
    if (prefix.empty() || crate.empty()) {
      llvm::errs() << "error: malformed --partition-map line: '" << line
                   << "' (expected '<path-prefix> <crate-name>')\n";
      return false;
    }
    overrides.emplace_back(prefix.str(), emitrustcc::sanitizeCrateName(crate));
  }
  return true;
}

/// Per-link-line-position partition facts harvested before selective re-import.
struct PartitionFacts {
  llvm::SmallVector<std::string> positionSource;
  llvm::SmallVector<std::string> positionGraph;
  std::string graphlessShard;
};

/// Maps each merged-graph symbol to the crate index that defines it.
static llvm::StringMap<unsigned>
buildSymbolCrateMap(const mlir::emitrust::ItemGraph &graph,
                    llvm::ArrayRef<llvm::SmallVector<unsigned>> ordinalMaps,
                    const emitrustcc::PartitionPlan &plan,
                    size_t positionCount) {
  llvm::SmallVector<unsigned> crateOfPosition(positionCount, 0);
  for (auto [k, map] : llvm::enumerate(ordinalMaps))
    for (unsigned position : map)
      crateOfPosition[position] = plan.unitCrate[k];
  llvm::StringMap<unsigned> crateOfSymbol;
  for (const mlir::emitrust::ItemNode &node : graph.nodes)
    if (node.tuIndex < crateOfPosition.size())
      crateOfSymbol[node.symbol] = crateOfPosition[node.tuIndex];
  return crateOfSymbol;
}

static void markNonBinLocalActor(const llvm::StringMap<unsigned> &crateOfSymbol,
                                 llvm::StringRef symbol, unsigned actorIndex,
                                 unsigned binCrate,
                                 llvm::MutableArrayRef<bool> binLocal) {
  auto it = crateOfSymbol.find(symbol);
  if (it == crateOfSymbol.end() || it->second != binCrate)
    binLocal[actorIndex] = false;
}

/// Rule-0 pre-demotions: an actor is bin-local iff every owned real global,
/// every arm, and every cross client places in the binary member; an
/// unplaceable symbol demotes conservatively. "@stdout" is a pseudo-global
/// with no position and never constrains placement.
static llvm::SmallVector<std::pair<unsigned, std::string>>
computePartitionPreDemotions(const emitrustcc::ActorPlan &actorPlan,
                             const llvm::StringMap<unsigned> &crateOfSymbol,
                             unsigned binCrate) {
  llvm::SmallVector<bool> binLocal(actorPlan.actors.size(), true);
  for (auto [i, actor] : llvm::enumerate(actorPlan.actors))
    for (const std::string &global : actor.globals)
      if (global != "@stdout")
        markNonBinLocalActor(crateOfSymbol, global, static_cast<unsigned>(i),
                             binCrate, binLocal);
  for (const emitrustcc::ActorFunction &fn : actorPlan.actorOfFunction) {
    if (fn.role == emitrustcc::ActorRole::Arm) {
      markNonBinLocalActor(crateOfSymbol, fn.symbol, fn.actor, binCrate,
                           binLocal);
    } else if (fn.role == emitrustcc::ActorRole::Cross) {
      for (unsigned target : fn.crossActors)
        markNonBinLocalActor(crateOfSymbol, fn.symbol, target, binCrate,
                             binLocal);
    }
  }
  llvm::SmallVector<std::pair<unsigned, std::string>> preDemotions;
  for (auto [i, local] : llvm::enumerate(binLocal))
    if (!local)
      preDemotions.emplace_back(static_cast<unsigned>(i),
                                "spans workspace crates");
  return preDemotions;
}

/// FR-62 F1b: the bin-local actor lift under `--partition`. The partition
/// path used to demote every actor; this lifts exactly the actors whose
/// whole cluster — owned globals, arms, and cross clients — sits in the
/// BINARY member's unit set, and demotes every other actor through the
/// certification's rule 0 with the `spans workspace crates` reason.
/// Soundness rests on two probed facts (design.md's F1b record):
///
///  - THE ORDINAL INVARIANT: `positionGraph` is harvested per link-line
///    position, so per-position `ActorUnit`s make `mergeLinkUnitGraphs`'s
///    running retag ordinal EQUAL the link position — the same
///    alpha-rename `renameShardTags` applied to the merged module whose
///    ops the split distributed, so the plan's symbols ARE the bin
///    module's symbols (F1a's invariant, unchanged shape).
///  - THE FR-59 GLOBALS INVARIANT: module-level state never crosses a
///    crate boundary, so an actor's globals and every function touching
///    them land in ONE crate (bin-locality is decidable from the merged
///    graph's defining positions alone), and no lib member can reference
///    into the binary crate (cargo cannot depend on a bin) — the lift's
///    rewrite set is closed within the bin module and every lib member's
///    bytes are untouched by construction.
///
/// The plan is computed over the WHOLE link line (never over the bin
/// units alone: both the ordinal invariant and cross-actor-writer
/// soundness are whole-link facts) and passed to the shared lift tail
/// INTACT — rule-0 pre-demotion keeps the universe total and the actor
/// indices stable. A position with no FR-57d graph metadata or an
/// unreadable graph demotes everything: a warning when the lift was
/// explicitly requested, silent under the stage-B default (F1a-3's
/// posture). Symbols the merged graph cannot place (no node) demote
/// their actor conservatively — fail-toward-current. Actor-aware
/// partition condensation (feeding actor edges into `planPartition` so a
/// cluster is STEERED into the binary crate) is the recorded later
/// stage, not attempted here.
///
/// \param binModule the split-out binary member's module, lifted in place.
/// \param context the module's context.
/// \param facts per link-line-position source/graph facts and first graphless
///        shard name ("" if none).
/// \param ordinalMaps per post-re-import-unit link-line positions.
/// \param plan the partition plan over those units.
/// \param binCrate the binary member's index in `plan.crates`.
/// \returns failure after a printed error (lift pass failure).
static mlir::LogicalResult
liftPartitionBinActors(mlir::ModuleOp binModule, mlir::MLIRContext &context,
                       const PartitionFacts &facts,
                       llvm::ArrayRef<llvm::SmallVector<unsigned>> ordinalMaps,
                       const emitrustcc::PartitionPlan &plan,
                       unsigned binCrate) {
  bool explicitLift = actorLiftFlag.getNumOccurrences() > 0;
  if (!facts.graphlessShard.empty()) {
    if (explicitLift)
      llvm::errs() << "warning: actor plan: --partition lift demoted every "
                      "actor: shard '"
                   << facts.graphlessShard
                   << "' carries no item-graph metadata (artifact predates "
                      "FR-57d?)\n";
    return mlir::success();
  }
  llvm::SmallVector<emitrustcc::ActorUnit> units(facts.positionGraph.size());
  for (auto [i, text] : llvm::enumerate(facts.positionGraph)) {
    units[i].sourcePaths.push_back(facts.positionSource[i]);
    units[i].graphTexts.push_back(text);
  }
  std::string graphError;
  mlir::FailureOr<mlir::emitrust::ItemGraph> graph =
      mergeLinkUnitGraphs(units, graphError);
  if (mlir::failed(graph)) {
    if (explicitLift)
      llvm::errs() << "warning: actor plan: --partition lift demoted every "
                      "actor: stored item-graph metadata is unreadable: "
                   << graphError << "\n";
    return mlir::success();
  }
  emitrustcc::ActorPlan actorPlan = emitrustcc::planActors(units, {});

  // Which crate defines each merged-graph symbol: node tuIndex is the
  // DEFINING link-line position (def-wins dedup), the ordinal maps say
  // which post-re-import unit covers it, and the partition plan says
  // which crate that unit landed in.
  llvm::StringMap<unsigned> crateOfSymbol = buildSymbolCrateMap(
      *graph, ordinalMaps, plan, facts.positionGraph.size());
  llvm::SmallVector<std::pair<unsigned, std::string>> preDemotions =
      computePartitionPreDemotions(actorPlan, crateOfSymbol, binCrate);

  return runActorLiftTail(binModule, context, *graph, actorPlan,
                          /*allowReifiedModes=*/false,
                          /*reifyingActorMode=*/false,
                          /*actorModeName=*/"",
                          /*actorModeOverrides=*/{}, preDemotions);
}

/// Harvests per-position partition facts BEFORE selective re-import replaces
/// group members; a partition without source facts has no directory rule to
/// apply, so an old artifact is a clean error here (partitioning was
/// explicitly requested).
static bool harvestPartitionFacts(llvm::ArrayRef<LoadedShard> shards,
                                  PartitionFacts &facts) {
  size_t positions = shards.size();
  facts.positionSource.resize(positions);
  facts.positionGraph.resize(positions);
  for (auto [i, shard] : llvm::enumerate(shards)) {
    std::optional<mlir::emitrust::ShardSource> source =
        mlir::emitrust::getShardSource(*shard.module);
    if (!source) {
      llvm::errs() << "error: cannot partition: shard '" << shard.name
                   << "' records no source facts (artifact predates "
                      "FR-58?)\n";
      return false;
    }
    facts.positionSource[i] = source->path;
    if (std::optional<llvm::StringRef> graph =
            mlir::emitrust::getShardItemGraph(*shard.module))
      facts.positionGraph[i] = graph->str();
    else if (facts.graphlessShard.empty())
      facts.graphlessShard = shard.name; // FR-62 F1b: demotes the lift below.
  }
  return true;
}

/// Builds partition units from post-re-import shards; each unit's member
/// positions come from its ordinal map. Impl blocks are read off the MODULE
/// (the graph does not model methods) so the orphan rule can condense them to
/// their type's crate.
static llvm::SmallVector<emitrustcc::PartitionUnit>
buildPartitionUnits(llvm::ArrayRef<LoadedShard> shards,
                    llvm::ArrayRef<llvm::SmallVector<unsigned>> ordinalMaps,
                    const PartitionFacts &facts) {
  llvm::SmallVector<emitrustcc::PartitionUnit> units(shards.size());
  for (auto [k, shard] : llvm::enumerate(shards)) {
    for (unsigned position : ordinalMaps[k]) {
      units[k].sourcePaths.push_back(facts.positionSource[position]);
      units[k].graphTexts.push_back(facts.positionGraph[position]);
    }
    for (mlir::Operation &op : shard.module.get().getBody()->getOperations())
      if (auto impl = llvm::dyn_cast<mlir::emitrust::ImplOp>(&op))
        units[k].implTypes.push_back(impl.getStructName().str());
  }
  return units;
}

static mlir::LogicalResult distributeMergedOp(
    mlir::Operation *op, mlir::MLIRContext &context,
    const llvm::DenseMap<mlir::Operation *, unsigned> &opUnit,
    const emitrustcc::PartitionPlan &plan,
    llvm::MutableArrayRef<mlir::OwningOpRef<mlir::ModuleOp>> crateModules) {
  if (llvm::isa<mlir::emitrust::UseOp, mlir::emitrust::VerbatimOp>(op)) {
    mlir::OpBuilder builder(&context);
    for (mlir::OwningOpRef<mlir::ModuleOp> &crateModule : crateModules) {
      builder.setInsertionPointToEnd(crateModule->getBody());
      builder.clone(*op);
    }
    op->erase();
    return mlir::success();
  }
  auto it = opUnit.find(op);
  if (it == opUnit.end()) {
    op->emitError() << "internal error: merged op has no shard attribution";
    return mlir::failure();
  }
  mlir::ModuleOp target = *crateModules[plan.unitCrate[it->second]];
  op->moveBefore(target.getBody(), target.getBody()->end());
  return mlir::success();
}

/// Splits the merged module into one verified module per crate: header ops
/// (`emitrust.use`/`emitrust.verbatim`) are cloned into every crate in their
/// merged order, every other op moves to its unit's crate, and the relative
/// item order within each crate is the merged order restricted to it.
static mlir::FailureOr<llvm::SmallVector<mlir::OwningOpRef<mlir::ModuleOp>>>
splitMergedModuleIntoCrates(
    mlir::ModuleOp merged, mlir::MLIRContext &context,
    const llvm::DenseMap<mlir::Operation *, unsigned> &opUnit,
    const emitrustcc::PartitionPlan &plan) {
  llvm::SmallVector<mlir::OwningOpRef<mlir::ModuleOp>> crateModules;
  for (size_t i = 0; i < plan.crates.size(); ++i)
    crateModules.push_back(
        mlir::ModuleOp::create(mlir::UnknownLoc::get(&context)));
  llvm::SmallVector<mlir::Operation *> mergedOps;
  for (mlir::Operation &op : merged.getBody()->getOperations())
    mergedOps.push_back(&op);
  for (mlir::Operation *op : mergedOps)
    if (mlir::failed(
            distributeMergedOp(op, context, opUnit, plan, crateModules)))
      return mlir::failure();
  for (mlir::OwningOpRef<mlir::ModuleOp> &crateModule : crateModules)
    if (mlir::failed(mlir::verify(*crateModule)))
      return mlir::failure();
  return std::move(crateModules);
}

/// FR-62 F1b: lifts the binary member's bin-local actors (see
/// `liftPartitionBinActors`); every other actor demotes with the `spans
/// workspace crates` warning. A workspace with no binary member has no driver
/// to own a handle (F2 export under --partition is a later stage), so the lift
/// skips silently — today's demoted form.
static mlir::LogicalResult liftPartitionBinaryIfEnabled(
    llvm::MutableArrayRef<mlir::OwningOpRef<mlir::ModuleOp>> crateModules,
    mlir::MLIRContext &context, const PartitionFacts &facts,
    llvm::ArrayRef<llvm::SmallVector<unsigned>> ordinalMaps,
    const emitrustcc::PartitionPlan &plan) {
  if (!actorLiftFlag)
    return mlir::success();
  int binIndex = -1;
  for (auto [i, crate] : llvm::enumerate(plan.crates))
    if (crate.isBin)
      binIndex = static_cast<int>(i);
  if (binIndex < 0)
    return mlir::success();
  return liftPartitionBinActors(*crateModules[binIndex], context, facts,
                                ordinalMaps, plan,
                                static_cast<unsigned>(binIndex));
}

static mlir::LogicalResult writeWorkspaceMemberCrate(
    const emitrustcc::PartitionCrate &crate, mlir::ModuleOp module,
    const emitrustcc::PartitionPlan &plan, bool wantTests,
    llvm::ArrayRef<std::string> testEntries,
    llvm::SmallVectorImpl<emitrustcc::TestEntryReport> &testReports) {
  emitrustcc::CrateType type =
      crate.isBin ? emitrustcc::CrateType::Bin : emitrustcc::CrateType::Lib;
  if (crate.isBin && !emitrustcc::hasCMain(module)) {
    module.emitError() << "internal error: the binary member '" << crate.name
                       << "' lost its 'c_main'";
    return mlir::failure();
  }
  llvm::SmallVector<std::string> depNames;
  for (unsigned dep : crate.deps)
    depNames.push_back(plan.crates[dep].name);
  mlir::FailureOr<std::string> rootRs =
      emitrustcc::renderCrateRoot(module, type, depNames);
  if (mlir::failed(rootRs))
    return mlir::failure();
  // The lookup inside `renderTestModule` runs against THIS member's own
  // symbol table, and that is a correctness gate rather than tidiness: the
  // binary member's root carries `use <dep>::*;` for every dependency, so a
  // test wrapping a sibling member's function would compile AND PASS there
  // (measured). Placement follows the definition, and only the definition.
  if (wantTests)
    *rootRs += emitrustcc::renderTestModule(module, testEntries, testReports);
  llvm::SmallString<256> srcDir(outputPath);
  llvm::sys::path::append(srcDir, crate.name, "src");
  if (std::error_code ec = llvm::sys::fs::create_directories(srcDir)) {
    llvm::errs() << "error: cannot create directory '" << srcDir
                 << "': " << ec.message() << "\n";
    return mlir::failure();
  }
  llvm::SmallString<256> tomlPath(outputPath);
  llvm::sys::path::append(tomlPath, crate.name, "Cargo.toml");
  llvm::SmallString<256> rootPath(srcDir);
  llvm::sys::path::append(rootPath, emitrustcc::crateRootFileName(type));
  if (mlir::failed(writeFile(tomlPath, emitrustcc::renderMemberCargoToml(
                                           crate.name, type, depNames))))
    return mlir::failure();
  return writeFile(rootPath, *rootRs);
}

static mlir::LogicalResult writePartitionedWorkspaceFiles(
    mlir::ModuleOp merged,
    llvm::ArrayRef<mlir::OwningOpRef<mlir::ModuleOp>> crateModules,
    const emitrustcc::PartitionPlan &plan) {
  if (std::error_code ec = llvm::sys::fs::create_directories(outputPath)) {
    llvm::errs() << "error: cannot create directory '" << outputPath
                 << "': " << ec.message() << "\n";
    return mlir::failure();
  }
  llvm::SmallVector<std::string> memberNames;
  for (const emitrustcc::PartitionCrate &crate : plan.crates)
    memberNames.push_back(crate.name);
  llvm::SmallString<256> rootToml(outputPath);
  llvm::sys::path::append(rootToml, "Cargo.toml");
  if (mlir::failed(
          writeFile(rootToml, emitrustcc::renderWorkspaceToml(memberNames))))
    return mlir::failure();

  // FR-160 slice 1: the entry list is a property of the REQUEST, not of a
  // member, so it is collected ONCE for the whole workspace -- hoisted out of
  // the loop because `collectTestEntries` re-reads the `--test-entries` file
  // (and re-prints its read error) on every call. The reports accumulate
  // across members and are folded after the loop; see `reportTestEntries`.
  const bool wantTests = testEntriesRequested();
  llvm::StringSet<> testEntriesFromFile;
  llvm::SmallVector<std::string> testEntries;
  if (wantTests)
    testEntries = collectTestEntries(testEntriesFromFile);
  llvm::SmallVector<emitrustcc::TestEntryReport> testReports;

  for (auto [index, crate] : llvm::enumerate(plan.crates))
    if (mlir::failed(writeWorkspaceMemberCrate(crate, *crateModules[index],
                                               plan, wantTests, testEntries,
                                               testReports)))
      return mlir::failure();

  // FR-160 slice 1: one whole-workspace judgement, after every member has had
  // its say. The found-nowhere warnings hang off the MERGED module, which
  // still carries shard 0's source location; a member module is created with
  // `UnknownLoc` and would render as `<unknown>:0:`.
  if (wantTests)
    reportTestEntries(merged.getLoc(), testEntries, testEntriesFromFile,
                      testReports);
  return mlir::success();
}

/// `--link --partition --emit=crate`: the full workspace path. Loads and
/// surfaces the shards exactly like `loadAndMergeShards`, HARVESTS each
/// link-line position's partition facts (source path, item-graph text)
/// BEFORE the selective re-import replaces group members (the returned
/// ordinal maps then say which positions each surviving unit covers), plans
/// the workspace with the pure `planPartition`, merges with per-op unit
/// attribution, SPLITS the merged module into one module per crate
/// (`emitrust.use`/`emitrust.verbatim` header ops are CLONED into every
/// member — a member gets at most an allowed unused import, never a missing
/// one), runs the FR-62 F1b bin-local actor lift on the binary member's
/// module (`liftPartitionBinActors`; lib members are never touched), and
/// writes the workspace: a virtual root manifest plus one member
/// directory per crate, the binary member last touched by `--build` through
/// the ordinary root-manifest cargo invocation.
///
/// \param inputs the link-line object/archive/shard paths, in link order.
/// \param context the context to parse, merge, and split in.
/// \returns the process exit code.
static int emitPartitionedWorkspace(llvm::ArrayRef<std::string> inputs,
                                    mlir::MLIRContext &context) {
  llvm::SmallVector<LoadedShard> shards;
  if (!loadLinkShards(inputs, context, shards))
    return 1;
  printShardRejections(shards);

  PartitionFacts facts;
  if (!harvestPartitionFacts(shards, facts))
    return 1;

  llvm::SmallVector<llvm::SmallVector<unsigned>> ordinalMaps;
  reimportFactStarvedGroups(shards, context, ordinalMaps);

  llvm::SmallVector<emitrustcc::PartitionUnit> units =
      buildPartitionUnits(shards, ordinalMaps, facts);
  std::vector<std::pair<std::string, std::string>> overrides;
  if (!loadPartitionOverrides(overrides))
    return 1;

  std::string binCrateName = deducedCrateName(inputs);
  emitrustcc::PartitionPlan plan =
      emitrustcc::planPartition(units, binCrateName, overrides);
  for (const std::string &note : plan.notes)
    llvm::errs() << "warning: workspace partition: " << note << "\n";

  // Per-op unit attribution, recorded before the merge splices everything
  // into one module (op pointers are stable across the splice; erased ops
  // are simply never looked up again).
  llvm::DenseMap<mlir::Operation *, unsigned> opUnit;
  for (auto [k, shard] : llvm::enumerate(shards))
    for (mlir::Operation &op : shard.module->getBody()->getOperations())
      opUnit[&op] = static_cast<unsigned>(k);

  llvm::SmallVector<mlir::OwningOpRef<mlir::ModuleOp>> modules;
  modules.reserve(shards.size());
  for (LoadedShard &shard : shards)
    modules.push_back(std::move(shard.module));
  mlir::FailureOr<mlir::OwningOpRef<mlir::ModuleOp>> merged =
      emitrustcc::mergeLinkShards(modules, ordinalMaps);
  if (mlir::failed(merged))
    return 1;

  mlir::FailureOr<llvm::SmallVector<mlir::OwningOpRef<mlir::ModuleOp>>>
      crateModules =
          splitMergedModuleIntoCrates(**merged, context, opUnit, plan);
  if (mlir::failed(crateModules))
    return 1;

  if (mlir::failed(liftPartitionBinaryIfEnabled(*crateModules, context, facts,
                                                ordinalMaps, plan)))
    return 1;

  if (mlir::failed(
          writePartitionedWorkspaceFiles(**merged, *crateModules, plan)))
    return 1;

  if (buildFlag && mlir::failed(buildCrate(outputPath)))
    return 1;
  return 0;
}

//===----------------------------------------------------------------------===//
// FR-60 -- artifact queries: rejection report and ratchet manifest
//===----------------------------------------------------------------------===//

static emitrustcc::ShardFacts
collectSingleShardFacts(const LoadedShard &shard) {
  emitrustcc::ShardFacts shardFacts;
  std::optional<mlir::emitrust::ShardSource> source =
      mlir::emitrust::getShardSource(*shard.module);
  shardFacts.sourcePath = source ? source->path : shard.name;
  shardFacts.rejections = mlir::emitrust::getShardRejections(*shard.module);
  for (mlir::Operation &op : shard.module.get().getBody()->getOperations()) {
    if (op.hasAttr(mlir::emitrust::kExternDeclAttrName))
      continue;
    if (llvm::isa<mlir::SymbolOpInterface>(&op))
      ++shardFacts.definitionCount;
  }
  return shardFacts;
}

static bool
computeRatchetPartitionStats(llvm::ArrayRef<LoadedShard> shards,
                             llvm::ArrayRef<emitrustcc::ShardFacts> facts,
                             llvm::ArrayRef<std::string> inputs,
                             unsigned &crates, unsigned &condensationWarnings) {
  llvm::SmallVector<emitrustcc::PartitionUnit> units(shards.size());
  for (auto [k, shard] : llvm::enumerate(shards)) {
    units[k].sourcePaths.push_back(facts[k].sourcePath);
    if (std::optional<llvm::StringRef> graph =
            mlir::emitrust::getShardItemGraph(*shard.module))
      units[k].graphTexts.push_back(graph->str());
    for (mlir::Operation &op : shard.module.get().getBody()->getOperations())
      if (auto impl = llvm::dyn_cast<mlir::emitrust::ImplOp>(&op))
        units[k].implTypes.push_back(impl.getStructName().str());
  }
  std::vector<std::pair<std::string, std::string>> overrides;
  if (!loadPartitionOverrides(overrides))
    return false;
  emitrustcc::PartitionPlan plan =
      emitrustcc::planPartition(units, deducedCrateName(inputs), overrides);
  crates = static_cast<unsigned>(plan.crates.size());
  condensationWarnings = static_cast<unsigned>(plan.notes.size());
  return true;
}

static bool checkRatchetBaseline(const emitrustcc::RatchetManifest &manifest) {
  llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> baselineFile =
      llvm::MemoryBuffer::getFile(ratchetBaselinePath);
  if (!baselineFile) {
    llvm::errs() << "error: cannot read --ratchet-baseline '"
                 << ratchetBaselinePath
                 << "': " << baselineFile.getError().message() << "\n";
    return false;
  }
  emitrustcc::RatchetManifest baseline;
  std::string parseError;
  if (!emitrustcc::parseRatchetManifest((*baselineFile)->getBuffer(), baseline,
                                        parseError)) {
    llvm::errs() << "error: malformed --ratchet-baseline '"
                 << ratchetBaselinePath << "': " << parseError << "\n";
    return false;
  }
  llvm::SmallVector<std::string> regressions =
      emitrustcc::compareRatchetManifests(baseline, manifest);
  for (const std::string &regression : regressions)
    llvm::errs() << "error: ratchet regression: " << regression << "\n";
  if (!regressions.empty())
    return false;
  for (const std::string &improvement :
       emitrustcc::ratchetImprovements(baseline, manifest))
    llvm::errs() << "ratchet improvement: " << improvement << "\n";
  return true;
}

/// `--link --emit=rejection-report` and `--link --emit=ratchet`: pure
/// queries over the shard artifacts — no merge, no re-import, no C parsed
/// (deliberately, so both scale to a kernel link line and stay
/// deterministic functions of the artifacts alone; the ratchet's FR-59
/// partition facts are likewise planned over the RAW shards). Decodes each
/// shard's source path, ledger, and module-level definition count, then
/// hands everything to the pure renderers in RatchetReport.h. Under
/// `--ratchet-baseline` the comparison runs BEFORE the manifest is
/// written: any regression is a printed error and a nonzero exit.
///
/// \param inputs the link-line object/archive/shard paths, in link order.
/// \param context the context to parse the shards in.
/// \returns the process exit code.
static int emitLinkArtifactQuery(llvm::ArrayRef<std::string> inputs,
                                 mlir::MLIRContext &context) {
  llvm::SmallVector<LoadedShard> shards;
  if (!loadLinkShards(inputs, context, shards, /*skipMissingPayloads=*/true))
    return 1;

  llvm::SmallVector<emitrustcc::ShardFacts> facts;
  facts.reserve(shards.size());
  for (const LoadedShard &shard : shards)
    facts.push_back(collectSingleShardFacts(shard));

  if (emitKind == EmitKind::RejectionReport)
    return mlir::failed(
               writeFile(outputPath, emitrustcc::renderRejectionReport(facts)))
               ? 1
               : 0;

  // --emit=ratchet.
  unsigned crates = 1;
  unsigned condensationWarnings = 0;
  if (partitionFlag && !computeRatchetPartitionStats(
                           shards, facts, inputs, crates, condensationWarnings))
    return 1;

  emitrustcc::RatchetManifest manifest =
      emitrustcc::buildRatchetManifest(facts, crates, condensationWarnings);

  if (!ratchetBaselinePath.empty() && !checkRatchetBaseline(manifest))
    return 1;

  return mlir::failed(
             writeFile(outputPath, emitrustcc::renderRatchetManifest(manifest)))
             ? 1
             : 0;
}

/// Resolved global and per-actor runtime mode settings shared by the lift
/// entry points.
struct ActorModeConfig {
  bool reifying = false;
  llvm::StringRef modeName;
  std::vector<std::pair<std::string, std::string>> overrides;
};

static bool isValidLinkEmitKind(EmitKind kind) {
  return kind == EmitKind::Rust || kind == EmitKind::Crate ||
         kind == EmitKind::ItemGraph || kind == EmitKind::RejectionReport ||
         kind == EmitKind::Ratchet || kind == EmitKind::ActorPlan;
}

static bool isLoweredEmitKind(EmitKind kind) {
  return kind == EmitKind::MLIR || kind == EmitKind::Rust ||
         kind == EmitKind::Crate;
}

static bool isCrateRootEmitKind(EmitKind kind) {
  return kind == EmitKind::Crate || kind == EmitKind::Rust;
}

static bool hasLinkIncompatibleSourceFlag() {
  return !compilationDatabasePath.empty() || recoverFlag || incrementalFlag ||
         searchFlag || deferExternalsFlag || checkRangeRefinement ||
         checkCanonicalRoundTrip;
}

static bool validateInputAndExportOptions() {
  if (inputFilenames.empty() && compilationDatabasePath.empty()) {
    llvm::errs() << "error: at least one input file is required, or "
                    "--compdb <dir-or-file> to take the source list from a "
                    "compilation database\n";
    return false;
  }
  if (buildFlag && emitKind != EmitKind::Crate) {
    llvm::errs() << "error: --build is only valid with --emit=crate\n";
    return false;
  }
  // FR-58: --link consumes already-imported, already-converted shards, so
  // everything that configures an import or the pass pipeline is meaningless
  // with it and is rejected rather than silently ignored. --emit=item-graph is
  // one exception (FR-57d): the shards CARRY their item-graph text, so dumping
  // it per shard needs no import; FR-60's rejection-report and ratchet, and
  // FR-62's actor-plan (a pure function of those same stored graphs), are the
  // others, for the same reason.
  if (linkFlag && !isValidLinkEmitKind(emitKind)) {
    llvm::errs() << "error: --link merges already-converted shards, so only "
                    "--emit=rust, --emit=crate, --emit=item-graph, "
                    "--emit=rejection-report, --emit=ratchet and "
                    "--emit=actor-plan apply\n";
    return false;
  }
  // FR-139: the C-ABI export shape is a property of ONE library crate. A
  // workspace member is a PATH DEPENDENCY of its siblings, and a cdylib cannot
  // be linked as one, so the combination would either break the workspace or
  // silently ignore half of what was asked. Checked before the --partition
  // validation below so the diagnostic names the real conflict rather than
  // whichever other precondition --partition also wants.
  if (cAbiExportsFlag && partitionFlag) {
    llvm::errs() << "error: --c-abi-exports does not apply under --partition: "
                    "a workspace member is a path dependency of its siblings, "
                    "which a cdylib cannot be\n";
    return false;
  }
  // FR-231: a C-ABI export and a namespace module are mutually exclusive by
  // CONSTRUCTION, not by policy. The emitter's export loop skips every item
  // carrying a module path, because FR-159 minted those paths for per-TU
  // modules whose contents are translation-unit-local and have no C symbol to
  // give. Under --namespace-modules a module path no longer implies TU-local,
  // so that skip would silently DROP the export of a namespaced `extern "C"`
  // function -- a missing symbol discovered at link time, with no diagnostic,
  // which is exactly the class of change this project refuses to make quietly.
  // Refused here rather than reinterpreted: teaching the export loop to
  // distinguish the two kinds of module path is a real feature with its own
  // wrapper-placement question (a `#[no_mangle]` item inside a `mod` is
  // exported, but its C name would then be minted by a flag the C caller never
  // saw), and shipping it as a side effect of a naming flag is how a wrong
  // number gets built later.
  if (cAbiExportsFlag && namespaceModulesFlag) {
    llvm::errs() << "error: --c-abi-exports does not apply under "
                    "--namespace-modules: an item inside a Rust module is not "
                    "exported, so a namespaced function would silently lose "
                    "its C symbol\n";
    return false;
  }
  return true;
}

static bool validatePartitionAndActorLiftOptions() {
  // FR-59: partitioning is a link-time, crate-emitting operation only — plus
  // FR-60's ratchet, whose manifest records the partition facts.
  const bool validPartitionEmit =
      emitKind == EmitKind::Crate || emitKind == EmitKind::Ratchet;
  if (partitionFlag && (!linkFlag || !validPartitionEmit)) {
    llvm::errs() << "error: --partition requires --link and --emit=crate\n";
    return false;
  }
  if (!partitionMapPath.empty() && !partitionFlag) {
    llvm::errs() << "error: --partition-map requires --partition\n";
    return false;
  }
  // FR-62: the actor map overrides the actor PLAN, so it is meaningful exactly
  // where a plan is produced.
  if (!actorMapPath.empty() && emitKind != EmitKind::ActorPlan) {
    llvm::errs() << "error: --actor-map requires --emit=actor-plan\n";
    return false;
  }
  // FR-62 slice 4: the lift runs at the tail of the lowering pipeline, so it
  // is meaningful exactly where the lowered module is consumed. The flag
  // defaults ON (stage B), so only an EXPLICIT --actor-lift on an emission
  // mode with no lowered module is a usage error; the default is simply inert
  // there.
  if (actorLiftFlag && actorLiftFlag.getNumOccurrences() > 0 &&
      !isLoweredEmitKind(emitKind)) {
    llvm::errs() << "error: --actor-lift is only valid with --emit=mlir, "
                    "--emit=rust or --emit=crate\n";
    return false;
  }
  return true;
}

/// FR-62 F3: the per-actor mode map composes exactly like --actor-mode, entry
/// by entry. A reifying (threaded/async) entry carries the same lift
/// precondition (E3's mandatory-ownership argument holds per actor) and the
/// same lowered-emission gate as the global flag, and under --link it reifies
/// nothing (the F1a link lift is same-thread only) and must say so. A
/// same-thread-only map composes silently everywhere, like
/// --actor-mode=same-thread.
static bool validateActorModeMapOptions(
    llvm::ArrayRef<std::pair<std::string, std::string>> actorModeOverrides) {
  llvm::StringRef mapReifyingMode;
  for (const auto &entry : actorModeOverrides)
    if (entry.second != "same-thread") {
      mapReifyingMode = entry.second;
      break;
    }
  if (mapReifyingMode.empty())
    return true;
  if (!actorLiftFlag) {
    llvm::errs() << "error: --actor-mode-map mode '" << mapReifyingMode
                 << "' requires the actor lift (remove "
                    "--actor-lift=false): ownership lift is a mandatory "
                    "precondition of "
                 << mapReifyingMode << " mode\n";
    return false;
  }
  if (!isLoweredEmitKind(emitKind)) {
    llvm::errs() << "error: --actor-mode-map is only valid with "
                    "--emit=mlir, --emit=rust or --emit=crate\n";
    return false;
  }
  if (linkFlag)
    llvm::errs() << "warning: --actor-mode-map under --link reifies "
                    "nothing: actor mode under --link is a later stage "
                    "(lifted actors stay same-thread)\n";
  return true;
}

/// FR-62 slice 5b/5c: the actor-mode composition rules (the SLICE-5b SPIKE
/// paragraph, verbatim contract; slice 5c makes async a real mode with the
/// SAME rules). Both non-default modes REQUIRE the lift (E3's mandatory
/// precondition: the negative control proved a non-owned cluster on a thread
/// is a silent miscompile, the worst failure direction; an async task owns its
/// state by the same argument). Under --link the lift runs same-thread only
/// (F1a; actor MODE under link is a recorded later stage), so both modes warn
/// that they reify nothing there rather than pretending otherwise.
static bool validateActorModeOptions(ActorModeConfig &actorMode) {
  actorMode.reifying = actorModeFlag == ActorModeRequest::Threaded ||
                       actorModeFlag == ActorModeRequest::Async;
  actorMode.modeName =
      actorModeFlag == ActorModeRequest::Threaded ? "threaded" : "async";
  if (actorMode.reifying && !actorLiftFlag) {
    llvm::errs() << "error: --actor-mode=" << actorMode.modeName
                 << " requires the actor lift (remove --actor-lift=false): "
                    "ownership lift is a mandatory precondition of "
                 << actorMode.modeName << " mode\n";
    return false;
  }
  if (actorModeFlag.getNumOccurrences() > 0 &&
      actorModeFlag != ActorModeRequest::SameThread &&
      !isLoweredEmitKind(emitKind)) {
    llvm::errs() << "error: --actor-mode is only valid with --emit=mlir, "
                    "--emit=rust or --emit=crate\n";
    return false;
  }
  if (actorMode.reifying && linkFlag)
    llvm::errs() << "warning: --actor-mode=" << actorMode.modeName
                 << " under --link "
                 << (actorModeFlag == ActorModeRequest::Threaded ? "threads"
                                                                 : "spawns")
                 << " nothing: actor mode under --link is a later stage "
                    "(lifted actors stay same-thread)\n";
  if (!loadActorModeOverrides(actorMode.overrides))
    return false;
  return validateActorModeMapOptions(actorMode.overrides);
}

static bool validateQueryAndLinkOptions() {
  // FR-60: both artifact queries read the shard ledgers off the link line.
  if (emitKind == EmitKind::RejectionReport && !linkFlag) {
    llvm::errs() << "error: --emit=rejection-report requires --link\n";
    return false;
  }
  if (emitKind == EmitKind::Ratchet && !linkFlag) {
    llvm::errs() << "error: --emit=ratchet requires --link\n";
    return false;
  }
  if (!ratchetBaselinePath.empty() && emitKind != EmitKind::Ratchet) {
    llvm::errs() << "error: --ratchet-baseline requires --emit=ratchet\n";
    return false;
  }
  if (linkFlag && hasLinkIncompatibleSourceFlag()) {
    llvm::errs() << "error: --link takes object/shard files, not C sources; "
                    "--compdb, --recover, --incremental, --search, "
                    "--defer-externals, --check-range-refinement and "
                    "--check-canonical-roundtrip do not apply\n";
    return false;
  }
  if (incrementalFlag && emitKind != EmitKind::Crate) {
    llvm::errs() << "error: --incremental is only valid with --emit=crate\n";
    return false;
  }
  return true;
}

static bool validateCrateAndSearchOptions() {
  // FR-51: --crate-type selects a crate SHAPE, so it is meaningful exactly
  // where a crate (or its root source) is produced.
  if (crateTypeOpt != emitrustcc::CrateTypeRequest::Auto &&
      !isCrateRootEmitKind(emitKind)) {
    llvm::errs() << "error: --crate-type is only valid with --emit=crate or "
                    "--emit=rust\n";
    return false;
  }
  // FR-139: same reasoning for --c-abi-exports, which changes the crate ROOT
  // and the manifest and so is meaningful exactly where one of them is
  // produced. The other half of its validation -- that the resolved shape is a
  // LIBRARY -- needs the module and lives with `diagnoseCAbiExports`.
  if (cAbiExportsFlag && !isCrateRootEmitKind(emitKind)) {
    llvm::errs() << "error: --c-abi-exports is only valid with --emit=crate "
                    "or --emit=rust\n";
    return false;
  }
  // FR-160 Phase C: the section scan is a parse of the C SOURCES, so it is
  // meaningful exactly where a crate root is rendered from sources. Under
  // --link the positional inputs are .o/.mlirbc shards clang cannot parse, and
  // the merge alpha-renames each shard's `tu0_` tag to its link-line position,
  // so even a source-side scan would derive wrong symbols.
  if (!testEntrySectionFlag.empty() &&
      (linkFlag || !isCrateRootEmitKind(emitKind))) {
    llvm::errs() << "error: --test-entry-section is only valid with "
                    "--emit=crate or --emit=rust, and not with --link: it "
                    "scans the C sources, which a link line does not name\n";
    return false;
  }
  // FR-160 slice 1: the generated `#[cfg(test)] mod` is TEXT APPENDED TO A
  // CRATE ROOT, so it is meaningful exactly where a crate root is rendered.
  // Every other emission -- `--emit=mlir`, and under `--link` the pure
  // artifact queries `--emit=ratchet` and `--emit=rejection-report`, which
  // return before any root exists -- used to accept the flag, exit 0 and do
  // nothing at all. A silently ignored request is the failure mode this FR
  // forbids, so it is a hard error instead.
  const bool explicitTestEntries =
      !testEntryFlag.empty() || !testEntriesFlag.empty();
  if (explicitTestEntries && !isCrateRootEmitKind(emitKind)) {
    llvm::errs() << "error: --test-entry/--test-entries is only valid with "
                    "--emit=crate or --emit=rust: no other emission renders a "
                    "crate root for the generated tests to be appended to\n";
    return false;
  }
  if (emitKind == EmitKind::Crate && outputPath == "-") {
    llvm::errs() << "error: --emit=crate requires -o <crate directory>\n";
    return false;
  }
  // FR-43: the search picks the ITEM SET of an incremental crate, so it is
  // only meaningful where there is an item set to pick — and `--emit=search`
  // is the search with the crate left off, so it implies the flag rather than
  // conflicting with it.
  if (searchFlag && emitKind != EmitKind::Crate &&
      emitKind != EmitKind::Search) {
    llvm::errs() << "error: --search is only valid with --emit=crate "
                    "--incremental or --emit=search\n";
    return false;
  }
  if (searchFlag && emitKind == EmitKind::Crate && !incrementalFlag) {
    llvm::errs() << "error: --search requires --incremental: the search "
                    "chooses which items the crate contains, which only an "
                    "incremental crate can omit\n";
    return false;
  }
  return true;
}

static bool validateDriverOptions(ActorModeConfig &actorMode) {
  return validateInputAndExportOptions() &&
         validatePartitionAndActorLiftOptions() &&
         validateActorModeOptions(actorMode) && validateQueryAndLinkOptions() &&
         validateCrateAndSearchOptions();
}

/// FR-160 Phase C: resolves the section-registered test table HERE, the one
/// place the input list and the clang arguments exist, and stashes it for
/// `collectTestEntries` -- both `appendTestModule` call sites take only a
/// `ModuleOp`, and `emitCrate` is reached only from `main`. Gated on the flag,
/// so a run without it pays no second parse.
static bool resolveSectionTestEntries(llvm::ArrayRef<std::string> inputs,
                                      llvm::ArrayRef<std::string> extra) {
  if (testEntrySectionFlag.empty())
    return true;
  std::string sectionError;
  mlir::FailureOr<llvm::SmallVector<std::string>> derived =
      mlir::emitrust::collectSectionTestEntries(
          inputs, extra, compilationDatabasePath, testEntrySectionFlag,
          sectionTestObjects, sectionError);
  // LOUD, never an empty entry list: a scan that silently found nothing
  // because the project did not parse is a vacuous `cargo test` pass.
  if (mlir::failed(derived)) {
    llvm::errs() << "error: --test-entry-section cannot parse the project "
                    "to find the '"
                 << testEntrySectionFlag << "' table"
                 << (sectionError.empty() ? "" : ": ") << sectionError << "\n";
    return false;
  }
  sectionTestEntries = std::move(*derived);
  return true;
}

static void printParseOrCompdbError(llvm::StringRef databaseError) {
  // A database load failure has its own reason; otherwise clang has already
  // printed the parse diagnostics to stderr and neither analysis raises
  // anything else.
  if (!databaseError.empty())
    llvm::errs() << compilationDatabasePath
                 << ":1:1: error: cannot load compilation database: "
                 << databaseError << "\n";
  else
    llvm::errs() << "error: failed to parse one or more inputs\n";
}

/// The item graph and the coloring are pure-AST analyses: no MLIR context, no
/// import, no pipeline. Handled before any of that machinery is set up, so
/// that both stay obtainable for a project the importer would reject.
static int runProjectAnalysis(llvm::ArrayRef<std::string> inputs,
                              llvm::ArrayRef<std::string> extra) {
  // --compdb applies here exactly as it does to an import (FR-45): the
  // analysis must see the same project, with the same per-file flags, or it
  // would describe a project the importer never compiles.
  std::string databaseError;
  std::string text;
  bool ok = false;
  if (emitKind == EmitKind::ItemGraph || emitKind == EmitKind::ActorPlan) {
    mlir::FailureOr<mlir::emitrust::ItemGraph> graph =
        mlir::emitrust::buildItemGraph(inputs, extra, compilationDatabasePath,
                                       databaseError);
    if ((ok = mlir::succeeded(graph)) &&
        renderProjectGraphText(*graph, emitKind, inputs, text) != 0)
      return 1;
  } else {
    mlir::FailureOr<mlir::emitrust::ItemColoring> coloring =
        mlir::emitrust::colorItems(inputs, extra, compilationDatabasePath,
                                   databaseError);
    if ((ok = mlir::succeeded(coloring)))
      text = coloring->print();
  }
  if (!ok) {
    printParseOrCompdbError(databaseError);
    return 1;
  }
  return mlir::failed(writeFile(outputPath, text)) ? 1 : 0;
}

/// FR-43: runs the frontier search BEFORE the compile it configures. Returns
/// an exit code when the driver should terminate (error or `--emit=search`),
/// or std::nullopt to continue into the import with `searchExcluded`.
static std::optional<int> runFrontierSearchPhase(
    llvm::ArrayRef<std::string> inputs, llvm::ArrayRef<std::string> extra,
    std::optional<mlir::emitrust::SearchInputs> &searchInputs,
    std::set<std::string, std::less<>> &searchExcluded) {
  std::string databaseError;
  mlir::FailureOr<mlir::emitrust::SearchInputs> built =
      mlir::emitrust::buildSearchInputs(inputs, extra, compilationDatabasePath,
                                        databaseError);
  if (mlir::failed(built)) {
    printParseOrCompdbError(databaseError);
    return 1;
  }
  searchInputs = std::move(*built);
  std::string crateName = deducedCrateName(inputs);
  mlir::emitrust::SearchOptions searchOptions;
  searchOptions.maxNodes = maxSearchNodes;
  mlir::emitrust::SearchResult search = mlir::emitrust::frontierSearch(
      searchInputs->graph, searchInputs->admissibility, searchOptions,
      [&](const mlir::emitrust::SearchState &state) {
        return probeSearchState(*searchInputs, inputs, extra, crateName, state);
      });
  searchExcluded =
      mlir::emitrust::excludedItemsFor(searchInputs->graph, search.best);
  // FR-50, enforced in the shipped build. `frontierSearch` asserts the same
  // postcondition, but an assertion is compiled out of a release build and
  // this is exactly the guarantee a release user is relying on: `--search`
  // must never hand back less than plain `--incremental` would have. The
  // property is structural — `best` is a maximum over probed states and the
  // admit-everything state is always one of them — so reaching this branch
  // means the probe or the score is not a function of the state. Say so
  // loudly, then fall back to the unrestricted import, which is the answer the
  // user would have got without the flag.
  if (!search.atLeastBaseline()) {
    llvm::errs() << "error: internal: the FR-43 search scored below the "
                    "unrestricted import (ported "
                 << search.bestScore.ported << " vs "
                 << search.baselineScore.ported
                 << "); falling back to --incremental without --search. Please "
                    "report this with --emit=search output.\n";
    searchExcluded.clear();
  }
  if (emitKind == EmitKind::Search)
    return mlir::failed(writeFile(outputPath, search.trace)) ? 1 : 0;
  if (!searchTracePath.empty() &&
      mlir::failed(writeFile(searchTracePath == "-"
                                 ? llvm::StringRef("/dev/stderr")
                                 : llvm::StringRef(searchTracePath),
                             search.trace)))
    return 1;
  return std::nullopt;
}

static mlir::LogicalResult
applyLinkActorLift(mlir::ModuleOp module, mlir::MLIRContext &context,
                   llvm::ArrayRef<emitrustcc::ActorUnit> units,
                   llvm::StringRef missingShard,
                   const ActorModeConfig &actorMode) {
  const bool explicitLift = actorLiftFlag.getNumOccurrences() > 0;
  std::string graphError;
  mlir::FailureOr<mlir::emitrust::ItemGraph> merged = mlir::failure();
  if (missingShard.empty())
    merged = mergeLinkUnitGraphs(units, graphError);
  const bool demoted = !missingShard.empty() || mlir::failed(merged);
  if (demoted) {
    if (explicitLift)
      llvm::errs() << "warning: actor plan: --link lift demoted every actor: "
                   << (!missingShard.empty()
                           ? "shard '" + missingShard.str() +
                                 "' carries no item-graph metadata (artifact "
                                 "predates FR-57d?)"
                           : "stored item-graph metadata is unreadable: " +
                                 graphError)
                   << "\n";
    return mlir::success();
  }
  emitrustcc::ActorPlan plan = emitrustcc::planActors(units, {});
  return runActorLiftTail(module, context, *merged, plan,
                          /*allowReifiedModes=*/false, actorMode.reifying,
                          actorMode.modeName, actorMode.overrides);
}

static std::optional<int>
prepareLinkedModule(llvm::ArrayRef<std::string> inputs,
                    mlir::MLIRContext &context,
                    const ActorModeConfig &actorMode,
                    mlir::OwningOpRef<mlir::ModuleOp> &module) {
  // FR-60: pure artifact queries, dispatched before any merge.
  if (emitKind == EmitKind::RejectionReport || emitKind == EmitKind::Ratchet)
    return emitLinkArtifactQuery(inputs, context);
  // FR-59: partitioning is a whole path of its own — it needs the per-shard
  // facts the ordinary merge deliberately strips.
  if (partitionFlag)
    return emitPartitionedWorkspace(inputs, context);
  // FR-62 F1a: --actor-lift under --link runs the SAME plan + attach + pass
  // machinery as the source path, on the MERGED module, from the stored shard
  // graphs --emit=actor-plan reads. The unit shape is load-bearing: one graph
  // text per link-line position, so the planner's running TU-ordinal retag
  // coincides with the merge's per-position alpha-rename and the plan's
  // symbols ARE the merged module's symbols (verified for solo shards and for
  // a non-contiguous re-import group alike). A shard lacking FR-57d graph
  // metadata demotes every actor — fail-toward-current, never a failed link:
  // with a NOTE when the lift was EXPLICITLY requested (the flag stays honest
  // about what it did not do), SILENTLY when the flag is stage B's default
  // (F1a-3: a default must not demand graph metadata of old artifacts — the
  // same posture as the stage-B flip's silent rule-5 record).
  const bool wantLinkLift = actorLiftFlag;
  llvm::SmallVector<emitrustcc::ActorUnit> units;
  std::string missingShard;
  if (wantLinkLift &&
      !collectLinkActorUnits(inputs, context, units, &missingShard))
    return 1;
  // FR-58: the positional inputs are objects/shards, every one of them already
  // imported AND already lowered by the FR-56 shim, so the merge replaces both
  // the import and the pass pipeline below and the merged module goes straight
  // to the emission switch. The merge STRIPS the shard metadata, which is why
  // the lift's graph facts were collected above and the attachment happens
  // after the merge, on the module the emission actually consumes.
  module = loadAndMergeShards(inputs, context);
  if (!module)
    return 1;
  if (wantLinkLift && mlir::failed(applyLinkActorLift(*module, context, units,
                                                      missingShard, actorMode)))
    return 1;
  return std::nullopt;
}

/// FR-62 slice 4 (stage B: default ON): the actor lift is the pipeline's tail.
/// The plan is a pure function of the FR-40 item graph (a second, purely
/// analytical parse, exactly as --incremental's denominator takes); the driver
/// certifies it against the demotion table and attaches the attribute
/// contract, and the pass rewrites only what is attributed.
static mlir::LogicalResult
applySourceActorLift(mlir::ModuleOp module, mlir::MLIRContext &context,
                     llvm::ArrayRef<std::string> inputs,
                     llvm::ArrayRef<std::string> extra,
                     const ActorModeConfig &actorMode) {
  std::string databaseError;
  mlir::FailureOr<mlir::emitrust::ItemGraph> graph =
      mlir::emitrust::buildItemGraph(inputs, extra, compilationDatabasePath,
                                     databaseError);
  if (mlir::failed(graph)) {
    llvm::errs() << "error: --actor-lift cannot build the project item graph"
                 << (databaseError.empty() ? "" : ": ") << databaseError
                 << "\n";
    return mlir::failure();
  }
  emitrustcc::ActorUnit unit;
  unit.sourcePaths.assign(inputs.begin(), inputs.end());
  unit.graphTexts.push_back(graph->print());
  emitrustcc::ActorPlan plan = emitrustcc::planActors(unit, {});
  // The shared F1a lift tail: attach, report, compose the actor-mode selection
  // (allowed here — this is the source path), run the passes.
  return runActorLiftTail(module, context, *graph, plan,
                          /*allowReifiedModes=*/true, actorMode.reifying,
                          actorMode.modeName, actorMode.overrides);
}

static std::optional<int> prepareSourceModule(
    llvm::ArrayRef<std::string> inputs, llvm::ArrayRef<std::string> extra,
    const std::set<std::string, std::less<>> &searchExcluded,
    mlir::MLIRContext &context, const ActorModeConfig &actorMode,
    mlir::emitrust::RejectionLedger &ledger,
    mlir::OwningOpRef<mlir::ModuleOp> &module) {
  mlir::emitrust::ImportOptions importOptions;
  // --incremental IMPLIES --recover: a partial crate is the whole point, and
  // an incremental run that hard-failed at the first unsupported item could
  // not report a per-item status for anything after it.
  importOptions.recover = recoverFlag || incrementalFlag;
  importOptions.ledger = &ledger;
  // --recover and --compdb are the pair a real C++ project needs together: the
  // database to be parsed the way its build system parses it, recovery to
  // yield anything at all.
  importOptions.compilationDatabasePath = compilationDatabasePath;
  // FR-43: the search's answer enters the compile here and nowhere else. An
  // excluded item takes FR-42's recovery path (stub if its signature maps,
  // drop otherwise), so the crate emitted below is a crate the recovering
  // importer already knew how to build — the search chose WHICH one.
  importOptions.excludedItems = searchExcluded;
  // FR-52: an unresolved external is an ERROR for a binary crate and a
  // REQUIREMENT for a library one; see `externalRequirementsPolicy`.
  importOptions.externalRequirements = externalRequirementsPolicy();
  // FR-57a: per-TU shim-path import mode; the emitted module carries
  // declaration stubs the FR-58 link step must resolve, and the Rust emitter
  // refuses a module still carrying one.
  importOptions.deferExternals = deferExternalsFlag;
  module =
      mlir::emitrust::importCProject(inputs, extra, importOptions, context);
  if (!module)
    return 1;
  // Printed before any output is written so it is visible even when a later
  // stage fails; a no-op when nothing was recovered.
  ledger.printSummary(llvm::errs());

  if (emitKind == EmitKind::Import)
    return mlir::failed(writeModule(*module, outputPath)) ? 1 : 0;

  if (mlir::failed(runPipeline(*module)))
    return 1;

  if (actorLiftFlag && mlir::failed(applySourceActorLift(
                           *module, context, inputs, extra, actorMode)))
    return 1;
  return std::nullopt;
}

static int emitRustOutput(mlir::ModuleOp module) {
  // FR-51: `--emit=rust` is the crate ROOT, whichever shape the crate would
  // have. That invariant used to hold only for an input with a `main` (the
  // no-`main` case printed a bare translation, because there was no library
  // crate for it to be the root of); now it is total.
  emitrustcc::CrateType type =
      emitrustcc::selectCrateType(crateTypeOpt, module);
  if (mlir::failed(diagnoseCrateType(module, type)))
    return 1;
  if (mlir::failed(diagnoseCAbiExports(module, type, cAbiExportsFlag)))
    return 1;
  mlir::FailureOr<std::string> source =
      emitrustcc::renderCrateRoot(module, type, cAbiExportsFlag);
  if (mlir::failed(source))
    return 1;
  appendTestModule(module, *source);
  return mlir::failed(writeFile(outputPath, *source)) ? 1 : 0;
}

/// Builds and writes FR-44/FR-49 progress artifacts for an `--incremental`
/// crate emission. The DENOMINATOR comes from the FR-40 item graph (a second,
/// purely analytical parse of the same project, skipped when `--search`
/// already parsed it), and FR-49 uses the FR-41 COLORING from the same
/// `buildSearchInputs` parse to credit each rejection to its root cause.
static mlir::LogicalResult emitIncrementalProgressReport(
    llvm::StringRef crateName, llvm::ArrayRef<std::string> inputs,
    llvm::ArrayRef<std::string> extra,
    const std::optional<mlir::emitrust::SearchInputs> &searchInputs,
    const mlir::emitrust::RejectionLedger &ledger,
    const llvm::StringSet<> &emittedSymbols) {
  std::string databaseError;
  mlir::FailureOr<mlir::emitrust::SearchInputs> analyses = mlir::failure();
  if (!searchInputs)
    analyses = mlir::emitrust::buildSearchInputs(
        inputs, extra, compilationDatabasePath, databaseError);
  if (!searchInputs && mlir::failed(analyses))
    llvm::errs() << "warning: cannot build the project item graph"
                 << (databaseError.empty() ? "" : ": ") << databaseError
                 << "; the progress report has no denominator "
                    "(denominator_source: ledger-only)\n";
  const mlir::emitrust::SearchInputs *joined = nullptr;
  if (searchInputs)
    joined = &*searchInputs;
  else if (mlir::succeeded(analyses))
    joined = &*analyses;
  emitrustcc::ProgressReport report = emitrustcc::buildProgressReport(
      crateName, joined ? &joined->graph : nullptr,
      joined ? &joined->coloring : nullptr, ledger.getItems(), emittedSymbols);
  return writeProgressArtifacts(outputPath, report);
}

static int
emitCrateOutput(mlir::ModuleOp module, llvm::ArrayRef<std::string> inputs,
                llvm::ArrayRef<std::string> extra,
                const std::optional<mlir::emitrust::SearchInputs> &searchInputs,
                const mlir::emitrust::RejectionLedger &ledger) {
  emitrustcc::CrateType type =
      emitrustcc::selectCrateType(crateTypeOpt, module);
  if (mlir::failed(diagnoseCrateType(module, type)))
    return 1;
  if (mlir::failed(diagnoseCAbiExports(module, type, cAbiExportsFlag)))
    return 1;
  std::string crateName = deducedCrateName(inputs);
  // FR-44: the emitted symbol table is read BEFORE the crate is written,
  // because it is evidence about the very module being rendered.
  llvm::StringSet<> emittedSymbols;
  if (incrementalFlag)
    emittedSymbols = emitrustcc::collectEmittedSymbols(module);
  if (mlir::failed(
          emitCrate(module, outputPath, crateName, type, cAbiExportsFlag)))
    return 1;
  if (incrementalFlag &&
      mlir::failed(emitIncrementalProgressReport(
          crateName, inputs, extra, searchInputs, ledger, emittedSymbols)))
    return 1;
  if (buildFlag && mlir::failed(buildCrate(outputPath)))
    return 1;
  return 0;
}

static int
emitFinalOutput(mlir::ModuleOp module, llvm::ArrayRef<std::string> inputs,
                llvm::ArrayRef<std::string> extra,
                const std::optional<mlir::emitrust::SearchInputs> &searchInputs,
                const mlir::emitrust::RejectionLedger &ledger) {
  switch (emitKind.getValue()) {
  case EmitKind::ItemGraph:
  case EmitKind::Coloring:
  case EmitKind::ActorPlan:
    llvm_unreachable("handled before the import");
  case EmitKind::RejectionReport:
  case EmitKind::Ratchet:
    llvm_unreachable("handled inside the --link dispatch");
  case EmitKind::Search:
    llvm_unreachable("handled before the import");
  case EmitKind::Import:
    llvm_unreachable("handled before the pipeline");
  case EmitKind::MLIR:
    return mlir::failed(writeModule(module, outputPath)) ? 1 : 0;
  case EmitKind::Rust:
    return emitRustOutput(module);
  case EmitKind::Crate:
    return emitCrateOutput(module, inputs, extra, searchInputs, ledger);
  }
  llvm_unreachable("covered switch");
}

/// Tool entry point: validates the option combination, imports the C inputs,
/// runs the lowering pipeline, and produces the selected output. Returns
/// nonzero on any error; diagnostics have already been printed.
int main(int argc, char **argv) {
  llvm::InitLLVM initLlvm(argc, argv);
  llvm::cl::ParseCommandLineOptions(argc, argv,
                                    "EmitRust C-to-Rust transpiler driver\n");

  // FR-53: enable the idiomatic Rust rename for every naming consumer (importer
  // and item graph) before any symbol is named. Set once here so the two paths
  // cannot disagree.
  mlir::emitrust::idiomaticRenameEnabled() = !preserveCNamesFlag;
  // FR-231: same posture, same reason -- the importer, the FR-40 item graph
  // and the clang-free emitter all name symbols and must agree on the shape.
  mlir::emitrust::namespaceModulesEnabled() = namespaceModulesFlag;

  ActorModeConfig actorMode;
  if (!validateDriverOptions(actorMode))
    return 1;

  std::vector<std::string> inputs(inputFilenames.begin(), inputFilenames.end());
  std::vector<std::string> extra = collectExtraClangArgs();
  if (!resolveSectionTestEntries(inputs, extra))
    return 1;

  // FR-57d: under --link the item graph comes from the shards' stored metadata,
  // per shard in link-line order — no C is parsed at all.
  if (linkFlag && emitKind == EmitKind::ItemGraph)
    return emitLinkShardItemGraphs(inputs, outputPath);

  // FR-62: under --link the actor plan is computed from those same stored shard
  // graphs — a pure artifact query, one unit per shard.
  if (linkFlag && emitKind == EmitKind::ActorPlan)
    return emitLinkActorPlan(inputs, outputPath);

  if (isProjectAnalysis(emitKind))
    return runProjectAnalysis(inputs, extra);

  const bool runSearch = searchFlag || emitKind == EmitKind::Search;
  std::optional<mlir::emitrust::SearchInputs> searchInputs;
  std::set<std::string, std::less<>> searchExcluded;
  if (runSearch)
    if (std::optional<int> code =
            runFrontierSearchPhase(inputs, extra, searchInputs, searchExcluded))
      return *code;

  mlir::MLIRContext context;
  context.getDiagEngine().registerHandler(
      [](mlir::Diagnostic &diag) { printDiagnostic(diag); });
  // importC loads emitrust/func/arith/memref/cf; the passes declare their own
  // dependent dialects, but load the lifting targets explicitly so the context
  // never depends on pass-internal registration details.
  context.loadDialect<mlir::scf::SCFDialect, mlir::ub::UBDialect>();

  // FR-42: the ledger outlives the import so the summary can be printed after
  // the module has been produced (and, on a recovered compile, after the
  // pipeline has confirmed the surviving subset is still lowerable).
  mlir::emitrust::RejectionLedger ledger;
  mlir::OwningOpRef<mlir::ModuleOp> module;
  if (linkFlag) {
    if (std::optional<int> code =
            prepareLinkedModule(inputs, context, actorMode, module))
      return *code;
  } else {
    if (std::optional<int> code = prepareSourceModule(
            inputs, extra, searchExcluded, context, actorMode, ledger, module))
      return *code;
  }

  return emitFinalOutput(*module, inputs, extra, searchInputs, ledger);
}
