//! Regression tests for `xr-dev mac verify --single-process` batch log
//! slicing and failure attribution (`run_single_process` in `verify.rs`).

#[cfg(unix)]
#[test]
fn single_process_silent_crash_after_scene_done_attributes_next_scene() {
    use std::fs;
    use std::os::unix::fs::PermissionsExt;
    use std::path::Path;
    use std::process::Command;

    if !Path::new("/usr/bin/python3").is_file() {
        eprintln!("skipped: /usr/bin/python3 not available");
        return;
    }

    let base = std::env::temp_dir().join(format!(
        "xr-dev-sp-silent-crash-{}",
        std::process::id()
    ));
    let _ = fs::remove_dir_all(&base);

    let home = base.join("home");
    let bin = base.join("bin");
    let fix = base.join("fixtures");
    let cwd = base.join("repo");
    let out_dir = base.join("out");
    let golden = home.join("Games/STALKER-CoP-golden");

    for d in [
        &bin,
        &fix,
        &cwd,
        &out_dir,
        &home.join("openxray/bin/arm64/Debug"),
        &home.join("openxray/res/gamedata"),
        &home.join("Games/STALKER-CoP/resources"),
        &golden.join("reference"),
        &golden.join("_appdata_/savedgames"),
    ] {
        fs::create_dir_all(d).unwrap();
    }

    // Minimal valid 24-bit 64x48 BMP (accepted by fake `sips` as screenshot/ref).
    let w: u32 = 64;
    let h: u32 = 48;
    let stride = (w * 3).div_ceil(4) * 4;
    let size = 54 + stride * h;
    let mut bmp = Vec::with_capacity(size as usize);
    bmp.extend_from_slice(b"BM");
    bmp.extend_from_slice(&size.to_le_bytes());
    bmp.extend_from_slice(&0u32.to_le_bytes());
    bmp.extend_from_slice(&54u32.to_le_bytes());
    bmp.extend_from_slice(&40u32.to_le_bytes());
    bmp.extend_from_slice(&(w as i32).to_le_bytes());
    bmp.extend_from_slice(&(h as i32).to_le_bytes());
    bmp.extend_from_slice(&1u16.to_le_bytes());
    bmp.extend_from_slice(&24u16.to_le_bytes());
    bmp.extend_from_slice(&[0u8; 24]);
    for y in (0..h).rev() {
        let mut row = 0;
        for x in 0..w {
            bmp.extend_from_slice(&[((x + y) * 2) as u8, (y * 5) as u8, (x * 4) as u8]);
            row += 3;
        }
        while row < stride {
            bmp.push(0);
            row += 1;
        }
    }
    fs::write(fix.join("frame.bmp"), &bmp).unwrap();

    let scenes = [
        "golden_01_zaton_day",
        "golden_02_storm_rain",
        "golden_03_night_light",
        "golden_04_combat_efx",
        "golden_05_ui_pda",
    ];
    for s in scenes {
        fs::write(golden.join(format!("reference/{s}.jpg")), &bmp).unwrap();
        fs::write(golden.join(format!("_appdata_/savedgames/{s}.scop")), b"save").unwrap();
    }

    let exe = |path: &Path, body: &str| {
        fs::write(path, body).unwrap();
        fs::set_permissions(path, fs::Permissions::from_mode(0o755)).unwrap();
    };

    exe(
        &bin.join("sips"),
        "#!/bin/sh\n[ \"$1 $2 $3\" = \"-s format bmp\" ] && [ \"$5\" = --out ] || exit 9\ncp \"$4\" \"$6\"\n",
    );
    exe(&bin.join("caffeinate"), "#!/bin/sh\nexit 0\n");

    // Fake xr_3da: completes scene 1 and scene 2 cleanly (including SCENE_DONE),
    // then crashes silently (no log lines written after SCENE_DONE[1]) while
    // advancing/loading scene 3 (`golden_03_night_light`).
    exe(
        &home.join("openxray/bin/arm64/Debug/xr_3da"),
        r#"#!/bin/sh
G=
while [ $# -gt 0 ]; do
  case "$1" in
    -fsltx) G=$(dirname "$2"); shift ;;
  esac
  shift
done
L="$G/_appdata_/logs/openxray_test.log"
: > "$L"
for S in golden_01_zaton_day golden_02_storm_rain; do
  echo "[GOLDEN] SCENE_START $S mode=verify" >> "$L"
  echo "[GOLDEN] RSS_BEFORE $S rss_kb=100000" >> "$L"
  echo "[GOLDEN] FRAME_STATS $S frames=60 avg_fps=58.4 min_fps=49.2 max_fps=62.1 avg_ms=17.12 p95_ms=19.80" >> "$L"
  cp "$XR_FIX/frame.bmp" "$G/_appdata_/screenshots/$S.jpg"
  echo "[GOLDEN] SCREENSHOT $S $S.jpg" >> "$L"
  echo "[GOLDEN] RSS_AFTER $S rss_kb=101000" >> "$L"
  echo "[GOLDEN] SCENE_DONE $S" >> "$L"
done
# Crash during GoldenAdvance()/load of golden_03_night_light before any log line is flushed.
kill -ILL $$
"#,
    );

    // Fake ssh executes the remote script locally with macOS tool paths mapped to our stubs.
    exe(
        &bin.join("ssh"),
        r#"#!/usr/bin/python3
import os, subprocess, sys
cmd = sys.argv[-1]
fake_bin = os.environ["XR_FAKE_BIN"]
cmd = cmd.replace("/usr/bin/sips", os.path.join(fake_bin, "sips"))
cmd = cmd.replace("/usr/bin/caffeinate", os.path.join(fake_bin, "caffeinate"))
res = subprocess.run(["/bin/sh", "-c", cmd])
sys.exit(res.returncode)
"#,
    );
    exe(
        &bin.join("scp"),
        r#"#!/bin/sh
for a; do dest=$a; done
for a; do
  case "$a" in
    air13:*) cp "${a#air13:}" "$dest" || exit 1 ;;
  esac
done
"#,
    );

    let path = format!("{}:/usr/bin:/bin", bin.display());
    let out_dir_str = out_dir.display().to_string();
    let out = Command::new(env!("CARGO_BIN_EXE_xr-dev"))
        .args([
            "mac",
            "verify",
            "--single-process",
            "--timeout",
            "10",
            "--out-dir",
            &out_dir_str,
            "--json",
        ])
        .current_dir(&cwd)
        .env("PATH", &path)
        .env("HOME", &home)
        .env("XR_FAKE_BIN", &bin)
        .env("XR_FIX", &fix)
        .env_remove("XR_DEV_MAC_HOST")
        .output()
        .unwrap();

    assert_eq!(out.status.code(), Some(1));
    let report: serde_json::Value = serde_json::from_slice(&out.stdout).unwrap();
    let scenes_json = report["scenes"].as_array().unwrap();
    assert_eq!(scenes_json.len(), 5);

    // Scenes 0 and 1 completed SCENE_DONE cleanly and must not be blamed for the subsequent crash.
    for idx in [0, 1] {
        assert_eq!(
            scenes_json[idx]["pass"],
            true,
            "scene {} ({}) was falsely blamed: {:#}",
            idx,
            scenes[idx],
            scenes_json[idx]
        );
        assert_eq!(scenes_json[idx]["exit_code"], 0);
        assert_eq!(scenes_json[idx]["failed_checks"], serde_json::json!([]));
    }

    // Scene 2 (`golden_03_night_light`) crashed during transition/load and must fail with `crash`,
    // NOT be misclassified as `prereq_batch_aborted`.
    assert_eq!(scenes_json[2]["pass"], false);
    assert_eq!(scenes_json[2]["exit_code"], -4);
    assert_ne!(
        scenes_json[2]["failed_checks"],
        serde_json::json!(["prereq_batch_aborted"]),
        "crashing scene was mislabeled prereq_batch_aborted: {:#}",
        scenes_json[2]
    );
    assert!(
        scenes_json[2]["failed_checks"]
            .as_array()
            .unwrap()
            .contains(&serde_json::json!("crash")),
        "missing `crash` on scene 2: {:#}",
        scenes_json[2]
    );

    // Remaining scenes 3 and 4 never ran and must report `prereq_batch_aborted`.
    for idx in [3, 4] {
        assert_eq!(
            scenes_json[idx]["failed_checks"],
            serde_json::json!(["prereq_batch_aborted"]),
            "scene {}: {:#}",
            idx,
            scenes_json[idx]
        );
    }

    let _ = fs::remove_dir_all(&base);
}
