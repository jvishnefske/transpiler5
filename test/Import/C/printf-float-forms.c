// RUN: emitrust-import-c %s | FileCheck %S/Inputs/printf-float-forms.c.checks

// C99-47: the floating directive family. Bare %f (and its C synonym %lf)
// keeps the __emitrust_fmt_f64 fast path; %F/%e/%E/%g/%G and any %f with
// flags, width, or precision route through the __emitrust_fmt_float
// helper (conv 0=f, 1=e, 2=g; flag bits '-'=1, '0'=2, '+'=4, ' '=8,
// '#'=16, uppercase=32).

int printf(const char *fmt, ...);

int main(void) {
  double x = 1.5;

  // Bare %f/%lf keep the existing fast path.
  printf("%f %lf\n", x, x);

  // Adjusted %f and the e/g families go through __emitrust_fmt_float.
  printf("%.2f %10.3f %-10f %+f % f %#.0f %08.2f\n", x, x, x, x, x, x, x);
  printf("%e %E %.0e %+10.3e\n", x, x, x, x);
  printf("%g %G %#g %.17g %le\n", x, x, x, x, x);
  printf("%F\n", x);

  return 0;
}

// Both float helpers are emitted once at module level: the bare-%f one
// and the exact C99 f/e/g family (digits extractor, exponent renderer,
// and the main entry).
