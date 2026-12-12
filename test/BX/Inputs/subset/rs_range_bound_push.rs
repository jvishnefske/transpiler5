// trap: Rust -> C++ -- a `for i in 0..v.len()` whose body grows v: Rust evaluates the bound once, C++ every iteration.
fn main() {
    let mut v: Vec<i32> = vec![1, 2, 3];
    for i in 0usize..v.len() {
        if i == 0usize {
            v.push(9);
        }
    }
    print!("{}\n", v.len());
}
