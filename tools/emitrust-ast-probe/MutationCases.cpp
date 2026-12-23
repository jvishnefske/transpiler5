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
#include "ProbeWriter.h"

#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/Stmt.h"
#include "llvm/Support/raw_ostream.h"

#include <initializer_list>
#include <vector>

namespace emitrust_probe {
namespace {

using clang::ASTContext;

/// Gives `var` the type `type`, as if it had been declared with it: the
/// declaration and every reference to it in `fn` change, and nothing else
/// does (a read keeps its LValueToRValue cast to the unqualified type,
/// which is what Sema builds for the qualified spelling too).
void retype(const ASTContext &ctx, const clang::FunctionDecl *fn,
            clang::VarDecl *var, clang::QualType type) {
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
void decayAddressOf(const ASTContext &ctx, clang::CastExpr *cast) {
  const auto *addressOf = llvm::cast<clang::UnaryOperator>(cast->getSubExpr());
  clang::Expr *designator = addressOf->getSubExpr();
  cast->setSubExpr(implicitCast(ctx, addressOf->getType(),
                                clang::CK_FunctionToPointerDecay, designator));
}

/// The cast over the first `&<function>` in `fn`.
clang::CastExpr *castOverFunctionAddress(const clang::FunctionDecl *fn) {
  for (clang::Stmt *stmt : statementsOf(fn))
    if (auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(stmt))
      if (const auto *unary =
              llvm::dyn_cast<clang::UnaryOperator>(cast->getSubExpr());
          unary && unary->getOpcode() == clang::UO_AddrOf &&
          unary->getSubExpr()->getType()->isFunctionType())
        return cast;
  llvm::report_fatal_error("no cast over a function address");
}

/// Rebuilds `fn`'s type from its parameters' types, as Sema writes the
/// declared parameter types into the function type (qualifiers included;
/// only the canonical type drops them), and retypes every call's callee.
void syncFunctionType(const ASTContext &ctx, clang::FunctionDecl *fn) {
  const auto *proto = fn->getType()->castAs<clang::FunctionProtoType>();
  std::vector<clang::QualType> params;
  for (const clang::ParmVarDecl *param : fn->parameters())
    params.push_back(param->getType());
  clang::QualType fnType = ctx.getFunctionType(proto->getReturnType(), params,
                                               proto->getExtProtoInfo());
  fn->setType(fnType);
  for (clang::Decl *decl : ctx.getTranslationUnitDecl()->decls()) {
    const auto *caller = llvm::dyn_cast<clang::FunctionDecl>(decl);
    if (!caller || !caller->doesThisDeclarationHaveABody())
      continue;
    for (clang::Stmt *stmt : statementsOf(caller))
      if (auto *call = llvm::dyn_cast<clang::CallExpr>(stmt);
          call && call->getDirectCallee() == fn) {
        auto *decay = llvm::cast<clang::ImplicitCastExpr>(call->getCallee());
        decay->setType(ctx.getPointerType(fnType));
        llvm::cast<clang::DeclRefExpr>(decay->getSubExpr())->setType(fnType);
      }
  }
}

/// qualifiers.c: `const int *p` and `const int *a` become
/// `const int *restrict p` / `const int *restrict a`, in the function types
/// too.
void restrictParams(const ASTContext &ctx) {
  for (const auto &[fnName, paramName] :
       {std::pair<llvm::StringRef, llvm::StringRef>{"deref_restrict", "p"},
        {"sum_restrict", "a"}}) {
    clang::FunctionDecl *fn = findFunction(ctx, fnName);
    clang::VarDecl *param = findVar(fn, paramName);
    retype(ctx, fn, param, param->getType().withRestrict());
    syncFunctionType(ctx, fn);
  }
}

/// array-params.c: `const int a[4]` and `int a[1]` become
/// `const int a[static 4]` / `int a[static 1]`; both still decay.
void staticArrayParams(const ASTContext &ctx) {
  for (llvm::StringRef fnName : {"head4", "bump"}) {
    const clang::FunctionDecl *fn = findFunction(ctx, fnName);
    clang::VarDecl *param = findVar(fn, "a");
    const auto *array = llvm::cast<clang::ConstantArrayType>(ctx.getAsArrayType(
        llvm::cast<clang::ParmVarDecl>(param)->getOriginalType()));
    clang::QualType withStatic =
        ctx.getConstantArrayType(array->getElementType(), array->getSize(),
                                 nullptr, clang::ArraySizeModifier::Static, 0);
    retype(ctx, fn, param, ctx.getDecayedType(withStatic));
    // As written: the declarator's array type, which the parameter's type
    // decays from.
    param->setTypeSourceInfo(ctx.getTrivialTypeSourceInfo(withStatic));
  }
}

/// qualifiers-invalid.c volatile-local.c: `int x` becomes `volatile int x`.
void volatileLocal(const ASTContext &ctx) {
  const clang::FunctionDecl *fn = findFunction(ctx, "main");
  clang::VarDecl *var = findVar(fn, "x");
  retype(ctx, fn, var, var->getType().withVolatile());
}

/// qualifiers-invalid.c volatile-pointer-itself.c: `int *p` becomes
/// `int *volatile p`.
void volatilePointer(const ASTContext &ctx) {
  const clang::FunctionDecl *fn = findFunction(ctx, "main");
  clang::VarDecl *var = findVar(fn, "p");
  retype(ctx, fn, var, var->getType().withVolatile());
}

/// conditional.c: `return c ? d : 3;` becomes `return c ? (d ? 1 : 2) : 3;`
/// -- the read of `d` turns into the condition of a parenthesized inner
/// conditional.
void nestedConditional(const ASTContext &ctx) {
  const clang::FunctionDecl *fn = findFunction(ctx, "nested");
  for (clang::Stmt *stmt : statementsOf(fn)) {
    auto *ret = llvm::dyn_cast<clang::ReturnStmt>(stmt);
    if (!ret)
      continue;
    const auto *outer =
        llvm::cast<clang::ConditionalOperator>(ret->getRetValue());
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
void decayReturn(const ASTContext &ctx) {
  decayAddressOf(ctx, castOverFunctionAddress(findFunction(ctx, "decay")));
}

/// fnptr-void-local.c: `void *fp = &forty_two;` in `call_attr` becomes
/// `void *fp = forty_two;`.
void decayInit(const ASTContext &ctx) {
  decayAddressOf(ctx, castOverFunctionAddress(findFunction(ctx, "call_attr")));
}

/// Wraps `leaf` in `depth` pairs of parentheses wherever it hangs in `tree`
/// (under a cast or directly in a brace list, both forms of the list).
/// Implicit casts stay outside the parentheses, which is where Sema puts
/// them for a parenthesized operand.
/// Replaces `leaf` with `expr` among the inits of `list`; false if `leaf`
/// is not one of them.
bool replaceInit(clang::InitListExpr *list, const clang::Expr *leaf,
                 clang::Expr *expr) {
  for (unsigned i = 0; i < list->getNumInits(); ++i)
    if (list->getInit(i) == leaf) {
      list->setInit(i, expr);
      return true;
    }
  return false;
}

void parenthesize(const ASTContext &ctx, clang::Stmt *tree, clang::Expr *leaf,
                  unsigned depth) {
  clang::Expr *expr = leaf;
  for (unsigned i = 0; i < depth; ++i)
    expr = new (ctx)
        clang::ParenExpr(leaf->getBeginLoc(), leaf->getEndLoc(), expr);
  std::vector<clang::Stmt *> nodes;
  collect(tree, nodes);
  for (clang::Stmt *node : nodes) {
    if (auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(node);
        cast && cast->getSubExpr() == leaf) {
      cast->setSubExpr(expr);
      return;
    }
    auto *list = llvm::dyn_cast<clang::InitListExpr>(node);
    if (list && replaceInit(list, leaf, expr)) {
      if (clang::InitListExpr *syntactic = list->getSyntacticForm())
        replaceInit(syntactic, leaf, expr);
      return;
    }
  }
  llvm::report_fatal_error("parenthesize: operand not found");
}

/// The first integer literal of value `value` in `tree`, in pre-order.
clang::Expr *literalOf(clang::Stmt *tree, uint64_t value) {
  std::vector<clang::Stmt *> nodes;
  collect(tree, nodes);
  for (clang::Stmt *node : nodes)
    if (auto *literal = llvm::dyn_cast<clang::IntegerLiteral>(node);
        literal && literal->getValue() == value)
      return literal;
  llvm::report_fatal_error("no such literal");
}

/// The first reference to a variable named `name` in `tree`.
clang::Expr *referenceTo(clang::Stmt *tree, llvm::StringRef name) {
  std::vector<clang::Stmt *> nodes;
  collect(tree, nodes);
  for (clang::Stmt *node : nodes)
    if (auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(node);
        ref && ref->getDecl()->getName() == name)
      return ref;
  llvm::report_fatal_error("no such reference");
}

/// byte-region-init.c: `{3, ls, ...}` in lu2 becomes `{3, (ls), ...}` and
/// `{1, 2, {3, 4}}` in ls3 becomes `{(1), (2), {(((3))), 4}}`.
void parenValuesLocal(const ASTContext &ctx) {
  clang::Expr *lu2 = findVar(findFunction(ctx, "elements"), "lu2")->getInit();
  parenthesize(ctx, lu2, referenceTo(lu2, "ls"), 1);
  clang::Expr *ls3 = findVar(findFunction(ctx, "literals"), "ls3")->getInit();
  parenthesize(ctx, ls3, literalOf(ls3, 1), 1);
  parenthesize(ctx, ls3, literalOf(ls3, 2), 1);
  parenthesize(ctx, ls3, literalOf(ls3, 3), 3);
}

/// byte-region-init.c: `struct S z = x;` in copies becomes
/// `struct S z = (struct S)x;`, a NoOp C-style cast over the read.
void identityCastLocal(const ASTContext &ctx) {
  clang::VarDecl *z = findVar(findFunction(ctx, "copies"), "z");
  auto *read = llvm::cast<clang::ImplicitCastExpr>(z->getInit());
  read->setIsPartOfExplicitCast(true);
  clang::SourceLocation loc = read->getBeginLoc();
  z->setInit(clang::CStyleCastExpr::Create(
      ctx, read->getType(), clang::VK_PRValue, clang::CK_NoOp, read,
      /*BasePath=*/nullptr, clang::FPOptionsOverride(),
      ctx.getTrivialTypeSourceInfo(read->getType(), loc), loc, loc));
}

/// char-constants-invalid.c multichar.c: `return 'a';` becomes
/// `return 'ab';`. Clang gives a multi-character constant the value of its
/// bytes packed big-endian into an int, 'a' * 256 + 'b'.
void multiCharConstant(const ASTContext &ctx) {
  for (clang::Stmt *stmt : statementsOf(findFunction(ctx, "main")))
    if (auto *literal = llvm::dyn_cast<clang::CharacterLiteral>(stmt)) {
      literal->setValue('a' * 256 + 'b');
      return;
    }
  llvm::report_fatal_error("no character constant in 'main'");
}

/// bool-to-floating.c promoted: `return (int)b * 2.5;` becomes
/// `return b * 2.5;` -- the explicit `(int)` turns into the implicit
/// IntegralCast that the usual arithmetic conversions insert for `_Bool`.
void implicitBoolPromotion(const ASTContext &ctx) {
  for (clang::Stmt *stmt : statementsOf(findFunction(ctx, "promoted"))) {
    const auto *product = llvm::dyn_cast<clang::BinaryOperator>(stmt);
    if (!product || product->getOpcode() != clang::BO_Mul)
      continue;
    auto *toFloating = llvm::cast<clang::ImplicitCastExpr>(product->getLHS());
    auto *explicitCast =
        llvm::cast<clang::CStyleCastExpr>(toFloating->getSubExpr());
    auto *read =
        llvm::cast<clang::ImplicitCastExpr>(explicitCast->getSubExpr());
    read->setIsPartOfExplicitCast(false);
    toFloating->setSubExpr(implicitCast(ctx, explicitCast->getType(),
                                        clang::CK_IntegralCast, read));
    return;
  }
  llvm::report_fatal_error("no product in 'promoted'");
}

/// EndToEnd bool-to-floating.c main: `(int)t * 2.5` and `1.0 + (int)t`
/// become `t * 2.5` and `1.0 + t`, each explicit `(int)` the implicit
/// IntegralCast the usual arithmetic conversions insert for `_Bool`.
void implicitBoolArithmetic(const ASTContext &ctx) {
  unsigned changed = 0;
  for (clang::Stmt *stmt : statementsOf(findFunction(ctx, "main"))) {
    const auto *arith = llvm::dyn_cast<clang::BinaryOperator>(stmt);
    if (!arith || (!arith->isAdditiveOp() && !arith->isMultiplicativeOp()))
      continue;
    for (clang::Expr *operand : {arith->getLHS(), arith->getRHS()}) {
      auto *toFloating = llvm::dyn_cast<clang::ImplicitCastExpr>(operand);
      auto *explicitCast =
          toFloating
              ? llvm::dyn_cast<clang::CStyleCastExpr>(toFloating->getSubExpr())
              : nullptr;
      if (!explicitCast ||
          !explicitCast->getSubExpr()->getType()->isBooleanType())
        continue;
      auto *read =
          llvm::cast<clang::ImplicitCastExpr>(explicitCast->getSubExpr());
      read->setIsPartOfExplicitCast(false);
      toFloating->setSubExpr(implicitCast(ctx, explicitCast->getType(),
                                          clang::CK_IntegralCast, read));
      ++changed;
    }
  }
  if (changed != 2)
    llvm::report_fatal_error("expected two (int) casts of a _Bool in 'main'");
}

/// EndToEnd fnptr-void-local.c main: the second holder's `&times7` becomes
/// the decayed `times7`.
void decayHolder(const ASTContext &ctx) {
  clang::VarDecl *holder = findVar(findFunction(ctx, "main"), "fp2");
  auto *toVoid = llvm::cast<clang::ImplicitCastExpr>(holder->getInit());
  decayAddressOf(ctx, toVoid);
}

/// Replaces the first string literal in `fn` (a format string, decayed to
/// a pointer) with an ordinary literal of `text`.
void replaceFormat(const ASTContext &ctx, const clang::FunctionDecl *fn,
                   llvm::StringRef text) {
  for (clang::Stmt *stmt : statementsOf(fn))
    if (auto *decay = llvm::dyn_cast<clang::ImplicitCastExpr>(stmt);
        decay && llvm::isa<clang::StringLiteral>(decay->getSubExpr())) {
      clang::SourceLocation loc = decay->getSubExpr()->getBeginLoc();
      clang::QualType type = ctx.getConstantArrayType(
          ctx.CharTy, llvm::APInt(32, text.size() + 1), nullptr,
          clang::ArraySizeModifier::Normal, 0);
      decay->setSubExpr(clang::StringLiteral::Create(
          ctx, text, clang::StringLiteralKind::Ordinary, /*Pascal=*/false, type,
          loc));
      return;
    }
  llvm::report_fatal_error("no string literal");
}

/// printf-extended-invalid.c long-double.c: `"%d\n"` becomes `"%Ld\n"`.
void printfLengthL(const ASTContext &ctx) {
  replaceFormat(ctx, findFunction(ctx, "main"), "%Ld\n");
}

/// stdin-scan-invalid/count-extra.c: `"%d %d"` becomes `"%d"`, one
/// conversion for two arguments.
void scanfCountExtra(const ASTContext &ctx) {
  replaceFormat(ctx, findFunction(ctx, "main"), "%d");
}

/// qualifiers.c cast_qualifiers: `int *mp = &x;` becomes
/// `int *mp = (int *)cp;`, the qualification-dropping cast back from the
/// `const int *` view of the same variable.
void castAwayConst(const ASTContext &ctx) {
  const clang::FunctionDecl *fn = findFunction(ctx, "cast_qualifiers");
  clang::VarDecl *mp = findVar(fn, "mp");
  clang::SourceLocation loc = mp->getInit()->getBeginLoc();
  auto *read =
      llvm::cast<clang::ImplicitCastExpr>(readVar(ctx, findVar(fn, "cp"), loc));
  read->setIsPartOfExplicitCast(true);
  mp->setInit(clang::CStyleCastExpr::Create(
      ctx, mp->getType(), clang::VK_PRValue, clang::CK_NoOp, read,
      /*BasePath=*/nullptr, clang::FPOptionsOverride(),
      ctx.getTrivialTypeSourceInfo(mp->getType(), loc), loc, loc));
}

/// EndToEnd qualifiers.c: both qualifier changes of the importer test, in
/// the program the EndToEnd test runs.
void qualifiersProgram(const ASTContext &ctx) {
  restrictParams(ctx);
  castAwayConst(ctx);
}

/// Declares `char <name>[<size>];` -- a variable-length array nothing
/// references -- as the first statement of `fn`'s body.
void prependDeadVla(clang::ASTContext &ctx, clang::FunctionDecl *fn,
                    llvm::StringRef name, clang::Expr *size) {
  auto *body = llvm::cast<clang::CompoundStmt>(fn->getBody());
  clang::SourceLocation loc = body->getLBracLoc();
  clang::QualType type = ctx.getVariableArrayType(
      ctx.CharTy, size, clang::ArraySizeModifier::Normal, 0);
  auto *var = clang::VarDecl::Create(ctx, fn, loc, loc, &ctx.Idents.get(name),
                                     type, ctx.getTrivialTypeSourceInfo(type),
                                     clang::SC_None);
  fn->addDecl(var);
  std::vector<clang::Stmt *> stmts{
      new (ctx) clang::DeclStmt(clang::DeclGroupRef(var), loc, loc)};
  stmts.insert(stmts.end(), body->body_begin(), body->body_end());
  fn->setBody(compound(ctx, stmts, loc));
}

/// vla-dead-elision.c: `char test[argc];` opens f1 and
/// `char scratch[(n + 1) * 2];` opens dead_compound, as in 00207.
/// vla-dead-elision.c f1 (00207): the backward jump into the arm of the
/// `if(0)`. The twin ends with `printf("boom!\n");` -- what the jump runs --
/// where 00207 wrote `goto label;`, and its `if(argc < 0)` arm -- a constant
/// condition would make the twin's arm dead code -- carries no label; the
/// change makes the condition 00207's `0`, puts `label:` on the arm and the
/// goto in place of the stand-in.
void gotoF1(clang::ASTContext &ctx) {
  clang::FunctionDecl *f1 = findFunction(ctx, "f1");
  Writer w(ctx, f1);
  auto *body = llvm::cast<clang::CompoundStmt>(f1->getBody());
  std::vector<clang::Stmt *> items(body->body_begin(), body->body_end());
  for (clang::Stmt *stmt : items)
    if (auto *branch = llvm::dyn_cast<clang::IfStmt>(stmt)) {
      branch->setThen(w.labelStmt("label", branch->getThen(),
                                  branch->getThen()->getBeginLoc()));
      branch->setCond(intLiteral(ctx, 0, branch->getCond()->getBeginLoc()));
      break;
    }
  items.back() = w.gotoStmt("label", items.back()->getBeginLoc());
  f1->setBody(compound(ctx, items, body->getLBracLoc()));
}

void deadVlas(clang::ASTContext &ctx) {
  gotoF1(ctx);
  clang::FunctionDecl *f1 = findFunction(ctx, "f1");
  clang::SourceLocation loc = f1->getBody()->getBeginLoc();
  prependDeadVla(ctx, f1, "test", readVar(ctx, f1->getParamDecl(0), loc));
  clang::FunctionDecl *compoundFn = findFunction(ctx, "dead_compound");
  loc = compoundFn->getBody()->getBeginLoc();
  clang::Expr *sum = clang::BinaryOperator::Create(
      ctx, readVar(ctx, compoundFn->getParamDecl(0), loc),
      intLiteral(ctx, 1, loc), clang::BO_Add, ctx.IntTy, clang::VK_PRValue,
      clang::OK_Ordinary, loc, clang::FPOptionsOverride());
  clang::Expr *product = clang::BinaryOperator::Create(
      ctx, new (ctx) clang::ParenExpr(loc, loc, sum), intLiteral(ctx, 2, loc),
      clang::BO_Mul, ctx.IntTy, clang::VK_PRValue, clang::OK_Ordinary, loc,
      clang::FPOptionsOverride());
  prependDeadVla(ctx, compoundFn, "scratch", product);
}

/// byte-view-array-invalid short-dest.c: `memcpy(raw, &x, sizeof(raw))`
/// becomes `memcpy(raw, &x, sizeof(x))`, copying all 8 bytes of x into
/// the 4-byte raw.
void oversizedCopy(const ASTContext &ctx) {
  const clang::FunctionDecl *fn = findFunction(ctx, "main");
  for (clang::Stmt *stmt : statementsOf(fn)) {
    auto *call = llvm::dyn_cast<clang::CallExpr>(stmt);
    if (const clang::FunctionDecl *callee =
            call ? call->getDirectCallee() : nullptr;
        !callee || callee->getName() != "memcpy")
      continue;
    auto *size = llvm::cast<clang::UnaryExprOrTypeTraitExpr>(call->getArg(2));
    clang::SourceLocation loc = size->getArgumentExpr()->getBeginLoc();
    size->setArgument(new (ctx) clang::ParenExpr(
        loc, loc, ref(ctx, findVar(fn, "x"), clang::VK_LValue, loc)));
    return;
  }
  llvm::report_fatal_error("no memcpy in 'main'");
}

/// strchr-cursor-bind.c count_for: the loop condition `strchr(s, c)`
/// becomes corpus 028's `s = strchr(s, c)` -- the assignment is the
/// condition, its value the stored pointer.
void assignInCondition(const ASTContext &ctx) {
  for (clang::Stmt *stmt : statementsOf(findFunction(ctx, "count_for"))) {
    auto *loop = llvm::dyn_cast<clang::ForStmt>(stmt);
    if (!loop)
      continue;
    auto *cursor = llvm::cast<clang::VarDecl>(
        llvm::cast<clang::DeclStmt>(loop->getInit())->getSingleDecl());
    clang::Expr *call = loop->getCond();
    clang::SourceLocation loc = call->getBeginLoc();
    loop->setCond(clang::BinaryOperator::Create(
        ctx, ref(ctx, cursor, clang::VK_LValue, loc),
        implicitCast(ctx, cursor->getType(), clang::CK_NoOp, call),
        clang::BO_Assign, cursor->getType(), clang::VK_PRValue,
        clang::OK_Ordinary, loc, clang::FPOptionsOverride()));
    return;
  }
  llvm::report_fatal_error("no for loop in 'count_for'");
}

/// fn-prototypes-local.c block-scope.c: the file-scope prototype
/// `int f1(const char *);` moves into main as its first statement, a
/// block-scope (local extern) declaration; the call and the later
/// definition keep referring to that same declaration.
void blockScopePrototype(const ASTContext &ctx) {
  clang::TranslationUnitDecl *unit = ctx.getTranslationUnitDecl();
  clang::FunctionDecl *prototype = nullptr;
  for (clang::Decl *decl : unit->decls())
    if (auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
        fn && fn->getName() == "f1" && !fn->doesThisDeclarationHaveABody()) {
      prototype = fn;
      break;
    }
  if (!prototype)
    llvm::report_fatal_error("no prototype of 'f1'");
  clang::FunctionDecl *main = findFunction(ctx, "main");
  unit->removeDecl(prototype);
  prototype->setLexicalDeclContext(main);
  prototype->setLocalExternDecl();
  auto *body = llvm::cast<clang::CompoundStmt>(main->getBody());
  clang::SourceLocation loc = body->getLBracLoc();
  std::vector<clang::Stmt *> stmts{
      new (ctx) clang::DeclStmt(clang::DeclGroupRef(prototype), loc, loc)};
  stmts.insert(stmts.end(), body->body_begin(), body->body_end());
  main->setBody(compound(ctx, stmts, loc));
}

/// Any function declared in the unit under `name`, defined or not.
clang::FunctionDecl *declaredFunction(const ASTContext &ctx,
                                      llvm::StringRef name) {
  for (clang::Decl *decl : ctx.getTranslationUnitDecl()->decls())
    if (auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
        fn && fn->getName() == name)
      return fn;
  llvm::report_fatal_error(llvm::Twine("no declaration of '") + name + "'");
}

/// In `caller`, every call of `from` becomes a call of `to` (same type),
/// and the declaration of `from` is dropped.
void retargetCalls(const ASTContext &ctx, llvm::StringRef caller,
                   llvm::StringRef from, llvm::StringRef to) {
  clang::FunctionDecl *target = declaredFunction(ctx, to);
  bool changed = false;
  for (clang::Stmt *stmt : statementsOf(findFunction(ctx, caller)))
    if (auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stmt);
        ref && ref->getDecl()->getName() == from) {
      ref->setDecl(target);
      changed = true;
    }
  if (!changed)
    llvm::report_fatal_error(llvm::Twine("no call of '") + from + "'");
  // The stand-in was only declared for the spelling; nothing refers to it
  // now, so it leaves the unit.
  ctx.getTranslationUnitDecl()->removeDecl(declaredFunction(ctx, from));
}

/// flexible-array-nullable-return-invalid call-arg.c / call-deref.c:
/// `bag_lookup(n)` (declared only) in use becomes `bag_alloc(n)`, the
/// owned, nullable allocation.
void callOwnedResult(const ASTContext &ctx) {
  retargetCalls(ctx, "use", "bag_lookup", "bag_alloc");
}

/// flexible-array-nullable-return-invalid ret-mixed.c: `lookup(n, 0)` in
/// use becomes `mixed(n, 0)`.
void callMixedResult(const ASTContext &ctx) {
  retargetCalls(ctx, "use", "lookup", "mixed");
}

/// The named locals of `fn` lose their `static`: they become automatic
/// objects of the function, as if declared without the specifier.
void makeAutomatic(const ASTContext &ctx, llvm::StringRef fnName,
                   std::initializer_list<llvm::StringRef> names) {
  const clang::FunctionDecl *fn = findFunction(ctx, fnName);
  for (llvm::StringRef name : names)
    findVar(fn, name)->setStorageClass(clang::SC_None);
}

/// globals-pointer-invalid local-bind.c: `static int x;` in f becomes
/// `int x;`, so `g = &x;` binds the global to a local object.
void localBind(const ASTContext &ctx) { makeAutomatic(ctx, "f", {"x"}); }

/// borrow-bundle-scalarize-invalid escape.c: b, d and k in main become
/// automatic, so `g = &b;` binds the global to a local bundle.
void bundleEscape(const ASTContext &ctx) {
  makeAutomatic(ctx, "main", {"b", "d", "k"});
}

/// alloca-invalid escape.c: `return 0;` in f becomes `return p;`, the
/// alloca'd cursor.
void returnAllocaCursor(const ASTContext &ctx) {
  const clang::FunctionDecl *fn = findFunction(ctx, "f");
  for (clang::Stmt *stmt : statementsOf(fn))
    if (auto *ret = llvm::dyn_cast<clang::ReturnStmt>(stmt)) {
      ret->setRetValue(
          readVar(ctx, findVar(fn, "p"), ret->getRetValue()->getBeginLoc()));
      return;
    }
  llvm::report_fatal_error("no return in 'f'");
}

/// libc-shim-invalid abort-value.c: `return 0;` in main becomes
/// `return abort();` against the file's `int abort(void);`.
void abortValue(const ASTContext &ctx) {
  // The file's own `int abort(void);` redeclares the implicit builtin; a
  // call names the most recent declaration.
  clang::FunctionDecl *abortFn =
      declaredFunction(ctx, "abort")->getMostRecentDecl();
  for (clang::Stmt *stmt : statementsOf(findFunction(ctx, "main")))
    if (auto *ret = llvm::dyn_cast<clang::ReturnStmt>(stmt)) {
      clang::SourceLocation loc = ret->getRetValue()->getBeginLoc();
      clang::Expr *callee =
          implicitCast(ctx, ctx.getPointerType(abortFn->getType()),
                       clang::CK_FunctionToPointerDecay,
                       ref(ctx, abortFn, clang::VK_PRValue, loc));
      ret->setRetValue(clang::CallExpr::Create(
          ctx, callee, {}, abortFn->getReturnType(), clang::VK_PRValue, loc,
          clang::FPOptionsOverride()));
      return;
    }
  llvm::report_fatal_error("no return in 'main'");
}

/// nullable-slice-param-invalid unguarded.c: `f(c, 3u)` in main becomes
/// `f(0, 3u)`, a null pointer constant for the slice parameter.
void nullArgument(const ASTContext &ctx) {
  for (clang::Stmt *stmt : statementsOf(findFunction(ctx, "main")))
    if (auto *call = llvm::dyn_cast<clang::CallExpr>(stmt);
        call && call->getNumArgs() == 2) {
      const auto *arg =
          llvm::dyn_cast<clang::ImplicitCastExpr>(call->getArg(0));
      const auto *array =
          arg ? llvm::dyn_cast<clang::ImplicitCastExpr>(arg->getSubExpr())
              : nullptr;
      if (const auto *name =
              array ? llvm::dyn_cast<clang::DeclRefExpr>(array->getSubExpr())
                    : nullptr;
          !name || name->getDecl()->getName() != "c")
        continue;
      call->setArg(0, implicitCast(ctx, arg->getType(), clang::CK_NullToPointer,
                                   intLiteral(ctx, 0, arg->getBeginLoc())));
      return;
    }
  llvm::report_fatal_error("no call with 'c' in 'main'");
}

/// Points `param`'s uses in its function at `const` bytes: the reference,
/// its read, a dereference of that read and an increment all take the
/// const-qualified pointee, as Sema types them for the const spelling.
void constifyPointee(const ASTContext &ctx, const clang::FunctionDecl *fn,
                     clang::ParmVarDecl *param) {
  clang::QualType pointee = param->getType()->getPointeeType();
  clang::QualType constPtr = ctx.getPointerType(pointee.withConst());
  param->setType(constPtr);
  param->setTypeSourceInfo(ctx.getTrivialTypeSourceInfo(constPtr));
  auto isRef = [param](const clang::Expr *expr) {
    const auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(expr);
    return ref && ref->getDecl() == param;
  };
  for (clang::Stmt *stmt : statementsOf(fn)) {
    if (auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stmt);
        ref && ref->getDecl() == param)
      ref->setType(constPtr);
    if (auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(stmt);
        cast && cast->getCastKind() == clang::CK_LValueToRValue &&
        isRef(cast->getSubExpr()))
      cast->setType(constPtr);
    auto *unary = llvm::dyn_cast<clang::UnaryOperator>(stmt);
    if (!unary)
      continue;
    if (unary->isIncrementDecrementOp() && isRef(unary->getSubExpr()))
      unary->setType(constPtr);
    const auto *read =
        llvm::dyn_cast<clang::ImplicitCastExpr>(unary->getSubExpr());
    if (unary->getOpcode() == clang::UO_Deref && read &&
        isRef(read->getSubExpr()))
      unary->setType(pointee.withConst());
  }
}

/// pointers-return-param-cursor(-invalid).c lskip: `char *lskip(char *s)`
/// ending in `return s;` becomes inih's `char *lskip(const char *s)` ending
/// in `return (char *)s;`; the calls in main convert their `char *`
/// arguments to the const parameter.
void constParamCursor(const ASTContext &ctx) {
  clang::FunctionDecl *lskip = findFunction(ctx, "lskip");
  clang::ParmVarDecl *param = lskip->getParamDecl(0);
  clang::QualType mutablePtr = param->getType();
  constifyPointee(ctx, lskip, param);
  for (clang::Stmt *stmt : statementsOf(lskip))
    if (auto *ret = llvm::dyn_cast<clang::ReturnStmt>(stmt)) {
      auto *read = llvm::cast<clang::ImplicitCastExpr>(ret->getRetValue());
      read->setIsPartOfExplicitCast(true);
      clang::SourceLocation loc = read->getBeginLoc();
      ret->setRetValue(clang::CStyleCastExpr::Create(
          ctx, mutablePtr, clang::VK_PRValue, clang::CK_NoOp, read,
          /*BasePath=*/nullptr, clang::FPOptionsOverride(),
          ctx.getTrivialTypeSourceInfo(mutablePtr, loc), loc, loc));
    }
  const auto *proto = lskip->getType()->castAs<clang::FunctionProtoType>();
  clang::QualType fnType = ctx.getFunctionType(
      proto->getReturnType(), {param->getType()}, proto->getExtProtoInfo());
  lskip->setType(fnType);
  for (clang::Stmt *stmt : statementsOf(findFunction(ctx, "main"))) {
    auto *call = llvm::dyn_cast<clang::CallExpr>(stmt);
    if (!call || call->getDirectCallee() != lskip)
      continue;
    auto *decay = llvm::cast<clang::ImplicitCastExpr>(call->getCallee());
    decay->setType(ctx.getPointerType(fnType));
    llvm::cast<clang::DeclRefExpr>(decay->getSubExpr())->setType(fnType);
    call->setArg(0, implicitCast(ctx, param->getType(), clang::CK_NoOp,
                                 call->getArg(0)));
  }
}

/// byte-region-aggregates.c globals.c: `ce = { { 1 }, ...}` becomes
/// `ce = { { (1) }, ...}`.
void parenValuesGlobal(const ASTContext &ctx) {
  for (clang::Decl *decl : ctx.getTranslationUnitDecl()->decls())
    if (auto *var = llvm::dyn_cast<clang::VarDecl>(decl);
        var && var->getName() == "ce") {
      parenthesize(ctx, var->getInit(), literalOf(var->getInit(), 1), 1);
      return;
    }
  llvm::report_fatal_error("no global 'ce'");
}

} // namespace

void appendMutationCases(std::vector<Case> &cases) {
  const std::vector<Case> mutations = {
      {"restrict-params", false, nullptr, {}, false, restrictParams},
      {"static-array-params", false, nullptr, {}, false, staticArrayParams},
      {"volatile-local", false, nullptr, {}, false, volatileLocal},
      {"volatile-pointer-itself", false, nullptr, {}, false, volatilePointer},
      {"nested-conditional", false, nullptr, {}, false, nestedConditional},
      {"fn-decay-return", false, nullptr, {}, false, decayReturn},
      {"fn-decay-init", false, nullptr, {}, false, decayInit},
      {"paren-values-local", false, nullptr, {}, false, parenValuesLocal},
      {"paren-values-global", false, nullptr, {}, false, parenValuesGlobal},
      {"identity-cast-local", false, nullptr, {}, false, identityCastLocal},
      {"multichar-constant", false, nullptr, {}, false, multiCharConstant},
      {"implicit-bool-promotion",
       false,
       nullptr,
       {},
       false,
       implicitBoolPromotion},
      {"printf-length-L", false, nullptr, {}, false, printfLengthL},
      {"scanf-count-extra", false, nullptr, {}, false, scanfCountExtra},
      {"cast-away-const", false, nullptr, {}, false, castAwayConst},
      {"oversized-copy", false, nullptr, {}, false, oversizedCopy},
      {"assign-in-condition", false, nullptr, {}, false, assignInCondition},
      {"block-scope-prototype", false, nullptr, {}, false, blockScopePrototype},
      {"call-owned-result", false, nullptr, {}, false, callOwnedResult},
      {"call-mixed-result", false, nullptr, {}, false, callMixedResult},
      {"local-bind", false, nullptr, {}, false, localBind},
      {"bundle-escape", false, nullptr, {}, false, bundleEscape},
      {"return-alloca-cursor", false, nullptr, {}, false, returnAllocaCursor},
      {"abort-value", false, nullptr, {}, false, abortValue},
      {"null-argument", false, nullptr, {}, false, nullArgument},
      {"const-param-cursor", false, nullptr, {}, false, constParamCursor},
      {"dead-vlas", false, nullptr, {}, false, nullptr, deadVlas},
      {"goto-f1", false, nullptr, {}, false, nullptr, gotoF1},
      // EndToEnd programs (test/EndToEnd), through --emit.
      {"implicit-bool-arithmetic",
       false,
       nullptr,
       {},
       false,
       implicitBoolArithmetic},
      {"qualifiers-program", false, nullptr, {}, false, qualifiersProgram},
      {"decay-holder", false, nullptr, {}, false, decayHolder},
  };
  cases.insert(cases.end(), mutations.begin(), mutations.end());
}

} // namespace emitrust_probe
