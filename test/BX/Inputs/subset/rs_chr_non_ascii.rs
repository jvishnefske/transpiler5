// trap: Rust -> C++ -- printing a byte above 0x7F as a character: the Rust helper panics, C++ writes the byte.
fn main() {
    let c: i32 = 200;
    print!("{}\n", bx::chr(c));
}

mod bx {
    pub fn chr(x: i32) -> char {
        let b: u8 = x as u8;
        assert!(b < 128, "bx::chr: printf %c of a non-ASCII byte is outside the subset");
        b as char
    }
}
