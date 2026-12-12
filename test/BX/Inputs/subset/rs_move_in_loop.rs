// trap: Rust -> C++ -- a move inside a loop of a variable declared outside it.
fn eat(v: Vec<i32>) -> usize {
    return v.len();
}

fn main() {
    let mut v: Vec<i32> = vec![1];
    let mut n: usize = 0usize;
    for i in 0..2 {
        n = n.wrapping_add(eat(v));
    }
    print!("{}\n", n);
}
