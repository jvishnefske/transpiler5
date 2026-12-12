// trap: Rust -> C++ -- an out-of-range f64 -> i32 conversion: `bx::f64_to_i32` panics where C++ is undefined (Rust's `as` would saturate silently).
fn conv(x: f64) -> i32 {
    return bx::f64_to_i32(x);
}

fn main() {
    let mut x: f64 = 1e10;
    x *= 3.0;
    print!("{}\n", conv(x));
}

mod bx {
    pub const fn f64_to_i32(x: f64) -> i32 {
        let t: f64 = x.trunc();
        assert!(t >= -2147483648.0 && t < 2147483648.0, "bx::f64_to_i32: the value does not fit (undefined behaviour in C++)");
        t as i32
    }
}
