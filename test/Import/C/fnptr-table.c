// CTS-BR (00216): function-pointer TABLES and void* fn-ptr members.
// (1) A never-written global array of function pointers imports as an
// `!emitrust.array<Nx!emitrust.fn_ptr<...>>` global whose folded
// element list honors designator overrides (the 00216 [0 ... 2] range
// pre-fill is fully overridden by the per-index designators); an
// indexed call `table[i]()` is an ordinary subscript load feeding
// `emitrust.call_indirect`. (2) A struct member declared `void *` whose
// every stored value across the TU is the address of a function of ONE
// signature (the T1.1 holder bound: never reassigned after aggregate
// initialization) imports as a fn_ptr member; reading it into a
// fn-ptr local and calling through the local works with both a global
// and a local array of such structs, and with both the compound-literal
// and the bare-address initializer element spellings.
//
// RUN: emitrust-import-c %s | FileCheck %S/Inputs/fnptr-table.c.checks

int printf(const char *, ...);

void sys_ni(void) { printf("ni\n"); }
void sys_one(void) { printf("one\n"); }
void sys_two(void) { printf("two\n"); }
void sys_three(void) { printf("three\n"); }

typedef void (*fptr)(void);
const fptr table[3] = {
    [0 ... 2] = &sys_ni,
    [0] = sys_one,
    [1] = sys_two,
    [2] = sys_three,
};

void test_multi_relocs(void) {
  int i;
  for (i = 0; i < sizeof(table) / sizeof(table[0]); i++)
    table[i]();
}

struct Wrap {
    void *func;
};
int global;
void inc_global(void) {
  global++;
}

struct Wrap global_wrap[] = {
    ((struct Wrap) {inc_global}),
    inc_global,
};

void test_compound_with_relocs(void) {
  struct Wrap local_wrap[] = {
      ((struct Wrap) {inc_global}),
      inc_global,
  };
  void (*p)(void);
  p = global_wrap[0].func;
  p();
  p = global_wrap[1].func;
  p();
  p = local_wrap[0].func;
  p();
  p = local_wrap[1].func;
  p();
}
// Reading the void* member yields the fn_ptr value; no cast op is
// needed for the assignment to p.

int main(void) {
  test_compound_with_relocs();
  test_multi_relocs();
  printf("%d\n", global);
  return 0;
}
