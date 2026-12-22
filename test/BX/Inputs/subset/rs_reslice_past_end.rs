// trap: Rust -> C++ -- re-slicing past the end panics; C++ forms a pointer past the allocation.
fn main() {
    let v: Vec<i32> = vec![1, 2, 3];
    let p: &[i32] = &v[4usize..];
    print!("{}\n", v.len());
}
