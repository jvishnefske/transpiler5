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
#include "clang/Basic/SourceManager.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/Twine.h"

#include <array>
#include <utility>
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
      for (const clang::CXXCtorInitializer *init : ctor->inits()) {
        trees.push_back(init->getInit());
        memberInits.push_back(init);
      }
    return true;
  }
  bool VisitVarDecl(clang::VarDecl *var) {
    if (var->getInit())
      vars.push_back(var);
    return true;
  }
  bool VisitFieldDecl(clang::FieldDecl *field) {
    fields.push_back(field);
    if (field->hasInClassInitializer())
      trees.push_back(field->getInClassInitializer());
    return true;
  }

  std::vector<clang::Stmt *> trees;
  std::vector<clang::VarDecl *> vars;
  std::vector<clang::FieldDecl *> fields;
  std::vector<const clang::CXXCtorInitializer *> memberInits;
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

/// An initializer of `field`'s old type in `tree` (an implicit value
/// initialization in an aggregate's list, a construction in a constructor's
/// member initializer) takes its array type.
void retypeFieldInits(clang::Stmt *tree, const clang::FieldDecl *field,
                      clang::QualType oldType, clang::QualType type) {
  std::vector<clang::Stmt *> all;
  collect(tree, all);
  for (clang::Stmt *stmt : all) {
    auto *list = llvm::dyn_cast<clang::InitListExpr>(stmt);
    if (!list || list->getType()->getAsRecordDecl() != field->getParent() ||
        field->getFieldIndex() >= list->getNumInits())
      continue;
    if (auto *init = llvm::dyn_cast<clang::ImplicitValueInitExpr>(
            list->getInit(field->getFieldIndex()));
        init && init->getType() == oldType)
      init->setType(type);
  }
}

/// A constructor's member initializer of `field` constructs its new type.
void retypeMemberInits(const Roots &roots, const clang::FieldDecl *field,
                       clang::QualType type) {
  for (const clang::CXXCtorInitializer *init : roots.memberInits) {
    auto *construct =
        init->getMember() == field
            ? llvm::dyn_cast<clang::CXXConstructExpr>(init->getInit())
            : nullptr;
    if (construct)
      construct->setType(type);
  }
}

/// Every field annotated `[[clang::annotate("emitrust-probe array N")]]`
/// becomes `T field[N]`; such a field is never named by the twin (an
/// original that indexes it is not spelled this way), so only its
/// initializations change. Returns how many changed.
unsigned arrayizeFields(const ASTContext &ctx, const Roots &roots) {
  unsigned count = 0;
  for (clang::FieldDecl *field : roots.fields) {
    unsigned elements = 0;
    for (const auto *attr : field->specific_attrs<clang::AnnotateAttr>()) {
      llvm::StringRef text = attr->getAnnotation();
      if (text.consume_front(kArrayAnnotation))
        text.getAsInteger(10, elements);
    }
    if (!elements)
      continue;
    clang::QualType oldType = field->getType();
    clang::QualType type =
        ctx.getConstantArrayType(oldType, llvm::APInt(64, elements), nullptr,
                                 clang::ArraySizeModifier::Normal, 0);
    field->setType(type);
    field->setTypeSourceInfo(ctx.getTrivialTypeSourceInfo(type));
    field->dropAttr<clang::AnnotateAttr>();
    for (clang::Stmt *tree : roots.trees)
      retypeFieldInits(tree, field, oldType, type);
    for (clang::VarDecl *var : roots.vars) {
      retypeFieldInits(var->getInit(), field, oldType, type);
      // A constant initializer Sema already evaluated is evaluated again,
      // over the field's new type.
      if (clang::EvaluatedStmt *eval = var->getEvaluatedStmt()) {
        eval->WasEvaluated = false;
        eval->Evaluated = clang::APValue();
      }
    }
    retypeMemberInits(roots, field, type);
    ++count;
  }
  return count;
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
void localArrays(const ASTContext &ctx) {
  Roots roots;
  roots.TraverseDecl(ctx.getTranslationUnitDecl());
  ArrayTypes arrays;
  for (clang::Stmt *tree : roots.trees)
    arrayizeLocals(ctx, tree, arrays);
  if (unsigned fields = arrayizeFields(ctx, roots); arrays.empty() && !fields)
    llvm::report_fatal_error("no annotated local or field");
  for (clang::Stmt *tree : roots.trees)
    decayAddresses(ctx, tree, arrays);
}

//===----------------------------------------------------------------------===//
// Signatures: noexcept, by-value class parameters, unqualified calls
//===----------------------------------------------------------------------===//

constexpr llvm::StringLiteral kNoexceptAnnotation = "emitrust-probe noexcept";
constexpr llvm::StringLiteral kByValueAnnotation = "emitrust-probe by-value";

bool annotated(const clang::Decl *decl, llvm::StringRef text) {
  return llvm::any_of(decl->specific_attrs<clang::AnnotateAttr>(),
                      [text](const clang::AnnotateAttr *attr) {
                        return attr->getAnnotation() == text;
                      });
}

/// Every reference to `fn` in the unit takes its (new) type, and the decay
/// to a pointer over it the pointer type.
void retypeFunctionRefs(const ASTContext &ctx, const clang::FunctionDecl *fn) {
  Roots roots;
  roots.TraverseDecl(ctx.getTranslationUnitDecl());
  for (clang::Stmt *tree : roots.trees) {
    std::vector<clang::Stmt *> all;
    collect(tree, all);
    for (clang::Stmt *stmt : all) {
      auto *decay = llvm::dyn_cast<clang::ImplicitCastExpr>(stmt);
      if (!decay || decay->getCastKind() != clang::CK_FunctionToPointerDecay)
        continue;
      if (auto *ref = llvm::dyn_cast<clang::DeclRefExpr>(decay->getSubExpr());
          ref && ref->getDecl() == fn) {
        ref->setType(fn->getType());
        decay->setType(ctx.getPointerType(fn->getType()));
      }
    }
  }
}

/// The `noexcept` case. Static analysis reports a throw that can reach a
/// noexcept function (cpp:S3743) in every spelling. A twin annotates such a
/// function `[[clang::annotate("emitrust-probe noexcept")]]` and leaves the
/// specifier off; the case gives it `noexcept` -- the function type, and the
/// type of every reference to it -- as Sema types the original.
void noexceptFunctions(const ASTContext &ctx) {
  std::vector<clang::FunctionDecl *> changed;
  for (clang::Decl *decl : ctx.getTranslationUnitDecl()->decls()) {
    auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
    if (!fn || !annotated(fn, kNoexceptAnnotation))
      continue;
    const auto *proto = fn->getType()->castAs<clang::FunctionProtoType>();
    clang::FunctionProtoType::ExtProtoInfo info = proto->getExtProtoInfo();
    info.ExceptionSpec.Type = clang::EST_BasicNoexcept;
    fn->setType(ctx.getFunctionType(proto->getReturnType(),
                                    proto->getParamTypes(), info));
    fn->dropAttr<clang::AnnotateAttr>();
    changed.push_back(fn);
  }
  if (changed.empty())
    llvm::report_fatal_error("no function annotated noexcept");
  for (const clang::FunctionDecl *fn : changed)
    retypeFunctionRefs(ctx, fn);
}

/// `param`, a `const T &` the twin annotated, becomes the original's `T`
/// taken by value: the declaration, every reference (an lvalue of `T`, which
/// reaches a use that wants `const T` through the qualification adjustment
/// Sema adds), and the function type.
void byValue(const ASTContext &ctx, clang::FunctionDecl *fn,
             clang::ParmVarDecl *param) {
  clang::QualType constRef = param->getType()->getPointeeType();
  clang::QualType value = constRef.getUnqualifiedType();
  param->setType(value);
  param->setTypeSourceInfo(ctx.getTrivialTypeSourceInfo(value));
  param->dropAttr<clang::AnnotateAttr>();
  std::vector<clang::Stmt *> all;
  collect(fn->getBody(), all);
  for (clang::Stmt *stmt : all)
    for (clang::Stmt *&child : stmt->children()) {
      auto *ref = llvm::dyn_cast_or_null<clang::DeclRefExpr>(child);
      if (!ref || ref->getDecl() != param)
        continue;
      ref->setType(value);
      // Sema adjusts the object to the canonical record type, const.
      child = clang::ImplicitCastExpr::Create(
          ctx, ctx.getCanonicalType(value).withConst(), clang::CK_NoOp, ref,
          /*BasePath=*/nullptr, clang::VK_LValue, clang::FPOptionsOverride());
    }
  const auto *proto = fn->getType()->castAs<clang::FunctionProtoType>();
  std::vector<clang::QualType> params;
  for (const clang::ParmVarDecl *each : fn->parameters())
    params.push_back(each->getType());
  fn->setType(ctx.getFunctionType(proto->getReturnType(), params,
                                  proto->getExtProtoInfo()));
  retypeFunctionRefs(ctx, fn);
}

/// The `by-value` case. Static analysis asks for an expensive class
/// parameter to be taken by reference to const (cpp:S1238) in every by-value
/// spelling; a twin spells it `const T &` with
/// `[[clang::annotate("emitrust-probe by-value")]]`, and the case makes it
/// the original's by-value parameter (`byValue`).
void byValueParams(const ASTContext &ctx) {
  unsigned count = 0;
  for (clang::Decl *decl : ctx.getTranslationUnitDecl()->decls()) {
    auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
    if (!fn || !fn->doesThisDeclarationHaveABody())
      continue;
    for (clang::ParmVarDecl *param : fn->parameters())
      if (annotated(param, kByValueAnnotation)) {
        byValue(ctx, fn, param);
        ++count;
      }
  }
  if (!count)
    llvm::report_fatal_error("no parameter annotated by-value");
}

/// The `unqualified-ctor-calls` case. Static analysis reports a virtual
/// call from a constructor (cpp:S1699) in every unqualified spelling; a twin
/// qualifies it (`B::f()`, which Sema binds statically), and the case drops
/// the qualifier from every qualified call on the implicit object inside a
/// constructor body, giving the original's `f()`.
/// The qualified calls on the implicit object in `ctor`'s body, unqualified.
unsigned unqualifyCalls(const ASTContext &ctx,
                        const clang::CXXConstructorDecl *ctor) {
  unsigned count = 0;
  std::vector<clang::Stmt *> all;
  collect(ctor->getBody(), all);
  for (clang::Stmt *stmt : all) {
    auto *call = llvm::dyn_cast<clang::CXXMemberCallExpr>(stmt);
    const auto *member =
        call ? llvm::dyn_cast<clang::MemberExpr>(call->getCallee()) : nullptr;
    if (!member || !member->hasQualifier() ||
        !llvm::isa<clang::CXXThisExpr>(member->getBase()))
      continue;
    call->setCallee(clang::MemberExpr::Create(
        ctx, member->getBase(), member->isArrow(), member->getOperatorLoc(),
        clang::NestedNameSpecifierLoc(), clang::SourceLocation(),
        member->getMemberDecl(), member->getFoundDecl(),
        member->getMemberNameInfo(), /*TemplateArgs=*/nullptr,
        member->getType(), member->getValueKind(), member->getObjectKind(),
        member->isNonOdrUse()));
    ++count;
  }
  return count;
}

/// The qualified calls on the implicit object in `record`'s constructor
/// bodies, unqualified.
unsigned unqualifyRecordCalls(const ASTContext &ctx,
                              const clang::CXXRecordDecl *record) {
  unsigned count = 0;
  for (const clang::CXXConstructorDecl *ctor : record->ctors())
    if (ctor->doesThisDeclarationHaveABody())
      count += unqualifyCalls(ctx, ctor);
  return count;
}

void unqualifiedCtorCalls(const ASTContext &ctx) {
  unsigned count = 0;
  for (const clang::Decl *decl : ctx.getTranslationUnitDecl()->decls())
    if (const auto *record = llvm::dyn_cast<clang::CXXRecordDecl>(decl);
        record && record->isThisDeclarationADefinition())
      count += unqualifyRecordCalls(ctx, record);
  if (!count)
    llvm::report_fatal_error("no qualified call on the implicit object");
}

/// The `this-addr-of-deref` case. Static analysis reports `&*this` in every
/// spelling (cpp:S3491, cpp:S6225); a twin passes `this` where the original
/// passes `&*this` as a call argument inside a method annotated
/// `[[clang::annotate("emitrust-probe addr-of-deref-this")]]`, and the case
/// builds the address-of over the dereference, as Sema builds the original.
/// `&*self`, as Sema builds it.
clang::Expr *addressOfDeref(const ASTContext &ctx, clang::CXXThisExpr *self) {
  clang::QualType object = self->getType()->getPointeeType();
  auto *deref = clang::UnaryOperator::Create(
      ctx, self, clang::UO_Deref, object, clang::VK_LValue, clang::OK_Ordinary,
      self->getBeginLoc(), /*CanOverflow=*/false, clang::FPOptionsOverride());
  return clang::UnaryOperator::Create(
      ctx, deref, clang::UO_AddrOf, self->getType(), clang::VK_PRValue,
      clang::OK_Ordinary, self->getBeginLoc(), /*CanOverflow=*/false,
      clang::FPOptionsOverride());
}

/// Every `this` argument of a call in `body` becomes `&*this`; returns how
/// many.
unsigned derefThisArguments(const ASTContext &ctx, clang::Stmt *body) {
  unsigned count = 0;
  std::vector<clang::Stmt *> all;
  collect(body, all);
  for (clang::Stmt *stmt : all) {
    if (!llvm::isa<clang::CallExpr>(stmt))
      continue;
    for (clang::Stmt *arg : stmt->children()) {
      auto *cast = llvm::dyn_cast_or_null<clang::ImplicitCastExpr>(arg);
      if (auto *self =
              cast ? llvm::dyn_cast<clang::CXXThisExpr>(cast->getSubExpr())
                   : nullptr) {
        cast->setSubExpr(addressOfDeref(ctx, self));
        ++count;
      }
    }
  }
  return count;
}

void addrOfDerefThis(const ASTContext &ctx) {
  unsigned count = 0;
  for (clang::Decl *decl : ctx.getTranslationUnitDecl()->decls()) {
    const auto *record = llvm::dyn_cast<clang::CXXRecordDecl>(decl);
    if (!record || !record->isThisDeclarationADefinition())
      continue;
    for (clang::CXXMethodDecl *method : record->methods())
      if (annotated(method, "emitrust-probe addr-of-deref-this")) {
        method->dropAttr<clang::AnnotateAttr>();
        count += derefThisArguments(ctx, method->getBody());
      }
  }
  if (!count)
    llvm::report_fatal_error("no `this` argument in an annotated method");
}

/// The `assignment-argument` case. Static analysis reports an assignment
/// used as a value (cpp:S1121) in every spelling. A twin writes the
/// assignment as its own statement directly ahead of a `return` whose call
/// passes the assigned variable; the case moves the assignment into that
/// argument, where the original wrote `return take(b = a);`, and drops the
/// statement.
/// The variable `stmt` copy-assigns (`b = a;` names `b`), or null.
const clang::ValueDecl *assignedVariable(const clang::Stmt *stmt) {
  const auto *assign = llvm::dyn_cast<clang::CXXOperatorCallExpr>(stmt);
  if (!assign || assign->getOperator() != clang::OO_Equal)
    return nullptr;
  const auto *target =
      llvm::dyn_cast<clang::DeclRefExpr>(assign->getArg(0)->IgnoreImpCasts());
  return target ? target->getDecl() : nullptr;
}

/// The child slot in `tree` that first names `decl`, or null.
clang::Stmt **useOf(clang::Stmt *tree, const clang::ValueDecl *decl) {
  std::vector<clang::Stmt *> all;
  collect(tree, all);
  for (clang::Stmt *stmt : all)
    for (clang::Stmt *&child : stmt->children())
      if (const auto *use = llvm::dyn_cast_or_null<clang::DeclRefExpr>(child);
          use && use->getDecl() == decl)
        return &child;
  return nullptr;
}

/// The index of the first `return` in `items` that names the variable the
/// statement before it copy-assigns; 0 when there is none.
size_t foldableAt(const std::vector<clang::Stmt *> &items) {
  for (size_t index = 1; index < items.size(); ++index)
    if (const clang::ValueDecl *target = assignedVariable(items[index - 1]);
        target && llvm::isa<clang::ReturnStmt>(items[index]) &&
        useOf(items[index], target))
      return index;
  return 0;
}

/// Moves `fn`'s first copy assignment that a `return` naming its variable
/// follows into that use; false when there is none.
bool foldAssignment(const ASTContext &ctx, clang::FunctionDecl *fn) {
  auto *body = llvm::cast<clang::CompoundStmt>(fn->getBody());
  std::vector<clang::Stmt *> items(body->body_begin(), body->body_end());
  size_t at = foldableAt(items);
  if (!at)
    return false;
  *useOf(items[at], assignedVariable(items[at - 1])) = items[at - 1];
  items.erase(items.begin() + static_cast<std::ptrdiff_t>(at - 1));
  fn->setBody(compound(ctx, items, body->getLBracLoc()));
  return true;
}

void assignmentArgument(const ASTContext &ctx) {
  unsigned count = 0;
  for (clang::Decl *decl : ctx.getTranslationUnitDecl()->decls())
    if (auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
        fn && fn->doesThisDeclarationHaveABody() && foldAssignment(ctx, fn))
      ++count;
  if (!count)
    llvm::report_fatal_error("no assignment ahead of a return to move");
}

/// The member of `record` named `name` that takes one parameter and has the
/// constness of `like`, as the original's overload resolution picks it.
clang::CXXMethodDecl *sibling(const clang::CXXMethodDecl *like,
                              llvm::StringRef name) {
  const clang::CXXRecordDecl *record = like->getParent();
  for (clang::NamedDecl *found :
       record->lookup(&record->getASTContext().Idents.get(name)))
    if (auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(found);
        method && method->getNumParams() == 1 &&
        method->isConst() == like->isConst())
      return method;
  return nullptr;
}

/// The `map-probes` case. Static analysis reports `count(k)` and
/// `find(k) != end()` on an associative container (cpp:S6171) in every
/// spelling, though they are what a test of their lowering is about. A twin
/// calls `contains(k)` where the original calls `count(k)` and
/// `lower_bound(k)` where it calls `find(k)`: each pair takes the same key
/// argument, so the case only points the member expression at the
/// container's own `count` or `find` and gives the call that member's
/// result type.
/// Points `call` at the container member the original calls in place of
/// the twin's; false when `call` is not a twin's probe.
bool respellProbe(clang::CXXMemberCallExpr *call) {
  static constexpr std::array<std::pair<llvm::StringRef, llvm::StringRef>, 2>
      kRenames = {{{"contains", "count"}, {"lower_bound", "find"}}};
  const clang::CXXMethodDecl *callee = call->getMethodDecl();
  if (!callee || !callee->getIdentifier())
    return false;
  for (const auto &[from, to] : kRenames)
    if (clang::CXXMethodDecl *target =
            callee->getName() == from ? sibling(callee, to) : nullptr) {
      llvm::cast<clang::MemberExpr>(call->getCallee())->setMemberDecl(target);
      call->setType(target->getCallResultType());
      return true;
    }
  return false;
}

void mapProbes(const ASTContext &ctx) {
  unsigned count = 0;
  for (const clang::Decl *decl : ctx.getTranslationUnitDecl()->decls()) {
    const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
    if (!fn || !fn->doesThisDeclarationHaveABody() ||
        !ctx.getSourceManager().isInMainFile(fn->getLocation()))
      continue;
    std::vector<clang::Stmt *> all;
    collect(fn->getBody(), all);
    for (clang::Stmt *stmt : all)
      if (auto *call = llvm::dyn_cast<clang::CXXMemberCallExpr>(stmt);
          call && respellProbe(call))
        ++count;
  }
  if (!count)
    llvm::report_fatal_error("no contains or lower_bound call to respell");
}

/// The `implicit-conversions` case. Static analysis reports a conversion
/// function that is not `explicit` (cpp:S1709) in every spelling, though an
/// implicit use of one is what a test of its rejection is about. A twin
/// declares the conversion `explicit` and spells each use as
/// `static_cast<T>(x)` (a variable it initializes as `auto`); the case drops
/// the `explicit`, replaces each such cast with the user-defined conversion
/// clang builds under it, and gives the variable its deduced type, which is
/// the tree the original's implicit `T v = x;` parses to.
/// Every conversion function of `record` loses its `explicit`.
void dropExplicit(const clang::CXXRecordDecl *record) {
  for (clang::Decl *member : record->decls())
    if (auto *conversion = llvm::dyn_cast<clang::CXXConversionDecl>(member))
      conversion->setExplicitSpecifier(clang::ExplicitSpecifier(
          nullptr, clang::ExplicitSpecKind::ResolvedFalse));
}

/// Every `static_cast` through a conversion function in `body` becomes the
/// conversion under it; returns how many.
unsigned uncastConversions(clang::Stmt *body) {
  unsigned count = 0;
  std::vector<clang::Stmt *> all;
  collect(body, all);
  for (clang::Stmt *stmt : all)
    for (clang::Stmt *&child : stmt->children()) {
      auto *conversion =
          llvm::isa_and_nonnull<clang::CXXStaticCastExpr>(child)
              ? llvm::dyn_cast<clang::ImplicitCastExpr>(*child->child_begin())
              : nullptr;
      if (conversion &&
          conversion->getCastKind() == clang::CK_UserDefinedConversion) {
        conversion->setIsPartOfExplicitCast(false);
        child = conversion;
        ++count;
      }
    }
  return count;
}

/// A variable the twin declared `auto` over a cast now holds the implicit
/// conversion; it takes the type the original spelled, the deduced one.
void spellDeducedVar(const ASTContext &ctx, clang::VarDecl *var) {
  if (const auto *init =
          llvm::dyn_cast_or_null<clang::ImplicitCastExpr>(var->getInit());
      init && init->getCastKind() == clang::CK_UserDefinedConversion &&
      var->getType()->getContainedAutoType()) {
    clang::QualType spelled = var->getType().getCanonicalType();
    var->setType(spelled);
    var->setTypeSourceInfo(ctx.getTrivialTypeSourceInfo(spelled));
  }
}

/// Every such variable declared in `body`.
void spellDeducedVars(const ASTContext &ctx, clang::Stmt *body) {
  std::vector<clang::Stmt *> all;
  collect(body, all);
  for (const clang::Stmt *stmt : all) {
    const auto *declStmt = llvm::dyn_cast<clang::DeclStmt>(stmt);
    if (!declStmt)
      continue;
    for (clang::Decl *decl : declStmt->decls())
      if (auto *var = llvm::dyn_cast<clang::VarDecl>(decl))
        spellDeducedVar(ctx, var);
  }
}

void implicitConversions(const ASTContext &ctx) {
  unsigned count = 0;
  for (const clang::Decl *decl : ctx.getTranslationUnitDecl()->decls()) {
    if (const auto *record = llvm::dyn_cast<clang::CXXRecordDecl>(decl))
      dropExplicit(record);
    if (const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
        fn && fn->doesThisDeclarationHaveABody())
      if (unsigned changed = uncastConversions(fn->getBody())) {
        spellDeducedVars(ctx, fn->getBody());
        count += changed;
      }
  }
  if (!count)
    llvm::report_fatal_error("no static_cast through a conversion function");
}

/// The type `expr` has once a child's type changed, for the few expressions
/// that carry a qualifier up from a parameter's pointee; null for any other.
clang::QualType rederived(const ASTContext &ctx, const clang::Expr *expr) {
  if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(expr)) {
    if (cast->getCastKind() == clang::CK_LValueToRValue)
      return cast->getSubExpr()->getType().getUnqualifiedType();
    if (cast->getCastKind() == clang::CK_ArrayToPointerDecay)
      return ctx.getArrayDecayedType(cast->getSubExpr()->getType());
    return {};
  }
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(expr);
      member && member->isArrow()) {
    clang::Qualifiers quals =
        member->getBase()->getType()->getPointeeType().getQualifiers();
    return ctx.getQualifiedType(member->getMemberDecl()->getType(), quals);
  }
  return {};
}

/// The `const-pointee` case. Static analysis reports a cast that drops a
/// `const` (c:S859) in every spelling, though casting away a const window
/// is what a test of its rejection is about. A twin declares the parameter
/// the original takes as `const T *` as plain `T *`, annotated
/// `__attribute__((annotate("emitrust-probe const-pointee")))`, so its casts
/// drop nothing; the case gives the parameter its const pointee and carries
/// the qualifier up through the reads, member accesses and decays of it.
/// Every expression in `body` over `param` takes the type its operand's
/// change gives it, innermost first.
void retypeUses(const ASTContext &ctx, clang::Stmt *body,
                const clang::ParmVarDecl *param) {
  std::vector<clang::Stmt *> all;
  collect(body, all);
  llvm::DenseSet<const clang::Stmt *> changed;
  auto touches = [&changed](const clang::Stmt *child) {
    return changed.contains(child);
  };
  for (clang::Stmt *stmt : llvm::reverse(all)) {
    auto *expr = llvm::dyn_cast<clang::Expr>(stmt);
    clang::QualType now;
    if (const auto *ref = llvm::dyn_cast_or_null<clang::DeclRefExpr>(expr);
        ref && ref->getDecl() == param)
      now = param->getType();
    else if (expr && llvm::any_of(expr->children(), touches))
      now = rederived(ctx, expr);
    if (!now.isNull()) {
      expr->setType(now);
      changed.insert(expr);
    }
  }
}

/// `param` takes a const pointee, and its uses in `fn` follow; the function
/// type is rebuilt by the caller.
void constPointee(const ASTContext &ctx, const clang::FunctionDecl *fn,
                  clang::ParmVarDecl *param) {
  clang::QualType type =
      ctx.getPointerType(param->getType()->getPointeeType().withConst());
  param->setType(type);
  param->setTypeSourceInfo(ctx.getTrivialTypeSourceInfo(type));
  param->dropAttr<clang::AnnotateAttr>();
  retypeUses(ctx, fn->getBody(), param);
}

/// `fn`'s type, from its parameters' current types.
void retypeFunction(const ASTContext &ctx, clang::FunctionDecl *fn) {
  const auto *proto = fn->getType()->getAs<clang::FunctionProtoType>();
  if (!proto)
    return;
  std::vector<clang::QualType> params;
  for (const clang::ParmVarDecl *each : fn->parameters())
    params.push_back(each->getType());
  fn->setType(ctx.getFunctionType(proto->getReturnType(), params,
                                  proto->getExtProtoInfo()));
  retypeFunctionRefs(ctx, fn);
}

void constPointees(const ASTContext &ctx) {
  unsigned count = 0;
  for (clang::Decl *decl : ctx.getTranslationUnitDecl()->decls()) {
    auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
    if (!fn || !fn->doesThisDeclarationHaveABody())
      continue;
    for (clang::ParmVarDecl *param : fn->parameters())
      if (annotated(param, "emitrust-probe const-pointee")) {
        constPointee(ctx, fn, param);
        ++count;
      }
    retypeFunction(ctx, fn);
  }
  if (!count)
    llvm::report_fatal_error("no parameter annotated const-pointee");
}

} // namespace

void appendDeclarationCases(std::vector<Case> &cases) {
  cases.push_back(
      {"globals", true, nullptr, {}, false, nullptr, globalizeHolders});
  cases.push_back(
      {"variadic", false, nullptr, {}, false, nullptr, variadicDefinitions});
  cases.push_back({"local-arrays", true, nullptr, {}, false, localArrays});
  cases.push_back({"noexcept", true, nullptr, {}, false, noexceptFunctions});
  cases.push_back({"by-value", true, nullptr, {}, false, byValueParams});
  cases.push_back({"unqualified-ctor-calls",
                   true,
                   nullptr,
                   {},
                   false,
                   unqualifiedCtorCalls});
  cases.push_back(
      {"this-addr-of-deref", true, nullptr, {}, false, addrOfDerefThis});
  cases.push_back(
      {"assignment-argument", true, nullptr, {}, false, assignmentArgument});
  cases.push_back({"map-probes", true, nullptr, {}, false, mapProbes});
  cases.push_back(
      {"implicit-conversions", true, nullptr, {}, false, implicitConversions});
  cases.push_back({"const-pointee", true, nullptr, {}, false, constPointees});
}

} // namespace emitrust_probe
