// trap: Rust -> C++ -- two operands that both print.
fn say(a: i32) -> i32 {
    print!("say{} ", a);
    return a;
}

fn main() {
    let s: i32 = say(1) - say(2);
    print!("{}\n", s);
}
