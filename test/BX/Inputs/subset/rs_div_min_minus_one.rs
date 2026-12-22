// trap: Rust -> C++ -- i32::MIN / -1 panics; the C++ image is undefined.
fn quot(a: i32, b: i32) -> i32 {
    return a / b;
}

fn main() {
    let mut m: i32 = -2147483647;
    m -= 1;
    let mut d: i32 = 0;
    d -= 1;
    print!("{}\n", quot(m, d));
}
