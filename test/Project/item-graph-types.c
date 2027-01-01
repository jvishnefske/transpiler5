// FR-40: the type and data edges of the item graph. Pins that nested
// records produce `Field` edges (a self-referential POINTER one a
// `FieldIndirect` self-edge), that an enum named by a field is a `Field` edge to an
// `kind=enum` node, that signature types are `SigType` while body-only
// mentions (local declarations, casts, `sizeof` operands) are `BodyType`,
// that a global read and a global written from the same function produce
// BOTH a `ReadsGlobal` and a `WritesGlobal` edge, that taking a function's
// address from a global initializer is a `TakesAddressOf` edge out of the
// GLOBAL's node, that taking a GLOBAL's address (`&origin`) records
// `AddressOfGlobal` alongside the historical `ReadsGlobal` (FR-62), and
// that a global's own declared type is a `SigType` edge.
// RUN: emitrust-cc --emit=item-graph %s -o - | FileCheck %S/Inputs/item-graph-types.c.checks

enum Level { LOW, HIGH };

struct Leaf {
  int value;
};

struct Branch {
  struct Leaf leaf;
  enum Level level;
};

struct Chain {
  struct Chain *next;
};

int total;
static int scratch;

int measure(const struct Branch *b);

int measure(const struct Branch *b) {
  struct Leaf local;
  local.value = (int)sizeof(struct Chain);
  total += local.value;
  scratch = total;
  return (int)b->level;
}

int (*hook)(const struct Branch *) = measure;

struct Branch origin;

int main(void) { return measure(&origin); }
