// trap: Rust -> C++ -- `x as i32` of an f64 saturates in Rust and is undefined out of range in C++: refused, the subset spells `bx::f64_to_i32`.
fn conv(x: f64) -> i32 {
    return x as i32;
}

fn main() {
    print!("{}\n", conv(2.5));
}
