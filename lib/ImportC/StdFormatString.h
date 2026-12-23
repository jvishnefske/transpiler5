//===- StdFormatString.h - std::format string to printf directives -------===//
//
// FR-292: C++23 `std::print` / `std::println` lower through the printf
// machinery (`translatePrintfFormat`). This header is the pure, clang-free
// half of that lowering: it parses a `std::format` format string
// ([format.string], C++23) and, given the category of every argument,
// rewrites it into a printf format whose output is byte-for-byte the output
// `std::format` produces for those argument types. Every replacement field
// that has no exact printf equivalent is refused with a reason phrased in
// `std::format` terms, which the importer turns into a located rejection.
//
//===----------------------------------------------------------------------===//

#ifndef EMITRUST_IMPORTC_STDFORMATSTRING_H
#define EMITRUST_IMPORTC_STDFORMATSTRING_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"

#include <string>
#include <vector>

namespace mlir::emitrust::stdformat {

/// What `std::format` does with an argument depends only on its type
/// category; the importer classifies each argument's clang type into one of
/// these before calling `translate`.
enum class ArgKind {
  SignedInt,   // signed char, short, int, long, long long
  UnsignedInt, // their unsigned twins
  Char,        // plain `char`: formatted as a character, not a number
  Float,       // float or double (`bits` tells them apart)
  CString,     // `const char *` / a char array (NUL-terminated)
  Other,       // anything else: refused
};

struct ArgInfo {
  ArgKind kind = ArgKind::Other;
  /// Width in bits of an integer or floating argument (8..64); unused
  /// otherwise.
  unsigned bits = 0;
};

/// The printf twin of a `std::format` string: `printfFormat` holds one
/// conversion per replacement field, and `argOrder[i]` is the index of the
/// `std::print` argument that conversion `i` consumes (a manual arg-id may
/// reorder or repeat arguments, or leave one unused).
struct Translation {
  std::string printfFormat;
  std::vector<unsigned> argOrder;
};

/// Translates `format` (decoded bytes, `{{`/`}}` still escaped) for
/// arguments of the given kinds. On success fills `out` and returns true; on
/// refusal returns false with `reason` set (no "unsupported:" prefix).
bool translate(llvm::StringRef format, llvm::ArrayRef<ArgInfo> args,
               Translation &out, std::string &reason);

} // namespace mlir::emitrust::stdformat

#endif // EMITRUST_IMPORTC_STDFORMATSTRING_H
