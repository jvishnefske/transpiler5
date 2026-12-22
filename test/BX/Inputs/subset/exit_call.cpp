// trap: control flow -- std::exit. Scylla turned exit into a panic
// (R-EXTERN-FN). The exit sits behind a test so the `return` after it is live
// code rather than a statement that can never run.
#include <cstdlib>
#include <print>

int main() {
    std::println("a");
    int code = 3;
    if (code != 0) {
        std::exit(code);
    }
    return code;
}
