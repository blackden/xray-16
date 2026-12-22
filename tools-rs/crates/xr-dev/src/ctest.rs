//! `xr-dev test`: run CTest from a preset's build directory.
//!
//! Exit: 0 all tests pass (or no tests registered yet); 1 test failure;
//! 2 preset not configured (`CMakeCache.txt` missing), bad preset, or `ctest`
//! missing.

use std::io;
use std::path::Path;

use crate::cli::TestArgs;
use crate::presets::{self, PRESETS_FILE};
use crate::report::{EXIT_FAILURE, EXIT_USAGE, Report};
use crate::runner::{LogSession, child_lines};
use crate::util::{find_presets_root, is_safe_name};

const MAX_FAILED_LISTED: usize = 25;
const FAILURE_TAIL: usize = 10;

/// Preset for the flags and host OS (`std::env::consts::OS`).
pub fn select_preset(args: &TestArgs, os: &str) -> &'static str {
    if args.asan {
        "linux-asan-ubsan"
    } else if args.headless || os != "macos" {
        "linux-headless-debug"
    } else {
        "macos-arm64-debug"
    }
}

pub fn ctest_argv(binary_dir: &Path, filter: Option<&str>) -> Vec<String> {
    let mut v: Vec<String> = vec![
        "ctest".into(),
        "--test-dir".into(),
        binary_dir.to_string_lossy().into_owned(),
        "--output-on-failure".into(),
        "--no-tests=ignore".into(),
    ];
    if let Some(f) = filter {
        v.extend(["-R".to_string(), f.to_string()]);
    }
    v
}

#[derive(Debug, Default, PartialEq)]
pub struct CtestSummary {
    pub total: u64,
    pub passed: u64,
    pub failed: u64,
    /// `Total Test time (real)` in ms.
    pub test_time_ms: Option<u64>,
    /// `2 - core_utf8 (Failed)` style lines from the failure list.
    pub failed_tests: Vec<String>,
}

/// Parse CTest's closing summary (`NN% tests passed, F tests failed out of T`).
pub fn parse_ctest(out: &str) -> CtestSummary {
    let mut s = CtestSummary::default();
    let mut in_failed = false;
    for line in out.lines() {
        let t = line.trim();
        if let Some((head, total)) = t.split_once(" tests failed out of ") {
            let failed = head.rsplit(' ').next().and_then(|n| n.parse().ok());
            if let (Some(f), Ok(n)) = (failed, total.trim().parse::<u64>()) {
                s.failed = f;
                s.total = n;
                s.passed = n.saturating_sub(f);
            }
        } else if let Some(rest) = t.strip_prefix("Total Test time (real) =") {
            let secs = rest.trim().trim_end_matches("sec").trim();
            s.test_time_ms = secs
                .parse::<f64>()
                .ok()
                .map(|x| (x * 1000.0).round() as u64);
        } else if t == "The following tests FAILED:" {
            in_failed = true;
            continue;
        }
        if in_failed {
            let is_item = t
                .split_once(" - ")
                .is_some_and(|(n, _)| n.parse::<u64>().is_ok());
            if is_item {
                if s.failed_tests.len() < MAX_FAILED_LISTED {
                    s.failed_tests.push(t.to_string());
                }
            } else {
                in_failed = false;
            }
        }
    }
    s
}

pub fn set_counts(r: &mut Report, s: &CtestSummary) {
    r.set("tests_total", s.total);
    r.set("passed", s.passed);
    r.set("failed", s.failed);
}

pub fn run(cwd: &Path, args: &TestArgs, env: &dyn Fn(&str) -> Option<String>) -> Report {
    let mut r = Report::new("test");
    let filter = if args.all {
        None
    } else {
        args.module.as_deref()
    };
    if let Some(m) = filter
        && !is_safe_name(m)
    {
        r.fail(EXIT_USAGE, format!("invalid module name '{m}'"));
        return r;
    }
    let preset_name = select_preset(args, std::env::consts::OS);
    r.set("preset", preset_name);
    let Some(root) = find_presets_root(cwd) else {
        r.fail(
            EXIT_USAGE,
            format!(
                "{PRESETS_FILE} not found in {} or any parent directory",
                cwd.display()
            ),
        );
        return r;
    };
    let preset = match presets::load(&root, preset_name, env) {
        Ok(p) => p,
        Err(e) => {
            r.fail(EXIT_USAGE, e.to_string());
            return r;
        }
    };
    let bin = preset.binary_dir;
    r.set("binary_dir", bin.to_string_lossy().as_ref());
    if let Some(m) = filter {
        r.set("module", m);
    }
    if !bin.join("CMakeCache.txt").is_file() {
        r.fail(
            EXIT_USAGE,
            format!("{preset_name} is not configured yet (run: xr-dev build {preset_name})"),
        );
        return r;
    }
    if !bin.join("CTestTestfile.cmake").is_file() {
        set_counts(&mut r, &CtestSummary::default());
        r.set("note", "no CTestTestfile.cmake: no tests registered yet");
        return r;
    }

    let log = match LogSession::create(&root, &format!("test-{preset_name}")) {
        Ok(l) => l,
        Err(e) => {
            r.fail(
                EXIT_USAGE,
                format!("cannot create log under {}: {e}", root.display()),
            );
            return r;
        }
    };
    r.log_path = Some(log.path.clone());
    let status = match log.run(&root, &ctest_argv(&bin, filter), &[]) {
        Ok(s) => s,
        Err(e) if e.kind() == io::ErrorKind::NotFound => {
            r.fail(EXIT_USAGE, "ctest not found in PATH (missing prerequisite)");
            return r;
        }
        Err(e) => {
            r.fail(EXIT_FAILURE, format!("failed to start ctest: {e}"));
            return r;
        }
    };
    let text = log.read();
    let summary = parse_ctest(&text);
    set_counts(&mut r, &summary);
    if let Some(ms) = summary.test_time_ms {
        r.set("test_time_ms", ms);
    }
    if !status.success() {
        let code = status.code().map_or("signal".into(), |c| c.to_string());
        if summary.failed > 0 {
            r.set("failed_tests", summary.failed_tests.clone());
            r.fail(
                EXIT_FAILURE,
                format!("{} of {} tests failed", summary.failed, summary.total),
            );
        } else {
            r.fail(EXIT_FAILURE, format!("ctest failed (exit {code})"));
            let lines: Vec<&str> = child_lines(&text).collect();
            r.output = lines[lines.len().saturating_sub(FAILURE_TAIL)..]
                .iter()
                .map(|s| s.to_string())
                .collect();
        }
    }
    r
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    fn targs() -> TestArgs {
        TestArgs::default()
    }

    #[test]
    fn preset_selection() {
        assert_eq!(select_preset(&targs(), "linux"), "linux-headless-debug");
        assert_eq!(select_preset(&targs(), "macos"), "macos-arm64-debug");
        let asan = TestArgs {
            asan: true,
            ..targs()
        };
        assert_eq!(select_preset(&asan, "macos"), "linux-asan-ubsan");
        let headless = TestArgs {
            headless: true,
            ..targs()
        };
        assert_eq!(select_preset(&headless, "macos"), "linux-headless-debug");
    }

    #[test]
    fn argv_shape() {
        let a = ctest_argv(Path::new("/b"), Some("core"));
        assert_eq!(
            a,
            [
                "ctest",
                "--test-dir",
                "/b",
                "--output-on-failure",
                "--no-tests=ignore",
                "-R",
                "core"
            ]
        );
        assert!(!ctest_argv(Path::new("/b"), None).contains(&"-R".to_string()));
    }

    #[test]
    fn parses_pass_fail_and_empty() {
        let pass = "Test project /b\n    Start 1: core_utf8\n1/1 Test #1: core_utf8 ....   Passed    0.01 sec\n\n\
                    100% tests passed, 0 tests failed out of 1\n\nTotal Test time (real) =   0.02 sec\n";
        let s = parse_ctest(pass);
        assert_eq!(
            (s.total, s.passed, s.failed, s.test_time_ms),
            (1, 1, 0, Some(20))
        );

        let fail = "67% tests passed, 1 tests failed out of 3\n\nTotal Test time (real) =   1.50 sec\n\n\
                    The following tests FAILED:\n\t  2 - vfs_db (Failed)\nErrors while running CTest\n";
        let s = parse_ctest(fail);
        assert_eq!((s.total, s.passed, s.failed), (3, 2, 1));
        assert_eq!(s.test_time_ms, Some(1500));
        assert_eq!(s.failed_tests, ["2 - vfs_db (Failed)"]);

        let none = parse_ctest("Test project /b\nNo tests were found!!!\n");
        assert_eq!(none, CtestSummary::default());
    }

    fn presets_root(tag: &str) -> std::path::PathBuf {
        let root = std::env::temp_dir().join(format!("xr-dev-ctest-{tag}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(&root).unwrap();
        fs::write(
            root.join(PRESETS_FILE),
            r#"{"configurePresets":[
              {"name":"linux-headless-debug","binaryDir":"${sourceDir}/build/${presetName}"},
              {"name":"macos-arm64-debug","binaryDir":"${sourceDir}/build/${presetName}"}]}"#,
        )
        .unwrap();
        root
    }

    #[test]
    fn unconfigured_is_exit_2_and_no_ctest_file_is_clean_zero() {
        let root = presets_root("states");
        let env = |_: &str| None;
        let args = TestArgs {
            headless: true,
            ..targs()
        };
        let r = run(&root, &args, &env);
        assert_eq!(r.exit_code, EXIT_USAGE);
        assert!(r.error.as_deref().unwrap().contains("not configured"));

        let bin = root.join("build/linux-headless-debug");
        fs::create_dir_all(&bin).unwrap();
        fs::write(bin.join("CMakeCache.txt"), "").unwrap();
        let r = run(&root, &args, &env);
        assert_eq!(r.exit_code, 0, "{:?}", r.error);
        assert_eq!(r.details["tests_total"], 0);
        assert_eq!(r.details["passed"], 0);
        assert_eq!(r.details["failed"], 0);
        assert!(!root.join(".xr-dev-logs").exists(), "ctest not started");

        let bad = TestArgs {
            module: Some("$(id)".into()),
            ..args
        };
        assert_eq!(run(&root, &bad, &env).exit_code, EXIT_USAGE);
        fs::remove_dir_all(&root).unwrap();
    }

    /// Real `ctest` against an empty CTestTestfile.cmake (skipped if absent).
    #[test]
    fn empty_ctest_file_runs_zero_tests() {
        if std::process::Command::new("ctest")
            .arg("--version")
            .output()
            .is_err()
        {
            return;
        }
        let root = presets_root("real");
        let bin = root.join("build/linux-headless-debug");
        fs::create_dir_all(&bin).unwrap();
        fs::write(bin.join("CMakeCache.txt"), "").unwrap();
        fs::write(bin.join("CTestTestfile.cmake"), "# no tests\n").unwrap();
        let args = TestArgs {
            headless: true,
            module: Some("core".into()),
            ..targs()
        };
        let r = run(&root, &args, &|_: &str| None);
        assert_eq!(r.exit_code, 0, "{:?} {:?}", r.error, r.output);
        assert_eq!(r.details["tests_total"], 0);
        assert!(r.log_path.as_ref().unwrap().is_file());
        fs::remove_dir_all(&root).unwrap();
    }
}
