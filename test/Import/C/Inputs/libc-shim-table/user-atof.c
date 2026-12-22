// A project-supplied atof is NOT intercepted: the call imports as an
// ordinary func.call to the user definition, exactly as a user-supplied
// abs/atoi/puts does. The shim table is a fallback for names the project
// leaves to libc, never an override of the project's own code.
double atof(const char *s) { return s[0] == '9' ? 9.0 : 0.0; }
int main(void) {
  return atof("9") > 1.0;
}
