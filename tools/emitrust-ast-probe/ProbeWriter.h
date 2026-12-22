//===- ProbeWriter.h - statement-by-statement C function builder ----------===//
//
// The node-built cases of emitrust-ast-probe write one C function at a time
// through `Writer`: every statement it creates takes the next line of a
// blank canvas (column 1 plus two per nesting level), so the importer's
// diagnostics name a line and column that identify the statement.
//
//===----------------------------------------------------------------------===//

#ifndef EMITRUST_TOOLS_AST_PROBE_PROBEWRITER_H
#define EMITRUST_TOOLS_AST_PROBE_PROBEWRITER_H

#include "ProbeNodes.h"

#include "clang/AST/Attr.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/Stmt.h"
#include "clang/Basic/SourceManager.h"
#include "llvm/ADT/SmallVector.h"

#include <utility>
#include <vector>

namespace emitrust_probe {

/// A case value as Sema folds it: a ConstantExpr over the literal, or over
/// `-literal` for a negative value.
inline clang::Expr *caseValue(const clang::ASTContext &ctx, int value,
                              clang::SourceLocation loc) {
  clang::Expr *operand = intLiteral(ctx, value < 0 ? -value : value, loc);
  if (value < 0)
    operand = clang::UnaryOperator::Create(
        ctx, operand, clang::UO_Minus, ctx.IntTy, clang::VK_PRValue,
        clang::OK_Ordinary, loc, /*CanOverflow=*/false,
        clang::FPOptionsOverride());
  return clang::ConstantExpr::Create(
      ctx, operand,
      clang::APValue(llvm::APSInt(
          llvm::APInt(ctx.getIntWidth(ctx.IntTy), value, /*isSigned=*/true),
          /*isUnsigned=*/false)));
}

/// Builds the statements of one C function in source order. Every statement
/// the writer creates takes the next canvas line, so the order of the calls
/// is the order of the lines; the column records the nesting depth.
class Writer {
public:
  Writer(clang::ASTContext &context, llvm::StringRef name,
         llvm::ArrayRef<llvm::StringRef> params, unsigned firstLine = 1)
      : ctx(context), line(firstLine - 1) {
    std::vector<clang::QualType> types(params.size(), ctx.IntTy);
    fn = makeFunction(ctx, name, ctx.IntTy, types, params, next(0));
  }

  /// Rewrites the body of `existing`, a function parsed from a test input
  /// (EndToEndCases.cpp). There is no canvas: the statements it makes carry
  /// no location, and `finish` replaces the parsed body.
  Writer(clang::ASTContext &context, clang::FunctionDecl *existing)
      : ctx(context), fn(existing), line(0), located(false) {}

  /// The location `depth` levels deep on the current line.
  clang::SourceLocation here(unsigned depth) const {
    if (!located)
      return {};
    const clang::SourceManager &sm = ctx.getSourceManager();
    return sm.translateLineCol(sm.getMainFileID(), line, 1 + 2 * depth);
  }

  clang::ParmVarDecl *param(unsigned index) const {
    return fn->getParamDecl(index);
  }

  /// The location of the next statement, `depth` levels deep.
  clang::SourceLocation next(unsigned depth) {
    ++line;
    if (!located)
      return {};
    const clang::SourceManager &sm = ctx.getSourceManager();
    return sm.translateLineCol(sm.getMainFileID(), line, 1 + 2 * depth);
  }

  /// `int <name> = <value>;`
  clang::Stmt *local(llvm::StringRef name, int value, unsigned depth,
                     clang::VarDecl *&var) {
    clang::SourceLocation loc = next(depth);
    var = clang::VarDecl::Create(
        ctx, fn, loc, loc, &ctx.Idents.get(name), ctx.IntTy,
        ctx.getTrivialTypeSourceInfo(ctx.IntTy), clang::SC_None);
    var->setInit(intLiteral(ctx, value, loc));
    return make<clang::DeclStmt>(clang::DeclGroupRef(var), loc, loc);
  }

  /// `<var> += <value>;` with a literal or an rvalue operand.
  clang::Stmt *addAssign(clang::VarDecl *var, clang::Expr *value,
                         clang::SourceLocation loc) {
    return clang::CompoundAssignOperator::Create(
        ctx, ref(ctx, var, clang::VK_LValue, loc), value, clang::BO_AddAssign,
        ctx.IntTy, clang::VK_PRValue, clang::OK_Ordinary, loc,
        clang::FPOptionsOverride(), ctx.IntTy, ctx.IntTy);
  }
  clang::Stmt *addAssign(clang::VarDecl *var, int value, unsigned depth) {
    clang::SourceLocation loc = next(depth);
    return addAssign(var, intLiteral(ctx, value, loc), loc);
  }

  /// `__attribute__((fallthrough));`
  clang::Stmt *fallthrough(unsigned depth) {
    clang::SourceLocation loc = next(depth);
    const clang::Attr *attr = clang::FallThroughAttr::CreateImplicit(ctx);
    return clang::AttributedStmt::Create(ctx, loc, {attr},
                                         make<clang::NullStmt>(loc));
  }

  clang::Stmt *nullStmt(unsigned depth) {
    return make<clang::NullStmt>(next(depth));
  }

  clang::Stmt *breakStmt(unsigned depth) {
    return make<clang::BreakStmt>(next(depth));
  }

  /// `return <var>;`
  clang::Stmt *returnVar(clang::VarDecl *var, unsigned depth) {
    clang::SourceLocation loc = next(depth);
    return returns(ctx, readVar(ctx, var, loc), loc);
  }

  /// `case <value>:`, or the GNU range `case <value> ... <high>:` when
  /// `high` differs from `value`; its statement is set by the caller.
  clang::CaseStmt *caseLabel(int value, clang::SourceLocation loc) {
    return caseRange(value, value, loc);
  }
  clang::CaseStmt *caseRange(int value, int high, clang::SourceLocation loc) {
    clang::Expr *rhs = high == value ? nullptr : caseValue(ctx, high, loc);
    clang::CaseStmt *label =
        clang::CaseStmt::Create(ctx, caseValue(ctx, value, loc), rhs, loc,
                                rhs ? loc : clang::SourceLocation(), loc);
    cases.push_back(label);
    return label;
  }

  clang::DefaultStmt *defaultLabel(clang::Stmt *sub,
                                   clang::SourceLocation loc) {
    auto *label = make<clang::DefaultStmt>(loc, loc, sub);
    cases.push_back(label);
    return label;
  }

  /// `switch (<var>) <body>` over the case labels created since the last
  /// switch. Sema adds each label to the front of the switch's list as it
  /// parses it, so the list runs in reverse source order; so does this one.
  clang::SwitchStmt *switchStmt(clang::VarDecl *var, clang::SourceLocation loc,
                                clang::Stmt *body) {
    clang::SwitchStmt *stmt = clang::SwitchStmt::Create(
        ctx, nullptr, nullptr, readVar(ctx, var, loc), loc, loc);
    stmt->setSwitchLoc(loc);
    stmt->setBody(body);
    for (clang::SwitchCase *label : cases)
      stmt->addSwitchCase(label);
    cases.clear();
    return stmt;
  }

  /// `do <body> while (--<var> > 0);`
  clang::Stmt *doWhileDecrement(clang::Stmt *body, clang::VarDecl *var,
                                clang::SourceLocation loc) {
    clang::Expr *decrement = clang::UnaryOperator::Create(
        ctx, ref(ctx, var, clang::VK_LValue, loc), clang::UO_PreDec, ctx.IntTy,
        clang::VK_PRValue, clang::OK_Ordinary, loc, /*CanOverflow=*/true,
        clang::FPOptionsOverride());
    clang::Expr *cond = clang::BinaryOperator::Create(
        ctx, decrement, intLiteral(ctx, 0, loc), clang::BO_GT, ctx.IntTy,
        clang::VK_PRValue, clang::OK_Ordinary, loc, clang::FPOptionsOverride());
    return make<clang::DoStmt>(body, cond, loc, loc, loc);
  }

  /// `<var> <op> <value>` as an `int` condition.
  clang::Expr *compare(clang::VarDecl *var, clang::BinaryOperatorKind op,
                       int value, clang::SourceLocation loc) {
    return clang::BinaryOperator::Create(
        ctx, readVar(ctx, var, loc), intLiteral(ctx, value, loc), op, ctx.IntTy,
        clang::VK_PRValue, clang::OK_Ordinary, loc, clang::FPOptionsOverride());
  }

  /// `if (<cond>) <then>`
  clang::Stmt *ifStmt(clang::Expr *cond, clang::Stmt *then,
                      clang::SourceLocation loc) {
    return clang::IfStmt::Create(ctx, loc, clang::IfStatementKind::Ordinary,
                                 nullptr, nullptr, cond, loc, loc, then);
  }

  /// `<lhs> <op> <rhs>` over ints.
  clang::Expr *binary(clang::BinaryOperatorKind op, clang::Expr *lhs,
                      clang::Expr *rhs, clang::SourceLocation loc) {
    return clang::BinaryOperator::Create(ctx, lhs, rhs, op, ctx.IntTy,
                                         clang::VK_PRValue, clang::OK_Ordinary,
                                         loc, clang::FPOptionsOverride());
  }

  /// `<var> = <var> <op> <value>;`
  clang::Stmt *update(clang::VarDecl *var, clang::BinaryOperatorKind op,
                      int value, unsigned depth) {
    clang::SourceLocation loc = next(depth);
    return assign(
        var,
        binary(op, readVar(ctx, var, loc), intLiteral(ctx, value, loc), loc),
        loc);
  }

  /// `<var> = <value>;`
  clang::Stmt *assign(clang::VarDecl *var, clang::Expr *value,
                      clang::SourceLocation loc) {
    return binary(clang::BO_Assign, ref(ctx, var, clang::VK_LValue, loc), value,
                  loc);
  }
  clang::Stmt *assign(clang::VarDecl *var, int value, unsigned depth) {
    clang::SourceLocation loc = next(depth);
    return assign(var, intLiteral(ctx, value, loc), loc);
  }

  /// `return <value>;`, spelled `return -<literal>;` for a negative value.
  clang::Stmt *returnValue(int value, unsigned depth) {
    clang::SourceLocation loc = next(depth);
    clang::Expr *result = intLiteral(ctx, value < 0 ? -value : value, loc);
    if (value < 0)
      result = clang::UnaryOperator::Create(
          ctx, result, clang::UO_Minus, ctx.IntTy, clang::VK_PRValue,
          clang::OK_Ordinary, loc, /*CanOverflow=*/true,
          clang::FPOptionsOverride());
    return returns(ctx, result, loc);
  }

  /// `if (<cond>) <then> else <otherwise>`
  clang::Stmt *ifElse(clang::Expr *cond, clang::Stmt *then,
                      clang::Stmt *otherwise, clang::SourceLocation loc) {
    return clang::IfStmt::Create(ctx, loc, clang::IfStatementKind::Ordinary,
                                 nullptr, nullptr, cond, loc, loc, then, loc,
                                 otherwise);
  }

  /// `while (<cond>) <body>`
  clang::Stmt *whileStmt(clang::Expr *cond, clang::Stmt *body,
                         clang::SourceLocation loc) {
    return clang::WhileStmt::Create(ctx, nullptr, cond, body, loc, loc, loc);
  }

  /// `typedef int <name>;`, returned with the type it names.
  clang::Stmt *typedefInt(llvm::StringRef name, unsigned depth,
                          clang::QualType &named) {
    clang::SourceLocation loc = next(depth);
    auto *decl =
        clang::TypedefDecl::Create(ctx, fn, loc, loc, &ctx.Idents.get(name),
                                   ctx.getTrivialTypeSourceInfo(ctx.IntTy));
    named = ctx.getTypedefType(decl);
    return make<clang::DeclStmt>(clang::DeclGroupRef(decl), loc, loc);
  }

  /// `(<type>)<value>` for a typedef of int: a NoOp cast, as in C.
  clang::Expr *castTo(clang::QualType type, int value,
                      clang::SourceLocation loc) {
    return clang::CStyleCastExpr::Create(
        ctx, type, clang::VK_PRValue, clang::CK_NoOp,
        intLiteral(ctx, value, loc), nullptr, clang::FPOptionsOverride(),
        ctx.getTrivialTypeSourceInfo(type), loc, loc);
  }

  /// The label named `name`, created on first use by a label or a goto.
  clang::LabelDecl *labelDecl(llvm::StringRef name) {
    for (clang::LabelDecl *decl : labels)
      if (decl->getName() == name)
        return decl;
    clang::LabelDecl *decl =
        clang::LabelDecl::Create(ctx, fn, {}, &ctx.Idents.get(name));
    fn->addDecl(decl);
    labels.push_back(decl);
    return decl;
  }

  /// `<name>: <sub>`
  clang::Stmt *labelStmt(llvm::StringRef name, clang::Stmt *sub,
                         clang::SourceLocation loc) {
    clang::LabelDecl *decl = labelDecl(name);
    decl->setLocation(loc);
    auto *stmt = make<clang::LabelStmt>(loc, decl, sub);
    decl->setStmt(stmt);
    return stmt;
  }

  /// `goto <name>;`
  clang::Stmt *gotoStmt(llvm::StringRef name, clang::SourceLocation loc) {
    return make<clang::GotoStmt>(labelDecl(name), loc, loc);
  }

  /// Closes the function: `body` becomes its definition.
  void finish(llvm::ArrayRef<clang::Stmt *> body) {
    fn->setBody(compound(ctx, body, next(0)));
  }

  /// The line the last statement took.
  unsigned lastLine() const { return line; }

  clang::ASTContext &context() const { return ctx; }

private:
  /// Allocates a node in the ASTContext, as Sema does, and records it: every
  /// node the writer makes stays reachable from the writer until the
  /// function it belongs to is finished.
  template <typename T, typename... Args> T *make(Args &&...args) {
    auto *node = new (ctx) T(std::forward<Args>(args)...);
    made.push_back(node);
    return node;
  }

  clang::ASTContext &ctx;
  clang::FunctionDecl *fn = nullptr;
  std::vector<clang::Stmt *> made;
  unsigned line;
  llvm::SmallVector<clang::SwitchCase *, 64> cases;
  llvm::SmallVector<clang::LabelDecl *, 64> labels;
  /// Whether statements take canvas lines (false when rewriting a parsed
  /// function).
  bool located = true;
};

} // namespace emitrust_probe

#endif // EMITRUST_TOOLS_AST_PROBE_PROBEWRITER_H
