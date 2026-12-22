// The non-Vec-mappable element's access keeps the HISTORICAL FAM wording
// (the record never grew a Vec field) — the pre-FR-94 pin, preserved.
typedef struct {
  unsigned short size;
  long double t[];
} nv;

long double read_nv(const nv *p) {
  return p->t[0];
}
