// trap: Rust -> C++ -- substr from a position past the end: Rust panics, C++ throws; both stop.
fn main() {
    let s: String = String::from("ab");
    let t: String = bx::substr(&s, 5usize, 1usize);
    print!("[{}]\n", t);
}

mod bx {
    pub fn substr(s: &str, pos: usize, n: usize) -> String {
        assert!(pos <= s.len(), "bx::substr: position past the end (std::out_of_range in C++)");
        let end: usize = pos + std::cmp::min(n, s.len() - pos);
        String::from(&s[pos..end])
    }
}
