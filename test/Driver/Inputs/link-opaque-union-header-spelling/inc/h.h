// Both arms are TAGLESS aggregates of the same size, which is exactly the
// FR-78 opaque-blob admission and exactly the shape whose canonical type
// string carried a source path.
struct Node {
  int type;
  union {
    struct {
      int a;
      int b;
    } value;
    struct {
      long c;
    } leaf;
  } u;
};
int use_a(const struct Node *n);
int use_b(const struct Node *n);

