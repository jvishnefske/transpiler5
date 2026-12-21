//===- MutationCases.cpp - one construct changed in a parsed test input ---===//
//
// Some importer tests hang on a construct that static analysis reports in
// every legal spelling while the rest of the input is ordinary C: a
// `restrict` or `[static N]` parameter, a volatile local, a nested
// conditional, a function designator decaying to a pointer. These cases
// parse the test's own Sonar-clean input file (given on the command line)
// and change exactly that construct in the clang AST, the way Sema would
// have built it from the original spelling; the importer then runs on the
// changed tree. Positions stay those of the parsed file, so diagnostics
// name the input file's own lines.
//
// `--shape` prints the changed function and the same function as parsed, so
// a test pins the one difference; `--twin` imports the input unchanged, so a
// test can show that a construct the importer accepts and ignores leaves the
// module byte-identical.
//
//===----------------------------------------------------------------------===//

#include "ProbeNodes.h"

#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/Stmt.h"
#include "llvm/Support/raw_ostream.h"

#include <vector>

namespace emitrust_probe {
namespace {

using clang::ASTContext;

clang::FunctionDecl *findFunction(const ASTContext &ctx, llvm::StringRef name) {
  for (clang::Decl *decl : ctx.getTranslationUnitDecl()->decls())
    if (auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
        fn && fn->hasBody() && fn->getName() == name)
      return fn;
  llvm::report_fatal_error(llvm::Twine("no definition of '") + name +
                           "' in the input");
}

/// Every statement of `stmt`'s tree, in pre-order.
void collect(clang::Stmt *stmt, std::vector<clang::Stmt *> &out) {
  if (!stmt)
    return;
  out.push_back(stmt);
  for (clang::Stmt *child : stmt->children())
    collect(child, out);
}

std::vector<clang::Stmt *> statementsOf(clang::FunctionDecl *fn) {
  std::vector<clang::Stmt *> out;
  collect(fn->getBody(), out);
  return out;
}

/// The parameter or local of `fn` named `name`.
clang::VarDecl *findVar(clang::FunctionDecl *fn, llvm::StringRef name) {
  for (clang::ParmVarDecl *param : fn->parameters())
    if (param->getName() == name)
      return param;
  for (clang::Stmt *stmt : statementsOf(fn))
    if (auto *declStmt = llvm::dyn_cast<clang::DeclStmt>(stmt))
      for (clang::Decl *decl : declStmt->decls())
        if (auto *var = llvm::dyn_cast<clang::VarDecl>(decl);
            var && var->getName() == name)
          return var;
  llvm::report_fatal_error(llvm::Twine("no variable '") + name + "' in '" +
                           fn->getName() + "'");
}

/// Gives `var` the type `type`, as if it had been declared with it: the
/// declaration and every reference to it in `fn` change, and nothing else
/// does (a read keeps its LValueToRValue cast to the unqualified type,
/// which is what Sema builds for the qualified spelling too).
void retype(ASTContext &ctx, clang::FunctionDecl *fn, clang::VarDecl *var,
            clang::QualType type) {
  var->setType(type);
  var->setTypeSourceInfo(ctx.getTrivialTypeSourceInfo(type));
  for (clang::Stmt *stmt : statementsOf(fn))
    if (auto *use = llvm::dyn_cast<clang::DeclRefExpr>(stmt);
        use && use->getDecl() == var)
      use->setType(type);
}

/// `&f` -> `f`: the operand of the address-of, a function designator, now
/// reaches the enclosing cast through C's implicit function-to-pointer
/// decay instead.
void decayAddressOf(ASTContext &ctx, clang::CastExpr *cast) {
  auto *addressOf = llvm::cast<clang::UnaryOperator>(cast->getSubExpr());
  clang::Expr *designator = addressOf->getSubExpr();
  cast->setSubExpr(implicitCast(ctx, addressOf->getType(),
                                clang::CK_FunctionToPointerDecay, designator));
}

/// The cast over the first `&<function>` in `fn`.
clang::CastExpr *castOverFunctionAddress(clang::FunctionDecl *fn) {
  for (clang::Stmt *stmt : statementsOf(fn))
    if (auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(stmt))
      if (auto *unary =
              llvm::dyn_cast<clang::UnaryOperator>(cast->getSubExpr());
          unary && unary->getOpcode() == clang::UO_AddrOf &&
          unary->getSubExpr()->getType()->isFunctionType())
        return cast;
  llvm::report_fatal_error("no cast over a function address");
}

/// qualifiers.c: `const int *p` and `const int *a` become
/// `const int *restrict p` / `const int *restrict a`.
void restrictParams(ASTContext &ctx, bool twin) {
  if (twin)
    return;
  for (auto [fnName, paramName] :
       {std::pair<llvm::StringRef, llvm::StringRef>{"deref_restrict", "p"},
        {"sum_restrict", "a"}}) {
    clang::FunctionDecl *fn = findFunction(ctx, fnName);
    clang::VarDecl *param = findVar(fn, paramName);
    retype(ctx, fn, param, param->getType().withRestrict());
  }
}

/// array-params.c: `const int a[4]` and `int a[1]` become
/// `const int a[static 4]` / `int a[static 1]`; both still decay.
void staticArrayParams(ASTContext &ctx, bool twin) {
  if (twin)
    return;
  for (llvm::StringRef fnName : {"head4", "bump"}) {
    clang::FunctionDecl *fn = findFunction(ctx, fnName);
    clang::VarDecl *param = findVar(fn, "a");
    const auto *array = llvm::cast<clang::ConstantArrayType>(ctx.getAsArrayType(
        llvm::cast<clang::ParmVarDecl>(param)->getOriginalType()));
    clang::QualType withStatic =
        ctx.getConstantArrayType(array->getElementType(), array->getSize(),
                                 nullptr, clang::ArraySizeModifier::Static, 0);
    retype(ctx, fn, param, ctx.getDecayedType(withStatic));
  }
}

/// qualifiers-invalid.c volatile-local.c: `int x` becomes `volatile int x`.
void volatileLocal(ASTContext &ctx, bool twin) {
  if (twin)
    return;
  clang::FunctionDecl *fn = findFunction(ctx, "main");
  clang::VarDecl *var = findVar(fn, "x");
  retype(ctx, fn, var, var->getType().withVolatile());
}

/// qualifiers-invalid.c volatile-pointer-itself.c: `int *p` becomes
/// `int *volatile p`.
void volatilePointer(ASTContext &ctx, bool twin) {
  if (twin)
    return;
  clang::FunctionDecl *fn = findFunction(ctx, "main");
  clang::VarDecl *var = findVar(fn, "p");
  retype(ctx, fn, var, var->getType().withVolatile());
}

/// conditional.c: `return c ? d : 3;` becomes `return c ? (d ? 1 : 2) : 3;`
/// -- the read of `d` turns into the condition of a parenthesized inner
/// conditional.
void nestedConditional(ASTContext &ctx, bool twin) {
  if (twin)
    return;
  clang::FunctionDecl *fn = findFunction(ctx, "nested");
  for (clang::Stmt *stmt : statementsOf(fn)) {
    auto *ret = llvm::dyn_cast<clang::ReturnStmt>(stmt);
    if (!ret)
      continue;
    auto *outer = llvm::cast<clang::ConditionalOperator>(ret->getRetValue());
    clang::Expr *innerCond = outer->getTrueExpr();
    clang::SourceLocation loc = innerCond->getBeginLoc();
    clang::Expr *one = intLiteral(ctx, 1, loc);
    clang::Expr *two = intLiteral(ctx, 2, loc);
    auto *inner = new (ctx)
        clang::ConditionalOperator(innerCond, loc, one, loc, two, ctx.IntTy,
                                   clang::VK_PRValue, clang::OK_Ordinary);
    auto *paren = new (ctx) clang::ParenExpr(loc, loc, inner);
    auto *nested = new (ctx) clang::ConditionalOperator(
        outer->getCond(), outer->getQuestionLoc(), paren, outer->getColonLoc(),
        outer->getFalseExpr(), ctx.IntTy, clang::VK_PRValue,
        clang::OK_Ordinary);
    ret->setRetValue(nested);
    return;
  }
  llvm::report_fatal_error("no return in 'nested'");
}

/// pointers-return.c fn-address.c: `return &target;` in `decay` becomes
/// `return target;`.
void decayReturn(ASTContext &ctx, bool twin) {
  if (twin)
    return;
  decayAddressOf(ctx, castOverFunctionAddress(findFunction(ctx, "decay")));
}

/// fnptr-void-local.c: `void *fp = &forty_two;` in `call_attr` becomes
/// `void *fp = forty_two;`.
void decayInit(ASTContext &ctx, bool twin) {
  if (twin)
    return;
  decayAddressOf(ctx, castOverFunctionAddress(findFunction(ctx, "call_attr")));
}

} // namespace

void appendMutationCases(std::vector<Case> &cases) {
  const std::vector<Case> mutations = {
      {"restrict-params", false, restrictParams, {}, false, true},
      {"static-array-params", false, staticArrayParams, {}, false, true},
      {"volatile-local", false, volatileLocal, {}, false, true},
      {"volatile-pointer-itself", false, volatilePointer, {}, false, true},
      {"nested-conditional", false, nestedConditional, {}, false, true},
      {"fn-decay-return", false, decayReturn, {}, false, true},
      {"fn-decay-init", false, decayInit, {}, false, true},
  };
  cases.insert(cases.end(), mutations.begin(), mutations.end());
}

} // namespace emitrust_probe
