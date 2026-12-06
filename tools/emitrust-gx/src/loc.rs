//! Source locations and diagnostics (FR-265).
//!
//! `Loc` compares EQUAL to every other `Loc` and hashes to a constant. That is
//! deliberate and load-bearing: the bijection laws are stated as structural
//! equality over Kernel terms, so every node carries its location inline and
//! `#[derive(PartialEq)]` on the node types must not see it. This is the Rust
//! analogue of emitrust-bx's `field(compare=False)`, done once per TYPE instead
//! of once per field.
//!
//! `Loc.addr` is the INSTRUCTION address from Ghidra's `gx-lines` map, so a
//! diagnostic reads `out/401136_main.c:12:9 (0x401140): error: unsupported: ...`
//! and an analyst can jump straight to the listing. That is why we do not
//! synthesise `#line` directives: the decompile on disk IS the source of truth,
//! and rewriting it would shift every column.

#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash, Default)]
pub struct FileId(pub u32);

#[derive(Clone, Copy, Debug, Default)]
pub struct Loc {
    /// Consumed by FR-267, once a Unit spans more than one decompiled file.
    #[allow(dead_code)]
    pub file: FileId,
    pub line: u32,
    pub col: u32,
    pub addr: Option<u64>,
}

impl PartialEq for Loc {
    fn eq(&self, _: &Loc) -> bool {
        true
    }
}
impl Eq for Loc {}
impl std::hash::Hash for Loc {
    fn hash<H: std::hash::Hasher>(&self, _: &mut H) {}
}

/// A surface-spelling hint carried on Rust-side nodes. Never compared, for the
/// same reason as `Loc`.
#[derive(Clone, Debug, Default)]
#[allow(dead_code)] // constructed by rs_parse in FR-267; its compare-blindness is pinned below
pub struct Hint(pub String);

impl PartialEq for Hint {
    fn eq(&self, _: &Hint) -> bool {
        true
    }
}
impl Eq for Hint {}

/// One located refusal. `msg` always begins `unsupported: ` -- the wording is
/// part of the ranking instrument (see scripts/gx-census.py), so it is built
/// from a fixed vocabulary rather than ad-hoc prose.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Diag {
    pub loc: Loc,
    pub msg: String,
}

impl Diag {
    pub fn unsupported(loc: Loc, what: &str) -> Self {
        Diag { loc, msg: format!("unsupported: {what}") }
    }
}

/// Renders diagnostics the way `emitrust-cc` does -- `file:line:col: severity:
/// message` -- with Ghidra's instruction address appended when we have one.
/// Diagnostics are emitted SORTED BY LOCATION and ALL of them, never just the
/// first: a program's distance from the subset must be a count, not a first
/// failure (FR-254's seam).
pub fn render(path: &str, diags: &mut Vec<Diag>) -> String {
    diags.sort_by_key(|d| (d.loc.line, d.loc.col));
    let mut out = String::new();
    for d in diags.iter() {
        match d.loc.addr {
            Some(a) => out.push_str(&format!(
                "{}:{}:{} (0x{:x}): error: {}\n",
                path, d.loc.line, d.loc.col, a, d.msg
            )),
            None => out.push_str(&format!(
                "{}:{}:{}: error: {}\n",
                path, d.loc.line, d.loc.col, d.msg
            )),
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Law-1 prerequisite: two terms that differ ONLY in location must be
    /// equal, or round-trip equality would be testing the printer's line
    /// bookkeeping instead of the term.
    #[test]
    fn loc_is_invisible_to_equality() {
        let a = Loc { file: FileId(0), line: 1, col: 1, addr: None };
        let b = Loc { file: FileId(9), line: 77, col: 4, addr: Some(0x401140) };
        assert_eq!(a, b);
        assert_eq!(Hint("x".into()), Hint("totally different".into()));
    }

    #[test]
    fn diags_render_sorted_and_all() {
        let mut d = vec![
            Diag::unsupported(Loc { file: FileId(0), line: 9, col: 1, addr: None }, "second"),
            Diag::unsupported(
                Loc { file: FileId(0), line: 2, col: 3, addr: Some(0x401140) },
                "first",
            ),
        ];
        let s = render("t.c", &mut d);
        let lines: Vec<&str> = s.lines().collect();
        assert_eq!(lines.len(), 2, "every diagnostic must be reported, not just the first");
        assert_eq!(lines[0], "t.c:2:3 (0x401140): error: unsupported: first");
        assert_eq!(lines[1], "t.c:9:1: error: unsupported: second");
    }
}
