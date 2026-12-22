// bx-rust-census fixture: Rust INSIDE the emitrust-bx fragment. The census
// must report this file as accepted by rs_parse and find none of the
// refusal-table constructs in it.
fn twice(a: i32) -> i32 {
    return a * 2;
}

fn main() {
    let v: Vec<i32> = vec![1, 2, 3];
    let mut s: i32 = 0;
    for x in v.iter() {
        s += twice(*x);
    }
    print!("{}\n", s);
}
