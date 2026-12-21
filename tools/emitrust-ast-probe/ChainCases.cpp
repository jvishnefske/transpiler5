//===- ChainCases.cpp - fall-through chain bounds, built from nodes -------===//
//
// FR-198, FR-207 and the goto-ladder bound refuse a switch or a `goto`
// ladder whose sections fall into one another more than 32 times, because
// the structurizer duplicates the tail into every entry and stops finishing
// (see test/Import/AST/*-chain*.test for the measurements). Testing those
// bounds takes bodies of 32 to 64 sections, and every C spelling of them is
// reported by static analysis: more than 30 non-empty switch cases (c:S1479),
// labels nested below the switch body (c:S916), 33 labels no `goto` names
// (c:S1065), and the cognitive complexity of a 33-way ladder (c:S3776).
//
// So these cases have no source text. Each builds its function from clang
// AST nodes, statement by statement, the way Sema builds it from the source
// the old split-file tests carried, and the probe imports it. Every
// statement is located on the next line of a blank canvas (column 1 plus two
// per nesting level), so the importer's errors and notes name a line and a
// column that identify the statement they blame.
//
// `--shape` checks the node builders against clang: each family has a legal
// twin, built by the same builders and parsed by clang from its source text,
// and the two trees must print identically.
//
//===----------------------------------------------------------------------===//

#include "ProbeNodes.h"

#include "clang/AST/Attr.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/Stmt.h"
#include "clang/Basic/SourceManager.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/Twine.h"

#include <string>
#include <vector>

namespace emitrust_probe {
namespace {

using clang::ASTContext;
using clang::SourceLocation;

constexpr unsigned kCanvasLines = 400;
constexpr unsigned kCanvasColumns = 80;

/// Builds the statements of one C function in source order. Every statement
/// the writer creates takes the next canvas line, so the order of the calls
/// is the order of the lines; the column records the nesting depth.
class Writer {
public:
  Writer(ASTContext &ctx, llvm::StringRef name,
         llvm::ArrayRef<llvm::StringRef> params)
      : ctx(ctx) {
    std::vector<clang::QualType> types(params.size(), ctx.IntTy);
    fn = makeFunction(ctx, name, ctx.IntTy, types, params, next(0));
  }

  /// The location `depth` levels deep on the current line.
  SourceLocation here(unsigned depth) const {
    const clang::SourceManager &sm = ctx.getSourceManager();
    return sm.translateLineCol(sm.getMainFileID(), line, 1 + 2 * depth);
  }

  clang::ParmVarDecl *param(unsigned index) const {
    return fn->getParamDecl(index);
  }

  /// The location of the next statement, `depth` levels deep.
  SourceLocation next(unsigned depth) {
    ++line;
    const clang::SourceManager &sm = ctx.getSourceManager();
    return sm.translateLineCol(sm.getMainFileID(), line, 1 + 2 * depth);
  }

  /// `int <name> = <value>;`
  clang::Stmt *local(llvm::StringRef name, int value, unsigned depth,
                     clang::VarDecl *&var) {
    SourceLocation loc = next(depth);
    var = clang::VarDecl::Create(
        ctx, fn, loc, loc, &ctx.Idents.get(name), ctx.IntTy,
        ctx.getTrivialTypeSourceInfo(ctx.IntTy), clang::SC_None);
    var->setInit(intLiteral(ctx, value, loc));
    return new (ctx) clang::DeclStmt(clang::DeclGroupRef(var), loc, loc);
  }

  /// `<var> += <value>;` with a literal or an rvalue operand.
  clang::Stmt *addAssign(clang::VarDecl *var, clang::Expr *value,
                         SourceLocation loc) {
    return clang::CompoundAssignOperator::Create(
        ctx, ref(ctx, var, clang::VK_LValue, loc), value, clang::BO_AddAssign,
        ctx.IntTy, clang::VK_PRValue, clang::OK_Ordinary, loc,
        clang::FPOptionsOverride(), ctx.IntTy, ctx.IntTy);
  }
  clang::Stmt *addAssign(clang::VarDecl *var, int value, unsigned depth) {
    SourceLocation loc = next(depth);
    return addAssign(var, intLiteral(ctx, value, loc), loc);
  }

  /// `__attribute__((fallthrough));`
  clang::Stmt *fallthrough(unsigned depth) {
    SourceLocation loc = next(depth);
    const clang::Attr *attr = clang::FallThroughAttr::CreateImplicit(ctx);
    return clang::AttributedStmt::Create(ctx, loc, {attr},
                                         new (ctx) clang::NullStmt(loc));
  }

  clang::Stmt *nullStmt(unsigned depth) {
    return new (ctx) clang::NullStmt(next(depth));
  }

  clang::Stmt *breakStmt(unsigned depth) {
    return new (ctx) clang::BreakStmt(next(depth));
  }

  /// `return <var>;`
  clang::Stmt *returnVar(clang::VarDecl *var, unsigned depth) {
    SourceLocation loc = next(depth);
    return returns(ctx, readVar(ctx, var, loc), loc);
  }

  /// `return -<value>;`
  clang::Stmt *returnNegative(int value, unsigned depth) {
    SourceLocation loc = next(depth);
    clang::Expr *negated = clang::UnaryOperator::Create(
        ctx, intLiteral(ctx, value, loc), clang::UO_Minus, ctx.IntTy,
        clang::VK_PRValue, clang::OK_Ordinary, loc, /*CanOverflow=*/true,
        clang::FPOptionsOverride());
    return returns(ctx, negated, loc);
  }

  /// `case <value>:` labelling `sub`, located on its own line.
  clang::CaseStmt *caseLabel(int value, SourceLocation loc) {
    clang::Expr *literal = intLiteral(ctx, value, loc);
    clang::Expr *constant = clang::ConstantExpr::Create(
        ctx, literal,
        clang::APValue(llvm::APSInt(
            llvm::APInt(ctx.getIntWidth(ctx.IntTy), value, /*isSigned=*/true),
            /*isUnsigned=*/false)));
    clang::CaseStmt *label =
        clang::CaseStmt::Create(ctx, constant, nullptr, loc, {}, loc);
    cases.push_back(label);
    return label;
  }

  clang::DefaultStmt *defaultLabel(clang::Stmt *sub, SourceLocation loc) {
    auto *label = new (ctx) clang::DefaultStmt(loc, loc, sub);
    cases.push_back(label);
    return label;
  }

  /// `switch (<var>) <body>` over the case labels created since the last
  /// switch. Sema adds each label to the front of the switch's list as it
  /// parses it, so the list runs in reverse source order; so does this one.
  clang::SwitchStmt *switchStmt(clang::VarDecl *var, SourceLocation loc,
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
                                SourceLocation loc) {
    clang::Expr *decrement = clang::UnaryOperator::Create(
        ctx, ref(ctx, var, clang::VK_LValue, loc), clang::UO_PreDec, ctx.IntTy,
        clang::VK_PRValue, clang::OK_Ordinary, loc, /*CanOverflow=*/true,
        clang::FPOptionsOverride());
    clang::Expr *cond = clang::BinaryOperator::Create(
        ctx, decrement, intLiteral(ctx, 0, loc), clang::BO_GT, ctx.IntTy,
        clang::VK_PRValue, clang::OK_Ordinary, loc, clang::FPOptionsOverride());
    return new (ctx) clang::DoStmt(body, cond, loc, loc, loc);
  }

  /// `<var> <op> <value>` as an `int` condition.
  clang::Expr *compare(clang::VarDecl *var, clang::BinaryOperatorKind op,
                       int value, SourceLocation loc) {
    return clang::BinaryOperator::Create(
        ctx, readVar(ctx, var, loc), intLiteral(ctx, value, loc), op, ctx.IntTy,
        clang::VK_PRValue, clang::OK_Ordinary, loc, clang::FPOptionsOverride());
  }

  /// `if (<cond>) <then>`
  clang::Stmt *ifStmt(clang::Expr *cond, clang::Stmt *then,
                      SourceLocation loc) {
    return clang::IfStmt::Create(ctx, loc, clang::IfStatementKind::Ordinary,
                                 nullptr, nullptr, cond, loc, loc, then);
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
                         SourceLocation loc) {
    clang::LabelDecl *decl = labelDecl(name);
    decl->setLocation(loc);
    auto *stmt = new (ctx) clang::LabelStmt(loc, decl, sub);
    decl->setStmt(stmt);
    return stmt;
  }

  /// `goto <name>;`
  clang::Stmt *gotoStmt(llvm::StringRef name, SourceLocation loc) {
    return new (ctx) clang::GotoStmt(labelDecl(name), loc, loc);
  }

  /// Closes the function: `body` becomes its definition.
  void finish(llvm::ArrayRef<clang::Stmt *> body) {
    fn->setBody(compound(ctx, body, next(0)));
  }

  ASTContext &ctx;
  clang::FunctionDecl *fn = nullptr;

private:
  unsigned line = 0;
  llvm::SmallVector<clang::SwitchCase *, 64> cases;
  llvm::SmallVector<clang::LabelDecl *, 64> labels;
};

std::string labelName(unsigned index) {
  return ("L" + llvm::Twine(index)).str();
}

//===----------------------------------------------------------------------===//
// Switch chains (FR-198 plain path, FR-207 dispatch path)
//===----------------------------------------------------------------------===//

/// What follows each section's `acc += k + 1;` statement.
enum class SectionEnd { None, Fallthrough, Break };

/// How the labelled sections sit in the switch body.
enum class Layout {
  /// Every label a top-level child of the switch body (the plain path).
  Plain,
  /// Every label one bare compound down (`switch (x) { { case 0: ... } }`).
  Nested,
  /// Duff's device: `case 0: do { acc += 1; case 1: ... } while (--n > 0);`
  Duff,
  /// A statement, `acc += 100;`, before the first label.
  Prefix,
};

struct SwitchChain {
  unsigned cases;
  Layout layout;
  SectionEnd end;
  /// `case 0:` opens with `;` and `int carried = 7;`, a variable that C
  /// keeps live for the later cases.
  bool carriedDecl = false;
  /// Section 5 is entered through `again: if (acc < 0) goto again;`.
  bool againLabel = false;
  /// A final `default: break;` section.
  bool defaultBreak = false;
};

/// The nesting depth of a section's label and of its statements.
unsigned labelDepth(Layout layout) { return layout == Layout::Nested ? 3 : 1; }

/// The statements of section `k`, in order: the optional extras of case 0
/// and case 5, `acc += k + 1;`, and the section's end. With `sameLine` the
/// first statement shares the label's line (Duff's `case 0: do { acc += 1;`).
std::vector<clang::Stmt *> buildSection(Writer &w, clang::VarDecl *acc,
                                        const SwitchChain &spec, unsigned k,
                                        bool sameLine) {
  unsigned depth = labelDepth(spec.layout) + 1;
  std::vector<clang::Stmt *> section;
  if (k == 0 && spec.carriedDecl) {
    section.push_back(w.nullStmt(depth));
    clang::VarDecl *carried = nullptr;
    section.push_back(w.local("carried", 7, depth, carried));
  }
  if (k == 5 && spec.againLabel) {
    SourceLocation labelLoc = w.next(depth - 1);
    SourceLocation ifLoc = w.next(depth);
    clang::Stmt *retry = w.ifStmt(w.compare(acc, clang::BO_LT, 0, ifLoc),
                                  w.gotoStmt("again", ifLoc), ifLoc);
    section.push_back(w.labelStmt("again", retry, labelLoc));
  }
  int value = static_cast<int>(k) + 1;
  if (sameLine) {
    SourceLocation loc = w.here(depth);
    section.push_back(w.addAssign(acc, intLiteral(w.ctx, value, loc), loc));
  } else {
    section.push_back(w.addAssign(acc, value, depth));
  }
  bool last = k + 1 == spec.cases;
  if (spec.end == SectionEnd::Break)
    section.push_back(w.breakStmt(depth));
  else if (spec.end == SectionEnd::Fallthrough && (!last || spec.defaultBreak))
    section.push_back(w.fallthrough(depth));
  return section;
}

/// Wraps the flat label sequence of the switch body in `spec.layout`.
clang::Stmt *layOut(Writer &w, const SwitchChain &spec,
                    std::vector<clang::Stmt *> labelled,
                    SourceLocation switchLoc, SourceLocation nestLoc) {
  if (spec.layout == Layout::Nested)
    return compound(w.ctx, {compound(w.ctx, labelled, nestLoc)}, switchLoc);
  if (spec.layout != Layout::Duff)
    return compound(w.ctx, labelled, switchLoc);
  // Duff: `case 0:` labels a do-while whose body opens with case 0's own
  // statement and holds every later label.
  auto *head = llvm::cast<clang::CaseStmt>(labelled.front());
  labelled.front() = head->getSubStmt();
  SourceLocation whileLoc = w.next(2);
  head->setSubStmt(w.doWhileDecrement(compound(w.ctx, labelled, whileLoc),
                                      w.param(1), whileLoc));
  return compound(w.ctx, {head}, switchLoc);
}

/// int chain(int x[, int n]) {
///   int acc = 0;
///   switch (x) { <sections in `spec.layout`> }
///   return acc;
/// }
void buildSwitchChain(ASTContext &ctx, const SwitchChain &spec) {
  bool duff = spec.layout == Layout::Duff;
  std::vector<llvm::StringRef> params = {"x"};
  if (duff)
    params.push_back("n");
  Writer w(ctx, "chain", params);
  clang::VarDecl *acc = nullptr;
  clang::Stmt *accDecl = w.local("acc", 0, 1, acc);
  SourceLocation switchLoc = w.next(1);
  SourceLocation nestLoc;
  if (spec.layout == Layout::Nested)
    nestLoc = w.next(2);
  std::vector<clang::Stmt *> labelled;
  if (spec.layout == Layout::Prefix)
    labelled.push_back(w.addAssign(acc, 100, 2));
  for (unsigned k = 0; k < spec.cases; ++k) {
    clang::CaseStmt *label =
        w.caseLabel(static_cast<int>(k), w.next(labelDepth(spec.layout)));
    std::vector<clang::Stmt *> section =
        buildSection(w, acc, spec, k, duff && k == 0);
    label->setSubStmt(section.front());
    labelled.push_back(label);
    labelled.insert(labelled.end(), section.begin() + 1, section.end());
  }
  if (spec.defaultBreak) {
    SourceLocation loc = w.next(labelDepth(spec.layout));
    labelled.push_back(
        w.defaultLabel(w.breakStmt(labelDepth(spec.layout) + 1), loc));
  }
  clang::Stmt *body = layOut(w, spec, labelled, switchLoc, nestLoc);
  clang::Stmt *sw = w.switchStmt(w.param(0), switchLoc, body);
  clang::Stmt *ret = w.returnVar(acc, 1);
  w.finish({accDecl, sw, ret});
}

/// The switch family's legal twin; every node builder above is used, and
/// clang parses `kSwitchTwin` into the same tree.
void buildSwitchTwin(ASTContext &ctx) {
  Writer w(ctx, "chain", {"x", "n"});
  clang::VarDecl *acc = nullptr;
  clang::VarDecl *carried = nullptr;
  clang::Stmt *accDecl = w.local("acc", 0, 1, acc);
  clang::Stmt *carriedDecl = w.local("carried", 7, 1, carried);
  SourceLocation switchLoc = w.next(1);
  SourceLocation c0 = w.next(1);
  SourceLocation c0Stmt = w.next(2);
  clang::CaseStmt *case0 = w.caseLabel(0, c0);
  case0->setSubStmt(w.addAssign(acc, readVar(ctx, carried, c0Stmt), c0Stmt));
  clang::Stmt *fall = w.fallthrough(2);
  clang::CaseStmt *case1 = w.caseLabel(1, w.next(1));
  case1->setSubStmt(w.addAssign(acc, 2, 2));
  clang::Stmt *break1 = w.breakStmt(2);
  clang::CaseStmt *case2 = w.caseLabel(2, w.next(1));
  case2->setSubStmt(w.addAssign(acc, 3, 2));
  clang::Stmt *break2 = w.breakStmt(2);
  SourceLocation defaultLoc = w.next(1);
  clang::Stmt *byDefault = w.defaultLabel(w.breakStmt(2), defaultLoc);
  clang::Stmt *sw = w.switchStmt(
      w.param(0), switchLoc,
      compound(ctx, {case0, fall, case1, break1, case2, break2, byDefault},
               switchLoc));
  SourceLocation doLoc = w.next(1);
  clang::Stmt *loop = w.doWhileDecrement(
      compound(ctx, {w.addAssign(acc, 4, 2)}, doLoc), w.param(1), doLoc);
  clang::Stmt *ret = w.returnVar(acc, 1);
  w.finish({accDecl, carriedDecl, sw, loop, ret});
}

constexpr llvm::StringLiteral kSwitchTwin =
    "int chain(int x, int n) {\n"
    "  int acc = 0;\n"
    "  int carried = 7;\n"
    "  switch (x) {\n"
    "  case 0:\n"
    "    acc += carried;\n"
    "    __attribute__((fallthrough));\n"
    "  case 1:\n"
    "    acc += 2;\n"
    "    break;\n"
    "  case 2:\n"
    "    acc += 3;\n"
    "    break;\n"
    "  default:\n"
    "    break;\n"
    "  }\n"
    "  do {\n"
    "    acc += 4;\n"
    "  } while (--n > 0);\n"
    "  return acc;\n"
    "}\n";

template <unsigned Cases, Layout L, SectionEnd End, bool Carried = false,
          bool Again = false, bool Default = false>
void switchCase(ASTContext &ctx, bool twin) {
  if (twin) {
    buildSwitchTwin(ctx);
    return;
  }
  buildSwitchChain(ctx, SwitchChain{Cases, L, End, Carried, Again, Default});
}

//===----------------------------------------------------------------------===//
// goto ladders
//===----------------------------------------------------------------------===//

/// How control reaches the ladder's labels.
enum class Entry {
  /// `switch (sel) { case k: goto Lk; ... default: return -1; }`
  Switch,
  /// `if (sel == k) goto Lk;` for every k, then `return -1;`
  Ifs,
  /// Nothing: no `goto` names any label.
  None,
};

struct GotoLadder {
  unsigned labels;
  Entry entry;
  /// Every section ends in `return acc;` (and one more `return acc;`
  /// closes the function, as in the old test input).
  bool terminated = false;
};

/// int chain(int sel) {
///   int acc = 0;
///   <entry>
///   L0: acc += 1;  L1: acc += 2;  ...  [each followed by return acc;]
///   return acc;
/// }
void buildGotoLadder(ASTContext &ctx, const GotoLadder &spec) {
  Writer w(ctx, "chain", {"sel"});
  clang::VarDecl *acc = nullptr;
  std::vector<clang::Stmt *> body = {w.local("acc", 0, 1, acc)};
  if (spec.entry == Entry::Switch) {
    SourceLocation switchLoc = w.next(1);
    std::vector<clang::Stmt *> arms;
    for (unsigned k = 0; k < spec.labels; ++k) {
      SourceLocation loc = w.next(1);
      clang::CaseStmt *label = w.caseLabel(static_cast<int>(k), loc);
      label->setSubStmt(w.gotoStmt(labelName(k), loc));
      arms.push_back(label);
    }
    SourceLocation defaultLoc = w.next(1);
    arms.push_back(w.defaultLabel(w.returnNegative(1, 2), defaultLoc));
    body.push_back(
        w.switchStmt(w.param(0), switchLoc, compound(ctx, arms, switchLoc)));
  } else if (spec.entry == Entry::Ifs) {
    for (unsigned k = 0; k < spec.labels; ++k) {
      SourceLocation loc = w.next(1);
      body.push_back(w.ifStmt(
          w.compare(w.param(0), clang::BO_EQ, static_cast<int>(k), loc),
          w.gotoStmt(labelName(k), loc), loc));
    }
    body.push_back(w.returnNegative(1, 1));
  }
  for (unsigned k = 0; k < spec.labels; ++k) {
    SourceLocation loc = w.next(0);
    body.push_back(w.labelStmt(
        labelName(k),
        w.addAssign(acc, intLiteral(ctx, static_cast<int>(k) + 1, loc), loc),
        loc));
    if (spec.terminated)
      body.push_back(w.returnVar(acc, 1));
  }
  body.push_back(w.returnVar(acc, 1));
  w.finish(body);
}

/// The goto family's legal twin.
void buildGotoTwin(ASTContext &ctx) {
  Writer w(ctx, "chain", {"sel"});
  clang::VarDecl *acc = nullptr;
  clang::Stmt *accDecl = w.local("acc", 0, 1, acc);
  SourceLocation ifLoc = w.next(1);
  clang::Stmt *early = w.ifStmt(w.compare(w.param(0), clang::BO_EQ, 1, ifLoc),
                                w.gotoStmt("L1", ifLoc), ifLoc);
  SourceLocation switchLoc = w.next(1);
  SourceLocation c0 = w.next(1);
  clang::CaseStmt *case0 = w.caseLabel(0, c0);
  case0->setSubStmt(w.gotoStmt("L0", c0));
  SourceLocation c2 = w.next(1);
  clang::CaseStmt *case2 = w.caseLabel(2, c2);
  case2->setSubStmt(w.gotoStmt("L1", c2));
  SourceLocation defaultLoc = w.next(1);
  clang::Stmt *byDefault = w.defaultLabel(w.returnNegative(1, 2), defaultLoc);
  clang::Stmt *sw =
      w.switchStmt(w.param(0), switchLoc,
                   compound(ctx, {case0, case2, byDefault}, switchLoc));
  SourceLocation l0 = w.next(0);
  clang::Stmt *label0 =
      w.labelStmt("L0", w.addAssign(acc, intLiteral(ctx, 1, l0), l0), l0);
  SourceLocation guardLoc = w.next(1);
  clang::Stmt *guard = w.ifStmt(w.compare(acc, clang::BO_LT, 0, guardLoc),
                                w.gotoStmt("L1", guardLoc), guardLoc);
  clang::Stmt *ret0 = w.returnVar(acc, 1);
  SourceLocation l1 = w.next(0);
  clang::Stmt *label1 =
      w.labelStmt("L1", w.addAssign(acc, intLiteral(ctx, 2, l1), l1), l1);
  clang::Stmt *ret1 = w.returnVar(acc, 1);
  w.finish({accDecl, early, sw, label0, guard, ret0, label1, ret1});
}

constexpr llvm::StringLiteral kGotoTwin = "int chain(int sel) {\n"
                                          "  int acc = 0;\n"
                                          "  if (sel == 1)\n"
                                          "    goto L1;\n"
                                          "  switch (sel) {\n"
                                          "  case 0:\n"
                                          "    goto L0;\n"
                                          "  case 2:\n"
                                          "    goto L1;\n"
                                          "  default:\n"
                                          "    return -1;\n"
                                          "  }\n"
                                          "L0:\n"
                                          "  acc += 1;\n"
                                          "  if (acc < 0)\n"
                                          "    goto L1;\n"
                                          "  return acc;\n"
                                          "L1:\n"
                                          "  acc += 2;\n"
                                          "  return acc;\n"
                                          "}\n";

template <unsigned Labels, Entry E, bool Terminated = false>
void gotoCase(ASTContext &ctx, bool twin) {
  if (twin) {
    buildGotoTwin(ctx);
    return;
  }
  buildGotoLadder(ctx, GotoLadder{Labels, E, Terminated});
}

} // namespace

std::string chainCanvas() {
  std::string line(kCanvasColumns, ' ');
  line.push_back('\n');
  std::string canvas;
  canvas.reserve(line.size() * kCanvasLines);
  for (unsigned index = 0; index < kCanvasLines; ++index)
    canvas += line;
  return canvas;
}

void appendChainCases(std::vector<Case> &cases) {
  const std::vector<Case> chains = {
      // FR-207, the dispatch path (switch-dispatch-chain.test).
      {"switch-nested-chain", false,
       switchCase<33, Layout::Nested, SectionEnd::Fallthrough>, kSwitchTwin,
       true},
      {"switch-duff-chain", false,
       switchCase<33, Layout::Duff, SectionEnd::None>, kSwitchTwin, true},
      {"switch-prefix-chain", false,
       switchCase<33, Layout::Prefix, SectionEnd::None>, kSwitchTwin, true},
      {"switch-nested-at-limit", false,
       switchCase<32, Layout::Nested, SectionEnd::None>, kSwitchTwin, true},
      {"switch-nested-wide", false,
       switchCase<64, Layout::Nested, SectionEnd::Break>, kSwitchTwin, true},
      // FR-198, the plain path (switch-fallthrough-ladder-chain.test).
      {"switch-decl-chain", false,
       switchCase<40, Layout::Plain, SectionEnd::Fallthrough, true, false,
                  true>,
       kSwitchTwin, true},
      {"switch-label-chain", false,
       switchCase<40, Layout::Plain, SectionEnd::None, false, true, true>,
       kSwitchTwin, true},
      {"switch-decl-at-limit", false,
       switchCase<31, Layout::Plain, SectionEnd::None, true, false, true>,
       kSwitchTwin, true},
      // The goto ladder (goto-ladder-chain.test).
      {"goto-chain", false, gotoCase<33, Entry::Switch>, kGotoTwin, true},
      {"goto-if-chain", false, gotoCase<33, Entry::Ifs>, kGotoTwin, true},
      {"goto-at-limit", false, gotoCase<32, Entry::Switch>, kGotoTwin, true},
      {"goto-terminated", false, gotoCase<33, Entry::Switch, true>, kGotoTwin,
       true},
      {"goto-untargeted", false, gotoCase<33, Entry::None>, kGotoTwin, true},
  };
  cases.insert(cases.end(), chains.begin(), chains.end());
}

} // namespace emitrust_probe
