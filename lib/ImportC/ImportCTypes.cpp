//===- ImportCTypes.cpp - C type mapping for the importer -----*- C++ -*-===//
//
// Part of the EmitRust project.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
/// \file
/// CImporter's C-to-MLIR type mapping: mapType/mapParamType/
/// mapStructFieldType, the classifyPointerReturn/classifyPointerParams/
/// classifyFnPtrPointerResult pointer-shape classification family, and the
/// small location/system-header utilities. Split out of ImportC.cpp by pure
/// code motion (W1.6); see CImporterInternal.h for the CImporter class
/// declaration this file implements.
//
//===----------------------------------------------------------------------===//

#include "CImporterInternal.h"

#include "llvm/Support/SaveAndRestore.h"

using namespace mlir;

//===----------------------------------------------------------------------===//
// Locations and types
//===----------------------------------------------------------------------===//

Location CImporter::translateLoc(clang::SourceLocation sourceLoc) {
  MLIRContext *context = builder.getContext();
  if (sourceLoc.isInvalid())
    return UnknownLoc::get(context);
  const clang::SourceManager &sourceManager = astContext().getSourceManager();
  clang::PresumedLoc presumed = sourceManager.getPresumedLoc(sourceLoc);
  if (presumed.isInvalid())
    return UnknownLoc::get(context);
  return FileLineColLoc::get(StringAttr::get(context, presumed.getFilename()),
                             presumed.getLine(), presumed.getColumn());
}

bool CImporter::isSystemHeaderDecl(const clang::Decl *decl) const {
  const clang::SourceManager &sourceManager = astContext().getSourceManager();
  clang::SourceLocation loc =
      sourceManager.getExpansionLoc(decl->getLocation());
  return loc.isValid() && sourceManager.isInSystemHeader(loc);
}

LogicalResult CImporter::rejectSystemHeaderUse(Location loc,
                                               llvm::StringRef what,
                                               llvm::StringRef name) {
  return emitError(loc) << "unsupported: " << what << " '" << name
                        << "' declared in a system header; not part of the "
                           "supported C subset";
}

/// FR-75: whether every direct call site of `func` in the translation unit
/// passes an admissible byte view at `index` with one consistent element
/// (recorded in `elem`), and at least one such call exists.
static bool voidParamCalledOnlyWithByteViews(clang::ASTContext &context,
                                             const clang::FunctionDecl *func,
                                             unsigned index,
                                             clang::QualType &elem) {
  bool sawCall = false;
  for (const clang::Decl *decl : context.getTranslationUnitDecl()->decls()) {
    const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
    if (!fn || !fn->doesThisDeclarationHaveABody())
      continue;
    if (!voidParamCallSitesAllByteViews(fn->getBody(), func, index, elem,
                                        sawCall))
      return false;
  }
  return sawCall && !elem.isNull();
}

LogicalResult CImporter::mapFnPtrInputs(const clang::FunctionProtoType *proto,
                                        Location loc, bool classifyComponents,
                                        SmallVectorImpl<Type> &inputs) {
  if (proto->isVariadic())
    return emitError(loc) << "unsupported: variadic function pointer type";
  for (clang::QualType param : proto->getParamTypes()) {
    bool sliceComponent = false;
    bool structRefComponent = false;
    if (classifyComponents && isDataPointer(param)) {
      clang::QualType pointee = param.getCanonicalType()->getPointeeType();
      sliceComponent = pointee.getCanonicalType()->isArithmeticType();
      // FR-102: a COMPLETE record pointee takes the ordinary
      // struct-pointer parameter mapping. The completeness test is the
      // gate, not an afterthought — routing an incomplete pointee into
      // `mapParamType` would replace the frontier's pointer residual
      // with the incomplete-struct wording.
      const auto *recordType =
          pointee.getCanonicalType()->getAs<clang::RecordType>();
      if (!sliceComponent && recordType)
        structRefComponent = recordType->getDecl()->getDefinition() != nullptr;
    }
    FailureOr<Type> mapped = failure();
    if (sliceComponent)
      mapped = mapParamType(param, loc, ParamKind::Slice);
    else if (structRefComponent)
      mapped = mapParamType(param, loc, ParamKind::ScalarRef);
    else
      mapped = mapType(param, loc);
    if (failed(mapped))
      return failure();
    if (!emitrust::FnPtrType::isValidComponentType(*mapped))
      return emitError(loc) << "unsupported: function pointer parameter type";
    inputs.push_back(*mapped);
  }
  return success();
}

LogicalResult CImporter::mapFnPtrResult(const clang::FunctionType *fnType,
                                        Location loc,
                                        SmallVectorImpl<Type> &results) {
  clang::QualType returnType = fnType->getReturnType();
  if (isDataPointer(returnType)) {
    // A data-pointer fn-ptr result (CTS-S, 00089) is representable
    // only when every possible target erases it to one global base;
    // the result then erases from the fn_ptr signature too, and
    // indirect calls route to the base (`erasedGlobalReturnCallBase`).
    if (failed(classifyFnPtrPointerResult(fnType, loc)))
      return failure();
    return success();
  }
  FailureOr<Type> mapped = mapType(returnType, loc);
  if (failed(mapped))
    return failure();
  if (!emitrust::FnPtrType::isValidComponentType(*mapped))
    return emitError(loc) << "unsupported: function pointer result type";
  results.push_back(*mapped);
  return success();
}

bool CImporter::isVaListCanonicalType(clang::QualType canonical) const {
  const clang::ASTContext &context = astContext();
  if (context.hasSameType(canonical,
                          context.getBuiltinVaListType().getCanonicalType()))
    return true;
  if (const auto *record = canonical->getAs<clang::RecordType>())
    if (const clang::Decl *tag = context.getVaListTagDecl())
      if (record->getDecl()->getCanonicalDecl() == tag->getCanonicalDecl())
        return true;
  return false;
}

FailureOr<Type> CImporter::mapBuiltinType(const clang::BuiltinType *builtin,
                                          clang::QualType canonical,
                                          Location loc) {
  switch (builtin->getKind()) {
  case clang::BuiltinType::Bool:
    return Type(builder.getI1Type());
  case clang::BuiltinType::Char_S:
  case clang::BuiltinType::SChar:
    return Type(builder.getIntegerType(8));
  case clang::BuiltinType::Short:
    return Type(builder.getIntegerType(16));
  case clang::BuiltinType::Int:
    return Type(builder.getIntegerType(32));
  // FR-56: `long` maps by the TARGET's width, not a hardcoded 64 — a
  // forwarded `-m32` triple makes it 4 bytes, and on 32-bit Darwin
  // triples `size_t` is spelled `unsigned long` (where 32-bit Linux
  // spells it `unsigned int`), so the hardcoded width would leak ui64
  // into every sizeof fold there. 64-bit targets are unchanged.
  case clang::BuiltinType::Long:
    return Type(builder.getIntegerType(astContext().getTypeSize(canonical)));
  case clang::BuiltinType::LongLong:
    return Type(builder.getIntegerType(64));
  case clang::BuiltinType::Float:
    return Type(builder.getF32Type());
  case clang::BuiltinType::Double:
    return Type(builder.getF64Type());
  // CTS 00204 / C99-8 policy: `long double` maps to f64, the same type
  // as `double`.
  case clang::BuiltinType::LongDouble:
    return Type(builder.getF64Type());
  // Unsigned types map to MLIR unsigned (not signless) integers so the
  // Rust emitter renders them as `uN`; arith ops require signless
  // operands, so all arithmetic on these goes through emitrust ops.
  case clang::BuiltinType::Char_U:
  case clang::BuiltinType::UChar:
    return Type(
        IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned));
  case clang::BuiltinType::UShort:
    return Type(
        IntegerType::get(builder.getContext(), 16, IntegerType::Unsigned));
  case clang::BuiltinType::UInt:
    return Type(
        IntegerType::get(builder.getContext(), 32, IntegerType::Unsigned));
  case clang::BuiltinType::ULong:
    return Type(IntegerType::get(builder.getContext(),
                                 astContext().getTypeSize(canonical),
                                 IntegerType::Unsigned));
  case clang::BuiltinType::ULongLong:
    return Type(
        IntegerType::get(builder.getContext(), 64, IntegerType::Unsigned));
  default:
    break;
  }
  return emitError(loc) << "unsupported builtin type '"
                        << llvm::Twine(canonical.getAsString()) << "'";
}

FailureOr<Type> CImporter::mapRecordType(const clang::RecordDecl *decl,
                                         clang::QualType canonical,
                                         Location loc) {
  // W2.3 STL recognition: a record living in namespace `std` is diverted
  // BEFORE the generic path below ever calls `importRecord`.
  if (decl->isInStdNamespace())
    return mapStdLibraryType(decl, loc);
  // A union imports as a one-field struct (see `collectUnionSlot`), so
  // it maps to the same `!emitrust.struct` any record does; shapes the
  // one-slot model cannot represent are rejected by the import below.
  const clang::RecordDecl *definition = decl->getDefinition();
  if (!definition)
    return emitError(loc) << "unsupported: incomplete struct type";
  // CTS-BR (00216): a u8-only aggregate is padding-free by construction
  // and imports as a BYTE REGION — a plain `!emitrust.array<Nxui8>`
  // where N == sizeof (a flexible array member contributes zero) — and
  // NO struct_def is ever emitted for the record.
  if (isByteRegionRecord(definition)) {
    uint64_t bytes = astContext().getTypeSizeInChars(canonical).getQuantity();
    return Type(emitrust::ArrayType::get(
        builder.getContext(), bytes,
        IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned)));
  }
  if (failed(importRecord(definition, loc)))
    return failure();
  // The type name is resolved after the import: a block-scope record
  // maps to its mangled per-declaration name (see localRecordNames), a
  // file-scope record to the collision-resolved name assigned by
  // `structSymbolName` during the import, and a bare anonymous struct
  // to its synthesized shape-keyed name.
  std::string structName = emittedRecordName(definition);
  if (structName.empty())
    return emitError(loc) << "unsupported: anonymous struct type";
  return Type(emitrust::StructType::get(builder.getContext(), structName));
}

FailureOr<Type>
CImporter::mapConstantArrayType(const clang::ConstantArrayType *array,
                                clang::QualType canonical, Location loc) {
  // CTS-BR (00216): an array of byte-region records flattens to ONE
  // region of n*sizeof bytes — elements are consecutive padding-free
  // byte runs, so the flat region preserves every offset.
  if (isByteRegionAggregate(canonical)) {
    uint64_t bytes = astContext().getTypeSizeInChars(canonical).getQuantity();
    if (bytes > 0)
      return Type(emitrust::ArrayType::get(
          builder.getContext(), bytes,
          IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned)));
  }
  FailureOr<Type> element = mapType(array->getElementType(), loc);
  if (failed(element))
    return failure();
  uint64_t size = array->getSize().getZExtValue();
  if (size == 0)
    return emitError(loc) << "unsupported: zero-length array";
  return Type(emitrust::ArrayType::get(builder.getContext(), size, *element));
}

FailureOr<Type> CImporter::mapEnumType(const clang::EnumType *enumType,
                                       Location loc) {
  const clang::EnumDecl *definition = enumType->getDecl()->getDefinition();
  if (!definition)
    return emitError(loc) << "unsupported: incomplete enum type";
  // Anonymous enums are plain `int` everywhere else in the importer
  // (enumerator references become `i32` constants at their use sites), so
  // a value of anonymous enum type is a plain `i32`.
  if (definition->getName().empty())
    return Type(builder.getIntegerType(32));
  if (failed(importEnum(definition, loc)))
    return failure();
  return Type(
      emitrust::EnumType::get(builder.getContext(), enumRustName(definition)));
}

FailureOr<Type> CImporter::mapFunctionPointerType(clang::QualType canonical,
                                                  Location loc) {
  const auto *fnType =
      canonical->getPointeeType()->castAs<clang::FunctionType>();
  const bool classifyComponents =
      !astContext().getLangOpts().CPlusPlus && !mappingFnPtrComponent;
  llvm::SaveAndRestore<bool> componentGuard(mappingFnPtrComponent, true);
  SmallVector<Type> inputs;
  if (const auto *proto = llvm::dyn_cast<clang::FunctionProtoType>(fnType);
      proto && failed(mapFnPtrInputs(proto, loc, classifyComponents, inputs)))
    return failure();
  SmallVector<Type> results;
  clang::QualType returnType = fnType->getReturnType();
  if (!returnType->isVoidType() && failed(mapFnPtrResult(fnType, loc, results)))
    return failure();
  return Type(emitrust::FnPtrType::get(builder.getContext(), inputs, results));
}

FailureOr<Type> CImporter::mapType(clang::QualType type, Location loc) {
  clang::QualType canonical = type.getCanonicalType();

  // C99-7 qualifier policy.
  if (canonical.isVolatileQualified())
    return emitError(loc) << "unsupported: volatile-qualified type";
  if (canonical->isAtomicType())
    return emitError(loc) << "unsupported: _Atomic-qualified type";
  // FR-48: a C++ reference.
  if (canonical->isRValueReferenceType())
    return emitError(loc)
           << "unsupported: rvalue reference types are not yet supported";
  if (canonical->isReferenceType())
    return emitError(loc)
           << "unsupported: reference types are not yet supported";
  // C99-37: va_list is a PERMANENT rejection.
  if (isVaListCanonicalType(canonical))
    return emitError(loc) << "unsupported: va_list type";

  if (const auto *builtin =
          llvm::dyn_cast<clang::BuiltinType>(canonical.getTypePtr()))
    return mapBuiltinType(builtin, canonical, loc);

  if (const auto *record =
          llvm::dyn_cast<clang::RecordType>(canonical.getTypePtr()))
    return mapRecordType(record->getDecl(), canonical, loc);

  if (const clang::ConstantArrayType *array =
          astContext().getAsConstantArrayType(canonical))
    return mapConstantArrayType(array, canonical, loc);

  if (const auto *enumType =
          llvm::dyn_cast<clang::EnumType>(canonical.getTypePtr()))
    return mapEnumType(enumType, loc);

  // Function pointers are ordinary `!emitrust.fn_ptr` values (rendered
  // `Option<fn(...)>`), legal as locals, globals, struct fields,
  // parameters, and results alike; they must be recognized before the
  // general pointer rejection below.
  if (canonical->isFunctionPointerType())
    return mapFunctionPointerType(canonical, loc);

  // A FILE* is an owned function-local stream handle (C99-48); any other
  // position (array element, return type, ...) that maps its type keeps
  // this located rejection.
  if (isFilePtrType(canonical))
    return emitError(loc)
           << "unsupported: FILE* is only supported as a function-local "
              "variable";
  if (canonical->isPointerType())
    return emitError(loc)
           << "unsupported: pointer type outside a parameter position";
  if (canonical->isArrayType())
    return emitError(loc) << "unsupported: non-constant array size";
  return emitError(loc) << "unsupported type '"
                        << llvm::Twine(canonical.getAsString()) << "'";
}

//===----------------------------------------------------------------------===//
// W2.3: STL recognition (std::vector<T>, std::string)
//===----------------------------------------------------------------------===//

std::optional<std::string> CImporter::rustSpellingForElementType(Type type) {
  if (auto opaque = llvm::dyn_cast<emitrust::OpaqueType>(type)) {
    // W2.21: a `Box<T>` (std::unique_ptr) NEVER composes into another
    // recognized container. This is the wave's mandatory CONTAINER SCREEN
    // and it is deliberately central: every other family
    // (vector/pair/optional/map value) reaches its element spelling
    // through this one function, so refusing `Box<` here keeps
    // `std::vector<std::unique_ptr<T>>`, `std::optional<std::unique_ptr<T>>`
    // and `std::pair<int, std::unique_ptr<T>>` located rejections instead
    // of silently admitting `Vec<Box<T>>`-shaped surface the wave never
    // spiked (the move/clone question at every element read is real and
    // unanswered). `std::array` maps its element directly and needs its
    // own copy of this screen.
    if (opaque.getValue().starts_with("Box<"))
      return std::nullopt;
    return opaque.getValue().str();
  }
  if (auto structType = llvm::dyn_cast<emitrust::StructType>(type))
    return structType.getName().str();
  if (llvm::isa<Float32Type>(type))
    return std::string("f32");
  if (llvm::isa<Float64Type>(type))
    return std::string("f64");
  if (auto intType = llvm::dyn_cast<IntegerType>(type)) {
    if (intType.getWidth() == 1)
      return std::string("bool");
    bool isUnsigned = intType.isUnsigned();
    switch (intType.getWidth()) {
    case 8:
      return isUnsigned ? std::string("u8") : std::string("i8");
    case 16:
      return isUnsigned ? std::string("u16") : std::string("i16");
    case 32:
      return isUnsigned ? std::string("u32") : std::string("i32");
    case 64:
      return isUnsigned ? std::string("u64") : std::string("i64");
    default:
      break;
    }
  }
  return std::nullopt;
}

Type CImporter::parseStlElementType(llvm::StringRef spelling) {
  MLIRContext *context = builder.getContext();
  // W2.21: EVERY opaque family `rustSpellingForElementType` can produce
  // must round-trip back to an `OpaqueType` here. Before this wave only
  // `String`/`Vec<` did; `Option<`, `BTreeMap<` and `BTreeSet<` fell into
  // the "trusted to be a struct name" tail below and would have come back
  // as a bogus `!emitrust.struct<"Option<i32>">`. Not reachable as a bug
  // before (no container ever nested one), but `Box<` would have inherited
  // it, so the whole set is listed rather than a fourth special case added.
  if (spelling == "String" || spelling.starts_with("Vec<") ||
      spelling.starts_with("Option<") || spelling.starts_with("BTreeMap<") ||
      spelling.starts_with("BTreeSet<") || spelling.starts_with("Box<"))
    return emitrust::OpaqueType::get(context, spelling);
  if (spelling == "bool")
    return builder.getI1Type();
  if (spelling == "f32")
    return builder.getF32Type();
  if (spelling == "f64")
    return builder.getF64Type();
  bool isUnsigned = spelling.starts_with("u");
  unsigned width = 0;
  if ((spelling.starts_with("i") || spelling.starts_with("u")) &&
      !spelling.substr(1).getAsInteger(10, width)) {
    switch (width) {
    case 8:
    case 16:
    case 32:
    case 64:
      return isUnsigned
                 ? IntegerType::get(context, width, IntegerType::Unsigned)
                 : builder.getIntegerType(width);
    default:
      break;
    }
  }
  // Anything else is trusted to be a struct name (StructType performs no
  // cross-checking against its referenced symbol either, per its own
  // documentation).
  if (spelling.empty())
    return Type();
  return emitrust::StructType::get(context, spelling);
}

bool CImporter::isStdArrayRecordType(clang::QualType type) {
  const auto *record = type.getCanonicalType()->getAs<clang::RecordType>();
  if (!record)
    return false;
  const clang::RecordDecl *decl = record->getDecl();
  return decl->isInStdNamespace() && decl->getIdentifier() &&
         decl->getName() == "array";
}

/// W2.21: whether `type` is a `std::unique_ptr<T, D>` specialization. The
/// libstdc++-15 spelling a `auto p = std::make_unique<T>(...)` VarDecl
/// carries is the alias sugar `__detail::__unique_ptr_t<T>`, so the probe
/// always goes through the CANONICAL record (whose name is still
/// "unique_ptr").
bool CImporter::isStdUniquePtrRecordType(clang::QualType type) {
  const auto *record = type.getCanonicalType()->getAs<clang::RecordType>();
  if (!record)
    return false;
  const clang::RecordDecl *decl = record->getDecl();
  return decl->isInStdNamespace() && decl->getIdentifier() &&
         decl->getName() == "unique_ptr";
}

bool CImporter::isStdPairRecordType(clang::QualType type) {
  const auto *record = type.getCanonicalType()->getAs<clang::RecordType>();
  if (!record)
    return false;
  const clang::RecordDecl *decl = record->getDecl();
  return decl->isInStdNamespace() && decl->getIdentifier() &&
         decl->getName() == "pair";
}

bool CImporter::isStdOptionalRecordType(clang::QualType type) {
  const auto *record = type.getCanonicalType()->getAs<clang::RecordType>();
  if (!record)
    return false;
  const clang::RecordDecl *decl = record->getDecl();
  return decl->isInStdNamespace() && decl->getIdentifier() &&
         decl->getName() == "optional";
}

bool CImporter::isStdStringViewRecordType(clang::QualType type) {
  const auto *record = type.getCanonicalType()->getAs<clang::RecordType>();
  if (!record)
    return false;
  const clang::RecordDecl *decl = record->getDecl();
  return decl->isInStdNamespace() && decl->getIdentifier() &&
         decl->getName() == "basic_string_view";
}

bool CImporter::isStdVariantRecordType(clang::QualType type) {
  const auto *record = type.getCanonicalType()->getAs<clang::RecordType>();
  if (!record)
    return false;
  const clang::RecordDecl *decl = record->getDecl();
  return decl->isInStdNamespace() && decl->getIdentifier() &&
         decl->getName() == "variant";
}

bool CImporter::isStlOpaqueType(Type type) {
  auto opaque = llvm::dyn_cast<emitrust::OpaqueType>(type);
  return opaque && (opaque.getValue() == "String" ||
                    opaque.getValue().starts_with("Vec<") ||
                    opaque.getValue().starts_with("Option<") ||
                    opaque.getValue().starts_with("BTreeMap<") ||
                    opaque.getValue().starts_with("BTreeSet<") ||
                    opaque.getValue().starts_with("Box<"));
}

/// W2.21: whether `type` is the `Box<T>` opaque `std::unique_ptr<T>` maps
/// to. Split out for the same reason `isStlMapOpaque` was: the family gates
/// answer differently for a Box (its "methods" are the payload's, reached
/// through Deref, not a container vocabulary).
bool CImporter::isStlBoxOpaque(Type type) {
  auto opaque = llvm::dyn_cast<emitrust::OpaqueType>(type);
  return opaque && opaque.getValue().starts_with("Box<");
}

/// W2.21: the mapped payload type of a `Box<T>` opaque, or a null Type if
/// the spelling fails to round-trip.
Type CImporter::stlBoxPayloadType(emitrust::OpaqueType boxType) {
  llvm::StringRef spelling = boxType.getValue();
  if (!spelling.starts_with("Box<") || !spelling.ends_with(">"))
    return Type();
  return parseStlElementType(spelling.substr(4, spelling.size() - 5));
}

bool CImporter::isStlMapOpaque(Type type) {
  auto opaque = llvm::dyn_cast<emitrust::OpaqueType>(type);
  return opaque && opaque.getValue().starts_with("BTreeMap<");
}

bool CImporter::isStlSetOpaque(Type type) {
  auto opaque = llvm::dyn_cast<emitrust::OpaqueType>(type);
  return opaque && opaque.getValue().starts_with("BTreeSet<");
}

llvm::StringRef CImporter::stlOpaqueDisplayName(emitrust::OpaqueType opaque) {
  llvm::StringRef spelling = opaque.getValue();
  if (spelling == "String")
    return "std::string";
  if (spelling.starts_with("Vec<"))
    return "std::vector";
  if (spelling.starts_with("Option<"))
    return "std::optional";
  if (spelling.starts_with("BTreeMap<"))
    return "std::map";
  if (spelling.starts_with("BTreeSet<"))
    return "std::set";
  if (spelling.starts_with("Box<"))
    return "std::unique_ptr";
  return "std::";
}

/// W2.20: splits a `BTreeMap<K, V>` opaque's inner argument list at the
/// TOP-LEVEL comma. A positional split would break the moment either
/// argument is itself generic, so the scan tracks angle-bracket depth.
static bool splitStlMapArgs(llvm::StringRef inner, llvm::StringRef &key,
                            llvm::StringRef &value) {
  unsigned depth = 0;
  for (size_t i = 0; i < inner.size(); ++i) {
    char c = inner[i];
    if (c == '<')
      ++depth;
    else if (c == '>')
      --depth;
    else if (c == ',' && depth == 0) {
      key = inner.substr(0, i);
      value = inner.substr(i + 1).ltrim();
      return !key.empty() && !value.empty();
    }
  }
  return false;
}

bool CImporter::stlMapKeyValueTypes(emitrust::OpaqueType mapType, Type &key,
                                    Type &value) {
  llvm::StringRef spelling = mapType.getValue();
  if (!spelling.starts_with("BTreeMap<") || !spelling.ends_with(">"))
    return false;
  llvm::StringRef inner = spelling.substr(9, spelling.size() - 10);
  llvm::StringRef keySpelling;
  llvm::StringRef valueSpelling;
  if (!splitStlMapArgs(inner, keySpelling, valueSpelling))
    return false;
  key = parseStlElementType(keySpelling);
  value = parseStlElementType(valueSpelling);
  return key && value;
}

Type CImporter::stlSetElementType(emitrust::OpaqueType setType) {
  llvm::StringRef spelling = setType.getValue();
  if (!spelling.starts_with("BTreeSet<") || !spelling.ends_with(">"))
    return Type();
  return parseStlElementType(spelling.substr(9, spelling.size() - 10));
}

/// W2.20: the ORD screen. Rust's `BTreeMap`/`BTreeSet` require `Ord` on
/// the key; `f32`/`f64` implement only `PartialOrd`, and a synthesized
/// struct or data enum derives neither. Without this screen those keys
/// sail through `rustSpellingForElementType` and surface as a DEFERRED
/// rustc `error[E0277]: the trait bound `f64: Ord` is not satisfied`
/// instead of a located rejection (measured 2026-08-21). Integers (both
/// signednesses, every C width) and `bool` order identically on both
/// sides. `String` keys ORDER identically too (measured byte-for-byte on
/// an 11-key adversarial set including \x7f, \xC8 and \xFF — libstdc++
/// `char_traits` compares unsigned), but `BTreeMap::entry(&mut m, k)`
/// MOVES the key, so admitting them needs an inserted clone; out this
/// wave.
static bool isOrdKeyType(Type type) { return llvm::isa<IntegerType>(type); }

/// W2.20: the DEFAULT screen. The `operator[]` lowering is
/// `*m.entry(k).or_default()`, which needs the value type to implement
/// Rust's `Default` AND to agree with C++'s value-initialization. Both
/// hold for the integer widths (0), `bool` (false) and the floats (0.0).
/// A `std::variant` alternative (a synthesized data enum) derives no
/// `Default`, and a nested container value raises a move/clone question
/// at the load site that is out of subset this wave.
static bool isDefaultableValueType(Type type) {
  return llvm::isa<IntegerType>(type) || llvm::isa<FloatType>(type);
}

/// W2.20: whether `comp` is exactly `std::less<key>` — the DEFAULT
/// comparator. A `std::map<int,int,Rev>` keeps the RecordDecl name "map"
/// (AST-confirmed), so the comparator argument is the only thing that
/// distinguishes a reversed or custom ordering from the one BTreeMap
/// reproduces.
/// W2.20: emits a module-level `emitrust.use` for `path` exactly once
/// per module, keeping first-mention order (each new one lands after the
/// last existing `use`, ahead of every item). The BTreeMap/BTreeSet
/// spellings are the only unqualified std paths the importer emits, so
/// the crate needs the import to compile at all.
void CImporter::requireModuleUse(llvm::StringRef path) {
  if (!emittedModuleUses.insert(path).second)
    return;
  Block *body = module.getBody();
  Operation *lastUse = nullptr;
  for (Operation &op : *body)
    if (llvm::isa<emitrust::UseOp>(&op))
      lastUse = &op;
  OpBuilder moduleBuilder(module.getContext());
  if (lastUse)
    moduleBuilder.setInsertionPointAfter(lastUse);
  else
    moduleBuilder.setInsertionPointToStart(body);
  moduleBuilder.create<emitrust::UseOp>(module.getLoc(),
                                        moduleBuilder.getStringAttr(path));
}

bool CImporter::isStdLessComparator(clang::QualType comp, clang::QualType key) {
  const auto *record = comp.getCanonicalType()->getAs<clang::RecordType>();
  if (!record)
    return false;
  const auto *spec =
      llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record->getDecl());
  if (!spec || !spec->isInStdNamespace() || !spec->getIdentifier() ||
      spec->getName() != "less")
    return false;
  const clang::TemplateArgumentList &args = spec->getTemplateArgs();
  return args.size() == 1 &&
         args[0].getKind() == clang::TemplateArgument::Type &&
         astContext().hasSameType(args[0].getAsType().getCanonicalType(),
                                  key.getCanonicalType());
}

/// W2.21: whether `deleter` is exactly `std::default_delete<payload>` —
/// the DEFAULT deleter, and the only one whose behavior `Box<T>`'s own drop
/// reproduces. A custom deleter (`std::unique_ptr<int, D>`) keeps the
/// RecordDecl name "unique_ptr" (AST-confirmed), so the deleter template
/// argument is the only screen that catches it. Modeled verbatim on
/// `isStdLessComparator` above.
bool CImporter::isStdDefaultDeleter(clang::QualType deleter,
                                    clang::QualType payload) {
  const auto *record = deleter.getCanonicalType()->getAs<clang::RecordType>();
  if (!record)
    return false;
  const auto *spec =
      llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record->getDecl());
  if (!spec || !spec->isInStdNamespace() || !spec->getIdentifier() ||
      spec->getName() != "default_delete")
    return false;
  const clang::TemplateArgumentList &args = spec->getTemplateArgs();
  return args.size() == 1 &&
         args[0].getKind() == clang::TemplateArgument::Type &&
         astContext().hasSameType(args[0].getAsType().getCanonicalType(),
                                  payload.getCanonicalType());
}

static bool
isIdentNameableSpelling(const std::optional<std::string> &spelling) {
  return spelling && llvm::all_of(*spelling, [](char c) {
           return llvm::isAlnum(c) || c == '_';
         });
}

FailureOr<Type>
CImporter::mapStdVectorType(const clang::ClassTemplateSpecializationDecl *spec,
                            Location loc) {
  const clang::TemplateArgumentList &args = spec->getTemplateArgs();
  if (args.size() < 1 || args[0].getKind() != clang::TemplateArgument::Type)
    return emitError(loc)
           << "unsupported: std::vector element type could not be determined";
  clang::QualType elementType = args[0].getAsType();
  FailureOr<Type> mappedElement = mapType(elementType, loc);
  if (failed(mappedElement))
    return failure();
  std::optional<std::string> spelling =
      rustSpellingForElementType(*mappedElement);
  if (!spelling)
    return emitError(loc)
           << "unsupported: std::vector<" << elementType.getAsString()
           << "> element type is not in the supported STL element set";
  return Type(emitrust::OpaqueType::get(builder.getContext(),
                                        "Vec<" + *spelling + ">"));
}

FailureOr<Type>
CImporter::mapStdArrayType(const clang::ClassTemplateSpecializationDecl *spec,
                           Location loc) {
  const clang::TemplateArgumentList &args = spec->getTemplateArgs();
  if (args.size() < 2 || args[0].getKind() != clang::TemplateArgument::Type ||
      args[1].getKind() != clang::TemplateArgument::Integral)
    return emitError(loc)
           << "unsupported: std::array shape could not be determined";
  FailureOr<Type> element = mapType(args[0].getAsType(), loc);
  if (failed(element))
    return failure();
  if (isStlBoxOpaque(*element))
    return emitError(loc)
           << "unsupported: std::array<std::unique_ptr<...>, N> element "
              "type is not in the supported STL element set";
  uint64_t size = args[1].getAsIntegral().getZExtValue();
  if (size == 0)
    return emitError(loc) << "unsupported: zero-length std::array";
  return Type(emitrust::ArrayType::get(builder.getContext(), size, *element));
}

FailureOr<Type>
CImporter::mapStdPairType(const clang::RecordDecl *decl,
                          const clang::ClassTemplateSpecializationDecl *spec,
                          Location loc) {
  const clang::TemplateArgumentList &args = spec->getTemplateArgs();
  if (args.size() < 2 || args[0].getKind() != clang::TemplateArgument::Type ||
      args[1].getKind() != clang::TemplateArgument::Type)
    return emitError(loc)
           << "unsupported: std::pair shape could not be determined";
  FailureOr<Type> firstType = mapType(args[0].getAsType(), loc);
  if (failed(firstType))
    return failure();
  FailureOr<Type> secondType = mapType(args[1].getAsType(), loc);
  if (failed(secondType))
    return failure();
  std::optional<std::string> firstSpelling =
      rustSpellingForElementType(*firstType);
  std::optional<std::string> secondSpelling =
      rustSpellingForElementType(*secondType);
  if (!isIdentNameableSpelling(firstSpelling) ||
      !isIdentNameableSpelling(secondSpelling))
    return emitError(loc)
           << "unsupported: std::pair element type is not in the supported set";
  const clang::RecordDecl *definition = decl->getDefinition();
  if (!definition)
    return emitError(loc) << "unsupported: std::pair without a definition";
  if (!assignedStructNames.contains(definition))
    assignedStructNames[definition] =
        typeRustName("Pair_" + *firstSpelling + "_" + *secondSpelling);
  if (failed(importRecord(definition, loc)))
    return failure();
  return Type(emitrust::StructType::get(
      builder.getContext(), assignedStructNames.lookup(definition)));
}

FailureOr<Type> CImporter::mapStdOptionalType(
    const clang::ClassTemplateSpecializationDecl *spec, Location loc) {
  const clang::TemplateArgumentList &args = spec->getTemplateArgs();
  if (args.size() < 1 || args[0].getKind() != clang::TemplateArgument::Type)
    return emitError(loc)
           << "unsupported: std::optional element type could not be determined";
  clang::QualType elementType = args[0].getAsType();
  FailureOr<Type> mappedElement = mapType(elementType, loc);
  if (failed(mappedElement))
    return failure();
  std::optional<std::string> spelling =
      rustSpellingForElementType(*mappedElement);
  if (!spelling || llvm::StringRef(*spelling).starts_with("Option<"))
    return emitError(loc)
           << "unsupported: std::optional<" << elementType.getAsString()
           << "> element type is not in the supported STL element set";
  return Type(emitrust::OpaqueType::get(builder.getContext(),
                                        "Option<" + *spelling + ">"));
}

static LogicalResult collectStdVariantAlternatives(
    const clang::TemplateArgumentList &args, Location loc,
    llvm::SmallVectorImpl<clang::QualType> &alternatives) {
  for (const clang::TemplateArgument &arg : args.asArray()) {
    if (arg.getKind() == clang::TemplateArgument::Type) {
      alternatives.push_back(arg.getAsType());
      continue;
    }
    if (arg.getKind() != clang::TemplateArgument::Pack)
      return emitError(loc)
             << "unsupported: std::variant shape could not be determined";
    for (const clang::TemplateArgument &element : arg.pack_elements()) {
      if (element.getKind() != clang::TemplateArgument::Type)
        return emitError(loc)
               << "unsupported: std::variant shape could not be determined";
      alternatives.push_back(element.getAsType());
    }
  }
  return success();
}

FailureOr<Type>
CImporter::mapStdVariantType(const clang::ClassTemplateSpecializationDecl *spec,
                             Location loc) {
  llvm::SmallVector<clang::QualType, 4> alternatives;
  if (failed(collectStdVariantAlternatives(spec->getTemplateArgs(), loc,
                                           alternatives)))
    return failure();
  if (alternatives.size() != 2)
    return emitError(loc)
           << "unsupported: only a two-alternative std::variant is recognized";
  llvm::SmallVector<Type, 2> mapped;
  llvm::SmallVector<std::string, 2> spellings;
  for (clang::QualType alternative : alternatives) {
    FailureOr<Type> element = mapType(alternative, loc);
    if (failed(element))
      return failure();
    auto intType = llvm::dyn_cast<IntegerType>(*element);
    bool scalar =
        llvm::isa<FloatType>(*element) || (intType && intType.isSignless());
    std::optional<std::string> spelling = rustSpellingForElementType(*element);
    if (!scalar || !spelling)
      return emitError(loc) << "unsupported: std::variant alternative "
                               "type is not in the supported scalar set";
    mapped.push_back(*element);
    spellings.push_back(*spelling);
  }
  if (mapped[0] == mapped[1])
    return emitError(loc)
           << "unsupported: std::variant with duplicate alternatives";
  std::string enumName =
      typeRustName(("Variant_" + spellings[0] + "_" + spellings[1]));
  auto [it, inserted] = variantEnumAlternatives.try_emplace(
      enumName, llvm::SmallVector<Type, 2>(mapped));
  if (inserted) {
    OpBuilder moduleBuilder = OpBuilder::atBlockEnd(module.getBody());
    moduleBuilder.create<emitrust::DataEnumDefOp>(
        loc, moduleBuilder.getStringAttr(enumName),
        moduleBuilder.getStrArrayAttr({"V0", "V1"}),
        moduleBuilder.getArrayAttr({moduleBuilder.getStrArrayAttr({"v"}),
                                    moduleBuilder.getStrArrayAttr({"v"})}),
        moduleBuilder.getArrayAttr(
            {moduleBuilder.getTypeArrayAttr({mapped[0]}),
             moduleBuilder.getTypeArrayAttr({mapped[1]})}));
  }
  return Type(emitrust::DataEnumType::get(builder.getContext(), enumName));
}

FailureOr<Type> CImporter::mapStdOrderedContainerType(
    llvm::StringRef name, const clang::ClassTemplateSpecializationDecl *spec,
    Location loc) {
  bool isMap = name == "map";
  const clang::TemplateArgumentList &args = spec->getTemplateArgs();
  unsigned arity = isMap ? 4 : 3;
  if (args.size() != arity ||
      args[0].getKind() != clang::TemplateArgument::Type ||
      (isMap && args[1].getKind() != clang::TemplateArgument::Type))
    return emitError(loc) << "unsupported: std::" << name.str()
                          << " shape could not be determined";
  clang::QualType keyType = args[0].getAsType();
  unsigned comparatorIndex = isMap ? 2 : 1;
  if (args[comparatorIndex].getKind() != clang::TemplateArgument::Type ||
      !isStdLessComparator(args[comparatorIndex].getAsType(), keyType))
    return emitError(loc) << "unsupported: std::" << name.str()
                          << " with a comparator other than std::less";
  FailureOr<Type> mappedKey = mapType(keyType, loc);
  if (failed(mappedKey))
    return failure();
  std::optional<std::string> keySpelling =
      rustSpellingForElementType(*mappedKey);
  if (!keySpelling || !isOrdKeyType(*mappedKey))
    return emitError(loc) << "unsupported: std::" << name.str() << " key type '"
                          << keyType.getAsString()
                          << "' is not in the supported ordered key set";
  if (!isMap) {
    requireModuleUse("std::collections::BTreeSet");
    return Type(emitrust::OpaqueType::get(builder.getContext(),
                                          "BTreeSet<" + *keySpelling + ">"));
  }
  clang::QualType valueType = args[1].getAsType();
  FailureOr<Type> mappedValue = mapType(valueType, loc);
  if (failed(mappedValue))
    return failure();
  std::optional<std::string> valueSpelling =
      rustSpellingForElementType(*mappedValue);
  if (!valueSpelling || !isDefaultableValueType(*mappedValue))
    return emitError(loc) << "unsupported: std::map value type '"
                          << valueType.getAsString()
                          << "' is not in the supported value set";
  requireModuleUse("std::collections::BTreeMap");
  return Type(emitrust::OpaqueType::get(builder.getContext(),
                                        "BTreeMap<" + *keySpelling + ", " +
                                            *valueSpelling + ">"));
}

FailureOr<Type> CImporter::mapStdBasicStringType(
    const clang::ClassTemplateSpecializationDecl *spec, Location loc) {
  if (spec) {
    const clang::TemplateArgumentList &args = spec->getTemplateArgs();
    if (args.size() >= 1 &&
        args[0].getKind() == clang::TemplateArgument::Type &&
        astContext().hasSameType(args[0].getAsType().getCanonicalType(),
                                 astContext().CharTy))
      return Type(emitrust::OpaqueType::get(builder.getContext(), "String"));
  }
  return emitError(loc)
         << "unsupported: std::basic_string with a non-char character type";
}

FailureOr<Type> CImporter::mapStdUniquePtrType(
    const clang::ClassTemplateSpecializationDecl *spec, Location loc) {
  const clang::TemplateArgumentList &args = spec->getTemplateArgs();
  if (args.size() < 1 || args[0].getKind() != clang::TemplateArgument::Type)
    return emitError(loc)
           << "unsupported: std::unique_ptr shape could not be determined";
  clang::QualType payload = args[0].getAsType();
  if (payload->isArrayType())
    return emitError(loc)
           << "unsupported: the std::unique_ptr<T[]> array form has no Box "
              "image (Box<[T]> is a different, unspiked representation)";
  if (args.size() < 2 || args[1].getKind() != clang::TemplateArgument::Type ||
      !isStdDefaultDeleter(args[1].getAsType(), payload))
    return emitError(loc) << "unsupported: std::unique_ptr with a deleter "
                             "other than std::default_delete";
  if (payload.isConstQualified())
    return emitError(loc) << "unsupported: std::unique_ptr payload type '"
                          << payload.getAsString()
                          << "' is not in the supported payload set";
  FailureOr<Type> mappedPayload = mapType(payload, loc);
  if (failed(mappedPayload))
    return failure();
  std::optional<std::string> spelling =
      rustSpellingForElementType(*mappedPayload);
  bool admissible =
      llvm::isa<IntegerType, FloatType, emitrust::StructType>(*mappedPayload);
  if (!spelling || !admissible)
    return emitError(loc) << "unsupported: std::unique_ptr payload type '"
                          << payload.getAsString()
                          << "' is not in the supported payload set";
  return Type(emitrust::OpaqueType::get(builder.getContext(),
                                        "Box<" + *spelling + ">"));
}

FailureOr<Type> CImporter::rejectUnrecognizedStdType(llvm::StringRef name,
                                                     Location loc) {
  if (name == "shared_ptr" || name == "weak_ptr")
    return emitError(loc)
           << "unsupported: std::" << name.str()
           << " has no Rust image; Rc/Arc have different aliasing and this "
              "subset has no model for shared ownership";
  if (name == "unordered_map" || name == "unordered_set" ||
      name == "unordered_multimap" || name == "unordered_multiset")
    return emitError(loc) << "unsupported: std::" << name.str()
                          << " iteration order is unspecified; no Rust "
                             "container reproduces it byte for byte";
  if (name == "multimap" || name == "multiset")
    return emitError(loc) << "unsupported: std::" << name.str()
                          << " stores duplicate keys; no Rust standard "
                             "container reproduces it";
  if (name == "_Rb_tree_iterator" || name == "_Rb_tree_const_iterator" ||
      name == "__map_iterator" || name == "__map_const_iterator" ||
      name == "__tree_iterator" || name == "__tree_const_iterator")
    return emitError(loc) << "unsupported: std::map/std::set iterators are "
                             "only recognized in the find(k) != end() idiom";
  return emitError(loc) << "unsupported: std::" << name.str()
                        << " is not a recognized STL type";
}

FailureOr<Type> CImporter::mapStdLibraryType(const clang::RecordDecl *decl,
                                             Location loc) {
  llvm::StringRef name = decl->getName();
  const auto *spec =
      llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(decl);
  if (name == "basic_string")
    return mapStdBasicStringType(spec, loc);
  if (spec) {
    if (name == "vector")
      return mapStdVectorType(spec, loc);
    if (name == "array")
      return mapStdArrayType(spec, loc);
    if (name == "pair")
      return mapStdPairType(decl, spec, loc);
    if (name == "optional")
      return mapStdOptionalType(spec, loc);
    if (name == "variant")
      return mapStdVariantType(spec, loc);
    if (name == "map" || name == "set")
      return mapStdOrderedContainerType(name, spec, loc);
    if (name == "unique_ptr")
      return mapStdUniquePtrType(spec, loc);
  }
  return rejectUnrecognizedStdType(name, loc);
}

FailureOr<Type> CImporter::mapCxxReferenceParamType(clang::QualType referent,
                                                    Location loc) {
  if (hasVolatileQualifier(astContext(), referent))
    return emitError(loc) << "unsupported: volatile-qualified type";
  if (isDataPointer(referent))
    return emitError(loc) << "unsupported: reference-to-pointer parameter";
  if (referent.getCanonicalType()->isArrayType())
    return emitError(loc) << "unsupported: reference-to-array parameter";
  FailureOr<Type> inner = mapType(referent, loc);
  if (failed(inner))
    return failure();
  if (referent.isConstQualified())
    return Type(emitrust::RefType::get(*inner));
  return Type(emitrust::MutRefType::get(*inner));
}

FailureOr<Type> CImporter::mapVoidPointerParamType(clang::QualType pointee,
                                                   ParamKind kind,
                                                   clang::QualType voidByteElem,
                                                   Location loc) {
  if (kind != ParamKind::Slice || voidByteElem.isNull())
    return emitError(loc) << "unsupported: void pointer parameter";
  FailureOr<Type> inner = mapType(voidByteElem, loc);
  if (failed(inner))
    return failure();
  auto slice = emitrust::SliceType::get(*inner);
  if (pointee.isConstQualified())
    return Type(emitrust::RefType::get(slice));
  return Type(emitrust::MutRefType::get(slice));
}

FailureOr<Type> CImporter::mapPointerParamType(clang::QualType pointee,
                                               Location loc, ParamKind kind,
                                               clang::QualType voidByteElem,
                                               bool sharedConstRecord) {
  if (kind == ParamKind::Carrier)
    return Type(builder.getIntegerType(64));
  if (kind == ParamKind::Nullable)
    return Type(
        emitrust::OpaqueType::get(builder.getContext(), "Option<&[u8]>"));
  if (pointee.getCanonicalType()->isVoidType())
    return mapVoidPointerParamType(pointee, kind, voidByteElem, loc);
  if (pointee.getCanonicalType()->isPointerType() &&
      !pointee.getCanonicalType()->isFunctionPointerType())
    return emitError(loc) << "unsupported: pointer-to-pointer parameter";
  if (kind == ParamKind::OwnedRecord)
    return mapType(pointee, loc);
  if (kind != ParamKind::CellSlice && isByteRegionAggregate(pointee)) {
    auto slice = emitrust::SliceType::get(
        IntegerType::get(builder.getContext(), 8, IntegerType::Unsigned));
    if (pointee.isConstQualified())
      return Type(emitrust::RefType::get(slice));
    return Type(emitrust::MutRefType::get(slice));
  }
  FailureOr<Type> inner = mapType(pointee, loc);
  if (failed(inner))
    return failure();
  if (kind == ParamKind::CellSlice) {
    if (!emitrust::CellSliceType::isValidElementType(*inner))
      return emitError(loc)
             << "unsupported: cell-slice parameter element type " << *inner;
    return Type(emitrust::RefType::get(emitrust::CellSliceType::get(*inner)));
  }
  if (kind == ParamKind::Slice) {
    if (!emitrust::SliceType::isValidElementType(*inner))
      return emitError(loc)
             << "unsupported: slice parameter element type " << *inner;
    if (pointee.isConstQualified() && isU8ScalarType(pointee))
      return Type(emitrust::RefType::get(emitrust::SliceType::get(*inner)));
    return Type(emitrust::MutRefType::get(emitrust::SliceType::get(*inner)));
  }
  const bool shareScalarRef =
      kind == ParamKind::ScalarRef && pointee.isConstQualified() &&
      (isU8ScalarType(pointee) ||
       (sharedConstRecord && pointee.getCanonicalType()->isStructureType()));
  if (shareScalarRef)
    return Type(emitrust::RefType::get(*inner));
  return Type(emitrust::MutRefType::get(*inner));
}

FailureOr<Type> CImporter::mapParamType(clang::QualType type, Location loc,
                                        ParamKind kind,
                                        clang::QualType voidByteElem,
                                        bool sharedConstRecord) {
  clang::QualType canonical = type.getCanonicalType().getUnqualifiedType();
  if (isVaListSugarType(type, astContext()))
    return emitError(loc) << "unsupported: va_list type";
  if (clang::QualType referent = cxxReferentType(canonical); !referent.isNull())
    return mapCxxReferenceParamType(referent, loc);
  if (canonical->isPointerType() && !canonical->isFunctionPointerType() &&
      hasVolatileQualifier(astContext(), canonical->getPointeeType()))
    return emitError(loc) << "unsupported: volatile-qualified type";
  if (canonical->isFunctionPointerType())
    return mapType(canonical, loc);
  if (canonical->isPointerType())
    return mapPointerParamType(canonical->getPointeeType(), loc, kind,
                               voidByteElem, sharedConstRecord);
  // The stripped canonical keeps a top-level-volatile value parameter
  // (`volatile int x`, a body-local copy) out of `mapType`'s rejection.
  return mapType(canonical, loc);
}

FailureOr<Type> CImporter::mapStructFieldType(clang::QualType type,
                                              Location loc,
                                              const clang::FieldDecl *field) {
  // C99-7: a data-pointer field stores as a plain i64 without mapping its
  // pointee, so the volatile scan must run before that shortcut.
  if (hasVolatileQualifier(astContext(), type))
    return emitError(loc) << "unsupported: volatile-qualified type";
  // FR-48: a reference-typed MEMBER is one of the two hard positions
  // references are not supported in, and it is rejected here rather than
  // through `mapType`'s residual so the message names the position. The
  // difficulty is ownership, not syntax: the borrow outlives the
  // expression that created it and is stored inside an object whose own
  // lifetime is unrelated to the referent's, so the emitted struct would
  // need a lifetime parameter that nothing in the model can infer or
  // name. A reference member also silently changes the struct's copy
  // semantics (it has no assignment operator), which the field-by-field
  // aggregate model would get wrong.
  if (type->isReferenceType())
    return emitError(loc)
           << "unsupported: reference struct members are not yet supported";
  if (isDataPointer(type)) {
    // Stage 2 of the owner-struct self-reference extension: a field Pass A
    // proved always points into the same promoted owner array stores as
    // that array's synthesized enum-of-indices type instead of a plain
    // i64, so its writes can lower to a genuine `emitrust.switch` match.
    if (field) {
      auto arrayIt = arrayMemberPtrBindings.find(field);
      if (arrayIt != arrayMemberPtrBindings.end() &&
          arrayIt->second.invalidReason.empty())
        return getOrCreateArrayMemberEnumType(field, arrayIt->second, loc);
      // W4.2e Part B (FR-39): a self-referential node-pool field renders as
      // the nullable pool index `Option<usize>`; its reads/writes lower
      // through the __emitrust_pool_* helpers.
      if (poolNextFields.contains(field->getCanonicalDecl())) {
        requestPoolHelpers();
        return Type(
            emitrust::OpaqueType::get(builder.getContext(), "Option<usize>"));
      }
    }
    return Type(builder.getIntegerType(64));
  }
  // A function-pointer field of a SYSTEM-HEADER record stores as the same
  // inert i64 slot a data-pointer field does, WITHOUT mapping its
  // signature. Darwin's `struct __sFILE` carries cookie-I/O callback
  // members (`_close`/`_read`/`_seek`/`_write`) whose `void *` parameters
  // reject in fn-ptr signature mapping, which would make every
  // FILE*-parameter signature un-importable on macOS — glibc's
  // `_IO_FILE` has only data-pointer members, so this branch never fires
  // there. The record import exists only to keep hosted FILE handles
  // representable; main-file uses of such fields stay rejected at the
  // use site, so the slot is never read.
  if (field && type.getCanonicalType()->isFunctionPointerType() &&
      isSystemHeaderDecl(field))
    return Type(builder.getIntegerType(64));
  // FR-107: a pointer-ARRAY member (`T *m[N]`) stores as `[i64; N]` — one
  // inert cursor slot per element, the scalar data-pointer member rule
  // taken one dimension out. Only the TYPE is admitted: no element is
  // ever bound to a target object, so every element read, write,
  // address-of, comparison, cast, argument and return keeps a LOCATED
  // rejection at the use (see pointers-member-array-invalid.c). What this
  // buys is cascade dissolution — a record whose pointer-array members
  // are never touched in a TU stops gating every type that names it.
  if (const clang::ConstantArrayType *array =
          pointerArrayMemberType(astContext(), type)) {
    uint64_t size = array->getSize().getZExtValue();
    if (size == 0) // Defensive: a zero-length member is dropped earlier.
      return emitError(loc) << "unsupported: zero-length array";
    return Type(emitrust::ArrayType::get(builder.getContext(), size,
                                         builder.getIntegerType(64)));
  }
  return mapType(type, loc);
}

bool CImporter::requirementSharedConstStructParam(
    const clang::FunctionDecl *func, const clang::ParmVarDecl *param) {
  // Body-less under a trait policy only: a definition's own body decides
  // its shapes, and every non-trait mode keeps the historical `&mut T`.
  const clang::FunctionDecl *definition = func->getDefinition();
  if (definition && definition->hasBody())
    return false;
  if (func->isVariadic() || astContext().getLangOpts().CPlusPlus)
    return false;
  if (!classifyTimeTraitEligible())
    return false;
  clang::QualType type = param->getType();
  if (!isDataPointer(type))
    return false;
  clang::QualType pointee = type.getCanonicalType()->getPointeeType();
  return pointee.isConstQualified() &&
         pointee.getCanonicalType()->isStructureType();
}

bool CImporter::isNullableSliceParamCandidate(
    const clang::Stmt *body, const clang::ParmVarDecl *param) const {
  if (!isDataPointer(param->getType()))
    return false;
  clang::QualType pointee =
      param->getType().getCanonicalType()->getPointeeType();
  if (!pointee.isConstQualified() || !isU8ScalarType(pointee))
    return false;
  bool sawTest = false;
  bool sawUse = false;
  return nullableParamUsesOk(body, param, /*nonNull=*/false, sawTest, sawUse) &&
         sawTest && sawUse;
}

void CImporter::classifyTraitDeclPointerParams(
    const clang::FunctionDecl *func, SmallVectorImpl<ParamKind> &kinds,
    SmallVectorImpl<clang::QualType> &byteElems) {
  for (auto [index, param] : llvm::enumerate(func->parameters())) {
    clang::QualType type = param->getType();
    if (!isDataPointer(type))
      continue;
    clang::QualType pointee =
        type.getCanonicalType()->getPointeeType().getCanonicalType();
    if (pointee->isVoidType()) {
      clang::QualType elem;
      if (voidParamCalledOnlyWithByteViews(astContext(), func, index, elem)) {
        kinds[index] = ParamKind::Slice;
        byteElems[index] = elem;
      }
      continue;
    }
    if (pointee->isArithmeticType())
      kinds[index] = ParamKind::Slice;
  }
}

void CImporter::classifyDefinedPointerParams(
    const clang::FunctionDecl *definition, SmallVectorImpl<ParamKind> &kinds,
    SmallVectorImpl<clang::QualType> &byteElems) {
  bool useFixpoint = !astContext().getLangOpts().CPlusPlus;
  llvm::SmallPtrSet<const clang::ParmVarDecl *, 4> sliceParams;
  if (useFixpoint)
    computeForwardSliceParams();
  else
    collectSliceParams(definition->getBody(), sliceParams);
  for (auto [index, param] : llvm::enumerate(definition->parameters())) {
    if (useFixpoint ? forwardSliceParams.contains(param)
                    : sliceParams.contains(param))
      kinds[index] = ParamKind::Slice;
    if (cellSliceParams.contains(param))
      kinds[index] = ParamKind::CellSlice;
    bool isVoidPointerParam =
        isDataPointer(param->getType()) && param->getType()
                                               .getCanonicalType()
                                               ->getPointeeType()
                                               .getCanonicalType()
                                               ->isVoidType();
    if (isVoidPointerParam &&
        voidParamOnlyTruthTested(definition->getBody(), param)) {
      kinds[index] = ParamKind::Carrier;
      continue;
    }
    clang::QualType byteElem;
    if (isVoidPointerParam && !astContext().getLangOpts().CPlusPlus &&
        voidParamByteUsesOk(definition->getBody(), param, byteElem) &&
        !byteElem.isNull()) {
      kinds[index] = ParamKind::Slice;
      byteElems[index] = byteElem;
    }
    if (!astContext().getLangOpts().CPlusPlus &&
        kinds[index] == ParamKind::Slice &&
        isNullableSliceParamCandidate(definition->getBody(), param))
      kinds[index] = ParamKind::Nullable;
  }
}

void CImporter::applyAddressTakenSliceForcing(
    const clang::FunctionDecl *func, const clang::FunctionDecl *canonical,
    SmallVectorImpl<ParamKind> &kinds) {
  if (astContext().getLangOpts().CPlusPlus || func->isVariadic() ||
      isSystemHeaderDecl(func) ||
      !llvm::is_contained(addressTakenFunctions, canonical) ||
      func->getNumParams() != kinds.size())
    return;
  for (auto [index, param] : llvm::enumerate(func->parameters())) {
    if (kinds[index] != ParamKind::ScalarRef ||
        !isDataPointer(param->getType()))
      continue;
    clang::QualType pointee =
        param->getType().getCanonicalType()->getPointeeType();
    if (pointee.getCanonicalType()->isArithmeticType())
      kinds[index] = ParamKind::Slice;
  }
}

ArrayRef<ParamKind>
CImporter::classifyPointerParams(const clang::FunctionDecl *func) {
  const clang::FunctionDecl *canonical = func->getCanonicalDecl();
  auto it = paramKindsCache.find(canonical);
  if (it != paramKindsCache.end())
    return it->second;
  SmallVector<ParamKind, 4> kinds(func->getNumParams(), ParamKind::ScalarRef);
  SmallVector<clang::QualType, 4> byteElems(func->getNumParams(),
                                            clang::QualType());
  const clang::FunctionDecl *definition = func->getDefinition();
  if ((!definition || !definition->hasBody()) && !func->isVariadic() &&
      !astContext().getLangOpts().CPlusPlus && classifyTimeTraitEligible())
    classifyTraitDeclPointerParams(func, kinds, byteElems);
  if (definition && definition->hasBody() &&
      definition->getNumParams() == kinds.size())
    classifyDefinedPointerParams(definition, kinds, byteElems);
  applyAddressTakenSliceForcing(func, canonical, kinds);
  // FR-94: the free-only wrapper's FAM-record parameters override to OWNED BY
  // VALUE — checked last so no other classification can claim them first.
  if (definition && definition->getNumParams() == kinds.size())
    for (auto [index, param] : llvm::enumerate(definition->parameters()))
      if (famOwnedParams.contains(param))
        kinds[index] = ParamKind::OwnedRecord;
  voidByteElemsCache.try_emplace(canonical, std::move(byteElems));
  auto [entry, inserted] =
      paramKindsCache.try_emplace(canonical, std::move(kinds));
  (void)inserted;
  return entry->second;
}

FailureOr<Type>
CImporter::classifyPointerReturn(const clang::FunctionDecl *func,
                                 Location loc) {
  const clang::FunctionDecl *canonical = func->getCanonicalDecl();
  auto it = pointerReturnKinds.find(canonical);
  if (it != pointerReturnKinds.end())
    return it->second;
  // FR-94: a recognized FAM-record allocator (`planFamLift` pinned every
  // return site to a claimed owned-tail local, or an elided-guard NULL)
  // returns the record OWNED BY VALUE — the tail rides along, and callers
  // bind the result to their own owned locals.
  if (famOwnedReturnFns.contains(canonical)) {
    FailureOr<Type> mapped = mapType(
        func->getReturnType().getCanonicalType()->getPointeeType(), loc);
    if (failed(mapped))
      return failure();
    // FR-99: an allocator with a REACHABLE `return NULL` (a parameter
    // validation, or a member-allocation failure arm) returns the record
    // NULLABLY: `Option<S>`, spelled exactly as `famOptionMemberType` spells
    // the FR-96 member-position one. Callers bind it through the Option temp
    // and unwrap at the binding or at the recognized guard.
    if (famNullableReturnFns.contains(canonical)) {
      FailureOr<emitrust::OpaqueType> option = famOptionOfStruct(*mapped, loc);
      if (failed(option))
        return failure();
      pointerReturnKinds.try_emplace(canonical, Type(*option));
      return Type(*option);
    }
    pointerReturnKinds.try_emplace(canonical, *mapped);
    return *mapped;
  }
  const clang::FunctionDecl *definition = func->getDefinition();
  if (!definition || !definition->hasBody())
    return emitError(loc) << "unsupported: pointer return type";
  SmallVector<const clang::ReturnStmt *> returns;
  collectReturnStmts(definition->getBody(), returns);
  if (returns.empty())
    return emitError(loc) << "unsupported: pointer return type";
  // The integer-carrier kind (CTS-P3): every return site yields an
  // integer riding in pointer clothing (a null constant, an
  // integer-to-pointer cast, a carrier-region local, or a call to another
  // carrier-returning function), so the function returns a plain i64.
  if (llvm::any_of(returns,
                   [](const clang::ReturnStmt *ret) {
                     return !ret->getRetValue() ||
                            !returnedFunctionExpr(ret->getRetValue());
                   }) &&
      isCarrierReturnFunction(func)) {
    Type kind = builder.getIntegerType(64);
    pointerReturnKinds.try_emplace(canonical, kind);
    return kind;
  }
  // The single-global-base RETURN region kind (CTS-S, 00089): one return
  // site yielding the address of a global claims the kind for the whole
  // function — every site must then return the SAME whole mutable global
  // (cursor 0) and no site may return NULL. The pointer result ERASES from
  // the signature (the classification is the null `Type`): no runtime
  // pointer state travels, the call is retained for its side effects, and
  // callers route accesses through the returned pointer to the global
  // directly (see `erasedGlobalReturnCallBase`).
  if (llvm::any_of(returns, [](const clang::ReturnStmt *ret) {
        return ret->getRetValue() &&
               returnedGlobalAddress(ret->getRetValue()).base;
      })) {
    const clang::VarDecl *commonBase = nullptr;
    Location memberSiteLoc = loc;
    bool sawMemberSite = false;
    for (const clang::ReturnStmt *ret : returns) {
      Location retLoc = translateLoc(ret->getReturnLoc());
      const clang::Expr *value = ret->getRetValue();
      if (!value)
        return emitError(retLoc) << "unsupported: returned pointer value "
                                    "(a bare return cannot carry the "
                                    "global address)";
      if (isNullPointerConstantExpr(value))
        return emitError(retLoc)
               << "unsupported: return sites mix a global address and NULL";
      ReturnedGlobalAddress site = returnedGlobalAddress(value);
      if (!site.base)
        return emitError(retLoc)
               << "unsupported: returned pointer value (only a returned "
                  "whole-global or function address has a representation)";
      if (commonBase && site.base != commonBase)
        return emitError(retLoc) << "unsupported: return sites disagree on "
                                    "the returned global base";
      commonBase = site.base;
      if (!site.wholeObject) {
        sawMemberSite = true;
        memberSiteLoc = retLoc;
      }
    }
    if (sawMemberSite)
      return emitError(memberSiteLoc)
             << "unsupported: returned pointer value (a member address is "
                "not a whole-global base)";
    if (commonBase->getType().isConstQualified())
      return emitError(loc)
             << "unsupported: returned address of a const global";
    // The erased routing stages and stores the base back at its own type,
    // so the returned pointee must be exactly the whole global's type.
    clang::QualType pointee =
        definition->getReturnType().getCanonicalType()->getPointeeType();
    if (!astContext().hasSameUnqualifiedType(pointee, commonBase->getType()))
      return emitError(loc) << "unsupported: returned pointer value (the "
                               "returned global does not match the "
                               "pointee type)";
    globalReturnBases[canonical] = commonBase;
    pointerReturnKinds.try_emplace(canonical, Type());
    return Type();
  }
  Type kind;
  for (const clang::ReturnStmt *ret : returns) {
    Location retLoc = translateLoc(ret->getReturnLoc());
    const clang::Expr *value = ret->getRetValue();
    const clang::Expr *fnExpr = value ? returnedFunctionExpr(value) : nullptr;
    if (!fnExpr)
      return emitError(retLoc)
             << "unsupported: returned pointer value (only a returned "
                "function address has a representation; a cursor into a "
                "callee-local region would dangle)";
    const auto *fn = llvm::cast<clang::FunctionDecl>(
        llvm::cast<clang::DeclRefExpr>(fnExpr)->getDecl());
    FailureOr<Type> mapped =
        mapType(astContext().getPointerType(fn->getType()), retLoc);
    if (failed(mapped))
      return failure();
    if (kind && kind != *mapped)
      return emitError(retLoc)
             << "unsupported: return sites disagree on the returned "
                "function pointer signature";
    kind = *mapped;
  }
  if (!kind)
    return emitError(loc) << "unsupported: pointer return type";
  pointerReturnKinds.try_emplace(canonical, kind);
  return kind;
}

unsigned CImporter::dataPtrReturnFnAddressTakenTuCount(
    clang::QualType returnType) const {
  auto it = wholeProgram.dataPtrReturnFnAddressTakenTus.find(
      returnType.getCanonicalType().getAsString());
  if (it == wholeProgram.dataPtrReturnFnAddressTakenTus.end())
    return 0;
  return it->second.size();
}

FailureOr<const clang::VarDecl *>
CImporter::classifyFnPtrPointerResult(const clang::FunctionType *fnType,
                                      Location loc) {
  const clang::Type *key =
      astContext().getCanonicalType(clang::QualType(fnType, 0)).getTypePtr();
  if (const clang::VarDecl *cached = fnPtrReturnBases.lookup(key))
    return cached;
  // The candidate set must be whole-program: in a multi-TU project another
  // TU could take a diverging function's address after this TU classified.
  // W3.4 G1 relaxes this using the whole-program candidate-completeness fact:
  // when at most ONE TU takes the address of any function returning this data
  // pointer type, this TU's per-TU `addressTakenFunctions` is the complete
  // whole-program candidate set and the classifier below runs soundly. Two or
  // more TUs keep the blanket rejection — a precise cross-TU disagreement
  // diagnostic would need the full erased-base substrate (design.md FR-34).
  if (!currentSoleTU &&
      dataPtrReturnFnAddressTakenTuCount(fnType->getReturnType()) > 1)
    return emitError(loc) << "unsupported: function pointer result type";
  if (!fnPtrReturnInProgress.insert(key).second)
    return emitError(loc) << "unsupported: function pointer result type";
  auto eraseInProgress = [&]() { fnPtrReturnInProgress.erase(key); };
  clang::QualType returnType = fnType->getReturnType().getCanonicalType();
  SmallVector<const clang::FunctionDecl *, 4> candidates;
  for (const clang::FunctionDecl *fn : addressTakenFunctions)
    if (astContext().hasSameUnqualifiedType(
            fn->getReturnType().getCanonicalType(), returnType))
      candidates.push_back(fn);
  if (candidates.empty()) {
    eraseInProgress();
    return emitError(loc) << "unsupported: function pointer result type";
  }
  const clang::VarDecl *common = nullptr;
  for (const clang::FunctionDecl *fn : candidates) {
    FailureOr<Type> kind = classifyPointerReturn(fn, loc);
    if (failed(kind)) {
      eraseInProgress();
      return failure();
    }
    const clang::VarDecl *base =
        globalReturnBases.lookup(fn->getCanonicalDecl());
    if (*kind || !base) {
      eraseInProgress();
      return emitError(loc) << "unsupported: function pointer result type";
    }
    if (common && base != common) {
      eraseInProgress();
      return emitError(loc) << "unsupported: return sites disagree on the "
                               "returned global base";
    }
    common = base;
  }
  eraseInProgress();
  fnPtrReturnBases[key] = common;
  return common;
}

const clang::VarDecl *
CImporter::erasedGlobalReturnCallBase(const clang::Expr *expr,
                                      const clang::CallExpr **callOut) const {
  const auto *call = llvm::dyn_cast<clang::CallExpr>(stripTrivia(expr));
  if (!call)
    return nullptr;
  if (callOut)
    *callOut = call;
  if (const clang::FunctionDecl *callee = call->getDirectCallee())
    return globalReturnBases.lookup(callee->getCanonicalDecl());
  const clang::Expr *calleeExpr = call->getCallee()->IgnoreParenImpCasts();
  clang::QualType calleeType = calleeExpr->getType().getCanonicalType();
  if (!calleeType->isFunctionPointerType())
    return nullptr;
  return fnPtrReturnBases.lookup(
      calleeType->getPointeeType().getCanonicalType().getTypePtr());
}

bool CImporter::isCarrierReturnFunction(const clang::FunctionDecl *func) {
  const clang::FunctionDecl *canonical = func->getCanonicalDecl();
  auto it = carrierReturnCache.find(canonical);
  if (it != carrierReturnCache.end())
    return it->second;
  if (!isDataPointer(func->getReturnType())) {
    carrierReturnCache.try_emplace(canonical, false);
    return false;
  }
  const clang::FunctionDecl *definition = func->getDefinition();
  if (!definition || !definition->hasBody()) {
    carrierReturnCache.try_emplace(canonical, false);
    return false;
  }
  // Break recursion cycles pessimistically (a self-recursive carrier
  // return would need a fixpoint; none of the supported programs do).
  if (!carrierReturnInProgress.insert(canonical).second)
    return false;
  PointerRegionAnalysis regions;
  regions.carrierReturnQuery = [this](const clang::FunctionDecl *callee) {
    return isCarrierReturnFunction(callee);
  };
  regions.literalTemps = &literalTemps;
  regions.analyze(astContext(), definition->getBody());
  SmallVector<const clang::ReturnStmt *> returns;
  collectReturnStmts(definition->getBody(), returns);
  bool carrier = !returns.empty();
  for (const clang::ReturnStmt *ret : returns)
    if (!ret->getRetValue() ||
        !isCarrierReturnExpr(regions, ret->getRetValue())) {
      carrier = false;
      break;
    }
  carrierReturnInProgress.erase(canonical);
  carrierReturnCache.try_emplace(canonical, carrier);
  return carrier;
}

bool CImporter::isCarrierReturnExpr(PointerRegionAnalysis &regions,
                                    const clang::Expr *expr) {
  const clang::Expr *e = stripTrivia(expr);
  if (e->isNullPointerConstant(astContext(),
                               clang::Expr::NPC_NeverValueDependent) !=
      clang::Expr::NPCK_NotNull)
    return true;
  if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
    if (cast->getCastKind() == clang::CK_NullToPointer)
      return true;
    // Only a pointer-width integer rides as a carrier (mirroring
    // `recordPointerWrite`'s classification gate).
    if (cast->getCastKind() == clang::CK_IntegralToPointer)
      return astContext().getTypeSize(cast->getSubExpr()->getType()) == 64;
    if (cast->getCastKind() == clang::CK_NoOp)
      return isCarrierReturnExpr(regions, cast->getSubExpr());
  }
  if (const clang::VarDecl *var = asLoadedLocalVarRef(e))
    if (regions.tracks(var) && isCarrierRegion(regions.regionOf(var)))
      return true;
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e))
    if (const clang::FunctionDecl *callee = call->getDirectCallee())
      return isCarrierReturnFunction(callee);
  return false;
}

// FR-100: resolve the TU-wide forwarding fixpoint for the current AST.
// Seeds are the per-body LOCAL slice demands (every non-benign,
// non-forwarding appearance); each forwarding edge (callerParam ->
// calleeParam) then propagates a slice demand BACKWARD, iterated to
// stability. The relation is monotone over a finite set, so it
// terminates, and — unlike an on-demand recursive query — the answer
// does not depend on which function the importer classifies first, which
// is what makes mutual-recursion cycles (a <-> b forwarding one another's
// parameter) well-defined instead of order-dependent.
//
// Computed once per AST: one `CImporter` spans every TU of a project and
// `astContext()` is swapped per TU, so a single "already computed" flag
// would reuse the first TU's answer for the second and silently
// scalarize its parameters.
void CImporter::computeForwardSliceParams() {
  if (!forwardSliceComputedFor.insert(&astContext()).second)
    return;
  llvm::SmallPtrSet<const clang::ParmVarDecl *, 16> seeds;
  SmallVector<std::pair<const clang::ParmVarDecl *, const clang::ParmVarDecl *>>
      edges;
  // FR-209: the non-arithmetic-pointee forwards, whose demand the walker
  // SUSPENDS so that "is the delegation the sole reason?" is answerable, and
  // which is restored below before anything reads `seeds`.
  llvm::DenseMap<const clang::ParmVarDecl *, SliceParamDelegation> delegations;
  // FR-209: the FR-75 conservative re-walk's demands, held aside for the
  // same reason. They are not a SECOND cause -- that walk sees the very same
  // forwarding appearance -- so folding them into `seeds` before the
  // sole-reason question is asked would answer it with its own echo.
  llvm::SmallPtrSet<const clang::ParmVarDecl *, 8> traitSeeds;
  // FR-75 interaction: under a trait policy, ANOTHER TU that sees only a
  // DECLARATION of an externally visible function classifies its
  // arithmetic-pointee data-pointer parameters as Slice eagerly (the
  // requirement-shape gate above), and this TU's definition may not
  // disagree with that assumption — it would be a conflicting
  // redeclaration. So for such a function the pre-FR-100 (per-body) class
  // is SEEDED here. Seeding, rather than special-casing the lookup, is
  // what keeps the result consistent: the demand also propagates BACKWARD
  // through forwarding edges, demoting any caller that forwards into the
  // function instead of leaving it to mismatch at the call site. The cost
  // is recorded in the FR entry: under a trait policy FR-100's exception
  // applies to internal-linkage functions only.
  bool traitEligible = classifyTimeTraitEligible();
  for (const clang::Decl *decl :
       astContext().getTranslationUnitDecl()->decls()) {
    const auto *fn = llvm::dyn_cast<clang::FunctionDecl>(decl);
    if (!fn || !fn->doesThisDeclarationHaveABody())
      continue;
    collectSliceParamsWithEdges(fn->getBody(), seeds, edges, delegations);
    if (traitEligible && fn->isExternallyVisible()) {
      llvm::SmallPtrSet<const clang::ParmVarDecl *, 4> local;
      collectSliceParams(fn->getBody(), local);
      traitSeeds.insert(local.begin(), local.end());
    }
  }
  // FR-209: ask the question, then RESTORE the suspended demand. After this
  // loop `seeds` is bit-for-bit what it was before FR-209 -- every recorded
  // parameter is back in it -- so no signature anywhere moves; the only
  // thing gained is a truthful `soleReason` on each record.
  for (auto &entry : delegations) {
    entry.second.soleReason = !seeds.contains(entry.first);
    seeds.insert(entry.first);
  }
  seeds.insert(traitSeeds.begin(), traitSeeds.end());
  forwardSliceDelegations.insert(delegations.begin(), delegations.end());
  forwardSliceParams.insert(seeds.begin(), seeds.end());
  bool changed = true;
  while (changed) {
    changed = false;
    for (const auto &[caller, callee] : edges)
      if (forwardSliceParams.contains(callee) &&
          forwardSliceParams.insert(caller).second)
        changed = true;
  }
}
