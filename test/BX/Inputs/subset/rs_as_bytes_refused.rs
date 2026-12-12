// trap: Rust -> C++ -- `s.as_bytes()[i]` panics at i == len() where C++ reads '\0': refused, the subset spells `bx::byte_at`.
fn main() {
    let s: String = String::from("ab");
    let c: i8 = s.as_bytes()[0usize] as i8;
    print!("{}\n", c as i32);
}
