// trap: Rust -> C++ -- a bare `v.pop();` is a silent no-op on an empty Vec and undefined in C++: refused, the subset spells `v.pop().unwrap();`.
fn main() {
    let mut v: Vec<i32> = vec![1];
    v.pop();
    print!("{}\n", v.len());
}
