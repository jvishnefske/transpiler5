// RUN: not emitrust-import-c %S/Inputs/virtual-methods-values-invalid/ptr-param.cpp 2>&1 | FileCheck %s --check-prefix=PTRPARAM
// RUN: not emitrust-import-c %S/Inputs/virtual-methods-values-invalid/implicit-this.cpp 2>&1 | FileCheck %s --check-prefix=THISCALL
// RUN: not emitrust-ast-probe unqualified-ctor-calls %S/Inputs/virtual-methods-values-invalid/ctor-body.cpp 2>&1 | FileCheck %s --check-prefix=CTORCALL
// RUN: emitrust-ast-probe --emit=check unqualified-ctor-calls %S/Inputs/virtual-methods-values-invalid/ctor-body.cpp | FileCheck %S/Inputs/declaration-probe.checks --check-prefix=SHAPE
// RUN: not emitrust-import-c %S/Inputs/virtual-methods-values-invalid/two-object-dynamic.cpp 2>&1 | FileCheck %s --check-prefix=TWOOBJ
// RUN: not emitrust-import-c %S/Inputs/virtual-methods-values-invalid/exact-two-virtual.cpp 2>&1 | FileCheck %s --check-prefix=EXACTVIRT
// RUN: not emitrust-import-c %S/Inputs/virtual-methods-values-invalid/exact-two-nonvirtual.cpp 2>&1 | FileCheck %s --check-prefix=EXACTNONV
// RUN: not emitrust-ast-probe globals %S/Inputs/virtual-methods-values-invalid/global-object-virtual.cpp 2>&1 | FileCheck %s --check-prefix=GLOBALVIRT
// RUN: emitrust-ast-probe --emit=c globals %S/Inputs/virtual-methods-values-invalid/global-object-virtual.cpp | FileCheck %S/Inputs/declaration-probe.checks --check-prefix=GLOBALVIRT
// RUN: emitrust-ast-probe --emit=check globals %S/Inputs/virtual-methods-values-invalid/global-object-virtual.cpp | FileCheck %S/Inputs/declaration-probe.checks --check-prefix=SHAPE
// RUN: not emitrust-import-c %S/Inputs/virtual-methods-values-invalid/nullable-pointer.cpp 2>&1 | FileCheck %s --check-prefix=NULLABLEPTR
// RUN: not emitrust-import-c %S/Inputs/virtual-methods-values-invalid/qualified-virtual-ptr.cpp 2>&1 | FileCheck %s --check-prefix=QUALPTR
// RUN: not emitrust-import-c %S/Inputs/virtual-methods-values-invalid/sizeof-multi-virtual.cpp 2>&1 | FileCheck %s --check-prefix=SIZEOFMV
// RUN: not emitrust-import-c %S/Inputs/virtual-methods-values-invalid/base-reference.cpp 2>&1 | FileCheck %s --check-prefix=BASEREF
// RUN: not emitrust-import-c %S/Inputs/virtual-methods-values-invalid/new-delete.cpp 2>&1 | FileCheck %s --check-prefix=NEWDEL
// RUN: not emitrust-import-c %S/Inputs/virtual-methods-values-invalid/box-receiver.cpp 2>&1 | FileCheck %s --check-prefix=BOXPTR
// RUN: not emitrust-cc --emit=import %S/Inputs/virtual-methods-values-invalid/pure-qualified-call.cpp -o - 2>&1 | FileCheck %s --check-prefix=PUREUSE
// RUN: not emitrust-import-c %S/Inputs/virtual-methods-values-invalid/abstract-value.cpp 2>&1 | FileCheck %s --check-prefix=ABSTRACT

// W2.19a/W2.19b located-rejection ledger for virtual methods. W2.19a
// admitted virtual methods on VALUES (static bind is exact: a value's
// static type IS its dynamic type); W2.19b admitted virtual calls
// through a pointer whose region binds EXACTLY ONE local object (the
// FR-120 single-object fact: the object's dynamic type is statically
// known, so the call DEVIRTUALIZES to its final overrider -- pinned
// positive in virtual-methods-devirt.cpp). Everything below is a channel
// where the receiver's dynamic type is NOT statically known -- or where
// the emission model cannot carry the resolved call -- and each stays a
// located rejection; nothing may silently emit a statically-bound call
// that C++ would dispatch dynamically.
//
// The measured reason, one per case:
//
// * a virtual call through a pointer-shaped receiver whose one object is
//   NOT statically known is the W2.19a soundness fence, unchanged in
//   `emitCXXMemberCall`'s receiver lambda: a pointer PARAMETER (the
//   caller set is open -- any caller may pass a derived object), and
//   implicit/explicit `this` (the measured W2.19a miscompile: without
//   the fence `d.callf()` -- where `B::callf` returns `this->f()` and
//   `D` overrides `f` -- compiles clean and prints 1 where the native
//   prints 3). The ctor-body call stays deliberately over-rejected (C++
//   ctor semantics equal static bind -- a recorded future carve-out
//   candidate, not this wave). The W2.21 unique_ptr receiver (`bp->f()`
//   over a Box) is intercepted ABOVE the lambda and KEEPS its own copy
//   of the fence: the payload type is exact today (only the same-T
//   `make_unique<T>` initializer is recognized), which would make devirt
//   free -- but that is an invariant no byte-diff oracle guards and no
//   REGION fact backs (the Box has no single-object region), so the
//   call stays over-rejected until one does.
// * a pointer bound to TWO objects of DIFFERENT dynamic types is THE
//   soundness floor of devirtualization -- the case where devirt would
//   pick wrong. Post-peel the two upcast bindings land in the planner's
//   multi-base model, whose element-type uniformity check (derived
//   objects viewed as the base are not "degenerate objects of the
//   pointee type") fires the JOIN rejection naming both objects and
//   both sites. The exact-type twin (two objects of ONE polymorphic
//   type) splits by call kind: a VIRTUAL call keeps the fence wording
//   (devirt requires the single-object fact), a NON-virtual call rides
//   to the deref and keeps the historical MULTIOBJ wording.
// * a pointer to a GLOBAL polymorphic object: closed upstream -- a
//   polymorphic class's default constructor is non-trivial (vptr), so
//   the GLOBAL itself is a located rejection and the pointer never
//   binds; the devirt gate additionally requires a LOCAL base, so the
//   fence backstops any future global admission (the globals planner
//   itself stays unrelaxed both ways, pinned in
//   struct-pointer-methods-invalid.cpp).
// * a NULLABLE region (a null constant ever assigned): the devirt gate
//   keys on the plain degenerate single-object binding only; the
//   Option-of-cursor shape keeps the fence.
// * a QUALIFIED call through the pointer (`p->B::f()`): C++ binds it
//   statically, so devirtualizing to the override would be a MISCOMPILE;
//   the gate skips qualified callees and the fence holds (deliberate
//   over-reject -- admitting the static bind is a future carve-out).
// * sizeof/alignof of a polymorphic class: the W2.26 screen, which keyed
//   on `isPolymorphic()` from day one and so covers multi-virtual
//   classes with no change -- pinned here because the class-level gate
//   used to win first and the screen is now the only thing standing.
// * a base REFERENCE (`B &r = d;`): reference locals are not modeled at
//   all; the pre-existing rejection is unchanged.
// * new/delete of a polymorphic class: a new-expression is not an
//   address the pointer planner accepts; unchanged.
// * a QUALIFIED call to a body-less PURE virtual (`i.Pure::f()`): the
//   pure method rides the FR-47 stub channel (omitted when uncalled,
//   pinned positive in virtual-methods-values.cpp); the only way to call
//   it fails LOUDLY at project finalization under the FR-52 marker
//   contract. Project-level, so driven through `emitrust-cc`.
// * direct instantiation of an ABSTRACT class: clang rejects it upstream
//   of the importer, located; the importer never sees a pure-virtual
//   VALUE, which is why admitting the abstract base as a base-as-field
//   subobject is sound.

// Input file Inputs/virtual-methods-values-invalid/ptr-param.cpp.
// PTRPARAM: ptr-param.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: virtual method call through a pointer

// Input file Inputs/virtual-methods-values-invalid/implicit-this.cpp.
// The MEASURED miscompile shape (native 3, unfenced image 1): `callf`'s
// implicit-`this` receiver is a CXXThisExpr -- pointer-typed, so it takes
// the same fence. Inside an ordinary METHOD body the failure rides the
// FR-112 containment channel: the method is OMITTED with the warning
// below, the class and its siblings import, and the USE is the located
// error.
// THISCALL: implicit-this.cpp:{{[0-9]+}}:{{[0-9]+}}: warning: unsupported: virtual method call through a pointer (omitted: method 'callf' of class 'B')
// THISCALL: implicit-this.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: call to unimported method 'B_callf'

// Input file Inputs/virtual-methods-values-invalid/ctor-body.cpp.
// A virtual call inside a CONSTRUCTOR body: C++'s own semantics bind it
// statically (the dynamic type IS the class under construction), so this
// shape is semantically a future carve-out -- but it is REJECTED this
// wave, located at the call, because a constructor cannot ride the
// FR-112 omission channel and the fence deliberately keys on the
// pointer-shaped receiver alone. This is the explicit ctor rejection the
// W2.19 spike record asked for.
// CTORCALL: ctor-body.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: virtual method call through a pointer

// Input file Inputs/virtual-methods-values-invalid/two-object-dynamic.cpp.
  // TWOOBJ: two-object-dynamic.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer 'p' would join objects 'd1' and 'd2' into one region

// Input file Inputs/virtual-methods-values-invalid/exact-two-virtual.cpp.
  // EXACTVIRT: exact-two-virtual.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: virtual method call through a pointer

// Input file Inputs/virtual-methods-values-invalid/exact-two-nonvirtual.cpp.
  // EXACTNONV: exact-two-nonvirtual.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: dereference of a pointer bound to multiple objects with a non-scalar element type

// Input file Inputs/virtual-methods-values-invalid/global-object-virtual.cpp.
// GLOBALVIRT: global-object-virtual.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: non-constant global initializer

// Input file Inputs/virtual-methods-values-invalid/nullable-pointer.cpp.
  // NULLABLEPTR: nullable-pointer.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: virtual method call through a pointer

// Input file Inputs/virtual-methods-values-invalid/qualified-virtual-ptr.cpp.
  // QUALPTR: qualified-virtual-ptr.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: virtual method call through a pointer

// Input file Inputs/virtual-methods-values-invalid/sizeof-multi-virtual.cpp.
  // SIZEOFMV: sizeof-multi-virtual.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: sizeof/alignof of a polymorphic class

// Input file Inputs/virtual-methods-values-invalid/base-reference.cpp.
// BASEREF: base-reference.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: reference types are not yet supported

// Input file Inputs/virtual-methods-values-invalid/new-delete.cpp.
// NEWDEL: new-delete.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer assigned a non-address value

// Input file Inputs/virtual-methods-values-invalid/box-receiver.cpp.
// BOXPTR: box-receiver.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: virtual method call through a pointer

// Input file Inputs/virtual-methods-values-invalid/pure-qualified-call.cpp.
// PUREUSE: error: unsupported: function 'pure_f' is referenced but not defined in any translation unit

// Input file Inputs/virtual-methods-values-invalid/abstract-value.cpp.
// ABSTRACT: abstract-value.cpp:{{[0-9]+}}:{{[0-9]+}}: error: variable type 'Pure' is an abstract class
