// The gap layout's tail access through a parameter keeps the historical
// located FAM wording (the record never grew a Vec field).
typedef struct {
  unsigned char a;
  unsigned short b;
  unsigned char c;
  unsigned char tail[];
} gap;

unsigned char read_gap(const gap *g) {
  return g->tail[0];
}
