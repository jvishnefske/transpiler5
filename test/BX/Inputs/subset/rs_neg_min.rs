// trap: Rust -> C++ -- negating i32::MIN panics with overflow checks on; the C++ image is undefined.
fn neg(a: i32) -> i32 {
    return -a;
}

fn main() {
    let mut m: i32 = -2147483647;
    m -= 1;
    print!("{}\n", neg(m));
}
