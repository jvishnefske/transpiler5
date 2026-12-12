// trap: Rust -> C++ -- indexing a slice past its end panics; the C++ pointer has no bound.
fn at(p: &[i32], i: usize) -> i32 {
    return p[i];
}

fn main() {
    let v: Vec<i32> = vec![1, 2, 3];
    print!("{}\n", at(&v[1usize..], 2usize));
}
