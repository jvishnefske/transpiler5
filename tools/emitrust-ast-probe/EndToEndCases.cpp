//===- EndToEndCases.cpp - EndToEnd programs changed in the parsed AST ----===//
//
// The mutation cases behind test/EndToEnd's byte-diff tests whose subject is
// a construct static analysis reports in every C spelling. Each case parses
// the test's Sonar-clean twin program and changes it, in the clang AST and
// the way Sema would have built it, into the program the test is about;
// EndToEnd.cpp then runs the changed unit through emitrust-cc's own tail.
//
//===----------------------------------------------------------------------===//

#include "ProbeWriter.h"

#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/Stmt.h"

#include "llvm/ADT/Twine.h"

#include <string>
#include <vector>

namespace emitrust_probe {
namespace {

using clang::ASTContext;

/// Whether `stmt` is the declaration statement of `var` alone.
bool declares(const clang::Stmt *stmt, const clang::VarDecl *var) {
  const auto *declStmt = llvm::dyn_cast<clang::DeclStmt>(stmt);
  return declStmt && declStmt->isSingleDecl() &&
         declStmt->getSingleDecl() == var;
}

/// `fn`'s body without the top-level statement that declares `var`.
void eraseDeclaration(const ASTContext &ctx, clang::FunctionDecl *fn,
                      const clang::VarDecl *var) {
  auto *body = llvm::cast<clang::CompoundStmt>(fn->getBody());
  std::vector<clang::Stmt *> kept;
  for (clang::Stmt *stmt : body->body())
    if (!declares(stmt, var))
      kept.push_back(stmt);
  if (kept.size() + 1 != body->size())
    llvm::report_fatal_error("the stand-in is not a top-level declaration");
  fn->setBody(compound(ctx, kept, body->getLBracLoc()));
}

/// uninit-pointer-read-panic: the twin's `const T *data = <init>;` in `fn`
/// becomes `const T *data;`, an indeterminate pointer (FR-238's subject).
/// A twin whose initializer is `&<local>` declared just for it (the int
/// pointer unit, whose callee dereferences, so no null constant may stand
/// in) loses that local's declaration too, so the changed function is the
/// original one statement for statement.
void dropDataInitializer(const ASTContext &ctx, llvm::StringRef fnName) {
  clang::FunctionDecl *fn = findFunction(ctx, fnName);
  clang::VarDecl *data = findVar(fn, "data");
  const clang::Expr *init = data->getInit();
  if (!init)
    llvm::report_fatal_error("'data' has no initializer in the twin");
  data->setInit(nullptr);
  const auto *addressOf =
      llvm::dyn_cast<clang::UnaryOperator>(init->IgnoreImplicit());
  if (!addressOf || addressOf->getOpcode() != clang::UO_AddrOf)
    return;
  const auto *standIn = llvm::cast<clang::DeclRefExpr>(
      addressOf->getSubExpr()->IgnoreParenImpCasts());
  eraseDeclaration(ctx, fn, llvm::cast<clang::VarDecl>(standIn->getDecl()));
}

//===----------------------------------------------------------------------===//
// goto ladders (goto-ladder-chain.c)
//===----------------------------------------------------------------------===//

/// One ladder function of goto-ladder-chain.c: `labels` labelled sections
/// `<prefix>k: acc = acc * <mul> + (k + <add>);`, entered through a switch
/// of `case k: goto <prefix>k;` arms with `default: return -1;`, or not
/// entered at all. A terminated ladder ends every section in `return acc;`.
struct Ladder {
  llvm::StringRef function;
  llvm::StringRef prefix;
  unsigned labels;
  int mul;
  int add;
  bool switchEntry;
  bool terminated;
  /// `int acc = sel;` instead of `int acc = 0;`.
  bool seeded;
};

/// Replaces the twin's body of `spec.function` with the ladder.
void writeLadder(ASTContext &ctx, const Ladder &spec) {
  Writer w(ctx, findFunction(ctx, spec.function));
  clang::VarDecl *sel = w.param(0);
  clang::VarDecl *acc = nullptr;
  std::vector body{w.local("acc", 0, 1, acc)};
  if (spec.seeded)
    acc->setInit(readVar(ctx, sel));
  auto label = [&spec](unsigned k) {
    return (spec.prefix + llvm::Twine(k)).str();
  };
  if (spec.switchEntry) {
    std::vector<clang::Stmt *> arms;
    for (unsigned k = 0; k < spec.labels; ++k) {
      clang::CaseStmt *arm = w.caseLabel(static_cast<int>(k), {});
      arm->setSubStmt(w.gotoStmt(label(k), {}));
      arms.push_back(arm);
    }
    arms.push_back(w.defaultLabel(w.returnValue(-1, 2), {}));
    body.push_back(w.switchStmt(sel, {}, compound(ctx, arms)));
  }
  for (unsigned k = 0; k < spec.labels; ++k) {
    clang::Expr *scaled = w.binary(clang::BO_Mul, readVar(ctx, acc),
                                   intLiteral(ctx, spec.mul), {});
    clang::Expr *next =
        w.binary(clang::BO_Add, scaled,
                 intLiteral(ctx, static_cast<int>(k) + spec.add), {});
    body.push_back(w.labelStmt(label(k), w.assign(acc, next, {}), {}));
    if (spec.terminated)
      body.push_back(w.returnVar(acc, 1));
  }
  if (!spec.terminated)
    body.push_back(w.returnVar(acc, 1));
  w.finish(body);
}

/// goto-ladder-chain.c: the 32-label switch-fed ladder (the bound's
/// boundary), the 33-label terminated control and the 33 untargeted
/// labels. `cleanup_ladder` is ordinary C and is kept as parsed.
void gotoLadders(ASTContext &ctx) {
  writeLadder(ctx, {"switch_ladder", "L", 32, 3, 1, true, false, false});
  writeLadder(ctx, {"terminated", "T", 33, 7, 3, true, true, false});
  writeLadder(ctx, {"untargeted", "U", 33, 2, 1, false, false, true});
}

void uninitInBad(const ASTContext &ctx) { dropDataInitializer(ctx, "bad"); }

void uninitInMain(const ASTContext &ctx) { dropDataInitializer(ctx, "main"); }

} // namespace

void appendEndToEndCases(std::vector<Case> &cases) {
  const std::vector<Case> endToEnd = {
      {"uninit-pointer-read-bad", false, nullptr, {}, false, uninitInBad},
      {"uninit-pointer-read-main", false, nullptr, {}, false, uninitInMain},
      {"goto-ladders", false, nullptr, {}, false, nullptr, gotoLadders},
  };
  cases.insert(cases.end(), endToEnd.begin(), endToEnd.end());
}

} // namespace emitrust_probe
