// FR-167 PHASE 2 MOVED THIS PIN FORWARD. A pointer-array arm still has no
// `[i64; N]` admission -- the FR-107 widening deliberately stops at a
// STRUCT MEMBER -- but the union that contains it is no longer killed by
// that: `collectUnionSlot`'s refusal is now a TRIAL, and the fallback is
// FR-78's sizeof-sized opaque blob (16 bytes here). The pointer arm gets
// no representation and every access through it is a located rejection;
// only the DECLARATION moved. `-NOT` guards that the pointer rejection
// does not ALSO surface -- a union that imports must not print an error.
union U { int *m[2]; int n; };
union U g;
