//===- StdFormatString.cpp - std::format string to printf directives -----===//
//
// FR-292. See StdFormatString.h. The mapping below is exact only for the
// argument categories it accepts; everything else is refused:
//
//  * `{}` / `{:d}` on an integer is `%d` / `%u` (`%lld` / `%llu` for 64-bit);
//    `x` / `X` / `o` only on UNSIGNED integers, because std::format prints a
//    negative value sign-and-magnitude ("-ff") where printf prints its
//    two's-complement bit pattern;
//  * `#` is dropped on decimal (it adds no prefix) and kept on `o`; it is
//    refused on `x` / `X`, whose "0x" std::format also writes for zero and
//    printf does not;
//  * plain `char` prints as a character (`%c`), left-aligned by default;
//    `{:d}` prints its unsigned char value (P2909): `%hhu`;
//  * floating fields need a type or a precision: `{}` with neither is the
//    shortest round-trip form, which printf cannot spell; `{:.P}` is `%.Pg`
//    (to_chars general with a precision is printf's %g, but not under `#`);
//  * strings are left-aligned by default (printf right-aligns);
//  * a fill other than space, `^` centring, `L`, nested `{}` width or
//    precision, and the `a A b B p P ?` types are refused.
//
//===----------------------------------------------------------------------===//

#include "StdFormatString.h"

#include "llvm/Support/raw_ostream.h"

#include <optional>

namespace mlir::emitrust::stdformat {
namespace {

constexpr const char *kDigits = "0123456789";

/// One replacement field's parsed std-format-spec ([format.string.std]).
struct FieldSpec {
  std::optional<unsigned> argId;
  char fill = ' ';
  char align = 0; // 0, '<', '>' or '^'
  char sign = 0;  // 0, '+', '-' or ' '
  bool alternate = false;
  bool zeroPad = false;
  int width = -1;
  int precision = -1;
  char type = 0; // 0 when absent
};

/// Cursor over the format string with the small lexical helpers the
/// grammar needs. Every refusal sets `reason` and returns false.
class Parser {
public:
  explicit Parser(llvm::StringRef text) : text(text) {}

  bool atEnd() const { return pos >= text.size(); }
  char peek() const { return atEnd() ? '\0' : text[pos]; }
  char peekAt(size_t offset) const {
    return pos + offset < text.size() ? text[pos + offset] : '\0';
  }
  void advance(size_t n = 1) { pos += n; }

  /// Reads a decimal number (at most nine digits, so it fits an int).
  bool readNumber(int &value, std::string &reason) {
    size_t start = pos;
    while (!atEnd() && llvm::StringRef(kDigits).contains(peek()))
      advance();
    size_t length = pos - start;
    if (length == 0) {
      reason = "std::format number expected";
      return false;
    }
    if (length > 9) {
      reason = "std::format number too large";
      return false;
    }
    value = std::stoi(text.substr(start, length).str());
    return true;
  }

  bool parseField(FieldSpec &spec, std::string &reason);

private:
  bool parseArgId(FieldSpec &spec, std::string &reason);
  bool parseFillAlign(FieldSpec &spec, std::string &reason);
  void parseFlags(FieldSpec &spec);
  bool parseWidthPrecision(FieldSpec &spec, std::string &reason);
  bool parseType(FieldSpec &spec, std::string &reason);

  llvm::StringRef text;
  size_t pos = 0;
};

bool Parser::parseArgId(FieldSpec &spec, std::string &reason) {
  if (!llvm::StringRef(kDigits).contains(peek()))
    return true;
  if (peek() == '0' && llvm::StringRef(kDigits).contains(peekAt(1))) {
    reason = "std::format arg-id with a leading zero";
    return false;
  }
  int id = 0;
  if (!readNumber(id, reason))
    return false;
  spec.argId = static_cast<unsigned>(id);
  return true;
}

bool Parser::parseFillAlign(FieldSpec &spec, std::string &reason) {
  auto isAlign = [](char c) { return c == '<' || c == '>' || c == '^'; };
  if (isAlign(peekAt(1)) && peek() != '{' && peek() != '}') {
    spec.fill = peek();
    spec.align = peekAt(1);
    advance(2);
  } else if (isAlign(peek())) {
    spec.align = peek();
    advance();
  }
  if (spec.fill != ' ') {
    reason = "std::format fill character other than a space";
    return false;
  }
  if (spec.align == '^') {
    reason = "std::format centre alignment '^'";
    return false;
  }
  return true;
}

void Parser::parseFlags(FieldSpec &spec) {
  if (peek() == '+' || peek() == '-' || peek() == ' ') {
    spec.sign = peek();
    advance();
  }
  if (peek() == '#') {
    spec.alternate = true;
    advance();
  }
  if (peek() == '0') {
    spec.zeroPad = true;
    advance();
  }
}

bool Parser::parseWidthPrecision(FieldSpec &spec, std::string &reason) {
  if (peek() == '{') {
    reason = "std::format width taken from an argument";
    return false;
  }
  if (llvm::StringRef(kDigits).contains(peek()) &&
      !readNumber(spec.width, reason))
    return false;
  if (peek() != '.')
    return true;
  advance();
  if (peek() == '{') {
    reason = "std::format precision taken from an argument";
    return false;
  }
  return readNumber(spec.precision, reason);
}

bool Parser::parseType(FieldSpec &spec, std::string &reason) {
  if (peek() == 'L') {
    reason = "std::format locale-specific form 'L'";
    return false;
  }
  if (atEnd() || peek() == '}')
    return true;
  if (!llvm::StringRef("cdeEfFgGosxX").contains(peek())) {
    reason = std::string("std::format presentation type '") + peek() + "'";
    return false;
  }
  spec.type = peek();
  advance();
  return true;
}

/// Parses one replacement field; the cursor is just past its `{`.
bool Parser::parseField(FieldSpec &spec, std::string &reason) {
  if (!parseArgId(spec, reason))
    return false;
  if (peek() == ':') {
    advance();
    if (!parseFillAlign(spec, reason))
      return false;
    parseFlags(spec);
    if (!parseWidthPrecision(spec, reason) || !parseType(spec, reason))
      return false;
  }
  if (peek() != '}') {
    reason = "malformed std::format replacement field";
    return false;
  }
  advance();
  return true;
}

/// Builds `%[flags][width][.prec][length]conv`.
std::string directive(llvm::StringRef flags, int width, int precision,
                      llvm::StringRef length, char conv) {
  std::string out;
  llvm::raw_string_ostream os(out);
  os << '%' << flags;
  if (width >= 0)
    os << width;
  if (precision >= 0)
    os << '.' << precision;
  os << length << conv;
  return os.str();
}

/// The '-' (left-align) flag for a field whose default alignment is
/// `defaultLeft`.
bool leftAligned(const FieldSpec &spec, bool defaultLeft) {
  if (spec.align == '<')
    return true;
  if (spec.align == '>')
    return false;
  return defaultLeft;
}

bool mapInteger(const FieldSpec &spec, const ArgInfo &arg, std::string &out,
                std::string &reason) {
  bool isSigned = arg.kind == ArgKind::SignedInt;
  char conv = isSigned ? 'd' : 'u';
  if (spec.type == 'x' || spec.type == 'X' || spec.type == 'o') {
    if (isSigned) {
      reason = "std::format radix form of a signed integer (std::format "
               "prints a negative value as sign and magnitude; cast to the "
               "unsigned type to print the bit pattern)";
      return false;
    }
    conv = spec.type;
  } else if (spec.type == 'c') {
    reason = "std::format 'c' on an integer argument (cast it to char)";
    return false;
  }
  if (spec.alternate && (conv == 'x' || conv == 'X')) {
    reason = "std::format '#' on a hexadecimal field (std::format writes the "
             "0x prefix for zero too)";
    return false;
  }
  std::string flags;
  if (leftAligned(spec, /*defaultLeft=*/false))
    flags += '-';
  if (spec.sign == '+' || spec.sign == ' ') {
    if (!isSigned) {
      reason = "std::format sign option on an unsigned integer";
      return false;
    }
    flags += spec.sign;
  }
  if (spec.alternate && conv == 'o')
    flags += '#';
  // [format.string.std]: the '0' option is ignored when an alignment is
  // given; printf ignores it next to '-'.
  if (spec.zeroPad && spec.align == 0)
    flags += '0';
  llvm::StringRef length;
  if (arg.bits == 64)
    length = "ll";
  else if (arg.bits == 8)
    length = "hh";
  out = directive(flags, spec.width, -1, length, conv);
  return true;
}

bool mapChar(const FieldSpec &spec, const ArgInfo &arg, std::string &out,
             std::string &reason) {
  // [format.string.std] as amended by P2909 (libstdc++ 14+): a char under an
  // integer presentation is formatted as its UNSIGNED CHAR value, so
  // `{:d}` of (char)-56 prints 200. printf's `%hhu` converts the promoted
  // argument the same way; `%d` would print -56.
  if (spec.type == 'd')
    return mapInteger(spec, ArgInfo{ArgKind::UnsignedInt, 8}, out, reason);
  if (spec.type != 0 && spec.type != 'c') {
    reason = std::string("std::format presentation type '") + spec.type +
             "' on a char argument";
    return false;
  }
  if (spec.sign || spec.alternate || spec.zeroPad || spec.precision >= 0) {
    reason = "std::format numeric option on a char argument";
    return false;
  }
  out = directive(leftAligned(spec, /*defaultLeft=*/true) ? "-" : "",
                  spec.width, -1, "", 'c');
  return true;
}

bool mapFloat(const FieldSpec &spec, std::string &out, std::string &reason) {
  char conv = spec.type;
  int precision = spec.precision;
  if (conv == 0) {
    if (precision < 0) {
      reason = "std::format shortest round-trip floating-point form (give a "
               "presentation type such as 'f' or 'g', or a precision)";
      return false;
    }
    // A bare precision is to_chars' general form, which is printf's %g --
    // except under '#': std::format keeps trailing zeros only for an explicit
    // 'g' / 'G' type, so `{:#.3}` of 19.0 is "19." where %#.3g is "19.0".
    if (spec.alternate) {
      reason = "std::format '#' with a precision and no presentation type "
               "(write the 'g' type)";
      return false;
    }
    conv = 'g';
  }
  if (!llvm::StringRef("eEfFgG").contains(conv)) {
    reason = std::string("std::format presentation type '") + conv +
             "' on a floating-point argument";
    return false;
  }
  if (precision < 0)
    precision = 6;
  std::string flags;
  if (leftAligned(spec, /*defaultLeft=*/false))
    flags += '-';
  if (spec.sign == '+' || spec.sign == ' ')
    flags += spec.sign;
  if (spec.alternate)
    flags += '#';
  if (spec.zeroPad && spec.align == 0)
    flags += '0';
  out = directive(flags, spec.width, precision, "", conv);
  return true;
}

bool mapString(const FieldSpec &spec, std::string &out, std::string &reason) {
  if (spec.type != 0 && spec.type != 's') {
    reason = std::string("std::format presentation type '") + spec.type +
             "' on a string argument";
    return false;
  }
  if (spec.sign || spec.alternate || spec.zeroPad) {
    reason = "std::format numeric option on a string argument";
    return false;
  }
  out = directive(leftAligned(spec, /*defaultLeft=*/true) ? "-" : "",
                  spec.width, spec.precision, "", 's');
  return true;
}

bool isInteger(ArgKind kind) {
  return kind == ArgKind::SignedInt || kind == ArgKind::UnsignedInt;
}

bool isCharArg(const ArgInfo &arg) { return arg.kind == ArgKind::Char; }

bool isFloatArg(const ArgInfo &arg) { return arg.kind == ArgKind::Float; }

bool isCStringArg(const ArgInfo &arg) { return arg.kind == ArgKind::CString; }

bool mapField(const FieldSpec &spec, const ArgInfo &arg, std::string &out,
              std::string &reason) {
  if (isInteger(arg.kind)) {
    if (spec.precision >= 0) {
      reason = "std::format precision on an integer argument";
      return false;
    }
    return mapInteger(spec, arg, out, reason);
  }
  if (isCharArg(arg))
    return mapChar(spec, arg, out, reason);
  if (isFloatArg(arg))
    return mapFloat(spec, out, reason);
  if (isCStringArg(arg))
    return mapString(spec, out, reason);
  reason = "std::format argument of a type outside the supported set "
           "(integers, char, float, double, C strings)";
  return false;
}

/// Resolves a field's argument index under C++'s automatic / manual
/// numbering rule (mixing the two is ill-formed).
bool resolveArgId(const FieldSpec &spec, unsigned &next,
                  std::optional<bool> &manual, unsigned &index,
                  std::string &reason) {
  bool isManual = spec.argId.has_value();
  if (manual && *manual != isManual) {
    reason = "std::format string mixing automatic and manual argument "
             "numbering";
    return false;
  }
  manual = isManual;
  index = isManual ? *spec.argId : next++;
  return true;
}

} // namespace

bool translate(llvm::StringRef format, llvm::ArrayRef<ArgInfo> args,
               Translation &out, std::string &reason) {
  out = Translation();
  Parser parser(format);
  unsigned next = 0;
  std::optional<bool> manual;
  while (!parser.atEnd()) {
    char c = parser.peek();
    parser.advance();
    if (c == '}') {
      if (parser.peek() != '}') {
        reason = "unmatched '}' in std::format string";
        return false;
      }
      parser.advance();
      out.printfFormat += '}';
      continue;
    }
    if (c != '{') {
      out.printfFormat += c == '%' ? std::string("%%") : std::string(1, c);
      continue;
    }
    if (parser.peek() == '{') {
      parser.advance();
      out.printfFormat += '{';
      continue;
    }
    FieldSpec spec;
    unsigned index = 0;
    std::string conversion;
    if (!parser.parseField(spec, reason) ||
        !resolveArgId(spec, next, manual, index, reason))
      return false;
    if (index >= args.size()) {
      reason = "std::format arg-id past the last argument";
      return false;
    }
    if (!mapField(spec, args[index], conversion, reason))
      return false;
    out.printfFormat += conversion;
    out.argOrder.push_back(index);
  }
  return true;
}

} // namespace mlir::emitrust::stdformat
