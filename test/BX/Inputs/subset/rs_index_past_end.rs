// trap: Rust -> C++ -- v[3] on three elements panics; the C++ image is undefined.
fn at(v: &Vec<i32>, i: usize) -> i32 {
    return v[i];
}

fn main() {
    let v: Vec<i32> = vec![1, 2, 3];
    print!("{}\n", at(&v, 3usize));
}
