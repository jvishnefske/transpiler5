// trap: Rust -> C++ -- popping an empty Vec: `v.pop().unwrap()` panics where C++ is undefined (a bare `v.pop()` would be a silent no-op).
fn main() {
    let mut v: Vec<i32> = Vec::new();
    v.pop().unwrap();
    print!("{}\n", v.len());
}
