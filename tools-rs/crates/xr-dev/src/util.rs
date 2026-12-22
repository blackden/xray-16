//! Small helpers: repo root lookup, UTC timestamps, POSIX shell quoting.

use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

use crate::presets::PRESETS_FILE;

/// Nearest ancestor (or `start` itself) that contains `CMakePresets.json`.
pub fn find_presets_root(start: &Path) -> Option<PathBuf> {
    start
        .ancestors()
        .find(|d| d.join(PRESETS_FILE).is_file())
        .map(Path::to_path_buf)
}

/// Repo root for logs and git queries: the presets root, else the nearest `.git`
/// (directory or worktree file), else `start`.
pub fn find_repo_root(start: &Path) -> PathBuf {
    find_presets_root(start)
        .or_else(|| {
            start
                .ancestors()
                .find(|d| d.join(".git").exists())
                .map(Path::to_path_buf)
        })
        .unwrap_or_else(|| start.to_path_buf())
}

/// `YYYYMMDDTHHMMSSZ` in UTC (no date crate needed).
pub fn utc_timestamp(t: SystemTime) -> String {
    let secs = t.duration_since(UNIX_EPOCH).map_or(0, |d| d.as_secs());
    let (days, rem) = (secs / 86_400, secs % 86_400);
    let (y, m, d) = civil_from_days(days as i64);
    format!(
        "{y:04}{m:02}{d:02}T{:02}{:02}{:02}Z",
        rem / 3600,
        rem % 3600 / 60,
        rem % 60
    )
}

/// Days since 1970-01-01 → (year, month, day). Howard Hinnant's algorithm.
fn civil_from_days(days: i64) -> (i64, u32, u32) {
    let z = days + 719_468;
    let era = z.div_euclid(146_097);
    let doe = z - era * 146_097;
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = (doy - (153 * mp + 2) / 5 + 1) as u32;
    let m = if mp < 10 { mp + 3 } else { mp - 9 } as u32;
    let y = yoe + era * 400 + i64::from(m <= 2);
    (y, m, d)
}

/// Quote one word for a POSIX shell.
pub fn sh_quote(s: &str) -> String {
    let safe = !s.is_empty()
        && s.chars()
            .all(|c| c.is_ascii_alphanumeric() || "_-./:=@%+,".contains(c));
    if safe {
        s.to_string()
    } else {
        format!("'{}'", s.replace('\'', r"'\''"))
    }
}

/// Join argv for display/logging as a copy-pasteable shell line.
pub fn sh_join<S: AsRef<str>>(argv: &[S]) -> String {
    argv.iter()
        .map(|a| sh_quote(a.as_ref()))
        .collect::<Vec<_>>()
        .join(" ")
}

/// Preset / target names: CMake identifiers only. Rejects anything a remote
/// shell could interpret even before quoting.
pub fn is_safe_name(s: &str) -> bool {
    !s.is_empty()
        && !s.starts_with('-')
        && s.chars()
            .all(|c| c.is_ascii_alphanumeric() || "_-.+".contains(c))
}

/// ssh host aliases for the Mac bridge (`air13`, `air15`, `mac-mini.lan`):
/// a [`is_safe_name`] that also cannot start with `.`. A leading `-` would
/// reach ssh as an option (`-oProxyCommand=…`), `/` or `..` as a path.
pub fn is_safe_host(s: &str) -> bool {
    is_safe_name(s) && !s.starts_with('.')
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::Duration;

    #[test]
    fn timestamps() {
        assert_eq!(utc_timestamp(UNIX_EPOCH), "19700101T000000Z");
        let t = UNIX_EPOCH + Duration::from_secs(1_700_000_000);
        assert_eq!(utc_timestamp(t), "20231114T221320Z");
        let leap = UNIX_EPOCH + Duration::from_secs(951_782_400); // 2000-02-29
        assert_eq!(utc_timestamp(leap), "20000229T000000Z");
    }

    #[test]
    fn quoting() {
        assert_eq!(sh_quote("linux-release"), "linux-release");
        assert_eq!(sh_quote(""), "''");
        assert_eq!(sh_quote("a b"), "'a b'");
        assert_eq!(sh_quote("it's"), r"'it'\''s'");
        assert_eq!(sh_quote("$HOME"), "'$HOME'");
        assert_eq!(
            sh_join(&["cmake", "--preset", "x y"]),
            "cmake --preset 'x y'"
        );
    }

    #[test]
    fn safe_names() {
        assert!(is_safe_name("macos-arm64-debug"));
        assert!(is_safe_name("xr_3da"));
        assert!(!is_safe_name("x;rm"));
        assert!(!is_safe_name("$(id)"));
        assert!(!is_safe_name("--fresh"));
        assert!(!is_safe_name(""));
    }

    #[test]
    fn safe_hosts() {
        for ok in ["air13", "air15", "mac-mini.lan", "m1_rig"] {
            assert!(is_safe_host(ok), "{ok}");
        }
        for bad in [
            "",
            "-oProxyCommand=x",
            "-p",
            "../bad",
            "..",
            ".hidden",
            "user@air13",
            "air13:22",
            "a b",
            "$(id)",
            "air13;id",
        ] {
            assert!(!is_safe_host(bad), "{bad}");
        }
    }

    #[test]
    fn repo_root_fallbacks() {
        let base = std::env::temp_dir().join(format!("xr-dev-util-root-{}", std::process::id()));
        let nested = base.join("a/b");
        std::fs::create_dir_all(&nested).unwrap();
        assert_eq!(find_presets_root(&nested), None);
        std::fs::write(base.join(PRESETS_FILE), "{}").unwrap();
        assert_eq!(find_presets_root(&nested), Some(base.clone()));
        assert_eq!(find_repo_root(&nested), base);
        std::fs::remove_dir_all(&base).unwrap();
    }
}
