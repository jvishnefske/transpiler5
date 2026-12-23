//===- ProbeEndToEnd.h - a changed test input through emitrust-cc's tail --===//
//
// See EndToEnd.cpp: a mutation case's changed AST is imported, lowered,
// actor-lifted and rendered exactly as `emitrust-cc --emit=crate` renders a
// parsed C file, so an EndToEnd byte-diff test can run on a program no C
// spelling of which static analysis accepts.
//
//===----------------------------------------------------------------------===//

#ifndef EMITRUST_TOOLS_AST_PROBE_PROBEENDTOEND_H
#define EMITRUST_TOOLS_AST_PROBE_PROBEENDTOEND_H

#include "ProbeNodes.h"

#include "llvm/ADT/StringRef.h"

namespace emitrust_probe {

/// What `--emit=<kind>` asked for.
struct EndToEndRequest {
  /// (emitrust-ast-probe.cpp's kEmitKinds spells them in this order.)
  enum class Kind { Rust, Crate, C, Check, ItemGraph };
  Kind kind = Kind::Rust;
  /// Leave the input unchanged (the twin), instead of applying the case.
  bool twin = false;
  /// The C input file the case changes.
  llvm::StringRef input;
  /// The crate directory (`--emit=crate`).
  llvm::StringRef output;
  /// The package name written into Cargo.toml (`--emit=crate`).
  llvm::StringRef crateName;
  /// `--crate-type=lib`: emitrust-cc's library crate (external requirements
  /// become traits), instead of its `auto` default.
  bool library = false;
  /// `--c-abi-exports`: emitrust-cc's FR-139 C-ABI export set.
  bool cAbiExports = false;
  /// `--namespace-modules`: emitrust-cc's FR-231 namespace modules.
  bool namespaceModules = false;
};

/// Runs `entry` on `request.input` through emitrust-cc's parse, import,
/// lowering, actor lift and crate rendering. Returns the process exit code.
int runEndToEnd(const Case &entry, const EndToEndRequest &request);

} // namespace emitrust_probe

#endif // EMITRUST_TOOLS_AST_PROBE_PROBEENDTOEND_H
