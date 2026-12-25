//! `xr-dev test`: run CTest from a preset's build directory.
//!
//! Exit: 0 all tests pass (or no tests registered yet); 1 test failure;
//! 2 preset not configured (`CMakeCache.txt` missing), bad preset, or `ctest`
//! missing.

use std::io;
use std::path::Path;
use std::process::Command;

use crate::cli::TestArgs;
use crate::presets::{self, PRESETS_FILE};
use crate::report::{EXIT_FAILURE, EXIT_USAGE, Report};
use crate::runner::{LogSession, child_lines};
use crate::util::{find_presets_root, is_safe_name};

const MAX_FAILED_LISTED: usize = 25;
const FAILURE_TAIL: usize = 10;
pub const TSAN_SUPPRESSIONS_REL: &str = "tools/tsan_suppressions.txt";

/// Preset for the flags and host OS (`std::env::consts::OS`).
pub fn select_preset<'a>(args: &'a TestArgs, os: &str) -> &'a str {
    if let Some(p) = args.preset.as_deref() {
        p
    } else if args.asan {
        "linux-asan-ubsan"
    } else if args.headless || os != "macos" {
        "linux-headless-debug"
    } else {
        "macos-arm64-debug"
    }
}

pub fn ctest_argv(binary_dir: &Path, filter: Option<&str>, include_flaky: bool) -> Vec<String> {
    let mut v: Vec<String> = vec![
        "ctest".into(),
        "--test-dir".into(),
        binary_dir.to_string_lossy().into_owned(),
        "--output-on-failure".into(),
        "--no-tests=ignore".into(),
    ];
    if !include_flaky {
        v.extend(["-LE".to_string(), "flaky".to_string()]);
    }
    if let Some(f) = filter {
        v.extend(["-R".to_string(), f.to_string()]);
    }
    v
}

pub fn ctest_flaky_count_argv(binary_dir: &Path) -> Vec<String> {
    vec![
        "ctest".into(),
        "--test-dir".into(),
        binary_dir.to_string_lossy().into_owned(),
        "-L".into(),
        "flaky".into(),
        "-N".into(),
    ]
}

/// Parse `Total Tests: <N>` from `ctest -N` output.
pub fn parse_ctest_total_tests(out: &str) -> u64 {
    for line in out.lines().rev() {
        let t = line.trim();
        if let Some(rest) = t.strip_prefix("Total Tests:")
            && let Ok(n) = rest.trim().parse::<u64>()
        {
            return n;
        }
    }
    0
}

/// Build `TSAN_OPTIONS` for `linux-tsan` when `tools/tsan_suppressions.txt` exists.
pub fn tsan_options_env(
    root: &Path,
    preset: &str,
    env: &dyn Fn(&str) -> Option<String>,
) -> Vec<(String, String)> {
    if preset != "linux-tsan" {
        return Vec::new();
    }
    let supp = root.join(TSAN_SUPPRESSIONS_REL);
    if !supp.is_file() {
        return Vec::new();
    }
    let supp_opt = format!("suppressions={}", supp.display());
    let val = match env("TSAN_OPTIONS").map(|s| s.trim().to_string()) {
        Some(existing) if !existing.is_empty() => {
            let mut parts = vec![existing.clone()];
            if !existing.contains("suppressions=") {
                parts.push(supp_opt);
            }
            if !existing.contains("halt_on_error=") {
                parts.push("halt_on_error=1".into());
            }
            parts.join(" ")
        }
        _ => format!("{supp_opt} halt_on_error=1"),
    };
    vec![("TSAN_OPTIONS".to_string(), val)]
}

fn query_flaky_count(root: &Path, binary_dir: &Path) -> u64 {
    let argv = ctest_flaky_count_argv(binary_dir);
    let Ok(out) = Command::new(&argv[0])
        .args(&argv[1..])
        .current_dir(root)
        .output()
    else {
        return 0;
    };
    parse_ctest_total_tests(&String::from_utf8_lossy(&out.stdout))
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
    if !is_safe_name(preset_name) {
        r.fail(EXIT_USAGE, format!("invalid preset name '{preset_name}'"));
        return r;
    }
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
        r.set("quarantined_flaky_count", 0u64);
        r.set("note", "no CTestTestfile.cmake: no tests registered yet");
        return r;
    }

    let quarantined_flaky = if args.include_flaky {
        0
    } else {
        query_flaky_count(&root, &bin)
    };
    r.set("quarantined_flaky_count", quarantined_flaky);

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
    let extra_env = tsan_options_env(&root, preset_name, env);
    let status = match log.run(
        &root,
        &ctest_argv(&bin, filter, args.include_flaky),
        &extra_env,
    ) {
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
        let explicit = TestArgs {
            preset: Some("linux-tsan".into()),
            ..targs()
        };
        assert_eq!(select_preset(&explicit, "macos"), "linux-tsan");
    }

    #[test]
    fn argv_shape() {
        let a = ctest_argv(Path::new("/b"), Some("core"), false);
        assert_eq!(
            a,
            [
                "ctest",
                "--test-dir",
                "/b",
                "--output-on-failure",
                "--no-tests=ignore",
                "-LE",
                "flaky",
                "-R",
                "core"
            ]
        );
        let inc = ctest_argv(Path::new("/b"), None, true);
        assert!(!inc.contains(&"-LE".to_string()));
        assert!(!inc.contains(&"-R".to_string()));
        assert_eq!(
            ctest_flaky_count_argv(Path::new("/b")),
            ["ctest", "--test-dir", "/b", "-L", "flaky", "-N"]
        );
    }

    #[test]
    fn parses_total_tests_and_tsan_options() {
        assert_eq!(
            parse_ctest_total_tests("Test project /b\n  Test #1: race\n\nTotal Tests: 3\n"),
            3
        );
        assert_eq!(
            parse_ctest_total_tests("Test project /b\n\nTotal Tests: 0\n"),
            0
        );
        assert_eq!(parse_ctest_total_tests("nothing"), 0);

        let root = std::env::temp_dir().join(format!("xr-dev-tsan-opt-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(root.join("tools")).unwrap();
        let none = |_: &str| None;
        assert!(tsan_options_env(&root, "linux-tsan", &none).is_empty());

        let supp = root.join(TSAN_SUPPRESSIONS_REL);
        fs::write(&supp, "called_from_lib:libopenal.so\n").unwrap();
        assert!(tsan_options_env(&root, "linux-headless-debug", &none).is_empty());

        let vars = tsan_options_env(&root, "linux-tsan", &none);
        assert_eq!(
            vars,
            vec![(
                "TSAN_OPTIONS".to_string(),
                format!("suppressions={} halt_on_error=1", supp.display())
            )]
        );

        let existing = |k: &str| (k == "TSAN_OPTIONS").then(|| "history_size=7".to_string());
        let vars = tsan_options_env(&root, "linux-tsan", &existing);
        assert_eq!(
            vars,
            vec![(
                "TSAN_OPTIONS".to_string(),
                format!(
                    "history_size=7 suppressions={} halt_on_error=1",
                    supp.display()
                )
            )]
        );
        fs::remove_dir_all(&root).unwrap();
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

    /// Real `ctest` against CTestTestfile.cmake with a flaky-labeled test (skipped if absent).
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
        assert_eq!(r.details["quarantined_flaky_count"], 0);
        assert!(r.log_path.as_ref().unwrap().is_file());

        // Add one flaky test and one stable test; default excludes flaky and reports count 1.
        fs::write(
            bin.join("CTestTestfile.cmake"),
            "add_test(stable_ok \"true\")\n\
             add_test(flaky_skip \"false\")\n\
             set_tests_properties(flaky_skip PROPERTIES LABELS \"flaky\")\n",
        )
        .unwrap();
        let default_args = TestArgs {
            headless: true,
            all: true,
            ..targs()
        };
        let r = run(&root, &default_args, &|_: &str| None);
        assert_eq!(r.exit_code, 0, "{:?} {:?}", r.error, r.output);
        assert_eq!(r.details["tests_total"], 1);
        assert_eq!(r.details["passed"], 1);
        assert_eq!(r.details["quarantined_flaky_count"], 1);
        assert!(r.to_human().contains("  quarantined_flaky: 1\n"));

        // --include-flaky runs the flaky test too (failing on `false`) and reports 0 quarantined.
        let inc_args = TestArgs {
            include_flaky: true,
            ..default_args
        };
        let r = run(&root, &inc_args, &|_: &str| None);
        assert_eq!(r.exit_code, EXIT_FAILURE);
        assert_eq!(r.details["tests_total"], 2);
        assert_eq!(r.details["failed"], 1);
        assert_eq!(r.details["quarantined_flaky_count"], 0);

        fs::remove_dir_all(&root).unwrap();
    }
}
