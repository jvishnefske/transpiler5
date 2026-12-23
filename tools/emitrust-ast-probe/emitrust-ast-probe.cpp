//===- emitrust-ast-probe.cpp - importer checks driven by built ASTs ------===//
//
// Some importer behaviours hang on C/C++ constructs that static analysis
// reports in every legal spelling: a comparison between two distinct enum
// types, a bare `throw;` with no active handler, and a top-level `volatile`
// on a by-value scalar parameter. This tool tests those behaviours without
// any source text for the construct: it builds the clang AST from nodes,
// the way Sema would have built it, and runs the importer on it.
//
//   emitrust-ast-probe <case>            import the case and print the module
//   emitrust-ast-probe --recover <case>  the same under recoverable import
//   emitrust-ast-probe --shape <case>    check the builder against clang
//
// The `--shape` mode guards against the builder drifting from what clang
// really produces. Each case has a LEGAL twin that differs from it in one
// fact only (the second operand's enum, whether the rethrow sits in a
// handler, whether the parameter carries the qualifier). The twin is built
// by the same builder AND parsed by clang from its source text, and the two
// trees must print identically, cast kinds and types included.
//
// The fall-through chain cases (bodies of 32 to 64 sections) live in
// ChainCases.cpp; the node constructors all cases share are in ProbeNodes.h.
//
//===----------------------------------------------------------------------===//

#include "../../lib/ImportC/CImporterInternal.h"
#include "EmitRust/ClangProjectParser.h"
#include "ProbeEndToEnd.h"
#include "ProbeNodes.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/MemRef/IR/MemRef.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/Stmt.h"
#include "clang/AST/StmtCXX.h"
#include "clang/Frontend/ASTUnit.h"
#include "clang/Tooling/Tooling.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/raw_ostream.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace emitrust_probe;
using clang::ASTContext;
using clang::SourceLocation;

//===----------------------------------------------------------------------===//
// Node helpers
//===----------------------------------------------------------------------===//

/// A throw expression; `payload` is null for a bare `throw;`. No payload
/// here names a variable, so none is a thrown variable in scope.
clang::Expr *throwExpr(const ASTContext &ctx, clang::Expr *payload) {
  return new (ctx) clang::CXXThrowExpr(payload, ctx.VoidTy, SourceLocation(),
                                       /*IsThrownVariableInScope=*/false);
}

/// `enum <name> { <enumerator> };` with the underlying type C gives an enum
/// whose values are all non-negative and fit `int`.
clang::EnumDecl *makeEnum(ASTContext &ctx, llvm::StringRef name,
                          llvm::StringRef enumerator) {
  clang::TranslationUnitDecl *tu = ctx.getTranslationUnitDecl();
  clang::EnumDecl *decl = clang::EnumDecl::Create(
      ctx, tu, SourceLocation(), SourceLocation(), &ctx.Idents.get(name),
      nullptr, false, false, false);
  decl->startDefinition();
  clang::EnumConstantDecl *constant = clang::EnumConstantDecl::Create(
      ctx, decl, SourceLocation(), &ctx.Idents.get(enumerator), ctx.IntTy,
      nullptr, llvm::APSInt(llvm::APInt(ctx.getIntWidth(ctx.IntTy), 0)));
  decl->addDecl(constant);
  decl->completeDefinition(ctx.UnsignedIntTy, ctx.UnsignedIntTy,
                           /*NumPositiveBits=*/0, /*NumNegativeBits=*/0);
  tu->addDecl(decl);
  return decl;
}

//===----------------------------------------------------------------------===//
// Cases
//===----------------------------------------------------------------------===//

/// enum A { Left }; enum B { Right };
/// int same(enum A a, enum <A or B> b) { return a == b; }
void buildEnumCompare(ASTContext &ctx, bool distinct) {
  const clang::EnumDecl *first = makeEnum(ctx, "A", "Left");
  const clang::EnumDecl *second = makeEnum(ctx, "B", "Right");
  clang::QualType firstType = ctx.getEnumType(first);
  clang::QualType secondType =
      distinct ? ctx.getEnumType(second) : ctx.getEnumType(first);
  clang::FunctionDecl *fn =
      makeFunction(ctx, "same", ctx.IntTy, {firstType, secondType}, {"a", "b"});
  clang::Expr *lhs =
      implicitCast(ctx, ctx.UnsignedIntTy, clang::CK_IntegralCast,
                   readVar(ctx, fn->getParamDecl(0)));
  clang::Expr *rhs =
      implicitCast(ctx, ctx.UnsignedIntTy, clang::CK_IntegralCast,
                   readVar(ctx, fn->getParamDecl(1)));
  clang::Expr *cmp = clang::BinaryOperator::Create(
      ctx, lhs, rhs, clang::BO_EQ, ctx.IntTy, clang::VK_PRValue,
      clang::OK_Ordinary, SourceLocation(), clang::FPOptionsOverride());
  fn->setBody(compound(ctx, {returns(ctx, cmp)}));
}

/// int thrower(void) { throw 1; }
/// The only payload-carrying throw: it gives the translation unit the
/// thrown-payload type the importer's throw plan needs before any rethrow is
/// considered at all.
clang::FunctionDecl *buildThrower(ASTContext &ctx) {
  clang::FunctionDecl *thrower =
      makeFunction(ctx, "thrower", ctx.IntTy, {}, {});
  thrower->setBody(compound(ctx, {throwExpr(ctx, intLiteral(ctx, 1))}));
  return thrower;
}

/// thrower, then: int f(void) { throw; return 0; }
void buildStrayRethrow(ASTContext &ctx) {
  buildThrower(ctx);
  clang::FunctionDecl *fn = makeFunction(ctx, "f", ctx.IntTy, {}, {});
  fn->setBody(compound(
      ctx, {throwExpr(ctx, nullptr), returns(ctx, intLiteral(ctx, 0))}));
}

/// int h(<volatile> int v) { return v; }
void buildScalarParam(ASTContext &ctx, bool isVolatile) {
  clang::QualType type = ctx.IntTy;
  if (isVolatile)
    type.addVolatile();
  clang::FunctionDecl *fn = makeFunction(ctx, "h", ctx.IntTy, {type}, {"v"});
  fn->setBody(compound(ctx, {returns(ctx, readVar(ctx, fn->getParamDecl(0)))}));
}

//===----------------------------------------------------------------------===//
// Shape printer
//===----------------------------------------------------------------------===//

llvm::StringRef valueKindName(clang::ExprValueKind kind) {
  switch (kind) {
  case clang::VK_LValue:
    return "lvalue";
  case clang::VK_XValue:
    return "xvalue";
  case clang::VK_PRValue:
    return "prvalue";
  }
  return "unknown";
}

/// What a DeclStmt declares: a variable's name and type, or a function's
/// (marked when it is a block-scope, local extern, declaration).
void printDeclared(const clang::Decl *decl, llvm::raw_ostream &os) {
  if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl)) {
    os << " '" << var->getName() << "' '" << var->getType().getAsString() << "'"
       << (var->isStaticLocal() ? " static" : "");
    return;
  }
  if (const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl))
    os << " function '" << fn->getName() << "' '" << fn->getType().getAsString()
       << "'" << (fn->isLocalExternDecl() ? " local-extern" : "");
}

/// Prints the facts the importer reads from a statement tree: node kinds,
/// types, value kinds, cast kinds, referenced names and literal values.
/// Locations and addresses are left out, so a built tree and a parsed tree
/// with the same meaning print the same.
void printShape(const clang::Stmt *stmt, unsigned depth,
                llvm::raw_ostream &os) {
  os.indent(depth * 2);
  if (!stmt) {
    os << "<null>\n";
    return;
  }
  os << stmt->getStmtClassName();
  if (const auto *expr = llvm::dyn_cast<clang::Expr>(stmt))
    os << " '" << expr->getType().getAsString() << "' "
       << valueKindName(expr->getValueKind());
  if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(stmt))
    os << " <" << cast->getCastKindName() << ">";
  if (const auto *declRef = llvm::dyn_cast<clang::DeclRefExpr>(stmt))
    os << " " << declRef->getDecl()->getDeclKindName() << " '"
       << declRef->getDecl()->getName() << "'";
  if (const auto *literal = llvm::dyn_cast<clang::IntegerLiteral>(stmt))
    os << " " << literal->getValue().getZExtValue();
  if (const auto *character = llvm::dyn_cast<clang::CharacterLiteral>(stmt))
    os << " " << character->getValue();
  if (const auto *string = llvm::dyn_cast<clang::StringLiteral>(stmt)) {
    os << " \"";
    llvm::printEscapedString(string->getString(), os);
    os << "\"";
  }
  if (const auto *thrown = llvm::dyn_cast<clang::CXXThrowExpr>(stmt);
      thrown && thrown->isThrownVariableInScope())
    os << " thrown-variable-in-scope";
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(stmt))
    os << " '" << binary->getOpcodeStr() << "'";
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(stmt))
    os << " '" << clang::UnaryOperator::getOpcodeStr(unary->getOpcode()) << "'";
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(stmt))
    os << " " << (member->isArrow() ? "->" : ".") << "'"
       << member->getMemberDecl()->getName() << "'";
  if (const auto *label = llvm::dyn_cast<clang::LabelStmt>(stmt))
    os << " '" << label->getName() << "'";
  if (const auto *jump = llvm::dyn_cast<clang::GotoStmt>(stmt))
    os << " '" << jump->getLabel()->getName() << "'";
  if (const auto *declStmt = llvm::dyn_cast<clang::DeclStmt>(stmt))
    for (const clang::Decl *decl : declStmt->decls())
      printDeclared(decl, os);
  os << "\n";
  for (const clang::Stmt *child : stmt->children())
    printShape(child, depth + 1, os);
}

void printFunctionShape(const clang::FunctionDecl *fn, llvm::raw_ostream &os) {
  os << "function '" << fn->getName() << "' '" << fn->getType().getAsString()
     << "'\n";
  for (const clang::ParmVarDecl *param : fn->parameters()) {
    os << "  param '" << param->getName() << "' '"
       << param->getType().getAsString() << "'";
    // An adjusted (decayed) parameter also shows the type it was written
    // with, `[static N]` and bracket qualifiers included.
    if (param->getOriginalType() != param->getType())
      os << " written '" << param->getOriginalType().getAsString() << "'";
    os << "\n";
  }
  printShape(fn->getBody(), 1, os);
}

/// Every function definition in the unit, in declaration order.
std::string shapeOf(const ASTContext &ctx) {
  std::string text;
  llvm::raw_string_ostream os(text);
  for (const clang::Decl *decl : ctx.getTranslationUnitDecl()->decls()) {
    if (const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
        fn && fn->doesThisDeclarationHaveABody())
      printFunctionShape(fn, os);
    if (const auto *var = llvm::dyn_cast<clang::VarDecl>(decl);
        var && var->hasInit()) {
      os << "global '" << var->getName() << "' '"
         << var->getType().getAsString() << "'\n";
      printShape(var->getInit(), 1, os);
    }
  }
  return text;
}

//===----------------------------------------------------------------------===//
// Driver
//===----------------------------------------------------------------------===//

void buildEnumCase(ASTContext &ctx, bool twin) {
  buildEnumCompare(ctx, /*distinct=*/!twin);
}

/// The legal twin keeps the thrower and, instead of the stray rethrow, a
/// rethrow inside a handler: the shape check compares the thrower and the
/// rethrow node itself, which is all the stray case adds.
void buildRethrowCase(ASTContext &ctx, bool twin) {
  if (!twin) {
    buildStrayRethrow(ctx);
    return;
  }
  buildThrower(ctx);
  clang::FunctionDecl *fn = makeFunction(ctx, "f", ctx.IntTy, {}, {});
  fn->setBody(compound(ctx, {throwExpr(ctx, nullptr)}));
}

void buildVolatileCase(ASTContext &ctx, bool twin) {
  buildScalarParam(ctx, /*isVolatile=*/!twin);
}

const std::array<Case, 3> fixedCases = {{
    {"cross-enum-compare", false, buildEnumCase,
     "enum A { Left };\n"
     "enum B { Right };\n"
     "int same(enum A a, enum A b) { return a == b; }\n"},
    {"stray-rethrow", true, buildRethrowCase,
     "int thrower(void) { throw 1; }\n"
     "int f(void) {\n"
     "  try {\n"
     "    return thrower();\n"
     "  } catch (int) {\n"
     "    throw;\n"
     "  }\n"
     "}\n"},
    {"volatile-scalar-param", false, buildVolatileCase,
     "int h(int v) { return v; }\n"},
}};

/// The fixed cases above, then the fall-through chain cases.
const std::vector<Case> &allCases() {
  static const std::vector<Case> cases = [] {
    std::vector<Case> table(fixedCases.begin(), fixedCases.end());
    appendChainCases(table);
    appendSwitchShapeCases(table);
    appendMutationCases(table);
    appendEndToEndCases(table);
    appendDeclarationCases(table);
    return table;
  }();
  return cases;
}

const Case *findCase(llvm::StringRef name) {
  for (const Case &entry : allCases())
    if (entry.name == name)
      return &entry;
  return nullptr;
}

std::unique_ptr<clang::ASTUnit> parse(const Case &entry,
                                      llvm::StringRef source) {
  std::vector<std::string> args = {"-x", "c", "-std=c11"};
  if (entry.cxx)
    args = {"-x", "c++", "-std=c++23", "-fcxx-exceptions", "-fexceptions"};
  // A case located on the canvas parses the canvas when it brings no source
  // of its own: blank text, so the unit is still empty.
  std::string text = source.str();
  if (entry.canvas && text.empty())
    text = chainCanvas();
  return clang::tooling::buildASTFromCodeWithArgs(
      text, args, entry.cxx ? "probe.cpp" : "probe.c");
}

/// The unit a mutation case changes: the C input file, parsed as
/// emitrust-import-c parses a C file and under its own file name, so
/// diagnostics name the input's lines.
std::unique_ptr<clang::ASTUnit> parseInput(llvm::StringRef path) {
  // A C++ input is parsed as emitrust-import-c parses one (the project
  // parser's -std=c++23 command line, with the standard library headers).
  if (llvm::sys::path::extension(path) == ".cpp") {
    std::vector<std::unique_ptr<clang::ASTUnit>> asts;
    std::vector<std::string> sources;
    std::string databaseError;
    mlir::emitrust::ProjectParseError firstClangError;
    if (int status = mlir::emitrust::buildProjectASTs(
            {path.str()}, /*extraClangArgs=*/{}, /*compdb=*/"", asts, sources,
            databaseError, firstClangError);
        status != 0 || asts.size() != 1 || !asts.front() ||
        asts.front()->getDiagnostics().hasErrorOccurred()) {
      llvm::errs() << "error: cannot parse '" << path << "'\n";
      return nullptr;
    }
    return std::move(asts.front());
  }
  llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> buffer =
      llvm::MemoryBuffer::getFile(path);
  if (!buffer) {
    llvm::errs() << "error: cannot read '" << path << "'\n";
    return nullptr;
  }
  return clang::tooling::buildASTFromCodeWithArgs(
      (*buffer)->getBuffer(), {"-std=c11", "-Wno-error=int-conversion", "-w"},
      llvm::sys::path::filename(path));
}

/// The unit a case imports: its own (empty or canvas) unit, or, for a
/// mutation case, the parsed input.
std::unique_ptr<clang::ASTUnit> baseUnit(const Case &entry,
                                         llvm::StringRef input) {
  if (!entry.mutates())
    return parse(entry, "");
  if (input.empty()) {
    llvm::errs() << "error: case '" << entry.name
                 << "' changes a C input file; name one\n";
    return nullptr;
  }
  return parseInput(input);
}

/// The rethrow twin is parsed with its rethrow inside a handler, so its `f`
/// prints a try statement; compare only the rethrow node there.
std::string rethrowTwinShape(const ASTContext &ctx) {
  std::string text;
  llvm::raw_string_ostream os(text);
  for (const clang::Decl *decl : ctx.getTranslationUnitDecl()->decls()) {
    const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
    if (!fn || !fn->hasBody())
      continue;
    if (fn->getName() == "thrower") {
      printFunctionShape(fn, os);
      continue;
    }
    os << "function '" << fn->getName() << "' '" << fn->getType().getAsString()
       << "'\n";
    std::vector<const clang::Stmt *> work = {fn->getBody()};
    while (!work.empty()) {
      const clang::Stmt *stmt = work.back();
      work.pop_back();
      if (!stmt)
        continue;
      if (const auto *rethrow = llvm::dyn_cast<clang::CXXThrowExpr>(stmt);
          rethrow && !rethrow->getSubExpr()) {
        os << "  CompoundStmt\n";
        printShape(rethrow, 2, os);
        break;
      }
      for (const clang::Stmt *child : stmt->children())
        work.push_back(child);
    }
  }
  return text;
}

/// A mutation case prints the changed unit and the unit as parsed; the
/// test pins the one construct that differs.
void applyChange(const Case &entry, ASTContext &ctx) {
  if (entry.declare)
    entry.declare(ctx);
  else
    entry.change(ctx);
}

int checkMutationShape(const Case &entry, llvm::StringRef input) {
  std::unique_ptr<clang::ASTUnit> changed = baseUnit(entry, input);
  std::unique_ptr<clang::ASTUnit> parsed = baseUnit(entry, input);
  if (!changed || !parsed)
    return 2;
  applyChange(entry, changed->getASTContext());
  llvm::outs() << "case:\n"
               << shapeOf(changed->getASTContext()) << "parsed:\n"
               << shapeOf(parsed->getASTContext());
  return 0;
}

int checkShape(const Case &entry, llvm::StringRef input) {
  if (entry.mutates())
    return checkMutationShape(entry, input);
  std::unique_ptr<clang::ASTUnit> built = parse(entry, "");
  std::unique_ptr<clang::ASTUnit> parsed = parse(entry, entry.twinSource);
  std::unique_ptr<clang::ASTUnit> subject = parse(entry, "");
  if (!built || !parsed || !subject ||
      parsed->getDiagnostics().hasErrorOccurred()) {
    llvm::errs() << "error: could not parse the legal twin\n";
    return 2;
  }
  entry.build(built->getASTContext(), /*twin=*/true);
  std::string fromBuilder = shapeOf(built->getASTContext());
  std::string fromClang = entry.name == "stray-rethrow"
                              ? rethrowTwinShape(parsed->getASTContext())
                              : shapeOf(parsed->getASTContext());
  // The case itself, for the test to pin what was imported.
  entry.build(subject->getASTContext(), /*twin=*/false);
  llvm::outs() << "case:\n" << shapeOf(subject->getASTContext());
  llvm::outs() << "builder:\n" << fromBuilder << "clang:\n" << fromClang;
  if (fromBuilder != fromClang) {
    llvm::outs() << "shape: differs\n";
    return 1;
  }
  llvm::outs() << "shape: match\n";
  return 0;
}

llvm::StringRef severityName(mlir::DiagnosticSeverity severity) {
  switch (severity) {
  case mlir::DiagnosticSeverity::Note:
    return "note";
  case mlir::DiagnosticSeverity::Warning:
    return "warning";
  case mlir::DiagnosticSeverity::Remark:
    return "remark";
  case mlir::DiagnosticSeverity::Error:
    break;
  }
  return "error";
}

/// Prints one diagnostic line as `file:line:col: severity: message`, the form
/// the emitrust-import-c tests assert on.
void printLocated(mlir::Location loc, llvm::StringRef severity,
                  llvm::StringRef message) {
  if (auto fileLoc = llvm::dyn_cast<mlir::FileLineColLoc>(loc))
    llvm::errs() << fileLoc.getFilename().getValue() << ":" << fileLoc.getLine()
                 << ":" << fileLoc.getColumn() << ": ";
  llvm::errs() << severity << ": " << message << "\n";
}

struct Options {
  bool shape = false;
  bool recover = false;
  /// Import a mutation case's input unchanged.
  bool twin = false;
  llvm::StringRef input;
};

int importCase(const Case &entry, const Options &options) {
  std::unique_ptr<clang::ASTUnit> unit = baseUnit(entry, options.input);
  if (!unit) {
    llvm::errs() << "error: could not create the translation unit\n";
    return 2;
  }
  ASTContext &ctx = unit->getASTContext();
  if (!entry.mutates())
    entry.build(ctx, /*twin=*/false);
  else if (!options.twin)
    applyChange(entry, ctx);

  mlir::MLIRContext context;
  context.getDiagEngine().registerHandler([](mlir::Diagnostic &diag) {
    printLocated(diag.getLocation(), severityName(diag.getSeverity()),
                 diag.str());
    for (const mlir::Diagnostic &note : diag.getNotes())
      printLocated(note.getLocation(), "note", note.str());
  });
  context.loadDialect<mlir::emitrust::EmitRustDialect, mlir::func::FuncDialect,
                      mlir::arith::ArithDialect, mlir::memref::MemRefDialect,
                      mlir::cf::ControlFlowDialect>();
  mlir::OwningOpRef<mlir::ModuleOp> module(
      mlir::ModuleOp::create(mlir::UnknownLoc::get(&context)));
  CImporter importer(*module);
  emitrust::RejectionLedger ledger;
  if (options.recover)
    importer.enableRecovery(ledger);
  if (mlir::failed(importer.importTranslationUnit(
          ctx, /*tuTag=*/"", /*deferExtern=*/false,
          /*soleTranslationUnit=*/true)))
    return 1;
  if (mlir::failed(mlir::verify(*module)))
    return 1;
  // The recovered items and their blocker tally, as emitrust-cc --recover
  // reports them.
  ledger.printSummary(llvm::errs());
  module->print(llvm::outs());
  return 0;
}

int usage() {
  llvm::errs()
      << "usage: emitrust-ast-probe [--shape | --recover | --twin] <case> "
         "[input.c]\n"
         "       emitrust-ast-probe [--twin] --emit=rust|c|check|item-graph "
         "<case> input.c\n"
         "       emitrust-ast-probe [--twin] --emit=crate -o <dir> "
         "--crate-name <name> <case> input.c\n"
         "       (--emit=rust and --emit=crate also take --crate-type=lib, "
         "--c-abi-exports and --namespace-modules)\ncases:";
  for (const Case &entry : allCases())
    llvm::errs() << " " << entry.name;
  llvm::errs() << "\n";
  return 2;
}

/// The `--emit=` spellings, in the order of EndToEndRequest::Kind's
/// enumerators.
constexpr std::array<llvm::StringLiteral, 5> kEmitKinds = {
    "rust", "crate", "c", "check", "item-graph"};

/// The `--emit=` value, or false for an unknown one.
bool parseEmitKind(llvm::StringRef value, EndToEndRequest::Kind &kind) {
  for (size_t index = 0; index < kEmitKinds.size(); ++index)
    if (value == kEmitKinds[index]) {
      kind = static_cast<EndToEndRequest::Kind>(index);
      return true;
    }
  return false;
}

/// `--shape`, `--recover` or `--twin`, recorded in `options`; false for any
/// other flag.
bool parseModeFlag(llvm::StringRef flag, Options &options) {
  if (flag == "--shape")
    options.shape = true;
  else if (flag == "--recover")
    options.recover = true;
  else if (flag == "--twin")
    options.twin = true;
  else
    return false;
  return true;
}

/// One of emitrust-cc's mode flags the end-to-end path honours
/// (`--crate-type=lib`, `--c-abi-exports`, `--namespace-modules`), recorded in
/// `request`; false for any other flag.
bool parseDriverModeFlag(llvm::StringRef flag, EndToEndRequest &request) {
  if (flag == "--crate-type=lib")
    request.library = true;
  else if (flag == "--c-abi-exports")
    request.cAbiExports = true;
  else if (flag == "--namespace-modules")
    request.namespaceModules = true;
  else
    return false;
  return true;
}

/// Whether any of the mode flags above was given.
bool usesDriverMode(const EndToEndRequest &request) {
  return request.library || request.cAbiExports || request.namespaceModules;
}

/// The flags in front of the case name; false on an unknown or misplaced
/// one. `args` keeps only the positional arguments.
bool parseFlags(std::vector<llvm::StringRef> &args, Options &options,
                bool &endToEnd, EndToEndRequest &request) {
  while (!args.empty() && args.front().starts_with("-")) {
    llvm::StringRef flag = args.front();
    args.erase(args.begin());
    if (parseModeFlag(flag, options))
      continue;
    if (flag.consume_front("--emit=")) {
      endToEnd = true;
      if (!parseEmitKind(flag, request.kind))
        return false;
    } else if (parseDriverModeFlag(flag, request)) {
      continue;
    } else if ((flag == "-o" || flag == "--crate-name") && !args.empty()) {
      (flag == "-o" ? request.output : request.crateName) = args.front();
      args.erase(args.begin());
    } else {
      return false;
    }
  }
  if (int modes = int(options.shape) + int(options.recover) + int(endToEnd);
      modes > 1 || (options.twin && (options.shape || options.recover)))
    return false;
  if (!endToEnd && usesDriverMode(request))
    return false;
  request.twin = options.twin;
  return request.kind != EndToEndRequest::Kind::Crate ||
         (!request.output.empty() && !request.crateName.empty());
}

} // namespace

std::string emitrust_probe::unitShape(const clang::ASTContext &ctx) {
  return shapeOf(ctx);
}

std::vector<std::pair<std::string, std::string>>
emitrust_probe::functionShapes(const clang::ASTContext &ctx) {
  std::vector<std::pair<std::string, std::string>> shapes;
  for (const clang::Decl *decl : ctx.getTranslationUnitDecl()->decls())
    if (const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
        fn && fn->doesThisDeclarationHaveABody()) {
      std::string text;
      llvm::raw_string_ostream os(text);
      printFunctionShape(fn, os);
      shapes.emplace_back(fn->getNameAsString(), text);
    }
  return shapes;
}

int main(int argc, char **argv) {
  std::vector<llvm::StringRef> args(argv + 1, argv + argc);
  Options options;
  bool endToEnd = false;
  EndToEndRequest request;
  if (!parseFlags(args, options, endToEnd, request))
    return usage();
  if (args.empty() || args.size() > 2)
    return usage();
  const Case *entry = findCase(args.front());
  if (!entry)
    return usage();
  if (args.size() == 2)
    options.input = args[1];
  request.input = options.input;
  if (endToEnd)
    return runEndToEnd(*entry, request);
  return options.shape ? checkShape(*entry, options.input)
                       : importCase(*entry, options);
}
