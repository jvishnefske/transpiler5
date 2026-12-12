// trap: Rust -> C++ -- max of an empty vector panics on unwrap; the C++ image dereferences end().
fn top(v: &Vec<i32>) -> i32 {
    return *v.iter().max().unwrap();
}

fn main() {
    let v: Vec<i32> = Vec::new();
    print!("{}\n", top(&v));
}
