// trap: Rust -> C++ -- a non-ASCII string literal.
fn main() {
    let s: String = String::from("é");
    print!("{}\n", s.len());
}
