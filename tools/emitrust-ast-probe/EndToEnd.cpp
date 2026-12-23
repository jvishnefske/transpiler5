//===- EndToEnd.cpp - a changed test input through emitrust-cc's tail -----===//
//
// An EndToEnd test is a byte-diff oracle: the crate emitted for a program is
// built and run, and its stdout must equal the clang-built native's. Some
// EndToEnd programs hang on a construct static analysis reports in every
// legal C spelling (an indeterminate pointer read, a 33-way dispatch, a label
// nothing jumps to). For those, the test keeps a Sonar-clean TWIN of the
// program and a mutation case (MutationCases.cpp) that changes the parsed
// twin into the original program in the clang AST; this file then runs the
// changed AST through the very tail `emitrust-cc --emit=crate` runs:
//
//   parse        buildProjectASTs, the parser emitrust-cc itself uses, so the
//                language, -std and warning flags are the driver's
//   import       importCProjectASTs, the functional core importCProject runs
//                after its own parse (same importer set-up and pre-passes)
//   lower        buildLoweringPipeline with external requirements lowered,
//                as emitrust-cc's runPipeline configures it
//   actor lift   the default (stage B) lift: the plan from the FR-40 item
//                graph of the same AST, attached and run as emitrust-cc does
//   render       selectCrateType(auto), renderCrateRoot, renderCargoToml
//
// `--emit=rust` prints the crate root, `--emit=crate -o DIR` writes the crate
// (the test builds it with emitrust-cc's own cargo command line), and
// `--emit=c` prints the changed unit back as C, which is how a test's
// expected stdout is regenerated from clang's build of the original program
// without keeping that program as a C file. With `--twin` the input is not
// changed, so a test can show this path prints byte for byte what
// `emitrust-cc --emit=rust` prints for the twin.
//
//===----------------------------------------------------------------------===//

#include "ProbeEndToEnd.h"

#include "../emitrust-cc/ActorLiftPlan.h"
#include "../emitrust-cc/ActorPlan.h"
#include "../emitrust-cc/CrateEmitter.h"
#include "EmitRust/ClangProjectParser.h"
#include "EmitRust/Conversion/ActorLift.h"
#include "EmitRust/Conversion/LoweringPipeline.h"
#include "EmitRust/ImportC.h"
#include "EmitRust/Project/ItemGraph.h"
#include "EmitRust/RustCasing.h"

#include "mlir/Dialect/SCF/IR/SCF.h"
#include "mlir/Dialect/UB/IR/UBOps.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/Pass/Pass.h"
#include "mlir/Pass/PassManager.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/StmtCXX.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Frontend/ASTUnit.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/raw_ostream.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace emitrust_probe {
namespace {

/// One diagnostic line as `file:line:col: severity: message`, the form
/// emitrust-cc prints.
void printDiagnostic(const mlir::Diagnostic &diag) {
  auto printOne = [](mlir::Location loc, llvm::StringRef severity,
                     llvm::StringRef message) {
    if (auto fileLoc = llvm::dyn_cast<mlir::FileLineColLoc>(loc))
      llvm::errs() << fileLoc.getFilename().getValue() << ":"
                   << fileLoc.getLine() << ":" << fileLoc.getColumn() << ": ";
    llvm::errs() << severity << ": " << message << "\n";
  };
  llvm::StringRef severity = "error";
  if (diag.getSeverity() == mlir::DiagnosticSeverity::Warning)
    severity = "warning";
  else if (diag.getSeverity() == mlir::DiagnosticSeverity::Note)
    severity = "note";
  else if (diag.getSeverity() == mlir::DiagnosticSeverity::Remark)
    severity = "remark";
  printOne(diag.getLocation(), severity, diag.str());
  for (const mlir::Diagnostic &note : diag.getNotes())
    printOne(note.getLocation(), "note", note.str());
}

/// The input's `#include` lines, in order: the C a test regenerates its
/// expected output from needs the same headers the twin names.
std::string includeLines(llvm::StringRef path) {
  llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> buffer =
      llvm::MemoryBuffer::getFile(path);
  std::string text;
  if (!buffer)
    return text;
  llvm::SmallVector<llvm::StringRef> lines;
  (*buffer)->getBuffer().split(lines, '\n');
  for (llvm::StringRef line : lines)
    if (line.ltrim().starts_with("#include"))
      text += line.str() + "\n";
  return text;
}

/// Appends the qualified name of each enum a `using enum` in `stmt` (a
/// declaration statement) names, in order.
void appendUsingEnumNames(const clang::Stmt *stmt,
                          std::vector<std::string> &names) {
  const auto *declStmt = llvm::dyn_cast<clang::DeclStmt>(stmt);
  if (!declStmt)
    return;
  for (const clang::Decl *inner : declStmt->decls())
    if (const auto *usingEnum = llvm::dyn_cast<clang::UsingEnumDecl>(inner))
      names.push_back(usingEnum->getEnumDecl()->getQualifiedNameAsString());
}

/// clang's declaration printer writes a `using enum` declaration inside a
/// function body as `using enum 0x<address>;`. Each one in `decl`'s text,
/// in order, is spelled with the qualified name of the enum it names.
std::string spellUsingEnums(const clang::Decl *decl, llvm::StringRef text) {
  std::vector<std::string> names;
  if (const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
      fn && fn->doesThisDeclarationHaveABody())
    for (const clang::Stmt *stmt : statementsOf(fn))
      appendUsingEnumNames(stmt, names);
  std::string out;
  llvm::StringRef rest = text;
  for (const std::string &name : names) {
    size_t at = rest.find("using enum 0x");
    if (at == llvm::StringRef::npos)
      break;
    size_t end = rest.find(';', at);
    out += rest.take_front(at).str() + "using enum " + name;
    rest = rest.drop_front(end);
  }
  return out + rest.str();
}

/// clang's declaration printer writes the structured binding of a range
/// `for` without its names (`for (auto : m)`). Each such loop in `decl`'s
/// text, in order, gets its binding's names back (`for (auto [k, v] : m)`).
std::string spellRangeBindings(const clang::Decl *decl, llvm::StringRef text,
                               const clang::PrintingPolicy &policy) {
  const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
  if (!fn || !fn->doesThisDeclarationHaveABody())
    return text.str();
  std::string out;
  llvm::StringRef rest = text;
  for (const clang::Stmt *stmt : statementsOf(fn)) {
    const auto *loop = llvm::dyn_cast<clang::CXXForRangeStmt>(stmt);
    const auto *binding =
        loop ? llvm::dyn_cast<clang::DecompositionDecl>(loop->getLoopVariable())
             : nullptr;
    if (!binding)
      continue;
    clang::PrintingPolicy bare = policy;
    bare.SuppressInitializers = true;
    std::string head;
    llvm::raw_string_ostream printed(head);
    binding->print(printed, bare);
    std::string spelled = "for (" + llvm::StringRef(head).rtrim().str();
    size_t at = rest.find(spelled + " : ");
    if (at == llvm::StringRef::npos)
      break;
    std::string names;
    for (const clang::BindingDecl *name : binding->bindings())
      names += (names.empty() ? "" : ", ") + name->getName().str();
    out += rest.take_front(at).str() + spelled + " [" + names + "]";
    rest = rest.drop_front(at + spelled.size());
  }
  return out + rest.str();
}

/// The changed unit as C: the include lines, then every declaration the
/// input file itself spells, printed by clang's declaration printer.
void printUnitAsC(const clang::ASTContext &ctx, llvm::StringRef input,
                  llvm::raw_ostream &os) {
  const clang::SourceManager &sm = ctx.getSourceManager();
  clang::PrintingPolicy policy(ctx.getLangOpts());
  // A tag defined inside a declaration (`typedef struct { ... } t;`) is
  // printed with that declaration, as clang's own unit printer groups them.
  clang::PrintingPolicy withTag = policy;
  withTag.IncludeTagDefinition = true;
  bool pendingTag = false;
  os << includeLines(input) << "\n";
  for (const clang::Decl *decl : ctx.getTranslationUnitDecl()->decls()) {
    if (decl->isImplicit() ||
        !sm.isInMainFile(sm.getExpansionLoc(decl->getLocation())))
      continue;
    if (const auto *tag = llvm::dyn_cast<clang::TagDecl>(decl);
        tag && !tag->isFreeStanding()) {
      pendingTag = true;
      continue;
    }
    std::string text;
    llvm::raw_string_ostream printed(text);
    decl->print(printed, pendingTag ? withTag : policy);
    os << spellRangeBindings(decl, spellUsingEnums(decl, text), policy);
    pendingTag = false;
    const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
    os << (fn && fn->doesThisDeclarationHaveABody() ? "\n" : ";\n");
  }
}

mlir::LogicalResult writeFile(llvm::StringRef path, llvm::StringRef content);

/// Parses `path` as emitrust-cc parses an input; null after a message.
std::unique_ptr<clang::ASTUnit>
parseLikeDriver(const std::string &path,
                llvm::ArrayRef<std::string> extraClangArgs = {}) {
  std::vector<std::unique_ptr<clang::ASTUnit>> asts;
  std::vector<std::string> sources;
  std::string databaseError;
  mlir::emitrust::ProjectParseError firstClangError;
  if (int status = mlir::emitrust::buildProjectASTs(
          {path}, extraClangArgs,
          /*compdb=*/"", asts, sources, databaseError, firstClangError);
      status != 0 || asts.size() != 1 || !asts.front() ||
      asts.front()->getDiagnostics().hasErrorOccurred()) {
    llvm::errs() << "error: cannot parse '" << path << "'\n";
    return nullptr;
  }
  return std::move(asts.front());
}

/// One line per enum of the unit (namespaces and linkage blocks included):
/// what an importer reads of it -- scoped, fixed, integer and promotion
/// types, and each enumerator's value with its signedness.
void enumShapes(const clang::DeclContext *dc,
                std::map<std::string, std::string, std::less<>> &out) {
  for (const clang::Decl *decl : dc->decls()) {
    if (const auto *ed = llvm::dyn_cast<clang::EnumDecl>(decl);
        ed && ed->isThisDeclarationADefinition()) {
      std::string text;
      llvm::raw_string_ostream os(text);
      os << (ed->isScoped() ? "scoped" : "unscoped") << " "
         << (ed->isFixed() ? "fixed" : "unfixed") << " '"
         << ed->getIntegerType().getAsString() << "' promotes '"
         << ed->getPromotionType().getAsString() << "'";
      for (const clang::EnumConstantDecl *constant : ed->enumerators())
        os << " " << constant->getName() << "="
           << llvm::toString(constant->getInitVal(), 10)
           << (constant->getInitVal().isUnsigned() ? "u" : "");
      out[ed->getQualifiedNameAsString()] = text;
    }
    if (llvm::isa<clang::NamespaceDecl, clang::LinkageSpecDecl>(decl))
      enumShapes(llvm::cast<clang::DeclContext>(decl), out);
  }
}

/// `--emit=check`: every function the case changed, printed back as C with
/// the rest of the unit and parsed again by clang the way emitrust-cc parses
/// the input, must have the same shape node for node (kinds, types, value
/// and cast kinds, names, literals) as the tree the case built. A function
/// the case left as the twin parsed it is clang's own tree already. This is
/// the builders' check against Sema, without the original program existing
/// as a file.
int checkReparse(const clang::ASTContext &ctx, llvm::StringRef input) {
  std::string text;
  llvm::raw_string_ostream os(text);
  printUnitAsC(ctx, input, os);
  llvm::SmallString<128> path;
  if (llvm::sys::fs::createTemporaryFile(
          "emitrust-probe-reparse",
          llvm::sys::path::extension(input).drop_front(), path) ||
      mlir::failed(writeFile(path, text))) {
    llvm::errs() << "error: cannot write the changed unit for the reparse\n";
    return 1;
  }
  // The printed unit lives in a temporary directory; its quoted includes
  // still resolve against the input's own directory.
  llvm::SmallString<128> inputDir(input);
  llvm::sys::path::remove_filename(inputDir);
  if (inputDir.empty())
    inputDir = ".";
  std::unique_ptr<clang::ASTUnit> reparsed =
      parseLikeDriver(std::string(path), {"-I" + std::string(inputDir.str())});
  llvm::sys::fs::remove(path);
  std::unique_ptr<clang::ASTUnit> twin = parseLikeDriver(input.str());
  if (!reparsed || !twin)
    return 1;
  std::map<std::string, std::string, std::less<>> before;
  std::map<std::string, std::string, std::less<>> after;
  for (auto &[name, shape] : functionShapes(twin->getASTContext()))
    before[name] = shape;
  for (auto &[name, shape] : functionShapes(reparsed->getASTContext()))
    after[name] = shape;
  bool same = true;
  for (const auto &[name, shape] : functionShapes(ctx)) {
    if (before[name] == shape)
      continue;
    llvm::outs() << "changed: " << name << "\n";
    if (after[name] != shape) {
      llvm::outs() << "case:\n" << shape << "reparsed:\n" << after[name];
      same = false;
    }
  }
  std::map<std::string, std::string, std::less<>> enumsBefore;
  std::map<std::string, std::string, std::less<>> enumsBuilt;
  std::map<std::string, std::string, std::less<>> enumsAfter;
  enumShapes(twin->getASTContext().getTranslationUnitDecl(), enumsBefore);
  enumShapes(ctx.getTranslationUnitDecl(), enumsBuilt);
  enumShapes(reparsed->getASTContext().getTranslationUnitDecl(), enumsAfter);
  for (const auto &[name, shape] : enumsBuilt) {
    if (enumsBefore[name] == shape)
      continue;
    llvm::outs() << "changed: enum " << name << ": " << shape << "\n";
    if (enumsAfter[name] != shape) {
      llvm::outs() << "reparsed: enum " << name << ": " << enumsAfter[name]
                   << "\n";
      same = false;
    }
  }
  llvm::outs() << (same ? "shape: match\n" : "shape: differs\n");
  return same ? 0 : 1;
}

/// The default actor lift, as emitrust-cc runs it on the source path: the
/// plan is a pure function of the FR-40 item graph, certified and attached
/// by the driver, and the lift pass rewrites only what is attributed.
mlir::LogicalResult runActorLift(mlir::ModuleOp moduleOp,
                                 mlir::MLIRContext &context,
                                 clang::ASTUnit *unit, llvm::StringRef input) {
  mlir::FailureOr<mlir::emitrust::ItemGraph> graph =
      mlir::emitrust::buildItemGraph(llvm::ArrayRef<clang::ASTUnit *>{unit});
  if (mlir::failed(graph)) {
    llvm::errs() << "error: --actor-lift cannot build the project item graph\n";
    return mlir::failure();
  }
  emitrustcc::ActorUnit actorUnit;
  actorUnit.sourcePaths.push_back(input.str());
  actorUnit.graphTexts.push_back(graph->print());
  emitrustcc::ActorPlan plan = emitrustcc::planActors(actorUnit, {});
  for (const std::string &note : plan.notes)
    llvm::errs() << "warning: actor plan: " << note << "\n";
  emitrustcc::ActorLiftAttachment attachment =
      emitrustcc::attachActorLiftAttributes(moduleOp, *graph, plan,
                                            /*preserveCNames=*/false);
  for (const emitrustcc::ActorLiftDemotion &demotion : attachment.demotions)
    llvm::errs() << "warning: actor plan: demoted " << demotion.actor << ": "
                 << demotion.reason << "\n";
  if (!attachment.attachedAny)
    return mlir::success();
  mlir::PassManager pm(&context, mlir::ModuleOp::getOperationName());
  pm.addPass(mlir::emitrust::createEmitRustActorLift());
  return pm.run(moduleOp);
}

mlir::LogicalResult writeFile(llvm::StringRef path, llvm::StringRef content) {
  std::error_code ec;
  llvm::raw_fd_ostream os(path, ec);
  if (ec) {
    llvm::errs() << "error: cannot write '" << path << "': " << ec.message()
                 << "\n";
    return mlir::failure();
  }
  os << content;
  return mlir::success();
}

/// Writes Cargo.toml and the crate root under `dir`, as emitCrate does.
mlir::LogicalResult writeCrate(mlir::ModuleOp moduleOp,
                               const EndToEndRequest &request,
                               emitrustcc::CrateType type,
                               llvm::StringRef root) {
  llvm::SmallString<256> srcDir(request.output);
  llvm::sys::path::append(srcDir, "src");
  if (std::error_code ec = llvm::sys::fs::create_directories(srcDir)) {
    llvm::errs() << "error: cannot create directory '" << srcDir
                 << "': " << ec.message() << "\n";
    return mlir::failure();
  }
  llvm::SmallString<256> tomlPath(request.output);
  llvm::sys::path::append(tomlPath, "Cargo.toml");
  llvm::SmallString<256> rootPath(srcDir);
  llvm::sys::path::append(rootPath, emitrustcc::crateRootFileName(type));
  std::string toml = emitrustcc::renderCargoToml(
      request.crateName, type, emitrustcc::hasAsyncActorRuntime(moduleOp),
      request.cAbiExports);
  if (mlir::failed(writeFile(tomlPath, toml)))
    return mlir::failure();
  return writeFile(rootPath, root);
}

} // namespace

int runEndToEnd(const Case &entry, const EndToEndRequest &request) {
  if (!entry.mutates()) {
    llvm::errs() << "error: case '" << entry.name
                 << "' builds its own unit; --emit needs a mutation case\n";
    return 2;
  }
  if (request.input.empty()) {
    llvm::errs() << "error: case '" << entry.name
                 << "' changes an input file; name one\n";
    return 2;
  }
  // emitrust-cc's naming defaults (FR-53 idiomatic rename on, FR-231
  // namespace modules off unless asked for), set before anything is named.
  mlir::emitrust::idiomaticRenameEnabled() = true;
  mlir::emitrust::namespaceModulesEnabled() = request.namespaceModules;
  std::vector<std::unique_ptr<clang::ASTUnit>> asts;
  std::vector<std::string> sources;
  std::string databaseError;
  mlir::emitrust::ProjectParseError firstClangError;
  int status = mlir::emitrust::buildProjectASTs(
      {request.input.str()}, /*extraClangArgs=*/{}, /*compdb=*/"", asts,
      sources, databaseError, firstClangError);
  if (status != 0 || asts.size() != 1 || !asts.front() ||
      asts.front()->getDiagnostics().hasErrorOccurred()) {
    llvm::errs() << "error: cannot parse '" << request.input << "'\n";
    return 2;
  }
  clang::ASTUnit *unit = asts.front().get();
  clang::ASTContext &ctx = unit->getASTContext();
  if (!request.twin) {
    if (entry.declare)
      entry.declare(ctx);
    else
      entry.change(ctx);
  }
  if (request.kind == EndToEndRequest::Kind::C) {
    printUnitAsC(ctx, request.input, llvm::outs());
    return 0;
  }
  if (request.kind == EndToEndRequest::Kind::Check)
    return checkReparse(ctx, request.input);
  if (request.kind == EndToEndRequest::Kind::ItemGraph) {
    // emitrust-cc --emit=item-graph: the FR-40 graph of the AST, printed.
    mlir::FailureOr<mlir::emitrust::ItemGraph> graph =
        mlir::emitrust::buildItemGraph(llvm::ArrayRef<clang::ASTUnit *>{unit});
    if (mlir::failed(graph)) {
      llvm::errs() << "error: cannot build the item graph\n";
      return 1;
    }
    llvm::outs() << graph->print();
    return 0;
  }

  mlir::MLIRContext context;
  context.getDiagEngine().registerHandler(
      [](mlir::Diagnostic &diag) { printDiagnostic(diag); });
  context.loadDialect<mlir::scf::SCFDialect, mlir::ub::UBDialect>();
  mlir::emitrust::ImportOptions options;
  // emitrust-cc's default --crate-type=auto policy.
  options.externalRequirements =
      request.library ? mlir::emitrust::ExternalRequirements::Trait
                      : mlir::emitrust::ExternalRequirements::TraitWhenLibrary;
  mlir::OwningOpRef<mlir::ModuleOp> module = mlir::emitrust::importCProjectASTs(
      {unit}, sources.front(), options, context);
  if (!module)
    return 1;
  mlir::PassManager pm(&context, mlir::ModuleOp::getOperationName());
  mlir::emitrust::LoweringPipelineOptions pipeline;
  pipeline.lowerExternalRequirements = true;
  mlir::emitrust::buildLoweringPipeline(pm, pipeline);
  if (mlir::failed(pm.run(*module)) ||
      mlir::failed(runActorLift(*module, context, unit, request.input)))
    return 1;
  emitrustcc::CrateType type = emitrustcc::selectCrateType(
      request.library ? emitrustcc::CrateTypeRequest::Lib
                      : emitrustcc::CrateTypeRequest::Auto,
      *module);
  mlir::FailureOr<std::string> root =
      emitrustcc::renderCrateRoot(*module, type, request.cAbiExports);
  if (mlir::failed(root))
    return 1;
  if (request.kind == EndToEndRequest::Kind::Rust) {
    llvm::outs() << *root;
    return 0;
  }
  return mlir::failed(writeCrate(*module, request, type, *root)) ? 1 : 0;
}

} // namespace emitrust_probe
