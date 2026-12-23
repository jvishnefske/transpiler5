// REQUIRES: cargo
// Stage 6 of the owner-struct self-reference extension (design.md FR-38
// follow-on), the FULL union-find.c differential end-to-end capstone.
// Stages 2-5 (test/EndToEnd/array-self-ref-member.c,
// array-self-ref-member-chain.c, array-self-ref-member-cross-param.c) each
// exercised one isolated sub-shape of this program in a minimal `struct
// node`. This test is the real thing, near-verbatim from
// test/RealWorld/Inputs/union-find.c (a disjoint-set port of the Linux
// kernel's lib/union_find.c) authored as a proper lit differential test:
// `struct uf_node { struct uf_node *parent; unsigned rank; }` self-reference
// promotes to an `emitrust.enum_def` (Stage 2), `uf_find`'s path-compressing
// walk exercises B3/B4/loop-comparison (Stage 4), and `uf_union`'s
// `root1 == root2` compares two INDEPENDENTLY-traced parameters (Stage 5's
// B5 carve-out) before repointing one root's `parent` (the enum field) and
// bumping the other's plain `rank` field. `connected` reuses the same
// cross-parameter equality read-only. main builds 8 nodes, unions them into
// three groups ({0,1,2,3}, {4,5}, {6,7}), and prints the full connectivity
// matrix plus final ranks so the differential harness has dense output to
// diff between native C and the transpiled Rust. Deterministic, no UB.
// RUN: emitrust-cc --emit=crate %s -o %t.crate --build
// RUN: grep "enum_def\|struct.*_Bases\|Bases" %t.crate/src/main.rs
// RUN: grep "match" %t.crate/src/main.rs
// RUN: not grep "unsafe" %t.crate/src/main.rs
// RUN: clang -std=c11 %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/union_find > %t.rust.out
// RUN: diff %t.native.out %t.rust.out

int printf(const char *, ...);

struct uf_node {
  struct uf_node *parent;
  unsigned int rank;
};

void uf_node_init(struct uf_node *node) {
  node->parent = node;
  node->rank = 0;
}

struct uf_node *uf_find(struct uf_node *node) {
  struct uf_node *parent;
  while (node->parent != node) {
    parent = node->parent;
    node->parent = parent->parent;
    node = parent;
  }
  return node;
}

void uf_union(struct uf_node *node1, struct uf_node *node2) {
  struct uf_node *root1 = uf_find(node1);
  struct uf_node *root2 = uf_find(node2);

  if (root1 == root2)
    return;

  if (root1->rank < root2->rank) {
    root1->parent = root2;
  } else if (root1->rank > root2->rank) {
    root2->parent = root1;
  } else {
    root2->parent = root1;
    root1->rank++;
  }
}

int connected(struct uf_node *a, struct uf_node *b) {
  const struct uf_node *root1 = uf_find(a);
  const struct uf_node *root2 = uf_find(b);
  return root1 == root2 ? 1 : 0;
}

#define N 8

int main(void) {
  struct uf_node nodes[N];
  int i;

  for (i = 0; i < N; i++)
    uf_node_init(&nodes[i]);

  uf_union(&nodes[0], &nodes[1]);
  uf_union(&nodes[2], &nodes[3]);
  uf_union(&nodes[1], &nodes[2]);
  uf_union(&nodes[4], &nodes[5]);
  uf_union(&nodes[6], &nodes[7]);

  for (i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      printf("connected(%d,%d)=%d\n", i, j, connected(&nodes[i], &nodes[j]));

  for (i = 0; i < N; i++)
    printf("rank[%d]=%u\n", i, nodes[i].rank);

  return 0;
}
