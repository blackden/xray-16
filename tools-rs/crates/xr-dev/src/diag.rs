//! Extract real compiler / linker / CMake diagnostics from build output.
//!
//! Only lines that name a severity with a location (`file:line[:col]: error:`),
//! a tool-level error (`ld.lld: error:`), a linker failure, or a `CMake Error` /
//! `CMake Warning` header are kept. Notes, progress lines and tool warnings
//! without a location are noise. Duplicates (same header seen from several
//! translation units) are counted once.

use std::collections::HashSet;
use std::fmt;

use serde::Serialize;

/// Hard cap on diagnostics returned to the caller.
pub const MAX_DIAGNOSTICS: usize = 25;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Hash, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum Severity {
    Error,
    Warning,
}

#[derive(Debug, Clone, PartialEq, Eq, Hash, Serialize)]
pub struct Diagnostic {
    pub severity: Severity,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub file: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub line: Option<u32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub column: Option<u32>,
    pub message: String,
}

impl fmt::Display for Diagnostic {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        let sev = match self.severity {
            Severity::Error => "error",
            Severity::Warning => "warning",
        };
        let msg = &self.message;
        match (&self.file, self.line, self.column) {
            (Some(file), Some(l), Some(c)) => write!(f, "{file}:{l}:{c}: {sev}: {msg}"),
            (Some(file), Some(l), None) => write!(f, "{file}:{l}: {sev}: {msg}"),
            (Some(file), None, _) => write!(f, "{file}: {sev}: {msg}"),
            (None, ..) => write!(f, "{sev}: {msg}"),
        }
    }
}

#[derive(Debug, Default, Clone, PartialEq, Serialize)]
pub struct DiagSummary {
    /// Unique errors found in the whole output (not capped).
    pub error_count: usize,
    /// Unique warnings found in the whole output (not capped).
    pub warning_count: usize,
    /// True when more diagnostics matched than are listed.
    pub diagnostics_truncated: bool,
    /// Errors first, then warnings (unless `errors_only`); at most [`MAX_DIAGNOSTICS`].
    pub diagnostics: Vec<Diagnostic>,
}

impl DiagSummary {
    /// Make file paths under `root` repo-relative (Ninja passes absolute paths).
    pub fn relativize(&mut self, root: &std::path::Path) {
        for d in &mut self.diagnostics {
            if let Some(rel) = d
                .file
                .as_deref()
                .and_then(|f| std::path::Path::new(f).strip_prefix(root).ok())
            {
                d.file = Some(rel.to_string_lossy().into_owned());
            }
        }
    }
}

/// Parse full build output into a bounded diagnostic summary.
pub fn extract(text: &str, errors_only: bool) -> DiagSummary {
    let lines: Vec<String> = text.lines().map(strip_ansi).collect();
    let mut seen = HashSet::new();
    let mut errors = Vec::new();
    let mut warnings = Vec::new();
    for (i, line) in lines.iter().enumerate() {
        let Some(mut d) = parse_line(line) else {
            continue;
        };
        if d.message.is_empty() {
            d.message = continuation(&lines[i + 1..]);
        }
        if !seen.insert(d.clone()) {
            continue;
        }
        match d.severity {
            Severity::Error => errors.push(d),
            Severity::Warning => warnings.push(d),
        }
    }
    let error_count = errors.len();
    let warning_count = warnings.len();
    let mut diagnostics: Vec<Diagnostic> = errors.into_iter().take(MAX_DIAGNOSTICS).collect();
    let considered = if errors_only {
        error_count
    } else {
        let room = MAX_DIAGNOSTICS - diagnostics.len();
        diagnostics.extend(warnings.into_iter().take(room));
        error_count + warning_count
    };
    DiagSummary {
        error_count,
        warning_count,
        diagnostics_truncated: considered > diagnostics.len(),
        diagnostics,
    }
}

/// CMake prints the message on the indented line(s) after the header.
fn continuation(rest: &[String]) -> String {
    rest.iter()
        .find(|l| !l.trim().is_empty())
        .filter(|l| l.starts_with(char::is_whitespace))
        .map(|l| l.trim().to_string())
        .unwrap_or_default()
}

const MARKERS: [(&str, Severity); 3] = [
    (": fatal error: ", Severity::Error),
    (": error: ", Severity::Error),
    (": warning: ", Severity::Warning),
];

fn parse_line(line: &str) -> Option<Diagnostic> {
    let t = line.trim_end();
    if let Some(rest) = t.strip_prefix("CMake Error") {
        return Some(parse_cmake(Severity::Error, rest));
    }
    if let Some(rest) = t
        .strip_prefix("CMake Warning")
        .or_else(|| t.strip_prefix("CMake Deprecation Warning"))
    {
        return Some(parse_cmake(Severity::Warning, rest));
    }

    let hit = MARKERS
        .iter()
        .filter_map(|(m, s)| t.find(m).map(|p| (p, *m, *s)))
        .min_by_key(|(p, ..)| *p);
    if let Some((pos, marker, severity)) = hit {
        let prefix = t[..pos].trim_start();
        let message = t[pos + marker.len()..].trim().to_string();
        if let Some((file, line, column)) = split_location(prefix) {
            return Some(Diagnostic {
                severity,
                file: Some(file),
                line: Some(line),
                column,
                message,
            });
        }
        // Tool-level error such as `ld.lld: error:` or `ninja: error:`.
        // Location-less warnings (`clang: warning: argument unused`) are noise.
        let is_tool = !prefix.is_empty() && !prefix.contains(char::is_whitespace);
        return (severity == Severity::Error && is_tool).then(|| error_line(t));
    }

    let linker_failure = t.starts_with("error: ")
        || t.contains("undefined reference to")
        || t.starts_with("Undefined symbols for architecture")
        || (t.starts_with("ld: ") && !t.starts_with("ld: warning"));
    linker_failure.then(|| error_line(t))
}

fn error_line(t: &str) -> Diagnostic {
    Diagnostic {
        severity: Severity::Error,
        file: None,
        line: None,
        column: None,
        message: t.trim().to_string(),
    }
}

/// `rest` follows `CMake Error` / `CMake Warning`, e.g. ` at a/CMakeLists.txt:12 (message):`,
/// ` (dev) at x.cmake:3 (find_package):`, ` in src/CMakeLists.txt:`, `: text`.
fn parse_cmake(severity: Severity, rest: &str) -> Diagnostic {
    let mut d = Diagnostic {
        severity,
        file: None,
        line: None,
        column: None,
        message: String::new(),
    };
    let rest = rest.trim();
    if let Some(msg) = rest.strip_prefix(':') {
        d.message = msg.trim().to_string();
        return d;
    }
    let location = rest
        .find(" at ")
        .map(|p| &rest[p + 4..])
        .or_else(|| rest.strip_prefix("at "))
        .or_else(|| rest.strip_prefix("in "));
    if let Some(loc) = location {
        let loc = loc.split(" (").next().unwrap_or(loc).trim_end_matches(':');
        match split_location(loc) {
            Some((file, line, _)) => {
                d.file = Some(file);
                d.line = Some(line);
            }
            None => d.file = Some(loc.to_string()),
        }
    }
    d
}

/// `path:line:col` or `path:line` (path may itself contain ':').
fn split_location(prefix: &str) -> Option<(String, u32, Option<u32>)> {
    let mut parts = prefix.rsplitn(3, ':');
    let last = parts.next()?;
    let mid = parts.next();
    let head = parts.next();
    if let (Ok(col), Some(Ok(line)), Some(file)) = (
        last.parse::<u32>(),
        mid.map(str::parse::<u32>),
        head.filter(|f| !f.is_empty()),
    ) {
        return Some((file.to_string(), line, Some(col)));
    }
    let (file, line) = prefix.rsplit_once(':')?;
    let line = line.parse().ok()?;
    (!file.is_empty()).then(|| (file.to_string(), line, None))
}

/// Drop ANSI CSI sequences (`ESC [ ... final`), which forced-color compilers emit.
pub fn strip_ansi(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    let mut chars = s.chars().peekable();
    while let Some(c) = chars.next() {
        if c != '\x1b' {
            out.push(c);
            continue;
        }
        if chars.peek() == Some(&'[') {
            chars.next();
            for n in chars.by_ref() {
                if ('@'..='~').contains(&n) {
                    break;
                }
            }
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    const NINJA_LOG: &str = "\
[1/120] Building CXX object src/xrCore/CMakeFiles/xrCore.dir/xrCore.cpp.o
FAILED: src/xrCore/CMakeFiles/xrCore.dir/FS.cpp.o
/usr/bin/clang++ -DDEBUG -Werror=return-type -c src/xrCore/FS.cpp
In file included from src/xrCore/FS.cpp:3:
src/xrCore/FS.h:10:5: error: unknown type name 'foo'
    foo bar;
    ^
src/xrCore/FS.h:10:5: note: something
src/xrCore/FS.cpp:42:17: warning: unused variable 'x' [-Wunused-variable]
src/xrCore/FS.cpp:50:1: fatal error: 'missing.h' file not found
clang++: warning: argument unused during compilation: '-pthread'
-- Looking for error: in output (configure noise)
ld.lld: error: undefined symbol: xr_main
/usr/bin/ld: x.o: in function `f': x.cpp:(.text+0x1): undefined reference to `g'
ninja: build stopped: subcommand failed.
";

    #[test]
    fn parses_compiler_and_linker_lines() {
        let s = extract(NINJA_LOG, false);
        assert_eq!(s.error_count, 4);
        assert_eq!(s.warning_count, 1);
        assert!(!s.diagnostics_truncated);
        let first = &s.diagnostics[0];
        assert_eq!(first.file.as_deref(), Some("src/xrCore/FS.h"));
        assert_eq!((first.line, first.column), (Some(10), Some(5)));
        assert_eq!(first.message, "unknown type name 'foo'");
        assert_eq!(s.diagnostics[1].message, "'missing.h' file not found");
        assert_eq!(
            s.diagnostics[2].message,
            "ld.lld: error: undefined symbol: xr_main"
        );
        assert!(
            s.diagnostics[3]
                .message
                .contains("undefined reference to `g'")
        );
        // warnings come after errors
        assert_eq!(s.diagnostics[4].severity, Severity::Warning);
        assert_eq!(s.diagnostics.len(), 5);
    }

    #[test]
    fn errors_only_drops_warnings() {
        let s = extract(NINJA_LOG, true);
        assert_eq!(s.diagnostics.len(), 4);
        assert!(s.diagnostics.iter().all(|d| d.severity == Severity::Error));
        assert_eq!(s.warning_count, 1, "counts still report warnings");
        assert!(!s.diagnostics_truncated);
    }

    #[test]
    fn caps_at_25_and_dedups() {
        let mut log = String::new();
        for i in 0..40 {
            log += &format!("src/a.cpp:{i}:1: error: boom {i}\n");
            log += &format!("src/a.cpp:{i}:1: error: boom {i}\n"); // same header from another TU
            log += &format!("src/w.cpp:{i}:1: warning: meh\n");
        }
        let s = extract(&log, false);
        assert_eq!(s.error_count, 40);
        assert_eq!(s.warning_count, 40);
        assert_eq!(s.diagnostics.len(), MAX_DIAGNOSTICS);
        assert!(s.diagnostics.iter().all(|d| d.severity == Severity::Error));
        assert!(s.diagnostics_truncated);

        let few = "a.cpp:1:1: error: e\nb.cpp:2:2: warning: w\n";
        let s = extract(few, true);
        assert!(
            !s.diagnostics_truncated,
            "dropped warnings are not truncation"
        );
    }

    #[test]
    fn cmake_errors_take_message_from_next_line() {
        let log = "\
-- The C compiler identification is Clang 19.1.7
CMake Error at CMakeLists.txt:42 (message):
  XRAY_CXX_LIB must be libstdc++


CMake Warning (dev) at cmake/utils.cmake:7 (find_package):
  Policy CMP0167 is not set
CMake Error: The source directory \"/nope\" does not exist.
CMake Error in src/xrCore/CMakeLists.txt:
  Target \"xrCore\" links to missing target.
-- Configuring incomplete, errors occurred!
";
        let s = extract(log, false);
        assert_eq!(s.error_count, 3);
        assert_eq!(s.warning_count, 1);
        let d = &s.diagnostics[0];
        assert_eq!(d.file.as_deref(), Some("CMakeLists.txt"));
        assert_eq!(d.line, Some(42));
        assert_eq!(d.message, "XRAY_CXX_LIB must be libstdc++");
        assert_eq!(
            s.diagnostics[1].message,
            "The source directory \"/nope\" does not exist."
        );
        assert_eq!(
            s.diagnostics[2].file.as_deref(),
            Some("src/xrCore/CMakeLists.txt")
        );
        assert_eq!(
            s.diagnostics[2].message,
            "Target \"xrCore\" links to missing target."
        );
        let w = &s.diagnostics[3];
        assert_eq!(w.file.as_deref(), Some("cmake/utils.cmake"));
        assert_eq!(w.line, Some(7));
        assert_eq!(w.message, "Policy CMP0167 is not set");
    }

    #[test]
    fn macos_linker_and_ansi() {
        let log = "\x1b[1m\x1b[31msrc/a.mm:3:4: error: \x1b[0mbad\n\
                   Undefined symbols for architecture arm64:\n\
                   ld: symbol(s) not found for architecture arm64\n\
                   ld: warning: ignoring duplicate libraries\n";
        let s = extract(log, true);
        assert_eq!(s.error_count, 3);
        assert_eq!(s.diagnostics[0].file.as_deref(), Some("src/a.mm"));
        assert_eq!(s.diagnostics[0].message, "bad");
    }

    #[test]
    fn location_split() {
        assert_eq!(
            split_location("C:/x/a.cpp:1:2"),
            Some(("C:/x/a.cpp".into(), 1, Some(2)))
        );
        assert_eq!(split_location("a.cpp:7"), Some(("a.cpp".into(), 7, None)));
        assert_eq!(split_location("ld.lld"), None);
        assert_eq!(split_location(":3"), None);
    }

    #[test]
    fn relativize_strips_repo_root_only() {
        let mut s = extract(
            "/r/xray/src/a.cpp:1:2: error: e\n/usr/include/x.h:3:4: error: f\n",
            false,
        );
        s.relativize(std::path::Path::new("/r/xray"));
        assert_eq!(s.diagnostics[0].file.as_deref(), Some("src/a.cpp"));
        assert_eq!(s.diagnostics[1].file.as_deref(), Some("/usr/include/x.h"));
    }

    #[test]
    fn display_round_trip() {
        let s = extract("src/a.cpp:1:2: error: bad thing\n", false);
        assert_eq!(
            s.diagnostics[0].to_string(),
            "src/a.cpp:1:2: error: bad thing"
        );
    }
}
