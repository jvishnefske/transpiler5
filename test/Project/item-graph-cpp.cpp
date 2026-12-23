// FR-40 on C++ input (W2.0 subset). Pins the namespace-flattened node keys
// the importer emits — `ns_<name>_` per level, composing for nested
// namespaces, and the fixed `ns_anon_` tag for an anonymous namespace — the
// transparency of `extern "C" { ... }` (a LinkageSpecDecl contributes
// nothing to a name, matching C linkage), and that a `class` is a record
// node whose direct base class is a `Base` edge.
// RUN: emitrust-ast-probe --emit=item-graph globals %s | FileCheck %s
// RUN: emitrust-ast-probe --emit=check globals %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
//
// The three namespaced globals are part of the subject, and static analysis
// reports every mutable namespace-scope variable (cpp:S5421), so this file is
// the Sonar-clean TWIN: each is a static member of its namespace's `Globals`,
// defined where the original declared it, and emitrust-ast-probe's `globals`
// case (tools/emitrust-ast-probe/DeclarationCases.cpp) turns them back into
// the namespace-scope globals in the parsed AST before the FR-40 graph is
// built from it (`--emit=item-graph`, emitrust-cc's own graph builder).

class Shape {
public:
  int tag;
};

class Circle : public Shape {
public:
  int radius;
};

namespace outer {
struct Globals {
  static int width;
};
int Globals::width;
int area(int side) { return side * side; }

namespace inner {
struct Globals {
  static int depth;
};
int Globals::depth;
int volume(int side) { return area(side) * Globals::depth; }
} // namespace inner
} // namespace outer

namespace {
struct Globals {
  static int hidden_count;
};
int Globals::hidden_count;
int bump() { return Globals::hidden_count + 1; }
} // namespace

extern "C" {
int plain_c(const Circle *c) { return c->radius; }
}

int main(void) {
  Circle c;
  c.radius = outer::inner::volume(2) + outer::Globals::width + bump();
  return plain_c(&c);
}

// A `class` is a record node exactly like a `struct`; a namespace chain
// flattens into the symbol, and an anonymous namespace takes `ns_anon_`.
// `extern "C"` contributes nothing, so `plain_c` keeps its bare name.
// CHECK:      node Circle kind=record def=1 linkage=extern tu=0 loc={{.*}}item-graph-cpp.cpp:24:7
// CHECK-NEXT: node NS_OUTER_NS_INNER_DEPTH kind=global def=1 linkage=extern tu=0 loc={{.*}}item-graph-cpp.cpp:40:14
// CHECK-NEXT: node NS_OUTER_WIDTH kind=global def=1 linkage=extern tu=0 loc={{.*}}item-graph-cpp.cpp:33:14
// CHECK-NEXT: node Shape kind=record def=1 linkage=extern tu=0 loc={{.*}}item-graph-cpp.cpp:19:7
// CHECK-NEXT: node TU0_NS_ANON_HIDDEN_COUNT kind=global def=1 linkage=intern tu=0 loc={{.*}}item-graph-cpp.cpp:49:14
// CHECK-NEXT: node c_main kind=function def=1 linkage=extern tu=0 loc={{.*}}item-graph-cpp.cpp:57:5
// CHECK-NEXT: node ns_anon_bump kind=function def=1 linkage=intern tu=0 loc={{.*}}item-graph-cpp.cpp:50:5
// CHECK-NEXT: node ns_outer_area kind=function def=1 linkage=extern tu=0 loc={{.*}}item-graph-cpp.cpp:34:5
// CHECK-NEXT: node ns_outer_ns_inner_volume kind=function def=1 linkage=extern tu=0 loc={{.*}}item-graph-cpp.cpp:41:5

// An anonymous-namespace VARIABLE additionally takes the per-TU tag while a
// function in the same namespace does not: `globalVarSymbolName` keys off
// clang's `isExternallyVisible` (false in an anonymous namespace) whereas
// `mlirFuncName` keys off an explicit `static` storage class. The graph
// shares those exact functions, so it reproduces the importer's asymmetry
// rather than papering over it — the node key stays the emitted item name.
// CHECK-NEXT: node plain_c kind=function def=1 linkage=extern tu=0 loc={{.*}}item-graph-cpp.cpp:54:5

// The base class is a Base edge, not a Field one.
// CHECK-NEXT: edge Circle -> Shape kind=Base
// CHECK-NEXT: edge c_main -> ns_anon_bump kind=Calls
// CHECK-NEXT: edge c_main -> ns_outer_ns_inner_volume kind=Calls
// CHECK-NEXT: edge c_main -> plain_c kind=Calls
// CHECK-NEXT: edge c_main -> Circle kind=BodyType
// CHECK-NEXT: edge c_main -> NS_OUTER_WIDTH kind=ReadsGlobal
// CHECK-NEXT: edge ns_anon_bump -> TU0_NS_ANON_HIDDEN_COUNT kind=ReadsGlobal
// CHECK-NEXT: edge ns_outer_ns_inner_volume -> ns_outer_area kind=Calls
// CHECK-NEXT: edge ns_outer_ns_inner_volume -> NS_OUTER_NS_INNER_DEPTH kind=ReadsGlobal
// CHECK-NEXT: edge plain_c -> Circle kind=SigType
// CHECK-NOT:  edge
