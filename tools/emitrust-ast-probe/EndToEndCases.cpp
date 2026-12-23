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
#include "clang/AST/ExprCXX.h"
#include "clang/AST/NestedNameSpecifier.h"
#include "clang/AST/Stmt.h"

#include "llvm/ADT/Twine.h"

#include <array>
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

/// switch-fallthrough-ladder-scale.c chain: `int acc = 0; switch (x) {
/// case k: acc += 7k % 13 + 1; __attribute__((fallthrough)); ... default:
/// break; } return acc;` for k = 0..255, every label a top-level child of
/// the switch body (the plain path) and every section annotated.
void writePlainChain(ASTContext &ctx, llvm::StringRef function,
                     unsigned sections) {
  Writer w(ctx, findFunction(ctx, function));
  clang::VarDecl *acc = nullptr;
  clang::Stmt *accDecl = w.local("acc", 0, 1, acc);
  std::vector<clang::Stmt *> body;
  for (unsigned k = 0; k < sections; ++k) {
    std::vector<clang::Stmt *> section =
        chainSection(w, acc, k, sections + 1, 7, 13, /*breaks=*/false);
    body.insert(body.end(), section.begin(), section.end());
  }
  body.push_back(w.defaultLabel(w.breakStmt(2), {}));
  clang::Stmt *sw = w.switchStmt(w.param(0), {}, compound(ctx, body));
  w.finish({accDecl, sw, w.returnVar(acc, 1)});
}

void scaleChain(ASTContext &ctx) { writePlainChain(ctx, "chain", 256); }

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

/// cpp-upcast-pointer.cpp: Derived's `dx` and `dtag` become `x` and `tag`,
/// a field shadowing Base::x and a method hiding Base::tag.
void shadowedDerivedMembers(const ASTContext &ctx) {
  renameMember(ctx, "Derived", "dx", "x");
  renameMember(ctx, "Derived", "dtag", "tag");
}

/// cpp-devirt-base-pointer.cpp: Der's `dtag` becomes `tag`, hiding the
/// non-virtual Base::tag.
void hiddenDerTag(const ASTContext &ctx) {
  renameMember(ctx, "Der", "dtag", "tag");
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
/// A dereference of `param` reads the unqualified `pointee`; an increment
/// or decrement of it has the new pointer type.
void retypeUnary(clang::UnaryOperator *unary, const clang::ParmVarDecl *param,
                 clang::QualType pointee, clang::QualType newPtr) {
  if (unary->getOpcode() == clang::UO_Deref &&
      readsVar(unary->getSubExpr(), param))
    unary->setType(pointee);
  else if (unary->isIncrementDecrementOp() &&
           refersTo(unary->getSubExpr(), param))
    unary->setType(newPtr);
}

/// The pointer `param` (the old type `oldPtr`, now `newPtr` to an
/// unqualified `pointee`) is retyped at every expression of `fn` the
/// pointee's qualifier reaches.
void retypeParamUses(const clang::FunctionDecl *fn,
                     const clang::ParmVarDecl *param, clang::QualType pointee,
                     clang::QualType oldPtr, clang::QualType newPtr) {
  for (clang::Stmt *stmt : statementsOf(fn)) {
    auto *expr = llvm::dyn_cast<clang::Expr>(stmt);
    if (!expr)
      continue;
    if (refersTo(expr, param) || readsVar(expr, param))
      expr->setType(newPtr);
    else if (auto *unary = llvm::dyn_cast<clang::UnaryOperator>(expr))
      retypeUnary(unary, param, pointee, newPtr);
    else if (auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(expr);
             subscript && readsVar(subscript->getBase(), param))
      subscript->setType(pointee);
    else if (auto *member = llvm::dyn_cast<clang::MemberExpr>(expr);
             member && member->isArrow() && readsVar(member->getBase(), param))
      member->setType(member->getMemberDecl()->getType());
    else if (auto *binary = llvm::dyn_cast<clang::BinaryOperator>(expr);
             binary && binary->getType() == oldPtr &&
             (readsVar(binary->getLHS(), param) ||
              readsVar(binary->getRHS(), param)))
      binary->setType(newPtr);
  }
}

/// Every call of `fn` in the unit names the new function type `fnType`, and
/// its argument `index` loses the qualification conversion to the old
/// pointer type (a NoOp cast from `newPtr`).
void retargetCallers(const ASTContext &ctx, const clang::FunctionDecl *fn,
                     unsigned index, clang::QualType fnType,
                     clang::QualType newPtr) {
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
      if (auto *arg =
              llvm::dyn_cast<clang::ImplicitCastExpr>(call->getArg(index));
          arg && arg->getCastKind() == clang::CK_NoOp &&
          arg->getSubExpr()->getType() == newPtr)
        call->setArg(index, arg->getSubExpr());
    }
  }
}

/// `fn`'s parameter `name`, declared `const T *` in the twin, becomes the
/// original's `T *`: the declaration, every use and every place the
/// pointee's qualifier reaches (a dereference, a subscript, a member through
/// `->`, pointer arithmetic), the function's type and the callers. A caller
/// that passed a `T *` had Sema's qualification conversion (a NoOp cast to
/// `const T *`) on the argument, which the original call does not have.
void dropPointeeConst(const ASTContext &ctx, llvm::StringRef fnName,
                      llvm::StringRef name) {
  const clang::FunctionDecl *fn = findFunction(ctx, fnName);
  auto *param = llvm::cast<clang::ParmVarDecl>(findVar(fn, name));
  unsigned index = param->getFunctionScopeIndex();
  clang::QualType pointee =
      param->getType()->getPointeeType().getUnqualifiedType();
  clang::QualType oldPtr = param->getType();
  clang::QualType newPtr = ctx.getPointerType(pointee);
  param->setType(newPtr);
  param->setTypeSourceInfo(ctx.getTrivialTypeSourceInfo(newPtr));
  retypeParamUses(fn, param, pointee, oldPtr, newPtr);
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
  retargetCallers(ctx, fn, index, fnType, newPtr);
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

/// Import/C borrow-bundle-scalarize/subset.c: `probe(oi_t *oi)`.
void mutableSubsetProbe(const ASTContext &ctx) {
  dropPointeeConst(ctx, "probe", "oi");
}

/// cursor-region-demand-mut-{literal,param}.c: `peek2(char *s)`.
void mutablePeek2(const ASTContext &ctx) {
  dropPointeeConst(ctx, "peek2", "s");
}

/// deferred-mut-slice-index.c: `sink(char *p)`, and the `char *s` its three
/// callers forward into it.
void mutableSink(const ASTContext &ctx) {
  dropPointeeConst(ctx, "sink", "p");
  for (llvm::StringRef caller : {"lift_shape", "switch_index", "loop_index"})
    dropPointeeConst(ctx, caller, "s");
}

/// c-abi-exports-unaccessed-dlopen.c: the three never-accessed MUTABLE
/// pointer parameters the C-ABI wrappers keep as one register each.
void unaccessedMutable(const ASTContext &ctx) {
  dropPointeeConst(ctx, "initialize_hash_function", "ctx");
  dropPointeeConst(ctx, "trail", "p");
  dropPointeeConst(ctx, "lead", "p");
}

/// Driver/c-abi-exports-unaccessed-pointer.c: those three, and the mutable
/// pointers of the shapes the export set refuses (a read, two pointers, a
/// read on one path, a second never-accessed pointer).
void unaccessedMutableRefused(const ASTContext &ctx) {
  unaccessedMutable(ctx);
  dropPointeeConst(ctx, "read_byte_mut", "p");
  dropPointeeConst(ctx, "two_noop", "a");
  dropPointeeConst(ctx, "two_noop", "b");
  dropPointeeConst(ctx, "maybe", "p");
  dropPointeeConst(ctx, "mixed", "q");
}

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
      if (const auto *read = llvm::dyn_cast_or_null<clang::Expr>(child);
          !read || !readsVar(read, var))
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

//===----------------------------------------------------------------------===//
// Case labels below the switch body (switch-dispatch.c,
// dead-binding-impure-rhs.c)
//===----------------------------------------------------------------------===//

/// Every switch label under `stmt` in source order, not counting the labels
/// of a nested switch.
void collectLabels(clang::Stmt *stmt, std::vector<clang::SwitchCase *> &out) {
  if (!stmt || llvm::isa<clang::SwitchStmt>(stmt))
    return;
  if (auto *label = llvm::dyn_cast<clang::SwitchCase>(stmt))
    out.push_back(label);
  for (clang::Stmt *child : stmt->children())
    collectLabels(child, out);
}

/// Gives `sw` the body `body` and the labels in it: Sema adds each label
/// to the front of the switch's list as it parses it, so adding them in
/// source order leaves the list as Sema's.
void rebody(clang::SwitchStmt *sw, clang::Stmt *body) {
  sw->setBody(body);
  std::vector<clang::SwitchCase *> labels;
  for (clang::Stmt *child : body->children())
    collectLabels(child, labels);
  if (auto *label = llvm::dyn_cast<clang::SwitchCase>(body))
    labels.insert(labels.begin(), label);
  sw->setSwitchCaseList(nullptr);
  for (clang::SwitchCase *label : labels)
    sw->addSwitchCase(label);
}

/// The first switch statement of `fn`.
clang::SwitchStmt *firstSwitch(const clang::FunctionDecl *fn) {
  for (clang::Stmt *stmt : statementsOf(fn))
    if (auto *sw = llvm::dyn_cast<clang::SwitchStmt>(stmt))
      return sw;
  llvm::report_fatal_error(llvm::Twine("no switch in '") + fn->getName() + "'");
}

/// `case <value>: <sub>`, preceded (when `fallsIn`) by the fall-through
/// annotation that closes the section before it.
void appendLabelled(Writer &w, std::vector<clang::Stmt *> &out, int value,
                    clang::Stmt *sub, bool fallsIn) {
  if (fallsIn)
    out.push_back(w.fallthrough(2));
  clang::CaseStmt *label = w.caseLabel(value, {});
  label->setSubStmt(sub);
  out.push_back(label);
}

/// Duff's device from its twin: the twin's `switch (e) { case 0: do { <8
/// sections> } while (...); break; default: break; }` becomes the original
/// `switch (e) { case 0: do { <section 0> case 7: <section 1> ... case 1:
/// <section 7> } while (...); }`, each section after the first entered by a
/// label and closed by the fall-through annotation before it.
void sinkDuffLabels(ASTContext &ctx, llvm::StringRef fnName) {
  clang::FunctionDecl *fn = findFunction(ctx, fnName);
  Writer w(ctx, fn);
  clang::SwitchStmt *sw = firstSwitch(fn);
  auto *head = llvm::cast<clang::CaseStmt>(
      *llvm::cast<clang::CompoundStmt>(sw->getBody())->body_begin());
  auto *loop = llvm::cast<clang::DoStmt>(head->getSubStmt());
  auto *sections = llvm::cast<clang::CompoundStmt>(loop->getBody());
  unsigned per = sections->size() / 8;
  if (per == 0 || sections->size() % 8 != 0)
    llvm::report_fatal_error("the Duff twin's loop has no eight sections");
  std::vector<clang::Stmt *> body;
  unsigned index = 0;
  for (clang::Stmt *stmt : sections->body()) {
    if (unsigned section = index / per; section != 0 && index % per == 0)
      appendLabelled(w, body, static_cast<int>(8 - section), stmt, true);
    else
      body.push_back(stmt);
    ++index;
  }
  loop->setBody(compound(ctx, body));
  rebody(sw, compound(ctx, {head}));
}

/// dead-binding-impure-rhs.c duff_call: the twin's `bump(i);` statements
/// become `last = bump(i);` over a new `int last = 0;` declared after `n`
/// -- a binding every arm writes and nothing reads -- and the switch
/// becomes Duff's device.
void deadBindingDuff(ASTContext &ctx) {
  clang::FunctionDecl *fn = findFunction(ctx, "duff_call");
  Writer w(ctx, fn);
  clang::VarDecl *last = nullptr;
  clang::Stmt *decl = w.local("last", 0, 1, last);
  for (clang::Stmt *stmt : statementsOf(fn)) {
    auto *loop = llvm::dyn_cast<clang::DoStmt>(stmt);
    if (!loop)
      continue;
    for (clang::Stmt *&item :
         llvm::cast<clang::CompoundStmt>(loop->getBody())->body())
      if (auto *call = llvm::dyn_cast<clang::CallExpr>(item))
        item = w.assign(last, call, {});
  }
  auto *body = llvm::cast<clang::CompoundStmt>(fn->getBody());
  std::vector<clang::Stmt *> items(body->body_begin(), body->body_end());
  items.insert(items.begin() + 2, decl);
  fn->setBody(compound(ctx, items));
  sinkDuffLabels(ctx, "duff_call");
}

/// switch-dispatch.c case_in_if: `r = r + 5;` opening the then-block
/// becomes `case -1: r = r + 5;` and `r = r + 6;` opening the else-block
/// `case 2: r = r + 6;`, each after a fall-through annotation.
void labelsInIfArms(Writer &w, const clang::FunctionDecl *fn) {
  clang::SwitchStmt *sw = firstSwitch(fn);
  for (clang::Stmt *stmt : statementsOf(fn)) {
    auto *branch = llvm::dyn_cast<clang::IfStmt>(stmt);
    if (!branch)
      continue;
    const std::array<std::pair<clang::Stmt *, int>, 2> arms = {
        {{branch->getThen(), -1}, {branch->getElse(), 2}}};
    for (auto [arm, value] : arms) {
      auto *block = llvm::cast<clang::CompoundStmt>(arm);
      std::vector<clang::Stmt *> items;
      appendLabelled(w, items, value, *block->body_begin(), true);
      items.insert(items.end(), block->body_begin() + 1, block->body_end());
      (arm == branch->getThen()
           ? branch->setThen(compound(w.context(), items))
           : branch->setElse(compound(w.context(), items)));
    }
    rebody(sw, sw->getBody());
    return;
  }
  llvm::report_fatal_error("no if statement in 'case_in_if'");
}

/// switch-dispatch.c noncompound: the twin's `if (x == 3) return 7; return
/// x + 40;` becomes two switches whose bodies are a lone label each:
/// `switch (x) case 3: return 7; switch (x) default: return x + 40;`.
void labelOnlyBodies(ASTContext &ctx, clang::FunctionDecl *fn) {
  auto *body = llvm::cast<clang::CompoundStmt>(fn->getBody());
  auto *test = llvm::cast<clang::IfStmt>(body->body_front());
  auto *fallback = llvm::cast<clang::ReturnStmt>(body->body_back());
  const auto *eq = llvm::cast<clang::BinaryOperator>(test->getCond());
  clang::Expr *scrutinee = eq->getLHS();
  auto *variable = llvm::cast<clang::VarDecl>(
      llvm::cast<clang::DeclRefExpr>(scrutinee->IgnoreImpCasts())->getDecl());
  Writer w(ctx, fn);
  clang::CaseStmt *three = w.caseLabel(3, {});
  three->setSubStmt(test->getThen());
  clang::SwitchStmt *first = w.switchStmt(variable, {}, three);
  clang::SwitchStmt *second =
      w.switchStmt(variable, {}, w.defaultLabel(fallback, {}));
  fn->setBody(compound(ctx, {first, second}));
}

/// switch-dispatch.c dead_prefix: the twin's `case 1: return x + 500;`
/// (after case 3's block) moves to the end of that block, and the twin's
/// `default: break;` goes.
void labelInBlock(const clang::FunctionDecl *fn) {
  clang::SwitchStmt *sw = firstSwitch(fn);
  auto *body = llvm::cast<clang::CompoundStmt>(sw->getBody());
  std::vector<clang::Stmt *> items(body->body_begin(), body->body_end());
  auto *three = llvm::cast<clang::CaseStmt>(items[0]);
  auto *block = llvm::cast<clang::CompoundStmt>(three->getSubStmt());
  std::vector<clang::Stmt *> inner(block->body_begin(), block->body_end());
  inner.push_back(items[1]);
  three->setSubStmt(compound(fn->getASTContext(), inner));
  items.erase(items.begin() + 1);
  if (llvm::isa<clang::DefaultStmt>(items.back()))
    items.pop_back();
  rebody(sw, compound(fn->getASTContext(), items));
}

/// Removes the top-level `case <value>:` arm of `sw` (the label and the
/// statements up to the next label): a twin's stand-in for a label the
/// original puts deeper.
void dropArm(const ASTContext &ctx, clang::SwitchStmt *sw, int value) {
  auto *body = llvm::cast<clang::CompoundStmt>(sw->getBody());
  std::vector<clang::Stmt *> kept;
  bool dropping = false;
  for (clang::Stmt *stmt : body->body()) {
    if (const auto *label = llvm::dyn_cast<clang::CaseStmt>(stmt))
      dropping = label->getLHS()->EvaluateKnownConstInt(ctx) == value;
    else if (llvm::isa<clang::SwitchCase>(stmt))
      dropping = false;
    if (!dropping)
      kept.push_back(stmt);
  }
  rebody(sw, compound(ctx, kept));
}

/// switch-dispatch.c case_in_loop_break: the twin's loop variable, declared
/// by the for statement, is declared ahead of the switch instead (`int k =
/// 0;`, the for's init becoming `k = 0`), and the loop body's `r = r + 1;`
/// becomes `case 5: r = r + 1;` after a fall-through annotation: entering
/// at case 5 skips the init. The twin's stand-in `case 5:` arm goes.
void labelInLoop(ASTContext &ctx, clang::FunctionDecl *fn) {
  Writer w(ctx, fn);
  clang::SwitchStmt *sw = firstSwitch(fn);
  dropArm(ctx, sw, 5);
  clang::ForStmt *loop = nullptr;
  for (clang::Stmt *stmt : statementsOf(fn))
    if (auto *candidate = llvm::dyn_cast<clang::ForStmt>(stmt))
      loop = candidate;
  if (!loop)
    llvm::report_fatal_error("no for statement in 'case_in_loop_break'");
  auto *init = llvm::cast<clang::DeclStmt>(loop->getInit());
  auto *k = llvm::cast<clang::VarDecl>(init->getSingleDecl());
  clang::Expr *zero = k->getInit();
  loop->setInit(w.assign(k, zero, {}));
  k->setInit(intLiteral(ctx, 0));
  auto *block = llvm::cast<clang::CompoundStmt>(loop->getBody());
  std::vector<clang::Stmt *> items(block->body_begin(), block->body_end() - 1);
  appendLabelled(w, items, 5, block->body_back(), true);
  loop->setBody(compound(ctx, items));
  auto *body = llvm::cast<clang::CompoundStmt>(fn->getBody());
  std::vector<clang::Stmt *> top;
  for (clang::Stmt *stmt : body->body()) {
    if (stmt == sw)
      top.push_back(init);
    top.push_back(stmt);
  }
  fn->setBody(compound(ctx, top));
  rebody(sw, sw->getBody());
}

/// switch-dispatch.c: Duff's copy loop, labels in both arms of an if,
/// label-only switch bodies, a label inside a block after statements the
/// dispatch jumps past, and a label inside a for body.
void dispatchShapes(ASTContext &ctx) {
  sinkDuffLabels(ctx, "duff_copy");
  clang::FunctionDecl *caseInIf = findFunction(ctx, "case_in_if");
  Writer w(ctx, caseInIf);
  labelsInIfArms(w, caseInIf);
  labelOnlyBodies(ctx, findFunction(ctx, "noncompound"));
  labelInBlock(findFunction(ctx, "dead_prefix"));
  labelInLoop(ctx, findFunction(ctx, "case_in_loop_break"));
}

/// switch-fallthrough-ladder.c: sparse's stand-in `case 999:` section is
/// the original's `default:` in the MIDDLE of the body, and both sparse's
/// and no_default's trailing stand-in `break; default: break;` go
/// (no_default has no default at all).
void ladderDefaults(const ASTContext &ctx) {
  for (llvm::StringRef name : {"sparse", "no_default"}) {
    clang::SwitchStmt *sw = firstSwitch(findFunction(ctx, name));
    auto *body = llvm::cast<clang::CompoundStmt>(sw->getBody());
    std::vector<clang::Stmt *> items(body->body_begin(), body->body_end());
    if (!llvm::isa<clang::DefaultStmt>(items.back()))
      llvm::report_fatal_error("the twin's switch does not end in default");
    items.pop_back();
    // The twin closes the section before its stand-in with `break;`.
    if (llvm::isa<clang::BreakStmt>(items.back()))
      items.pop_back();
    for (clang::Stmt *&item : items)
      if (auto *label = llvm::dyn_cast<clang::CaseStmt>(item);
          label && label->getLHS()->EvaluateKnownConstInt(ctx) == 999)
        item = new (ctx) clang::DefaultStmt({}, {}, label->getSubStmt());
    rebody(sw, compound(ctx, items));
  }
}

//===----------------------------------------------------------------------===//
// goto shapes (goto.c, stmt-expr.c)
//===----------------------------------------------------------------------===//

/// In `block`, the twin's `do { s1; ...; sk; } while (c);` becomes the
/// original's backward goto: `label: s1; ...; sk; if (c) goto label;`.
clang::CompoundStmt *backwardGoto(Writer &w, clang::CompoundStmt *block,
                                  llvm::StringRef label) {
  std::vector<clang::Stmt *> items;
  bool found = false;
  for (clang::Stmt *stmt : block->body()) {
    auto *loop = llvm::dyn_cast<clang::DoStmt>(stmt);
    if (!loop || found) {
      items.push_back(stmt);
      continue;
    }
    found = true;
    auto *body = llvm::cast<clang::CompoundStmt>(loop->getBody());
    items.push_back(w.labelStmt(label, body->body_front(), {}));
    items.insert(items.end(), body->body_begin() + 1, body->body_end());
    items.push_back(w.ifStmt(loop->getCond(), w.gotoStmt(label, {}), {}));
  }
  if (!found)
    llvm::report_fatal_error("no do-while to turn into a backward goto");
  return compound(w.context(), items);
}

/// into_loop (goto.c, Import/C goto.c): `goto inside;` ahead of the while,
/// whose body's first statement takes the label.
void jumpIntoLoop(ASTContext &ctx) {
  clang::FunctionDecl *fn = findFunction(ctx, "into_loop");
  Writer w(ctx, fn);
  auto *body = llvm::cast<clang::CompoundStmt>(fn->getBody());
  std::vector<clang::Stmt *> items;
  for (clang::Stmt *stmt : body->body()) {
    if (auto *loop = llvm::dyn_cast<clang::WhileStmt>(stmt)) {
      items.push_back(w.gotoStmt("inside", {}));
      auto *inner = llvm::cast<clang::CompoundStmt>(loop->getBody());
      std::vector<clang::Stmt *> loopItems(inner->body_begin(),
                                           inner->body_end());
      loopItems.front() = w.labelStmt("inside", loopItems.front(), {});
      loop->setBody(compound(ctx, loopItems));
    }
    items.push_back(stmt);
  }
  fn->setBody(compound(ctx, items));
}

/// Import/C goto.c: the two backward gotos and the jump into a while body.
void importGotoShapes(ASTContext &ctx) {
  for (const auto &[name, label] :
       {std::pair<llvm::StringRef, llvm::StringRef>{"backward", "top"},
        {"fallthrough_label", "middle"}}) {
    clang::FunctionDecl *fn = findFunction(ctx, name);
    Writer w(ctx, fn);
    fn->setBody(
        backwardGoto(w, llvm::cast<clang::CompoundStmt>(fn->getBody()), label));
  }
  jumpIntoLoop(ctx);
}

/// goto.c and stmt-expr.c: the backward gotos, the jump into a while body,
/// and the label chain with two labels no goto names.
void gotoShapes(ASTContext &ctx) {
  {
    clang::FunctionDecl *fn = findFunction(ctx, "backward_loop");
    Writer w(ctx, fn);
    fn->setBody(
        backwardGoto(w, llvm::cast<clang::CompoundStmt>(fn->getBody()), "top"));
  }
  jumpIntoLoop(ctx);
  {
    // chained_labels: `start: goto next; success: return 42; next: foo:
    // goto success;`.
    clang::FunctionDecl *fn = findFunction(ctx, "chained_labels");
    Writer w(ctx, fn);
    clang::Stmt *start = w.labelStmt("start", w.gotoStmt("next", {}), {});
    clang::Stmt *success = w.labelStmt("success", w.returnValue(42, 1), {});
    clang::Stmt *foo = w.labelStmt("foo", w.gotoStmt("success", {}), {});
    w.finish({start, success, w.labelStmt("next", foo, {})});
  }
}

/// stmt-expr.c label_loop: inside the statement expression, the twin's
/// do-while becomes `again: ...; if (n > 0) goto again;`.
void stmtExprBackwardGoto(ASTContext &ctx, llvm::StringRef fnName) {
  clang::FunctionDecl *fn = findFunction(ctx, fnName);
  Writer w(ctx, fn);
  for (clang::Stmt *stmt : statementsOf(fn))
    if (auto *expr = llvm::dyn_cast<clang::StmtExpr>(stmt)) {
      expr->setSubStmt(backwardGoto(w, expr->getSubStmt(), "again"));
      return;
    }
  llvm::report_fatal_error(llvm::Twine("no statement expression in '") +
                           fnName + "'");
}

void stmtExprGoto(ASTContext &ctx) { stmtExprBackwardGoto(ctx, "label_loop"); }

/// Import/C stmt-expr.c: the backward goto inside `label_in_stmtexpr`'s
/// statement expression, and `dead_if_live_label`'s jump into the arm of an
/// `if (0)`: the twin's `if (i > 2) return i * 77;` -- what the jump runs --
/// becomes `if (i > 2) goto lab;` with `lab:` on the arm's first statement,
/// and the arm's condition, which the twin cannot spell as a constant (its arm
/// would be dead code there), becomes the original's `0`.
void importStmtExprGoto(ASTContext &ctx) {
  stmtExprBackwardGoto(ctx, "label_in_stmtexpr");
  clang::FunctionDecl *fn = findFunction(ctx, "dead_if_live_label");
  Writer w(ctx, fn);
  std::vector<clang::IfStmt *> ifs;
  for (clang::Stmt *stmt :
       llvm::cast<clang::CompoundStmt>(fn->getBody())->body())
    if (auto *branch = llvm::dyn_cast<clang::IfStmt>(stmt))
      ifs.push_back(branch);
  if (ifs.size() != 2)
    llvm::report_fatal_error("'dead_if_live_label' is not two ifs");
  auto *arm = llvm::cast<clang::CompoundStmt>(ifs[0]->getThen());
  std::vector<clang::Stmt *> items(arm->body_begin(), arm->body_end());
  items.front() = w.labelStmt("lab", items.front(), {});
  ifs[0]->setThen(compound(ctx, items));
  ifs[0]->setCond(intLiteral(ctx, 0, ifs[0]->getCond()->getBeginLoc()));
  ifs[1]->setThen(w.gotoStmt("lab", {}));
}

//===----------------------------------------------------------------------===//
// Unscoped enums (cpp-namespace-enums.cpp, cpp-enum-*.cpp)
//===----------------------------------------------------------------------===//

/// The enum whose qualified name is `name`, anywhere in the unit.
clang::EnumDecl *findEnum(const clang::DeclContext *dc, llvm::StringRef name) {
  for (clang::Decl *decl : dc->decls()) {
    if (auto *found = llvm::dyn_cast<clang::EnumDecl>(decl);
        found && found->getQualifiedNameAsString() == name)
      return found;
    if (const auto *inner = llvm::dyn_cast<clang::DeclContext>(decl);
        inner && (llvm::isa<clang::NamespaceDecl>(decl) ||
                  llvm::isa<clang::LinkageSpecDecl>(decl)))
      if (clang::EnumDecl *nested = findEnum(inner, name))
        return nested;
  }
  return nullptr;
}

/// Makes `decl` unscoped and returns its promotion type. With `fixed` false
/// the original names no underlying type, so the enum's integer type is the
/// one Sema picks (C++: `unsigned int` for non-negative enumerators that
/// fit, promoting to `int`) and the enumerators' values carry its
/// signedness.
clang::QualType makeUnscoped(const ASTContext &ctx, clang::EnumDecl *decl,
                             bool fixed) {
  decl->setScoped(false);
  decl->setScopedUsingClassTag(false);
  clang::QualType promoted;
  if (fixed) {
    clang::QualType underlying = decl->getIntegerType();
    promoted = ctx.isPromotableIntegerType(underlying)
                   ? ctx.getPromotedIntegerType(underlying)
                   : underlying;
  } else {
    unsigned width = ctx.getIntWidth(ctx.UnsignedIntTy);
    if (decl->getNumNegativeBits() != 0 || decl->getNumPositiveBits() > width)
      llvm::report_fatal_error("only a non-negative int-sized enum is unfixed");
    decl->setFixed(false);
    decl->setIntegerType(ctx.UnsignedIntTy);
    promoted =
        decl->getNumPositiveBits() == width ? ctx.UnsignedIntTy : ctx.IntTy;
    for (clang::EnumConstantDecl *constant : decl->enumerators()) {
      llvm::APSInt value = constant->getInitVal().extOrTrunc(width);
      value.setIsUnsigned(true);
      constant->setInitVal(ctx, value);
    }
  }
  decl->setPromotionType(promoted);
  return promoted;
}

/// `E::K` (or `ns::E::K`) naming an enumerator of `decl` becomes `K` (or
/// `ns::K`); null when `expr` is no such reference.
clang::Expr *unqualifiedEnumerator(ASTContext &ctx, const clang::EnumDecl *decl,
                                   clang::Stmt *expr) {
  auto *use = llvm::dyn_cast_or_null<clang::DeclRefExpr>(expr);
  if (!use || !use->hasQualifier())
    return nullptr;
  if (const auto *constant =
          llvm::dyn_cast<clang::EnumConstantDecl>(use->getDecl());
      !constant || constant->getDeclContext() != decl)
    return nullptr;
  clang::NestedNameSpecifierLoc qualifier;
  if (clang::NestedNameSpecifier *outer = use->getQualifier()->getPrefix()) {
    clang::NestedNameSpecifierLocBuilder builder;
    builder.MakeTrivial(ctx, outer, clang::SourceRange());
    qualifier = builder.getWithLocInContext(ctx);
  }
  return clang::DeclRefExpr::Create(
      ctx, qualifier, clang::SourceLocation(), use->getDecl(),
      /*RefersToEnclosingVariableOrCapture=*/false, clang::SourceLocation(),
      use->getType(), use->getValueKind());
}

/// `std::to_underlying(e)` over a value of `enumType` -- the twin's
/// spelling of the conversion -- becomes the original's C-style cast
/// `(int)e` to the same type; null when `expr` is no such call.
clang::Expr *castInsteadOfToUnderlying(const ASTContext &ctx,
                                       clang::QualType enumType,
                                       clang::Stmt *expr) {
  auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(expr);
  if (!call || call->getNumArgs() != 1)
    return nullptr;
  if (const auto *callee =
          llvm::dyn_cast_or_null<clang::FunctionDecl>(call->getCalleeDecl());
      !callee || !callee->isInStdNamespace() || !callee->getIdentifier() ||
      callee->getName() != "to_underlying" ||
      !ctx.hasSameUnqualifiedType(call->getArg(0)->getType(), enumType))
    return nullptr;
  // Sema converts an unscoped enum operand of a C-style cast by its
  // integral conversion first; the cast itself is then a no-op.
  clang::QualType target = call->getType().getCanonicalType();
  return clang::CStyleCastExpr::Create(
      ctx, target, clang::VK_PRValue, clang::CK_NoOp,
      implicitCast(ctx, target, clang::CK_IntegralCast, call->getArg(0)),
      /*BasePath=*/nullptr, clang::FPOptionsOverride(),
      ctx.getTrivialTypeSourceInfo(target), clang::SourceLocation(),
      clang::SourceLocation());
}

/// Each comparison or arithmetic operand of `enumType` in `binary` is
/// converted to `promoted`, as an unscoped enum's integral promotion is.
void promoteEnumOperands(const ASTContext &ctx, clang::BinaryOperator *binary,
                         clang::QualType enumType, clang::QualType promoted) {
  if (binary->isAssignmentOp() || binary->isCommaOp())
    return;
  if (ctx.hasSameUnqualifiedType(binary->getLHS()->getType(), enumType))
    binary->setLHS(
        implicitCast(ctx, promoted, clang::CK_IntegralCast, binary->getLHS()));
  if (ctx.hasSameUnqualifiedType(binary->getRHS()->getType(), enumType))
    binary->setRHS(
        implicitCast(ctx, promoted, clang::CK_IntegralCast, binary->getRHS()));
}

/// One child of `parent` under unscopeEnum: an enumerator reference of
/// `decl` loses its enum qualifier; with `cCasts`, a `std::to_underlying`
/// of the enum becomes the original's C-style cast.
void unscopeUse(ASTContext &ctx, const clang::EnumDecl *decl, bool cCasts,
                clang::Stmt *parent, clang::Stmt *&child) {
  if (clang::Expr *bare = unqualifiedEnumerator(ctx, decl, child)) {
    child = bare;
    return;
  }
  if (!cCasts)
    return;
  clang::Expr *cast =
      castInsteadOfToUnderlying(ctx, ctx.getEnumType(decl), child);
  if (!cast)
    return;
  child = cast;
  // A temporary materialized from the call (a forwarded print argument)
  // now holds the cast's type.
  if (auto *temporary = llvm::dyn_cast<clang::MaterializeTemporaryExpr>(parent))
    temporary->setType(cast->getType());
}

/// The twin's `enum class <name>` becomes the original's unscoped `enum
/// <name>`: the declaration (makeUnscoped), every enumerator reference
/// (`E::K` becomes `K`, `ns::E::K` becomes `ns::K`), every
/// `std::to_underlying(e)` where the original wrote `(int)e` (`cCasts`:
/// the twin's to_underlying stands for the original's C-style cast), and
/// every comparison
/// or arithmetic operand of the enum's type, which an unscoped enum's
/// integral promotion converts to its promotion type as Sema does.
void unscopeEnum(ASTContext &ctx, llvm::StringRef name, bool fixed,
                 bool cCasts) {
  clang::EnumDecl *decl = findEnum(ctx.getTranslationUnitDecl(), name);
  if (!decl)
    llvm::report_fatal_error(llvm::Twine("no enum '") + name + "'");
  clang::QualType promoted = makeUnscoped(ctx, decl, fixed);
  clang::QualType enumType = ctx.getEnumType(decl);
  for (clang::Decl *top : ctx.getTranslationUnitDecl()->decls()) {
    const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(top);
    if (!fn || !fn->doesThisDeclarationHaveABody())
      continue;
    for (clang::Stmt *stmt : statementsOf(fn)) {
      if (auto *binary = llvm::dyn_cast<clang::BinaryOperator>(stmt))
        promoteEnumOperands(ctx, binary, enumType, promoted);
      for (clang::Stmt *&child : stmt->children())
        unscopeUse(ctx, decl, cCasts, stmt, child);
    }
  }
}

/// cpp-namespace-enums.cpp: the seven enums of the prefix ladder.
void namespaceEnums(ASTContext &ctx) {
  for (llvm::StringRef name :
       {"Color", "ns::Color", "a::b::Depth", "(anonymous namespace)::Hidden",
        "cfgns::Cfg", "p::E", "q::E"})
    unscopeEnum(ctx, name, /*fixed=*/false, /*cCasts=*/true);
}

/// cpp-enum-branchy.cpp: Mode, beside the scoped Align.
void branchyMode(ASTContext &ctx) {
  unscopeEnum(ctx, "Mode", /*fixed=*/false, /*cCasts=*/true);
}

/// cpp-enum-narrow-underlying.cpp: PT and SB, unscoped with narrow fixed
/// underlying types.
void narrowEnums(ASTContext &ctx) {
  unscopeEnum(ctx, "PT", /*fixed=*/true, /*cCasts=*/false);
  unscopeEnum(ctx, "SB", /*fixed=*/true, /*cCasts=*/false);
}

/// cpp-enum-u32-fixed-underlying.cpp: Un, beside the scoped Big and Sg.
void unscopedU32(ASTContext &ctx) {
  unscopeEnum(ctx, "Un", /*fixed=*/true, /*cCasts=*/false);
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
      {"scale-chain", false, nullptr, {}, false, nullptr, scaleChain},
      {"ladder-defaults", false, nullptr, {}, false, ladderDefaults},
      {"shadowed-loop-locals", false, nullptr, {}, false, shadowedLoopLocals},
      {"shadowed-derived-members",
       false,
       nullptr,
       {},
       false,
       shadowedDerivedMembers},
      {"hidden-der-tag", false, nullptr, {}, false, hiddenDerTag},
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
      {"dispatch-shapes", false, nullptr, {}, false, nullptr, dispatchShapes},
      {"goto-shapes", false, nullptr, {}, false, nullptr, gotoShapes},
      {"import-stmt-expr-goto",
       false,
       nullptr,
       {},
       false,
       nullptr,
       importStmtExprGoto},
      {"import-goto-shapes",
       false,
       nullptr,
       {},
       false,
       nullptr,
       importGotoShapes},
      {"namespace-enums", false, nullptr, {}, false, nullptr, namespaceEnums},
      {"branchy-mode", false, nullptr, {}, false, nullptr, branchyMode},
      {"narrow-enums", false, nullptr, {}, false, nullptr, narrowEnums},
      {"unscoped-u32", false, nullptr, {}, false, nullptr, unscopedU32},
      {"stmt-expr-goto", false, nullptr, {}, false, nullptr, stmtExprGoto},
      {"dead-binding-duff",
       false,
       nullptr,
       {},
       false,
       nullptr,
       deadBindingDuff},
      {"mutable-sink", false, nullptr, {}, false, mutableSink},
      {"mutable-subset-probe", false, nullptr, {}, false, mutableSubsetProbe},
      {"unaccessed-mutable", false, nullptr, {}, false, unaccessedMutable},
      {"unaccessed-mutable-refused",
       false,
       nullptr,
       {},
       false,
       unaccessedMutableRefused},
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
