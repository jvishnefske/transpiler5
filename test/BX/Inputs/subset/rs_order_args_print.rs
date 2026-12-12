// trap: Rust -> C++ -- two arguments that both print.
fn say(a: i32) -> i32 {
    print!("say{} ", a);
    return a;
}

fn pair(a: i32, b: i32) -> i32 {
    return a * 10 + b;
}

fn main() {
    print!("{}\n", pair(say(1), say(2)));
}
