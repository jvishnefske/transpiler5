// The tolower TABLE read, hand-written (this is what the -O2 statement-
// expression expansion contains): a different table, no mask, and no
// admitted image -- the half-(a) wording still names it.
extern const int **__ctype_tolower_loc(void);
int table_tolower(int c) {
  if ((*__ctype_tolower_loc())[c])
    return 1;
  return 0;
}
