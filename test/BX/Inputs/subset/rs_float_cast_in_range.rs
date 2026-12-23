// trap: Rust -> C++ -- f64 -> integer for values that fit after truncation, 2147483647.5 and -0.5 included.
fn conv(x: f64) -> i32 {
    return bx::f64_to_i32(x);
}

fn main() {
    let u: u8 = bx::f64_to_u8(-0.5);
    print!("{} {} {}\n", conv(-2.75), conv(2147483647.5), u as i32);
}

mod bx {
    pub const fn f64_to_u8(x: f64) -> u8 {
        let t: f64 = x.trunc();
        assert!(t >= 0.0 && t < 256.0, "bx::f64_to_u8: the value does not fit (undefined behaviour in C++)");
        t as u8
    }

    pub const fn f64_to_i32(x: f64) -> i32 {
        let t: f64 = x.trunc();
        assert!(t >= -2147483648.0 && t < 2147483648.0, "bx::f64_to_i32: the value does not fit (undefined behaviour in C++)");
        t as i32
    }
}
