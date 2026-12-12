// trap: Rust -> C++ -- struct literal fields that both print.
fn say(a: i32) -> i32 {
    print!("say{} ", a);
    return a;
}

#[derive(Clone)]
struct P {
    pub x: i32,
    pub y: i32,
}

fn main() {
    let p: P = P { x: say(1), y: say(2) };
    print!("{}\n", p.x + p.y);
}
