//! `xr-dev hal fuzz`: build `linux-fuzzer` and run libFuzzer parser harnesses on `hal9000`.

use std::path::Path;

use serde_json::{Map, Value, json};

use crate::air15::{EXIT_PREREQ, PRESET_MARKER, REMOTE_SRC, execute, sections};
use crate::cli::HalFuzzArgs;
use crate::diag;
use crate::hal::{DEFAULT_HAL_JOBS, remote_build_dir};
use crate::presets;
use crate::report::{EXIT_FAILURE, EXIT_USAGE, Report};
use crate::runner::child_lines;
use crate::util::{find_presets_root, sh_quote};

pub const FUZZ_PRESET: &str = "linux-fuzzer";
pub const FUZZ_TARGETS: [&str; 4] = [
    "fuzz_inifile",
    "fuzz_xml_encoding",
    "fuzz_level_node",
    "fuzz_vfs_header",
];
const PATH_EXPORT: &str = r#"export PATH="/usr/local/bin:$PATH""#;

pub fn corpus_subdir(target: &str) -> Option<&'static str> {
    match target {
        "fuzz_inifile" => Some("inifile"),
        "fuzz_xml_encoding" => Some("xml_encoding"),
        "fuzz_level_node" => Some("level_node"),
        "fuzz_vfs_header" => Some("vfs_header"),
        _ => None,
    }
}

pub fn resolve_targets(target: &str) -> Result<Vec<&'static str>, String> {
    if target == "all" {
        return Ok(FUZZ_TARGETS.to_vec());
    }
    FUZZ_TARGETS
        .iter()
        .copied()
        .find(|&t| t == target)
        .map(|t| vec![t])
        .ok_or_else(|| {
            format!(
                "unknown fuzz target '{target}' (expected 'all' or one of: {})",
                FUZZ_TARGETS.join(", ")
            )
        })
}

pub fn fuzz_script(targets: &[&str], seconds: u32, env: &[(String, String)]) -> String {
    let dir = remote_build_dir(FUZZ_PRESET);
    let preset_q = sh_quote(FUZZ_PRESET);
    let exports: String = env
        .iter()
        .map(|(k, w)| format!("export {k}={w}\n"))
        .collect();
    let build_target = if targets.len() == 1 {
        sh_quote(targets[0])
    } else {
        sh_quote("fuzz_targets")
    };

    let mut target_steps = String::new();
    for &t in targets {
        let subdir = corpus_subdir(t).unwrap_or(t);
        let tq = sh_quote(t);
        let sq = sh_quote(subdir);
        target_steps.push_str(&format!(
            r#"BIN="$B/tests/fuzz/{t}"
CORPUS="{REMOTE_SRC}/tests/fuzz/seed_corpus/{subdir}"
ART="$B/artifacts/{t}"
WORK_CORPUS="$B/corpus/{t}"
[ -x "$BIN" ] || {{ echo "xr-dev: missing fuzz binary $BIN" >&2; exit {EXIT_PREREQ}; }}
[ -d "$CORPUS" ] || {{ echo "xr-dev: missing seed corpus $CORPUS" >&2; exit {EXIT_PREREQ}; }}
mkdir -p "$ART" "$WORK_CORPUS"
find "$ART" -maxdepth 1 -type f -delete || true
echo @@fuzz_start:{t}
"$BIN" -max_total_time={seconds} -artifact_prefix="$ART/" "$WORK_CORPUS/" "$CORPUS/"
rc=$?
echo @@fuzz_rc:{t}
echo "$rc"
echo @@fuzz_artifacts:{t}
(cd "$ART" && ls -1 2>/dev/null) || true
if [ "$rc" -ne 0 ]; then overall_fail=1; fi
"#
        ));
        let _ = (tq, sq);
    }

    format!(
        r#"{PATH_EXPORT}
[ -f "{REMOTE_SRC}/CMakePresets.json" ] || {{ echo 'xr-dev: ~/openxray/CMakePresets.json missing (run xr-dev hal sync first)' >&2; exit {EXIT_PREREQ}; }}
command -v cmake >/dev/null 2>&1 || {{ echo 'xr-dev: cmake not found on the Linux runner' >&2; exit {EXIT_PREREQ}; }}
{exports}B="{dir}"
mkdir -p "$B" && cd "{REMOTE_SRC}" || exit {EXIT_PREREQ}
configure= fresh=
if [ ! -f "$B/CMakeCache.txt" ]; then
  configure=1
elif [ "$(cat "$B/{PRESET_MARKER}" 2>/dev/null)" != {preset_q} ]; then
  configure=1; fresh=--fresh; echo "xr-dev: preset marker mismatch, reconfiguring $B with --fresh"
elif [ "{REMOTE_SRC}/CMakePresets.json" -nt "$B/CMakeCache.txt" ]; then
  configure=1
fi
echo @@build
if [ -n "$configure" ]; then
  cmake -S "{REMOTE_SRC}" -B "$B" $fresh --preset {preset_q} || exit 1
  printf '%s\n' {preset_q} > "$B/{PRESET_MARKER}"
  touch "$B/CMakeCache.txt"
fi
cmake --build "$B" --target {build_target} --parallel {DEFAULT_HAL_JOBS} || exit 1
export ASAN_OPTIONS=detect_leaks=1:halt_on_error=1:abort_on_error=0:detect_stack_use_after_return=1:strict_string_checks=1
export UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1
export LSAN_OPTIONS=report_objects=1
overall_fail=0
{target_steps}echo @@end
exit "$overall_fail""#
    )
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct FuzzTargetResult {
    pub target: String,
    pub pass: bool,
    pub exit_code: Option<i32>,
    pub runs: Option<u64>,
    pub execs_per_sec: Option<u64>,
    pub artifacts: Vec<String>,
}

fn parse_libfuzzer_stats(lines: &[String]) -> (Option<u64>, Option<u64>) {
    let mut runs: Option<u64> = None;
    let mut execs_per_sec: Option<u64> = None;
    for line in lines {
        let t = line.trim();
        if let Some(rest) = t.strip_prefix("stat::number_of_executed_units:") {
            if let Ok(v) = rest.trim().parse::<u64>() {
                runs = Some(v);
            }
        } else if let Some(rest) = t.strip_prefix("stat::average_exec_per_sec:") {
            if let Ok(v) = rest.trim().parse::<u64>() {
                execs_per_sec = Some(v);
            }
        } else if t.starts_with('#') && t.contains("DONE") {
            if let Some(num_part) = t.strip_prefix('#').and_then(|s| s.split_whitespace().next())
                && let Ok(v) = num_part.parse::<u64>()
                && runs.is_none()
            {
                runs = Some(v);
            }
            if let Some(idx) = t.find("exec/s:")
                && let Some(val_str) = t[idx + 7..].split_whitespace().next()
                && let Ok(v) = val_str.parse::<u64>()
                && execs_per_sec.is_none()
            {
                execs_per_sec = Some(v);
            }
        }
    }
    (runs, execs_per_sec)
}

pub fn parse_fuzz_output(log: &str, targets: &[&str]) -> Vec<FuzzTargetResult> {
    let s = sections(log);
    targets
        .iter()
        .map(|&t| {
            let run_lines = s.get(&format!("fuzz_start:{t}")).cloned().unwrap_or_default();
            let (runs, execs_per_sec) = parse_libfuzzer_stats(&run_lines);
            let exit_code = s
                .get(&format!("fuzz_rc:{t}"))
                .and_then(|v| v.first())
                .and_then(|l| l.trim().parse::<i32>().ok());
            let artifacts: Vec<String> = s
                .get(&format!("fuzz_artifacts:{t}"))
                .map(|v| {
                    v.iter()
                        .map(|l| l.trim().to_string())
                        .filter(|l| !l.is_empty())
                        .map(|name| format!("~/build/openxray-{FUZZ_PRESET}/artifacts/{t}/{name}"))
                        .collect()
                })
                .unwrap_or_default();
            let pass = exit_code == Some(0) && artifacts.is_empty();
            FuzzTargetResult {
                target: t.to_string(),
                pass,
                exit_code,
                runs,
                execs_per_sec,
                artifacts,
            }
        })
        .collect()
}

pub fn run_hal_fuzz(
    cwd: &Path,
    root: &Path,
    host: &str,
    label: &str,
    args: &HalFuzzArgs,
    env: &dyn Fn(&str) -> Option<String>,
) -> Report {
    let targets = match resolve_targets(&args.target) {
        Ok(t) => t,
        Err(msg) => {
            let mut r = Report::usage(label, msg);
            r.set("host", host);
            r.set("target", args.target.as_str());
            return r;
        }
    };
    if args.seconds == 0 || args.seconds > 3600 {
        let mut r = Report::usage(
            label,
            format!("invalid --seconds '{}' (must be 1..=3600)", args.seconds),
        );
        r.set("host", host);
        return r;
    }

    let remote_env = match find_presets_root(cwd)
        .map(|p_root| presets::load(&p_root, FUZZ_PRESET, env))
        .transpose()
    {
        Ok(resolved) => resolved
            .map(|p| p.sh_environment(REMOTE_SRC))
            .unwrap_or_default(),
        Err(e) => {
            let mut r = Report::usage(label, e.to_string());
            r.set("host", host);
            r.set("preset", FUZZ_PRESET);
            return r;
        }
    };

    let script = fuzz_script(&targets, args.seconds, &remote_env);
    let (mut r, text) = execute(root, host, label, &script);
    r.set("preset", FUZZ_PRESET);
    r.set("target", args.target.as_str());
    r.set("seconds", args.seconds);

    if r.exit_code == EXIT_USAGE {
        return r;
    }

    let results = parse_fuzz_output(&text, &targets);
    let any_started = results.iter().any(|res| res.exit_code.is_some());
    if !any_started {
        let child: Vec<&str> = child_lines(&text).collect();
        let summary = diag::extract(&child.join("\n"), true);
        if summary.error_count > 0 {
            r.diag = Some(summary);
            r.output.clear();
        }
        return r;
    }

    let rows: Vec<Value> = results
        .iter()
        .map(|res| {
            let mut m = Map::new();
            m.insert("target".into(), json!(res.target));
            m.insert("pass".into(), json!(res.pass));
            m.insert("exit_code".into(), json!(res.exit_code));
            m.insert("runs".into(), json!(res.runs));
            m.insert("execs_per_sec".into(), json!(res.execs_per_sec));
            m.insert("artifacts".into(), json!(res.artifacts));
            Value::Object(m)
        })
        .collect();
    r.set("results", rows);

    let failed: Vec<&str> = results
        .iter()
        .filter(|res| !res.pass)
        .map(|res| res.target.as_str())
        .collect();
    if !failed.is_empty() {
        r.fail(
            EXIT_FAILURE,
            format!("fuzzing failed for: {}", failed.join(", ")),
        );
    }
    r
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::process::Command;

    #[test]
    fn resolves_all_and_single_targets() {
        assert_eq!(resolve_targets("all").unwrap(), FUZZ_TARGETS);
        assert_eq!(resolve_targets("fuzz_inifile").unwrap(), ["fuzz_inifile"]);
        assert_eq!(
            resolve_targets("fuzz_xml_encoding").unwrap(),
            ["fuzz_xml_encoding"]
        );
        assert_eq!(
            resolve_targets("fuzz_level_node").unwrap(),
            ["fuzz_level_node"]
        );
        assert_eq!(
            resolve_targets("fuzz_vfs_header").unwrap(),
            ["fuzz_vfs_header"]
        );
        assert!(resolve_targets("fuzz_nope").is_err());
    }

    #[test]
    fn fuzz_script_uses_expected_binary_paths_and_sanitizers() {
        let s = fuzz_script(&FUZZ_TARGETS, 45, &[]);
        assert!(s.starts_with(PATH_EXPORT));
        assert!(s.contains(r#"B="$HOME/build/openxray-linux-fuzzer""#));
        assert!(s.contains("--preset linux-fuzzer"));
        assert!(s.contains("--target fuzz_targets"));
        assert!(s.contains(r#"BIN="$B/tests/fuzz/fuzz_inifile""#));
        assert!(s.contains(r#"CORPUS="$HOME/openxray/tests/fuzz/seed_corpus/inifile""#));
        assert!(s.contains(r#"-max_total_time=45 -artifact_prefix="$ART/" "$WORK_CORPUS/" "$CORPUS/""#));
        assert!(s.contains("ASAN_OPTIONS=detect_leaks=1:halt_on_error=1"));
        assert!(s.contains("UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1"));

        let single = fuzz_script(&["fuzz_level_node"], 30, &[]);
        assert!(single.contains("--target fuzz_level_node"));
        assert!(single.contains(r#"CORPUS="$HOME/openxray/tests/fuzz/seed_corpus/level_node""#));

        let ok = Command::new("sh").args(["-n", "-c", &s]).status().unwrap();
        assert!(ok.success(), "sh -n rejected:\n{s}");
    }

    #[test]
    fn parse_fuzz_output_handles_success_and_crashes() {
        let log = "\
@@build\n\
[1/1] Linking CXX executable tests/fuzz/fuzz_inifile\n\
@@fuzz_start:fuzz_inifile\n\
#12000\tDONE   cov: 84 ft: 210 corp: 19/512b lim: 4096 exec/s: 4000 rss: 32Mb\n\
stat::number_of_executed_units: 12000\n\
stat::average_exec_per_sec:     4000\n\
@@fuzz_rc:fuzz_inifile\n\
0\n\
@@fuzz_artifacts:fuzz_inifile\n\
@@fuzz_start:fuzz_vfs_header\n\
#512\tDONE   cov: 12 ft: 19 corp: 4/96b lim: 4096 exec/s: 512 rss: 28Mb\n\
@@fuzz_rc:fuzz_vfs_header\n\
77\n\
@@fuzz_artifacts:fuzz_vfs_header\n\
crash-deadbeef\n\
@@end\n";
        let res = parse_fuzz_output(log, &["fuzz_inifile", "fuzz_vfs_header"]);
        assert_eq!(res.len(), 2);
        assert!(res[0].pass);
        assert_eq!(res[0].exit_code, Some(0));
        assert_eq!(res[0].runs, Some(12000));
        assert_eq!(res[0].execs_per_sec, Some(4000));
        assert!(res[0].artifacts.is_empty());

        assert!(!res[1].pass);
        assert_eq!(res[1].exit_code, Some(77));
        assert_eq!(res[1].runs, Some(512));
        assert_eq!(res[1].execs_per_sec, Some(512));
        assert_eq!(
            res[1].artifacts,
            vec!["~/build/openxray-linux-fuzzer/artifacts/fuzz_vfs_header/crash-deadbeef"]
        );
    }
}
