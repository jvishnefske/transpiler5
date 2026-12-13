// trap: Rust -> C++ -- the byte at index len() of a String is 0 on both sides: C++ `s[s.size()]` is a defined '\0'.
fn at(s: &String, i: usize) -> i32 {
    return bx::byte_at(s, i) as i32;
}

fn main() {
    let s: String = String::from("ab");
    print!("{}\n", at(&s, s.len()));
}

mod bx {
    pub fn byte_at(s: &str, i: usize) -> i8 {
        if i == s.len() {
            return 0;
        }
        s.as_bytes()[i] as i8
    }
}
