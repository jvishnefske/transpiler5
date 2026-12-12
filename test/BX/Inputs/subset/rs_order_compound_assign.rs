// trap: Rust -> C++ -- `x += f(&mut x)`.
fn bump(x: &mut i32) -> i32 {
    *x += 10;
    return 1;
}

fn main() {
    let mut x: i32 = 1;
    x += bump(&mut x);
    print!("{}\n", x);
}
