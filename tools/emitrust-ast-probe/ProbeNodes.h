//===- ProbeNodes.h - clang AST node helpers for emitrust-ast-probe -------===//
//
// The probe builds clang ASTs from nodes, the way Sema would have built them
// from source. These helpers are the node constructors every case shares.
// Each one takes an optional source location: the original cases need none,
// while the chain cases (ChainCases.cpp) locate every statement on a blank
// canvas so the importer's diagnostics carry a line and column.
//
//===----------------------------------------------------------------------===//

#ifndef EMITRUST_TOOLS_AST_PROBE_PROBENODES_H
#define EMITRUST_TOOLS_AST_PROBE_PROBENODES_H

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/Stmt.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/Twine.h"
#include "llvm/Support/ErrorHandling.h"

#include <string>
#include <utility>
#include <vector>

namespace emitrust_probe {

/// One probe case: a construct built from clang AST nodes and imported.
struct Case {
  llvm::StringRef name;
  bool cxx;
  /// Builds the case itself (`twin == false`) or its legal twin.
  void (*build)(clang::ASTContext &, bool twin);
  /// Source text of the legal twin, parsed by clang for `--shape`.
  llvm::StringRef twinSource;
  /// The case locates its nodes on a blank canvas (`chainCanvas`), so its
  /// translation unit is parsed from that canvas rather than from nothing.
  bool canvas = false;
  /// Set for a case that changes one construct of a C input file given on
  /// the command line (MutationCases.cpp) instead of building a unit of its
  /// own; `build` is then unused. The change finds its nodes through the
  /// context and allocates new ones in it, so a const context suffices.
  void (*change)(const clang::ASTContext &) = nullptr;
  /// Likewise, for a change that declares something new: declarations are
  /// created through a mutable context.
  void (*declare)(clang::ASTContext &) = nullptr;

  bool mutates() const { return change || declare; }
};

/// The chain cases (ChainCases.cpp), appended to the probe's case table.
void appendChainCases(std::vector<Case> &cases);

/// The switch-shape cases (SwitchShapeCases.cpp), likewise.
void appendSwitchShapeCases(std::vector<Case> &cases);

/// The mutation cases (MutationCases.cpp), likewise.
void appendMutationCases(std::vector<Case> &cases);

/// The EndToEnd program mutations (EndToEndCases.cpp), likewise.
void appendEndToEndCases(std::vector<Case> &cases);

/// The declaration-spelling cases (DeclarationCases.cpp): namespace-scope
/// globals and variadic definitions, likewise.
void appendDeclarationCases(std::vector<Case> &cases);

/// The shape printer's text for every function definition and initialized
/// global of the unit (what `--shape` compares).
std::string unitShape(const clang::ASTContext &ctx);

/// The shape of each function definition of the unit, by name, in order.
std::vector<std::pair<std::string, std::string>>
functionShapes(const clang::ASTContext &ctx);

/// A source text of blank lines for the chain cases' node locations: wide
/// and long enough that every line and column a builder hands out exists.
std::string chainCanvas();

inline clang::FunctionDecl *
makeFunction(clang::ASTContext &ctx, llvm::StringRef name, clang::QualType ret,
             llvm::ArrayRef<clang::QualType> paramTypes,
             llvm::ArrayRef<llvm::StringRef> paramNames,
             clang::SourceLocation loc = {}) {
  clang::TranslationUnitDecl *tu = ctx.getTranslationUnitDecl();
  clang::FunctionProtoType::ExtProtoInfo info;
  // The function type drops top-level parameter qualifiers (C11 6.7.6.3p15),
  // exactly as Sema's own function-type construction does.
  std::vector<clang::QualType> signature;
  for (clang::QualType type : paramTypes)
    signature.push_back(type.getUnqualifiedType());
  clang::QualType fnType = ctx.getFunctionType(ret, signature, info);
  clang::FunctionDecl *fn = clang::FunctionDecl::Create(
      ctx, tu, loc, loc, &ctx.Idents.get(name), fnType,
      ctx.getTrivialTypeSourceInfo(fnType), clang::SC_None);
  std::vector<clang::ParmVarDecl *> params;
  for (auto [type, paramName] : llvm::zip(paramTypes, paramNames))
    params.push_back(clang::ParmVarDecl::Create(
        ctx, fn, loc, loc, &ctx.Idents.get(paramName), type,
        ctx.getTrivialTypeSourceInfo(type), clang::SC_None, nullptr));
  fn->setParams(params);
  tu->addDecl(fn);
  return fn;
}

inline clang::CompoundStmt *compound(const clang::ASTContext &ctx,
                                     llvm::ArrayRef<clang::Stmt *> stmts,
                                     clang::SourceLocation loc = {}) {
  return clang::CompoundStmt::Create(ctx, stmts, clang::FPOptionsOverride(),
                                     loc, loc);
}

inline clang::Stmt *returns(const clang::ASTContext &ctx, clang::Expr *value,
                            clang::SourceLocation loc = {}) {
  return clang::ReturnStmt::Create(ctx, loc, value, nullptr);
}

inline clang::Expr *intLiteral(const clang::ASTContext &ctx, int value,
                               clang::SourceLocation loc = {}) {
  return clang::IntegerLiteral::Create(
      ctx, llvm::APInt(ctx.getIntWidth(ctx.IntTy), value, /*isSigned=*/true),
      ctx.IntTy, loc);
}

inline clang::Expr *implicitCast(const clang::ASTContext &ctx,
                                 clang::QualType type, clang::CastKind kind,
                                 clang::Expr *operand) {
  return clang::ImplicitCastExpr::Create(ctx, type, kind, operand, nullptr,
                                         clang::VK_PRValue,
                                         clang::FPOptionsOverride());
}

inline clang::Expr *ref(const clang::ASTContext &ctx, clang::ValueDecl *decl,
                        clang::ExprValueKind kind,
                        clang::SourceLocation loc = {}) {
  return clang::DeclRefExpr::Create(ctx, clang::NestedNameSpecifierLoc(),
                                    /*TemplateKWLoc=*/{}, decl, false, loc,
                                    decl->getType(), kind);
}

/// The rvalue read of a variable or parameter, as Sema builds it: an lvalue
/// DeclRefExpr under an LValueToRValue cast to the unqualified type.
inline clang::Expr *readVar(const clang::ASTContext &ctx, clang::ValueDecl *var,
                            clang::SourceLocation loc = {}) {
  return implicitCast(ctx, var->getType().getUnqualifiedType(),
                      clang::CK_LValueToRValue,
                      ref(ctx, var, clang::VK_LValue, loc));
}

//===----------------------------------------------------------------------===//
// Finding nodes in a parsed unit (the mutation cases)
//===----------------------------------------------------------------------===//

/// The definition of the function `name` in the unit; fatal if missing.
inline clang::FunctionDecl *findFunction(const clang::ASTContext &ctx,
                                         llvm::StringRef name) {
  for (clang::Decl *decl : ctx.getTranslationUnitDecl()->decls())
    if (auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
        fn && fn->doesThisDeclarationHaveABody() && fn->getName() == name)
      return fn;
  llvm::report_fatal_error(llvm::Twine("no definition of '") + name +
                           "' in the input");
}

/// Every statement of `stmt`'s tree, in pre-order.
inline void collect(clang::Stmt *stmt, std::vector<clang::Stmt *> &out) {
  if (!stmt)
    return;
  out.push_back(stmt);
  for (clang::Stmt *child : stmt->children())
    collect(child, out);
}

inline std::vector<clang::Stmt *> statementsOf(const clang::FunctionDecl *fn) {
  std::vector<clang::Stmt *> out;
  collect(fn->getBody(), out);
  return out;
}

/// The variable named `name` that `stmt` declares, if it is a declaration.
inline clang::VarDecl *declaredIn(clang::Stmt *stmt, llvm::StringRef name) {
  const auto *declStmt = llvm::dyn_cast<clang::DeclStmt>(stmt);
  if (!declStmt)
    return nullptr;
  for (clang::Decl *decl : declStmt->decls())
    if (auto *var = llvm::dyn_cast<clang::VarDecl>(decl);
        var && var->getName() == name)
      return var;
  return nullptr;
}

/// The parameter or local of `fn` named `name`.
inline clang::VarDecl *findVar(const clang::FunctionDecl *fn,
                               llvm::StringRef name) {
  for (clang::ParmVarDecl *param : fn->parameters())
    if (param->getName() == name)
      return param;
  for (clang::Stmt *stmt : statementsOf(fn))
    if (clang::VarDecl *var = declaredIn(stmt, name))
      return var;
  llvm::report_fatal_error(llvm::Twine("no variable '") + name + "' in '" +
                           fn->getName() + "'");
}

} // namespace emitrust_probe

#endif // EMITRUST_TOOLS_AST_PROBE_PROBENODES_H
