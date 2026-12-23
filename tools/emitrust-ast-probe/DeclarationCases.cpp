//===- DeclarationCases.cpp - namespace-scope variables from static members
//----===//
//
// Static analysis reports every variable of static storage duration at
// namespace scope that is not const (cpp:S5421), in every spelling: plain,
// `static`, inside a namespace or an anonymous one, `extern`. A C++ test
// whose subject is such a variable (a global a method reads or writes, a
// global of a class type the importer refuses, a written `static` the actor
// lift turns into an owner) therefore spells it in its Sonar-clean TWIN as a
// static data member of a holder class, which is not reported:
//
//   struct Globals {         // or StaticGlobals for `static` (internal)
//     static int g;          //   linkage in the original
//   };
//   ...
//   int Globals::g = 7;      // exactly where the original wrote `int g = 7;`
//
// The `globals` case changes the parsed twin back into the original program
// in the clang AST: every out-of-line definition of a holder's member becomes
// a namespace-scope variable of the same name, type, initializer and place
// (in the holder's own namespace), every reference to the member (`Globals::g`
// or, inside the holder, `g`) becomes an unqualified reference to that
// variable, and the holder classes disappear. Only the holder's spelling
// changes; the program is the one the original spelled.
//
//===----------------------------------------------------------------------===//

#include "ProbeNodes.h"

#include "clang/AST/Attr.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/Stmt.h"
#include "clang/Basic/Builtins.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/Twine.h"

#include <vector>

namespace emitrust_probe {
namespace {

using clang::ASTContext;

constexpr llvm::StringLiteral kHolder = "Globals";
constexpr llvm::StringLiteral kStaticHolder = "StaticGlobals";

bool isHolder(const clang::Decl *decl) {
  const auto *record = llvm::dyn_cast<clang::CXXRecordDecl>(decl);
  return record && record->getIdentifier() &&
         (record->getName() == kHolder || record->getName() == kStaticHolder);
}

/// Every expression tree the unit holds outside a statement of another tree:
/// function bodies (template instantiations and implicit members included),
/// constructor initializers, variable initializers and default member
/// initializers.
class Roots : public clang::RecursiveASTVisitor<Roots> {
public:
  bool shouldVisitTemplateInstantiations() const { return true; }
  bool shouldVisitImplicitCode() const { return true; }

  bool VisitFunctionDecl(clang::FunctionDecl *fn) {
    if (fn->doesThisDeclarationHaveABody())
      trees.push_back(fn->getBody());
    if (const auto *ctor = llvm::dyn_cast<clang::CXXConstructorDecl>(fn))
      for (const clang::CXXCtorInitializer *init : ctor->inits())
        trees.push_back(init->getInit());
    return true;
  }
  bool VisitVarDecl(clang::VarDecl *var) {
    if (var->getInit())
      vars.push_back(var);
    return true;
  }
  bool VisitFieldDecl(const clang::FieldDecl *field) {
    if (field->hasInClassInitializer())
      trees.push_back(field->getInClassInitializer());
    return true;
  }

  std::vector<clang::Stmt *> trees;
  std::vector<clang::VarDecl *> vars;
};

/// The namespace-scope variable that replaces each holder member, keyed by
/// every declaration of the member.
using Replacements = llvm::DenseMap<const clang::Decl *, clang::VarDecl *>;

clang::Expr *replacement(ASTContext &ctx, const Replacements &map,
                         clang::Stmt *stmt) {
  auto *use = llvm::dyn_cast_or_null<clang::DeclRefExpr>(stmt);
  if (!use)
    return nullptr;
  auto found = map.find(use->getDecl());
  if (found == map.end())
    return nullptr;
  // `ns::Globals::g` names the original's `ns::g`: the holder's own
  // component goes, any namespace prefix in front of it stays.
  clang::NestedNameSpecifierLoc qualifier;
  if (const clang::NestedNameSpecifier *written = use->getQualifier())
    if (clang::NestedNameSpecifier *outer = written->getPrefix()) {
      clang::NestedNameSpecifierLocBuilder builder;
      builder.MakeTrivial(ctx, outer, clang::SourceRange());
      qualifier = builder.getWithLocInContext(ctx);
    }
  auto *ref = clang::DeclRefExpr::Create(
      ctx, qualifier, clang::SourceLocation(), found->second,
      /*RefersToEnclosingVariableOrCapture=*/false, use->getLocation(),
      use->getType(), use->getValueKind());
  return ref;
}

void replaceIn(ASTContext &ctx, const Replacements &map, clang::Stmt *stmt) {
  if (!stmt)
    return;
  for (clang::Stmt *&child : stmt->children()) {
    if (clang::Expr *ref = replacement(ctx, map, child))
      child = ref;
    else
      replaceIn(ctx, map, child);
  }
}

/// The out-of-line definition of a holder member, or null.
clang::VarDecl *memberDefinition(clang::Decl *decl) {
  auto *var = llvm::dyn_cast<clang::VarDecl>(decl);
  if (!var || !var->isStaticDataMember() || !var->isOutOfLine())
    return nullptr;
  return isHolder(llvm::cast<clang::Decl>(var->getDeclContext())) ? var
                                                                  : nullptr;
}

/// The namespace-scope variable for `definition`, declared where it stands
/// in `dc` and initialized as it was.
clang::VarDecl *globalFor(ASTContext &ctx, clang::DeclContext *dc,
                          clang::VarDecl *definition) {
  const auto *holder =
      llvm::cast<clang::CXXRecordDecl>(definition->getDeclContext());
  clang::StorageClass storage =
      holder->getName() == kStaticHolder ? clang::SC_Static : clang::SC_None;
  auto *var = clang::VarDecl::Create(
      ctx, dc, definition->getOuterLocStart(), definition->getLocation(),
      definition->getIdentifier(), definition->getType(),
      definition->getTypeSourceInfo(), storage);
  var->setInitStyle(definition->getInitStyle());
  var->setInit(definition->getInit());
  if (definition->isUsed())
    var->setIsUsed();
  var->setReferenced(definition->isReferenced());
  return var;
}

/// Rebuilds `dc`'s declaration list in order with every holder dropped and
/// every holder member definition replaced by its namespace-scope variable;
/// recurses into nested namespaces.
void globalizeIn(ASTContext &ctx, clang::DeclContext *dc, Replacements &map) {
  std::vector<clang::Decl *> order(dc->decls_begin(), dc->decls_end());
  bool changed = false;
  std::vector<clang::Decl *> rebuilt;
  for (clang::Decl *decl : order) {
    if (auto *ns = llvm::dyn_cast<clang::NamespaceDecl>(decl))
      globalizeIn(ctx, ns, map);
    if (isHolder(decl)) {
      changed = true;
      continue;
    }
    if (clang::VarDecl *definition = memberDefinition(decl)) {
      clang::VarDecl *var = globalFor(ctx, dc, definition);
      for (const clang::VarDecl *redecl : definition->redecls())
        map[redecl] = var;
      rebuilt.push_back(var);
      changed = true;
      continue;
    }
    rebuilt.push_back(decl);
  }
  if (!changed)
    return;
  for (clang::Decl *decl : order)
    dc->removeDecl(decl);
  for (clang::Decl *decl : rebuilt)
    dc->addDecl(decl);
}

/// The `globals` case (see the file comment).
void globalizeHolders(ASTContext &ctx) {
  Replacements map;
  globalizeIn(ctx, ctx.getTranslationUnitDecl(), map);
  if (map.empty())
    llvm::report_fatal_error("no Globals or StaticGlobals member definition");
  Roots roots;
  roots.TraverseDecl(ctx.getTranslationUnitDecl());
  for (clang::Stmt *tree : roots.trees)
    replaceIn(ctx, map, tree);
  for (clang::VarDecl *var : roots.vars) {
    if (clang::Expr *ref = replacement(ctx, map, var->getInit()))
      var->setInit(ref);
    else
      replaceIn(ctx, map, var->getInit());
  }
}

//===----------------------------------------------------------------------===//
// Variadic definitions
//===----------------------------------------------------------------------===//

constexpr llvm::StringLiteral kBodyPrefix = "va_def_";
constexpr llvm::StringLiteral kStartMarker = "va_start_of";

/// The implicit declaration Sema makes for a builtin the first time a call
/// names it: extern, prototyped, BuiltinAttr and NoThrowAttr, outside every
/// declaration list.
clang::FunctionDecl *builtinDecl(ASTContext &ctx, unsigned id,
                                 llvm::StringRef name) {
  ASTContext::GetBuiltinTypeError error = ASTContext::GE_None;
  clang::QualType type = ctx.GetBuiltinType(id, error);
  if (error != ASTContext::GE_None)
    llvm::report_fatal_error(llvm::Twine("no builtin type for ") + name);
  auto *fn = clang::FunctionDecl::Create(
      ctx, ctx.getTranslationUnitDecl(), clang::SourceLocation(),
      clang::SourceLocation(), clang::DeclarationName(&ctx.Idents.get(name)),
      type, /*TInfo=*/nullptr, clang::SC_Extern);
  fn->setImplicit();
  std::vector<clang::ParmVarDecl *> params;
  for (clang::QualType param :
       type->castAs<clang::FunctionProtoType>()->param_types()) {
    auto *decl = clang::ParmVarDecl::Create(
        ctx, fn, clang::SourceLocation(), clang::SourceLocation(), nullptr,
        param, /*TInfo=*/nullptr, clang::SC_None, /*DefArg=*/nullptr);
    decl->setImplicit();
    params.push_back(decl);
  }
  fn->setParams(params);
  fn->addAttr(clang::BuiltinAttr::CreateImplicit(ctx, id));
  fn->addAttr(clang::NoThrowAttr::CreateImplicit(ctx));
  return fn;
}

/// `va_start_of(ap, last)` -- the twin's stand-in, a call of an ordinary
/// variadic prototype -- becomes `__builtin_va_start(ap, last)` as Sema
/// builds it: the builtin's callee, the decayed `ap`, and `last` the bare
/// parameter reference.
clang::Expr *vaStart(const ASTContext &ctx, clang::FunctionDecl *builtin,
                     clang::Stmt *stmt) {
  auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(stmt);
  if (const clang::FunctionDecl *callee =
          call ? call->getDirectCallee() : nullptr;
      !callee || !callee->getIdentifier() || callee->getName() != kStartMarker)
    return nullptr;
  auto *ref = clang::DeclRefExpr::Create(
      ctx, clang::NestedNameSpecifierLoc(), clang::SourceLocation(), builtin,
      /*RefersToEnclosingVariableOrCapture=*/false, call->getBeginLoc(),
      ctx.BuiltinFnTy, clang::VK_PRValue);
  clang::Expr *fnPtr = implicitCast(ctx, ctx.getPointerType(builtin->getType()),
                                    clang::CK_BuiltinFnToFnPtr, ref);
  std::vector args = {call->getArg(0), call->getArg(1)->IgnoreImpCasts()};
  return clang::CallExpr::Create(ctx, fnPtr, args, ctx.VoidTy,
                                 clang::VK_PRValue, call->getRParenLoc(),
                                 clang::FPOptionsOverride());
}

void replaceVaStarts(const ASTContext &ctx, clang::FunctionDecl *builtin,
                     clang::Stmt *stmt) {
  if (!stmt)
    return;
  for (clang::Stmt *&child : stmt->children()) {
    if (clang::Expr *start = vaStart(ctx, builtin, child))
      child = start;
    else
      replaceVaStarts(ctx, builtin, child);
  }
}

using FunctionMap = llvm::DenseMap<const clang::Decl *, clang::FunctionDecl *>;

/// Every reference in `tree` to a declaration of `map`'s keys names the
/// mapped function instead.
void retargetIn(clang::Stmt *tree, const FunctionMap &map) {
  std::vector<clang::Stmt *> all;
  collect(tree, all);
  for (clang::Stmt *stmt : all) {
    auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(stmt);
    if (!ref)
      continue;
    if (auto found = map.find(ref->getDecl()); found != map.end())
      ref->setDecl(found->second);
  }
}

/// The same, for every tree of the unit.
void retargetFunctionRefs(const ASTContext &ctx, const FunctionMap &map) {
  Roots roots;
  roots.TraverseDecl(ctx.getTranslationUnitDecl());
  for (clang::Stmt *tree : roots.trees)
    retargetIn(tree, map);
  for (clang::VarDecl *var : roots.vars)
    retargetIn(var->getInit(), map);
}

/// The `variadic` case. A variadic DEFINITION is reported in every spelling
/// (c:S923, cpp:S923); a variadic prototype is not. The twin declares the
/// original's variadic prototype `int f(int n, ...);` (with the original's
/// `static`, if any) and, directly after it, the body as
/// `int va_def_f(int n) { ... }` (never `static`), spelling `va_start(ap, n)`
/// as a call of the prototype `void va_start_of(va_list, ...)`. The case
/// gives each `va_def_<name>` the name and the variadic type of the
/// prototype in front of it, removes that prototype and the stand-in's
/// declaration (references to the prototype now name the definition, which
/// is the original's single declaration), and builds each `va_start_of`
/// call as the `__builtin_va_start` call Sema builds.
void variadicDefinitions(ASTContext &ctx) {
  clang::TranslationUnitDecl *unit = ctx.getTranslationUnitDecl();
  std::vector<clang::Decl *> order(unit->decls_begin(), unit->decls_end());
  FunctionMap retarget;
  std::vector<clang::Decl *> drop;
  std::vector<clang::FunctionDecl *> renamed;
  clang::FunctionDecl *builtin = nullptr;
  for (size_t index = 0; index < order.size(); ++index) {
    auto *fn = llvm::dyn_cast<clang::FunctionDecl>(order[index]);
    if (fn && fn->getIdentifier() && fn->getName() == kStartMarker) {
      drop.push_back(fn);
      continue;
    }
    if (!fn || !fn->getIdentifier() ||
        !fn->getName().starts_with(kBodyPrefix) ||
        !fn->doesThisDeclarationHaveABody())
      continue;
    auto *prototype =
        index ? llvm::dyn_cast<clang::FunctionDecl>(order[index - 1]) : nullptr;
    if (llvm::StringRef name = fn->getName().drop_front(kBodyPrefix.size());
        !prototype || !prototype->getIdentifier() ||
        prototype->getName() != name || !prototype->isVariadic())
      llvm::report_fatal_error(llvm::Twine("no variadic prototype '") + name +
                               "' in front of '" + fn->getName() + "'");
    fn->setDeclName(prototype->getDeclName());
    fn->setType(prototype->getType());
    // The prototype carries the original's linkage (`static` for a file-local
    // definition); the body is spelled without it, so it is not an unused
    // file-local function in the twin.
    fn->setStorageClass(prototype->getStorageClass());
    renamed.push_back(fn);
    retarget[prototype] = fn;
    drop.push_back(prototype);
    if (!builtin)
      builtin = builtinDecl(ctx, clang::Builtin::BI__builtin_va_start,
                            "__builtin_va_start");
    replaceVaStarts(ctx, builtin, fn->getBody());
  }
  if (retarget.empty())
    llvm::report_fatal_error("no va_def_ definition");
  retargetFunctionRefs(ctx, retarget);
  for (clang::Decl *decl : drop)
    unit->removeDecl(decl);
  // Name lookup finds each definition under its new name, as it finds the
  // original's.
  for (clang::FunctionDecl *fn : renamed)
    unit->makeDeclVisibleInContext(fn);
}

//===----------------------------------------------------------------------===//
// Local arrays
//===----------------------------------------------------------------------===//

constexpr llvm::StringLiteral kArrayAnnotation = "emitrust-probe array ";

/// The element count a local's `[[clang::annotate("emitrust-probe array
/// N")]]` asks for, or 0.
unsigned annotatedCount(const clang::VarDecl *var) {
  for (const auto *attr : var->specific_attrs<clang::AnnotateAttr>()) {
    llvm::StringRef text = attr->getAnnotation();
    unsigned count = 0;
    if (text.consume_front(kArrayAnnotation) && !text.getAsInteger(10, count))
      return count;
  }
  return 0;
}

using ArrayTypes = llvm::DenseMap<const clang::VarDecl *, clang::QualType>;

/// `&a` (or `(&a)` as a subscript's base) naming one of `arrays`, or null.
clang::DeclRefExpr *addressedArray(clang::Stmt *stmt,
                                   const ArrayTypes &arrays) {
  auto *expr = llvm::dyn_cast_or_null<clang::Expr>(stmt);
  if (!expr)
    return nullptr;
  if (auto *paren = llvm::dyn_cast<clang::ParenExpr>(expr))
    expr = paren->getSubExpr();
  const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(expr);
  if (!unary || unary->getOpcode() != clang::UO_AddrOf)
    return nullptr;
  auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(unary->getSubExpr());
  const auto *var =
      ref ? llvm::dyn_cast<clang::VarDecl>(ref->getDecl()) : nullptr;
  return var && arrays.count(var) ? ref : nullptr;
}

/// `var` becomes `T var[count]`: its declaration, and a default construction
/// (constructing the array) or an initializer (the list `{init}`).
clang::QualType arrayize(const ASTContext &ctx, clang::VarDecl *var,
                         unsigned count) {
  clang::QualType type =
      ctx.getConstantArrayType(var->getType(), llvm::APInt(64, count), nullptr,
                               clang::ArraySizeModifier::Normal, 0);
  var->setType(type);
  var->setTypeSourceInfo(ctx.getTrivialTypeSourceInfo(type));
  var->dropAttr<clang::AnnotateAttr>();
  if (auto *construct =
          llvm::dyn_cast_or_null<clang::CXXConstructExpr>(var->getInit())) {
    construct->setType(type);
  } else if (clang::Expr *init = var->getInit()) {
    auto *list = new (ctx) clang::InitListExpr(ctx, init->getBeginLoc(), {init},
                                               init->getEndLoc());
    list->setType(type);
    var->setInit(list);
    var->setInitStyle(clang::VarDecl::CInit);
  }
  return type;
}

/// Every annotated local declared in `tree`, arrayized.
void arrayizeLocals(const ASTContext &ctx, clang::Stmt *tree,
                    ArrayTypes &arrays) {
  std::vector<clang::Stmt *> all;
  collect(tree, all);
  for (clang::Stmt *stmt : all) {
    const auto *declStmt = llvm::dyn_cast<clang::DeclStmt>(stmt);
    if (!declStmt)
      continue;
    for (clang::Decl *decl : declStmt->decls()) {
      auto *var = llvm::dyn_cast<clang::VarDecl>(decl);
      if (unsigned count = var ? annotatedCount(var) : 0)
        arrays[var] = arrayize(ctx, var, count);
    }
  }
}

/// Every `&a` in `tree` naming one of `arrays` becomes the decay of `a`.
void decayAddresses(const ASTContext &ctx, clang::Stmt *tree,
                    const ArrayTypes &arrays) {
  std::vector<clang::Stmt *> all;
  collect(tree, all);
  for (clang::Stmt *stmt : all)
    for (clang::Stmt *&child : stmt->children()) {
      clang::DeclRefExpr *ref = addressedArray(child, arrays);
      if (!ref)
        continue;
      auto *var = llvm::cast<clang::VarDecl>(ref->getDecl());
      auto *array = clang::DeclRefExpr::Create(
          ctx, clang::NestedNameSpecifierLoc(), clang::SourceLocation(), var,
          /*RefersToEnclosingVariableOrCapture=*/false, ref->getLocation(),
          arrays.lookup(var), clang::VK_LValue);
      child = implicitCast(ctx, llvm::cast<clang::Expr>(child)->getType(),
                           clang::CK_ArrayToPointerDecay, array);
    }
}

/// The `local-arrays` case. Static analysis reports a C array in every C++
/// spelling (cpp:S5945, an alias included). A twin declares each such local
/// as ONE element, annotated `[[clang::annotate("emitrust-probe array N")]]`,
/// and reaches it only as `&a` -- `(&a)[0]` for the original's `a[0]`, `&a`
/// where the original's array decays. The case gives each annotated local the
/// type `T[N]` (an initializer becomes the one-element list `{init}`, a
/// default construction constructs the array) and turns every `&a` into the
/// array-to-pointer decay of `a`, as Sema builds `a[0]` and a decaying `a`.
void localArrays(ASTContext &ctx) {
  Roots roots;
  roots.TraverseDecl(ctx.getTranslationUnitDecl());
  ArrayTypes arrays;
  for (clang::Stmt *tree : roots.trees)
    arrayizeLocals(ctx, tree, arrays);
  if (arrays.empty())
    llvm::report_fatal_error("no annotated local");
  for (clang::Stmt *tree : roots.trees)
    decayAddresses(ctx, tree, arrays);
}

} // namespace

void appendDeclarationCases(std::vector<Case> &cases) {
  cases.push_back(
      {"globals", true, nullptr, {}, false, nullptr, globalizeHolders});
  cases.push_back(
      {"variadic", false, nullptr, {}, false, nullptr, variadicDefinitions});
  cases.push_back(
      {"local-arrays", true, nullptr, {}, false, nullptr, localArrays});
}

} // namespace emitrust_probe
