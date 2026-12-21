//! Deterministic source scanning shared by `check` and `graph`: a small C/C++
//! lexer that blanks comments (and optionally string/char literals), an
//! `#include` extractor, and a whole-identifier token counter.
//!
//! Rules (unit-tested below):
//! - `//` and `/* */` comments never count; line comments honour `\` line
//!   continuation. Newlines are preserved so line numbers stay exact.
//! - With `blank_strings`, the contents of `"…"`, `'…'` and `R"d(…)d"` literals
//!   are blanked too. A `'` right after an identifier/digit character is a
//!   digit separator (`1'000`), not a char literal. Unterminated literals end at
//!   the end of the line.
//! - `#include` lines inside `#if 0` still count (no preprocessor evaluation).
//! - A token matches only as a whole identifier (`[A-Za-z0-9_]` boundaries), so
//!   `Device` does not match `IRenderDevice` or `m_Device`.

use std::fs;
use std::path::Path;

/// Extensions treated as C/C++ (and Objective-C++) sources.
pub const CPP_EXTS: [&str; 12] = [
    "c", "cc", "cpp", "cxx", "h", "hh", "hpp", "hxx", "inl", "ipp", "m", "mm",
];
/// Extensions the `.clang-format` check looks at.
pub const FORMAT_EXTS: [&str; 7] = ["c", "cc", "cpp", "cxx", "h", "hpp", "inl"];

pub fn has_ext(path: &str, exts: &[&str]) -> bool {
    path.rsplit_once('.')
        .is_some_and(|(stem, ext)| !stem.is_empty() && !ext.contains('/') && exts.contains(&ext))
}

fn is_ident(b: u8) -> bool {
    b.is_ascii_alphanumeric() || b == b'_'
}

#[derive(Clone, Copy, PartialEq)]
enum State {
    Code,
    LineComment,
    BlockComment,
    Literal(u8),
    Raw,
}

/// Replace comments (and, with `blank_strings`, literal contents) by spaces.
///
/// Works on bytes: every delimiter is ASCII and UTF-8 continuation bytes are
/// never ASCII, so a multi-byte character is either copied or blanked whole
/// and the output stays valid UTF-8 with the same length as the input.
pub fn strip_cpp(src: &str, blank_strings: bool) -> String {
    let b = src.as_bytes();
    let mut out: Vec<u8> = Vec::with_capacity(b.len());
    let mut state = State::Code;
    let mut raw_end: Vec<u8> = Vec::new(); // `)delim"` closing a raw string
    let blank = |c: u8| if c == b'\n' { b'\n' } else { b' ' };
    let lit = |c: u8| if blank_strings { blank(c) } else { c };
    let mut i = 0;
    while i < b.len() {
        let c = b[i];
        let next = b.get(i + 1).copied();
        match state {
            State::Code => match (c, next) {
                (b'/', Some(b'/')) | (b'/', Some(b'*')) => {
                    state = if next == Some(b'/') {
                        State::LineComment
                    } else {
                        State::BlockComment
                    };
                    out.extend_from_slice(b"  ");
                    i += 2;
                    continue;
                }
                (b'"', _) => {
                    let prev = i.checked_sub(1).map(|j| b[j]);
                    let before = i.checked_sub(2).map(|j| b[j]);
                    let raw_prefix = prev == Some(b'R')
                        && before.is_none_or(|p| !is_ident(p) || b"uUL8".contains(&p));
                    if raw_prefix
                        && let Some(open) = b[i + 1..].iter().take(17).position(|&ch| ch == b'(')
                    {
                        raw_end = [b")", &b[i + 1..i + 1 + open], b"\""].concat();
                        state = State::Raw;
                        out.push(b'"');
                        out.extend(b[i + 1..=i + 1 + open].iter().map(|&ch| lit(ch)));
                        i += open + 2;
                        continue;
                    }
                    state = State::Literal(b'"');
                    out.push(c);
                }
                (b'\'', _) => {
                    if !i.checked_sub(1).is_some_and(|j| is_ident(b[j])) {
                        state = State::Literal(b'\'');
                    }
                    out.push(c);
                }
                _ => out.push(c),
            },
            State::LineComment => {
                if c == b'\\' && next == Some(b'\n') {
                    out.extend_from_slice(b" \n");
                    i += 2;
                    continue;
                }
                if c == b'\n' {
                    state = State::Code;
                }
                out.push(blank(c));
            }
            State::BlockComment => {
                if c == b'*' && next == Some(b'/') {
                    state = State::Code;
                    out.extend_from_slice(b"  ");
                    i += 2;
                    continue;
                }
                out.push(blank(c));
            }
            State::Literal(q) => {
                if c == b'\\' && next.is_some_and(|n| n != b'\n') {
                    out.push(lit(c));
                    i += 1;
                    out.push(lit(b[i]));
                } else if c == q || c == b'\n' {
                    state = State::Code;
                    out.push(c);
                } else {
                    out.push(lit(c));
                }
            }
            State::Raw => {
                if b[i..].starts_with(&raw_end) {
                    let n = raw_end.len();
                    out.extend(
                        raw_end
                            .iter()
                            .map(|&ch| if ch == b'"' { ch } else { lit(ch) }),
                    );
                    state = State::Code;
                    i += n;
                    continue;
                }
                out.push(lit(c));
            }
        }
        i += 1;
    }
    String::from_utf8(out).unwrap_or_else(|e| String::from_utf8_lossy(e.as_bytes()).into_owned())
}

/// One `#include` directive.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Include {
    /// 1-based line number.
    pub line: usize,
    /// Text between the quotes / angle brackets.
    pub path: String,
    /// `"…"` (true) or `<…>` (false).
    pub quoted: bool,
}

/// `#include` directives from comment-stripped text (see [`strip_cpp`]).
pub fn includes(stripped: &str) -> Vec<Include> {
    let mut out = Vec::new();
    for (n, line) in stripped.lines().enumerate() {
        let Some(rest) = line.trim_start().strip_prefix('#') else {
            continue;
        };
        let Some(rest) = rest.trim_start().strip_prefix("include") else {
            continue;
        };
        let rest = rest.trim_start();
        let (close, quoted) = match rest.chars().next() {
            Some('"') => ('"', true),
            Some('<') => ('>', false),
            _ => continue,
        };
        if let Some(end) = rest[1..].find(close) {
            let path = rest[1..1 + end].trim();
            if !path.is_empty() {
                out.push(Include {
                    line: n + 1,
                    path: path.to_string(),
                    quoted,
                });
            }
        }
    }
    out
}

/// Whole-identifier occurrences of each of `names` in `text`.
pub fn count_tokens(text: &str, names: &[&str]) -> Vec<u64> {
    let mut counts = vec![0u64; names.len()];
    let bytes = text.as_bytes();
    let ident = |b: u8| b.is_ascii_alphanumeric() || b == b'_';
    let mut i = 0;
    while i < bytes.len() {
        if ident(bytes[i]) {
            let start = i;
            while i < bytes.len() && ident(bytes[i]) {
                i += 1;
            }
            if !bytes[start].is_ascii_digit() {
                let word = &text[start..i];
                if let Some(k) = names.iter().position(|n| *n == word) {
                    counts[k] += 1;
                }
            }
        } else {
            i += 1;
        }
    }
    counts
}

/// Remove CMake `#` line comments (outside quoted arguments) and `#[[ ]]`
/// bracket comments; newlines are kept.
pub fn strip_cmake(src: &str) -> String {
    let mut out = String::with_capacity(src.len());
    let mut chars = src.chars().peekable();
    let mut in_quote = false;
    while let Some(c) = chars.next() {
        if in_quote {
            out.push(c);
            if c == '\\' {
                if let Some(n) = chars.next() {
                    out.push(n);
                }
            } else if c == '"' {
                in_quote = false;
            }
            continue;
        }
        match c {
            '"' => {
                in_quote = true;
                out.push(c);
            }
            '#' => {
                let rest: String = chars.clone().take(2).collect();
                if rest == "[[" {
                    // Bracket comment `#[[ … ]]` (the `=` variants are not used here).
                    let mut prev = ' ';
                    for n in chars.by_ref() {
                        if n == '\n' {
                            out.push('\n');
                        }
                        if prev == ']' && n == ']' {
                            break;
                        }
                        prev = n;
                    }
                } else {
                    for n in chars.by_ref() {
                        if n == '\n' {
                            out.push('\n');
                            break;
                        }
                    }
                }
            }
            _ => out.push(c),
        }
    }
    out
}

/// Read a source file lossily (sources may be CP1251; tokens are ASCII).
pub fn read_lossy(path: &Path) -> String {
    fs::read(path)
        .map(|b| String::from_utf8_lossy(&b).into_owned())
        .unwrap_or_default()
}

/// All regular files below `root/rel_dir`, as sorted repo-relative `/` paths.
/// Hidden entries (`.git`, `.xr-dev-logs`, …) and symlinks are skipped.
pub fn walk(root: &Path, rel_dir: &str) -> Vec<String> {
    let mut out = Vec::new();
    let mut stack = vec![rel_dir.trim_end_matches('/').to_string()];
    while let Some(dir) = stack.pop() {
        let Ok(entries) = fs::read_dir(root.join(&dir)) else {
            continue;
        };
        for e in entries.flatten() {
            let name = e.file_name().to_string_lossy().into_owned();
            if name.starts_with('.') {
                continue;
            }
            let rel = if dir.is_empty() {
                name
            } else {
                format!("{dir}/{name}")
            };
            match e.file_type() {
                Ok(t) if t.is_dir() => stack.push(rel),
                Ok(t) if t.is_file() => out.push(rel),
                _ => {}
            }
        }
    }
    out.sort();
    out
}

/// Lexically normalize a `/` path (`a/./b/../c` → `a/c`); `None` if it climbs
/// above the start.
pub fn normalize(path: &str) -> Option<String> {
    let mut parts: Vec<&str> = Vec::new();
    for p in path.split('/') {
        match p {
            "" | "." => {}
            ".." => {
                parts.pop()?;
            }
            _ => parts.push(p),
        }
    }
    Some(parts.join("/"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn comments_are_blanked_and_lines_kept() {
        let src = "a // GEnv\nb /* Device\n Engine */ c\n// x \\\n Console\nd";
        let s = strip_cpp(src, false);
        assert_eq!(s.lines().count(), src.lines().count());
        assert_eq!(
            count_tokens(&s, &["GEnv", "Device", "Engine", "Console"]),
            [0, 0, 0, 0]
        );
        assert!(s.contains('a') && s.contains('b') && s.contains('c') && s.contains('d'));
    }

    #[test]
    fn strings_are_blanked_only_when_asked() {
        let src = r#"x = "GEnv \" Device"; y = 'D'; z = 1'000; GEnv.x;"#;
        let kept = strip_cpp(src, false);
        assert_eq!(kept, src);
        let blanked = strip_cpp(src, true);
        assert_eq!(count_tokens(&blanked, &["GEnv", "Device"]), [1, 0]);
        assert_eq!(blanked.len(), src.len());
        // Unterminated literal stops at the end of the line.
        let s = strip_cpp("#error don't\nGEnv\n", true);
        assert_eq!(count_tokens(&s, &["GEnv"]), [1]);
    }

    #[test]
    fn multibyte_text_survives() {
        let src = "// Привет GEnv\nauto s = \"Ж Device\"; Engine; // ё\n";
        let kept = strip_cpp(src, false);
        assert!(kept.contains("\"Ж Device\""));
        let s = strip_cpp(src, true);
        assert_eq!(s.len(), src.len());
        assert_eq!(count_tokens(&s, &["GEnv", "Device", "Engine"]), [0, 0, 1]);
    }

    #[test]
    fn raw_strings() {
        let src = "a = R\"x(GEnv \")\" Device)x\"; Engine;";
        let s = strip_cpp(src, true);
        assert_eq!(count_tokens(&s, &["GEnv", "Device", "Engine"]), [0, 0, 1]);
        assert_eq!(strip_cpp(src, false), src);
        // An identifier ending in R is not a raw-string prefix.
        let s = strip_cpp("FOOR\"GEnv\"; Device", true);
        assert_eq!(count_tokens(&s, &["GEnv", "Device"]), [0, 1]);
    }

    #[test]
    fn include_extraction() {
        let src = "#include \"xrEngine/Environment.h\"\n  #  include <xrCore/xrCore.h>\n\
                   // #include \"commented.h\"\n/* #include \"block.h\" */\n#include MACRO\n\
                   #include_next <x.h>\n#include \"a.h\" // trailing\n";
        let inc = includes(&strip_cpp(src, false));
        assert_eq!(
            inc,
            vec![
                Include {
                    line: 1,
                    path: "xrEngine/Environment.h".into(),
                    quoted: true
                },
                Include {
                    line: 2,
                    path: "xrCore/xrCore.h".into(),
                    quoted: false
                },
                Include {
                    line: 7,
                    path: "a.h".into(),
                    quoted: true
                },
            ]
        );
    }

    #[test]
    fn whole_identifier_tokens() {
        let names = ["Device", "Engine", "g_pGameLevel"];
        let text = "Device.x; IRenderDevice d; m_Device; Engine::x; EngineAPI; \
                    g_pGameLevel->x; 1Device; Device_";
        assert_eq!(count_tokens(text, &names), [1, 1, 1]);
    }

    #[test]
    fn cmake_comments() {
        let s = strip_cmake("a # USE_DX11\n\"x # kept\" #[[ XRCORE_API\n ]] b\n");
        assert_eq!(count_tokens(&s, &["USE_DX11", "XRCORE_API"]), [0, 0]);
        assert!(s.contains("\"x # kept\""));
        assert!(s.contains(" b"));
        assert_eq!(s.lines().count(), 3);
    }

    #[test]
    fn paths() {
        assert_eq!(
            normalize("src/xrSound/../xrEngine/./a.h").unwrap(),
            "src/xrEngine/a.h"
        );
        assert_eq!(normalize("src/../../x"), None);
        assert!(has_ext("src/a/b.cpp", &CPP_EXTS));
        assert!(has_ext("x.inl", &FORMAT_EXTS));
        assert!(!has_ext("CMakeLists.txt", &CPP_EXTS));
        assert!(!has_ext(".h", &CPP_EXTS));
        assert!(!has_ext("a.mm", &FORMAT_EXTS));
    }
}
