//===- emitrust-bx-dump.cpp - clang's JSON AST dump without library bodies
//-===//
//
// FR-296: a clang plugin that emitrust-bx loads into the clang++ driver it
// already runs (`-fplugin=emitrust-bx-dump.so -Xclang -add-plugin -Xclang
// bx-json`) in place of `-Xclang -ast-dump=json`. After Sema has finished
// (every diagnostic is out and every template the file uses is instantiated)
// it drops the BODY of each function declared in a system header and writes
// the translation unit with clang's own JSON dumper, so every other node is
// byte-for-byte what `-ast-dump=json` prints, in the same order (the
// dumper's "file only when it changes" location state included).
//
// Why that is safe: emitrust-bx imports only the main file and project
// headers. What it reads from a system header is declarations: names, ids,
// types, parameters, template arguments and specializations, namespaces,
// typedefs and records, std::numbers initializers. A library function's
// body is never imported, and nothing in it can be named from the main
// file. Why it matters: <print> (libstdc++ 15.2) dumps 526 MB of JSON, 59%
// of it library function bodies; without them clang writes and Python
// parses 216 MB.
//
//===----------------------------------------------------------------------===//

#include "clang/AST/ASTConsumer.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/Frontend/CompilerInstance.h"
#include "clang/Frontend/FrontendPluginRegistry.h"
#include "llvm/Support/raw_ostream.h"

#include <memory>
#include <string>
#include <vector>

namespace {

/// Drops the body of every function (template pattern and instantiation
/// alike, and the special members Sema defines implicitly) whose
/// declaration is in a system header.
class SystemBodyStripper
    : public clang::RecursiveASTVisitor<SystemBodyStripper> {
public:
  explicit SystemBodyStripper(const clang::SourceManager &sourceManager)
      : sourceManager(sourceManager) {}

  bool shouldVisitTemplateInstantiations() const { return true; }
  bool shouldVisitImplicitCode() const { return true; }

  bool VisitFunctionDecl(clang::FunctionDecl *function) const {
    if (function->doesThisDeclarationHaveABody() &&
        !function->isLateTemplateParsed() &&
        sourceManager.isInSystemHeader(function->getLocation()))
      function->setBody(nullptr);
    return true;
  }

private:
  const clang::SourceManager &sourceManager;
};

class BxJsonConsumer : public clang::ASTConsumer {
public:
  void HandleTranslationUnit(clang::ASTContext &context) override {
    // clang exits non-zero and emitrust-bx reports its diagnostics: there is
    // no AST to import.
    if (context.getDiagnostics().hasErrorOccurred())
      return;
    clang::TranslationUnitDecl *unit = context.getTranslationUnitDecl();
    SystemBodyStripper(context.getSourceManager()).TraverseDecl(unit);
    unit->dump(llvm::outs(), /*Deserialize=*/false, clang::ADOF_JSON);
  }
};

class BxJsonAction : public clang::PluginASTAction {
protected:
  std::unique_ptr<clang::ASTConsumer>
  CreateASTConsumer(clang::CompilerInstance &, llvm::StringRef) override {
    return std::make_unique<BxJsonConsumer>();
  }

  bool ParseArgs(const clang::CompilerInstance &,
                 const std::vector<std::string> &) override {
    return true;
  }

  ActionType getActionType() override { return AddAfterMainAction; }
};

const clang::FrontendPluginRegistry::Add<BxJsonAction>
    registration("bx-json", "emitrust-bx: JSON AST dump without the bodies "
                            "of system-header functions");

} // namespace
