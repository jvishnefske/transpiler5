// trap: Rust -> C++ -- division by zero panics; the C++ image is undefined.
fn quot(a: i32, b: i32) -> i32 {
    return a / b;
}

fn main() {
    let mut z: i32 = 1;
    z -= 1;
    print!("{}\n", quot(7, z));
}
