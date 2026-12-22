//! End-to-end checks of the compiled binary. None of these reach cmake, ctest
//! or ssh: they stop at argument, preset or policy validation (exit 2), or run
//! `check`/`graph` against a throwaway source tree.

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

#[test]
fn mac_build_policy_reports_the_target_host() {
    let dir = temp_dir("machost");
    let run = |args: &[&str], env_host: Option<&str>| {
        let mut c = Command::new(env!("CARGO_BIN_EXE_xr-dev"));
        c.args(args).current_dir(&dir).env_remove("XR_DEV_MAC_HOST");
        if let Some(h) = env_host {
            c.env("XR_DEV_MAC_HOST", h);
        }
        let out = c.output().expect("run xr-dev");
        assert_eq!(out.status.code(), Some(2), "{args:?}");
        json(&out)
    };
    let linux = ["build", "--preset", "linux-release", "--json"];
    let cases: [(&[&str], Option<&str>, &str); 5] = [
        (&["mac"], None, "air13"),
        (&["mac"], Some("air15"), "air15"),
        (&["mac", "--host", "air15"], Some("air13"), "air15"),
        (&["air15"], Some("air13"), "air15"),
        (&["air15", "--host", "air13"], None, "air13"),
    ];
    for (prefix, env_host, host) in cases {
        let args: Vec<&str> = prefix.iter().chain(linux.iter()).copied().collect();
        let v = run(&args, env_host);
        assert_eq!(v["host"], host, "{args:?} env={env_host:?}");
        assert_eq!(v["command"], format!("{host} build"));
        assert!(v["error"].as_str().unwrap().contains("macos-*"));
    }
    assert!(!dir.join(".xr-dev-logs").exists(), "no ssh attempted");
    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn invalid_host_exits_2_before_ssh() {
    let dir = temp_dir("badhost");
    for args in [
        &["mac", "--host", "-oProxyCommand=x", "status", "--json"][..],
        &["mac", "--host=-oProxyCommand=x", "status", "--json"],
        &["mac", "--host", "../bad", "build", "--json"],
        &["air15", "--host", "../bad", "status", "--json"],
    ] {
        let out = xr_dev(&dir, args);
        assert_eq!(out.status.code(), Some(2), "{args:?}");
        assert_eq!(json(&out)["exit_code"], 2);
    }
    // $XR_DEV_MAC_HOST bypasses clap; run() still rejects it.
    let out = Command::new(env!("CARGO_BIN_EXE_xr-dev"))
        .args(["mac", "status", "--json"])
        .current_dir(&dir)
        .env("XR_DEV_MAC_HOST", "-oProxyCommand=touch /tmp/pwned")
        .output()
        .unwrap();
    assert_eq!(out.status.code(), Some(2));
    let v = json(&out);
    assert!(v["error"].as_str().unwrap().contains("invalid host name"));
    assert_eq!(v["command"], "status");
    assert!(!dir.join(".xr-dev-logs").exists(), "no ssh attempted");
    fs::remove_dir_all(&dir).unwrap();
}

/// Full `status` round trip with a fake `ssh` first in PATH: the default host
/// of each entry point reaches ssh, the report and the log file name.
#[cfg(unix)]
#[test]
fn status_reaches_ssh_with_the_resolved_host() {
    use std::os::unix::fs::PermissionsExt;
    let dir = temp_dir("fakessh");
    let bin = dir.join("bin");
    fs::create_dir_all(&bin).unwrap();
    let ssh = bin.join("ssh");
    fs::write(
        &ssh,
        "#!/bin/sh\n\
         printf '%s\\n' \"$@\" > \"$XR_FAKE_SSH_ARGS\"\n\
         printf '@@disk\\nFS 1024-blocks Used Available Capacity Mounted\\n/dev/d 100 50 50 50%% /\\n\
         @@build_dir\\nabsent\\n@@game\\nabsent\\n@@procs\\n@@end\\n'\n",
    )
    .unwrap();
    fs::set_permissions(&ssh, fs::Permissions::from_mode(0o755)).unwrap();
    let args_file = dir.join("ssh-args");
    let path = format!("{}:/usr/bin:/bin", bin.display());

    for (args, host) in [
        (&["mac", "status", "--json"][..], "air13"),
        (&["mac", "--host", "air15", "status", "--json"], "air15"),
        (&["air15", "status", "--json"], "air15"),
    ] {
        let out = Command::new(env!("CARGO_BIN_EXE_xr-dev"))
            .args(args)
            .current_dir(&dir)
            .env("PATH", &path)
            .env("XR_FAKE_SSH_ARGS", &args_file)
            .env_remove("XR_DEV_MAC_HOST")
            .output()
            .unwrap();
        let v = json(&out);
        assert_eq!(out.status.code(), Some(0), "{args:?}: {v}");
        assert_eq!(v["host"], host);
        assert_eq!(v["command"], format!("{host} status"));
        assert_eq!(v["build_dir_size"], serde_json::Value::Null);
        let log = v["log_path"].as_str().unwrap();
        // `<ts>-<host>-status.log`, or `…-status-<n>.log` within the same second.
        let name = log.rsplit('/').next().unwrap().trim_end_matches(".log");
        let name = name.trim_end_matches(|c: char| c.is_ascii_digit());
        let name = name.strip_suffix('-').unwrap_or(name);
        assert!(name.ends_with(&format!("Z-{host}-status")), "{log}");
        let ssh_args = fs::read_to_string(&args_file).unwrap();
        let ssh_args: Vec<&str> = ssh_args.lines().collect();
        let host_pos = ssh_args.iter().position(|a| *a == host).unwrap();
        assert!(
            ssh_args[..host_pos]
                .iter()
                .all(|a| *a == "-o" || a.contains('='))
        );
        assert!(ssh_args[host_pos + 1].starts_with("/bin/sh -c "));
    }
    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn check_baseline_lifecycle_through_the_binary() {
    let dir = temp_dir("check");
    fs::create_dir_all(dir.join("src/xrCore")).unwrap();
    fs::write(
        dir.join("src/xrCore/CMakeLists.txt"),
        "add_library(xrCore)\ntarget_include_directories(xrCore PRIVATE \"${XRAY_SOURCE_DIR}/src\")\n",
    )
    .unwrap();
    fs::write(dir.join("src/xrCore/a.cpp"), "int x = GEnv; // Device\n").unwrap();

    let out = xr_dev(&dir, &["check", "--json"]);
    assert_eq!(out.status.code(), Some(2), "baseline missing");
    let v = json(&out);
    assert_eq!(v["metrics"]["root_src_include_targets"], 1);
    assert_eq!(v["metrics"]["global_singleton_refs_l0_l3"], 1);

    let out = xr_dev(&dir, &["check", "--update-baseline", "--json"]);
    assert_eq!(out.status.code(), Some(0));
    assert!(dir.join("tools/ratchet_baseline.json").is_file());
    assert_eq!(xr_dev(&dir, &["check"]).status.code(), Some(0));

    fs::write(dir.join("src/xrCore/b.cpp"), "int y = Device;\n").unwrap();
    let out = xr_dev(&dir, &["check", "--json"]);
    assert_eq!(out.status.code(), Some(1), "ratchet regression");
    assert_eq!(
        json(&out)["regressions"][0],
        "global_singleton_refs_l0_l3: 2 > baseline 1"
    );
    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn graph_needs_exactly_one_mode() {
    let dir = temp_dir("graphmode");
    assert_eq!(xr_dev(&dir, &["graph", "--json"]).status.code(), Some(2));
    assert_eq!(
        xr_dev(&dir, &["graph", "--cycles", "--singletons"])
            .status
            .code(),
        Some(2)
    );
    // Not an OpenXRay checkout: exit 2, JSON error.
    let out = xr_dev(&dir, &["graph", "--cycles", "--json"]);
    assert_eq!(out.status.code(), Some(2));
    assert!(json(&out)["error"].as_str().unwrap().contains("no src/"));
    fs::remove_dir_all(&dir).unwrap();
}
