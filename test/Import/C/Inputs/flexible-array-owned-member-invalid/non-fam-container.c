// SCOPE pin (positive): a NON-FAM container holding the same member imports
// TODAY with the member as a plain i64 static-binding slot and whole-struct
// copies allowed; lifting it needs the translate Copy-drop generalization
// (an `Option<` arm) plus the assignment rejection — deferred, so the shape
// must keep importing byte-identically.
struct hs_index { unsigned short size; short index[]; };
struct enc2 { unsigned short n; struct hs_index *search_index; };

void clone2(struct enc2 *a, const struct enc2 *b) {
  *a = *b;
}
