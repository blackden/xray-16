//! `xr-dev build <preset>`: configure (when needed) + build a CMake preset.

use std::io;
use std::path::{Path, PathBuf};

use crate::cli::{BuildArgs, BuildOpts, JobsArg};
use crate::diag;
use crate::presets::{self, PRESETS_FILE, ResolvedPreset};
use crate::report::{EXIT_FAILURE, EXIT_USAGE, Report};
use crate::runner::{LogSession, child_lines};
use crate::util::find_presets_root;

/// Parallelism for `linux-*` presets when `--jobs` is omitted: forge has
/// 4 vCPU / 7.6 GiB, and Ninja's default (nproc + 2 = 6) runs out of memory
/// with parallel worktree builds. Override with `XR_DEV_JOBS` or `--jobs`.
pub const LINUX_DEFAULT_JOBS: u32 = 2;
pub const JOBS_ENV: &str = "XR_DEV_JOBS";

/// What will be executed, computed without touching the system (unit-testable).
#[derive(Debug, PartialEq, Eq)]
pub struct BuildPlan {
    pub binary_dir: PathBuf,
    /// Extra environment for every step: the preset's `environment`
    /// (e.g. `CCACHE_SLOPPINESS`), the Linux `CCACHE_DIR` fallback, and any
    /// dynamic `MAKEFLAGS` jobserver FIFO attachment.
    pub env: Vec<(String, String)>,
    /// Effective `--parallel` value, if any.
    pub jobs: Option<u32>,
    /// Active jobserver FIFO path (or `"inherited"` when `MAKEFLAGS` already
    /// carries `--jobserver-auth=`), when `--parallel` is omitted in `auto` mode.
    pub jobserver_fifo: Option<String>,
    pub steps: Vec<Vec<String>>,
}

/// Parse `ninja --version` output (e.g. `"1.12.1"`, `"1.10.2.git"`) into `(major, minor)`.
pub fn parse_ninja_version(raw: &str) -> Option<(u32, u32)> {
    let trimmed = raw.trim();
    let mut parts = trimmed.split('.');
    let maj_str: String = parts
        .next()?
        .chars()
        .take_while(|c| c.is_ascii_digit())
        .collect();
    let min_str: String = parts
        .next()?
        .chars()
        .take_while(|c| c.is_ascii_digit())
        .collect();
    let maj = maj_str.parse::<u32>().ok()?;
    let min = min_str.parse::<u32>().ok()?;
    Some((maj, min))
}

/// Probe the local `ninja --version` (returns `None` if Ninja is absent or unparsable).
pub fn probe_ninja_version() -> Option<(u32, u32)> {
    let out = std::process::Command::new("ninja")
        .arg("--version")
        .output()
        .ok()?;
    if !out.status.success() {
        return None;
    }
    parse_ninja_version(&String::from_utf8_lossy(&out.stdout))
}

fn ninja_supports_jobserver(ver: Option<(u32, u32)>) -> bool {
    ver.is_some_and(|(maj, min)| maj > 1 || (maj == 1 && min >= 12))
}

fn is_fifo_path(p: &Path) -> bool {
    #[cfg(unix)]
    {
        use std::os::unix::fs::FileTypeExt;
        std::fs::symlink_metadata(p).is_ok_and(|m| m.file_type().is_fifo())
    }
    #[cfg(not(unix))]
    {
        p.exists()
    }
}

/// Probe for a `node-ctl` jobserver FIFO using ONLY the injected `env` closure
/// so unit tests remain isolated from the host's `$HOME`.
pub fn probe_jobserver_fifo(env: &dyn Fn(&str) -> Option<String>) -> Option<PathBuf> {
    let mut candidates = Vec::new();
    for key in ["NODE_CTL_JOBSERVER_FIFO", "XR_DEV_JOBSERVER_FIFO"] {
        if let Some(p) = env(key).filter(|v| !v.trim().is_empty()) {
            candidates.push(PathBuf::from(p.trim()));
        }
    }
    if let Some(xdg) = env("XDG_STATE_HOME").filter(|v| !v.trim().is_empty()) {
        candidates.push(PathBuf::from(xdg.trim()).join("node-ctl/jobserver.fifo"));
    } else if let Some(home) = env("HOME").filter(|v| !v.trim().is_empty()) {
        candidates.push(PathBuf::from(home.trim()).join(".local/state/node-ctl/jobserver.fifo"));
    }
    candidates.into_iter().find(|p| is_fifo_path(p))
}

/// `--jobs` wins; on `linux-*` presets fall back to a valid `XR_DEV_JOBS`
/// (1..=64), then [`LINUX_DEFAULT_JOBS`]. Other presets keep the CMake default.
pub fn effective_jobs(
    preset: &str,
    explicit: Option<JobsArg>,
    env: &dyn Fn(&str) -> Option<String>,
) -> Option<u32> {
    match explicit {
        Some(JobsArg::Fixed(j)) => Some(j),
        Some(JobsArg::Auto) | None => preset.starts_with("linux-").then(|| {
            env(JOBS_ENV)
                .and_then(|v| v.trim().parse::<u32>().ok())
                .filter(|j| (1..=64).contains(j))
                .unwrap_or(LINUX_DEFAULT_JOBS)
        }),
    }
}

pub fn plan(
    preset: &ResolvedPreset,
    opts: &BuildOpts,
    configure: bool,
    env: &dyn Fn(&str) -> Option<String>,
) -> BuildPlan {
    plan_with(preset, opts, configure, env, probe_ninja_version())
}

pub fn plan_with(
    preset: &ResolvedPreset,
    opts: &BuildOpts,
    configure: bool,
    env: &dyn Fn(&str) -> Option<String>,
    ninja_version: Option<(u32, u32)>,
) -> BuildPlan {
    let is_set = |k: &str| env(k).is_some_and(|v| !v.is_empty());
    // `cmake --build <dir>` does not apply preset environments, so pass them
    // ourselves. A variable already set in the caller's environment wins.
    let mut extra_env: Vec<(String, String)> = preset
        .environment
        .iter()
        .filter(|(k, _)| !is_set(k))
        .cloned()
        .collect();
    let ccache_from_preset = preset.environment.iter().any(|(k, _)| k == "CCACHE_DIR");
    if preset.name.starts_with("linux-")
        && !is_set("CCACHE_DIR")
        && !ccache_from_preset
        && let Some(home) = env("HOME").filter(|h| !h.is_empty())
    {
        extra_env.push(("CCACHE_DIR".to_string(), format!("{home}/.cache/ccache")));
    }

    let bin = preset.binary_dir.to_string_lossy().into_owned();
    let mut steps = Vec::new();
    if configure {
        steps.push(argv(&["cmake", "--preset", &preset.name]));
    }
    let mut build = argv(&["cmake", "--build", &bin]);
    if let Some(t) = &opts.target {
        build.extend(argv(&["--target", t]));
    }

    let mut jobs = None;
    let mut jobserver_fifo = None;
    let uses_ninja = preset
        .generator
        .as_deref()
        .is_none_or(|g| g.contains("Ninja"));

    match opts.jobs {
        Some(JobsArg::Fixed(j)) => {
            jobs = Some(j);
        }
        Some(JobsArg::Auto) | None => {
            let existing_makeflags = env("MAKEFLAGS").unwrap_or_default();
            let has_makeflags_auth = existing_makeflags.contains("--jobserver-auth=");
            let ninja_ok = !uses_ninja || ninja_supports_jobserver(ninja_version);
            if ninja_ok && has_makeflags_auth {
                let fifo_label = existing_makeflags
                    .split_whitespace()
                    .find_map(|tok| tok.strip_prefix("--jobserver-auth=fifo:"))
                    .unwrap_or("inherited")
                    .to_string();
                jobserver_fifo = Some(fifo_label);
            } else if ninja_ok && let Some(fifo) = probe_jobserver_fifo(env) {
                let fifo_str = fifo.to_string_lossy().into_owned();
                let auth_flag = format!("--jobserver-auth=fifo:{fifo_str}");
                let new_makeflags = if existing_makeflags.trim().is_empty() {
                    auth_flag
                } else {
                    format!("{} {auth_flag}", existing_makeflags.trim())
                };
                extra_env.push(("MAKEFLAGS".to_string(), new_makeflags));
                jobserver_fifo = Some(fifo_str);
            } else {
                jobs = effective_jobs(&preset.name, opts.jobs, env);
            }
        }
    }

    if let Some(j) = jobs {
        build.extend(argv(&["--parallel", &j.to_string()]));
    }
    steps.push(build);
    BuildPlan {
        binary_dir: preset.binary_dir.clone(),
        env: extra_env,
        jobs,
        jobserver_fifo,
        steps,
    }
}

/// Configure when there is no cache yet, or `CMakePresets.json` changed after it.
/// Otherwise `cmake --build` re-runs configure itself when CMakeLists change.
pub fn needs_configure(source_dir: &Path, binary_dir: &Path) -> bool {
    let mtime = |p: &Path| std::fs::metadata(p).and_then(|m| m.modified()).ok();
    match (
        mtime(&binary_dir.join("CMakeCache.txt")),
        mtime(&source_dir.join(PRESETS_FILE)),
    ) {
        (Some(cache), Some(presets)) => presets > cache,
        (Some(_), None) => false,
        (None, _) => true,
    }
}

pub fn run(cwd: &Path, args: &BuildArgs, env: &dyn Fn(&str) -> Option<String>) -> Report {
    let command = "build";
    let Some(root) = find_presets_root(cwd) else {
        return Report::usage(
            command,
            format!(
                "{PRESETS_FILE} not found in {} or any parent directory",
                cwd.display()
            ),
        );
    };
    let preset = match presets::load(&root, &args.preset, env) {
        Ok(p) => p,
        Err(e) => {
            let mut r = Report::usage(command, e.to_string());
            r.set("preset", args.preset.as_str());
            return r;
        }
    };

    let configure = needs_configure(&root, &preset.binary_dir);
    let plan = plan(&preset, &args.opts, configure, env);

    let mut report = Report::new(command);
    report.set("preset", preset.name.as_str());
    report.set("binary_dir", plan.binary_dir.to_string_lossy().as_ref());
    report.set("configured", configure);
    if let Some(t) = &args.opts.target {
        report.set("target", t.as_str());
    }
    if let Some(j) = plan.jobs {
        report.set("jobs", j);
    } else if let Some(fifo) = &plan.jobserver_fifo {
        report.set("jobs", "auto");
        report.set("jobserver_fifo", fifo.as_str());
    }
    let env_map: serde_json::Map<String, serde_json::Value> = plan
        .env
        .iter()
        .map(|(k, v)| (k.clone(), v.as_str().into()))
        .collect();
    report.set("environment", env_map);

    let log = match LogSession::create(&root, &format!("build-{}", preset.name)) {
        Ok(l) => l,
        Err(e) => {
            report.fail(
                EXIT_USAGE,
                format!("cannot create log under {}: {e}", root.display()),
            );
            return report;
        }
    };
    report.log_path = Some(log.path.clone());

    for step in &plan.steps {
        match log.run(&root, step, &plan.env) {
            Ok(status) if status.success() => {}
            Ok(status) => {
                let stage = if step.get(1).is_some_and(|a| a == "--build") {
                    "build"
                } else {
                    "configure"
                };
                let code = status.code().map_or("signal".into(), |c| c.to_string());
                report.fail(EXIT_FAILURE, format!("{stage} failed (cmake exit {code})"));
                break;
            }
            Err(e) if e.kind() == io::ErrorKind::NotFound => {
                report.fail(EXIT_USAGE, "cmake not found in PATH (missing prerequisite)");
                break;
            }
            Err(e) => {
                report.fail(EXIT_FAILURE, format!("failed to start cmake: {e}"));
                break;
            }
        }
    }
    let text = log.read();
    let child: Vec<&str> = child_lines(&text).collect();
    let mut summary = diag::extract(&child.join("\n"), args.opts.errors_only);
    summary.relativize(&root);
    if !report.ok && summary.error_count == 0 {
        // No parsable diagnostic: give the last lines instead of nothing.
        let from = child.len().saturating_sub(FAILURE_TAIL);
        report.output = child[from..].iter().map(|s| s.to_string()).collect();
    }
    report.diag = Some(summary);
    report
}

const FAILURE_TAIL: usize = 10;

fn argv(parts: &[&str]) -> Vec<String> {
    parts.iter().map(|s| s.to_string()).collect()
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use crate::report::EXIT_USAGE;
    use std::fs;

    fn preset(name: &str) -> ResolvedPreset {
        ResolvedPreset {
            name: name.into(),
            binary_dir: PathBuf::from(format!("/src/build/{name}")),
            generator: Some("Ninja".into()),
            environment: vec![],
            environment_raw: vec![],
        }
    }

    /// Same shape as the repo's CMakePresets.json (base -> linux-base -> leaf).
    pub(crate) const PRESETS_FIXTURE: &str = r#"{
      "version": 4,
      "configurePresets": [
        { "name": "base", "hidden": true, "generator": "Ninja",
          "binaryDir": "${sourceDir}/build/${presetName}",
          "environment": { "CCACHE_SLOPPINESS": "pch_defines,time_macros,include_file_mtime,include_file_ctime" } },
        { "name": "linux-base", "hidden": true, "inherits": "base",
          "environment": { "CCACHE_DIR": "$env{HOME}/.cache/ccache" } },
        { "name": "macos-base", "hidden": true, "inherits": "base" },
        { "name": "linux-headless-debug", "inherits": "linux-base" },
        { "name": "macos-arm64-debug", "inherits": "macos-base" }
      ]
    }"#;

    #[test]
    fn preset_environment_reaches_build_step() {
        let p = presets::resolve(
            PRESETS_FIXTURE,
            Path::new("/src"),
            "linux-headless-debug",
            &env_home,
        )
        .unwrap();
        let plan = plan(&p, &BuildOpts::default(), false, &env_home);
        assert_eq!(
            plan.env,
            vec![
                (
                    "CCACHE_DIR".to_string(),
                    "/home/u/.cache/ccache".to_string()
                ),
                (
                    "CCACHE_SLOPPINESS".to_string(),
                    "pch_defines,time_macros,include_file_mtime,include_file_ctime".to_string()
                ),
            ]
        );
        assert_eq!(plan.steps.last().unwrap()[1], "--build");

        // A value the caller already exported is left alone.
        let env = |k: &str| match k {
            "HOME" => Some("/home/u".to_string()),
            "CCACHE_SLOPPINESS" => Some("mine".to_string()),
            _ => None,
        };
        let plan = super::plan(&p, &BuildOpts::default(), false, &env);
        assert!(plan.env.iter().all(|(k, _)| k != "CCACHE_SLOPPINESS"));
    }

    #[test]
    fn linux_jobs_default_to_2_with_env_and_flag_overrides() {
        let none = |_: &str| None;
        assert_eq!(effective_jobs("linux-headless-debug", None, &none), Some(2));
        assert_eq!(
            effective_jobs("linux-headless-debug", Some(JobsArg::Auto), &none),
            Some(2)
        );
        assert_eq!(
            effective_jobs("linux-release", Some(JobsArg::Fixed(8)), &none),
            Some(8)
        );
        let jobs_env = |v: &'static str| move |k: &str| (k == JOBS_ENV).then(|| v.to_string());
        assert_eq!(
            effective_jobs("linux-release", None, &jobs_env("3")),
            Some(3)
        );
        assert_eq!(
            effective_jobs("linux-release", Some(JobsArg::Fixed(1)), &jobs_env("3")),
            Some(1)
        );
        for bad in ["0", "65", "abc", ""] {
            assert_eq!(
                effective_jobs("linux-release", None, &jobs_env(bad)),
                Some(2),
                "{bad}"
            );
        }
        assert_eq!(
            effective_jobs("macos-arm64-debug", None, &jobs_env("3")),
            None
        );

        let p = plan(
            &preset("linux-asan-ubsan"),
            &BuildOpts::default(),
            false,
            &none,
        );
        assert_eq!(
            p.steps,
            vec![argv(&[
                "cmake",
                "--build",
                "/src/build/linux-asan-ubsan",
                "--parallel",
                "2"
            ])]
        );
        assert_eq!(p.jobs, Some(2));
        assert_eq!(p.jobserver_fifo, None);
    }

    #[test]
    fn parse_ninja_version_handles_release_and_suffixes() {
        assert_eq!(parse_ninja_version("1.12.1\n"), Some((1, 12)));
        assert_eq!(parse_ninja_version("1.12"), Some((1, 12)));
        assert_eq!(parse_ninja_version("1.10.2.git"), Some((1, 10)));
        assert_eq!(parse_ninja_version("2.0.0-rc1"), Some((2, 0)));
        assert_eq!(parse_ninja_version(""), None);
        assert!(ninja_supports_jobserver(Some((1, 12))));
        assert!(ninja_supports_jobserver(Some((2, 0))));
        assert!(!ninja_supports_jobserver(Some((1, 11))));
        assert!(!ninja_supports_jobserver(None));
    }

    #[cfg(unix)]
    #[test]
    fn auto_jobs_attaches_jobserver_fifo_only_when_ninja_ge_1_12() {
        let root = temp_root("fifo");
        let xdg = root.join("state");
        let fifo_dir = xdg.join("node-ctl");
        fs::create_dir_all(&fifo_dir).unwrap();
        let fifo = fifo_dir.join("jobserver.fifo");
        let status = std::process::Command::new("mkfifo")
            .arg(&fifo)
            .status()
            .unwrap();
        assert!(status.success());

        let env = |k: &str| match k {
            "XDG_STATE_HOME" => Some(xdg.to_string_lossy().into_owned()),
            "HOME" => Some("/home/u".to_string()),
            _ => None,
        };

        // Ninja 1.12.1 + FIFO -> omits --parallel and exports MAKEFLAGS.
        let p_ok = plan_with(
            &preset("linux-headless-debug"),
            &BuildOpts {
                jobs: Some(JobsArg::Auto),
                ..BuildOpts::default()
            },
            false,
            &env,
            Some((1, 12)),
        );
        assert_eq!(p_ok.jobs, None);
        assert_eq!(
            p_ok.jobserver_fifo.as_deref(),
            Some(fifo.to_string_lossy().as_ref())
        );
        assert_eq!(
            p_ok.steps,
            vec![argv(&["cmake", "--build", "/src/build/linux-headless-debug"])]
        );
        assert!(p_ok.env.iter().any(|(k, v)| {
            k == "MAKEFLAGS" && v == &format!("--jobserver-auth=fifo:{}", fifo.display())
        }));

        // Ninja 1.10.1 + FIFO -> falls back to --parallel 2 without MAKEFLAGS (no OOM).
        let p_old = plan_with(
            &preset("linux-headless-debug"),
            &BuildOpts::default(),
            false,
            &env,
            Some((1, 10)),
        );
        assert_eq!(p_old.jobs, Some(2));
        assert_eq!(p_old.jobserver_fifo, None);
        assert!(!p_old.env.iter().any(|(k, _)| k == "MAKEFLAGS"));
        assert_eq!(
            p_old.steps,
            vec![argv(&[
                "cmake",
                "--build",
                "/src/build/linux-headless-debug",
                "--parallel",
                "2"
            ])]
        );

        // Fixed(4) overrides FIFO even when Ninja 1.12 is present.
        let p_fixed = plan_with(
            &preset("linux-headless-debug"),
            &BuildOpts {
                jobs: Some(JobsArg::Fixed(4)),
                ..BuildOpts::default()
            },
            false,
            &env,
            Some((1, 12)),
        );
        assert_eq!(p_fixed.jobs, Some(4));
        assert_eq!(p_fixed.jobserver_fifo, None);
        assert!(!p_fixed.env.iter().any(|(k, _)| k == "MAKEFLAGS"));
        assert_eq!(
            p_fixed.steps,
            vec![argv(&[
                "cmake",
                "--build",
                "/src/build/linux-headless-debug",
                "--parallel",
                "4"
            ])]
        );

        // Caller MAKEFLAGS already containing --jobserver-auth= omits --parallel without duplicating.
        let env_inherited = |k: &str| match k {
            "MAKEFLAGS" => Some("--jobserver-auth=fifo:/run/hal-jobserver.fifo".to_string()),
            _ => None,
        };
        let p_inh = plan_with(
            &preset("linux-headless-debug"),
            &BuildOpts::default(),
            false,
            &env_inherited,
            Some((1, 12)),
        );
        assert_eq!(p_inh.jobs, None);
        assert_eq!(
            p_inh.jobserver_fifo.as_deref(),
            Some("/run/hal-jobserver.fifo")
        );
        assert!(!p_inh.env.iter().any(|(k, _)| k == "MAKEFLAGS"));

        fs::remove_dir_all(&root).unwrap();
    }

    fn env_home(key: &str) -> Option<String> {
        (key == "HOME").then(|| "/home/u".to_string())
    }

    #[test]
    fn linux_plan_sets_shared_ccache_and_flags() {
        let opts = BuildOpts {
            target: Some("xrCore".into()),
            jobs: Some(JobsArg::Fixed(2)),
            errors_only: true,
        };
        let p = plan(&preset("linux-headless-debug"), &opts, true, &env_home);
        assert_eq!(
            p.env,
            vec![(
                "CCACHE_DIR".to_string(),
                "/home/u/.cache/ccache".to_string()
            )]
        );
        assert_eq!(
            p.steps,
            vec![
                argv(&["cmake", "--preset", "linux-headless-debug"]),
                argv(&[
                    "cmake",
                    "--build",
                    "/src/build/linux-headless-debug",
                    "--target",
                    "xrCore",
                    "--parallel",
                    "2"
                ]),
            ]
        );
    }

    #[test]
    fn existing_ccache_dir_is_respected() {
        let env = |k: &str| match k {
            "HOME" => Some("/home/u".to_string()),
            "CCACHE_DIR" => Some("/shared/ccache".to_string()),
            _ => None,
        };
        let p = plan(&preset("linux-release"), &BuildOpts::default(), false, &env);
        assert!(p.env.is_empty());
    }

    #[test]
    fn macos_plan_has_no_ccache_override_and_no_parallel_by_default() {
        let p = plan(
            &preset("macos-arm64-debug"),
            &BuildOpts::default(),
            false,
            &env_home,
        );
        assert!(p.env.is_empty());
        assert_eq!(
            p.steps,
            vec![argv(&["cmake", "--build", "/src/build/macos-arm64-debug"])]
        );
    }

    fn temp_root(tag: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("xr-dev-build-{tag}-{}", std::process::id()));
        fs::create_dir_all(&d).unwrap();
        d
    }

    #[test]
    fn configure_needed_without_cache_or_after_presets_change() {
        let root = temp_root("cfg");
        let bin = root.join("build/x");
        fs::create_dir_all(&bin).unwrap();
        fs::write(root.join(PRESETS_FILE), "{}").unwrap();
        assert!(needs_configure(&root, &bin), "no CMakeCache.txt yet");

        let cache = bin.join("CMakeCache.txt");
        fs::write(&cache, "").unwrap();
        let old = std::time::SystemTime::now() - std::time::Duration::from_secs(60);
        fs::File::options()
            .write(true)
            .open(root.join(PRESETS_FILE))
            .unwrap()
            .set_modified(old)
            .unwrap();
        assert!(!needs_configure(&root, &bin), "cache newer than presets");

        fs::File::options()
            .write(true)
            .open(&cache)
            .unwrap()
            .set_modified(old - std::time::Duration::from_secs(60))
            .unwrap();
        assert!(
            needs_configure(&root, &bin),
            "presets edited after configure"
        );
        fs::remove_dir_all(&root).unwrap();
    }

    fn args(preset: &str) -> BuildArgs {
        BuildArgs {
            preset: preset.into(),
            opts: BuildOpts::default(),
        }
    }

    #[test]
    fn missing_presets_file_is_exit_2() {
        let root = temp_root("nofile");
        let r = run(&root, &args("linux-release"), &env_home);
        assert_eq!(r.exit_code, EXIT_USAGE);
        assert!(r.error.unwrap().contains("CMakePresets.json not found"));
        assert!(r.log_path.is_none(), "no log for usage errors");
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn unknown_or_hidden_preset_is_exit_2_before_running_cmake() {
        let root = temp_root("nopreset");
        fs::write(
            root.join(PRESETS_FILE),
            r#"{"version":6,"configurePresets":[
                {"name":"base","hidden":true,"binaryDir":"${sourceDir}/build/${presetName}"},
                {"name":"linux-release","inherits":"base"}]}"#,
        )
        .unwrap();
        let sub = root.join("src/xrCore");
        fs::create_dir_all(&sub).unwrap();

        let r = run(&sub, &args("linux-nope"), &env_home);
        assert_eq!(r.exit_code, EXIT_USAGE);
        let msg = r.error.unwrap();
        assert!(msg.contains("'linux-nope' not found"), "{msg}");
        assert!(msg.contains("linux-release"), "{msg}");

        let r = run(&sub, &args("base"), &env_home);
        assert_eq!(r.exit_code, EXIT_USAGE);
        assert!(!root.join(".xr-dev-logs").exists(), "nothing ran");
        fs::remove_dir_all(&root).unwrap();
    }
}
