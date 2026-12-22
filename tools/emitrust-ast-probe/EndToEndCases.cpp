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
#include "clang/AST/DeclCXX.h"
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

//===----------------------------------------------------------------------===//
// dispatch-path switch chains (switch-dispatch-chain.c)
//===----------------------------------------------------------------------===//

/// `-<value>` for a positive literal, as Sema builds a negative constant.
clang::Expr *negative(const ASTContext &ctx, int value) {
  return clang::UnaryOperator::Create(
      ctx, intLiteral(ctx, value), clang::UO_Minus, ctx.IntTy,
      clang::VK_PRValue, clang::OK_Ordinary, {}, /*CanOverflow=*/true,
      clang::FPOptionsOverride());
}

/// Section k of a chain: `case k: acc += value(k);` then `break;`, a
/// fall-through annotation (not after the last section), or nothing.
/// Returns the label first, then the statements that follow it.
std::vector<clang::Stmt *> chainSection(Writer &w, clang::VarDecl *acc,
                                        unsigned k, unsigned sections,
                                        unsigned step, unsigned period,
                                        bool breaks) {
  int value = static_cast<int>((k * step) % period) + 1;
  clang::CaseStmt *label = w.caseLabel(static_cast<int>(k), {});
  label->setSubStmt(w.addAssign(acc, intLiteral(w.context(), value), {}));
  std::vector<clang::Stmt *> section{label};
  if (breaks)
    section.push_back(w.breakStmt(2));
  else if (k + 1 != sections)
    section.push_back(w.fallthrough(2));
  return section;
}

/// `int acc = 0; switch (x) { { <sections> } } return acc;`: every label one
/// bare compound down, so the switch takes the dispatch lowering.
void writeNestedChain(ASTContext &ctx, llvm::StringRef function,
                      unsigned sections, unsigned step, unsigned period,
                      bool breaks) {
  Writer w(ctx, findFunction(ctx, function));
  clang::VarDecl *acc = nullptr;
  clang::Stmt *accDecl = w.local("acc", 0, 1, acc);
  std::vector<clang::Stmt *> labelled;
  for (unsigned k = 0; k < sections; ++k) {
    std::vector<clang::Stmt *> section =
        chainSection(w, acc, k, sections, step, period, breaks);
    labelled.insert(labelled.end(), section.begin(), section.end());
  }
  clang::Stmt *body = compound(ctx, {compound(ctx, labelled)});
  clang::Stmt *sw = w.switchStmt(w.param(0), {}, body);
  w.finish({accDecl, sw, w.returnVar(acc, 1)});
}

/// Duff's device: `int acc = 0; switch (x) { case 0: do { acc += 1; case 1:
/// ... } while (--n > 0); break; default: acc = -7; } return acc;`.
void writeDuffChain(ASTContext &ctx, llvm::StringRef function,
                    unsigned sections, unsigned step, unsigned period) {
  Writer w(ctx, findFunction(ctx, function));
  clang::VarDecl *acc = nullptr;
  clang::Stmt *accDecl = w.local("acc", 0, 1, acc);
  std::vector<clang::Stmt *> loopBody;
  for (unsigned k = 0; k < sections; ++k) {
    std::vector<clang::Stmt *> section =
        chainSection(w, acc, k, sections, step, period, /*breaks=*/false);
    loopBody.insert(loopBody.end(), section.begin(), section.end());
  }
  // `case 0:` labels the loop; its own statement opens the loop body.
  auto *head = llvm::cast<clang::CaseStmt>(loopBody.front());
  loopBody.front() = head->getSubStmt();
  head->setSubStmt(w.doWhileDecrement(compound(ctx, loopBody), w.param(1), {}));
  clang::Stmt *byDefault =
      w.defaultLabel(w.assign(acc, negative(ctx, 7), {}), {});
  clang::Stmt *sw = w.switchStmt(
      w.param(0), {}, compound(ctx, {head, w.breakStmt(2), byDefault}));
  w.finish({accDecl, sw, w.returnVar(acc, 1)});
}

/// switch-dispatch-chain.c: the 32-section nested chain (the bound's
/// boundary), Duff's device over 16 sections, and 64 nested sections that
/// each break (no chain at all).
void dispatchChains(ASTContext &ctx) {
  writeNestedChain(ctx, "nested_ladder", 32, 7, 13, /*breaks=*/false);
  writeDuffChain(ctx, "duff_ladder", 16, 5, 11);
  writeNestedChain(ctx, "wide_break", 64, 3, 17, /*breaks=*/true);
}

//===----------------------------------------------------------------------===//
// Names: shadowing and hiding
//===----------------------------------------------------------------------===//

/// Renames the local `from` of `fn` to `to`. Sema binds every use to the
/// declaration, not to the spelling, so a twin whose inner variable has a
/// name of its own becomes the shadowing original by this change alone.
void renameLocal(const ASTContext &ctx, llvm::StringRef fn,
                 llvm::StringRef from, llvm::StringRef to) {
  findVar(findFunction(ctx, fn), from)->setDeclName(&ctx.Idents.get(to));
}

/// The member `from` of the class `record` (a field or a method), renamed
/// to `to`. The twin's uses already bind to it, as Sema binds the hiding
/// spelling's uses inside and through the derived class.
void renameMember(const ASTContext &ctx, llvm::StringRef record,
                  llvm::StringRef from, llvm::StringRef to) {
  for (clang::Decl *decl : ctx.getTranslationUnitDecl()->decls()) {
    const auto *cls = llvm::dyn_cast<clang::CXXRecordDecl>(decl);
    if (!cls || cls->getName() != record ||
        !cls->isThisDeclarationADefinition())
      continue;
    for (clang::Decl *member : cls->decls())
      if (auto *named = llvm::dyn_cast<clang::NamedDecl>(member);
          named && named->getName() == from) {
        named->setDeclName(&ctx.Idents.get(to));
        return;
      }
  }
  llvm::report_fatal_error(llvm::Twine("no member '") + from + "' in '" +
                           record + "'");
}

/// label-hoist-reinit.c: the loop's own `int t = 2;` is the original's
/// `int s = 2;`, shadowing the function's `s` in both shadow functions.
void shadowedLoopLocals(const ASTContext &ctx) {
  renameLocal(ctx, "sum_shadow_labelled", "t", "s");
  renameLocal(ctx, "sum_shadow_nolabel", "t", "s");
}

//===----------------------------------------------------------------------===//
// Pointer parameters: the non-const pointee is the subject
//===----------------------------------------------------------------------===//

bool refersTo(const clang::Expr *expr, const clang::VarDecl *var) {
  const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(expr->IgnoreParens());
  return use && use->getDecl() == var;
}

/// Whether `expr` is the rvalue read of `var`.
bool readsVar(const clang::Expr *expr, const clang::VarDecl *var) {
  const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(expr);
  return cast && cast->getCastKind() == clang::CK_LValueToRValue &&
         refersTo(cast->getSubExpr(), var);
}

/// `fn`'s parameter `name`, declared `const T *` in the twin, becomes the
/// original's `T *`: the declaration, every use and every place the
/// pointee's qualifier reaches (a dereference, a subscript, a member through
/// `->`, pointer arithmetic), the function's type and the callers. A caller
/// that passed a `T *` had Sema's qualification conversion (a NoOp cast to
/// `const T *`) on the argument, which the original call does not have.
void dropPointeeConst(const ASTContext &ctx, llvm::StringRef fnName,
                      llvm::StringRef name) {
  clang::FunctionDecl *fn = findFunction(ctx, fnName);
  auto *param = llvm::cast<clang::ParmVarDecl>(findVar(fn, name));
  unsigned index = param->getFunctionScopeIndex();
  clang::QualType pointee = param->getType()->getPointeeType();
  clang::QualType oldPtr = param->getType();
  clang::QualType newPtr = ctx.getPointerType(pointee.getUnqualifiedType());
  param->setType(newPtr);
  param->setTypeSourceInfo(ctx.getTrivialTypeSourceInfo(newPtr));
  for (clang::Stmt *stmt : statementsOf(fn)) {
    auto *expr = llvm::dyn_cast<clang::Expr>(stmt);
    if (!expr)
      continue;
    if (refersTo(expr, param) || readsVar(expr, param)) {
      expr->setType(newPtr);
      continue;
    }
    if (auto *unary = llvm::dyn_cast<clang::UnaryOperator>(expr)) {
      if (unary->getOpcode() == clang::UO_Deref &&
          readsVar(unary->getSubExpr(), param))
        unary->setType(pointee.getUnqualifiedType());
      else if (unary->isIncrementDecrementOp() &&
               refersTo(unary->getSubExpr(), param))
        unary->setType(newPtr);
    } else if (auto *subscript =
                   llvm::dyn_cast<clang::ArraySubscriptExpr>(expr)) {
      if (readsVar(subscript->getBase(), param))
        subscript->setType(pointee.getUnqualifiedType());
    } else if (auto *member = llvm::dyn_cast<clang::MemberExpr>(expr)) {
      if (member->isArrow() && readsVar(member->getBase(), param))
        member->setType(member->getMemberDecl()->getType());
    } else if (auto *binary = llvm::dyn_cast<clang::BinaryOperator>(expr)) {
      if (binary->getType() == oldPtr && (readsVar(binary->getLHS(), param) ||
                                          readsVar(binary->getRHS(), param)))
        binary->setType(newPtr);
    }
  }
  const auto *proto = fn->getType()->castAs<clang::FunctionProtoType>();
  std::vector<clang::QualType> params(proto->param_type_begin(),
                                      proto->param_type_end());
  params[index] = newPtr;
  clang::QualType fnType = ctx.getFunctionType(proto->getReturnType(), params,
                                               proto->getExtProtoInfo());
  // A prototype ahead of the definition is declared the same way.
  for (clang::FunctionDecl *redecl : fn->redecls()) {
    redecl->setType(fnType);
    clang::ParmVarDecl *declared = redecl->getParamDecl(index);
    declared->setType(newPtr);
    declared->setTypeSourceInfo(ctx.getTrivialTypeSourceInfo(newPtr));
  }
  for (clang::Decl *decl : ctx.getTranslationUnitDecl()->decls()) {
    const auto *caller = llvm::dyn_cast<clang::FunctionDecl>(decl);
    if (!caller || !caller->hasBody())
      continue;
    for (clang::Stmt *stmt : statementsOf(caller)) {
      auto *call = llvm::dyn_cast<clang::CallExpr>(stmt);
      if (!call || !call->getDirectCallee() ||
          call->getDirectCallee()->getCanonicalDecl() != fn->getCanonicalDecl())
        continue;
      auto *decay = llvm::cast<clang::ImplicitCastExpr>(call->getCallee());
      decay->setType(ctx.getPointerType(fnType));
      llvm::cast<clang::DeclRefExpr>(decay->getSubExpr())->setType(fnType);
      auto *arg = llvm::dyn_cast<clang::ImplicitCastExpr>(call->getArg(index));
      if (arg && arg->getCastKind() == clang::CK_NoOp &&
          arg->getSubExpr()->getType() == newPtr)
        call->setArg(index, arg->getSubExpr());
    }
  }
}

/// byte-view-scalar.c, byte-view-aggregate.c: `print_hex`'s view is the
/// mutable byte slice, beside `print_hex_const`'s shared one.
void mutablePrintHex(const ASTContext &ctx) {
  dropPointeeConst(ctx, "print_hex", "p");
}

/// byte-view-array-domain.c: the same, and `print_chars`'s `char *a`.
void mutableArrayDomainViews(const ASTContext &ctx) {
  dropPointeeConst(ctx, "print_hex", "p");
  dropPointeeConst(ctx, "print_chars", "a");
}

/// borrow-bundle-scalarize.c: the bundle predicate takes `output_info *`.
void mutableBundlePredicate(const ASTContext &ctx) {
  dropPointeeConst(ctx, "can_take_byte", "oi");
}

/// cursor-region-demand-mut-{literal,param}.c: `peek2(char *s)`.
void mutablePeek2(const ASTContext &ctx) {
  dropPointeeConst(ctx, "peek2", "s");
}

/// deferred-mut-slice-index.c: `sink(char *p)`.
void mutableSink(const ASTContext &ctx) { dropPointeeConst(ctx, "sink", "p"); }

/// scalar-out-param-forward.c: `can_take(size_t, size_t *output_size)`.
void mutableForwardedCursor(const ASTContext &ctx) {
  dropPointeeConst(ctx, "can_take", "output_size");
}

//===----------------------------------------------------------------------===//
// Expression shapes
//===----------------------------------------------------------------------===//

/// The twin's `int <name> = <init>;` in `fn`, read exactly once, is folded
/// into that read as `(<init>)` and its declaration removed. With a pure
/// initializer read once this is the same program, written as one nested
/// expression.
void inlineLocal(const ASTContext &ctx, llvm::StringRef fnName,
                 llvm::StringRef name) {
  clang::FunctionDecl *fn = findFunction(ctx, fnName);
  clang::VarDecl *var = findVar(fn, name);
  clang::Expr *init = var->getInit();
  unsigned reads = 0;
  for (clang::Stmt *stmt : statementsOf(fn))
    for (clang::Stmt *&child : stmt->children()) {
      auto *read = llvm::dyn_cast_or_null<clang::Expr>(child);
      if (!read || !readsVar(read, var))
        continue;
      child = new (ctx) clang::ParenExpr({}, {}, init);
      ++reads;
    }
  if (reads != 1)
    llvm::report_fatal_error(llvm::Twine("'") + name + "' is not read once");
  eraseDeclaration(ctx, fn, var);
}

/// value-exprs.c nested_ternary: the twin's two helper locals fold back
/// into `v < 0 ? -1 : (v == 0 ? 0 : (v > 100 ? 2 : 1))`.
void nestedTernary(const ASTContext &ctx) {
  inlineLocal(ctx, "nested_ternary", "zero");
  inlineLocal(ctx, "nested_ternary", "big");
}

/// compound-literals.c main: `(int[]){11, -12}[0]` becomes
/// `*(int[]){11, -12}` -- the dereference of the decayed literal, the same
/// first element, read through the other spelling.
void derefLiteral(const ASTContext &ctx) {
  for (clang::Stmt *stmt : statementsOf(findFunction(ctx, "main")))
    for (clang::Stmt *&child : stmt->children()) {
      auto *subscript =
          llvm::dyn_cast_or_null<clang::ArraySubscriptExpr>(child);
      if (!subscript || !llvm::isa<clang::IntegerLiteral>(subscript->getIdx()))
        continue;
      auto *decay = llvm::cast<clang::ImplicitCastExpr>(subscript->getBase());
      if (!llvm::isa<clang::CompoundLiteralExpr>(decay->getSubExpr()))
        continue;
      child = clang::UnaryOperator::Create(
          ctx, decay, clang::UO_Deref, subscript->getType(), clang::VK_LValue,
          clang::OK_Ordinary, {}, /*CanOverflow=*/false,
          clang::FPOptionsOverride());
      return;
    }
  llvm::report_fatal_error("no constant subscript of a compound literal");
}

void uninitInBad(const ASTContext &ctx) { dropDataInitializer(ctx, "bad"); }

void uninitInMain(const ASTContext &ctx) { dropDataInitializer(ctx, "main"); }

} // namespace

void appendEndToEndCases(std::vector<Case> &cases) {
  const std::vector<Case> endToEnd = {
      {"uninit-pointer-read-bad", false, nullptr, {}, false, uninitInBad},
      {"uninit-pointer-read-main", false, nullptr, {}, false, uninitInMain},
      {"goto-ladders", false, nullptr, {}, false, nullptr, gotoLadders},
      {"dispatch-chains", false, nullptr, {}, false, nullptr, dispatchChains},
      {"shadowed-loop-locals", false, nullptr, {}, false, shadowedLoopLocals},
      {"mutable-print-hex", false, nullptr, {}, false, mutablePrintHex},
      {"mutable-array-domain-views",
       false,
       nullptr,
       {},
       false,
       mutableArrayDomainViews},
      {"mutable-bundle-predicate",
       false,
       nullptr,
       {},
       false,
       mutableBundlePredicate},
      {"mutable-peek2", false, nullptr, {}, false, mutablePeek2},
      {"nested-ternary", false, nullptr, {}, false, nestedTernary},
      {"deref-literal", false, nullptr, {}, false, derefLiteral},
      {"mutable-sink", false, nullptr, {}, false, mutableSink},
      {"mutable-forwarded-cursor",
       false,
       nullptr,
       {},
       false,
       mutableForwardedCursor},
  };
  cases.insert(cases.end(), endToEnd.begin(), endToEnd.end());
}

} // namespace emitrust_probe
