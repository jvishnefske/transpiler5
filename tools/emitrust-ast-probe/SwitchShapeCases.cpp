//===- SwitchShapeCases.cpp - switch bodies the structured path rejects ---===//
//
// CTS-S2 and FR-198 pin how the importer lowers switch bodies that are not a
// flat run of top-level labelled sections: labels buried inside a loop or
// an `if` (Duff-adjacent), a body that is a single labelled statement, a
// declaration before the first label, a GNU case range inside a loop, and a
// `default:` between two cases. Static analysis reports each of those
// shapes in every C spelling (labels below the switch body, fewer than three
// clauses, no `default:`, a `default:` in the middle), so these cases build
// them from clang AST nodes, statement by statement, exactly as Sema builds
// them from the source the former tests carried.
//
// `--shape` checks the builders against clang through `kDispatchTwin`, a
// legal function that uses every builder here.
//
//===----------------------------------------------------------------------===//

#include "ProbeWriter.h"

#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/Stmt.h"

#include <vector>

namespace emitrust_probe {
namespace {

using clang::ASTContext;
using clang::SourceLocation;

/// int duff_like(int x, int n) {
///   int r = 0;
///   switch (x) {
///   case 0:
///     do {
///       r = r + 1;
///       __attribute__((fallthrough));
///   case 1:
///       r = r + 10;
///     } while (--n > 0);
///     break;
///   default:
///     r = 99;
///   }
///   return r;
/// }
unsigned buildDuffLike(ASTContext &ctx, unsigned firstLine) {
  Writer w(ctx, "duff_like", {"x", "n"}, firstLine);
  clang::VarDecl *r = nullptr;
  clang::Stmt *decl = w.local("r", 0, 1, r);
  SourceLocation switchLoc = w.next(1);
  clang::CaseStmt *case0 = w.caseLabel(0, w.next(1));
  SourceLocation doLoc = w.next(2);
  clang::Stmt *first = w.update(r, clang::BO_Add, 1, 3);
  clang::Stmt *fall = w.fallthrough(3);
  clang::CaseStmt *case1 = w.caseLabel(1, w.next(1));
  case1->setSubStmt(w.update(r, clang::BO_Add, 10, 3));
  SourceLocation whileLoc = w.next(2);
  case0->setSubStmt(w.doWhileDecrement(
      compound(ctx, {first, fall, case1}, doLoc), w.param(1), whileLoc));
  clang::Stmt *brk = w.breakStmt(2);
  SourceLocation defaultLoc = w.next(1);
  clang::Stmt *byDefault = w.defaultLabel(w.assign(r, 99, 2), defaultLoc);
  clang::Stmt *sw = w.switchStmt(
      w.param(0), switchLoc, compound(ctx, {case0, brk, byDefault}, switchLoc));
  clang::Stmt *ret = w.returnVar(r, 1);
  w.finish({decl, sw, ret});
  return w.lastLine();
}

/// int noncompound(int x) {
///   switch (x)
///     case 3:
///       return 7;
///   return 1;
/// }
unsigned buildNoncompound(ASTContext &ctx, unsigned firstLine) {
  Writer w(ctx, "noncompound", {"x"}, firstLine);
  SourceLocation switchLoc = w.next(1);
  clang::CaseStmt *label = w.caseLabel(3, w.next(2));
  label->setSubStmt(w.returnValue(7, 3));
  clang::Stmt *sw = w.switchStmt(w.param(0), switchLoc, label);
  clang::Stmt *ret = w.returnValue(1, 1);
  w.finish({sw, ret});
  return w.lastLine();
}

/// int case_in_if(int x, int f) {
///   int r = 0;
///   switch (x) {
///   case 0:
///     if (f) {
///       __attribute__((fallthrough));
///   case -1:
///       r = 5;
///     } else {
///       __attribute__((fallthrough));
///   case 2:
///       r = 6;
///     }
///   }
///   return r;
/// }
unsigned buildCaseInIf(ASTContext &ctx, unsigned firstLine) {
  Writer w(ctx, "case_in_if", {"x", "f"}, firstLine);
  clang::VarDecl *r = nullptr;
  clang::Stmt *decl = w.local("r", 0, 1, r);
  SourceLocation switchLoc = w.next(1);
  clang::CaseStmt *case0 = w.caseLabel(0, w.next(1));
  SourceLocation ifLoc = w.next(2);
  clang::Stmt *thenFall = w.fallthrough(3);
  clang::CaseStmt *caseMinus = w.caseLabel(-1, w.next(1));
  caseMinus->setSubStmt(w.assign(r, 5, 3));
  SourceLocation elseLoc = w.next(2);
  clang::Stmt *elseFall = w.fallthrough(3);
  clang::CaseStmt *case2 = w.caseLabel(2, w.next(1));
  case2->setSubStmt(w.assign(r, 6, 3));
  case0->setSubStmt(w.ifElse(readVar(ctx, w.param(1), ifLoc),
                             compound(ctx, {thenFall, caseMinus}, ifLoc),
                             compound(ctx, {elseFall, case2}, elseLoc), ifLoc));
  clang::Stmt *sw =
      w.switchStmt(w.param(0), switchLoc, compound(ctx, {case0}, switchLoc));
  clang::Stmt *ret = w.returnVar(r, 1);
  w.finish({decl, sw, ret});
  return w.lastLine();
}

/// int dead_prefix(int x) {
///   switch (x) {
///     {
///       typedef int small_t;
///   case 1:
///       return (small_t)5;
///     }
///   }
///   return x;
/// }
unsigned buildDeadPrefix(ASTContext &ctx, unsigned firstLine) {
  Writer w(ctx, "dead_prefix", {"x"}, firstLine);
  SourceLocation switchLoc = w.next(1);
  SourceLocation innerLoc = w.next(2);
  clang::QualType smallT;
  clang::Stmt *typedefStmt = w.typedefInt("small_t", 3, smallT);
  clang::CaseStmt *label = w.caseLabel(1, w.next(1));
  SourceLocation retLoc = w.next(3);
  label->setSubStmt(returns(ctx, w.castTo(smallT, 5, retLoc), retLoc));
  clang::Stmt *sw = w.switchStmt(
      w.param(0), switchLoc,
      compound(ctx, {compound(ctx, {typedefStmt, label}, innerLoc)},
               switchLoc));
  SourceLocation retX = w.next(1);
  w.finish({sw, returns(ctx, readVar(ctx, w.param(0), retX), retX)});
  return w.lastLine();
}

/// The four functions of the former test/Import/C/switch-dispatch.c, in
/// its order, in one translation unit.
void buildDispatchBodies(ASTContext &ctx) {
  unsigned line = buildDuffLike(ctx, 1);
  line = buildNoncompound(ctx, line + 2);
  line = buildCaseInIf(ctx, line + 2);
  buildDeadPrefix(ctx, line + 2);
}

/// int range_dispatch(int x) {
///   int r = 0;
///   switch (x) {
///   case 0:
///     while (x > 0) {
///       __attribute__((fallthrough));
///   case 1 ... 3:
///       r = r + 1;
///       x = x - 1;
///     }
///   }
///   return r;
/// }
void buildRangeDispatch(ASTContext &ctx) {
  Writer w(ctx, "range_dispatch", {"x"});
  clang::VarDecl *r = nullptr;
  clang::Stmt *decl = w.local("r", 0, 1, r);
  SourceLocation switchLoc = w.next(1);
  clang::CaseStmt *case0 = w.caseLabel(0, w.next(1));
  SourceLocation whileLoc = w.next(2);
  clang::Stmt *fall = w.fallthrough(3);
  clang::CaseStmt *range = w.caseRange(1, 3, w.next(1));
  range->setSubStmt(w.update(r, clang::BO_Add, 1, 3));
  clang::Stmt *step = w.update(w.param(0), clang::BO_Sub, 1, 3);
  clang::Expr *cond = w.binary(clang::BO_GT, readVar(ctx, w.param(0), whileLoc),
                               intLiteral(ctx, 0, whileLoc), whileLoc);
  case0->setSubStmt(w.whileStmt(
      cond, compound(ctx, {fall, range, step}, whileLoc), whileLoc));
  clang::Stmt *sw =
      w.switchStmt(w.param(0), switchLoc, compound(ctx, {case0}, switchLoc));
  clang::Stmt *ret = w.returnVar(r, 1);
  w.finish({decl, sw, ret});
}

/// int sparse_default_middle(int x) {
///   int acc = 0;
///   switch (x) {
///   case -7:   acc += 1; __attribute__((fallthrough));
///   case 1000: acc += 2; __attribute__((fallthrough));
///   default:   acc += 4; __attribute__((fallthrough));
///   case -1:   acc += 8;
///   }
///   return acc;
/// }
void buildSparseDefaultMiddle(ASTContext &ctx) {
  Writer w(ctx, "sparse_default_middle", {"x"});
  clang::VarDecl *acc = nullptr;
  clang::Stmt *decl = w.local("acc", 0, 1, acc);
  SourceLocation switchLoc = w.next(1);
  clang::CaseStmt *first = w.caseLabel(-7, w.next(1));
  first->setSubStmt(w.addAssign(acc, 1, 2));
  clang::Stmt *fall1 = w.fallthrough(2);
  clang::CaseStmt *second = w.caseLabel(1000, w.next(1));
  second->setSubStmt(w.addAssign(acc, 2, 2));
  clang::Stmt *fall2 = w.fallthrough(2);
  SourceLocation defaultLoc = w.next(1);
  clang::Stmt *byDefault = w.defaultLabel(w.addAssign(acc, 4, 2), defaultLoc);
  clang::Stmt *fall3 = w.fallthrough(2);
  clang::CaseStmt *last = w.caseLabel(-1, w.next(1));
  last->setSubStmt(w.addAssign(acc, 8, 2));
  clang::Stmt *sw = w.switchStmt(
      w.param(0), switchLoc,
      compound(ctx, {first, fall1, second, fall2, byDefault, fall3, last},
               switchLoc));
  clang::Stmt *ret = w.returnVar(acc, 1);
  w.finish({decl, sw, ret});
}

/// The legal twin: every builder above, in a function clang parses from
/// `kDispatchTwin`.
void buildDispatchTwin(ASTContext &ctx) {
  Writer w(ctx, "twin", {"x", "f"});
  clang::QualType smallT;
  clang::Stmt *typedefStmt = w.typedefInt("small_t", 1, smallT);
  clang::VarDecl *r = nullptr;
  clang::Stmt *decl = w.local("r", 0, 1, r);
  SourceLocation switchLoc = w.next(1);
  clang::CaseStmt *minus = w.caseLabel(-1, w.next(1));
  minus->setSubStmt(w.update(r, clang::BO_Add, 1, 2));
  clang::Stmt *brk1 = w.breakStmt(2);
  clang::CaseStmt *range = w.caseRange(3, 4, w.next(1));
  SourceLocation ifLoc = w.next(2);
  clang::Stmt *then = compound(ctx, {w.assign(r, 5, 3)}, ifLoc);
  SourceLocation elseLoc = w.next(2);
  clang::Stmt *otherwise = compound(ctx, {w.assign(r, 6, 3)}, elseLoc);
  range->setSubStmt(
      w.ifElse(readVar(ctx, w.param(1), ifLoc), then, otherwise, ifLoc));
  clang::Stmt *brk2 = w.breakStmt(2);
  SourceLocation defaultLoc = w.next(1);
  SourceLocation castLoc = w.next(2);
  clang::Stmt *byDefault = w.defaultLabel(
      w.assign(r, w.castTo(smallT, 5, castLoc), castLoc), defaultLoc);
  clang::Stmt *brk3 = w.breakStmt(2);
  clang::Stmt *sw = w.switchStmt(
      w.param(0), switchLoc,
      compound(ctx, {minus, brk1, range, brk2, byDefault, brk3}, switchLoc));
  SourceLocation whileLoc = w.next(1);
  clang::Expr *cond = w.binary(clang::BO_GT, readVar(ctx, w.param(0), whileLoc),
                               intLiteral(ctx, 0, whileLoc), whileLoc);
  clang::Stmt *loop = w.whileStmt(
      cond,
      compound(ctx, {w.update(w.param(0), clang::BO_Sub, 1, 2)}, whileLoc),
      whileLoc);
  clang::Stmt *ret = w.returnValue(1, 1);
  w.finish({typedefStmt, decl, sw, loop, ret});
}

constexpr llvm::StringLiteral kDispatchTwin = "int twin(int x, int f) {\n"
                                              "  typedef int small_t;\n"
                                              "  int r = 0;\n"
                                              "  switch (x) {\n"
                                              "  case -1:\n"
                                              "    r = r + 1;\n"
                                              "    break;\n"
                                              "  case 3 ... 4:\n"
                                              "    if (f) {\n"
                                              "      r = 5;\n"
                                              "    } else {\n"
                                              "      r = 6;\n"
                                              "    }\n"
                                              "    break;\n"
                                              "  default:\n"
                                              "    r = (small_t)5;\n"
                                              "    break;\n"
                                              "  }\n"
                                              "  while (x > 0) {\n"
                                              "    x = x - 1;\n"
                                              "  }\n"
                                              "  return 1;\n"
                                              "}\n";

template <void (*Build)(ASTContext &)>
void shapeCase(ASTContext &ctx, bool twin) {
  if (twin)
    buildDispatchTwin(ctx);
  else
    Build(ctx);
}

} // namespace

void appendSwitchShapeCases(std::vector<Case> &cases) {
  const std::vector<Case> shapes = {
      {"switch-dispatch-bodies", false, shapeCase<buildDispatchBodies>,
       kDispatchTwin, true},
      {"switch-range-dispatch", false, shapeCase<buildRangeDispatch>,
       kDispatchTwin, true},
      {"switch-sparse-default-middle", false,
       shapeCase<buildSparseDefaultMiddle>, kDispatchTwin, true},
  };
  cases.insert(cases.end(), shapes.begin(), shapes.end());
}

} // namespace emitrust_probe
