//===- emitrust-ast-probe.cpp - importer checks driven by built ASTs ------===//
//
// Some importer behaviours hang on C/C++ constructs that static analysis
// reports in every legal spelling: a comparison between two distinct enum
// types, a bare `throw;` with no active handler, and a top-level `volatile`
// on a by-value scalar parameter. This tool tests those behaviours without
// any source text for the construct: it builds the clang AST from nodes,
// the way Sema would have built it, and runs the importer on it.
//
//   emitrust-ast-probe <case>          import the case and print the module
//   emitrust-ast-probe --shape <case>  check the builder against clang
//
// The `--shape` mode guards against the builder drifting from what clang
// really produces. Each case has a LEGAL twin that differs from it in one
// fact only (the second operand's enum, whether the rethrow sits in a
// handler, whether the parameter carries the qualifier). The twin is built
// by the same builder AND parsed by clang from its source text, and the two
// trees must print identically, cast kinds and types included.
//
//===----------------------------------------------------------------------===//

#include "../../lib/ImportC/CImporterInternal.h"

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
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/raw_ostream.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

namespace {

using clang::ASTContext;
using clang::SourceLocation;

//===----------------------------------------------------------------------===//
// Node helpers
//===----------------------------------------------------------------------===//

clang::FunctionDecl *makeFunction(ASTContext &ctx, llvm::StringRef name,
                                  clang::QualType ret,
                                  llvm::ArrayRef<clang::QualType> paramTypes,
                                  llvm::ArrayRef<llvm::StringRef> paramNames) {
  clang::TranslationUnitDecl *tu = ctx.getTranslationUnitDecl();
  clang::FunctionProtoType::ExtProtoInfo info;
  // The function type drops top-level parameter qualifiers (C11 6.7.6.3p15),
  // exactly as Sema's own function-type construction does.
  std::vector<clang::QualType> signature;
  for (clang::QualType type : paramTypes)
    signature.push_back(type.getUnqualifiedType());
  clang::QualType fnType = ctx.getFunctionType(ret, signature, info);
  clang::FunctionDecl *fn = clang::FunctionDecl::Create(
      ctx, tu, SourceLocation(), SourceLocation(), &ctx.Idents.get(name),
      fnType, ctx.getTrivialTypeSourceInfo(fnType), clang::SC_None);
  std::vector<clang::ParmVarDecl *> params;
  for (auto [type, paramName] : llvm::zip(paramTypes, paramNames))
    params.push_back(clang::ParmVarDecl::Create(
        ctx, fn, SourceLocation(), SourceLocation(), &ctx.Idents.get(paramName),
        type, ctx.getTrivialTypeSourceInfo(type), clang::SC_None, nullptr));
  fn->setParams(params);
  tu->addDecl(fn);
  return fn;
}

clang::CompoundStmt *compound(const ASTContext &ctx,
                              llvm::ArrayRef<clang::Stmt *> stmts) {
  return clang::CompoundStmt::Create(ctx, stmts, clang::FPOptionsOverride(),
                                     SourceLocation(), SourceLocation());
}

clang::Stmt *returns(const ASTContext &ctx, clang::Expr *value) {
  return clang::ReturnStmt::Create(ctx, SourceLocation(), value, nullptr);
}

clang::Expr *intLiteral(const ASTContext &ctx, int value) {
  return clang::IntegerLiteral::Create(
      ctx, llvm::APInt(ctx.getIntWidth(ctx.IntTy), value), ctx.IntTy,
      SourceLocation());
}

clang::Expr *implicitCast(const ASTContext &ctx, clang::QualType type,
                          clang::CastKind kind, clang::Expr *operand) {
  return clang::ImplicitCastExpr::Create(ctx, type, kind, operand, nullptr,
                                         clang::VK_PRValue,
                                         clang::FPOptionsOverride());
}

clang::Expr *ref(const ASTContext &ctx, clang::ValueDecl *decl,
                 clang::ExprValueKind kind) {
  return clang::DeclRefExpr::Create(ctx, clang::NestedNameSpecifierLoc(),
                                    SourceLocation(), decl, false,
                                    SourceLocation(), decl->getType(), kind);
}

/// The rvalue read of a parameter, as Sema builds it: an lvalue DeclRefExpr
/// under an LValueToRValue cast to the unqualified type.
clang::Expr *readParam(const ASTContext &ctx, clang::ParmVarDecl *param) {
  return implicitCast(ctx, param->getType().getUnqualifiedType(),
                      clang::CK_LValueToRValue,
                      ref(ctx, param, clang::VK_LValue));
}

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
                   readParam(ctx, fn->getParamDecl(0)));
  clang::Expr *rhs =
      implicitCast(ctx, ctx.UnsignedIntTy, clang::CK_IntegralCast,
                   readParam(ctx, fn->getParamDecl(1)));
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
  fn->setBody(
      compound(ctx, {returns(ctx, readParam(ctx, fn->getParamDecl(0)))}));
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
  if (const auto *thrown = llvm::dyn_cast<clang::CXXThrowExpr>(stmt);
      thrown && thrown->isThrownVariableInScope())
    os << " thrown-variable-in-scope";
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(stmt))
    os << " '" << binary->getOpcodeStr() << "'";
  os << "\n";
  for (const clang::Stmt *child : stmt->children())
    printShape(child, depth + 1, os);
}

void printFunctionShape(const clang::FunctionDecl *fn, llvm::raw_ostream &os) {
  os << "function '" << fn->getName() << "' '" << fn->getType().getAsString()
     << "'\n";
  for (const clang::ParmVarDecl *param : fn->parameters())
    os << "  param '" << param->getName() << "' '"
       << param->getType().getAsString() << "'\n";
  printShape(fn->getBody(), 1, os);
}

/// Every function definition in the unit, in declaration order.
std::string shapeOf(const ASTContext &ctx) {
  std::string text;
  llvm::raw_string_ostream os(text);
  for (const clang::Decl *decl : ctx.getTranslationUnitDecl()->decls())
    if (const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
        fn && fn->hasBody())
      printFunctionShape(fn, os);
  return text;
}

//===----------------------------------------------------------------------===//
// Driver
//===----------------------------------------------------------------------===//

struct Case {
  llvm::StringRef name;
  bool cxx;
  /// Builds the case itself (`twin == false`) or its legal twin.
  void (*build)(ASTContext &, bool twin);
  /// Source text of the legal twin, parsed by clang for `--shape`.
  llvm::StringRef twinSource;
};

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

const std::array<Case, 3> cases = {{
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

const Case *findCase(llvm::StringRef name) {
  for (const Case &entry : cases)
    if (entry.name == name)
      return &entry;
  return nullptr;
}

std::unique_ptr<clang::ASTUnit> parse(const Case &entry,
                                      llvm::StringRef source) {
  std::vector<std::string> args = {"-x", "c", "-std=c11"};
  if (entry.cxx)
    args = {"-x", "c++", "-std=c++23", "-fcxx-exceptions", "-fexceptions"};
  return clang::tooling::buildASTFromCodeWithArgs(
      source, args, entry.cxx ? "probe.cpp" : "probe.c");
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

int checkShape(const Case &entry) {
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

int importCase(const Case &entry) {
  std::unique_ptr<clang::ASTUnit> unit = parse(entry, "");
  if (!unit) {
    llvm::errs() << "error: could not create an empty translation unit\n";
    return 2;
  }
  ASTContext &ctx = unit->getASTContext();
  entry.build(ctx, /*twin=*/false);

  mlir::MLIRContext context;
  context.loadDialect<mlir::emitrust::EmitRustDialect, mlir::func::FuncDialect,
                      mlir::arith::ArithDialect, mlir::memref::MemRefDialect,
                      mlir::cf::ControlFlowDialect>();
  mlir::OwningOpRef<mlir::ModuleOp> module(
      mlir::ModuleOp::create(mlir::UnknownLoc::get(&context)));
  CImporter importer(*module);
  if (mlir::failed(importer.importTranslationUnit(
          ctx, /*tuTag=*/"", /*deferExtern=*/false,
          /*soleTranslationUnit=*/true)))
    return 1;
  if (mlir::failed(mlir::verify(*module)))
    return 1;
  module->print(llvm::outs());
  return 0;
}

int usage() {
  llvm::errs() << "usage: emitrust-ast-probe [--shape] <case>\ncases:";
  for (const Case &entry : cases)
    llvm::errs() << " " << entry.name;
  llvm::errs() << "\n";
  return 2;
}

} // namespace

int main(int argc, char **argv) {
  std::vector<llvm::StringRef> args(argv + 1, argv + argc);
  bool shape = !args.empty() && args.front() == "--shape";
  if (shape)
    args.erase(args.begin());
  if (args.size() != 1)
    return usage();
  const Case *entry = findCase(args.front());
  if (!entry)
    return usage();
  return shape ? checkShape(*entry) : importCase(*entry);
}
