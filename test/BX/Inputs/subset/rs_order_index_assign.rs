// trap: Rust -> C++ -- `v[n] = grow(&mut v)`.
fn grow(v: &mut Vec<i32>) -> i32 {
    v.push(7);
    return 5;
}

fn main() {
    let mut v: Vec<i32> = vec![1];
    let n: usize = v.len();
    v[n] = grow(&mut v);
    print!("{}\n", v[1usize]);
}
