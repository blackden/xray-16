//! `xr-dev hal …`: the remote Linux build & test runner (Owner & Tech Lead only).
//!
//! The target is an ssh host alias: `--host`, else `$XR_DEV_HAL_HOST`, else
//! `hal` (hal9000, WSL2, 12 threads). Remote calls reuse the hardened ssh of
//! the Mac bridge (`air15::ssh_argv` via `air15::execute`) and prepend
//! `/usr/local/bin` to PATH so its clang 19 symlinks win over Ubuntu's
//! `/usr/bin/clang`. Sources arrive through git (`sync` clones or fast-forwards
//! `~/openxray`); every preset builds in its own `~/build/openxray-<preset>`.
//! No Spotlight markers: on Linux `~/openxray` stays a clean git checkout.

use std::path::{Path, PathBuf};
use std::time::SystemTime;

use serde_json::{Map, Value, json};

use crate::air15::{
    self, EXIT_PREREQ, PRESET_MARKER, REMOTE_SRC, REPO_URL, execute, parse_df, parse_verify,
    process_list, scp_argv, sections,
};
use crate::cli::{
    BuildOpts, HalBuildArgs, HalCommand, HalDiffArgs, HalQaArgs, HalVerifyArgs, HalXrGoldenArgs,
    JobsArg, PakPackXrArgs, PakUnpackXrArgs, XrKindArg,
};
use crate::ctest::{self, CtestSummary};
use crate::diag;
use crate::diff::{self, PROBE_REL_PATH};
use crate::fuzz;
use crate::presets::{self, ResolvedPreset};
use crate::qa;
use crate::report::{EXIT_FAILURE, EXIT_USAGE, Report};
use crate::runner::{LOG_DIR, LogSession, child_lines};
use crate::util::{
    find_presets_root, find_repo_root, is_safe_host, is_safe_name, sh_quote, utc_timestamp,
};
use crate::verify::{
    self, FSGAME_LTX, GAME_LINKS, MAX_NEW_GL_ERRORS, MAX_QUIT_MS, Thresholds, VerifySuite,
    parse_resolution, parse_verify_renderer, remote_dir_word, start_server, suite_scene,
    user_golden_ltx,
};

/// Default ssh alias of the runner.
pub const DEFAULT_HAL_HOST: &str = "hal";
/// Overrides [`DEFAULT_HAL_HOST`] when `--host` is absent.
pub const HAL_HOST_ENV: &str = "XR_DEV_HAL_HOST";
/// `hal build` parallelism when `--jobs` is omitted (12-thread runner).
pub const DEFAULT_HAL_JOBS: u32 = 10;
pub const DEFAULT_HAL_VERIFY_PRESET: &str = "linux-release";
pub const DEFAULT_HAL_VERIFY_DIR: &str = "$HOME/.cache/xr-dev-verify";
pub const HAL_VERIFY_PRESETS: [&str; 6] = [
    "linux-release",
    "linux-asan-ubsan",
    "linux-stl-debug-asan",
    "linux-ubsan-opt",
    "linux-tsan",
    "linux-headless-debug",
];
const PATH_EXPORT: &str = r#"export PATH="/usr/local/bin:$PATH""#;
const FAILURE_TAIL: usize = 10;

pub fn parse_hal_verify_preset(s: &str) -> Result<String, String> {
    if is_safe_name(s) && HAL_VERIFY_PRESETS.contains(&s) {
        Ok(s.to_string())
    } else {
        Err(format!(
            "invalid --preset '{s}' (expected one of: {})",
            HAL_VERIFY_PRESETS.join(", ")
        ))
    }
}

pub fn hal_verify_config_subdir(preset: &str) -> &'static str {
    match preset {
        "linux-release" => "Release",
        "linux-asan-ubsan" => "AsanUbsan",
        "linux-stl-debug-asan" => "StlDebugAsan",
        "linux-ubsan-opt" => "UbsanOpt",
        "linux-tsan" => "Tsan",
        _ => "Debug",
    }
}

/// Host for `xr-dev hal`: `--host`, else non-empty `$XR_DEV_HAL_HOST`, else
/// `hal`. Not validated here: [`run`] rejects unsafe names before any ssh.
pub fn hal_host(flag: Option<&str>, env: &dyn Fn(&str) -> Option<String>) -> String {
    flag.map(str::to_string)
        .or_else(|| env(HAL_HOST_ENV).filter(|h| !h.is_empty()))
        .unwrap_or_else(|| DEFAULT_HAL_HOST.to_string())
}

/// `$HOME/build/openxray-<preset>`: a shell expression for the remote script.
/// `preset` must pass [`is_safe_name`] (no spaces, quotes or `/`).
pub fn remote_build_dir(preset: &str) -> String {
    debug_assert!(is_safe_name(preset), "unchecked preset '{preset}'");
    format!("$HOME/build/openxray-{preset}")
}

/// The same directory as reported to the user.
fn display_build_dir(preset: &str) -> String {
    format!("~/build/openxray-{preset}")
}

/// `--jobs`, else [`DEFAULT_HAL_JOBS`] fallback when FIFO/Ninja >= 1.12 is absent.
pub fn effective_jobs(opts: &BuildOpts) -> u32 {
    match opts.jobs {
        Some(JobsArg::Fixed(j)) => j,
        Some(JobsArg::Auto) | None => DEFAULT_HAL_JOBS,
    }
}

/// Clone `~/openxray` on first use, else fetch + checkout + fast-forward the
/// branch and update submodules. Any existing non-git `~/openxray` is a
/// missing prerequisite and is never touched. Nothing else is written into the
/// clone, so `git status` stays clean.
pub fn sync_script(branch: &str) -> String {
    let b = sh_quote(branch);
    let g = format!(r#"git -C "{REMOTE_SRC}""#);
    format!(
        r#"{PATH_EXPORT}
command -v git >/dev/null 2>&1 || {{ echo 'xr-dev: git not found on the Linux runner' >&2; exit {EXIT_PREREQ}; }}
if [ ! -d "{REMOTE_SRC}/.git" ]; then
  if [ -e "{REMOTE_SRC}" ] || [ -L "{REMOTE_SRC}" ]; then
    echo 'xr-dev: ~/openxray exists but is not a git clone; move it aside first' >&2; exit {EXIT_PREREQ}
  fi
  echo @@action; echo clone
  git clone --recurse-submodules -b {b} {REPO_URL} "{REMOTE_SRC}" || exit 1
else
  echo @@action; echo update
  {g} fetch origin && {g} checkout {b} && {g} pull --ff-only origin {b} && {g} submodule update --init --recursive || exit 1
fi
echo @@head; {g} rev-parse HEAD
echo @@end"#
    )
}

pub fn status_script() -> String {
    format!(
        r#"{PATH_EXPORT}
echo @@disk; df -Pk "$HOME"
echo @@nproc; nproc 2>/dev/null || echo unknown
echo @@build_dirs; if ls -d "$HOME"/build/openxray* >/dev/null 2>&1; then (cd "$HOME/build" && du -shc openxray* 2>/dev/null); else echo absent; fi
echo @@ccache; if [ -d "$HOME/.cache/ccache" ]; then du -sh "$HOME/.cache/ccache" | cut -f1; elif command -v ccache >/dev/null 2>&1; then ccache -s 2>/dev/null | grep -i '^ *cache size' | head -n 1; else echo absent; fi
echo @@procs; pgrep -lx 'ninja|clang|clang\+\+|xr_3da|ctest' || true
echo @@end"#
    )
}

/// `nproc`, disk, per-preset build dirs, ccache size and build/test processes.
pub fn parse_status(log: &str) -> Map<String, Value> {
    let s = sections(log);
    let section = |k: &str| s.get(k).cloned().unwrap_or_default();
    let first = |k: &str| {
        section(k)
            .into_iter()
            .map(|l| l.trim().to_string())
            .find(|l| !l.is_empty())
    };
    let mut m = parse_df(&section("disk"));

    m.insert(
        "nproc".into(),
        first("nproc")
            .and_then(|n| n.parse::<u64>().ok())
            .map_or(Value::Null, Value::from),
    );

    // `du -shc openxray*`: `<size>\t<name>` per dir, then `<size>\ttotal`.
    let mut dirs = Vec::new();
    let mut total = Value::Null;
    for line in section("build_dirs") {
        let mut f = line.split_whitespace();
        let (Some(size), Some(name)) = (f.next(), f.next()) else {
            continue;
        };
        if name == "total" {
            total = size.into();
        } else {
            dirs.push(json!({ "dir": format!("~/build/{name}"), "size": size }));
        }
    }
    m.insert("build_dirs".into(), dirs.into());
    m.insert("build_dir_size".into(), total);

    m.insert(
        "ccache_size".into(),
        match first("ccache") {
            None => Value::Null,
            Some(l) if l == "absent" => Value::Null,
            Some(l) => l.split_whitespace().collect::<Vec<_>>().join(" ").into(),
        },
    );
    m.insert("processes".into(), process_list(&section("procs")));
    m
}

/// POSIX sh snippet configuring a per-run ephemeral `TMPDIR`/`TMP`/`TEMP`
/// backed by `/dev/shm/node-ctl-$(id -u)/tmp-$$` (`0700`) when `/dev/shm` is
/// writable, `NODE_CTL_DISABLE_RAM_TMPDIR != 1`, and `/proc/meminfo`
/// `MemAvailable >= 3584 MiB` (`3670016 KiB`), falling back to `/var/tmp`.
/// Registers `EXIT`/`INT`/`TERM` `trap` cleanup without `rm -rf`.
pub(crate) fn ram_tmpdir_setup_sh() -> &'static str {
    r#"_xr_uid=$(id -u 2>/dev/null || echo 0)
_xr_shm_base="${XR_DEV_SHM_DIR:-/dev/shm}"
_xr_disk_base="${XR_DEV_DISK_TMP_DIR:-/var/tmp}"
_xr_meminfo="${XR_DEV_MEMINFO_PATH:-/proc/meminfo}"
_xr_mem_avail_kib=0
if [ -r "$_xr_meminfo" ]; then
  _xr_mem_avail_kib=$(awk '/^MemAvailable:/ {print $2; exit}' "$_xr_meminfo" 2>/dev/null || echo 0)
  _xr_mem_avail_kib=${_xr_mem_avail_kib%%[!0-9]*}
  _xr_mem_avail_kib=${_xr_mem_avail_kib:-0}
fi
_xr_tmp_base="$_xr_disk_base"
if [ "${NODE_CTL_DISABLE_RAM_TMPDIR:-0}" != "1" ] && [ -d "$_xr_shm_base" ] && [ -w "$_xr_shm_base" ] && [ "$_xr_mem_avail_kib" -ge 3670016 ] 2>/dev/null; then
  _xr_tmp_base="$_xr_shm_base"
fi
_xr_tmp_parent="$_xr_tmp_base/node-ctl-$_xr_uid"
if ! mkdir -p "$_xr_tmp_parent" 2>/dev/null || [ ! -w "$_xr_tmp_parent" ]; then
  _xr_tmp_parent="$_xr_disk_base/node-ctl-$_xr_uid"
  mkdir -p "$_xr_tmp_parent" 2>/dev/null || true
fi
chmod 700 "$_xr_tmp_parent" 2>/dev/null || true
XR_TMPDIR="$_xr_tmp_parent/tmp-$$"
if mkdir -m 700 -p "$XR_TMPDIR" 2>/dev/null; then
  chmod 700 "$XR_TMPDIR" 2>/dev/null || true
  export TMPDIR="$XR_TMPDIR" TMP="$XR_TMPDIR" TEMP="$XR_TMPDIR"
  _xr_cleanup_tmpdir() {
    [ -n "${XR_TMPDIR:-}" ] || return 0
    if command -v python3 >/dev/null 2>&1; then
      python3 -c 'import shutil,sys; shutil.rmtree(sys.argv[1], ignore_errors=True)' "$XR_TMPDIR" >/dev/null 2>&1 || true
    else
      rmdir "$XR_TMPDIR" >/dev/null 2>&1 || true
    fi
  }
  trap '_xr_cleanup_tmpdir' EXIT
  trap '_xr_cleanup_tmpdir; exit 130' INT
  trap '_xr_cleanup_tmpdir; exit 143' TERM
fi"#
}

/// POSIX sh snippet creating an ephemeral managed FIFO FD (`9<>`) under
/// `$XR_TMPDIR` (or `${TMPDIR:-/tmp}`) when `node-ctl` and `jobserver.fifo`
/// exist, so `node-ctl run` never observes immediate `stdin` EOF even when
/// local `ssh` was spawned with `Stdio::null()`. Cleaned up via `trap`
/// without `sleep` or `rm -rf`.
pub(crate) fn managed_stdin_fifo_setup_sh() -> &'static str {
    r#"_xr_stdin_fifo=""
_xr_close_stdin_fifo() {
  exec 9<&- 9>&- 2>/dev/null || true
  if [ -n "${_xr_stdin_fifo:-}" ]; then
    rm -f "$_xr_stdin_fifo" 2>/dev/null || true
  fi
}
_xr_cleanup_managed() {
  _xr_close_stdin_fifo
  if command -v _xr_cleanup_tmpdir >/dev/null 2>&1; then
    _xr_cleanup_tmpdir
  fi
}
if [ -x "$HOME/.local/bin/node-ctl" ] && [ -p "$HOME/.local/state/node-ctl/jobserver.fifo" ]; then
  _xr_stdin_dir="${XR_TMPDIR:-${TMPDIR:-/tmp}}"
  _xr_stdin_fifo="$_xr_stdin_dir/.xr-stdin-$$.fifo"
  if mkfifo -m 600 "$_xr_stdin_fifo" 2>/dev/null && exec 9<>"$_xr_stdin_fifo"; then
    export XR_NODE_CTL_STDIN_FIFO="$_xr_stdin_fifo"
    trap '_xr_cleanup_managed' EXIT
    trap '_xr_cleanup_managed; exit 130' INT
    trap '_xr_cleanup_managed; exit 143' TERM
  else
    _xr_stdin_fifo=""
  fi
fi"#
}

/// Remote configure (when needed) + build in `~/build/openxray-<preset>`.
///
/// `env` holds `(NAME, shell word)` pairs from the preset's `environment`
/// (see [`ResolvedPreset::sh_environment`]), exported before configure so
/// `cmake --build` sees them too. Configure runs when the cache is missing,
/// when `~/openxray/CMakePresets.json` is newer than it, or when the
/// `.xr-dev-preset` marker names another preset (then with `--fresh`).
pub fn build_script(preset: &str, opts: &BuildOpts, env: &[(String, String)]) -> String {
    let dir = remote_build_dir(preset);
    let preset = sh_quote(preset);
    let exports: String = env
        .iter()
        .map(|(k, w)| format!("export {k}={w}\n"))
        .collect();
    let mut base_build = r#"cmake --build "$B""#.to_string();
    if let Some(t) = &opts.target {
        base_build += &format!(" --target {}", sh_quote(t));
    }
    let fallback_jobs = effective_jobs(opts);
    let build_step = match opts.jobs {
        Some(JobsArg::Fixed(_)) => format!("{base_build} --parallel {fallback_jobs} || exit 1"),
        Some(JobsArg::Auto) | None => format!(
            r#"_xr_fifo="$HOME/.local/state/node-ctl/jobserver.fifo"
_xr_ninja_ok=0
if [ -p "$_xr_fifo" ] && command -v ninja >/dev/null 2>&1; then
  _xr_nv=$(ninja --version 2>/dev/null || echo 0.0)
  _xr_nmaj=${{_xr_nv%%.*}}
  _xr_nrest=${{_xr_nv#*.}}
  _xr_nmin=${{_xr_nrest%%.*}}
  _xr_nmaj=${{_xr_nmaj%%[!0-9]*}}
  _xr_nmin=${{_xr_nmin%%[!0-9]*}}
  if [ -n "$_xr_nmaj" ] && [ -n "$_xr_nmin" ] && {{ [ "$_xr_nmaj" -gt 1 ] || {{ [ "$_xr_nmaj" -eq 1 ] && [ "$_xr_nmin" -ge 12 ]; }}; }}; then
    _xr_ninja_ok=1
  fi
fi
if [ "$_xr_ninja_ok" -eq 1 ]; then
  export MAKEFLAGS="--jobserver-auth=fifo:$_xr_fifo"
  {base_build} -- -l 12 || exit 1
else
  {base_build} --parallel {fallback_jobs} || exit 1
fi"#
        ),
    };
    let tmpdir_setup = ram_tmpdir_setup_sh();
    format!(
        r#"{PATH_EXPORT}
{tmpdir_setup}
[ -f "{REMOTE_SRC}/CMakePresets.json" ] || {{ echo 'xr-dev: ~/openxray/CMakePresets.json missing (run xr-dev hal sync first)' >&2; exit {EXIT_PREREQ}; }}
command -v cmake >/dev/null 2>&1 || {{ echo 'xr-dev: cmake not found on the Linux runner' >&2; exit {EXIT_PREREQ}; }}
{exports}B="{dir}"
mkdir -p "$B" && cd "{REMOTE_SRC}" || exit {EXIT_PREREQ}
configure= fresh=
if [ ! -f "$B/CMakeCache.txt" ]; then
  configure=1
elif [ "$(cat "$B/{PRESET_MARKER}" 2>/dev/null)" != {preset} ]; then
  configure=1; fresh=--fresh; echo "xr-dev: preset marker mismatch, reconfiguring $B with --fresh"
elif [ "{REMOTE_SRC}/CMakePresets.json" -nt "$B/CMakeCache.txt" ]; then
  configure=1
fi
if [ -n "$configure" ]; then
  cmake -S "{REMOTE_SRC}" -B "$B" $fresh --preset {preset} || exit 1
  printf '%s\n' {preset} > "$B/{PRESET_MARKER}"
  touch "$B/CMakeCache.txt"
fi
{build_step}"#
    )
}

/// True for sanitizer/fuzzer presets that require `llvm-symbolizer`.
pub fn is_sanitizer_preset(preset: &str) -> bool {
    matches!(
        preset,
        "linux-asan-ubsan"
            | "linux-stl-debug-asan"
            | "linux-ubsan-opt"
            | "linux-tsan"
            | "linux-fuzzer"
    )
}

/// CTest in `~/build/openxray-<preset>`. Missing `ctest` or an unconfigured
/// dir exits [`EXIT_PREREQ`]; no `CTestTestfile.cmake` prints `@@no_tests` and
/// exits 0; a failing ctest exits 1 (never a code ssh_exit reads otherwise).
pub fn test_script(
    preset: &str,
    filter: Option<&str>,
    include_flaky: bool,
    no_symbolizer: bool,
) -> String {
    let dir = remote_build_dir(preset);
    let mut ctest_args = r#"--test-dir "$B" --output-on-failure --no-tests=ignore"#.to_string();
    if !include_flaky {
        ctest_args += " -LE flaky";
    }
    if let Some(f) = filter {
        ctest_args += &format!(" -R {}", sh_quote(f));
    }
    let sym_export = if is_sanitizer_preset(preset) {
        qa::symbolizer_export_sh(!no_symbolizer)
    } else {
        String::new()
    };
    let tsan_export = if preset == "linux-tsan" {
        format!(
            "if [ -f \"{REMOTE_SRC}/{}\" ]; then\n  \
             export TSAN_OPTIONS=\"${{TSAN_OPTIONS:+$TSAN_OPTIONS }}suppressions={REMOTE_SRC}/{} halt_on_error=1\"\n\
             fi\n",
            ctest::TSAN_SUPPRESSIONS_REL,
            ctest::TSAN_SUPPRESSIONS_REL
        )
    } else {
        String::new()
    };
    let flaky_query = if include_flaky {
        String::new()
    } else {
        "echo @@flaky\nctest --test-dir \"$B\" -L flaky -N || true\n".to_string()
    };
    let tmpdir_setup = ram_tmpdir_setup_sh();
    let stdin_setup = managed_stdin_fifo_setup_sh();
    format!(
        r#"{PATH_EXPORT}
{tmpdir_setup}
{stdin_setup}
export SDL_AUDIODRIVER=dummy SDL_MAC_BACKGROUND_APP=1 CRASHREPORTER_DISABLE=1
command -v ctest >/dev/null 2>&1 || {{ echo 'xr-dev: ctest not found on the Linux runner' >&2; exit {EXIT_PREREQ}; }}
B="{dir}"
[ -f "$B/CMakeCache.txt" ] || {{ echo 'xr-dev: {preset} is not configured on the runner (run: xr-dev hal build --preset {preset})' >&2; exit {EXIT_PREREQ}; }}
if [ ! -f "$B/CTestTestfile.cmake" ]; then echo @@no_tests; exit 0; fi
{sym_export}{tsan_export}{flaky_query}echo @@ctest
if [ -x "$HOME/.local/bin/node-ctl" ] && [ -p "$HOME/.local/state/node-ctl/jobserver.fifo" ]; then
  if [ -n "${{_xr_stdin_fifo:-}}" ]; then
    "$HOME/.local/bin/node-ctl" run hal9000 --min-slots 1 --max-slots 12 --mem-per-slot-mib 512 -- /bin/sh -c 'exec ctest -j "${{NODE_CTL_JOBS:-1}}" "$@"' sh {ctest_args} 0<&9 || {{ rc=$?; _xr_close_stdin_fifo; echo "xr-dev: ctest exit $rc" >&2; exit 1; }}
    _xr_close_stdin_fifo
  else
    "$HOME/.local/bin/node-ctl" run hal9000 --min-slots 1 --max-slots 12 --mem-per-slot-mib 512 -- /bin/sh -c 'exec ctest -j "${{NODE_CTL_JOBS:-1}}" "$@"' sh {ctest_args} || {{ rc=$?; echo "xr-dev: ctest exit $rc" >&2; exit 1; }}
  fi
else
  ctest {ctest_args} || {{ rc=$?; echo "xr-dev: ctest exit $rc" >&2; exit 1; }}
fi"#
    )
}

/// Policy checks for `hal test --preset`.
pub fn validate_test(
    cwd: &Path,
    preset: &str,
    env: &dyn Fn(&str) -> Option<String>,
) -> Result<(), String> {
    if !is_safe_name(preset) {
        return Err(format!("invalid preset name '{preset}'"));
    }
    if !preset.starts_with("linux-") {
        return Err(format!(
            "Linux hal test accepts only linux-* presets, got '{preset}'"
        ));
    }
    if let Some(root) = find_presets_root(cwd) {
        presets::load(&root, preset, env).map_err(|e| e.to_string())?;
    }
    Ok(())
}

/// Policy checks before anything touches the runner.
pub fn validate_build(
    cwd: &Path,
    args: &HalBuildArgs,
    env: &dyn Fn(&str) -> Option<String>,
) -> Result<Option<ResolvedPreset>, String> {
    air15::validate_remote_build(cwd, &args.preset, &args.opts, ("linux-", "Linux"), env)
}

/// Fill a `hal build` report from the remote output.
fn finish_build(r: &mut Report, text: &str, errors_only: bool) {
    let child: Vec<&str> = child_lines(text).collect();
    let summary = diag::extract(&child.join("\n"), errors_only);
    if summary.error_count > 0 {
        r.output.clear(); // diagnostics already explain the failure
    }
    r.diag = Some(summary);
}

/// Fill a `hal test` report from the remote output, as `ctest::run` does.
/// Usage-class failures (ssh down, prerequisite missing) stay as they are.
fn finish_test(r: &mut Report, host: &str, text: &str, include_flaky: bool) {
    if r.exit_code == EXIT_USAGE {
        return;
    }
    let sec = sections(text);
    if sec.contains_key("no_tests") {
        ctest::set_counts(r, &CtestSummary::default());
        r.set("quarantined_flaky_count", 0u64);
        r.set("note", "no CTestTestfile.cmake: no tests registered yet");
        return;
    }
    let quarantined = if include_flaky {
        0
    } else {
        sec.get("flaky")
            .map(|lines| ctest::parse_ctest_total_tests(&lines.join("\n")))
            .unwrap_or(0)
    };
    r.set("quarantined_flaky_count", quarantined);

    let ctest_text = sec
        .get("ctest")
        .map(|lines| lines.join("\n"))
        .unwrap_or_else(|| child_lines(text).collect::<Vec<_>>().join("\n"));
    let summary = ctest::parse_ctest(&ctest_text);
    ctest::set_counts(r, &summary);
    if let Some(ms) = summary.test_time_ms {
        r.set("test_time_ms", ms);
    }
    if r.ok {
        return;
    }
    if summary.failed > 0 {
        r.set("failed_tests", summary.failed_tests.clone());
        r.fail(
            EXIT_FAILURE,
            format!("{} of {} tests failed", summary.failed, summary.total),
        );
        r.output.clear();
    } else {
        let child: Vec<&str> = child_lines(text).collect();
        r.fail(EXIT_FAILURE, format!("ctest failed on {host} (see log)"));
        r.output = child[child.len().saturating_sub(FAILURE_TAIL)..]
            .iter()
            .map(|s| s.to_string())
            .collect();
    }
}

fn subcommand_name(cmd: &HalCommand) -> &'static str {
    match cmd {
        HalCommand::Status => "status",
        HalCommand::Sync { .. } => "sync",
        HalCommand::Build(_) => "build",
        HalCommand::Test(_) => "test",
        HalCommand::Diff(_) => "diff",
        HalCommand::Qa(_) => "qa",
        HalCommand::Fuzz(_) => "fuzz",
        HalCommand::XrGolden(_) => "xr-golden",
        HalCommand::Verify(_) => "verify",
    }
}

#[derive(Debug, Clone)]
pub struct HalVerifyPlan {
    pub host: String,
    pub preset: String,
    pub renderer: String,
    pub suite: VerifySuite,
    pub resolution: String,
    pub scenes: Vec<&'static str>,
    pub golden_dir: String,
    pub golden_word: String,
    pub game_dir: String,
    pub game_word: String,
    pub timeout: u32,
    pub thresholds: Thresholds,
    pub single_process: bool,
}

pub fn validate_verify(host: &str, args: &HalVerifyArgs) -> Result<HalVerifyPlan, String> {
    if args.single_process && args.isolated_processes {
        return Err("--single-process conflicts with --isolated-processes".to_string());
    }
    if args.single_process && args.suite == VerifySuite::CrossBackend {
        return Err(
            "--single-process is unsupported with --suite cross-backend (requires per-scene gen/load)"
                .to_string(),
        );
    }
    let preset = parse_hal_verify_preset(&args.preset)?;
    let renderer = parse_verify_renderer(&args.renderer)?;
    let resolution = parse_resolution(&args.resolution)?;
    let mut requested = Vec::new();
    for s in &args.scene {
        requested.push(suite_scene(args.suite, s)?);
    }
    let scenes: Vec<&'static str> = args
        .suite
        .scenes()
        .iter()
        .copied()
        .filter(|s| requested.is_empty() || requested.contains(s))
        .collect();
    if !(10..=600).contains(&args.timeout) {
        return Err(format!("--timeout {} out of range 10..=600", args.timeout));
    }
    if !args.min_fps.is_finite() || args.min_fps < 0.0 {
        return Err(format!(
            "--min-fps {} must be a finite number >= 0",
            args.min_fps
        ));
    }
    let golden_word = remote_dir_word(&args.golden_dir)?;
    let game_word = remote_dir_word(&args.game_dir)?;
    Ok(HalVerifyPlan {
        host: host.to_string(),
        preset,
        renderer,
        suite: args.suite,
        resolution,
        scenes,
        golden_dir: args.golden_dir.clone(),
        golden_word,
        game_dir: args.game_dir.clone(),
        game_word,
        timeout: args.timeout,
        thresholds: Thresholds {
            min_fps: args.min_fps,
            min_ssim: verify::DEFAULT_MIN_SSIM,
            max_quit_ms: MAX_QUIT_MS,
            max_new_gl_errors: MAX_NEW_GL_ERRORS,
            require_shader_census: false,
            require_remote_ssim: false,
        },
        single_process: args.single_process,
    })
}

pub fn hal_verify_python_config(plan: &HalVerifyPlan) -> Value {
    let start: Map<String, Value> = plan
        .scenes
        .iter()
        .map(|s| ((*s).to_string(), start_server(None).into()))
        .collect();
    json!({
        "mode": "verify",
        "suite": plan.suite.as_str(),
        "host": plan.host,
        "preset": plan.preset,
        "renderer": plan.renderer,
        "resolution": plan.resolution,
        "scenes": plan.scenes,
        "canonical_scenes": verify::SCENES,
        "start": start,
        "single_process": plan.single_process,
        "timeout": plan.timeout,
        "thresholds": plan.thresholds.to_json(),
    })
}

pub fn hal_verify_script(plan: &HalVerifyPlan) -> String {
    let links = GAME_LINKS.join(" ");
    let cfg_subdir = hal_verify_config_subdir(&plan.preset);
    let user_ltx = user_golden_ltx(&plan.renderer, &plan.resolution);
    let cfg_json = sh_quote(&hal_verify_python_config(plan).to_string());
    let sym_export = if is_sanitizer_preset(&plan.preset) {
        qa::symbolizer_export_sh(true)
    } else {
        String::new()
    };
    let asan_env = if matches!(
        plan.preset.as_str(),
        "linux-asan-ubsan" | "linux-stl-debug-asan"
    ) {
        "export ASAN_OPTIONS=\"detect_leaks=0:halt_on_error=1:abort_on_error=0:detect_stack_use_after_return=1:strict_string_checks=1\"\n\
         export UBSAN_OPTIONS=\"print_stacktrace=1:halt_on_error=1\"\n"
    } else if plan.preset == "linux-ubsan-opt" {
        "export UBSAN_OPTIONS=\"print_stacktrace=1:halt_on_error=1\"\n"
    } else if plan.preset == "linux-tsan" {
        "if [ -f \"$HOME/openxray/tools/tsan_suppressions.txt\" ]; then\n  \
         export TSAN_OPTIONS=\"halt_on_error=1:second_deadlock_stack=1:suppressions=$HOME/openxray/tools/tsan_suppressions.txt\"\n\
         fi\n"
    } else {
        ""
    };
    let tmpdir_setup = ram_tmpdir_setup_sh();
    let stdin_setup = managed_stdin_fifo_setup_sh();
    format!(
        r#"{PATH_EXPORT}
{tmpdir_setup}
{stdin_setup}
export SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy SDL_MAC_BACKGROUND_APP=1 CRASHREPORTER_DISABLE=1 XR_SDL_GPU_VALIDATION=1
prereq() {{ echo "xr-dev: $*" >&2; exit {EXIT_PREREQ}; }}
ARCH=$(uname -m)
XR_BIN="{REMOTE_SRC}/bin/$ARCH/{cfg_subdir}/xr_3da"
GOLDEN_DIR={golden}
GAME_DIR={game}
GAMEDATA="{REMOTE_SRC}/res/gamedata"
[ -f "$XR_BIN" ] && [ -x "$XR_BIN" ] || prereq "$XR_BIN missing or not executable (run: xr-dev hal build --preset {preset} --target xr_3da)"
[ -d "$GAME_DIR" ] || prereq "game dir $GAME_DIR missing"
[ -d "$GAMEDATA" ] || prereq "$GAMEDATA missing (run: xr-dev hal sync)"
PY_BIN=$(command -v python3 || true)
[ -n "$PY_BIN" ] || prereq "python3 not found on the runner"
{sym_export}{asan_env}mkdir -p "$GOLDEN_DIR/_appdata_/savedgames" "$GOLDEN_DIR/_appdata_/screenshots" "$GOLDEN_DIR/_appdata_/logs" || prereq "cannot create $GOLDEN_DIR"
link() {{
  if [ -e "$2" ] && [ ! -L "$2" ]; then prereq "$2 exists and is not a symlink"; fi
  if [ -e "$1" ]; then ln -sfn "$1" "$2" || prereq "cannot link $2"; else echo "xr-dev: warning: $1 missing, $2 not linked" >&2; fi
}}
for d in {links}; do link "$GAME_DIR/$d" "$GOLDEN_DIR/$d"; done
link "$GAMEDATA" "$GOLDEN_DIR/gamedata"
cat > "$GOLDEN_DIR/fsgame.ltx" <<'XR_FSGAME_EOF'
{FSGAME_LTX}XR_FSGAME_EOF
cat > "$GOLDEN_DIR/user_golden.ltx" <<'XR_LTX_EOF'
{user_ltx}XR_LTX_EOF
GIT_SHA=$(git -C "$HOME/openxray" rev-parse --short=9 HEAD 2>/dev/null || echo unknown)
echo "xr-dev: hal verify ({preset}, {renderer}, suite={suite}) in $GOLDEN_DIR (git $GIT_SHA)" >&2
"$PY_BIN" - "$GOLDEN_DIR" "$XR_BIN" "$GIT_SHA" {cfg_json} <<'XR_HAL_VERIFY_PY_EOF'
{HAL_VERIFY_PY}XR_HAL_VERIFY_PY_EOF
"#,
        golden = plan.golden_word,
        game = plan.game_word,
        preset = plan.preset,
        renderer = plan.renderer,
        suite = plan.suite.as_str(),
    )
}

pub const HAL_VERIFY_PY: &str = r#"import glob, json, math, os, re, shutil, signal, stat, struct, subprocess, sys, tempfile, time

GOLDEN, XR_BIN, GIT_SHA, CFG = sys.argv[1], sys.argv[2], sys.argv[3], json.loads(sys.argv[4])
MODE, TH = CFG["mode"], CFG["thresholds"]
SUITE = CFG.get("suite", "canonical")
RENDERER = CFG.get("renderer", "renderer_sdl_gpu")
RESOLUTION = CFG.get("resolution", "1280x720")
APP = os.path.join(GOLDEN, "_appdata_")
LOGS, SHOTS, SAVES = os.path.join(APP, "logs"), os.path.join(APP, "screenshots"), os.path.join(APP, "savedgames")
HOME_DIR = os.environ.get("HOME", "")
NODE_CTL_BIN = os.path.join(HOME_DIR, ".local", "bin", "node-ctl")
NODE_CTL_FIFO = os.path.join(HOME_DIR, ".local", "state", "node-ctl", "jobserver.fifo")
QUIT_GRACE_S = 5.0
POLL_S = 0.1
LOG_POLL_TICKS = 5

RE_FATAL = re.compile(r"FATAL ERROR|Assertion failed")
RE_LUA = re.compile(r"LUA error|SCRIPT RUNTIME ERROR|SCRIPT ERROR|PANIC!")
RE_GL = re.compile(
    r"GL_INVALID_|glGetError|OpenGL.*error|OnDebugCallback"
    r"|\[sdl\]\[gpu\]\[(?:error|critical)\]|\[sdl\]\[gpu\](?!\[(?:trace|verbose|debug|info|warn)\]).*(?:error|critical|fail|validation)|\bSDL_GPU[ _:\[]+(?:error|critical|fail|validation)"
    r"|VK_ERROR_|VUID-[A-Za-z0-9_-]+|validation(?: layer)?.*error|fallback.*stub_default|Replacing.*stub_default|stub_default.*fallback|CreateShader.*missing",
    re.I,
)
RE_GOLDEN = re.compile(r"\[GOLDEN\] (FRAME_STATS|SCREENSHOT|SCENE_DONE|ERROR|RSS_BEFORE|RSS_AFTER) (\S+)\s*(.*)")


def log(msg):
    sys.stderr.write("xr-dev: %s\n" % msg)
    sys.stderr.flush()


def node_ctl_available():
    if not (os.path.isfile(NODE_CTL_BIN) and os.access(NODE_CTL_BIN, os.X_OK)):
        return False
    try:
        return stat.S_ISFIFO(os.stat(NODE_CTL_FIFO).st_mode)
    except OSError:
        return False


def wrap_node_ctl(cmd):
    if node_ctl_available():
        return [
            NODE_CTL_BIN, "run", "hal9000",
            "--min-slots", "1",
            "--max-slots", "4",
            "--mem-per-slot-mib", "1024",
            "--", *cmd,
        ], True
    return cmd, False


def wrap_headless_x11(cmd, env):
    nvidia_dev = env.get("XR_DEV_NVIDIA_DEV_PATH", "/dev/nvidia0")
    icd = (env.get("VK_ICD_FILENAMES", "") + ":" + env.get("VK_DRIVER_FILES", "")).lower()
    xvfb = shutil.which("xvfb-run")
    needs_xvfb = (
        not env.get("DISPLAY")
        and not env.get("WAYLAND_DISPLAY")
        and os.path.exists(nvidia_dev)
        and "lvp_icd" not in icd
    )
    if needs_xvfb and xvfb:
        env["SDL_VIDEODRIVER"] = "x11"
        return [
            xvfb, "-a", "-s",
            "-screen 0 1920x1080x24 +extension GLX +render -noreset",
            *cmd,
        ]
    if needs_xvfb and not xvfb:
        sys.stderr.write(
            "warning: headless NVIDIA detected (%s) without xvfb-run; "
            "falling back to SDL_VIDEODRIVER=offscreen\n" % nvidia_dev
        )
    env["SDL_VIDEODRIVER"] = "offscreen"
    return cmd


def child_stdin_for(using_node_ctl):
    if using_node_ctl:
        try:
            if stat.S_ISFIFO(os.fstat(9).st_mode):
                return 9
        except OSError:
            pass
    return subprocess.DEVNULL


def log_files():
    files = sorted(glob.glob(os.path.join(LOGS, "*.log")))
    stdout_path = os.path.join(LOGS, "xr_3da.stdout")
    if os.path.isfile(stdout_path):
        files.append(stdout_path)
    return files


def read_logs():
    lines = []
    for f in log_files():
        with open(f, "rb") as fh:
            lines.extend(fh.read().decode("utf-8", "replace").splitlines())
    return lines


class LogTail(object):
    def __init__(self, needle):
        self.needle = needle.encode("utf-8")
        self.pos, self.carry, self.found = {}, {}, False

    def seen(self):
        if self.found:
            return True
        keep = len(self.needle) - 1
        for f in log_files():
            try:
                size = os.path.getsize(f)
            except OSError:
                continue
            pos = self.pos.get(f, 0)
            if size < pos:
                pos, self.carry[f] = 0, b""
            if size == pos:
                continue
            with open(f, "rb") as fh:
                fh.seek(pos)
                chunk = fh.read(size - pos)
            self.pos[f] = pos + len(chunk)
            buf = self.carry.get(f, b"") + chunk
            if self.needle in buf:
                self.found = True
                return True
            self.carry[f] = buf[-keep:] if keep else b""
        return False


def kill_group(proc):
    for sig, wait in ((signal.SIGTERM, 5), (signal.SIGKILL, 5)):
        try:
            os.killpg(proc.pid, sig)
        except OSError:
            pass
        try:
            proc.wait(timeout=wait)
            return
        except subprocess.TimeoutExpired:
            pass


def count_live_in_pgid(pgid):
    if not os.path.isdir("/proc"):
        try:
            os.killpg(pgid, 0)
            return 1
        except OSError:
            return 0
    count = 0
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        try:
            with open(os.path.join("/proc", entry, "stat"), "rb") as fh:
                raw = fh.read().decode("utf-8", "replace")
            rp = raw.rfind(")")
            if rp == -1:
                continue
            fields = raw[rp + 2:].split()
            if len(fields) >= 3 and fields[0] != "Z" and int(fields[2]) == pgid:
                count += 1
        except (OSError, ValueError):
            continue
    return count


def cleanup_pgid(pgid):
    if pgid is None:
        return 0
    if count_live_in_pgid(pgid) == 0:
        return 0
    for sig, max_wait in ((signal.SIGTERM, 1.0), (signal.SIGKILL, 1.0)):
        if count_live_in_pgid(pgid) == 0:
            return 0
        try:
            os.killpg(pgid, sig)
        except ProcessLookupError:
            return 0
        except OSError:
            pass
        deadline = time.monotonic() + max_wait
        while time.monotonic() < deadline:
            if count_live_in_pgid(pgid) == 0:
                return 0
            time.sleep(0.05)
    return count_live_in_pgid(pgid)


def decode_bmp(data):
    off = struct.unpack_from("<I", data, 10)[0]
    w, h = struct.unpack_from("<ii", data, 18)
    bpp = struct.unpack_from("<H", data, 28)[0]
    if bpp not in (24, 32) or w <= 0 or h == 0:
        raise ValueError("unsupported BMP %dx%d %dbpp" % (w, h, bpp))
    top_down, h = h < 0, abs(h)
    px = bpp // 8
    stride = (bpp * w + 31) // 32 * 4
    out = bytearray(w * h * 3)
    for y in range(h):
        sy = y if top_down else h - 1 - y
        row = data[off + sy * stride:off + sy * stride + w * px]
        dst = y * w * 3
        out[dst:dst + w * 3:3] = row[2::px]
        out[dst + 1:dst + w * 3:3] = row[1::px]
        out[dst + 2:dst + w * 3:3] = row[0::px]
    return w, h, out


def decode_ppm(data):
    n, idx = len(data), 0
    def next_tok():
        nonlocal idx
        while idx < n:
            b = data[idx]
            if b in (9, 10, 13, 32):
                idx += 1
            elif b == 35:
                while idx < n and data[idx] not in (10, 13):
                    idx += 1
            else:
                break
        s = idx
        while idx < n and data[idx] not in (9, 10, 13, 32, 35):
            idx += 1
        return data[s:idx]
    magic = next_tok()
    if magic != b"P6":
        raise ValueError("unsupported PPM %r" % magic)
    w, h, mv = int(next_tok()), int(next_tok()), int(next_tok())
    if idx < n and data[idx] in (9, 10, 13, 32):
        idx += 1
    return w, h, bytearray(data[idx:idx + w * h * 3])


def decode_gdk_pixbuf(path):
    try:
        import ctypes
        pb = ctypes.CDLL("libgdk_pixbuf-2.0.so.0")
        go = ctypes.CDLL("libgobject-2.0.so.0")
    except OSError:
        return None
    pb.gdk_pixbuf_new_from_file.argtypes = [ctypes.c_char_p, ctypes.c_void_p]
    pb.gdk_pixbuf_new_from_file.restype = ctypes.c_void_p
    pb.gdk_pixbuf_get_width.argtypes = [ctypes.c_void_p]
    pb.gdk_pixbuf_get_width.restype = ctypes.c_int
    pb.gdk_pixbuf_get_height.argtypes = [ctypes.c_void_p]
    pb.gdk_pixbuf_get_height.restype = ctypes.c_int
    pb.gdk_pixbuf_get_rowstride.argtypes = [ctypes.c_void_p]
    pb.gdk_pixbuf_get_rowstride.restype = ctypes.c_int
    pb.gdk_pixbuf_get_n_channels.argtypes = [ctypes.c_void_p]
    pb.gdk_pixbuf_get_n_channels.restype = ctypes.c_int
    pb.gdk_pixbuf_get_pixels.argtypes = [ctypes.c_void_p]
    pb.gdk_pixbuf_get_pixels.restype = ctypes.c_void_p
    go.g_object_unref.argtypes = [ctypes.c_void_p]
    pix = pb.gdk_pixbuf_new_from_file(os.fsencode(path), None)
    if not pix:
        return None
    try:
        w = pb.gdk_pixbuf_get_width(pix)
        h = pb.gdk_pixbuf_get_height(pix)
        rs = pb.gdk_pixbuf_get_rowstride(pix)
        ch = pb.gdk_pixbuf_get_n_channels(pix)
        ptr = pb.gdk_pixbuf_get_pixels(pix)
        if w <= 0 or h <= 0 or ch not in (3, 4) or rs < w * ch or not ptr:
            return None
        raw = ctypes.string_at(ptr, rs * (h - 1) + w * ch)
    finally:
        go.g_object_unref(pix)
    if ch == 3 and rs == w * 3:
        return w, h, bytearray(raw)
    out = bytearray(w * h * 3)
    for y in range(h):
        row = raw[y * rs : y * rs + w * ch]
        dst = y * w * 3
        if ch == 3:
            out[dst : dst + w * 3] = row
        else:
            out[dst : dst + w * 3 : 3] = row[0::4]
            out[dst + 1 : dst + w * 3 : 3] = row[1::4]
            out[dst + 2 : dst + w * 3 : 3] = row[2::4]
    return w, h, out


def decode_rgb_image(path, tmp):
    with open(path, "rb") as fh:
        head = fh.read(16)
        fh.seek(0)
        if head[:2] == b"BM":
            return decode_bmp(fh.read())
        if head[:2] == b"P6":
            return decode_ppm(fh.read())
    try:
        from PIL import Image
        with Image.open(path) as img:
            rgb = img.convert("RGB")
            return rgb.width, rgb.height, bytearray(rgb.tobytes())
    except ImportError:
        pass
    gdk_res = decode_gdk_pixbuf(path)
    if gdk_res is not None:
        return gdk_res
    out_ppm = os.path.join(tmp, os.path.basename(path) + ".ppm")
    ffmpeg = shutil.which("ffmpeg")
    if ffmpeg:
        subprocess.run([ffmpeg, "-y", "-loglevel", "error", "-i", path, "-f", "image2", "-vcodec", "ppm", out_ppm],
                       stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True, timeout=60)
        with open(out_ppm, "rb") as fh:
            return decode_ppm(fh.read())
    for tool_name in ("magick", "convert"):
        tool = shutil.which(tool_name)
        if tool:
            subprocess.run([tool, path, out_ppm],
                           stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True, timeout=60)
            with open(out_ppm, "rb") as fh:
                return decode_ppm(fh.read())
    djpeg = shutil.which("djpeg")
    if djpeg:
        subprocess.run([djpeg, "-ppm", "-outfile", out_ppm, path],
                       stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True, timeout=60)
        with open(out_ppm, "rb") as fh:
            return decode_ppm(fh.read())
    raise RuntimeError("no image decoder available (PIL, gdk-pixbuf, ffmpeg, magick, or djpeg)")


def check_luma(r, shot, tmp):
    try:
        w, h, rgb = decode_rgb_image(shot, tmp)
    except Exception as exc:
        r["image_error"] = str(exc)[:200]
        return
    n_px = w * h
    if n_px == 0:
        r["black_frame"] = True
        return
    s = 0.0
    s2 = 0.0
    for i in range(0, n_px * 3, 3):
        y = 0.299 * rgb[i] + 0.587 * rgb[i + 1] + 0.114 * rgb[i + 2]
        s += y
        s2 += y * y
    m = s / n_px
    sd = math.sqrt(max(0.0, s2 / n_px - m * m))
    r["mean_luma"], r["luma_stddev"] = round(m, 2), round(sd, 2)
    r["black_frame"] = (m < 2.0 or sd < 1.0)


def parse_log(scene, lines):
    r = {"fatal_errors": 0, "lua_errors": 0, "lua_panics": 0, "gl_errors_count": 0,
         "gl_error_lines": [], "scene_done": False, "golden_errors": [], "stats": None,
         "screenshot_marker": None, "rss_before_kb": None, "rss_after_kb": None}
    for l in lines:
        if RE_FATAL.search(l):
            r["fatal_errors"] += 1
        if RE_LUA.search(l):
            r["lua_errors"] += 1
        if "PANIC!" in l:
            r["lua_panics"] += 1
        if RE_GL.search(l):
            r["gl_errors_count"] += 1
            if len(r["gl_error_lines"]) < 20:
                r["gl_error_lines"].append(l.strip()[:300])
        m = RE_GOLDEN.search(l)
        if not m or m.group(2) != scene:
            continue
        kind, rest = m.group(1), m.group(3)
        if kind == "SCENE_DONE":
            r["scene_done"] = True
        elif kind == "ERROR":
            r["golden_errors"].append(rest.strip()[:300])
        elif kind == "SCREENSHOT":
            r["screenshot_marker"] = rest.strip() or None
        elif kind in ("RSS_BEFORE", "RSS_AFTER"):
            kv = dict(p.split("=", 1) for p in rest.split() if "=" in p)
            if "rss_kb" in kv:
                try:
                    r["rss_before_kb" if kind == "RSS_BEFORE" else "rss_after_kb"] = int(kv["rss_kb"])
                except ValueError:
                    pass
        elif kind == "FRAME_STATS":
            kv = dict(p.split("=", 1) for p in rest.split() if "=" in p)
            try:
                r["stats"] = {k: float(kv[k]) for k in ("frames", "avg_fps", "min_fps", "max_fps", "avg_ms", "p95_ms")}
            except (KeyError, ValueError):
                r["stats"] = None
    return r


def failed_checks(r, is_final_in_batch=True):
    f = []
    if r["timed_out"]:
        f.append("timed_out")
    elif r["exit_code"] != 0:
        f.append("crash")
    if r.get("quit_hung"):
        f.append("quit_hang")
    if r.get("orphans", 0) > 0:
        f.append("orphan_processes")
    if not r["scene_done"]:
        f.append("scene_done")
    if r["golden_errors"]:
        f.append("golden_error")
    for k in ("fatal_errors", "lua_errors", "lua_panics"):
        if r[k] > 0:
            f.append(k)
    if r["gl_errors_count"] > TH["max_new_gl_errors"]:
        f.append("gl_errors")
    if not CFG.get("single_process") or is_final_in_batch:
        q = r["quit_duration_ms"]
        if (q is None and r["scene_done"]) or (q is not None and q > TH["max_quit_ms"]):
            f.append("quit_duration")
    if r["avg_fps"] is None or r["avg_fps"] < TH["min_fps"]:
        f.append("min_fps")
    if r["screenshot"] is None:
        f.append("screenshot_missing")
    elif r["black_frame"] is not False:
        f.append("black_frame")
    return f


def new_result(scene):
    return {"id": scene, "pass": False, "exit_code": None, "timed_out": False, "orphans": 0,
            "scene_done": False, "quit_duration_ms": None, "frames_measured": 0, "avg_fps": None,
            "min_fps": None, "max_fps": None, "avg_frametime_ms": None, "p95_frametime_ms": None,
            "fatal_errors": 0, "lua_errors": 0, "lua_panics": 0, "gl_errors_count": 0,
            "gl_error_lines": [], "black_frame": None, "mean_luma": None, "ssim": None,
            "mean_abs_diff": None, "screenshot": None, "golden_errors": [], "failed_checks": []}


def skipped(scene, why):
    r = new_result(scene)
    r["failed_checks"] = [why]
    return r


def clean_scene_save(scene):
    for ext in (".scop", ".dds"):
        p = os.path.join(SAVES, scene + ext)
        if os.path.exists(p):
            os.remove(p)


def launch_scene(scene, start, mode="verify", extra_flags=()):
    shutil.copyfile(os.path.join(GOLDEN, "user_golden.ltx"), os.path.join(APP, "user_golden.ltx"))
    for f in glob.glob(os.path.join(LOGS, "*")):
        if os.path.isfile(f) or os.path.islink(f):
            os.remove(f)
    shot = os.path.join(SHOTS, scene + ".jpg")
    if os.path.exists(shot):
        os.remove(shot)
    raw_argv = [
        XR_BIN, "-platform", "linux", "-renderer", RENDERER,
        "-nosplash", "-nointro", "-nosound", "-silent_error_mode", "-force_flushlog", "-i",
        "-fsltx", os.path.join(GOLDEN, "fsgame.ltx"), "-ltx", "user_golden.ltx",
        *extra_flags,
        "-golden", "%s:%s" % (mode, scene), "-start", start, "client(localhost)",
    ]
    env = os.environ.copy()
    env["SDL_AUDIODRIVER"] = "dummy"
    env["SDL_MAC_BACKGROUND_APP"] = "1"
    env["CRASHREPORTER_DISABLE"] = "1"
    env["XR_SDL_GPU_VALIDATION"] = "1"
    headless_argv = wrap_headless_x11(raw_argv, env)
    argv, using_nctl = wrap_node_ctl(headless_argv)
    log("%s (%s/%s): %s" % (scene, RENDERER, mode, " ".join(argv)))
    out = open(os.path.join(LOGS, "xr_3da.stdout"), "wb")
    proc = None
    orphans = 0
    timed_out = False
    quit_hung = False
    done_at = None
    try:
        proc = subprocess.Popen(
            argv, cwd=GOLDEN, stdin=child_stdin_for(using_nctl), stdout=out,
            stderr=subprocess.STDOUT, start_new_session=True, env=env
        )
        t0 = time.monotonic()
        tail = LogTail("[GOLDEN] SCENE_DONE " + scene)
        tick = 0
        while True:
            rc = proc.poll()
            now = time.monotonic()
            if done_at is None and tick % LOG_POLL_TICKS == 0 and tail.seen():
                done_at = now
            tick += 1
            if rc is not None:
                break
            if now - t0 >= CFG["timeout"]:
                timed_out = True
                kill_group(proc)
                break
            if done_at is not None and now - done_at > TH["max_quit_ms"] / 1000.0 + QUIT_GRACE_S:
                quit_hung = True
                kill_group(proc)
                break
            time.sleep(POLL_S)
        end = time.monotonic()
    except OSError as exc:
        out.close()
        return {"launch_error": str(exc), "exit_code": -1, "timed_out": False, "quit_hung": False,
                "orphans": 0, "quit_duration_ms": None, "shot": shot, "parsed": None}
    finally:
        if proc is not None:
            orphans = cleanup_pgid(proc.pid)
    out.close()
    if done_at is None and tail.seen():
        done_at = end
    quit_ms = None
    if done_at is not None and not timed_out and not quit_hung:
        quit_ms = int(round((end - done_at) * 1000))
    return {"launch_error": None, "exit_code": proc.returncode, "timed_out": timed_out,
            "quit_hung": quit_hung, "orphans": orphans, "quit_duration_ms": quit_ms,
            "shot": shot, "parsed": parse_log(scene, read_logs())}


def slice_batch_logs(scenes_list, lines):
    n, total = len(scenes_list), len(lines)
    slices, start = [], 0
    for k in range(n):
        if k == n - 1:
            end = total
        else:
            s_cur, s_next = scenes_list[k], scenes_list[k + 1]
            done_pat = re.compile(r"\[GOLDEN\]\s+SCENE_DONE\s+" + re.escape(s_cur) + r"(?:\s|$)")
            next_start_pat = re.compile(r"\[GOLDEN\]\s+SCENE_START\s+" + re.escape(s_next) + r"(?:\s|$)")
            end = None
            for i in range(start, total):
                if done_pat.search(lines[i]):
                    end = i + 1
                    break
            if end is None:
                for i in range(start, total):
                    if next_start_pat.search(lines[i]):
                        end = i
                        break
            if end is None:
                end = total
        slices.append(lines[start:end])
        start = end
    return slices


def run_single_process(tmp):
    scenes_list = CFG["scenes"]
    n = len(scenes_list)
    if n == 0:
        return []
    canon = CFG.get("canonical_scenes", [])
    scene_spec = "all" if scenes_list == canon else ",".join(scenes_list)
    start0 = CFG["start"][scenes_list[0]]
    extra_flags = ()
    orphans_pre = 0
    if SUITE == "cross-backend":
        for s in scenes_list:
            clean_scene_save(s)
        gen = launch_scene(scene_spec, start0, mode="gen")
        orphans_pre = gen["orphans"]
        missing = [s for s in scenes_list if not os.path.isfile(os.path.join(SAVES, s + ".scop"))]
        if gen["launch_error"] is not None or gen["timed_out"] or gen["quit_hung"] or gen["exit_code"] != 0 or orphans_pre > 0 or missing:
            out_res = []
            for idx, s in enumerate(scenes_list):
                r = new_result(s)
                if idx == 0:
                    r["exit_code"] = -1 if gen["launch_error"] is not None else gen["exit_code"]
                    r["timed_out"] = gen["timed_out"]
                    r["quit_hung"] = gen["quit_hung"]
                    r["orphans"] = orphans_pre
                    if gen["launch_error"] is not None:
                        r["golden_errors"].append("gen launch failed: %s" % gen["launch_error"])
                    if missing:
                        r["golden_errors"].append("gen save missing: %s" % ",".join(missing))
                    r["failed_checks"] = failed_checks(r, is_final_in_batch=(n == 1))
                    r.pop("quit_hung", None)
                else:
                    r["failed_checks"] = ["prereq_batch_aborted"]
                out_res.append(r)
            return out_res
        extra_flags = ("-cross_backend_freeze",)
        start0 = "server(%s/single/alife/load)" % scenes_list[0]
    shutil.copyfile(os.path.join(GOLDEN, "user_golden.ltx"), os.path.join(APP, "user_golden.ltx"))
    for f in glob.glob(os.path.join(LOGS, "*")):
        if os.path.isfile(f) or os.path.islink(f):
            os.remove(f)
    for s in scenes_list:
        shot = os.path.join(SHOTS, s + ".jpg")
        if os.path.exists(shot):
            os.remove(shot)
    raw_argv = [
        XR_BIN, "-platform", "linux", "-renderer", RENDERER,
        "-nosplash", "-nointro", "-nosound", "-silent_error_mode", "-force_flushlog", "-i",
        "-fsltx", os.path.join(GOLDEN, "fsgame.ltx"), "-ltx", "user_golden.ltx",
        *extra_flags,
        "-golden", "verify:%s" % scene_spec, "-start", start0, "client(localhost)",
    ]
    env = os.environ.copy()
    env["SDL_AUDIODRIVER"] = "dummy"
    env["SDL_MAC_BACKGROUND_APP"] = "1"
    env["CRASHREPORTER_DISABLE"] = "1"
    env["XR_SDL_GPU_VALIDATION"] = "1"
    headless_argv = wrap_headless_x11(raw_argv, env)
    argv, using_nctl = wrap_node_ctl(headless_argv)
    log("single-process (%s): %s" % (RENDERER, " ".join(argv)))
    out = open(os.path.join(LOGS, "xr_3da.stdout"), "wb")
    proc = None
    orphans = 0
    timed_out = False
    quit_hung = False
    done_at = None
    last_scene = scenes_list[-1]
    total_timeout = CFG["timeout"] * n
    try:
        proc = subprocess.Popen(
            argv, cwd=GOLDEN, stdin=child_stdin_for(using_nctl), stdout=out,
            stderr=subprocess.STDOUT, start_new_session=True, env=env
        )
        t0 = time.monotonic()
        tail = LogTail("[GOLDEN] SCENE_DONE " + last_scene)
        tick = 0
        while True:
            rc = proc.poll()
            now = time.monotonic()
            if done_at is None and tick % LOG_POLL_TICKS == 0 and tail.seen():
                done_at = now
            tick += 1
            if rc is not None:
                break
            if now - t0 >= total_timeout:
                timed_out = True
                kill_group(proc)
                break
            if done_at is not None and now - done_at > TH["max_quit_ms"] / 1000.0 + QUIT_GRACE_S:
                quit_hung = True
                kill_group(proc)
                break
            time.sleep(POLL_S)
        end = time.monotonic()
    except OSError as exc:
        out.close()
        out_res = []
        for idx, s in enumerate(scenes_list):
            if idx == 0:
                r = new_result(s)
                r["golden_errors"].append("launch failed: %s" % exc)
                r["exit_code"] = -1
                r["failed_checks"] = failed_checks(r, is_final_in_batch=(n == 1))
                out_res.append(r)
            else:
                out_res.append(skipped(s, "prereq_batch_aborted"))
        return out_res
    finally:
        if proc is not None:
            orphans = cleanup_pgid(proc.pid)
    out.close()
    if done_at is None and tail.seen():
        done_at = end
    quit_ms = None
    if done_at is not None and not timed_out and not quit_hung:
        quit_ms = int(round((end - done_at) * 1000))

    lines = read_logs()
    slices = slice_batch_logs(scenes_list, lines)
    parsed = [parse_log(s, slices[k]) for k, s in enumerate(scenes_list)]
    non_empty = [i for i, sl in enumerate(slices) if sl]
    last_reached = non_empty[-1] if non_empty else 0
    if non_empty and last_reached < n - 1 and parsed[last_reached]["scene_done"]:
        last_reached += 1

    results = []
    for k, s in enumerate(scenes_list):
        if k > last_reached:
            results.append(skipped(s, "prereq_batch_aborted"))
            continue
        r = new_result(s)
        p = parsed[k]
        for fld in ("fatal_errors", "lua_errors", "lua_panics", "gl_errors_count", "gl_error_lines", "scene_done", "golden_errors"):
            r[fld] = p[fld]
        if p["rss_before_kb"] is not None:
            r["rss_before_kb"] = p["rss_before_kb"]
        if p["rss_after_kb"] is not None:
            r["rss_after_kb"] = p["rss_after_kb"]
        st = p["stats"]
        if st:
            r["frames_measured"] = int(st["frames"])
            r["avg_fps"], r["min_fps"], r["max_fps"] = st["avg_fps"], st["min_fps"], st["max_fps"]
            r["avg_frametime_ms"], r["p95_frametime_ms"] = st["avg_ms"], st["p95_ms"]
        if k < last_reached:
            r["exit_code"] = 0
            r["timed_out"] = False
            r["quit_hung"] = False
            r["quit_duration_ms"] = None
            r["orphans"] = 0
        else:
            r["exit_code"] = proc.returncode
            r["timed_out"] = timed_out
            r["quit_hung"] = quit_hung
            r["quit_duration_ms"] = quit_ms if k == n - 1 else None
            r["orphans"] = orphans
        shot = os.path.join(SHOTS, s + ".jpg")
        if os.path.isfile(shot):
            r["screenshot"] = s + ".jpg"
            check_luma(r, shot, tmp)
        r["failed_checks"] = failed_checks(r, is_final_in_batch=(k == n - 1))
        r["pass"] = not r["failed_checks"]
        r.pop("quit_hung", None)
        results.append(r)
    return results


def run_scene(scene, tmp):
    r = new_result(scene)
    orphans = 0
    start = CFG["start"][scene]
    extra_flags = ()
    if SUITE == "cross-backend":
        clean_scene_save(scene)
        gen = launch_scene(scene, start, mode="gen")
        orphans += gen["orphans"]
        if gen["launch_error"] is not None:
            r["orphans"] = orphans
            r["golden_errors"].append("gen launch failed: %s" % gen["launch_error"])
            r["exit_code"] = -1
            r["failed_checks"] = failed_checks(r)
            return r
        gp = gen["parsed"]
        save_path = os.path.join(SAVES, scene + ".scop")
        save_ok = os.path.isfile(save_path)
        gen_bad = (
            gen["timed_out"] or gen["quit_hung"] or gen["exit_code"] != 0
            or orphans > 0 or not gp["scene_done"] or bool(gp["golden_errors"])
            or gp["fatal_errors"] > 0 or gp["lua_errors"] > 0 or gp["lua_panics"] > 0
            or gp["gl_errors_count"] > TH["max_new_gl_errors"] or not save_ok
        )
        if gen_bad:
            r["timed_out"] = gen["timed_out"]
            r["quit_hung"] = gen["quit_hung"]
            r["orphans"] = orphans
            r["exit_code"] = gen["exit_code"]
            r["quit_duration_ms"] = gen["quit_duration_ms"]
            for k in ("fatal_errors", "lua_errors", "lua_panics", "gl_errors_count", "gl_error_lines", "scene_done", "golden_errors"):
                r[k] = gp[k]
            if not save_ok:
                r["golden_errors"].append("gen save missing: %s.scop" % scene)
            r["failed_checks"] = failed_checks(r)
            r["pass"] = not r["failed_checks"]
            r.pop("quit_hung", None)
            return r
        start = "server(%s/single/alife/load)" % scene
        extra_flags = ("-cross_backend_freeze",)
    run = launch_scene(scene, start, mode="verify", extra_flags=extra_flags)
    if run["launch_error"] is not None:
        r["orphans"] = orphans
        r["golden_errors"].append("launch failed: %s" % run["launch_error"])
        r["exit_code"] = -1
        r["failed_checks"] = failed_checks(r)
        return r
    r["timed_out"] = run["timed_out"]
    r["quit_hung"] = run["quit_hung"]
    r["orphans"] = orphans + run["orphans"]
    r["exit_code"] = run["exit_code"]
    r["quit_duration_ms"] = run["quit_duration_ms"]
    p = run["parsed"]
    for k in ("fatal_errors", "lua_errors", "lua_panics", "gl_errors_count", "gl_error_lines", "scene_done", "golden_errors"):
        r[k] = p[k]
    if p["rss_before_kb"] is not None:
        r["rss_before_kb"] = p["rss_before_kb"]
    if p["rss_after_kb"] is not None:
        r["rss_after_kb"] = p["rss_after_kb"]
    st = p["stats"]
    if st:
        r["frames_measured"] = int(st["frames"])
        r["avg_fps"], r["min_fps"], r["max_fps"] = st["avg_fps"], st["min_fps"], st["max_fps"]
        r["avg_frametime_ms"], r["p95_frametime_ms"] = st["avg_ms"], st["p95_ms"]
    shot = run["shot"]
    if os.path.isfile(shot):
        r["screenshot"] = scene + ".jpg"
        check_luma(r, shot, tmp)
    r["failed_checks"] = failed_checks(r)
    r["pass"] = not r["failed_checks"]
    r.pop("quit_hung", None)
    return r


def main():
    scenes = []
    tmp = tempfile.mkdtemp(prefix="xr-dev-hal-verify-")
    try:
        if CFG.get("single_process"):
            scenes = run_single_process(tmp)
        else:
            for s in CFG["scenes"]:
                r = run_scene(s, tmp)
                scenes.append(r)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    for r in scenes:
        log("%s: %s %s" % (r["id"], "PASS" if r["pass"] else "FAIL", ",".join(r["failed_checks"])))
    total_orphans = sum(r.get("orphans", 0) for r in scenes)
    log("ORPHANS=%d" % total_orphans)
    overall = bool(scenes) and total_orphans == 0 and all(r["pass"] for r in scenes)
    report = {
        "version": 1, "mode": MODE, "suite": CFG.get("suite", "canonical"),
        "host": CFG["host"], "git_sha": GIT_SHA, "preset": CFG["preset"],
        "renderer": RENDERER, "resolution": RESOLUTION,
        "single_process": bool(CFG.get("single_process", False)),
        "orphans": total_orphans,
        "timestamp_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "overall_pass": overall, "thresholds": TH, "scenes": scenes,
    }
    path = os.path.join(GOLDEN, "autotest.json")
    with open(path + ".tmp", "w") as fh:
        json.dump(report, fh, indent=2)
        fh.write("\n")
    os.replace(path + ".tmp", path)
    print("@@autotest")
    print(os.path.realpath(path))
    print("@@out_dir")
    print(os.path.realpath(SHOTS))
    print("@@screenshots")
    for r in scenes:
        if r["screenshot"]:
            print(os.path.realpath(os.path.join(SHOTS, r["screenshot"])))
    print("@@saves")
    if SUITE == "cross-backend":
        for r in scenes:
            sp = os.path.join(SAVES, r["id"] + ".scop")
            if os.path.isfile(sp):
                print(os.path.realpath(sp))
    print("@@overall_pass")
    print("true" if overall else "false")
    print("@@end")
    sys.stdout.flush()
    return 0 if overall else 1


sys.exit(main())
"#;

pub fn parse_verify_saves(log: &str) -> Vec<String> {
    sections(log)
        .get("saves")
        .map(|v| {
            v.iter()
                .map(|l| l.trim().to_string())
                .filter(|l| !l.is_empty())
                .collect()
        })
        .unwrap_or_default()
}

fn run_hal_verify(cwd: &Path, root: &Path, host: &str, label: &str, args: &HalVerifyArgs) -> Report {
    let plan = match validate_verify(host, args) {
        Ok(p) => p,
        Err(msg) => {
            let mut r = Report::usage(label, msg);
            r.set("host", host);
            return r;
        }
    };
    let out_dir: PathBuf = match &args.out_dir {
        Some(p) => {
            if p.is_absolute() {
                p.clone()
            } else {
                cwd.join(p)
            }
        }
        None => root
            .join(LOG_DIR)
            .join(format!("hal-verify-{}", utc_timestamp(SystemTime::now()))),
    };
    let mut r = Report::new(label);
    r.set("host", host);
    r.set("preset", plan.preset.as_str());
    r.set("renderer", plan.renderer.as_str());
    r.set("suite", plan.suite.as_str());
    r.set("resolution", plan.resolution.as_str());
    r.set("single_process", plan.single_process);
    r.set("golden_dir", plan.golden_dir.as_str());
    r.set("game_dir", plan.game_dir.as_str());
    r.set("out_dir", out_dir.display().to_string());
    r.set("requested_scenes", plan.scenes.clone());
    r.set("timeout_s", plan.timeout);
    r.set("thresholds", plan.thresholds.to_json());

    let log = match LogSession::create(root, &label.replace(' ', "-")) {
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
    let script = hal_verify_script(&plan);
    let argv = air15::ssh_argv(host, &script);
    let remote = match log.run(root, &argv, &[]) {
        Ok(status) => air15::ssh_exit(host, status.code()),
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
            Some((EXIT_USAGE, format!("{} not found in PATH", argv[0])))
        }
        Err(e) => Some((EXIT_FAILURE, format!("failed to start {}: {e}", argv[0]))),
    };
    let fail_with_tail = |mut r: Report, code: i32, msg: String| {
        r.fail(code, msg);
        let text = log.read();
        let lines: Vec<&str> = child_lines(&text).collect();
        r.output = lines[lines.len().saturating_sub(FAILURE_TAIL)..]
            .iter()
            .map(|s| s.to_string())
            .collect();
        r
    };
    if let Some((EXIT_USAGE, msg)) = &remote {
        return fail_with_tail(r, EXIT_USAGE, msg.clone());
    }
    let log_text = log.read();
    let (autotest, shots) = parse_verify(&log_text);
    let saves = parse_verify_saves(&log_text);
    let Some(autotest) = autotest else {
        let why = remote.map_or_else(|| "remote exit 0".to_string(), |(_, m)| m);
        return fail_with_tail(r, EXIT_FAILURE, format!("no autotest.json reported ({why})"));
    };
    let sources: Vec<String> = std::iter::once(autotest).chain(shots).collect();
    if let Some(bad) = sources
        .iter()
        .chain(saves.iter())
        .find(|p| !verify::is_safe_remote_file(p))
    {
        return fail_with_tail(r, EXIT_FAILURE, format!("unsafe remote path '{bad}'"));
    }
    if let Err(e) = std::fs::create_dir_all(&out_dir) {
        r.fail(
            EXIT_FAILURE,
            format!("cannot create {}: {e}", out_dir.display()),
        );
        return r;
    }
    let scp = scp_argv(host, &sources, &out_dir);
    match log.run(root, &scp, &[]) {
        Ok(st) if st.success() => {}
        Ok(st) => {
            let code = st.code().map_or("signal".into(), |c| c.to_string());
            return fail_with_tail(r, EXIT_FAILURE, format!("scp from {host} failed (exit {code})"));
        }
        Err(e) => return fail_with_tail(r, EXIT_FAILURE, format!("failed to start scp: {e}")),
    }
    if !saves.is_empty() {
        let saves_out_dir = out_dir.join("saves");
        if let Err(e) = std::fs::create_dir_all(&saves_out_dir) {
            r.fail(
                EXIT_FAILURE,
                format!("cannot create {}: {e}", saves_out_dir.display()),
            );
            return r;
        }
        let saves_scp = scp_argv(host, &saves, &saves_out_dir);
        match log.run(root, &saves_scp, &[]) {
            Ok(st) if st.success() => {}
            Ok(st) => {
                let code = st.code().map_or("signal".into(), |c| c.to_string());
                return fail_with_tail(
                    r,
                    EXIT_FAILURE,
                    format!("scp saves from {host} failed (exit {code})"),
                );
            }
            Err(e) => return fail_with_tail(r, EXIT_FAILURE, format!("failed to start scp: {e}")),
        }
        let local_saves: Vec<String> = saves
            .iter()
            .map(|s| saves_out_dir.join(s.rsplit('/').next().unwrap_or(s)))
            .filter(|p| p.is_file())
            .map(|p| p.display().to_string())
            .collect();
        r.set("saves", local_saves);
    }
    let local = |remote: &str| out_dir.join(remote.rsplit('/').next().unwrap_or(remote));
    let json_path = local(&sources[0]);
    r.set("autotest_json", json_path.display().to_string());
    let screenshots: Vec<String> = sources[1..]
        .iter()
        .map(|s| local(s))
        .filter(|p| p.is_file())
        .map(|p| p.display().to_string())
        .collect();
    r.set("screenshots", screenshots);
    let doc = std::fs::read_to_string(&json_path)
        .map_err(|e| e.to_string())
        .and_then(|t| serde_json::from_str::<Value>(&t).map_err(|e| e.to_string()));
    let (orphans, eval) = match doc {
        Ok(d) => {
            let orphans = d.get("orphans").and_then(Value::as_u64).unwrap_or(0);
            r.set("git_sha", d.get("git_sha").cloned().unwrap_or(Value::Null));
            r.set("orphans", orphans);
            let ev = verify::evaluate(&d, "verify", &plan.scenes, &plan.thresholds);
            (orphans, ev)
        }
        Err(e) => (0, Err(e)),
    };
    let eval = match eval {
        Ok(e) => e,
        Err(e) => {
            r.set("overall_pass", false);
            return fail_with_tail(r, EXIT_FAILURE, format!("bad autotest.json: {e}"));
        }
    };
    let overall_pass = eval.overall_pass && orphans == 0;
    r.set("overall_pass", overall_pass);
    r.set("scenes", eval.scenes);
    if !overall_pass {
        let mut msg = if eval.failed.is_empty() {
            String::new()
        } else {
            format!("golden scenes failed: {}", eval.failed.join(", "))
        };
        if orphans > 0 {
            if !msg.is_empty() {
                msg.push_str("; ");
            }
            msg.push_str(&format!("orphan_processes: {orphans}"));
        }
        r.fail(EXIT_FAILURE, msg);
    } else if let Some((code, msg)) = remote {
        return fail_with_tail(r, code, msg);
    }
    r
}

#[derive(Debug, Clone, serde::Deserialize, serde::Serialize)]
pub struct XrGoldenEntry {
    pub id: String,
    pub archive: String,
    pub rel_path: String,
    pub size: u64,
    pub sha256: String,
}

#[derive(Debug, Clone, serde::Deserialize, serde::Serialize)]
pub struct XrGoldenManifest {
    pub version: u32,
    pub entries: Vec<XrGoldenEntry>,
}

fn is_safe_rel_path(p: &str) -> bool {
    !p.is_empty()
        && !p.starts_with('/')
        && !p.starts_with('\\')
        && !p.contains('\0')
        && !p.split(['/', '\\']).any(|seg| seg.is_empty() || seg == "..")
}

pub fn load_xr_golden_manifest(path: &Path) -> Result<XrGoldenManifest, String> {
    let raw = std::fs::read_to_string(path)
        .map_err(|e| format!("cannot read manifest '{}': {e}", path.display()))?;
    let m: XrGoldenManifest = serde_json::from_str(&raw)
        .map_err(|e| format!("invalid manifest JSON '{}': {e}", path.display()))?;
    if m.version != 1 {
        return Err(format!(
            "unsupported manifest version {} in '{}' (expected 1)",
            m.version,
            path.display()
        ));
    }
    if m.entries.is_empty() {
        return Err(format!("manifest '{}' has no entries", path.display()));
    }
    for e in &m.entries {
        if !is_safe_name(&e.id) {
            return Err(format!("invalid manifest entry id '{}'", e.id));
        }
        if !is_safe_rel_path(&e.archive) || !is_safe_rel_path(&e.rel_path) {
            return Err(format!(
                "invalid relative path in manifest entry '{}' (archive='{}', rel_path='{}')",
                e.id, e.archive, e.rel_path
            ));
        }
        if e.sha256.len() != 64 || !e.sha256.bytes().all(|b| b.is_ascii_hexdigit()) {
            return Err(format!(
                "invalid sha256 digest in manifest entry '{}' (expected 64 hex chars)",
                e.id
            ));
        }
    }
    Ok(m)
}

/// Pure-Rust FIPS 180-4 SHA-256 returning lowercase 64-char hex.
pub fn sha256_hex(data: &[u8]) -> String {
    const K: [u32; 64] = [
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4,
        0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
        0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f,
        0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
        0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc,
        0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
        0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116,
        0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7,
        0xc67178f2,
    ];
    let mut h: [u32; 8] = [
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab,
        0x5be0cd19,
    ];
    let bit_len = (data.len() as u64) * 8;
    let mut padded = Vec::with_capacity(data.len() + 72);
    padded.extend_from_slice(data);
    padded.push(0x80);
    while (padded.len() % 64) != 56 {
        padded.push(0);
    }
    padded.extend_from_slice(&bit_len.to_be_bytes());
    for chunk in padded.chunks_exact(64) {
        let mut w = [0u32; 64];
        for i in 0..16 {
            w[i] = u32::from_be_bytes([
                chunk[4 * i],
                chunk[4 * i + 1],
                chunk[4 * i + 2],
                chunk[4 * i + 3],
            ]);
        }
        for i in 16..64 {
            let s0 = w[i - 15].rotate_right(7) ^ w[i - 15].rotate_right(18) ^ (w[i - 15] >> 3);
            let s1 = w[i - 2].rotate_right(17) ^ w[i - 2].rotate_right(19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16]
                .wrapping_add(s0)
                .wrapping_add(w[i - 7])
                .wrapping_add(s1);
        }
        let [mut a, mut b, mut c, mut d, mut e, mut f, mut g, mut hh] = h;
        for i in 0..64 {
            let s1 = e.rotate_right(6) ^ e.rotate_right(11) ^ e.rotate_right(25);
            let ch = (e & f) ^ ((!e) & g);
            let t1 = hh
                .wrapping_add(s1)
                .wrapping_add(ch)
                .wrapping_add(K[i])
                .wrapping_add(w[i]);
            let s0 = a.rotate_right(2) ^ a.rotate_right(13) ^ a.rotate_right(22);
            let maj = (a & b) ^ (a & c) ^ (b & c);
            let t2 = s0.wrapping_add(maj);
            hh = g;
            g = f;
            f = e;
            e = d.wrapping_add(t1);
            d = c;
            c = b;
            b = a;
            a = t1.wrapping_add(t2);
        }
        h[0] = h[0].wrapping_add(a);
        h[1] = h[1].wrapping_add(b);
        h[2] = h[2].wrapping_add(c);
        h[3] = h[3].wrapping_add(d);
        h[4] = h[4].wrapping_add(e);
        h[5] = h[5].wrapping_add(f);
        h[6] = h[6].wrapping_add(g);
        h[7] = h[7].wrapping_add(hh);
    }
    let mut out = String::with_capacity(64);
    for word in h {
        use std::fmt::Write;
        let _ = write!(out, "{word:08x}");
    }
    out
}

pub fn base64_decode(s: &str) -> Result<Vec<u8>, String> {
    let val = |b: u8| -> Result<u8, String> {
        match b {
            b'A'..=b'Z' => Ok(b - b'A'),
            b'a'..=b'z' => Ok(b - b'a' + 26),
            b'0'..=b'9' => Ok(b - b'0' + 52),
            b'+' => Ok(62),
            b'/' => Ok(63),
            _ => Err(format!("invalid base64 byte 0x{b:02x}")),
        }
    };
    let clean: Vec<u8> = s.bytes().filter(|b| !b.is_ascii_whitespace()).collect();
    if !clean.len().is_multiple_of(4) {
        return Err(format!("invalid base64 length {}", clean.len()));
    }
    let mut out = Vec::with_capacity(clean.len() / 4 * 3);
    for chunk in clean.chunks_exact(4) {
        let a = val(chunk[0])?;
        let b = val(chunk[1])?;
        out.push((a << 2) | (b >> 4));
        if chunk[2] != b'=' {
            let c = val(chunk[2])?;
            out.push((b << 4) | (c >> 2));
            if chunk[3] != b'=' {
                let d = val(chunk[3])?;
                out.push((c << 6) | d);
            }
        } else if chunk[3] != b'=' {
            return Err("invalid base64 padding".into());
        }
    }
    Ok(out)
}

#[cfg(test)]
pub fn base64_encode(data: &[u8]) -> String {
    const TABLE: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = String::with_capacity(data.len().div_ceil(3) * 4);
    for chunk in data.chunks(3) {
        let b0 = chunk[0] as usize;
        let b1 = chunk.get(1).copied().unwrap_or(0) as usize;
        let b2 = chunk.get(2).copied().unwrap_or(0) as usize;
        let n = (b0 << 16) | (b1 << 8) | b2;
        out.push(TABLE[(n >> 18) & 63] as char);
        out.push(TABLE[(n >> 12) & 63] as char);
        out.push(if chunk.len() > 1 {
            TABLE[(n >> 6) & 63] as char
        } else {
            '='
        });
        out.push(if chunk.len() > 2 {
            TABLE[n & 63] as char
        } else {
            '='
        });
    }
    out
}

pub fn xr_golden_script(game_dir_word: &str, manifest: &XrGoldenManifest) -> String {
    let manifest_json = sh_quote(&serde_json::to_string(&manifest.entries).unwrap_or_default());
    format!(
        r#"{PATH_EXPORT}
prereq() {{ echo "xr-dev: $*" >&2; exit {EXIT_PREREQ}; }}
GAME_DIR={game_dir_word}
[ -d "$GAME_DIR" ] || prereq "game dir $GAME_DIR missing"
PY_BIN=$(command -v python3 || true)
[ -n "$PY_BIN" ] || prereq "python3 not found on the runner"
"$PY_BIN" - "$GAME_DIR" {manifest_json} <<'XR_GOLDEN_PY_EOF'
import base64, hashlib, json, os, subprocess, sys, tempfile

game_dir = sys.argv[1]
entries = json.loads(sys.argv[2])
home = os.environ.get("HOME", "")
arch = os.uname().machine
cands = []
for a in ("x86_64", arch):
    for cfg in ("Release", "Debug", "AsanUbsan"):
        p = os.path.join(home, "openxray", "bin", a, cfg, "xrUnpack")
        if p not in cands:
            cands.append(p)
xr_unpack = next((p for p in cands if os.path.isfile(p) and os.access(p, os.X_OK)), None)
if xr_unpack is None:
    sys.stderr.write("xr-dev: xrUnpack not found (searched: %s)\n" % ", ".join(cands))
    sys.exit({EXIT_PREREQ})

by_archive = {{}}
for e in entries:
    by_archive.setdefault(e["archive"], []).append(e)

def cleanup_tree(root):
    for dirpath, dirnames, filenames in os.walk(root, topdown=False):
        for fn in filenames:
            try:
                os.unlink(os.path.join(dirpath, fn))
            except OSError:
                pass
        for dn in dirnames:
            try:
                os.rmdir(os.path.join(dirpath, dn))
            except OSError:
                pass
    try:
        os.rmdir(root)
    except OSError:
        pass

def find_rel(base, rel):
    exact = os.path.join(base, rel)
    if os.path.isfile(exact):
        return exact
    target = rel.replace("\\", "/").lower()
    for dp, _, fns in os.walk(base):
        for fn in fns:
            full = os.path.join(dp, fn)
            if os.path.relpath(full, base).replace("\\", "/").lower() == target:
                return full
    return None

tmp = tempfile.mkdtemp(prefix="xr-golden-")
rc = 0
try:
    for idx, (archive, group) in enumerate(by_archive.items()):
        arc_path = os.path.join(game_dir, archive)
        if not os.path.isfile(arc_path):
            sys.stderr.write("xr-dev: archive missing: %s\n" % arc_path)
            rc = {EXIT_PREREQ}
            break
        out_dir = os.path.join(tmp, "a%d" % idx)
        os.makedirs(out_dir)
        subprocess.run([xr_unpack, arc_path, out_dir], check=True, stdout=subprocess.DEVNULL)
        for e in group:
            f = find_rel(out_dir, e["rel_path"])
            if f is None:
                sys.stderr.write("xr-dev: missing extracted file %s from %s\n" % (e["rel_path"], archive))
                rc = 1
                continue
            with open(f, "rb") as fh:
                data = fh.read()
            digest = hashlib.sha256(data).hexdigest()
            if len(data) != int(e["size"]) or digest != e["sha256"].lower():
                sys.stderr.write(
                    "xr-dev: digest mismatch for %s: got size=%d sha256=%s, expected size=%d sha256=%s\n"
                    % (e["id"], len(data), digest, int(e["size"]), e["sha256"].lower())
                )
                rc = 1
                continue
            sys.stdout.write("@@blob %s %s\n" % (e["id"], base64.b64encode(data).decode("ascii")))
    sys.stdout.write("@@end\n")
    sys.stdout.flush()
finally:
    cleanup_tree(tmp)
sys.exit(rc)
XR_GOLDEN_PY_EOF
"#
    )
}

pub fn parse_xr_golden_blobs(text: &str) -> Result<Vec<(String, Vec<u8>)>, String> {
    let mut blobs = Vec::new();
    for line in child_lines(text) {
        if let Some(rest) = line.strip_prefix("@@blob ") {
            let (id, b64) = rest
                .split_once(' ')
                .ok_or_else(|| format!("malformed @@blob line for '{rest}'"))?;
            let bytes = base64_decode(b64).map_err(|e| format!("bad base64 for '{id}': {e}"))?;
            blobs.push((id.to_string(), bytes));
        }
    }
    Ok(blobs)
}

fn cleanup_local_dir(dir: &Path) {
    if let Ok(entries) = std::fs::read_dir(dir) {
        for e in entries.flatten() {
            let p = e.path();
            if p.is_dir() {
                cleanup_local_dir(&p);
            } else {
                let _ = std::fs::remove_file(&p);
            }
        }
    }
    let _ = std::fs::remove_dir(dir);
}

pub fn verify_xr_golden_blobs(
    manifest: &XrGoldenManifest,
    blobs: &[(String, Vec<u8>)],
) -> Result<Vec<Value>, String> {
    let nanos = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map_or(0, |d| d.as_nanos());
    let tmp = std::env::temp_dir().join(format!("xr-dev-golden-{}-{nanos}", std::process::id()));
    std::fs::create_dir_all(&tmp).map_err(|e| format!("cannot create local temp dir: {e}"))?;

    let res = (|| -> Result<Vec<Value>, String> {
        let mut verified = Vec::with_capacity(manifest.entries.len());
        for (idx, entry) in manifest.entries.iter().enumerate() {
            let Some((_, raw)) = blobs.iter().find(|(id, _)| id == &entry.id) else {
                return Err(format!("missing @@blob for manifest entry '{}'", entry.id));
            };
            let raw_digest = sha256_hex(raw);
            let want = entry.sha256.to_ascii_lowercase();
            if raw.len() as u64 != entry.size || raw_digest != want {
                return Err(format!(
                    "extracted blob mismatch for '{}': got size={} sha256={raw_digest}, expected size={} sha256={want}",
                    entry.id,
                    raw.len(),
                    entry.size
                ));
            }
            let entry_dir = tmp.join(format!("e{idx}"));
            std::fs::create_dir_all(&entry_dir)
                .map_err(|e| format!("cannot create '{}': {e}", entry_dir.display()))?;
            let file_name = Path::new(&entry.rel_path)
                .file_name()
                .and_then(|s| s.to_str())
                .unwrap_or("input.xr");
            let in_path = entry_dir.join(file_name);
            let toml_path = entry_dir.join("unpacked.toml");
            let out_path = entry_dir.join("repacked.xr");
            std::fs::write(&in_path, raw)
                .map_err(|e| format!("cannot write '{}': {e}", in_path.display()))?;

            let unpack_r = crate::xr_formats::run_unpack_xr(
                &entry_dir,
                &PakUnpackXrArgs {
                    input: in_path.clone(),
                    output: Some(toml_path.clone()),
                    kind: XrKindArg::Auto,
                },
            );
            if !unpack_r.ok {
                return Err(format!(
                    "unpack-xr failed for '{}': {}",
                    entry.id,
                    unpack_r.error.unwrap_or_default()
                ));
            }

            let pack_r = crate::xr_formats::run_pack_xr(
                &entry_dir,
                &PakPackXrArgs {
                    input: toml_path.clone(),
                    output: Some(out_path.clone()),
                },
            );
            if !pack_r.ok {
                return Err(format!(
                    "pack-xr failed for '{}': {}",
                    entry.id,
                    pack_r.error.unwrap_or_default()
                ));
            }

            let repacked = std::fs::read(&out_path)
                .map_err(|e| format!("cannot read '{}': {e}", out_path.display()))?;
            let repacked_digest = sha256_hex(&repacked);
            if repacked.len() as u64 != entry.size || repacked_digest != want {
                return Err(format!(
                    "round-trip SHA-256 mismatch for '{}': got size={} sha256={repacked_digest}, expected size={} sha256={want}",
                    entry.id,
                    repacked.len(),
                    entry.size
                ));
            }
            verified.push(json!({
                "id": entry.id,
                "size": repacked.len(),
                "sha256": repacked_digest,
                "roundtrip_ok": true,
            }));
        }
        Ok(verified)
    })();

    cleanup_local_dir(&tmp);
    res
}

fn run_hal_xr_golden(cwd: &Path, root: &Path, host: &str, label: &str, args: &HalXrGoldenArgs) -> Report {
    let game_word = match crate::verify::remote_dir_word(&args.game_dir) {
        Ok(w) => w,
        Err(msg) => {
            let mut r = Report::usage(label, msg);
            r.set("host", host);
            return r;
        }
    };
    let manifest_path = if args.manifest.is_absolute() {
        args.manifest.clone()
    } else {
        let from_cwd = cwd.join(&args.manifest);
        if from_cwd.is_file() {
            from_cwd
        } else {
            root.join(&args.manifest)
        }
    };
    let manifest = match load_xr_golden_manifest(&manifest_path) {
        Ok(m) => m,
        Err(msg) => {
            let mut r = Report::usage(label, msg);
            r.set("host", host);
            return r;
        }
    };
    let script = xr_golden_script(&game_word, &manifest);
    let (mut r, text) = execute(root, host, label, &script);
    r.set("game_dir", args.game_dir.as_str());
    r.set("manifest", args.manifest.display().to_string());
    if !r.ok {
        return r;
    }
    let blobs = match parse_xr_golden_blobs(&text) {
        Ok(b) => b,
        Err(msg) => {
            r.fail(EXIT_FAILURE, msg);
            return r;
        }
    };
    match verify_xr_golden_blobs(&manifest, &blobs) {
        Ok(entries) => {
            r.set("files_verified", entries.len());
            r.set("entries", entries);
        }
        Err(msg) => {
            r.fail(EXIT_FAILURE, msg);
        }
    }
    r
}

/// Run `differential_oracle_probe` for two presets on `hal`.
pub fn diff_script(ref_preset: &str, cand_preset: &str, seed: u32) -> String {
    let ref_dir = remote_build_dir(ref_preset);
    let cand_dir = remote_build_dir(cand_preset);
    format!(
        r#"{PATH_EXPORT}
REF_BIN="{ref_dir}/{PROBE_REL_PATH}"
CAND_BIN="{cand_dir}/{PROBE_REL_PATH}"
[ -x "$REF_BIN" ] || {{ echo "xr-dev: missing probe binary $REF_BIN (run: xr-dev hal build --preset {ref_preset} --target differential_oracle_probe)" >&2; exit {EXIT_PREREQ}; }}
[ -x "$CAND_BIN" ] || {{ echo "xr-dev: missing probe binary $CAND_BIN (run: xr-dev hal build --preset {cand_preset} --target differential_oracle_probe)" >&2; exit {EXIT_PREREQ}; }}
errf=$(mktemp) || exit 1
trap 'rm -f "$errf"' EXIT
echo @@ref
"$REF_BIN" --seed {seed} 2>"$errf" || {{ cat "$errf" >&2; exit 1; }}
echo @@cand
"$CAND_BIN" --seed {seed} 2>"$errf" || {{ cat "$errf" >&2; exit 1; }}
echo @@end"#
    )
}

/// Run `differential_oracle_probe` on a Mac host (`~/build/openxray/...`).
pub fn mac_diff_script(seed: u32) -> String {
    format!(
        r#"export PATH="/opt/homebrew/bin:$PATH"
MAC_BIN="{}/{PROBE_REL_PATH}"
[ -x "$MAC_BIN" ] || {{ echo "xr-dev: missing probe binary $MAC_BIN (run: xr-dev mac build --target differential_oracle_probe)" >&2; exit {EXIT_PREREQ}; }}
errf=$(mktemp) || exit 1
trap 'rm -f "$errf"' EXIT
echo @@mac
"$MAC_BIN" --seed {seed} 2>"$errf" || {{ cat "$errf" >&2; exit 1; }}
echo @@end"#,
        air15::REMOTE_BUILD_DIR
    )
}

fn validate_diff(
    cwd: &Path,
    args: &HalDiffArgs,
    env: &dyn Fn(&str) -> Option<String>,
) -> Result<(), String> {
    if !args.eps.is_finite() || args.eps < 0.0 {
        return Err(format!(
            "invalid --eps '{}' (must be finite >= 0)",
            args.eps
        ));
    }
    if let Some(mac) = &args.with_mac
        && !is_safe_host(mac)
    {
        return Err(format!(
            "invalid --with-mac host name '{mac}' (an ssh alias such as air13 or air15)"
        ));
    }
    for (flag, preset) in [
        ("--ref-preset", args.ref_preset.as_str()),
        ("--cand-preset", args.cand_preset.as_str()),
    ] {
        if !is_safe_name(preset) {
            return Err(format!("invalid {flag} '{preset}'"));
        }
        if !preset.starts_with("linux-") {
            return Err(format!(
                "Linux hal diff accepts only linux-* presets for {flag}, got '{preset}'"
            ));
        }
        if let Some(root) = find_presets_root(cwd) {
            presets::load(&root, preset, env).map_err(|e| e.to_string())?;
        }
    }
    Ok(())
}

fn parse_section_json(text: &str, key: &str, side: &str) -> Result<Value, String> {
    let lines = sections(text)
        .remove(key)
        .ok_or_else(|| format!("missing @@{key} output from {side} probe"))?;
    let body = lines.join("\n");
    serde_json::from_str::<Value>(&body)
        .map_err(|e| format!("malformed JSON from {side} probe ({e})"))
}

fn run_hal_diff(
    cwd: &Path,
    root: &Path,
    host: &str,
    label: &str,
    args: &HalDiffArgs,
    env: &dyn Fn(&str) -> Option<String>,
) -> Report {
    if let Err(msg) = validate_diff(cwd, args, env) {
        let mut r = Report::usage(label, msg);
        r.set("host", host);
        r.set("ref_preset", args.ref_preset.as_str());
        r.set("cand_preset", args.cand_preset.as_str());
        return r;
    }

    let script = diff_script(&args.ref_preset, &args.cand_preset, args.seed);
    let (mut r, text) = execute(root, host, label, &script);
    r.set("ref_preset", args.ref_preset.as_str());
    r.set("cand_preset", args.cand_preset.as_str());
    r.set("eps", args.eps);
    r.set("seed", args.seed);
    if !r.ok {
        return r;
    }

    let ref_doc = match parse_section_json(&text, "ref", &args.ref_preset) {
        Ok(v) => v,
        Err(msg) => {
            r.fail(EXIT_USAGE, msg);
            return r;
        }
    };
    let cand_doc = match parse_section_json(&text, "cand", &args.cand_preset) {
        Ok(v) => v,
        Err(msg) => {
            r.fail(EXIT_USAGE, msg);
            return r;
        }
    };

    let verdict = match diff::compare_probes(&ref_doc, &cand_doc, args.eps) {
        Ok(v) => v,
        Err(msg) => {
            r.fail(EXIT_USAGE, msg);
            return r;
        }
    };
    diff::apply_verdict(&mut r, &verdict);

    let mut fail_msgs = Vec::new();
    if verdict.mismatch_count > 0 {
        fail_msgs.push(format!(
            "{} mismatch(es) between {} and {}",
            verdict.mismatch_count, args.ref_preset, args.cand_preset
        ));
    }

    if let Some(mac_host) = &args.with_mac {
        let mac_label = format!("hal diff {mac_host}");
        let (mac_r, mac_text) = execute(root, mac_host, &mac_label, &mac_diff_script(args.seed));
        if !mac_r.ok {
            r.fail(
                mac_r.exit_code,
                mac_r
                    .error
                    .unwrap_or_else(|| format!("Mac probe failed on {mac_host}")),
            );
            if !mac_r.output.is_empty() {
                r.output = mac_r.output;
            }
            return r;
        }
        let mac_doc = match parse_section_json(&mac_text, "mac", mac_host) {
            Ok(v) => v,
            Err(msg) => {
                r.fail(EXIT_USAGE, msg);
                return r;
            }
        };
        let mac_verdict = match diff::compare_probes(&ref_doc, &mac_doc, args.eps) {
            Ok(v) => v,
            Err(msg) => {
                r.fail(EXIT_USAGE, msg);
                return r;
            }
        };
        r.set(
            "mac",
            json!({
                "host": mac_host,
                "cases_compared": mac_verdict.cases_compared,
                "mismatch_count": mac_verdict.mismatch_count,
                "mismatches": mac_verdict.mismatches,
                "ref_crc32": mac_verdict.ref_crc32,
                "mac_crc32": mac_verdict.cand_crc32,
            }),
        );
        if mac_verdict.mismatch_count > 0 {
            fail_msgs.push(format!(
                "{} mismatch(es) between {} and {mac_host}",
                mac_verdict.mismatch_count, args.ref_preset
            ));
        }
    }

    if !fail_msgs.is_empty() {
        r.fail(EXIT_FAILURE, fail_msgs.join("; "));
    }
    r
}

fn run_hal_qa(root: &Path, host: &str, label: &str, args: &HalQaArgs) -> Report {
    let plan = match qa::validate(args) {
        Ok(p) => p,
        Err(msg) => {
            let mut r = Report::usage(label, msg);
            r.set("host", host);
            return r;
        }
    };
    let script = qa::qa_script(&plan, PATH_EXPORT);
    let (mut r, text) = execute(root, host, label, &script);
    r.set("preset", plan.preset.as_str());
    r.set("renderer", plan.renderer.as_str());
    r.set("game_dir", plan.game_dir.as_str());
    if let Ok(doc) = qa::parse_qa_json(&text) {
        qa::evaluate_report(&mut r, &plan, &doc);
    } else if r.ok {
        r.fail(EXIT_USAGE, "missing @@qa_json output from hal qa runner");
    }
    r
}

/// Run `cmd` on the runner `host`. The host is validated here as well as in
/// clap: it may come from `$XR_DEV_HAL_HOST`, which clap never sees.
pub fn run(
    cwd: &Path,
    host: &str,
    cmd: &HalCommand,
    env: &dyn Fn(&str) -> Option<String>,
) -> Report {
    let sub = subcommand_name(cmd);
    let label = format!("hal {sub}");
    if !is_safe_host(host) {
        let mut r = Report::usage(
            label,
            format!("invalid host name '{host}' (an ssh alias such as hal or hal9000)"),
        );
        r.set("host", host);
        return r;
    }
    let root = find_repo_root(cwd);
    match cmd {
        HalCommand::Status => {
            let (mut r, text) = execute(&root, host, &label, &status_script());
            if r.ok {
                r.details.extend(parse_status(&text));
            }
            r
        }
        HalCommand::Sync { branch } => {
            air15::run_sync(&root, host, &label, branch.as_deref(), &sync_script)
        }
        HalCommand::Build(args) => {
            let resolved = match validate_build(cwd, args, env) {
                Ok(p) => p,
                Err(msg) => {
                    let mut r = Report::usage(label, msg);
                    r.set("host", host);
                    r.set("preset", args.preset.as_str());
                    return r;
                }
            };
            let remote_env = resolved
                .map(|p| p.sh_environment(REMOTE_SRC))
                .unwrap_or_default();
            let script = build_script(&args.preset, &args.opts, &remote_env);
            let (mut r, text) = execute(&root, host, &label, &script);
            r.set("preset", args.preset.as_str());
            r.set("binary_dir", display_build_dir(&args.preset));
            if let Some(t) = &args.opts.target {
                r.set("target", t.as_str());
            }
            match args.opts.jobs {
                Some(JobsArg::Fixed(j)) => r.set("jobs", j),
                Some(JobsArg::Auto) | None => r.set("jobs", "auto"),
            }
            let names: Vec<&str> = remote_env.iter().map(|(k, _)| k.as_str()).collect();
            r.set("environment", names);
            finish_build(&mut r, &text, args.opts.errors_only);
            r
        }
        HalCommand::Test(args) => {
            let filter = if args.all {
                None
            } else {
                args.module.as_deref()
            };
            let preset = ctest::select_preset(args, "linux");
            if let Err(msg) = validate_test(cwd, preset, env) {
                let mut r = Report::usage(label, msg);
                r.set("host", host);
                r.set("preset", preset);
                return r;
            }
            if let Some(m) = filter
                && !is_safe_name(m)
            {
                let mut r = Report::usage(label, format!("invalid module name '{m}'"));
                r.set("host", host);
                r.set("preset", preset);
                return r;
            }
            let (mut r, text) = execute(
                &root,
                host,
                &label,
                &test_script(preset, filter, args.include_flaky, args.no_symbolizer),
            );
            r.set("preset", preset);
            r.set("binary_dir", display_build_dir(preset));
            if let Some(m) = filter {
                r.set("module", m);
            }
            finish_test(&mut r, host, &text, args.include_flaky);
            r
        }
        HalCommand::Diff(args) => run_hal_diff(cwd, &root, host, &label, args, env),
        HalCommand::Qa(args) => run_hal_qa(&root, host, &label, args),
        HalCommand::Fuzz(args) => fuzz::run_hal_fuzz(cwd, &root, host, &label, args, env),
        HalCommand::XrGolden(args) => run_hal_xr_golden(cwd, &root, host, &label, args),
        HalCommand::Verify(args) => run_hal_verify(cwd, &root, host, &label, args),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::air15::{NEVER_INDEX, parse_sync, ssh_argv};
    use crate::cli::TestArgs;
    use crate::presets;
    use crate::runner::LOG_DIR;
    use std::path::PathBuf;
    use std::process::{Command, Stdio};

    /// Drops the leading PATH_EXPORT so a script run under local `sh` sees
    /// exactly the PATH the test passes (this host may have /usr/local/bin/cmake).
    fn without_local_path(script: &str) -> &str {
        script
            .strip_prefix(PATH_EXPORT)
            .expect("hal scripts start with PATH_EXPORT")
    }

    fn tmp(tag: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("xr-dev-hal-{tag}-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&d);
        std::fs::create_dir_all(&d).unwrap();
        d
    }

    fn build_args(preset: &str, target: Option<&str>, jobs: Option<JobsArg>) -> HalBuildArgs {
        HalBuildArgs {
            preset: preset.into(),
            opts: BuildOpts {
                target: target.map(String::from),
                jobs,
                errors_only: false,
            },
        }
    }

    #[test]
    fn hal_host_resolution() {
        let none = |_: &str| None;
        let set = |v: &'static str| move |k: &str| (k == HAL_HOST_ENV).then(|| v.to_string());
        assert_eq!(hal_host(None, &none), "hal");
        assert_eq!(hal_host(None, &set("hal9000")), "hal9000");
        assert_eq!(hal_host(None, &set("")), "hal", "empty env is unset");
        assert_eq!(hal_host(Some("hal9000"), &set("other")), "hal9000");
        // The Mac env var does not leak into hal.
        let mac = |k: &str| (k == air15::MAC_HOST_ENV).then(|| "air15".to_string());
        assert_eq!(hal_host(None, &mac), "hal");
    }

    #[test]
    fn invalid_host_or_input_is_rejected_before_ssh() {
        let cwd = tmp("host");
        let env = |_: &str| None;
        for bad in ["-oProxyCommand=x", "../bad", "", ".x", "a b"] {
            for cmd in [
                HalCommand::Status,
                HalCommand::Sync {
                    branch: Some("main".into()),
                },
                HalCommand::Build(build_args("linux-headless-debug", None, None)),
                HalCommand::Test(TestArgs::default()),
                HalCommand::Diff(HalDiffArgs {
                    ref_preset: "linux-headless-debug".into(),
                    cand_preset: "linux-release".into(),
                    with_mac: None,
                    eps: 1e-5,
                    seed: 0x5852_4159,
                }),
                HalCommand::Fuzz(crate::cli::HalFuzzArgs {
                    target: "all".into(),
                    seconds: 60,
                }),
            ] {
                let r = run(&cwd, bad, &cmd, &env);
                assert_eq!(r.exit_code, EXIT_USAGE, "{bad:?}");
                assert!(r.error.as_deref().unwrap().contains("invalid host name"));
                assert_eq!(r.command, format!("hal {}", subcommand_name(&cmd)));
                assert_eq!(r.details["host"], bad);
            }
        }
        // Bad preset / target / module / branch / with-mac: usage errors, still no ssh.
        for cmd in [
            HalCommand::Build(build_args("macos-arm64-debug", None, None)),
            HalCommand::Build(build_args("linux-x;id", None, None)),
            HalCommand::Build(build_args("linux-headless-debug", Some("$(id)"), None)),
            HalCommand::Test(TestArgs {
                module: Some("core;id".into()),
                ..TestArgs::default()
            }),
            HalCommand::Test(TestArgs {
                preset: Some("macos-arm64-debug".into()),
                ..TestArgs::default()
            }),
            HalCommand::Test(TestArgs {
                preset: Some("linux-x;id".into()),
                ..TestArgs::default()
            }),
            HalCommand::Sync {
                branch: Some("a..b".into()),
            },
            HalCommand::Diff(HalDiffArgs {
                ref_preset: "macos-arm64-debug".into(),
                cand_preset: "linux-release".into(),
                with_mac: None,
                eps: 1e-5,
                seed: 1,
            }),
            HalCommand::Diff(HalDiffArgs {
                ref_preset: "linux-headless-debug".into(),
                cand_preset: "linux-release".into(),
                with_mac: Some("-oProxyCommand=x".into()),
                eps: 1e-5,
                seed: 1,
            }),
            HalCommand::Qa(HalQaArgs {
                preset: crate::qa::DEFAULT_QA_PRESET.into(),
                renderer: "renderer_unknown".into(),
                scenario: "all".into(),
                game_dir: crate::qa::DEFAULT_QA_GAME_DIR.into(),
                timeout: crate::qa::DEFAULT_QA_TIMEOUT,
            }),
        ] {
            let r = run(&cwd, "hal", &cmd, &env);
            assert_eq!(r.exit_code, EXIT_USAGE, "{cmd:?}");
        }
        assert!(!cwd.join(LOG_DIR).exists(), "no log, no ssh");
        std::fs::remove_dir_all(&cwd).unwrap();
    }

    #[test]
    fn build_policy_accepts_only_linux_presets() {
        let env = |_: &str| None;
        let nowhere = tmp("policy");
        let ok = |a: HalBuildArgs| validate_build(&nowhere, &a, &env);
        assert!(ok(build_args("linux-headless-debug", Some("xrCore"), None)).is_ok());
        assert!(ok(build_args("linux-asan-ubsan", None, Some(JobsArg::Fixed(4)))).is_ok());
        assert!(ok(build_args("linux-fuzzer", Some("fuzz_targets"), Some(JobsArg::Auto))).is_ok());
        assert!(ok(build_args("linux-release", Some("xr_3da"), None)).is_ok());
        let err = ok(build_args("macos-arm64-debug", None, None)).unwrap_err();
        assert_eq!(
            err,
            "Linux build accepts only linux-* presets, got 'macos-arm64-debug'"
        );
        for bad in ["linux-x;id", "-linux", "linux x", "linux/../x", ""] {
            let err = ok(build_args(bad, None, None)).unwrap_err();
            assert!(err.starts_with("invalid preset name"), "{bad}: {err}");
        }
        for bad in ["$(id)", "-x", "a b", "a/b"] {
            let err = ok(build_args("linux-release", Some(bad), None)).unwrap_err();
            assert!(err.starts_with("invalid target name"), "{bad}: {err}");
        }
        std::fs::remove_dir_all(&nowhere).unwrap();
    }

    #[test]
    fn build_policy_checks_local_presets_when_present() {
        let root = tmp("presets");
        std::fs::write(
            root.join(presets::PRESETS_FILE),
            r#"{"configurePresets":[{"name":"linux-headless-debug","binaryDir":"b"}]}"#,
        )
        .unwrap();
        let env = |_: &str| None;
        let p = validate_build(&root, &build_args("linux-headless-debug", None, None), &env);
        assert_eq!(p.unwrap().unwrap().name, "linux-headless-debug");
        let err =
            validate_build(&root, &build_args("linux-release", None, None), &env).unwrap_err();
        assert!(err.contains("not found"), "{err}");
        std::fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn jobs_default_to_10_and_flag_overrides() {
        assert_eq!(effective_jobs(&BuildOpts::default()), 10);
        let four = BuildOpts {
            jobs: Some(JobsArg::Fixed(4)),
            ..BuildOpts::default()
        };
        assert_eq!(effective_jobs(&four), 4);
        let auto = BuildOpts {
            jobs: Some(JobsArg::Auto),
            ..BuildOpts::default()
        };
        assert_eq!(effective_jobs(&auto), 10);

        let s = build_script("linux-headless-debug", &BuildOpts::default(), &[]);
        assert!(s.contains("--jobserver-auth=fifo:$_xr_fifo"), "{s}");
        assert!(s.contains(r#"cmake --build "$B" -- -l 12 || exit 1"#), "{s}");
        assert!(
            s.contains(r#"cmake --build "$B" --parallel 10 || exit 1"#),
            "{s}"
        );
        let opts = BuildOpts {
            target: Some("xrCore".into()),
            jobs: Some(JobsArg::Fixed(4)),
            errors_only: true,
        };
        let s = build_script("linux-headless-debug", &opts, &[]);
        assert!(s.ends_with(r#"cmake --build "$B" --target xrCore --parallel 4 || exit 1"#));
    }

    #[cfg(unix)]
    #[test]
    fn build_script_uses_fifo_when_ninja_ge_1_12_and_falls_back_otherwise() {
        use std::os::unix::fs::PermissionsExt;
        let home = tmp("build-fifo");
        let bin = home.join("fakebin");
        std::fs::create_dir_all(home.join("openxray")).unwrap();
        std::fs::create_dir_all(home.join(".local/state/node-ctl")).unwrap();
        std::fs::create_dir_all(&bin).unwrap();
        std::fs::write(home.join("openxray/CMakePresets.json"), "{}").unwrap();
        let fifo = home.join(".local/state/node-ctl/jobserver.fifo");
        assert!(
            Command::new("mkfifo")
                .arg(&fifo)
                .status()
                .unwrap()
                .success()
        );

        let fake_cmake = bin.join("cmake");
        std::fs::write(
            &fake_cmake,
            "#!/bin/sh\n\
             echo \"cmake $* | MAKEFLAGS=${MAKEFLAGS:-unset}\" >> \"$HOME/calls\"\n\
             if [ \"$1\" = -S ]; then : > \"$4/CMakeCache.txt\"; fi\n\
             exit 0\n",
        )
        .unwrap();
        std::fs::set_permissions(&fake_cmake, std::fs::Permissions::from_mode(0o755)).unwrap();

        let fake_ninja = bin.join("ninja");
        let run_with_ninja = |ver: &str| {
            std::fs::write(&fake_ninja, format!("#!/bin/sh\necho '{ver}'\n")).unwrap();
            std::fs::set_permissions(&fake_ninja, std::fs::Permissions::from_mode(0o755)).unwrap();
            let script = build_script("linux-headless-debug", &BuildOpts::default(), &[]);
            let st = Command::new("sh")
                .args(["-c", without_local_path(&script)])
                .env("HOME", &home)
                .env("PATH", format!("{}:/usr/bin:/bin", bin.display()))
                .env_remove("MAKEFLAGS")
                .stdout(Stdio::null())
                .status()
                .unwrap();
            assert!(st.success());
            let calls = std::fs::read_to_string(home.join("calls")).unwrap();
            std::fs::remove_file(home.join("calls")).unwrap();
            calls
        };

        let ok_calls = run_with_ninja("1.12.1");
        let last_ok = ok_calls.lines().last().unwrap();
        assert!(
            last_ok.contains("-- -l 12")
                && last_ok.contains(&format!("MAKEFLAGS=--jobserver-auth=fifo:{}", fifo.display())),
            "expected jobserver build:\n{ok_calls}"
        );
        assert!(!last_ok.contains("--parallel"), "{ok_calls}");

        let old_calls = run_with_ninja("1.10.2");
        let last_old = old_calls.lines().last().unwrap();
        assert!(
            last_old.contains("--parallel 10") && last_old.ends_with("MAKEFLAGS=unset"),
            "expected fallback --parallel 10:\n{old_calls}"
        );

        std::fs::remove_dir_all(&home).unwrap();
    }

    #[test]
    fn build_script_uses_per_preset_dir_and_local_bin_path() {
        let s = build_script("linux-asan-ubsan", &BuildOpts::default(), &[]);
        assert!(s.starts_with(r#"export PATH="/usr/local/bin:$PATH""#));
        assert!(s.contains("\nB=\"$HOME/build/openxray-linux-asan-ubsan\"\n"));
        assert!(s.contains(
            r#"cmake -S "$HOME/openxray" -B "$B" $fresh --preset linux-asan-ubsan || exit 1"#
        ));
        assert!(s.contains(r#"[ -f "$HOME/openxray/CMakePresets.json" ] ||"#));
        assert!(s.contains("command -v cmake >/dev/null 2>&1 ||"));
        assert!(s.contains(r#"[ "$HOME/openxray/CMakePresets.json" -nt "$B/CMakeCache.txt" ]"#));
        assert!(!s.contains("/opt/homebrew"));
        assert!(!s.contains(NEVER_INDEX));
        assert_eq!(
            remote_build_dir("linux-release"),
            "$HOME/build/openxray-linux-release"
        );
        assert_eq!(
            display_build_dir("linux-release"),
            "~/build/openxray-linux-release"
        );
    }

    #[test]
    fn build_script_exports_remote_home_env() {
        let p = presets::resolve(
            crate::build::tests::PRESETS_FIXTURE,
            Path::new("/home/claude/xray"),
            "linux-headless-debug",
            &|k: &str| (k == "HOME").then(|| "/home/claude".to_string()),
        )
        .unwrap();
        let s = build_script(
            "linux-headless-debug",
            &BuildOpts::default(),
            &p.sh_environment(REMOTE_SRC),
        );
        assert!(
            s.contains("\nexport CCACHE_DIR=\"${HOME}/.cache/ccache\"\n"),
            "{s}"
        );
        assert!(s.contains(
            "\nexport CCACHE_SLOPPINESS=\"pch_defines,time_macros,include_file_mtime,include_file_ctime\"\n"
        ));
        assert!(!s.contains("/home/claude"), "local HOME must not leak");
        assert!(s.find("export CCACHE_DIR").unwrap() < s.find("cmake -S").unwrap());
    }

    /// Runs the real build script under local `sh` with a fake `cmake` and a
    /// temp HOME: configure only when needed, `--fresh` on marker mismatch,
    /// separate dirs per preset, env reaching `cmake --build`.
    #[cfg(unix)]
    #[test]
    fn build_script_configures_only_when_needed() {
        use std::os::unix::fs::PermissionsExt;
        let home = tmp("build-sim");
        let bin = home.join("fakebin");
        std::fs::create_dir_all(home.join("openxray")).unwrap();
        std::fs::create_dir_all(&bin).unwrap();
        std::fs::write(home.join("openxray/CMakePresets.json"), "{}").unwrap();
        let fake = bin.join("cmake");
        std::fs::write(
            &fake,
            "#!/bin/sh\n\
             echo \"cmake $* | SLOPPINESS=${CCACHE_SLOPPINESS:-unset}\" >> \"$HOME/calls\"\n\
             if [ \"$1\" = -S ]; then : > \"$4/CMakeCache.txt\"; fi\n\
             exit 0\n",
        )
        .unwrap();
        std::fs::set_permissions(&fake, std::fs::Permissions::from_mode(0o755)).unwrap();
        let env = vec![(
            "CCACHE_SLOPPINESS".to_string(),
            "\"pch_defines\"".to_string(),
        )];
        let run = |preset: &str| {
            let script = build_script(preset, &BuildOpts::default(), &env);
            let st = Command::new("sh")
                .args(["-c", without_local_path(&script)])
                .env("HOME", &home)
                .env("PATH", format!("{}:/usr/bin:/bin", bin.display()))
                .stdout(Stdio::null())
                .status()
                .unwrap();
            assert!(st.success());
            let calls = std::fs::read_to_string(home.join("calls")).unwrap();
            std::fs::remove_file(home.join("calls")).unwrap();
            calls
        };
        let dir = |p: &str| home.join("build").join(format!("openxray-{p}"));

        let first = run("linux-headless-debug");
        let lines: Vec<&str> = first.lines().collect();
        assert_eq!(lines.len(), 2, "configure + build:\n{first}");
        assert!(lines[0].contains(" --preset linux-headless-debug") && !first.contains("--fresh"));
        assert!(lines[1].contains("--build") && lines[1].contains("--parallel 10"));
        assert!(lines.iter().all(|l| l.ends_with("SLOPPINESS=pch_defines")));
        assert_eq!(
            std::fs::read_to_string(dir("linux-headless-debug").join(PRESET_MARKER)).unwrap(),
            "linux-headless-debug\n"
        );

        // Cache present and newer than CMakePresets.json: build only.
        let again = run("linux-headless-debug");
        assert_eq!(again.lines().count(), 1, "{again}");
        assert!(again.contains("--build"));

        // CMakePresets.json touched after the cache: reconfigure (not fresh).
        let cache = dir("linux-headless-debug").join("CMakeCache.txt");
        let old = std::time::SystemTime::now() - std::time::Duration::from_secs(3600);
        std::fs::File::options()
            .write(true)
            .open(&cache)
            .unwrap()
            .set_modified(old)
            .unwrap();
        let touched = run("linux-headless-debug");
        assert_eq!(touched.lines().count(), 2, "{touched}");
        assert!(!touched.contains("--fresh"));

        // Another preset gets its own dir and never disturbs the first.
        let other = run("linux-asan-ubsan");
        assert_eq!(other.lines().count(), 2);
        assert!(dir("linux-asan-ubsan").join("CMakeCache.txt").is_file());
        assert!(dir("linux-headless-debug").join("CMakeCache.txt").is_file());

        // Marker mismatch (dir reused by hand): reconfigure with --fresh.
        std::fs::write(dir("linux-asan-ubsan").join(PRESET_MARKER), "x\n").unwrap();
        assert!(
            run("linux-asan-ubsan")
                .lines()
                .next()
                .unwrap()
                .contains(" --fresh --preset")
        );
        std::fs::remove_dir_all(&home).unwrap();
    }

    #[test]
    fn sync_script_is_linux_and_git_based() {
        let s = sync_script("m1/10-xr-dev-hal");
        assert!(s.starts_with(r#"export PATH="/usr/local/bin:$PATH""#));
        assert!(!s.contains("/opt/homebrew"));
        assert!(!s.contains(NEVER_INDEX));
        assert!(!s.contains("rsync"));
        assert!(s.contains(
            r#"git clone --recurse-submodules -b m1/10-xr-dev-hal https://github.com/blackden/xray-16.git "$HOME/openxray""#
        ));
        assert!(s.contains(r#"pull --ff-only origin m1/10-xr-dev-hal"#));
        assert!(s.contains(r#"if [ ! -d "$HOME/openxray/.git" ]; then"#));
        let argv = ssh_argv("hal", &s);
        assert_eq!(argv[argv.len() - 2], "hal");
        assert!(argv.contains(&"ControlMaster=no".to_string()));
    }

    /// Runs the real sync script under local `sh` against a local repo (URL
    /// swapped in) with a temp HOME: clone, fast-forward, clean tree, and an
    /// untouched non-git `~/openxray`.
    #[cfg(unix)]
    #[test]
    fn sync_script_clones_then_fast_forwards_and_stays_clean() {
        let base = tmp("sync");
        let home = base.join("home");
        let upstream = base.join("upstream");
        std::fs::create_dir_all(&home).unwrap();
        std::fs::create_dir_all(&upstream).unwrap();
        let git = |dir: &Path, args: &[&str]| {
            let o = Command::new("git")
                .arg("-C")
                .arg(dir)
                .args(args)
                .env("GIT_CONFIG_GLOBAL", "/dev/null")
                .env("GIT_CONFIG_SYSTEM", "/dev/null")
                .output()
                .unwrap();
            assert!(o.status.success(), "git {args:?}");
            String::from_utf8_lossy(&o.stdout).trim().to_string()
        };
        let commit = |msg: &str| {
            std::fs::write(upstream.join("f.txt"), msg).unwrap();
            git(&upstream, &["add", "f.txt"]);
            git(
                &upstream,
                &[
                    "-c",
                    "user.name=t",
                    "-c",
                    "user.email=t@t",
                    "commit",
                    "-q",
                    "-m",
                    msg,
                ],
            );
        };
        git(&upstream, &["init", "-q", "-b", "main"]);
        commit("one");
        git(&upstream, &["checkout", "-q", "-b", "m1/10-x"]);
        commit("two");

        let url = format!("file://{}", upstream.display());
        let script = || sync_script("m1/10-x").replace(REPO_URL, &url);
        let run = || {
            let out = Command::new("sh")
                .args(["-c", without_local_path(&script())])
                .env("HOME", &home)
                .env("GIT_CONFIG_GLOBAL", "/dev/null")
                .env("GIT_CONFIG_SYSTEM", "/dev/null")
                .output()
                .unwrap();
            assert!(
                out.status.success(),
                "{}",
                String::from_utf8_lossy(&out.stderr)
            );
            parse_sync(&String::from_utf8_lossy(&out.stdout))
        };
        let clean = || {
            let src = home.join("openxray");
            assert_eq!(git(&src, &["status", "--porcelain"]), "", "clean tree");
            assert!(!src.join(NEVER_INDEX).exists());
        };

        let (action, head) = run();
        assert_eq!(action.as_deref(), Some("clone"));
        assert_eq!(head.unwrap(), git(&upstream, &["rev-parse", "HEAD"]));
        clean();

        commit("three");
        let (action, head) = run();
        assert_eq!(action.as_deref(), Some("update"));
        assert_eq!(head.unwrap(), git(&upstream, &["rev-parse", "HEAD"]));
        clean();

        // Any non-git ~/openxray (even empty) is a prerequisite error, untouched.
        for populate in [true, false] {
            std::fs::remove_dir_all(home.join("openxray")).unwrap();
            std::fs::create_dir_all(home.join("openxray")).unwrap();
            if populate {
                std::fs::write(home.join("openxray/keep.txt"), "x").unwrap();
            }
            let st = Command::new("sh")
                .args(["-c", without_local_path(&script())])
                .env("HOME", &home)
                .stderr(Stdio::null())
                .stdout(Stdio::null())
                .status()
                .unwrap();
            assert_eq!(st.code(), Some(EXIT_PREREQ));
            assert!(!home.join("openxray/.git").exists());
            assert_eq!(home.join("openxray/keep.txt").is_file(), populate);
        }
        std::fs::remove_dir_all(&base).unwrap();
    }

    #[test]
    fn status_script_shape() {
        let s = status_script();
        assert!(s.starts_with(PATH_EXPORT));
        for needle in [
            r#"df -Pk "$HOME""#,
            "nproc",
            r#"du -shc openxray*"#,
            r#"du -sh "$HOME/.cache/ccache""#,
            "ccache -s",
            r"pgrep -lx 'ninja|clang|clang\+\+|xr_3da|ctest' || true",
        ] {
            assert!(s.contains(needle), "missing {needle}");
        }
    }

    #[test]
    fn status_parsing() {
        let log = "[xr-dev] $ ssh -o ControlMaster=no hal '...'\n\
@@disk\n\
Filesystem     1024-blocks      Used Available Capacity  Mounted on\n\
/dev/sdd        1055762868 104857600 897581056      11%  /\n\
@@nproc\n\
12\n\
@@build_dirs\n\
4.1G\topenxray-linux-headless-debug\n\
2.0G\topenxray-linux-asan-ubsan\n\
6.1G\ttotal\n\
@@ccache\n\
3.3G\n\
@@procs\n\
4242 ninja\n\
4243 clang++\n\
@@end\n\
[xr-dev] exit: 0\n";
        let m = parse_status(log);
        assert_eq!(m["disk_avail_gib"], 856.0);
        assert_eq!(m["disk_size_gib"], 1006.9);
        assert_eq!(m["disk_low"], false);
        assert_eq!(m["disk_capacity"], "11%");
        assert_eq!(m["nproc"], 12);
        assert_eq!(
            m["build_dirs"],
            json!([
                {"dir": "~/build/openxray-linux-headless-debug", "size": "4.1G"},
                {"dir": "~/build/openxray-linux-asan-ubsan", "size": "2.0G"}
            ])
        );
        assert_eq!(m["build_dir_size"], "6.1G");
        assert_eq!(m["ccache_size"], "3.3G");
        assert_eq!(m["processes"], json!(["4242 ninja", "4243 clang++"]));

        let m = parse_status(
            "@@disk\nFilesystem 1024-blocks Used Available Capacity Mounted\n/dev/x 41943040 0 10485760 75% /\n\
             @@nproc\nunknown\n@@build_dirs\nabsent\n@@ccache\nabsent\n@@procs\n@@end\n",
        );
        assert_eq!(m["disk_low"], true, "10 GiB < 20 GiB");
        assert_eq!(m["nproc"], Value::Null);
        assert_eq!(m["build_dirs"], json!([]));
        assert_eq!(m["build_dir_size"], Value::Null);
        assert_eq!(m["ccache_size"], Value::Null);
        assert_eq!(m["processes"], json!([]));

        // `ccache -s` summary instead of a du size.
        let m = parse_status("@@ccache\n  Cache size (GB):   1.23 / 5.00 (24.6%)\n@@end\n");
        assert_eq!(m["ccache_size"], "Cache size (GB): 1.23 / 5.00 (24.6%)");
        assert!(m.get("disk_low").is_none());
    }

    #[test]
    fn test_script_shape_and_filter() {
        let s = test_script("linux-headless-debug", Some("core_utf8"), false, false);
        assert!(s.starts_with(PATH_EXPORT));
        assert!(s.contains("\nB=\"$HOME/build/openxray-linux-headless-debug\"\n"));
        assert!(s.contains("command -v ctest >/dev/null 2>&1 ||"));
        assert!(s.contains(r#"[ -f "$B/CMakeCache.txt" ] ||"#));
        assert!(s.contains("echo @@flaky\nctest --test-dir \"$B\" -L flaky -N || true\n"));
        assert!(s.contains(
            r#"ctest --test-dir "$B" --output-on-failure --no-tests=ignore -LE flaky -R core_utf8 ||"#
        ));
        assert!(s.contains(
            r#""$HOME/.local/bin/node-ctl" run hal9000 --min-slots 1 --max-slots 12 --mem-per-slot-mib 512 -- /bin/sh -c 'exec ctest -j "${NODE_CTL_JOBS:-1}" "$@"' sh --test-dir "$B" --output-on-failure --no-tests=ignore -LE flaky -R core_utf8 0<&9 ||"#
        ));
        assert!(s.contains("exec 9<>\"$_xr_stdin_fifo\""));
        assert!(s.contains("export SDL_AUDIODRIVER=dummy SDL_MAC_BACKGROUND_APP=1 CRASHREPORTER_DISABLE=1"));
        assert!(!s.contains("sleep "));
        assert!(!s.contains("TSAN_OPTIONS"));
        assert!(!s.contains("UBSAN_SYMBOLIZER_PATH"));

        assert!(is_sanitizer_preset("linux-asan-ubsan"));
        assert!(is_sanitizer_preset("linux-stl-debug-asan"));
        assert!(is_sanitizer_preset("linux-ubsan-opt"));
        assert!(is_sanitizer_preset("linux-tsan"));
        assert!(is_sanitizer_preset("linux-fuzzer"));
        assert!(!is_sanitizer_preset("linux-headless-debug"));
        assert!(!is_sanitizer_preset("linux-release"));

        let stl_s = test_script("linux-stl-debug-asan", None, true, false);
        assert!(stl_s.contains("openxray-linux-stl-debug-asan"));
        assert!(stl_s.contains("UBSAN_SYMBOLIZER_PATH"));
        assert!(stl_s.contains("ASAN_SYMBOLIZER_PATH"));
        assert!(stl_s.contains("llvm-symbolizer not found"));

        let inc = test_script("linux-asan-ubsan", None, true, false);
        assert!(inc.contains("openxray-linux-asan-ubsan"));
        assert!(inc.contains("UBSAN_SYMBOLIZER_PATH"));
        assert!(inc.contains("ASAN_SYMBOLIZER_PATH"));
        assert!(inc.contains("llvm-symbolizer not found"));
        assert!(!inc.contains(" -R "));
        assert!(!inc.contains("-LE flaky"));
        assert!(!inc.contains("@@flaky"));

        let nosym = test_script("linux-asan-ubsan", None, true, true);
        assert!(nosym.contains("UBSAN_SYMBOLIZER_PATH"));
        assert!(!nosym.contains("llvm-symbolizer not found"));

        let tsan = test_script("linux-tsan", None, false, false);
        assert!(tsan.contains("tools/tsan_suppressions.txt"));
        assert!(tsan.contains("export TSAN_OPTIONS="));
        assert!(tsan.contains("halt_on_error=1"));
        assert!(tsan.contains("llvm-symbolizer not found"));

        // Preset selection is ctest's, pinned to Linux.
        fn preset(a: &TestArgs) -> &str {
            ctest::select_preset(a, "linux")
        }
        assert_eq!(preset(&TestArgs::default()), "linux-headless-debug");
        let asan = TestArgs {
            asan: true,
            ..TestArgs::default()
        };
        assert_eq!(preset(&asan), "linux-asan-ubsan");
        let custom = TestArgs {
            preset: Some("linux-tsan".into()),
            ..TestArgs::default()
        };
        assert_eq!(preset(&custom), "linux-tsan");
    }

    #[test]
    fn test_policy_checks_linux_and_local_presets() {
        let root = tmp("test-policy");
        std::fs::write(
            root.join(presets::PRESETS_FILE),
            r#"{"configurePresets":[
                {"name":"linux-headless-debug","binaryDir":"b"},
                {"name":"linux-tsan","binaryDir":"b"}]}"#,
        )
        .unwrap();
        let env = |_: &str| None;
        assert!(validate_test(&root, "linux-tsan", &env).is_ok());
        assert!(
            validate_test(&root, "macos-arm64-debug", &env)
                .unwrap_err()
                .contains("only linux-* presets")
        );
        assert!(
            validate_test(&root, "linux-nope", &env)
                .unwrap_err()
                .contains("not found")
        );
        std::fs::remove_dir_all(&root).unwrap();
    }

    /// Runs the real test script under local `sh` with a fake `ctest`:
    /// unconfigured -> EXIT_PREREQ, no CTestTestfile -> `@@no_tests` exit 0,
    /// failing ctest -> exit 1 with output that `parse_ctest` reads.
    #[cfg(unix)]
    #[test]
    fn test_script_states_under_sh() {
        use std::os::unix::fs::PermissionsExt;
        let home = tmp("test-sim");
        let bin = home.join("fakebin");
        std::fs::create_dir_all(&bin).unwrap();
        let fake = bin.join("ctest");
        std::fs::write(
            &fake,
            "#!/bin/sh\n\
             echo \"args: $*\"\n\
             for a in \"$@\"; do\n\
               if [ \"$a\" = \"-N\" ]; then echo \"Total Tests: 2\"; exit 0; fi\n\
             done\n\
             echo '67% tests passed, 1 tests failed out of 3'\n\
             echo 'Total Test time (real) =   1.50 sec'\n\
             echo 'The following tests FAILED:'\n\
             echo '\t  2 - vfs_db (Failed)'\n\
             exit 8\n",
        )
        .unwrap();
        std::fs::set_permissions(&fake, std::fs::Permissions::from_mode(0o755)).unwrap();
        let run = || {
            let script = test_script("linux-headless-debug", Some("vfs"), false, false);
            Command::new("sh")
                .args(["-c", without_local_path(&script)])
                .env("HOME", &home)
                .env("PATH", format!("{}:/usr/bin:/bin", bin.display()))
                .output()
                .unwrap()
        };
        let out = run();
        assert_eq!(out.status.code(), Some(EXIT_PREREQ), "not configured");

        let b = home.join("build/openxray-linux-headless-debug");
        std::fs::create_dir_all(&b).unwrap();
        std::fs::write(b.join("CMakeCache.txt"), "").unwrap();
        let out = run();
        assert_eq!(out.status.code(), Some(0));
        assert_eq!(String::from_utf8_lossy(&out.stdout).trim(), "@@no_tests");

        std::fs::write(b.join("CTestTestfile.cmake"), "").unwrap();
        let out = run();
        assert_eq!(out.status.code(), Some(1), "ctest exit 8 maps to 1");
        let stdout = String::from_utf8_lossy(&out.stdout);
        assert!(stdout.contains("-LE flaky"), "{stdout}");
        assert!(stdout.contains("-R vfs"), "{stdout}");
        let sec = sections(&stdout);
        assert_eq!(ctest::parse_ctest_total_tests(&sec["flaky"].join("\n")), 2);
        let s = ctest::parse_ctest(&sec["ctest"].join("\n"));
        assert_eq!((s.total, s.passed, s.failed), (3, 2, 1));

        // With $HOME/.local/bin/node-ctl and jobserver.fifo present: wraps ctest with node-ctl run.
        std::fs::create_dir_all(home.join(".local/bin")).unwrap();
        std::fs::create_dir_all(home.join(".local/state/node-ctl")).unwrap();
        let fake_nctl = home.join(".local/bin/node-ctl");
        std::fs::write(
            &fake_nctl,
            "#!/bin/sh\n\
             echo \"node-ctl: $*\"\n\
             while [ \"$#\" -gt 0 ]; do\n\
               if [ \"$1\" = \"--\" ]; then shift; break; fi\n\
               shift\n\
             done\n\
             export NODE_CTL_JOBS=7\n\
             exec \"$@\"\n",
        )
        .unwrap();
        std::fs::set_permissions(&fake_nctl, std::fs::Permissions::from_mode(0o755)).unwrap();
        assert!(
            Command::new("mkfifo")
                .arg(home.join(".local/state/node-ctl/jobserver.fifo"))
                .status()
                .unwrap()
                .success()
        );
        let out = run();
        assert_eq!(out.status.code(), Some(1), "wrapped ctest exit 8 maps to 1");
        let stdout = String::from_utf8_lossy(&out.stdout);
        assert!(
            stdout.contains("node-ctl: run hal9000 --min-slots 1 --max-slots 12 --mem-per-slot-mib 512 --"),
            "{stdout}"
        );
        assert!(stdout.contains("args: -j 7 --test-dir"), "{stdout}");
        std::fs::remove_dir_all(&home).unwrap();
    }

    fn remote_report(code: Option<i32>) -> Report {
        let mut r = Report::new("hal test");
        if let Some((c, msg)) = air15::ssh_exit("hal", code) {
            r.fail(c, msg);
            r.output = vec!["tail".into()];
        }
        r
    }

    #[test]
    fn test_report_from_remote_output() {
        // All pass with quarantined flaky count.
        let mut r = remote_report(Some(0));
        let pass = "[xr-dev] $ ssh hal x\n@@flaky\nTotal Tests: 2\n\
                    @@ctest\n100% tests passed, 0 tests failed out of 4\n\
                    Total Test time (real) =   0.25 sec\n[xr-dev] exit: 0\n";
        finish_test(&mut r, "hal", pass, false);
        assert!(r.ok);
        assert_eq!(r.details["tests_total"], 4);
        assert_eq!(r.details["passed"], 4);
        assert_eq!(r.details["failed"], 0);
        assert_eq!(r.details["test_time_ms"], 250);
        assert_eq!(r.details["quarantined_flaky_count"], 2);
        assert!(r.to_human().contains("  quarantined_flaky: 2\n"));

        // --include-flaky reports 0 quarantined.
        let mut r = remote_report(Some(0));
        finish_test(&mut r, "hal", pass, true);
        assert_eq!(r.details["quarantined_flaky_count"], 0);

        // Failures: EXIT_FAILURE with the failed list, no raw tail.
        let mut r = remote_report(Some(1));
        let fail = "@@ctest\n67% tests passed, 1 tests failed out of 3\n\n\
                    Total Test time (real) =   1.50 sec\n\nThe following tests FAILED:\n\
                    \t  2 - vfs_db (Failed)\nxr-dev: ctest exit 8\n";
        finish_test(&mut r, "hal", fail, false);
        assert_eq!(r.exit_code, EXIT_FAILURE);
        assert_eq!(r.error.as_deref(), Some("1 of 3 tests failed"));
        assert_eq!(r.details["failed_tests"], json!(["2 - vfs_db (Failed)"]));
        assert!(r.output.is_empty());

        // Non-zero exit without a summary: generic failure with a tail.
        let mut r = remote_report(Some(1));
        finish_test(
            &mut r,
            "hal",
            "@@ctest\nsegfault\nxr-dev: ctest exit 1\n",
            false,
        );
        assert_eq!(r.exit_code, EXIT_FAILURE);
        assert_eq!(r.error.as_deref(), Some("ctest failed on hal (see log)"));
        assert_eq!(r.output.last().unwrap(), "xr-dev: ctest exit 1");

        // No CTestTestfile.cmake: clean zero.
        let mut r = remote_report(Some(0));
        finish_test(&mut r, "hal", "@@no_tests\n", false);
        assert!(r.ok);
        assert_eq!(r.details["tests_total"], 0);
        assert_eq!(r.details["quarantined_flaky_count"], 0);
        assert_eq!(
            r.details["note"],
            "no CTestTestfile.cmake: no tests registered yet"
        );

        // Missing prerequisite / unreachable host: left as usage errors.
        for code in [EXIT_PREREQ, 255] {
            let mut r = remote_report(Some(code));
            finish_test(&mut r, "hal", "xr-dev: ctest not found\n", false);
            assert_eq!(r.exit_code, EXIT_USAGE);
            assert!(r.details.get("tests_total").is_none());
        }
    }

    #[test]
    fn build_report_extracts_diagnostics() {
        let mut r = Report::new("hal build");
        r.fail(EXIT_FAILURE, "remote command failed (exit 1)");
        r.output = vec!["tail".into()];
        let text = "[xr-dev] $ ssh hal x\n\
                    /home/r/openxray/src/xrCore/a.cpp:3:5: error: use of undeclared identifier 'x'\n\
                    ninja: build stopped: subcommand failed.\n[xr-dev] exit: 1\n";
        finish_build(&mut r, text, true);
        let d = r.diag.as_ref().unwrap();
        assert_eq!(d.error_count, 1);
        assert!(r.output.is_empty(), "diagnostics replace the raw tail");
    }

    #[test]
    fn scripts_parse_as_posix_sh_and_survive_quoting() {
        let scripts = [
            status_script(),
            sync_script("m1/10-xr-dev-hal"),
            build_script(
                "linux-headless-debug",
                &BuildOpts {
                    target: Some("xrCore".into()),
                    jobs: None,
                    errors_only: false,
                },
                &[("CCACHE_DIR".into(), "\"${HOME}/.cache/ccache\"".into())],
            ),
            build_script(
                "linux-headless-debug",
                &BuildOpts {
                    target: Some("xrCore".into()),
                    jobs: Some(JobsArg::Fixed(4)),
                    errors_only: false,
                },
                &[("CCACHE_DIR".into(), "\"${HOME}/.cache/ccache\"".into())],
            ),
            test_script("linux-asan-ubsan", Some("core"), false, false),
            test_script("linux-asan-ubsan", Some("core"), false, true),
            test_script("linux-headless-debug", None, true, false),
            test_script("linux-tsan", None, false, false),
            diff_script("linux-headless-debug", "linux-release", 0x5852_4159),
        ];
        for s in &scripts {
            assert!(s.starts_with(PATH_EXPORT));
            let ok = Command::new("sh").args(["-n", "-c", s]).status().unwrap();
            assert!(ok.success(), "sh -n rejected:\n{s}");
            let out = Command::new("sh")
                .args(["-c", &format!("printf %s {}", sh_quote(s))])
                .output()
                .unwrap();
            assert_eq!(String::from_utf8(out.stdout).unwrap(), *s);
        }
        let mac_s = mac_diff_script(0x5852_4159);
        assert!(mac_s.starts_with(r#"export PATH="/opt/homebrew/bin:$PATH""#));
        let ok = Command::new("sh")
            .args(["-n", "-c", &mac_s])
            .status()
            .unwrap();
        assert!(ok.success(), "sh -n rejected mac_diff_script:\n{mac_s}");
    }

    #[cfg(unix)]
    #[test]
    fn sanitizer_test_script_requires_symbolizer_unless_bypassed() {
        use std::os::unix::fs::PermissionsExt;
        let home = tmp("sym-sim");
        let bin = home.join("fakebin");
        let b = home.join("build/openxray-linux-asan-ubsan");
        std::fs::create_dir_all(&bin).unwrap();
        std::fs::create_dir_all(&b).unwrap();
        std::fs::write(b.join("CMakeCache.txt"), "").unwrap();
        std::fs::write(b.join("CTestTestfile.cmake"), "").unwrap();
        let fake_ctest = bin.join("ctest");
        std::fs::write(
            &fake_ctest,
            "#!/bin/sh\necho \"UBSAN=${UBSAN_SYMBOLIZER_PATH:-unset} ASAN=${ASAN_SYMBOLIZER_PATH:-unset}\"\nexit 0\n",
        )
        .unwrap();
        std::fs::set_permissions(&fake_ctest, std::fs::Permissions::from_mode(0o755)).unwrap();

        let run = |no_sym: bool| {
            let script = test_script("linux-asan-ubsan", None, true, no_sym);
            Command::new("/bin/sh")
                .args(["-c", without_local_path(&script)])
                .env("HOME", &home)
                .env("PATH", format!("{}:/usr/bin:/bin", bin.display()))
                .output()
                .unwrap()
        };

        // Bypassed: succeeds even when llvm-symbolizer is absent.
        let out_bypass = run(true);
        assert!(out_bypass.status.success(), "{:?}", out_bypass);

        // Fail-closed: if no system /usr/lib/llvm-*/bin/llvm-symbolizer exists, exits EXIT_PREREQ.
        let has_sys_sym = std::fs::read_dir("/usr/lib")
            .ok()
            .into_iter()
            .flatten()
            .flatten()
            .any(|e| {
                e.file_name()
                    .to_string_lossy()
                    .starts_with("llvm-")
                    && e.path().join("bin/llvm-symbolizer").is_file()
            });
        if !has_sys_sym {
            let out_miss = run(false);
            assert_eq!(out_miss.status.code(), Some(EXIT_PREREQ));
            assert!(
                String::from_utf8_lossy(&out_miss.stderr).contains("llvm-symbolizer not found")
            );
        }

        // With llvm-symbolizer present: exports both env vars and succeeds.
        let fake_sym = bin.join("llvm-symbolizer");
        std::fs::write(&fake_sym, "#!/bin/sh\nexit 0\n").unwrap();
        std::fs::set_permissions(&fake_sym, std::fs::Permissions::from_mode(0o755)).unwrap();
        let out_ok = run(false);
        assert!(out_ok.status.success(), "{:?}", out_ok);
        let stdout = String::from_utf8_lossy(&out_ok.stdout);
        let expected = format!("UBSAN={} ASAN={}", fake_sym.display(), fake_sym.display());
        assert!(stdout.contains(&expected), "stdout: {stdout}");
        std::fs::remove_dir_all(&home).unwrap();
    }

    #[test]
    fn hal_fuzz_rejects_invalid_target_before_ssh() {
        let cwd = tmp("fuzz-bad-target");
        let env = |_: &str| None;
        let r = run(
            &cwd,
            "hal",
            &HalCommand::Fuzz(crate::cli::HalFuzzArgs {
                target: "fuzz_bad".into(),
                seconds: 30,
            }),
            &env,
        );
        assert_eq!(r.exit_code, EXIT_USAGE);
        assert!(r.error.as_deref().unwrap().contains("unknown fuzz target"));
        assert!(!cwd.join(LOG_DIR).exists());
        std::fs::remove_dir_all(&cwd).unwrap();
    }

    #[test]
    fn sha256_and_base64_vectors() {
        assert_eq!(
            sha256_hex(b""),
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"
        );
        assert_eq!(
            sha256_hex(b"abc"),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
        );
        for sample in [b"".as_slice(), b"f", b"fo", b"foo", b"foob", b"fooba", b"foobar"] {
            let enc = base64_encode(sample);
            assert_eq!(base64_decode(&enc).unwrap(), sample);
        }
        assert!(base64_decode("abc").is_err());
        assert!(base64_decode("a=b=").is_err());
    }

    #[test]
    fn xr_golden_manifest_script_and_roundtrip() {
        let base = tmp("xr-golden");
        // Build a minimal valid senvironment.xr binary using xr_formats::pack_senvironment.
        let senv = crate::xr_formats::pack_senvironment(&crate::xr_formats::SoundEnvDoc {
            format: crate::xr_formats::XrRegistryKind::Senvironment,
            schema_version: 1,
            environments: vec![crate::xr_formats::SoundEnvEntry {
                version: 4,
                name: "test_env".into(),
                room: crate::xr_formats::XrF32(0.0f32.to_bits()),
                room_hf: crate::xr_formats::XrF32(0.0f32.to_bits()),
                room_rolloff_factor: crate::xr_formats::XrF32(0.0f32.to_bits()),
                decay_time: crate::xr_formats::XrF32(1.0f32.to_bits()),
                decay_hf_ratio: crate::xr_formats::XrF32(0.5f32.to_bits()),
                reflections: crate::xr_formats::XrF32(0.0f32.to_bits()),
                reflections_delay: crate::xr_formats::XrF32(0.0f32.to_bits()),
                reverb: crate::xr_formats::XrF32(0.0f32.to_bits()),
                reverb_delay: crate::xr_formats::XrF32(0.0f32.to_bits()),
                environment_size: crate::xr_formats::XrF32(1.0f32.to_bits()),
                environment_diffusion: crate::xr_formats::XrF32(1.0f32.to_bits()),
                air_absorption_hf: crate::xr_formats::XrF32((-5.0f32).to_bits()),
                environment: Some(0),
            }],
        })
        .unwrap();
        let digest = sha256_hex(&senv);
        let manifest = XrGoldenManifest {
            version: 1,
            entries: vec![XrGoldenEntry {
                id: "senvironment.xr".into(),
                archive: "resources/resources.db0".into(),
                rel_path: "senvironment.xr".into(),
                size: senv.len() as u64,
                sha256: digest.clone(),
            }],
        };

        let mp = base.join("manifest.json");
        std::fs::write(&mp, serde_json::to_string(&manifest).unwrap()).unwrap();
        assert_eq!(load_xr_golden_manifest(&mp).unwrap().entries.len(), 1);

        let bad_mp = base.join("bad.json");
        std::fs::write(
            &bad_mp,
            r#"{"version":1,"entries":[{"id":"x","archive":"../a.db0","rel_path":"a.xr","size":1,"sha256":"0000000000000000000000000000000000000000000000000000000000000000"}]}"#,
        )
        .unwrap();
        assert!(load_xr_golden_manifest(&bad_mp).is_err());

        let script = xr_golden_script("\"$HOME\"/Games/STALKER-CoP", &manifest);
        assert!(!script.contains("rm -rf"));
        assert!(!script.contains("shutil.rmtree"));
        assert!(!script.contains("--filter"));
        assert!(script.contains("os.unlink"));
        assert!(script.contains("os.rmdir"));
        let ok = Command::new("sh")
            .args(["-n", "-c", &script])
            .status()
            .unwrap();
        assert!(ok.success(), "sh -n rejected xr_golden_script:\n{script}");

        let blobs = parse_xr_golden_blobs(&format!(
            "@@blob senvironment.xr {}\n@@end\n",
            base64_encode(&senv)
        ))
        .unwrap();
        let verified = verify_xr_golden_blobs(&manifest, &blobs).unwrap();
        assert_eq!(verified.len(), 1);
        assert_eq!(verified[0]["roundtrip_ok"], true);
        assert_eq!(verified[0]["sha256"], digest);

        // Tampered blob must fail.
        let mut bad = senv.clone();
        bad[0] ^= 0xFF;
        assert!(verify_xr_golden_blobs(&manifest, &[("senvironment.xr".into(), bad)]).is_err());

        cleanup_local_dir(&base);
    }

    #[test]
    fn hal_scripts_embed_ram_tmpdir_and_trap_without_rm_rf() {
        for script in [
            build_script("linux-headless-debug", &BuildOpts::default(), &[]),
            test_script("linux-headless-debug", None, false, false),
        ] {
            assert!(!script.contains("rm -rf"), "forbidden rm -rf in:\n{script}");
            assert!(script.contains("/dev/shm"));
            assert!(script.contains("node-ctl-"));
            assert!(script.contains("NODE_CTL_DISABLE_RAM_TMPDIR"));
            assert!(script.contains("MemAvailable"));
            assert!(script.contains("3670016"));
            assert!(script.contains("/var/tmp"));
            assert!(script.contains(r#"export TMPDIR="$XR_TMPDIR" TMP="$XR_TMPDIR" TEMP="$XR_TMPDIR""#));
            assert!(script.contains("trap '_xr_cleanup_tmpdir' EXIT"));
            assert!(script.contains("trap '_xr_cleanup_tmpdir; exit 130' INT"));
            assert!(script.contains("trap '_xr_cleanup_tmpdir; exit 143' TERM"));
            assert!(script.contains("shutil.rmtree"));
        }
    }

    #[cfg(unix)]
    #[test]
    fn ram_tmpdir_selects_shm_by_memavailable_falls_back_to_disk_and_cleans_up() {
        use std::os::unix::fs::PermissionsExt;
        let base = tmp("ram-tmpdir");
        let shm = base.join("shm");
        let disk = base.join("disk");
        let meminfo = base.join("meminfo");
        std::fs::create_dir_all(&shm).unwrap();
        std::fs::create_dir_all(&disk).unwrap();

        let run_case = |avail_kib: u64, disable_ram: Option<&str>| -> (String, std::path::PathBuf) {
            std::fs::write(
                &meminfo,
                format!("MemTotal: 16384000 kB\nMemAvailable: {avail_kib} kB\n"),
            )
            .unwrap();
            let probe = format!(
                "{}\nprintf '%s|%s|%s\\n' \"$TMPDIR\" \"$TMP\" \"$TEMP\"\n\
                 : > \"$TMPDIR/probe.o\"\n",
                ram_tmpdir_setup_sh()
            );
            let mut cmd = Command::new("/bin/sh");
            cmd.args(["-c", &probe])
                .env("XR_DEV_SHM_DIR", &shm)
                .env("XR_DEV_DISK_TMP_DIR", &disk)
                .env("XR_DEV_MEMINFO_PATH", &meminfo);
            match disable_ram {
                Some(v) => {
                    cmd.env("NODE_CTL_DISABLE_RAM_TMPDIR", v);
                }
                None => {
                    cmd.env_remove("NODE_CTL_DISABLE_RAM_TMPDIR");
                }
            }
            let out = cmd.output().unwrap();
            assert!(
                out.status.success(),
                "stderr: {}",
                String::from_utf8_lossy(&out.stderr)
            );
            let line = String::from_utf8_lossy(&out.stdout).trim().to_string();
            let parts: Vec<&str> = line.split('|').collect();
            assert_eq!(parts.len(), 3, "unexpected output: {line}");
            assert_eq!(parts[0], parts[1]);
            assert_eq!(parts[1], parts[2]);
            let p = PathBuf::from(parts[0]);
            assert!(!p.exists(), "tmp-$$ dir should be removed on EXIT: {}", p.display());
            (line, p)
        };

        // 1. MemAvailable >= 3670016 KiB (3584 MiB) -> uses shm.
        let (_, shm_tmp) = run_case(4_000_000, None);
        assert!(shm_tmp.starts_with(&shm), "expected shm, got {}", shm_tmp.display());
        let parent_mode = std::fs::metadata(shm_tmp.parent().unwrap())
            .unwrap()
            .permissions()
            .mode()
            & 0o777;
        assert_eq!(parent_mode, 0o700);

        // 2. MemAvailable < 3670016 KiB -> falls back to disk (/var/tmp).
        let (_, disk_tmp) = run_case(3_670_015, None);
        assert!(
            disk_tmp.starts_with(&disk),
            "expected disk fallback, got {}",
            disk_tmp.display()
        );

        // 3. NODE_CTL_DISABLE_RAM_TMPDIR=1 -> falls back to disk even with plenty of RAM.
        let (_, disabled_tmp) = run_case(8_000_000, Some("1"));
        assert!(
            disabled_tmp.starts_with(&disk),
            "expected disk fallback when disabled, got {}",
            disabled_tmp.display()
        );

        std::fs::remove_dir_all(&base).unwrap();
    }

    #[cfg(unix)]
    #[test]
    fn test_script_keeps_node_ctl_stdin_open_without_eof_under_null_stdin() {
        use std::os::unix::fs::PermissionsExt;

        let home = tmp("stdin-fifo");
        let bin = home.join("fakebin");
        let b = home.join("build/openxray-linux-stl-debug-asan");
        std::fs::create_dir_all(&bin).unwrap();
        std::fs::create_dir_all(&b).unwrap();
        std::fs::create_dir_all(home.join(".local/bin")).unwrap();
        std::fs::create_dir_all(home.join(".local/state/node-ctl")).unwrap();
        std::fs::write(b.join("CMakeCache.txt"), "").unwrap();
        std::fs::write(b.join("CTestTestfile.cmake"), "").unwrap();

        let fake_sym = bin.join("llvm-symbolizer");
        std::fs::write(&fake_sym, "#!/bin/sh\nexit 0\n").unwrap();
        std::fs::set_permissions(&fake_sym, std::fs::Permissions::from_mode(0o755)).unwrap();

        let fake_ctest = bin.join("ctest");
        std::fs::write(
            &fake_ctest,
            "#!/bin/sh\n\
             for a in \"$@\"; do\n\
               if [ \"$a\" = \"-N\" ]; then echo \"Total Tests: 0\"; exit 0; fi\n\
             done\n\
             echo '100% tests passed, 0 tests failed out of 1'\n\
             exit 0\n",
        )
        .unwrap();
        std::fs::set_permissions(&fake_ctest, std::fs::Permissions::from_mode(0o755)).unwrap();

        let fake_nctl = home.join(".local/bin/node-ctl");
        std::fs::write(
            &fake_nctl,
            "#!/bin/sh\n\
             python3 -c 'import os, select, stat; \
             st = os.fstat(0); \
             assert stat.S_ISFIFO(st.st_mode), \"stdin must be FIFO\"; \
             p = select.poll(); p.register(0, select.POLLHUP); \
             ev = p.poll(20); \
             assert not any(r & select.POLLHUP for _, r in ev), f\"unexpected POLLHUP: {ev}\"' || exit 42\n\
             echo \"ENV=$SDL_AUDIODRIVER|$SDL_MAC_BACKGROUND_APP|$CRASHREPORTER_DISABLE\"\n\
             while [ \"$#\" -gt 0 ]; do\n\
               if [ \"$1\" = \"--\" ]; then shift; break; fi\n\
               shift\n\
             done\n\
             export NODE_CTL_JOBS=4\n\
             exec \"$@\"\n",
        )
        .unwrap();
        std::fs::set_permissions(&fake_nctl, std::fs::Permissions::from_mode(0o755)).unwrap();
        assert!(
            Command::new("mkfifo")
                .arg(home.join(".local/state/node-ctl/jobserver.fifo"))
                .status()
                .unwrap()
                .success()
        );

        let script = test_script("linux-stl-debug-asan", None, false, false);
        let out = Command::new("/bin/sh")
            .args(["-c", without_local_path(&script)])
            .env("HOME", &home)
            .env("PATH", format!("{}:/usr/bin:/bin", bin.display()))
            .stdin(Stdio::null())
            .output()
            .unwrap();
        assert!(
            out.status.success(),
            "status={:?}\nstdout:\n{}\nstderr:\n{}",
            out.status,
            String::from_utf8_lossy(&out.stdout),
            String::from_utf8_lossy(&out.stderr),
        );
        let stdout = String::from_utf8_lossy(&out.stdout);
        assert!(stdout.contains("ENV=dummy|1|1"), "{stdout}");
        std::fs::remove_dir_all(&home).unwrap();
    }

    #[test]
    fn hal_verify_validation_and_script_hygiene() {
        let args = HalVerifyArgs {
            preset: DEFAULT_HAL_VERIFY_PRESET.into(),
            renderer: verify::DEFAULT_RENDERER.into(),
            suite: VerifySuite::CrossBackend,
            resolution: verify::DEFAULT_RESOLUTION.into(),
            scene: vec![],
            game_dir: qa::DEFAULT_QA_GAME_DIR.into(),
            golden_dir: DEFAULT_HAL_VERIFY_DIR.into(),
            out_dir: None,
            timeout: 300,
            min_fps: 15.0,
            single_process: false,
            isolated_processes: false,
        };
        let plan = validate_verify("hal", &args).unwrap();
        assert_eq!(plan.scenes, verify::CROSS_BACKEND_SCENES);
        assert!(!plan.thresholds.require_remote_ssim);

        let script = hal_verify_script(&plan);
        assert!(script.starts_with(PATH_EXPORT));
        assert!(!script.contains("rm -rf"));
        assert!(script.contains("export SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy SDL_MAC_BACKGROUND_APP=1 CRASHREPORTER_DISABLE=1 XR_SDL_GPU_VALIDATION=1"));
        assert!(script.contains("exec 9<>\"$_xr_stdin_fifo\""));
        assert!(script.contains("/dev/shm"));
        assert!(script.contains("ORPHANS=%d"));
        assert!(script.contains("Release/xr_3da"));
        let ok = Command::new("sh")
            .args(["-n", "-c", &script])
            .status()
            .unwrap();
        assert!(ok.success(), "sh -n rejected hal_verify_script:\n{script}");

        // Reject bad suite/scene mismatch or conflicting flags before ssh.
        let mut bad_scene = args.clone();
        bad_scene.suite = VerifySuite::Canonical;
        bad_scene.scene = vec!["golden_06_main_menu".into()];
        assert!(validate_verify("hal", &bad_scene).is_err());

        let mut bad_conflict = args.clone();
        bad_conflict.single_process = true;
        bad_conflict.isolated_processes = true;
        assert!(validate_verify("hal", &bad_conflict).is_err());

        let mut bad_single_cb = args.clone();
        bad_single_cb.suite = VerifySuite::CrossBackend;
        bad_single_cb.single_process = true;
        let single_cb_err = validate_verify("hal", &bad_single_cb).unwrap_err();
        assert!(single_cb_err.contains("--single-process"), "{single_cb_err}");

        let mut bad_preset = args;
        bad_preset.preset = "macos-arm64-release".into();
        assert!(validate_verify("hal", &bad_preset).is_err());
    }

    #[cfg(unix)]
    #[test]
    fn hal_verify_script_simulates_cross_backend_offscreen_node_ctl_and_orphans() {
        use std::os::unix::fs::PermissionsExt;

        let base = tmp("hal-verify-sim");
        let home = base.join("home");
        let bin_dir = home.join("openxray/bin/fake_arch/Release");
        let game_dir = home.join("Games/STALKER-CoP");
        let gamedata = home.join("openxray/res/gamedata");
        let fakebin = base.join("fakebin");
        let fix = base.join("fixtures");
        std::fs::create_dir_all(&bin_dir).unwrap();
        std::fs::create_dir_all(&gamedata).unwrap();
        std::fs::create_dir_all(&fakebin).unwrap();
        std::fs::create_dir_all(&fix).unwrap();
        std::fs::create_dir_all(home.join(".local/bin")).unwrap();
        std::fs::create_dir_all(home.join(".local/state/node-ctl")).unwrap();
        for link in GAME_LINKS {
            std::fs::create_dir_all(game_dir.join(link)).unwrap();
        }
        assert!(
            Command::new("mkfifo")
                .arg(home.join(".local/state/node-ctl/jobserver.fifo"))
                .status()
                .unwrap()
                .success()
        );

        // Write valid P6 PPM fixture (32x32 gradient) + black PPM fixture.
        let mut grad = b"P6\n32 32\n255\n".to_vec();
        let mut black = b"P6\n32 32\n255\n".to_vec();
        for y in 0..32u8 {
            for x in 0..32u8 {
                grad.extend_from_slice(&[x.wrapping_mul(7), y.wrapping_mul(6), x.wrapping_add(y).wrapping_mul(4)]);
                black.extend_from_slice(&[0, 0, 0]);
            }
        }
        std::fs::write(fix.join("grad.ppm"), grad).unwrap();
        std::fs::write(fix.join("black.ppm"), black).unwrap();

        let write_exe = |path: &PathBuf, content: &str| {
            std::fs::write(path, content).unwrap();
            std::fs::set_permissions(path, std::fs::Permissions::from_mode(0o755)).unwrap();
        };
        write_exe(&fakebin.join("uname"), "#!/bin/sh\necho fake_arch\n");
        write_exe(
            &home.join(".local/bin/node-ctl"),
            "#!/bin/sh\n\
             python3 -c 'import os, select, stat; \
             st = os.fstat(0); \
             assert stat.S_ISFIFO(st.st_mode), \"stdin must be FIFO\"; \
             p = select.poll(); p.register(0, select.POLLHUP); \
             ev = p.poll(20); \
             assert not any(r & select.POLLHUP for _, r in ev)' || exit 42\n\
             while [ \"$#\" -gt 0 ]; do\n\
               if [ \"$1\" = \"--\" ]; then shift; break; fi\n\
               shift\n\
             done\n\
             exec \"$@\"\n",
        );
        write_exe(
            &fakebin.join("xvfb-run"),
            "#!/bin/sh\n\
             echo \"$*\" >> \"$HOME/xvfb.calls\"\n\
             while [ \"$#\" -gt 0 ]; do\n\
               case \"$1\" in\n\
                 -a) shift ;;\n\
                 -s) shift 2 ;;\n\
                 *) break ;;\n\
               esac\n\
             done\n\
             exec \"$@\"\n",
        );
        write_exe(
            &bin_dir.join("xr_3da"),
            r#"#!/bin/sh
[ "$SDL_VIDEODRIVER" = "${XR_EXPECT_VIDEODRIVER:-offscreen}" ] || exit 11
[ "$SDL_AUDIODRIVER" = dummy ] || exit 12
[ "$SDL_MAC_BACKGROUND_APP" = 1 ] || exit 13
[ "$CRASHREPORTER_DISABLE" = 1 ] || exit 14
[ "$XR_SDL_GPU_VALIDATION" = 1 ] || exit 15
G=; MODE=; S=; ST=; FREEZE=0
ARGS="$*"
while [ $# -gt 0 ]; do
  case "$1" in
    -fsltx) G=$(dirname "$2"); shift ;;
    -golden) MODE=${2%%:*}; S=${2#*:}; shift ;;
    -start) ST="$2"; shift ;;
    -cross_backend_freeze) FREEZE=1 ;;
  esac
  shift
done
echo "$MODE:$S:freeze=$FREEZE:start=$ST:$ARGS" >> "$G/invocations.txt"
L="$G/_appdata_/logs/openxray_hal.log"
echo "[GOLDEN] SCENE_START $S mode=$MODE" > "$L"
if [ "$MODE" = gen ]; then
  [ "$FREEZE" = 0 ] || exit 21
  [ "$ST" = "server(all/single/alife/new)" ] || exit 22
  if [ "$XR_SKIP_GEN_SAVE" != "$S" ]; then
    printf 'fake-scop-%s\n' "$S" > "$G/_appdata_/savedgames/$S.scop"
  fi
  echo "[GOLDEN] SCENE_DONE $S" >> "$L"
  exit 0
fi
[ "$FREEZE" = 1 ] || exit 23
[ "$ST" = "server($S/single/alife/load)" ] || exit 24
[ -f "$G/_appdata_/savedgames/$S.scop" ] || exit 25
echo "[GOLDEN] FRAME_STATS $S frames=60 avg_fps=61.0 min_fps=52.0 max_fps=68.0 avg_ms=16.39 p95_ms=18.2" >> "$L"
if [ "$XR_BLACK_SCENE" = "$S" ]; then
  cp "$XR_FIX/black.ppm" "$G/_appdata_/screenshots/$S.jpg"
else
  cp "$XR_FIX/grad.ppm" "$G/_appdata_/screenshots/$S.jpg"
fi
echo "[GOLDEN] SCREENSHOT $S $S.jpg" >> "$L"
echo "[GOLDEN] SCENE_DONE $S" >> "$L"
exit 0
"#,
        );

        let args = HalVerifyArgs {
            preset: DEFAULT_HAL_VERIFY_PRESET.into(),
            renderer: verify::DEFAULT_RENDERER.into(),
            suite: VerifySuite::CrossBackend,
            resolution: verify::DEFAULT_RESOLUTION.into(),
            scene: vec![],
            game_dir: qa::DEFAULT_QA_GAME_DIR.into(),
            golden_dir: DEFAULT_HAL_VERIFY_DIR.into(),
            out_dir: None,
            timeout: 30,
            min_fps: 15.0,
            single_process: false,
            isolated_processes: false,
        };
        let plan = validate_verify("hal", &args).unwrap();
        let script = hal_verify_script(&plan);

        // 1. All 6 cross-backend scenes pass with ORPHANS=0, gen+verify invocations, @@saves, and valid autotest.json.
        let out_ok = Command::new("/bin/sh")
            .args(["-c", without_local_path(&script)])
            .env("HOME", &home)
            .env("PATH", format!("{}:/usr/bin:/bin", fakebin.display()))
            .env("XR_FIX", &fix)
            .env("XR_DEV_NVIDIA_DEV_PATH", base.join("no-nvidia"))
            .stdin(Stdio::null())
            .output()
            .unwrap();
        assert!(
            out_ok.status.success(),
            "status={:?}\nstdout:\n{}\nstderr:\n{}",
            out_ok.status,
            String::from_utf8_lossy(&out_ok.stdout),
            String::from_utf8_lossy(&out_ok.stderr),
        );
        let stderr_ok = String::from_utf8_lossy(&out_ok.stderr);
        assert!(stderr_ok.contains("ORPHANS=0"), "{stderr_ok}");
        let stdout_ok = String::from_utf8_lossy(&out_ok.stdout);
        let parsed_saves = parse_verify_saves(&stdout_ok);
        assert_eq!(parsed_saves.len(), 6, "{stdout_ok}");
        for s in verify::CROSS_BACKEND_SCENES {
            assert!(
                parsed_saves.iter().any(|p| p.ends_with(&format!("/savedgames/{s}.scop"))),
                "missing save for {s}: {parsed_saves:?}"
            );
        }
        let inv = std::fs::read_to_string(home.join(".cache/xr-dev-verify/invocations.txt")).unwrap();
        assert_eq!(inv.lines().count(), 12, "{inv}");
        let at_path = home.join(".cache/xr-dev-verify/autotest.json");
        let at: Value = serde_json::from_str(&std::fs::read_to_string(&at_path).unwrap()).unwrap();
        assert_eq!(at["overall_pass"], true);
        assert_eq!(at["suite"], "cross-backend");
        assert_eq!(at["orphans"], 0);
        let ev = verify::evaluate(&at, "verify", &plan.scenes, &plan.thresholds).unwrap();
        assert!(ev.overall_pass, "{ev:?}");
        assert_eq!(ev.scenes.len(), 6);

        // 2. Black screenshot in golden_07_hud_ammo fails closed.
        let out_black = Command::new("/bin/sh")
            .args(["-c", without_local_path(&script)])
            .env("HOME", &home)
            .env("PATH", format!("{}:/usr/bin:/bin", fakebin.display()))
            .env("XR_FIX", &fix)
            .env("XR_BLACK_SCENE", "golden_07_hud_ammo")
            .env("XR_DEV_NVIDIA_DEV_PATH", base.join("no-nvidia"))
            .stdin(Stdio::null())
            .output()
            .unwrap();
        assert_eq!(out_black.status.code(), Some(1));
        let at_black: Value =
            serde_json::from_str(&std::fs::read_to_string(&at_path).unwrap()).unwrap();
        assert_eq!(at_black["overall_pass"], false);
        let ev_black =
            verify::evaluate(&at_black, "verify", &plan.scenes, &plan.thresholds).unwrap();
        assert!(!ev_black.overall_pass);
        assert_eq!(ev_black.failed, ["golden_07_hud_ammo"]);

        // 3. Missing .scop from gen step in golden_08_jupiter_day fails closed.
        let out_nosave = Command::new("/bin/sh")
            .args(["-c", without_local_path(&script)])
            .env("HOME", &home)
            .env("PATH", format!("{}:/usr/bin:/bin", fakebin.display()))
            .env("XR_FIX", &fix)
            .env("XR_SKIP_GEN_SAVE", "golden_08_jupiter_day")
            .env("XR_DEV_NVIDIA_DEV_PATH", base.join("no-nvidia"))
            .stdin(Stdio::null())
            .output()
            .unwrap();
        assert_eq!(out_nosave.status.code(), Some(1));
        let at_nosave: Value =
            serde_json::from_str(&std::fs::read_to_string(&at_path).unwrap()).unwrap();
        assert_eq!(at_nosave["overall_pass"], false);
        let ev_nosave =
            verify::evaluate(&at_nosave, "verify", &plan.scenes, &plan.thresholds).unwrap();
        assert!(!ev_nosave.overall_pass);
        assert_eq!(ev_nosave.failed, ["golden_08_jupiter_day"]);

        // 4. Headless NVIDIA host without DISPLAY/WAYLAND_DISPLAY wraps xr_3da with xvfb-run + SDL_VIDEODRIVER=x11.
        let fake_nvidia = base.join("fake-nvidia0");
        std::fs::write(&fake_nvidia, "").unwrap();
        let out_nv = Command::new("/bin/sh")
            .args(["-c", without_local_path(&script)])
            .env("HOME", &home)
            .env("PATH", format!("{}:/usr/bin:/bin", fakebin.display()))
            .env("XR_FIX", &fix)
            .env("XR_DEV_NVIDIA_DEV_PATH", &fake_nvidia)
            .env("XR_EXPECT_VIDEODRIVER", "x11")
            .env_remove("DISPLAY")
            .env_remove("WAYLAND_DISPLAY")
            .env_remove("VK_ICD_FILENAMES")
            .env_remove("VK_DRIVER_FILES")
            .stdin(Stdio::null())
            .output()
            .unwrap();
        assert!(
            out_nv.status.success(),
            "nvidia xvfb status={:?}\nstdout:\n{}\nstderr:\n{}",
            out_nv.status,
            String::from_utf8_lossy(&out_nv.stdout),
            String::from_utf8_lossy(&out_nv.stderr),
        );
        assert!(home.join("xvfb.calls").exists(), "expected xvfb-run to be invoked");

        std::fs::remove_dir_all(&base).unwrap();
    }
}
