// RUN: not emitrust-import-c %S/Inputs/exceptions-invalid/uncaught-throw.cpp 2>&1 | FileCheck %s --check-prefix=UNCAUGHTTHROW
// RUN: not emitrust-import-c %S/Inputs/exceptions-invalid/uncaught-call.cpp 2>&1 | FileCheck %s --check-prefix=UNCAUGHTCALL
// RUN: not emitrust-import-c %S/Inputs/exceptions-invalid/method-throw.cpp 2>&1 | FileCheck %s --check-prefix=METHODTHROW
// RUN: not emitrust-import-c %S/Inputs/exceptions-invalid/method-throw-only.cpp 2>&1 | FileCheck %s --check-prefix=METHODONLY
// RUN: not emitrust-import-c %S/Inputs/exceptions-invalid/ctor-throw.cpp 2>&1 | FileCheck %s --check-prefix=CTORTHROW
// RUN: not emitrust-ast-probe noexcept %S/Inputs/exceptions-invalid/noexcept-throw.cpp 2>&1 | FileCheck %s --check-prefix=NOEXCEPT
// RUN: emitrust-ast-probe --emit=check noexcept %S/Inputs/exceptions-invalid/noexcept-throw.cpp | FileCheck %S/Inputs/declaration-probe.checks --check-prefix=SHAPE
// RUN: not emitrust-import-c %S/Inputs/exceptions-invalid/two-payloads.cpp 2>&1 | FileCheck %s --check-prefix=TWOPAYLOADS
// RUN: not emitrust-import-c %S/Inputs/exceptions-invalid/class-payload.cpp 2>&1 | FileCheck %s --check-prefix=CLASSPAYLOAD
// RUN: not emitrust-import-c %S/Inputs/exceptions-invalid/catch-by-ref.cpp 2>&1 | FileCheck %s --check-prefix=CATCHBYREF
// RUN: not emitrust-import-c %S/Inputs/exceptions-invalid/catch-mismatch.cpp 2>&1 | FileCheck %s --check-prefix=CATCHMISMATCH
// RUN: not emitrust-import-c %S/Inputs/exceptions-invalid/address-taken.cpp 2>&1 | FileCheck %s --check-prefix=ADDRTAKEN
// RUN: not emitrust-ast-probe variadic %S/Inputs/exceptions-invalid/variadic-throw.cpp 2>&1 | FileCheck %s --check-prefix=VARIADICTHROW
// RUN: emitrust-ast-probe --emit=check variadic %S/Inputs/exceptions-invalid/variadic-throw.cpp | FileCheck %S/Inputs/declaration-probe.checks --check-prefix=SHAPE
// RUN: not emitrust-import-c %S/Inputs/exceptions-invalid/return-mismatch.cpp 2>&1 | FileCheck %s --check-prefix=RETMISMATCH
// RUN: not emitrust-import-c %S/Inputs/exceptions-invalid/pointer-param.cpp 2>&1 | FileCheck %s --check-prefix=PTRPARAM
// RUN: not emitrust-import-c %S/Inputs/exceptions-invalid/multi-handler.cpp 2>&1 | FileCheck %s --check-prefix=MULTIHANDLER
// RUN: not emitrust-import-c %S/Inputs/exceptions-invalid/nested-try.cpp 2>&1 | FileCheck %s --check-prefix=NESTEDTRY
// RUN: not emitrust-import-c %S/Inputs/exceptions-invalid/try-in-method.cpp 2>&1 | FileCheck %s --check-prefix=TRYINMETHOD
// RUN: not emitrust-import-c %S/Inputs/exceptions-invalid/droppy-in-try.cpp 2>&1 | FileCheck %s --check-prefix=DROPPYINTRY
// RUN: not emitrust-import-c %S/Inputs/exceptions-invalid/try-no-throw.cpp 2>&1 | FileCheck %s --check-prefix=TRYNOTHROW

// W2.24 located-rejection ledger for the exceptions wave. The wave admits
// exactly the wave-1 gate — TU-level functions, ONE thrown scalar payload
// type per TU, direct calls only in the can-throw closure, closure members
// returning the payload type over arithmetic parameters, catch by value of
// the payload type (or catch(...)), and every unprotected throw/call
// landing in a closure member — and EVERYTHING outside it must stay a
// LOCATED rejection, because the alternative is a silently dropped
// exception (design.md W2.24's highest-severity spike finding). Two pins
// here are behavior-preserving controls, not new wordings: a THROW-FREE
// try keeps the historical generic CXXTryStmt fallback (the throw plan
// never activates), and a method-throw-ONLY TU keeps the historical
// generic CXXThrowExpr wording under FR-112's member omission (the
// planner's recursive walk deliberately skips method bodies: a method
// never joins the closure, and its throw is loud at its own import, so no
// edge into a method can lose an exception).
//
// A bare `throw;` with no active handler ("rethrow outside a catch
// handler") is pinned in test/Import/AST/stray-rethrow.test: static
// analysis reports that construct in every legal spelling, so the test
// builds its clang AST from nodes instead of parsing an input.

// Input file Inputs/exceptions-invalid/uncaught-throw.cpp.
// UNCAUGHTTHROW: uncaught-throw.cpp:5:3: error: unsupported: throw outside a try block in a function that cannot propagate exceptions

// Input file Inputs/exceptions-invalid/uncaught-call.cpp.
// UNCAUGHTCALL: uncaught-call.cpp:6:21: error: unsupported: call to a potentially-throwing function outside a try block in a function that cannot propagate exceptions

// Input file Inputs/exceptions-invalid/method-throw.cpp.
// METHODTHROW: method-throw.cpp:15:7: warning: unsupported: throw outside a try block in a function that cannot propagate exceptions (omitted: method 'get' of class 'S')
// METHODTHROW: method-throw.cpp:27:10: error: unsupported: call to unimported method 'S_get'

// Input file Inputs/exceptions-invalid/method-throw-only.cpp.
// METHODONLY: method-throw-only.cpp:9:7: warning: unsupported expression: CXXThrowExpr (omitted: method 'get' of class 'S')
// METHODONLY: method-throw-only.cpp:15:10: error: unsupported: call to unimported method 'S_get'

// Input file Inputs/exceptions-invalid/ctor-throw.cpp.
// CTORTHROW: ctor-throw.cpp:13:7: error: unsupported: throw outside a try block in a function that cannot propagate exceptions

// Input file Inputs/exceptions-invalid/noexcept-throw.cpp.
// NOEXCEPT: noexcept-throw.cpp:8:52: error: unsupported: a throw reaching a noexcept function (std::terminate has no image)

// Input file Inputs/exceptions-invalid/two-payloads.cpp.
// TWOPAYLOADS: two-payloads.cpp:10:5: error: unsupported: more than one thrown exception payload type in a translation unit

// Input file Inputs/exceptions-invalid/class-payload.cpp.
// CLASSPAYLOAD: class-payload.cpp:9:5: error: unsupported: thrown exception payload must be a supported scalar type

// Input file Inputs/exceptions-invalid/catch-by-ref.cpp.
// CATCHBYREF: catch-by-ref.cpp:10:17: error: unsupported: catch by reference

// Input file Inputs/exceptions-invalid/catch-mismatch.cpp.
// CATCHMISMATCH: catch-mismatch.cpp:10:19: error: unsupported: catch of a type other than the thrown payload type

// Input file Inputs/exceptions-invalid/address-taken.cpp.
// ADDRTAKEN: address-taken.cpp:9:20: error: unsupported: the address of a potentially-throwing function is taken

// Input file Inputs/exceptions-invalid/variadic-throw.cpp.
// VARIADICTHROW: variadic-throw.cpp:7:5: error: unsupported: a potentially-throwing function with a variadic signature

// Input file Inputs/exceptions-invalid/return-mismatch.cpp.
// RETMISMATCH: return-mismatch.cpp:4:8: error: unsupported: a potentially-throwing function must return the thrown payload type

// Input file Inputs/exceptions-invalid/pointer-param.cpp.
// PTRPARAM: pointer-param.cpp:4:23: error: unsupported: a potentially-throwing function with non-scalar parameters

// Input file Inputs/exceptions-invalid/multi-handler.cpp.
// MULTIHANDLER: multi-handler.cpp:8:3: error: unsupported: a try statement with more than one catch handler

// Input file Inputs/exceptions-invalid/nested-try.cpp.
// NESTEDTRY: nested-try.cpp:9:5: error: unsupported: a try statement nested inside another try or catch

// Input file Inputs/exceptions-invalid/try-in-method.cpp.
// TRYINMETHOD: try-in-method.cpp:14:5: warning: unsupported: try/catch outside a translation-unit-level function (omitted: method 'shielded' of class 'M')
// TRYINMETHOD: try-in-method.cpp:30:10: error: unsupported: call to unimported method 'M_shielded'

// Input file Inputs/exceptions-invalid/droppy-in-try.cpp.
// DROPPYINTRY: droppy-in-try.cpp:23:7: error: unsupported: a class with a destructor declared inside a try statement

// Input file Inputs/exceptions-invalid/try-no-throw.cpp.
// TRYNOTHROW: try-no-throw.cpp:6:3: error: unsupported statement: CXXTryStmt
