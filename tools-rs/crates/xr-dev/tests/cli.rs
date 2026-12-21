//! End-to-end checks of the compiled binary. None of these reach cmake or ssh:
//! they stop at argument, preset or policy validation (exit 2).

use std::fs;
use std::path::PathBuf;
use std::process::{Command, Output};

fn xr_dev(cwd: &PathBuf, args: &[&str]) -> Output {
    Command::new(env!("CARGO_BIN_EXE_xr-dev"))
        .args(args)
        .current_dir(cwd)
        .output()
        .expect("run xr-dev")
}

fn temp_dir(tag: &str) -> PathBuf {
    let d = std::env::temp_dir().join(format!("xr-dev-it-{tag}-{}", std::process::id()));
    fs::create_dir_all(&d).unwrap();
    d
}

fn json(out: &Output) -> serde_json::Value {
    serde_json::from_slice(&out.stdout).unwrap_or_else(|e| {
        panic!(
            "stdout is not JSON ({e}): {}",
            String::from_utf8_lossy(&out.stdout)
        )
    })
}

#[test]
fn build_without_presets_file_exits_2() {
    let dir = temp_dir("nopresets");
    let out = xr_dev(&dir, &["build", "linux-headless-debug", "--json"]);
    assert_eq!(out.status.code(), Some(2));
    let v = json(&out);
    assert_eq!(v["ok"], false);
    assert_eq!(v["exit_code"], 2);
    assert!(
        v["error"]
            .as_str()
            .unwrap()
            .contains("CMakePresets.json not found")
    );

    let out = xr_dev(&dir, &["build", "linux-headless-debug"]);
    assert_eq!(out.status.code(), Some(2));
    assert!(String::from_utf8_lossy(&out.stdout).starts_with("xr-dev build: FAILED (exit 2"));
    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn unknown_preset_exits_2_and_lists_available() {
    let dir = temp_dir("unknown");
    fs::write(
        dir.join("CMakePresets.json"),
        r#"{"version":6,"configurePresets":[
            {"name":"linux-headless-debug","binaryDir":"${sourceDir}/build/${presetName}"}]}"#,
    )
    .unwrap();
    let out = xr_dev(&dir, &["--json", "build", "linux-nope"]);
    assert_eq!(out.status.code(), Some(2));
    let v = json(&out);
    assert_eq!(v["preset"], "linux-nope");
    assert!(
        v["error"]
            .as_str()
            .unwrap()
            .contains("linux-headless-debug")
    );
    assert!(!dir.join(".xr-dev-logs").exists());
    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn usage_errors_exit_2_and_respect_json() {
    let dir = temp_dir("usage");
    let out = xr_dev(&dir, &["build"]);
    assert_eq!(out.status.code(), Some(2));

    let out = xr_dev(&dir, &["build", "--json"]);
    assert_eq!(out.status.code(), Some(2));
    let v = json(&out);
    assert_eq!(v["exit_code"], 2);
    assert!(v["error"].as_str().unwrap().contains("required"));

    let out = xr_dev(&dir, &["air15", "run-save", "1", "--json"]);
    assert_eq!(out.status.code(), Some(2));

    let out = xr_dev(&dir, &["--help"]);
    assert_eq!(out.status.code(), Some(0));
    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn air15_build_rejects_linux_preset_before_ssh() {
    let dir = temp_dir("air15policy");
    let out = xr_dev(
        &dir,
        &["air15", "build", "--preset", "linux-release", "--json"],
    );
    assert_eq!(out.status.code(), Some(2));
    let v = json(&out);
    assert!(v["error"].as_str().unwrap().contains("macos-*"));
    assert!(!dir.join(".xr-dev-logs").exists(), "no ssh attempted");
    fs::remove_dir_all(&dir).unwrap();
}
