// Whole-record assignment: C copies the fields only (never the tail); the
// owned-Vec representation has no equivalent, so the site rejects.
typedef struct {
  unsigned short n;
  unsigned char tail[];
} rec;

void copy(rec *a, const rec *b) {
  *a = *b;
}
