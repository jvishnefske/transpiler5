//===- emitrust-ast-probe.cpp - drive importer checks from built ASTs ----===//
//
// Spike: builds a clang AST from nodes (no C/C++ source text) and runs the
// importer on it, so a refusal check can be tested without an input file.
//
//===----------------------------------------------------------------------===//

#include "../../lib/ImportC/CImporterInternal.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/Stmt.h"
#include "clang/Frontend/ASTUnit.h"
#include "clang/Tooling/Tooling.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/MemRef/IR/MemRef.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "llvm/Support/raw_ostream.h"

#include <memory>
#include <string>
#include <vector>

namespace {

using clang::ASTContext;
using clang::SourceLocation;

clang::FunctionDecl *makeFunction(ASTContext &ctx, llvm::StringRef name,
                                  clang::QualType ret,
                                  llvm::ArrayRef<clang::QualType> paramTypes,
                                  llvm::ArrayRef<llvm::StringRef> paramNames) {
  clang::TranslationUnitDecl *tu = ctx.getTranslationUnitDecl();
  clang::FunctionProtoType::ExtProtoInfo info;
  clang::QualType fnType = ctx.getFunctionType(ret, paramTypes, info);
  clang::FunctionDecl *fn = clang::FunctionDecl::Create(
      ctx, tu, SourceLocation(), SourceLocation(), &ctx.Idents.get(name),
      fnType, ctx.getTrivialTypeSourceInfo(fnType), clang::SC_None);
  std::vector<clang::ParmVarDecl *> params;
  for (auto [type, pname] : llvm::zip(paramTypes, paramNames))
    params.push_back(clang::ParmVarDecl::Create(
        ctx, fn, SourceLocation(), SourceLocation(), &ctx.Idents.get(pname),
        type, ctx.getTrivialTypeSourceInfo(type), clang::SC_None, nullptr));
  fn->setParams(params);
  tu->addDecl(fn);
  return fn;
}

clang::Stmt *compound(ASTContext &ctx, llvm::ArrayRef<clang::Stmt *> stmts) {
  return clang::CompoundStmt::Create(ctx, stmts, clang::FPOptionsOverride(),
                                     SourceLocation(), SourceLocation());
}

clang::Expr *intLiteral(ASTContext &ctx, int value) {
  return clang::IntegerLiteral::Create(
      ctx, llvm::APInt(ctx.getIntWidth(ctx.IntTy), value), ctx.IntTy,
      SourceLocation());
}

clang::Expr *cast(ASTContext &ctx, clang::QualType type, clang::CastKind kind,
                  clang::Expr *operand) {
  return clang::ImplicitCastExpr::Create(ctx, type, kind, operand, nullptr,
                                         clang::VK_PRValue,
                                         clang::FPOptionsOverride());
}

clang::DeclRefExpr *ref(ASTContext &ctx, clang::ValueDecl *decl,
                        clang::ExprValueKind kind) {
  return clang::DeclRefExpr::Create(ctx, clang::NestedNameSpecifierLoc(),
                                    SourceLocation(), decl, false,
                                    SourceLocation(), decl->getType(), kind);
}

clang::EnumDecl *makeEnum(ASTContext &ctx, llvm::StringRef name,
                          llvm::StringRef enumerator, int value) {
  clang::TranslationUnitDecl *tu = ctx.getTranslationUnitDecl();
  clang::EnumDecl *decl = clang::EnumDecl::Create(
      ctx, tu, SourceLocation(), SourceLocation(), &ctx.Idents.get(name),
      nullptr, false, false, false);
  decl->startDefinition();
  clang::EnumConstantDecl *constant = clang::EnumConstantDecl::Create(
      ctx, decl, SourceLocation(), &ctx.Idents.get(enumerator), ctx.IntTy,
      intLiteral(ctx, value), llvm::APSInt(llvm::APInt(32, value), false));
  decl->addDecl(constant);
  decl->completeDefinition(ctx.UnsignedIntTy, ctx.UnsignedIntTy, 0, 0);
  tu->addDecl(decl);
  return decl;
}

/// int thrower(int x) { throw x; }  (gives the TU its payload type)
/// int f(void) { throw; return 0; } -- a rethrow with no active handler.
void buildStrayRethrow(ASTContext &ctx) {
  clang::FunctionDecl *thrower =
      makeFunction(ctx, "thrower", ctx.IntTy, {ctx.IntTy}, {"x"});
  clang::Expr *payload =
      cast(ctx, ctx.IntTy, clang::CK_LValueToRValue,
           ref(ctx, thrower->getParamDecl(0), clang::VK_LValue));
  thrower->setBody(compound(
      ctx, {new (ctx) clang::CXXThrowExpr(payload, ctx.VoidTy,
                                          SourceLocation(), false)}));
  clang::FunctionDecl *fn = makeFunction(ctx, "f", ctx.IntTy, {}, {});
  auto *rethrow = new (ctx)
      clang::CXXThrowExpr(nullptr, ctx.VoidTy, SourceLocation(), false);
  clang::Stmt *ret =
      clang::ReturnStmt::Create(ctx, SourceLocation(), intLiteral(ctx, 0),
                                nullptr);
  fn->setBody(compound(ctx, {rethrow, ret}));
}

/// enum A { X }; enum B { Y }; int g(enum A a) { return a == Y; }
void buildCrossEnumCompare(ASTContext &ctx) {
  clang::EnumDecl *a = makeEnum(ctx, "A", "X", 0);
  clang::EnumDecl *b = makeEnum(ctx, "B", "Y", 0);
  clang::QualType aType = ctx.getEnumType(a);
  clang::FunctionDecl *fn =
      makeFunction(ctx, "g", ctx.IntTy, {aType}, {"a"});
  clang::Expr *lhs = cast(
      ctx, ctx.UnsignedIntTy, clang::CK_IntegralCast,
      cast(ctx, aType, clang::CK_LValueToRValue,
           ref(ctx, fn->getParamDecl(0), clang::VK_LValue)));
  auto *y = llvm::cast<clang::EnumConstantDecl>(*b->enumerator_begin());
  clang::Expr *rhs = cast(ctx, ctx.UnsignedIntTy, clang::CK_IntegralCast,
                          ref(ctx, y, clang::VK_PRValue));
  clang::Expr *cmp = clang::BinaryOperator::Create(
      ctx, lhs, rhs, clang::BO_EQ, ctx.IntTy, clang::VK_PRValue,
      clang::OK_Ordinary, SourceLocation(), clang::FPOptionsOverride());
  fn->setBody(compound(
      ctx, {clang::ReturnStmt::Create(ctx, SourceLocation(), cmp, nullptr)}));
}

/// int h(volatile int v) { return v; }
void buildVolatileScalarParam(ASTContext &ctx) {
  clang::QualType vint = clang::QualType(ctx.IntTy).withVolatile();
  clang::FunctionDecl *fn = makeFunction(ctx, "h", ctx.IntTy, {vint}, {"v"});
  clang::Expr *read = cast(ctx, ctx.IntTy, clang::CK_LValueToRValue,
                           ref(ctx, fn->getParamDecl(0), clang::VK_LValue));
  fn->setBody(compound(
      ctx, {clang::ReturnStmt::Create(ctx, SourceLocation(), read, nullptr)}));
}

} // namespace

int main(int argc, char **argv) {
  if (argc != 2) {
    llvm::errs() << "usage: emitrust-ast-probe <case>\n";
    return 2;
  }
  std::string which = argv[1];
  std::vector<std::string> args = {"-x", "c", "-std=c11"};
  if (which == "stray-rethrow")
    args = {"-x", "c++", "-std=c++17"};
  std::unique_ptr<clang::ASTUnit> unit =
      clang::tooling::buildASTFromCodeWithArgs("", args, "probe.c");
  ASTContext &ctx = unit->getASTContext();
  if (which == "stray-rethrow")
    buildStrayRethrow(ctx);
  else if (which == "cross-enum-compare")
    buildCrossEnumCompare(ctx);
  else if (which == "volatile-scalar-param")
    buildVolatileScalarParam(ctx);
  else {
    llvm::errs() << "unknown case '" << which << "'\n";
    return 2;
  }

  mlir::MLIRContext context;
  context.loadDialect<mlir::emitrust::EmitRustDialect, mlir::func::FuncDialect,
                      mlir::arith::ArithDialect, mlir::memref::MemRefDialect,
                      mlir::cf::ControlFlowDialect>();
  mlir::OwningOpRef<mlir::ModuleOp> module(
      mlir::ModuleOp::create(mlir::UnknownLoc::get(&context)));
  CImporter importer(*module);
  if (mlir::failed(importer.importTranslationUnit(ctx, "", false, true)))
    return 1;
  module->print(llvm::outs());
  return 0;
}
