// trap: Rust -> C++ -- a shift by the width panics with overflow checks on; the C++ image is undefined.
fn shl(a: u32, s: u32) -> u32 {
    return a << s;
}

fn main() {
    let mut s: u32 = 31u32;
    s = s.wrapping_add(1u32);
    print!("{}\n", shl(1u32, s));
}
