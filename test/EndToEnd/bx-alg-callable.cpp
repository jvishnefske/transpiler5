// REQUIRES: cargo
// FR-253: emitrust-bx C++ -> Rust, the algorithm rows that call a LOCAL
// closure (byte-diff vs clang++): count_if <=> bx::count_if, any_of /
// all_of / none_of <=> `.iter().copied().any/all(&p)` (none_of is !any_of),
// accumulate with an operation <=> `.copied().fold(init, &f)`, for_each <=>
// `.copied().for_each(&f)`, transform in place <=> bx::transform, and
// transform into std::back_inserter(w) <=> `w.extend(v.iter().copied().
// map(&f))`. The load-bearing rows: a closure that MODIFIES a by-reference
// capture (a call counter, a running total) -- the algorithm call IS a call of
// the closure, so the effect lands in both languages, and the closure is
// passed as `&mut f`; a by-copy closure whose captured value changes after it
// is made (the algorithm sees the copy); an accumulate whose operation is not
// commutative (the left-to-right order is observable); a predicate that
// prints (one algorithm per statement: FR-263). UB-free, inputs from an LCG.
// RUN: %emitrust-bx --emit=crate %s -o %t.crate --build
// RUN: clang++ -std=c++23 %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/bx_alg_callable > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
#include <algorithm>
#include <cstdio>
#include <iterator>
#include <numeric>
#include <vector>
#include <print>

std::vector<int> make(int n, int seed) {
    std::vector<int> v;
    auto x = static_cast<unsigned>(seed);
    for (int i = 0; i < n; ++i) {
        x = x * 1103515245U + 12345U;
        v.push_back(static_cast<int>((x >> 16) % 61U) - 30);
    }
    return v;
}

void predicates(int seed) {
    std::vector<int> v = make(25, seed);
    int lim = seed % 7;
    auto big = [lim](int a) {
        return a > lim;
    };
    lim = 1000;
    int seen = 0;
    auto neg = [&seen](int a) {
        seen += 1;
        return a < 0;
    };
    long long n = std::ranges::count_if(v, big);
    long long m = std::ranges::count_if(v, neg);
    bool any = std::ranges::any_of(v, neg);
    bool all = std::ranges::all_of(v, neg);
    bool none = std::ranges::none_of(v, big);
    std::println("pred: {} {} {} {} {} {} {}", n, m, static_cast<int>(any), static_cast<int>(all), seen, static_cast<int>(none), lim);
}

void folds(int seed) {
    std::vector<int> v = make(12, seed);
    auto horner = [](long long acc, int d) {
        return acc * 3LL + static_cast<long long>(d);
    };
    long long h = std::accumulate(v.begin(), v.end(), 1LL, horner);
    int steps = 0;
    auto maxer = [&steps](int acc, int a) {
        steps += 1;
        if (a > acc) {
            return a;
        }
        return acc;
    };
    int best = std::accumulate(v.begin(), v.end(), -100, maxer);
    std::vector d = {0.5, 0.25, 4.0};
    auto halve = [](double acc, double x) {
        return acc / 2.0 + x;
    };
    double hd = std::accumulate(d.begin(), d.end(), static_cast<double>(seed), halve);
    std::println("fold: {} {} {} {:.4f}", h, best, steps, hd);
}

void effects(int seed) {
    std::vector<int> v = make(10, seed);
    long long total = 0;
    int calls = 0;
    auto add = [&total, &calls](int a) {
        total = total * 7LL + static_cast<long long>(a);
        calls += 1;
    };
    std::ranges::for_each(v, add);
    std::ranges::for_each(v, add);
    auto shout = [](int a) {
        std::print("<{}>", a);
    };
    std::ranges::for_each(v, shout);
    std::println("\neach: {} {}", total, calls);
}

void transforms(int seed) {
    std::vector<int> v = make(8, seed);
    int k = seed % 5;
    auto twice = [k](int a) {
        return a * 2 + k;
    };
    std::ranges::transform(v, v.begin(), twice);
    std::vector sq = {99LL};
    auto widen = [](int a) {
        return static_cast<long long>(a) * static_cast<long long>(a) * 100000LL;
    };
    std::ranges::transform(v, std::back_inserter(sq), widen);
    int order = 0;
    auto stamp = [&order](int a) {
        order += 1;
        return a * 100 + order;
    };
    std::ranges::transform(v, v.begin(), stamp);
    std::print("transform:");
    for (int x : v) {
        std::print(" {}", x);
    }
    std::print(" |");
    for (long long x : sq) {
        std::print(" {}", x);
    }
    std::println(" | {} {}", order, sq.size());
}

int main() {
    predicates(3);
    predicates(77);
    folds(5);
    folds(2024);
    effects(9);
    transforms(13);
    transforms(-8);
    return 0;
}
