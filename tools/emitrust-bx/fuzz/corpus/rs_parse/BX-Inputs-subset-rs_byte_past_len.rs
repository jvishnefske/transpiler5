// trap: Rust -> C++ -- the byte at index len() + 1: the helper panics, C++ reads past the terminator (undefined).
fn at(s: &String, i: usize) -> i32 {
    return bx::byte_at(s, i) as i32;
}

fn main() {
    let s: String = String::from("ab");
    print!("{}\n", at(&s, s.len().wrapping_add(1usize)));
}

mod bx {
    pub fn byte_at(s: &str, i: usize) -> i8 {
        if i == s.len() {
            return 0;
        }
        s.as_bytes()[i] as i8
    }
}
