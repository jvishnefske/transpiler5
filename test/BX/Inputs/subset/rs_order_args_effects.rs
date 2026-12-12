// trap: Rust -> C++ -- two arguments that modify one variable: Rust fixes the order, C++ does not.
fn inc(x: &mut i32) -> i32 {
    *x += 1;
    return *x;
}

fn pair(a: i32, b: i32) -> i32 {
    return a * 10 + b;
}

fn main() {
    let mut x: i32 = 0;
    print!("{}\n", pair(inc(&mut x), inc(&mut x)));
}
