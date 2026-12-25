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

#[test]
fn verify_rejects_bad_scene_dir_and_thresholds_before_ssh() {
    let dir = temp_dir("verifyusage");
    for args in [
        &["mac", "verify", "--scene", "golden_06_nope", "--json"][..],
        &[
            "mac",
            "verify",
            "--scene",
            "golden_01_zaton_day;touch /tmp/x",
            "--json",
        ],
        &[
            "air15",
            "verify",
            "--golden-dir",
            "$HOME/../../etc",
            "--json",
        ],
        &["mac", "verify", "--game-dir", "Games/rel", "--json"],
        &["mac", "verify", "--timeout", "5", "--json"],
        &["mac", "verify", "--min-ssim", "2", "--json"],
        &["mac", "--host", "-oProxyCommand=x", "verify", "--json"],
        &[
            "mac",
            "verify",
            "--golden-dir",
            "$HOME/Games/CoP-cs",
            "--json",
        ],
        &["mac", "verify", "--game-dir", "/Volumes/x-nogame", "--json"],
    ] {
        let out = xr_dev(&dir, args);
        assert_eq!(out.status.code(), Some(2), "{args:?}");
        assert_eq!(json(&out)["exit_code"], 2, "{args:?}");
    }
    let out = Command::new(env!("CARGO_BIN_EXE_xr-dev"))
        .args(["mac", "verify", "--json"])
        .current_dir(&dir)
        .env("XR_DEV_MAC_HOST", "-oProxyCommand=touch /tmp/pwned")
        .output()
        .unwrap();
    assert_eq!(out.status.code(), Some(2));
    assert_eq!(json(&out)["command"], "verify");
    assert!(!dir.join(".xr-dev-logs").exists(), "no ssh attempted");
    fs::remove_dir_all(&dir).unwrap();
}

/// `verify` round trip with fake `ssh` (prints the script markers) and fake
/// `scp` (copies from a local "remote" tree): pass → 0, gate failure → 1,
/// scp failure → 1, missing remote prerequisite (exit 3) → 2.
#[cfg(unix)]
#[test]
fn verify_copies_results_and_maps_exit_codes() {
    use std::os::unix::fs::PermissionsExt;
    let dir = temp_dir("verifyrt");
    let bin = dir.join("bin");
    let remote = dir.join("remote/g");
    let shots = remote.join("_appdata_/screenshots");
    fs::create_dir_all(&bin).unwrap();
    fs::create_dir_all(&shots).unwrap();
    let exe = |name: &str, body: &str| {
        let p = bin.join(name);
        fs::write(&p, body).unwrap();
        fs::set_permissions(&p, fs::Permissions::from_mode(0o755)).unwrap();
    };
    exe(
        "ssh",
        "#!/bin/sh\n\
         printf '%s\\n' \"$@\" > \"$XR_FAKE_DIR/ssh-args\"\n\
         [ \"$XR_FAKE_SSH_EXIT\" = 3 ] && { echo 'xr-dev: reference missing' >&2; exit 3; }\n\
         printf '@@autotest\\n%s/autotest.json\\n@@out_dir\\n%s\\n@@screenshots\\n%s/golden_01_zaton_day.jpg\\n@@end\\n' \
           \"$XR_FAKE_REMOTE\" \"$XR_FAKE_SHOTS\" \"$XR_FAKE_SHOTS\"\n\
         exit \"${XR_FAKE_SSH_EXIT:-0}\"\n",
    );
    exe(
        "scp",
        "#!/bin/sh\n\
         printf '%s\\n' \"$@\" > \"$XR_FAKE_DIR/scp-args\"\n\
         [ \"${XR_FAKE_SCP_EXIT:-0}\" = 0 ] || exit \"$XR_FAKE_SCP_EXIT\"\n\
         for a; do dest=$a; done\n\
         for a; do case \"$a\" in air13:*) cp \"${a#air13:}\" \"$dest\" || exit 1 ;; esac; done\n",
    );
    fs::write(shots.join("golden_01_zaton_day.jpg"), b"jpg").unwrap();
    let scene = |avg_fps: f64| {
        serde_json::json!({
            "version": 1, "mode": "verify", "host": "air13", "git_sha": "3293c7512",
            "preset": "macos-arm64-debug", "timestamp_utc": "2026-12-22T08:00:00Z",
            "overall_pass": true,
            "thresholds": {"min_fps": 15.0, "min_ssim": 0.85, "max_quit_ms": 15000, "max_new_gl_errors": 0},
            "scenes": [{
                "id": "golden_01_zaton_day", "pass": true, "exit_code": 0, "timed_out": false,
                "scene_done": true, "quit_duration_ms": 420, "frames_measured": 60,
                "avg_fps": avg_fps, "fatal_errors": 0, "lua_errors": 0, "lua_panics": 0,
                "gl_errors_count": 0, "gl_error_lines": [], "black_frame": false,
                "mean_luma": 104.3, "ssim": 0.991, "mean_abs_diff": 1.24,
                "screenshot": "golden_01_zaton_day.jpg", "failed_checks": []
            }]
        })
        .to_string()
    };
    let path = format!("{}:/usr/bin:/bin", bin.display());
    let run = |extra: &[&str], ssh_exit: &str, scp_exit: &str| {
        let out_dir = dir.join(format!("out-{ssh_exit}-{scp_exit}-{}", extra.len()));
        let mut args = vec!["mac", "verify", "--scene", "golden_01_zaton_day", "--json"];
        let od = out_dir.display().to_string();
        args.extend(["--out-dir", od.as_str()]);
        args.extend(extra);
        let out = Command::new(env!("CARGO_BIN_EXE_xr-dev"))
            .args(&args)
            .current_dir(&dir)
            .env("PATH", &path)
            .env("XR_FAKE_DIR", &dir)
            .env("XR_FAKE_REMOTE", &remote)
            .env("XR_FAKE_SHOTS", &shots)
            .env("XR_FAKE_SSH_EXIT", ssh_exit)
            .env("XR_FAKE_SCP_EXIT", scp_exit)
            .env_remove("XR_DEV_MAC_HOST")
            .output()
            .unwrap();
        (out.status.code(), json(&out), out_dir)
    };

    fs::write(remote.join("autotest.json"), scene(58.4)).unwrap();
    let (code, v, out_dir) = run(&[], "0", "0");
    assert_eq!(code, Some(0), "{v}");
    assert_eq!(v["command"], "air13 verify");
    assert_eq!(v["host"], "air13");
    assert_eq!(v["mode"], "verify");
    assert_eq!(v["timeout_s"], 300, "default per-scene timeout");
    assert_eq!(v["golden_dir"], "$HOME/Games/STALKER-CoP-golden");
    assert_eq!(v["overall_pass"], true);
    assert_eq!(v["git_sha"], "3293c7512");
    assert_eq!(v["scenes"][0]["id"], "golden_01_zaton_day");
    assert_eq!(v["scenes"][0]["pass"], true);
    let local_json = out_dir.join("autotest.json");
    assert_eq!(v["autotest_json"], local_json.display().to_string());
    assert!(local_json.is_file());
    assert_eq!(
        v["screenshots"],
        serde_json::json!([out_dir
            .join("golden_01_zaton_day.jpg")
            .display()
            .to_string()])
    );
    // The remote script went through the hardened ssh, the copy through scp
    // with the same options.
    let ssh_args = fs::read_to_string(dir.join("ssh-args")).unwrap();
    assert!(ssh_args.contains("ControlMaster=no\n") && ssh_args.contains("BatchMode=yes\n"));
    assert!(ssh_args.contains("/bin/sh -c "));
    assert!(ssh_args.contains("-golden"));
    let scp_args = fs::read_to_string(dir.join("scp-args")).unwrap();
    let scp_args: Vec<&str> = scp_args.lines().collect();
    for o in [
        "ControlMaster=no",
        "ControlPath=none",
        "ConnectTimeout=5",
        "ServerAliveInterval=4",
        "BatchMode=yes",
    ] {
        assert!(scp_args.contains(&o), "scp -o {o}");
    }
    assert!(scp_args.contains(&format!("air13:{}/autotest.json", remote.display()).as_str()));

    // Remote said pass, but FPS is below --min-fps: exit 1.
    let (code, v, _) = run(&["--min-fps", "60"], "0", "0");
    assert_eq!(code, Some(1), "{v}");
    assert_eq!(v["overall_pass"], false);
    assert_eq!(
        v["scenes"][0]["failed_checks"],
        serde_json::json!(["min_fps"])
    );
    assert!(v["error"].as_str().unwrap().contains("golden_01_zaton_day"));

    // Remote gate failure (python exit 1) with a failing autotest.json: exit 1.
    fs::write(remote.join("autotest.json"), scene(3.0)).unwrap();
    let (code, v, _) = run(&[], "1", "0");
    assert_eq!(code, Some(1), "{v}");
    assert_eq!(v["overall_pass"], false);

    // scp failure: exit 1.
    let (code, v, _) = run(&[], "0", "1");
    assert_eq!(code, Some(1), "{v}");
    assert!(
        v["error"]
            .as_str()
            .unwrap()
            .contains("scp from air13 failed")
    );

    // Missing prerequisite on the Mac: exit 2, nothing copied.
    let (code, v, out_dir) = run(&[], "3", "0");
    assert_eq!(code, Some(2), "{v}");
    assert!(
        v["error"]
            .as_str()
            .unwrap()
            .contains("missing prerequisite")
    );
    assert!(!out_dir.exists());
    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn diff_rejects_bad_args_and_missing_binaries_with_exit_2() {
    let dir = temp_dir("diffusage");
    for args in [
        &["diff", "--eps", "-1", "--json"][..],
        &["diff", "--eps", "NaN", "--json"],
        &["diff", "--ref-preset", "../bad", "--json"],
        &["diff", "--cand-preset", "a;b", "--json"],
        &["hal", "diff", "--with-mac", "../bad", "--json"],
        &["hal", "diff", "--with-mac", "-oProxyCommand=x", "--json"],
        &["hal", "diff", "--ref-preset", "macos-arm64-debug", "--json"],
    ] {
        let out = xr_dev(&dir, args);
        assert_eq!(out.status.code(), Some(2), "{args:?}");
    }

    // No CMakePresets.json for local `xr-dev diff` -> exit 2.
    let out = xr_dev(&dir, &["diff", "--json"]);
    assert_eq!(out.status.code(), Some(2));

    // CMakePresets.json present, probe binaries missing -> exit 2.
    fs::write(
        dir.join("CMakePresets.json"),
        r#"{"version":6,"configurePresets":[
            {"name":"linux-headless-debug","binaryDir":"${sourceDir}/build/${presetName}"},
            {"name":"linux-release","binaryDir":"${sourceDir}/build/${presetName}"}]}"#,
    )
    .unwrap();
    let out = xr_dev(&dir, &["diff", "--json"]);
    assert_eq!(out.status.code(), Some(2));
    assert!(
        json(&out)["error"]
            .as_str()
            .unwrap()
            .contains("missing probe binary")
    );
    fs::remove_dir_all(&dir).unwrap();
}

#[cfg(unix)]
#[test]
fn diff_local_probes_pass_fail_and_malformed_json() {
    use std::os::unix::fs::PermissionsExt;
    let dir = temp_dir("difflocal");
    fs::write(
        dir.join("CMakePresets.json"),
        r#"{"version":6,"configurePresets":[
            {"name":"linux-headless-debug","binaryDir":"${sourceDir}/build/${presetName}"},
            {"name":"linux-release","binaryDir":"${sourceDir}/build/${presetName}"}]}"#,
    )
    .unwrap();
    let ref_bin = dir.join("build/linux-headless-debug/tests/oracle/differential_oracle_probe");
    let cand_bin = dir.join("build/linux-release/tests/oracle/differential_oracle_probe");
    fs::create_dir_all(ref_bin.parent().unwrap()).unwrap();
    fs::create_dir_all(cand_bin.parent().unwrap()).unwrap();

    let write_probe = |p: &PathBuf, json_body: &str| {
        let script = format!("#!/bin/sh\ncat <<'EOF'\n{json_body}\nEOF\n");
        fs::write(p, script).unwrap();
        fs::set_permissions(p, fs::Permissions::from_mode(0o755)).unwrap();
    };

    // Matching within eps (even with different crc32) -> exit 0.
    write_probe(
        &ref_bin,
        r#"{"version":1,"seed":1481785689,"crc32":"0x11111111","cases":[{"id":"fbox:0","i":[2],"f":[0.0,0.0,0.1]}]}"#,
    );
    write_probe(
        &cand_bin,
        r#"{"version":1,"seed":1481785689,"crc32":"0x22222222","cases":[{"id":"fbox:0","i":[2],"f":[0.0,0.0,0.100005]}]}"#,
    );
    let out = xr_dev(&dir, &["diff", "--json"]);
    let v = json(&out);
    assert_eq!(out.status.code(), Some(0), "{v}");
    assert_eq!(v["mismatch_count"], 0);
    assert_eq!(v["cases_compared"], 1);
    assert_eq!(v["ref_crc32"], "0x11111111");
    assert_eq!(v["cand_crc32"], "0x22222222");

    // Divergence > eps -> exit 1.
    write_probe(
        &cand_bin,
        r#"{"version":1,"seed":1481785689,"crc32":"0x22222222","cases":[{"id":"fbox:0","i":[2],"f":[0.0,0.0,0.2]}]}"#,
    );
    let out = xr_dev(&dir, &["diff", "--json"]);
    let v = json(&out);
    assert_eq!(out.status.code(), Some(1), "{v}");
    assert_eq!(v["mismatch_count"], 1);
    assert_eq!(v["mismatches"][0]["field"], "f[2]");

    // Malformed JSON -> exit 2.
    write_probe(&cand_bin, "{not valid json");
    let out = xr_dev(&dir, &["diff", "--json"]);
    assert_eq!(out.status.code(), Some(2));
    assert!(
        json(&out)["error"]
            .as_str()
            .unwrap()
            .contains("malformed JSON")
    );
    fs::remove_dir_all(&dir).unwrap();
}

#[cfg(unix)]
#[test]
fn hal_diff_with_fake_ssh_pass_fail_and_with_mac() {
    use std::os::unix::fs::PermissionsExt;
    let dir = temp_dir("haldiff");
    let bin = dir.join("bin");
    fs::create_dir_all(&bin).unwrap();
    let ssh = bin.join("ssh");
    fs::write(
        &ssh,
        r#"#!/bin/sh
for a; do last=$a; done
case "$XR_FAKE_MODE" in
  prereq) echo 'xr-dev: missing probe binary' >&2; exit 3 ;;
  pass)
    case "$last" in
      *@@mac*)
        printf '@@mac\n{"version":1,"seed":1481785689,"crc32":"0x33333333","cases":[{"id":"fbox:0","i":[2],"f":[0.0,0.0,0.100004]}]}\n@@end\n'
        ;;
      *)
        printf '@@ref\n{"version":1,"seed":1481785689,"crc32":"0x11111111","cases":[{"id":"fbox:0","i":[2],"f":[0.0,0.0,0.1]}]}\n@@cand\n{"version":1,"seed":1481785689,"crc32":"0x22222222","cases":[{"id":"fbox:0","i":[2],"f":[0.0,0.0,0.100002]}]}\n@@end\n'
        ;;
    esac
    ;;
  mac_fail)
    case "$last" in
      *@@mac*)
        printf '@@mac\n{"version":1,"seed":1481785689,"crc32":"0x33333333","cases":[{"id":"fbox:0","i":[1],"f":[0.0,0.0,0.1]}]}\n@@end\n'
        ;;
      *)
        printf '@@ref\n{"version":1,"seed":1481785689,"crc32":"0x11111111","cases":[{"id":"fbox:0","i":[2],"f":[0.0,0.0,0.1]}]}\n@@cand\n{"version":1,"seed":1481785689,"crc32":"0x11111111","cases":[{"id":"fbox:0","i":[2],"f":[0.0,0.0,0.1]}]}\n@@end\n'
        ;;
    esac
    ;;
esac
"#,
    )
    .unwrap();
    fs::set_permissions(&ssh, fs::Permissions::from_mode(0o755)).unwrap();
    let path = format!("{}:/usr/bin:/bin", bin.display());

    // Pass including --with-mac and differing crc32 within eps -> exit 0.
    let out = Command::new(env!("CARGO_BIN_EXE_xr-dev"))
        .args(["hal", "diff", "--with-mac", "air13", "--json"])
        .current_dir(&dir)
        .env("PATH", &path)
        .env("XR_FAKE_MODE", "pass")
        .output()
        .unwrap();
    let v = json(&out);
    assert_eq!(out.status.code(), Some(0), "{v}");
    assert_eq!(v["mismatch_count"], 0);
    assert_eq!(v["mac"]["host"], "air13");
    assert_eq!(v["mac"]["mismatch_count"], 0);

    // Mac integer mismatch -> exit 1.
    let out = Command::new(env!("CARGO_BIN_EXE_xr-dev"))
        .args(["hal", "diff", "--with-mac", "air13", "--json"])
        .current_dir(&dir)
        .env("PATH", &path)
        .env("XR_FAKE_MODE", "mac_fail")
        .output()
        .unwrap();
    let v = json(&out);
    assert_eq!(out.status.code(), Some(1), "{v}");
    assert_eq!(v["mismatch_count"], 0);
    assert_eq!(v["mac"]["mismatch_count"], 1);

    // Missing probe binary (exit 3) -> exit 2.
    let out = Command::new(env!("CARGO_BIN_EXE_xr-dev"))
        .args(["hal", "diff", "--json"])
        .current_dir(&dir)
        .env("PATH", &path)
        .env("XR_FAKE_MODE", "prereq")
        .output()
        .unwrap();
    assert_eq!(out.status.code(), Some(2));
    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn pak_verify_usage_valid_broken_and_flags() {
    let dir = temp_dir("pakverify");

    // Missing directory -> exit 2.
    let out = xr_dev(&dir, &["pak", "verify", "no_such_dir", "--json"]);
    assert_eq!(out.status.code(), Some(2));
    assert_eq!(json(&out)["exit_code"], 2);

    // Non-directory file -> exit 2.
    fs::write(dir.join("file.txt"), b"x").unwrap();
    let out = xr_dev(&dir, &["pak", "verify", "file.txt", "--json"]);
    assert_eq!(out.status.code(), Some(2));

    // Missing allowlist -> exit 2.
    let gamedata = dir.join("gamedata");
    fs::create_dir_all(gamedata.join("configs/text/eng")).unwrap();
    fs::create_dir_all(gamedata.join("configs/ui")).unwrap();
    fs::create_dir_all(gamedata.join("scripts")).unwrap();
    let out = xr_dev(
        &dir,
        &[
            "pak",
            "verify",
            "gamedata",
            "--allowlist",
            "missing.json",
            "--json",
        ],
    );
    assert_eq!(out.status.code(), Some(2));

    // Valid content + overlay include + CP1251 script.
    fs::write(
        gamedata.join("configs/mod.ltx"),
        b"#include \"base_game.ltx\"\n[sect_a]:base\n[00:00:00]\n",
    )
    .unwrap();
    fs::write(
        gamedata.join("configs/ui/wnd.xml"),
        b"<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<w><box x=0 y=0/></w>\n",
    )
    .unwrap();
    fs::write(
        gamedata.join("configs/text/eng/a_str.xml"),
        b"<?xml version=\"1.0\" encoding=\"windows-1251\"?>\n<string_table><string id=\"id1\"><text>\xef\xf0\xe8\xe2\xe5\xf2</text></string></string_table>\n",
    )
    .unwrap();
    fs::write(
        gamedata.join("scripts/main.script"),
        b"-- \xef\xf0\xe8\xe2\xe5\xf2\nfunction main() return true end\n",
    )
    .unwrap();

    let out = xr_dev(&dir, &["pak", "verify", "gamedata", "--json"]);
    let v = json(&out);
    assert_eq!(out.status.code(), Some(0), "{v}");
    assert_eq!(v["files_checked"]["ltx"], 1);
    assert_eq!(v["files_checked"]["xml"], 2);
    assert_eq!(v["files_checked"]["script"], 1);
    assert_eq!(v["unresolved_include_count"], 1);
    assert!(v["skipped_lua_check"].is_boolean());

    // --strict-includes fails on unresolved overlay include.
    let out = xr_dev(
        &dir,
        &["pak", "verify", "gamedata", "--strict-includes", "--json"],
    );
    assert_eq!(out.status.code(), Some(1));

    // --strict-utf8 fails on CP1251 bytes.
    let out = xr_dev(
        &dir,
        &["pak", "verify", "gamedata", "--strict-utf8", "--json"],
    );
    assert_eq!(out.status.code(), Some(1));

    // Broken XML + duplicate string ID fail by default, pass with explicit --allowlist.
    fs::write(
        gamedata.join("configs/text/eng/dup.xml"),
        b"<string_table><string id=\"id1\"><text>dup</text></string></string_table>",
    )
    .unwrap();
    fs::write(
        gamedata.join("configs/ui/bad.xml"),
        b"<_window><item/></window>",
    )
    .unwrap();
    let out = xr_dev(&dir, &["pak", "verify", "gamedata", "--json"]);
    let v = json(&out);
    assert_eq!(out.status.code(), Some(1), "{v}");
    assert_eq!(v["error_count"], 3);

    fs::write(
        dir.join("allow.json"),
        r#"{
          "version": 1,
          "duplicate_string_ids": [
            { "file": "configs/text/eng/dup.xml", "lang": "eng", "id": "id1" }
          ],
          "xml_tag_mismatches": [
            { "file": "configs/ui/bad.xml", "open": "_window", "close": "window" }
          ]
        }"#,
    )
    .unwrap();
    let out = xr_dev(
        &dir,
        &[
            "pak",
            "verify",
            "gamedata",
            "--allowlist",
            "allow.json",
            "--json",
        ],
    );
    let v = json(&out);
    assert_eq!(out.status.code(), Some(0), "{v}");
    assert_eq!(v["allowlisted_count"], 2);

    // Adding a broken LTX fails even with allowlist.
    fs::write(gamedata.join("configs/bad.ltx"), b"[unclosed\n").unwrap();
    let out = xr_dev(
        &dir,
        &[
            "pak",
            "verify",
            "gamedata",
            "--allowlist",
            "allow.json",
            "--json",
        ],
    );
    assert_eq!(out.status.code(), Some(1));

    fs::remove_dir_all(&dir).unwrap();
}

#[test]
fn test_and_hal_test_preset_and_flaky_validation() {
    let dir = temp_dir("testpreset");
    fs::write(
        dir.join("CMakePresets.json"),
        r#"{"version":6,"configurePresets":[
            {"name":"linux-headless-debug","binaryDir":"${sourceDir}/build/${presetName}"},
            {"name":"linux-tsan","binaryDir":"${sourceDir}/build/${presetName}"}]}"#,
    )
    .unwrap();

    // Conflicting flags -> exit 2.
    let out = xr_dev(
        &dir,
        &["test", "--preset", "linux-tsan", "--asan", "--json"],
    );
    assert_eq!(out.status.code(), Some(2));

    // Unknown preset -> exit 2.
    let out = xr_dev(&dir, &["test", "--preset", "linux-nope", "--json"]);
    assert_eq!(out.status.code(), Some(2));
    assert!(json(&out)["error"].as_str().unwrap().contains("not found"));

    // hal test rejects macos-* preset before ssh -> exit 2.
    let out = xr_dev(
        &dir,
        &["hal", "test", "--preset", "macos-arm64-debug", "--json"],
    );
    assert_eq!(out.status.code(), Some(2));
    assert!(
        json(&out)["error"]
            .as_str()
            .unwrap()
            .contains("only linux-* presets")
    );
    assert!(!dir.join(".xr-dev-logs").exists(), "no ssh attempted");

    fs::remove_dir_all(&dir).unwrap();
}
