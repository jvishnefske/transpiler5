// A project that DEFINES its own `alloca` keeps the ordinary-call lowering:
// `asAllocCall`'s `hasBody` guard means a definition of the name is never a
// promotable allocation, exactly as it already was for `malloc`. The caller
// returns a comparison of the result, not the result itself, so the input
// stays well-defined even under a reading that takes the call for the
// builtin stack allocator.
long alloca(unsigned long n) { return (long)n; }

int user_defined_alloca(void) { return alloca(16) == 16; }
