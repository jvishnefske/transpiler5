// trap: Rust -> C++ -- `a + 1` at i32::MAX panics with overflow checks on; the C++ image is undefined.
fn top(a: i32) -> i32 {
    return a + 1;
}

fn main() {
    let mut big: i32 = 2147483646;
    big += 1;
    print!("{}\n", top(big));
}
