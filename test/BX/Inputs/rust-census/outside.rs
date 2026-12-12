// bx-rust-census fixture: Rust OUTSIDE the emitrust-bx fragment. It uses
// an enum, a match, a loop, Option and an untyped let, and it mentions
// `trait` and `unsafe` only inside this comment and a string literal, which
// the census must NOT count (comments and literals are stripped first).
enum Shape {
    Dot,
    Line(i32),
}

fn len(s: &Shape) -> Option<i32> {
    match s {
        Shape::Dot => None,
        Shape::Line(n) => Some(*n),
    }
}

fn main() {
    let mut n = 0;
    loop {
        n += 1;
        if n > 3 {
            break;
        }
    }
    let label = "unsafe trait {:?}";
    println!("{} {:?} {}", n, len(&Shape::Line(2)), label.len());
}
