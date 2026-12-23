// trap: Rust -> C++ -- unsigned division by zero panics; the C++ image is undefined.
fn quot(a: u32, b: u32) -> u32 {
    return a / b;
}

fn main() {
    let mut z: u32 = 1u32;
    z = z.wrapping_sub(1u32);
    print!("{}\n", quot(7u32, z));
}
