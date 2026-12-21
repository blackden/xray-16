//! `xr-dev build <preset>`: configure (when needed) + build a CMake preset.

use std::io;
use std::path::{Path, PathBuf};

use crate::cli::{BuildArgs, BuildOpts};
use crate::diag;
use crate::presets::{self, PRESETS_FILE, ResolvedPreset};
use crate::report::{EXIT_FAILURE, EXIT_USAGE, Report};
use crate::runner::{LogSession, child_lines};
use crate::util::find_presets_root;

/// What will be executed, computed without touching the system (unit-testable).
#[derive(Debug, PartialEq, Eq)]
pub struct BuildPlan {
    pub binary_dir: PathBuf,
    /// Extra environment for every step (e.g. shared `CCACHE_DIR` on Linux).
    pub env: Vec<(String, String)>,
    pub steps: Vec<Vec<String>>,
}

pub fn plan(
    preset: &ResolvedPreset,
    opts: &BuildOpts,
    configure: bool,
    env: &dyn Fn(&str) -> Option<String>,
) -> BuildPlan {
    let mut extra_env = Vec::new();
    let ccache_unset = env("CCACHE_DIR").is_none_or(|v| v.is_empty());
    if preset.name.starts_with("linux-")
        && ccache_unset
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
    if let Some(j) = opts.jobs {
        build.extend(argv(&["--parallel", &j.to_string()]));
    }
    steps.push(build);
    BuildPlan {
        binary_dir: preset.binary_dir.clone(),
        env: extra_env,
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
    if let Some(j) = args.opts.jobs {
        report.set("jobs", j);
    }
    for (k, v) in &plan.env {
        report.set(&k.to_lowercase(), v.as_str());
    }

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
mod tests {
    use super::*;
    use crate::report::EXIT_USAGE;
    use std::fs;

    fn preset(name: &str) -> ResolvedPreset {
        ResolvedPreset {
            name: name.into(),
            binary_dir: PathBuf::from(format!("/src/build/{name}")),
            generator: Some("Ninja".into()),
        }
    }

    fn env_home(key: &str) -> Option<String> {
        (key == "HOME").then(|| "/home/u".to_string())
    }

    #[test]
    fn linux_plan_sets_shared_ccache_and_flags() {
        let opts = BuildOpts {
            target: Some("xrCore".into()),
            jobs: Some(2),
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
