// trap: Rust -> C++ -- a vector of usize::MAX elements: Rust panics (capacity overflow), C++ throws length_error.
fn main() {
    let n: i32 = -1;
    let v: Vec<i32> = vec![0; n as usize];
    print!("{}\n", v.len());
}
