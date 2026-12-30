//! `xr-dev air15 …` / `xr-dev mac …`: the macOS test machine bridge (Owner &
//! Tech Lead only).
//!
//! The target is an ssh host alias: `air15` (M4) for `xr-dev air15`, `air13`
//! (24/7 M1 rig) for `xr-dev mac`, either overridable with `--host`. Reports
//! and log files are named `<host> <subcmd>` (`air15 status` stays as before).
//!
//! Every remote call uses the same hardened ssh options (no connection sharing,
//! short connect timeout, keepalives, no password prompts), prepends
//! `/opt/homebrew/bin` to PATH, and builds in exactly one directory:
//! `~/build/openxray`. Sources reach the Mac through git (`sync` clones or
//! fast-forwards `~/openxray` to a pushed branch), never by copying files.
//! Both directories carry `.metadata_never_index` so Spotlight skips them.
//! `verify` boots the golden scenes there (see `verify.rs`) and copies
//! `autotest.json` + screenshots back with `scp` under the same ssh options.

use std::collections::{HashMap, HashSet};
use std::io;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};
use std::time::SystemTime;

use serde_json::{Map, Value};

use crate::cli::{Air15BuildArgs, Air15Command, Air15VerifyArgs, BuildOpts, JobsArg};
use crate::diag::{self, MAX_DIAGNOSTICS};
use crate::git;
use crate::presets::{self, ResolvedPreset};
use crate::report::{EXIT_FAILURE, EXIT_USAGE, Report};
use crate::runner::{LOG_DIR, LogSession, child_lines};
use crate::util::{
    find_presets_root, find_repo_root, is_safe_host, is_safe_name, sh_quote, utc_timestamp,
};
use crate::verify::{self, RemoteTools};

/// Default host of `xr-dev air15`.
pub const HOST: &str = "air15";
/// Default host of `xr-dev mac` (24/7 M1 test rig, 8 GB).
pub const DEFAULT_MAC_HOST: &str = "air13";
/// Overrides [`DEFAULT_MAC_HOST`] for `xr-dev mac` when `--host` is absent.
pub const MAC_HOST_ENV: &str = "XR_DEV_MAC_HOST";
pub const REMOTE_SRC: &str = "$HOME/openxray";
/// The single incremental build directory on the Mac (~3–4 GB).
pub const REMOTE_BUILD_DIR: &str = "$HOME/build/openxray";
/// Spotlight skips a directory holding this file (no indexing of build objects).
pub const NEVER_INDEX: &str = ".metadata_never_index";
/// Clone source for `sync` (public fork; HTTPS needs no ssh key on the Mac).
pub const REPO_URL: &str = "https://github.com/blackden/xray-16.git";
pub const SSH_OPTIONS: [&str; 5] = [
    "ControlMaster=no",
    "ControlPath=none",
    "ConnectTimeout=5",
    "ServerAliveInterval=4",
    "BatchMode=yes",
];
const PATH_EXPORT: &str = r#"export PATH="/opt/homebrew/bin:$PATH""#;
/// Remote scripts exit with this code when a prerequisite is missing.
pub const EXIT_PREREQ: i32 = 3;
/// Below this much free space on the Mac `status` flags `disk_low`.
const MIN_FREE_GIB: f64 = 20.0;
const FAILURE_TAIL: usize = 10;
/// File in the remote build dir naming the preset it was configured with.
pub const PRESET_MARKER: &str = ".xr-dev-preset";
/// `<host> logs` prints at most this many trailing lines; the log file keeps all.
pub const LOGS_OUTPUT_LINES: usize = 25;

/// Host for `xr-dev mac`: `--host`, else non-empty `$XR_DEV_MAC_HOST`, else air13.
/// Not validated here: [`run`] rejects unsafe names before any ssh.
pub fn mac_host(flag: Option<&str>, env: &dyn Fn(&str) -> Option<String>) -> String {
    flag.map(str::to_string)
        .or_else(|| env(MAC_HOST_ENV).filter(|h| !h.is_empty()))
        .unwrap_or_else(|| DEFAULT_MAC_HOST.to_string())
}

fn ssh_option_args() -> Vec<String> {
    SSH_OPTIONS
        .iter()
        .flat_map(|o| ["-o".to_string(), o.to_string()])
        .collect()
}

/// `ssh <options> <host> "/bin/sh -c '<script>'"` — the script runs under POSIX sh
/// regardless of the remote login shell. `host` must pass [`is_safe_host`]
/// (checked in [`run`]) so it can never be read as an ssh option.
pub fn ssh_argv(host: &str, script: &str) -> Vec<String> {
    debug_assert!(is_safe_host(host), "unchecked ssh host '{host}'");
    let mut v = vec!["ssh".to_string()];
    v.extend(ssh_option_args());
    v.push(host.to_string());
    v.push(format!("/bin/sh -c {}", sh_quote(script)));
    v
}

/// `scp <options> -q -- <host>:<src>… <dest>` with exactly [`SSH_OPTIONS`].
/// `host` must pass [`is_safe_host`] and every source
/// [`verify::is_safe_remote_file`] (checked in `run_verify`).
pub fn scp_argv(host: &str, sources: &[String], dest: &Path) -> Vec<String> {
    debug_assert!(is_safe_host(host), "unchecked scp host '{host}'");
    let mut v = vec!["scp".to_string()];
    v.extend(ssh_option_args());
    v.push("-q".into());
    v.push("--".into());
    v.extend(sources.iter().map(|s| format!("{host}:{s}")));
    v.push(dest.display().to_string());
    v
}

/// `scp <options> -q -- <local>… <host>:<remote_dir>/` with [`SSH_OPTIONS`].
pub fn scp_upload_argv(host: &str, sources: &[PathBuf], remote_dir: &str) -> Vec<String> {
    debug_assert!(is_safe_host(host), "unchecked scp host '{host}'");
    debug_assert!(
        verify::is_safe_remote_file(remote_dir),
        "unchecked remote dir '{remote_dir}'"
    );
    let mut v = vec!["scp".to_string()];
    v.extend(ssh_option_args());
    v.push("-q".into());
    v.push("--".into());
    v.extend(sources.iter().map(|s| s.display().to_string()));
    v.push(format!("{host}:{}/", remote_dir.trim_end_matches('/')));
    v
}

/// Git ref names for `sync --branch`: `/`-separated components, each a
/// [`is_safe_name`], none starting with `.` or ending in `.lock`, no `..`.
pub fn is_safe_branch(b: &str) -> bool {
    !b.contains("..")
        && b.split('/').all(|c| {
            is_safe_name(c) && !c.starts_with('.') && !c.ends_with(".lock") && !c.ends_with('.')
        })
}

/// Clone `~/openxray` on first use, else fetch + checkout + fast-forward the
/// branch and update submodules. A non-git `~/openxray` (old rsync copy) is a
/// missing prerequisite: it is never deleted or overwritten. Afterwards the
/// clone gets [`NEVER_INDEX`], listed in `.git/info/exclude` so it never shows
/// up as an untracked file.
pub fn sync_script(branch: &str) -> String {
    let b = sh_quote(branch);
    let g = format!(r#"git -C "{REMOTE_SRC}""#);
    let exclude = format!(r#"{REMOTE_SRC}/.git/info/exclude"#);
    format!(
        r#"{PATH_EXPORT}
command -v git >/dev/null 2>&1 || {{ echo 'xr-dev: git not found on the Mac' >&2; exit {EXIT_PREREQ}; }}
if [ ! -d "{REMOTE_SRC}/.git" ]; then
  if [ -e "{REMOTE_SRC}" ] && [ -n "$(ls -A "{REMOTE_SRC}" 2>/dev/null)" ]; then
    echo 'xr-dev: ~/openxray exists but is not a git clone; move it aside first' >&2; exit {EXIT_PREREQ}
  fi
  echo @@action; echo clone
  git clone --recurse-submodules -b {b} {REPO_URL} "{REMOTE_SRC}" || exit 1
else
  echo @@action; echo update
  {g} fetch origin && {g} checkout {b} && {g} pull --ff-only origin {b} && {g} submodule update --init --recursive || exit 1
fi
: > "{REMOTE_SRC}/{NEVER_INDEX}"
mkdir -p "{REMOTE_SRC}/.git/info"
grep -qxF '{NEVER_INDEX}' "{exclude}" 2>/dev/null || echo '{NEVER_INDEX}' >> "{exclude}"
echo @@head; {g} rev-parse HEAD
echo @@end"#
    )
}

pub fn status_script() -> String {
    format!(
        r#"{PATH_EXPORT}
echo @@disk; df -Pk /
echo @@build_dir; if [ -d "{REMOTE_BUILD_DIR}" ]; then du -sh "{REMOTE_BUILD_DIR}" | cut -f1; else echo absent; fi
echo @@game; if [ -d "$HOME/Games/STALKER-CoP" ]; then echo present; else echo absent; fi
echo @@procs; pgrep -lx 'xr_3da|openxray' || true
echo @@end"#
    )
}

/// Remote configure + build in the single build dir.
///
/// `env` holds `(NAME, shell word)` pairs from the preset's `environment`
/// (see [`presets::ResolvedPreset::sh_environment`]); they are exported before
/// configure so `cmake --build` (which ignores preset environments) sees them.
/// `.xr-dev-preset` in the build dir records the last configured preset; on a
/// preset switch the cache is rebuilt with `--fresh` so no stale cache entry
/// from the previous preset survives. Source and build dirs get [`NEVER_INDEX`]
/// (Spotlight on the 8 GB air13 would otherwise index every object file).
pub fn build_script(preset: &str, opts: &BuildOpts, env: &[(String, String)]) -> String {
    let preset = sh_quote(preset);
    let exports: String = env
        .iter()
        .map(|(k, w)| format!("export {k}={w}\n"))
        .collect();
    let mut base_build = r#"cmake --build "$B""#.to_string();
    if let Some(t) = &opts.target {
        base_build += &format!(" --target {}", sh_quote(t));
    }
    let build_step = match opts.jobs {
        Some(JobsArg::Fixed(j)) => format!("{base_build} --parallel {j} || exit 1"),
        Some(JobsArg::Auto) | None => format!(
            r#"_xr_fifo="${{XDG_STATE_HOME:-$HOME/.local/state}}/node-ctl/jobserver.fifo"
if [ -p "$_xr_fifo" ] && command -v ninja >/dev/null 2>&1; then
  _xr_nv=$(ninja --version 2>/dev/null || echo 0.0)
  _xr_nmaj=${{_xr_nv%%.*}}
  _xr_nrest=${{_xr_nv#*.}}
  _xr_nmin=${{_xr_nrest%%.*}}
  _xr_nmaj=${{_xr_nmaj%%[!0-9]*}}
  _xr_nmin=${{_xr_nmin%%[!0-9]*}}
  if [ -n "$_xr_nmaj" ] && [ -n "$_xr_nmin" ] && {{ [ "$_xr_nmaj" -gt 1 ] || {{ [ "$_xr_nmaj" -eq 1 ] && [ "$_xr_nmin" -ge 12 ]; }}; }}; then
    export MAKEFLAGS="--jobserver-auth=fifo:$_xr_fifo"
  fi
fi
{base_build} || exit 1"#
        ),
    };
    format!(
        r#"{PATH_EXPORT}
[ -f "{REMOTE_SRC}/CMakePresets.json" ] || {{ echo 'xr-dev: ~/openxray/CMakePresets.json missing (run the xr-dev sync subcommand for this host first)' >&2; exit {EXIT_PREREQ}; }}
command -v cmake >/dev/null 2>&1 || {{ echo 'xr-dev: cmake not found in /opt/homebrew/bin' >&2; exit {EXIT_PREREQ}; }}
{exports}B="{REMOTE_BUILD_DIR}"
mkdir -p "$B" && cd "{REMOTE_SRC}" || exit {EXIT_PREREQ}
: > "{REMOTE_SRC}/{NEVER_INDEX}"
: > "$B/{NEVER_INDEX}"
fresh=
if [ -f "$B/CMakeCache.txt" ] && [ "$(cat "$B/{PRESET_MARKER}" 2>/dev/null)" != {preset} ]; then
  fresh=--fresh; echo "xr-dev: preset changed, reconfiguring $B with --fresh"
fi
cmake -S "{REMOTE_SRC}" -B "$B" $fresh --preset {preset} || exit 1
printf '%s\n' {preset} > "$B/{PRESET_MARKER}"
{build_step}"#
    )
}

pub fn logs_script(lines: u32) -> String {
    let app = "$HOME/Library/Application Support/OpenXRay";
    format!(
        r#"{PATH_EXPORT}
newest=
for f in "{app}"/*.log "{app}"/*/*.log "{app}"/*/*/*.log "{REMOTE_SRC}"/*.log /tmp/openxray*.log; do
  [ -f "$f" ] || continue
  if [ -z "$newest" ] || [ "$f" -nt "$newest" ]; then newest=$f; fi
done
[ -n "$newest" ] || {{ echo 'xr-dev: no OpenXRay log found' >&2; exit {EXIT_PREREQ}; }}
echo @@file; echo "$newest"; echo @@tail; tail -n {lines} "$newest""#
    )
}

/// Split remote output into `@@name` sections.
pub(crate) fn sections(log: &str) -> HashMap<String, Vec<String>> {
    let mut out: HashMap<String, Vec<String>> = HashMap::new();
    let mut current: Option<String> = None;
    for line in child_lines(log) {
        if let Some(name) = line.strip_prefix("@@").filter(|n| !n.contains(' ')) {
            current = Some(name.to_string());
            out.entry(name.to_string()).or_default();
        } else if let Some(c) = &current {
            out.entry(c.clone()).or_default().push(line.to_string());
        }
    }
    out
}

pub fn parse_status(log: &str) -> Map<String, Value> {
    let s = sections(log);
    let section = |k: &str| s.get(k).cloned().unwrap_or_default();
    let mut m = parse_df(&section("disk"));

    let build_dir = section("build_dir").first().cloned().unwrap_or_default();
    m.insert(
        "build_dir_size".into(),
        match build_dir.trim() {
            "" | "absent" => Value::Null,
            size => size.into(),
        },
    );
    m.insert(
        "game_present".into(),
        section("game")
            .first()
            .is_some_and(|l| l.trim() == "present")
            .into(),
    );
    m.insert("processes".into(), process_list(&section("procs")));
    m
}

/// Non-empty `pgrep -l` lines as a JSON array.
pub(crate) fn process_list(lines: &[String]) -> Value {
    lines
        .iter()
        .filter(|l| !l.trim().is_empty())
        .map(|l| Value::from(l.as_str()))
        .collect::<Vec<_>>()
        .into()
}

/// `disk_size_gib`, `disk_avail_gib`, `disk_low`, `disk_capacity` from the
/// lines of `df -Pk <dir>` (none when the output is unparsable).
pub(crate) fn parse_df(disk: &[String]) -> Map<String, Value> {
    let mut m = Map::new();
    // `df -Pk`: Filesystem 1024-blocks Used Available Capacity Mounted-on
    let fields: Vec<&str> = disk
        .iter()
        .rev()
        .find(|l| !l.trim().is_empty())
        .map(|l| l.split_whitespace().collect())
        .unwrap_or_default();
    let gib = |kb: &str| {
        kb.parse::<u64>()
            .ok()
            .map(|k| (k as f64 / 1_048_576.0 * 10.0).round() / 10.0)
    };
    if let (Some(size), Some(avail)) = (
        fields.get(1).and_then(|f| gib(f)),
        fields.get(3).and_then(|f| gib(f)),
    ) {
        m.insert("disk_size_gib".into(), size.into());
        m.insert("disk_avail_gib".into(), avail.into());
        m.insert("disk_low".into(), (avail < MIN_FREE_GIB).into());
        if let Some(cap) = fields.get(4) {
            m.insert("disk_capacity".into(), (*cap).into());
        }
    }
    m
}

/// (remote log path, tail lines)
pub fn parse_logs(log: &str) -> (Option<String>, Vec<String>) {
    let s = sections(log);
    let file = s.get("file").and_then(|v| v.first().cloned());
    (file, s.get("tail").cloned().unwrap_or_default())
}

/// X-Ray marks problems with a leading `!`; also keep explicit error/fatal lines.
pub fn runtime_errors(lines: &[String]) -> Vec<String> {
    let mut seen = HashSet::new();
    lines
        .iter()
        .filter(|l| {
            let t = l.trim_start();
            let low = t.to_ascii_lowercase();
            t.starts_with('!') || low.contains("error") || low.contains("fatal")
        })
        .filter(|l| seen.insert(l.as_str()))
        .take(MAX_DIAGNOSTICS)
        .cloned()
        .collect()
}

/// The last `n` lines (all when shorter).
pub fn last_lines(lines: &[String], n: usize) -> Vec<String> {
    lines[lines.len().saturating_sub(n)..].to_vec()
}

pub fn ssh_exit(host: &str, code: Option<i32>) -> Option<(i32, String)> {
    match code {
        Some(0) => None,
        Some(255) => Some((
            EXIT_USAGE,
            format!("ssh to {host} failed (exit 255): host unreachable or reverse tunnel down"),
        )),
        Some(EXIT_PREREQ) => Some((
            EXIT_USAGE,
            format!("missing prerequisite on {host} (see log)"),
        )),
        Some(n) => Some((EXIT_FAILURE, format!("remote command failed (exit {n})"))),
        None => Some((EXIT_FAILURE, "ssh terminated by signal".into())),
    }
}

/// Remote HEAD after `sync` (from the `@@head` section).
pub fn parse_sync(log: &str) -> (Option<String>, Option<String>) {
    let s = sections(log);
    let first = |k: &str| {
        s.get(k)
            .and_then(|v| v.first())
            .map(|l| l.trim().to_string())
    };
    (first("action"), first("head"))
}

/// Policy checks before anything touches the Mac.
pub fn validate_build(
    cwd: &Path,
    args: &Air15BuildArgs,
    env: &dyn Fn(&str) -> Option<String>,
) -> Result<Option<ResolvedPreset>, String> {
    validate_remote_build(cwd, &args.preset, &args.opts, ("macos-", "Mac"), env)
}

/// Shared policy for remote builds (`air15`/`mac`, `hal`): a safe preset name
/// with the platform prefix `family.0` (`family.1` names the machine in the
/// error), a safe target, and the preset resolved from the local
/// CMakePresets.json when there is one.
pub(crate) fn validate_remote_build(
    cwd: &Path,
    preset: &str,
    opts: &BuildOpts,
    (prefix, machine): (&str, &str),
    env: &dyn Fn(&str) -> Option<String>,
) -> Result<Option<ResolvedPreset>, String> {
    if !is_safe_name(preset) {
        return Err(format!("invalid preset name '{preset}'"));
    }
    if !preset.starts_with(prefix) {
        return Err(format!(
            "{machine} build accepts only {prefix}* presets, got '{preset}'"
        ));
    }
    if let Some(t) = &opts.target
        && !is_safe_name(t)
    {
        return Err(format!("invalid target name '{t}'"));
    }
    // Without a local CMakePresets.json the remote script still checks its copy,
    // but the preset environment cannot be exported for the build step.
    find_presets_root(cwd)
        .map(|root| presets::load(&root, preset, env).map_err(|e| e.to_string()))
        .transpose()
}

/// `sync` on any remote host: resolve the branch (flag, else the current local
/// branch), validate it, run `script(branch)` and compare the remote HEAD with
/// the local `branch^{commit}`.
pub(crate) fn run_sync(
    root: &Path,
    host: &str,
    label: &str,
    branch: Option<&str>,
    script: &dyn Fn(&str) -> String,
) -> Report {
    let branch = match branch {
        Some(b) => b.to_string(),
        None => match git::current_branch(root) {
            Ok(b) => b,
            Err(e) => return Report::usage(label, e),
        },
    };
    if !is_safe_branch(&branch) {
        let mut r = Report::usage(label, format!("invalid branch name '{branch}'"));
        r.set("host", host);
        r.set("branch", branch);
        return r;
    }
    let (mut r, text) = execute(root, host, label, &script(&branch));
    r.set("branch", branch.as_str());
    r.set("repository", REPO_URL);
    r.set("destination", format!("{host}:~/openxray"));
    if r.ok {
        let (action, head) = parse_sync(&text);
        r.set("action", action);
        // Local commits that were never pushed cannot reach the remote host.
        let local = git::git(root, &["rev-parse", &format!("{branch}^{{commit}}")]).ok();
        r.set("local_head", local.clone());
        r.set("remote_head", head.clone());
        if let (Some(l), Some(h)) = (&local, &head)
            && l != h
        {
            r.set(
                "warning",
                format!("{host} HEAD differs from the local branch (unpushed or newer commits?)"),
            );
        }
    }
    r
}

/// Run one remote command with output in a log; returns the report and log text.
/// `command` (`"<host> <subcmd>"`) names the report and the log file.
pub(crate) fn execute(root: &Path, host: &str, command: &str, script: &str) -> (Report, String) {
    let mut report = Report::new(command);
    report.set("host", host);
    let log = match LogSession::create(root, &command.replace(' ', "-")) {
        Ok(l) => l,
        Err(e) => {
            report.fail(
                EXIT_USAGE,
                format!("cannot create log under {}: {e}", root.display()),
            );
            return (report, String::new());
        }
    };
    report.log_path = Some(log.path.clone());
    let argv = ssh_argv(host, script);
    match log.run(root, &argv, &[]) {
        Ok(status) => {
            if let Some((code, msg)) = ssh_exit(host, status.code()) {
                report.fail(code, msg);
            }
        }
        Err(e) if e.kind() == io::ErrorKind::NotFound => {
            report.fail(EXIT_USAGE, format!("{} not found in PATH", argv[0]));
        }
        Err(e) => report.fail(EXIT_FAILURE, format!("failed to start {}: {e}", argv[0])),
    }
    let text = log.read();
    if !report.ok {
        report.output = tail(&text, FAILURE_TAIL);
    }
    (report, text)
}

fn tail(log: &str, n: usize) -> Vec<String> {
    let lines: Vec<&str> = child_lines(log).collect();
    lines[lines.len().saturating_sub(n)..]
        .iter()
        .map(|s| s.to_string())
        .collect()
}

fn subcommand_name(cmd: &Air15Command) -> &'static str {
    match cmd {
        Air15Command::Status => "status",
        Air15Command::Sync { .. } => "sync",
        Air15Command::Build(_) => "build",
        Air15Command::Logs { .. } => "logs",
        Air15Command::Verify(_) => "verify",
    }
}

/// Run `cmd` on the Mac `host`. The host is validated here as well as in clap:
/// `xr-dev mac` may take it from `$XR_DEV_MAC_HOST`, which clap never sees.
pub fn run(
    cwd: &Path,
    host: &str,
    cmd: &Air15Command,
    env: &dyn Fn(&str) -> Option<String>,
) -> Report {
    let sub = subcommand_name(cmd);
    if !is_safe_host(host) {
        // The bad name stays out of the command label (and any log file name).
        let mut r = Report::usage(
            sub,
            format!("invalid host name '{host}' (an ssh alias such as air13 or air15)"),
        );
        r.set("host", host);
        return r;
    }
    let label = format!("{host} {sub}");
    let root = find_repo_root(cwd);
    match cmd {
        Air15Command::Status => {
            let (mut r, text) = execute(&root, host, &label, &status_script());
            if r.ok {
                r.details.extend(parse_status(&text));
            }
            r
        }
        Air15Command::Sync { branch } => {
            run_sync(&root, host, &label, branch.as_deref(), &sync_script)
        }
        Air15Command::Build(args) => {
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
            r.set("binary_dir", "~/build/openxray");
            if let Some(t) = &args.opts.target {
                r.set("target", t.as_str());
            }
            match args.opts.jobs {
                Some(JobsArg::Fixed(j)) => {
                    r.set("jobs", j);
                }
                Some(JobsArg::Auto) => {
                    r.set("jobs", "auto");
                }
                None => {}
            }
            let names: Vec<&str> = remote_env.iter().map(|(k, _)| k.as_str()).collect();
            r.set("environment", names);
            let child: Vec<&str> = child_lines(&text).collect();
            let summary = diag::extract(&child.join("\n"), args.opts.errors_only);
            if summary.error_count > 0 {
                r.output.clear(); // diagnostics already explain the failure
            }
            r.diag = Some(summary);
            r
        }
        Air15Command::Logs { lines } => {
            let (mut r, text) = execute(&root, host, &label, &logs_script(*lines));
            if r.ok {
                let (file, tail) = parse_logs(&text);
                r.set("remote_log", file);
                r.set("runtime_errors", runtime_errors(&tail));
                r.set("lines_in_log", tail.len());
                r.output = last_lines(&tail, LOGS_OUTPUT_LINES);
            }
            r
        }
        Air15Command::Verify(args) => run_verify(cwd, &root, host, &label, args, env),
    }
}

/// `@@autotest` path and `@@screenshots` list printed by the verify script.
pub fn parse_verify(log: &str) -> (Option<String>, Vec<String>) {
    let s = sections(log);
    let autotest = s
        .get("autotest")
        .and_then(|v| v.first())
        .map(|l| l.trim().to_string());
    let shots = s
        .get("screenshots")
        .map(|v| {
            v.iter()
                .map(|l| l.trim().to_string())
                .filter(|l| !l.is_empty())
                .collect()
        })
        .unwrap_or_default();
    (autotest, shots)
}

/// `@@ref_screenshots` list printed by the verify script when `--compare-renderer` is set.
pub fn parse_verify_ref_screenshots(log: &str) -> Vec<String> {
    sections(log)
        .get("ref_screenshots")
        .map(|v| {
            v.iter()
                .map(|l| l.trim().to_string())
                .filter(|l| !l.is_empty())
                .collect()
        })
        .unwrap_or_default()
}

/// `verify`: validate, one ssh run, scp of the results, local verdict.
fn run_verify(
    cwd: &Path,
    root: &Path,
    host: &str,
    label: &str,
    args: &Air15VerifyArgs,
    env: &dyn Fn(&str) -> Option<String>,
) -> Report {
    let mut plan = match verify::validate(host, args) {
        Ok(p) => p,
        Err(msg) => {
            let mut r = Report::usage(label, msg);
            r.set("host", host);
            return r;
        }
    };
    let compare_dir = match &args.compare_dir {
        Some(p) => match verify::resolve_compare_dir(cwd, p) {
            Ok(d) => Some(d),
            Err(msg) => {
                let mut r = Report::usage(label, msg);
                r.set("host", host);
                return r;
            }
        },
        None => None,
    };
    let staged_saves = compare_dir
        .as_deref()
        .map(|d| plan.apply_staged_saves(d))
        .unwrap_or_default();
    let out_dir: PathBuf = match &args.out_dir {
        Some(p) => cwd.join(p),
        None => root
            .join(LOG_DIR)
            .join(format!("verify-{}", utc_timestamp(SystemTime::now()))),
    };
    let mut r = Report::new(label);
    r.set("host", host);
    r.set("mode", plan.mode());
    r.set("preset", plan.preset.as_str());
    r.set("renderer", plan.renderer.as_str());
    r.set("resolution", plan.resolution.as_str());
    r.set("single_process", plan.single_process);
    if let Some(cmp_r) = &plan.compare_renderer {
        r.set("compare_renderer", cmp_r.as_str());
        r.set("max_flip", plan.max_flip);
    }
    r.set("golden_dir", plan.golden_dir.as_str());
    r.set("out_dir", out_dir.display().to_string());
    r.set("requested_scenes", plan.scenes.clone());
    r.set("timeout_s", plan.timeout);
    r.set("thresholds", plan.thresholds.to_json());
    if let Some(ref_dir) = &compare_dir {
        r.set("compare_dir", ref_dir.display().to_string());
        r.set("max_flip", plan.max_flip);
    }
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
    if !staged_saves.is_empty() {
        r.set(
            "staged_saves",
            staged_saves
                .iter()
                .map(|p| p.display().to_string())
                .collect::<Vec<_>>(),
        );
        let prep = format!(
            "GOLDEN_DIR={golden}\nmkdir -p \"$GOLDEN_DIR/_appdata_/savedgames\" && (cd \"$GOLDEN_DIR/_appdata_/savedgames\" && printf '@@savedir\\n%s\\n@@end\\n' \"$(pwd -P)\")",
            golden = plan.golden_word,
        );
        let prep_argv = ssh_argv(host, &prep);
        let prep_exit = match log.run(root, &prep_argv, &[]) {
            Ok(st) => ssh_exit(host, st.code()),
            Err(e) if e.kind() == io::ErrorKind::NotFound => {
                Some((EXIT_USAGE, format!("{} not found in PATH", prep_argv[0])))
            }
            Err(e) => Some((EXIT_FAILURE, format!("failed to start {}: {e}", prep_argv[0]))),
        };
        if let Some((code, msg)) = prep_exit {
            r.fail(code, format!("cannot prepare remote savedgames dir: {msg}"));
            r.output = tail(&log.read(), FAILURE_TAIL);
            return r;
        }
        let prep_log = log.read();
        let remote_saves_dir = sections(&prep_log)
            .get("savedir")
            .and_then(|v| v.first())
            .map(|s| s.trim().to_string());
        let Some(remote_saves_dir) = remote_saves_dir else {
            r.fail(EXIT_FAILURE, "missing @@savedir from remote host");
            r.output = tail(&log.read(), FAILURE_TAIL);
            return r;
        };
        if !verify::is_safe_remote_file(&remote_saves_dir) {
            r.fail(
                EXIT_FAILURE,
                format!("unsafe remote savedir '{remote_saves_dir}'"),
            );
            r.output = tail(&log.read(), FAILURE_TAIL);
            return r;
        }
        let (_stage_guard, prefixed_saves) = match prepare_prefixed_staged_saves(&staged_saves) {
            Ok(res) => res,
            Err(e) => {
                r.fail(
                    EXIT_FAILURE,
                    format!("failed to prepare prefixed staged saves: {e}"),
                );
                return r;
            }
        };
        let up_argv = scp_upload_argv(host, &prefixed_saves, &remote_saves_dir);
        match log.run(root, &up_argv, &[]) {
            Ok(st) if st.success() => {}
            Ok(st) => {
                let code = st.code().map_or("signal".into(), |c| c.to_string());
                r.fail(
                    EXIT_FAILURE,
                    format!("scp saves to {host} failed (exit {code})"),
                );
                r.output = tail(&log.read(), FAILURE_TAIL);
                return r;
            }
            Err(e) => {
                r.fail(EXIT_FAILURE, format!("failed to start scp: {e}"));
                r.output = tail(&log.read(), FAILURE_TAIL);
                return r;
            }
        }
    }
    let script = verify::verify_script(&plan, &RemoteTools::for_preset(&plan.preset), PATH_EXPORT);
    let argv = ssh_argv(host, &script);
    let remote = match log.run(root, &argv, &[]) {
        Ok(status) => ssh_exit(host, status.code()),
        Err(e) if e.kind() == io::ErrorKind::NotFound => {
            Some((EXIT_USAGE, format!("{} not found in PATH", argv[0])))
        }
        Err(e) => Some((EXIT_FAILURE, format!("failed to start {}: {e}", argv[0]))),
    };
    let fail_with_tail = |mut r: Report, code: i32, msg: String| {
        r.fail(code, msg);
        r.output = tail(&log.read(), FAILURE_TAIL);
        r
    };
    // Unreachable host or missing prerequisite: nothing ran, nothing to copy.
    if let Some((EXIT_USAGE, msg)) = &remote {
        return fail_with_tail(r, EXIT_USAGE, msg.clone());
    }
    let log_text = log.read();
    let (autotest, shots) = parse_verify(&log_text);
    let ref_shots = parse_verify_ref_screenshots(&log_text);
    let Some(autotest) = autotest else {
        let why = remote.map_or_else(|| "remote exit 0".to_string(), |(_, m)| m);
        return fail_with_tail(
            r,
            EXIT_FAILURE,
            format!("no autotest.json reported ({why})"),
        );
    };
    let sources: Vec<String> = std::iter::once(autotest).chain(shots).collect();
    if let Some(bad) = sources
        .iter()
        .chain(ref_shots.iter())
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
            return fail_with_tail(
                r,
                EXIT_FAILURE,
                format!("scp from {host} failed (exit {code})"),
            );
        }
        Err(e) => return fail_with_tail(r, EXIT_FAILURE, format!("failed to start scp: {e}")),
    }
    let ref_out_dir = out_dir.join("ref");
    if !ref_shots.is_empty() {
        if let Err(e) = std::fs::create_dir_all(&ref_out_dir) {
            r.fail(
                EXIT_FAILURE,
                format!("cannot create {}: {e}", ref_out_dir.display()),
            );
            return r;
        }
        let ref_scp = scp_argv(host, &ref_shots, &ref_out_dir);
        match log.run(root, &ref_scp, &[]) {
            Ok(st) if st.success() => {}
            Ok(st) => {
                let code = st.code().map_or("signal".into(), |c| c.to_string());
                return fail_with_tail(
                    r,
                    EXIT_FAILURE,
                    format!("scp ref screenshots from {host} failed (exit {code})"),
                );
            }
            Err(e) => {
                return fail_with_tail(r, EXIT_FAILURE, format!("failed to start scp: {e}"));
            }
        }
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
    let eval = doc.and_then(|d| {
        r.set("git_sha", d.get("git_sha").cloned().unwrap_or(Value::Null));
        verify::evaluate(&d, plan.mode(), &plan.scenes, &plan.thresholds)
    });
    let eval = match eval {
        Ok(e) => e,
        Err(e) => {
            r.set("overall_pass", false);
            return fail_with_tail(r, EXIT_FAILURE, format!("bad autotest.json: {e}"));
        }
    };
    r.set("overall_pass", eval.overall_pass);
    r.set("scenes", eval.scenes);
    let effective_compare_dir = compare_dir.clone().or_else(|| {
        (plan.compare_renderer.is_some() && !plan.generate && !ref_shots.is_empty())
            .then(|| ref_out_dir.clone())
    });
    let flip_err = if let Some(ref_dir) = &effective_compare_dir {
        let scene_filters: Vec<&str> = plan.scenes.clone();
        run_flip_diff(
            root,
            &log,
            ref_dir,
            &out_dir,
            plan.max_flip,
            plan.thresholds.min_ssim,
            &scene_filters,
            env,
            &mut r,
        )
        .err()
    } else if plan.compare_renderer.is_some() && !plan.generate && eval.overall_pass {
        Some("no reference screenshots reported for --compare-renderer".to_string())
    } else {
        None
    };
    if !eval.overall_pass {
        let mut msg = format!("golden scenes failed: {}", eval.failed.join(", "));
        if let Some(fe) = flip_err {
            msg.push_str("; ");
            msg.push_str(&fe);
        }
        r.fail(EXIT_FAILURE, msg);
    } else if let Some(fe) = flip_err {
        return fail_with_tail(r, EXIT_FAILURE, fe);
    } else if let Some((code, msg)) = remote {
        return fail_with_tail(r, code, msg);
    }
    r
}

struct StageDirGuard(PathBuf);

impl Drop for StageDirGuard {
    fn drop(&mut self) {
        let _ = std::fs::remove_dir_all(&self.0);
    }
}

fn prepare_prefixed_staged_saves(sources: &[PathBuf]) -> io::Result<(StageDirGuard, Vec<PathBuf>)> {
    static NEXT_ID: AtomicU64 = AtomicU64::new(0);
    let seq = NEXT_ID.fetch_add(1, Ordering::Relaxed);
    let dir = std::env::temp_dir().join(format!(
        "xr-dev-stage-{}-{seq}",
        std::process::id()
    ));
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir)?;
    let guard = StageDirGuard(dir.clone());
    let mut out = Vec::with_capacity(sources.len());
    for src in sources {
        let name = src
            .file_name()
            .and_then(|n| n.to_str())
            .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "invalid save file name"))?;
        let dst = dir.join(format!("{}{}", verify::STAGED_SAVE_PREFIX, name));
        std::fs::copy(src, &dst)?;
        out.push(dst);
    }
    Ok((guard, out))
}

fn run_flip_diff(
    root: &Path,
    log: &LogSession,
    ref_dir: &Path,
    cand_dir: &Path,
    max_flip: f64,
    min_ssim: f64,
    scene_filters: &[&str],
    env: &dyn Fn(&str) -> Option<String>,
    report: &mut Report,
) -> Result<(), String> {
    let script_path = root.join(verify::VISUAL_DIFF_SCRIPT);
    if !script_path.is_file() {
        return Err(format!(
            "missing visual diff script at {}",
            script_path.display()
        ));
    }
    let flip_out_dir = cand_dir.join("flip");
    let python = verify::flip_python_executable(env);
    let argv = verify::flip_diff_argv(
        &python,
        &script_path,
        ref_dir,
        cand_dir,
        &flip_out_dir,
        max_flip,
        min_ssim,
        scene_filters,
    );
    let status = match log.run(root, &argv, &[]) {
        Ok(st) => st,
        Err(e) if e.kind() == io::ErrorKind::NotFound => {
            return Err(format!("{} not found in PATH", argv[0]));
        }
        Err(e) => return Err(format!("failed to start {}: {e}", argv[0])),
    };
    let json_path = flip_out_dir.join("visual_diff.json");
    let doc_text = std::fs::read_to_string(&json_path).map_err(|e| {
        let code = status.code().map_or("signal".into(), |c| c.to_string());
        format!(
            "visual_diff_flip.py failed (exit {code}) without writing {}: {e}",
            json_path.display()
        )
    })?;
    let doc: Value =
        serde_json::from_str(&doc_text).map_err(|e| format!("bad {}: {e}", json_path.display()))?;
    let eval = verify::evaluate_flip_diff(&doc, max_flip, scene_filters)?;
    report.set(
        "flip_diff",
        serde_json::json!({
            "method": eval.method,
            "max_flip_threshold": max_flip,
            "overall_pass": eval.overall_pass && status.success(),
            "compare_dir": ref_dir.display().to_string(),
            "out_dir": flip_out_dir.display().to_string(),
            "json_path": json_path.display().to_string(),
            "heatmaps": eval.heatmaps,
            "scenes": eval.scenes,
        }),
    );
    if !eval.overall_pass {
        return Err(format!(
            "FLIP visual diff failed: {}",
            eval.failed.join(", ")
        ));
    }
    if !status.success() {
        let code = status.code().map_or("signal".into(), |c| c.to_string());
        return Err(format!("visual_diff_flip.py exited with {code}"));
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::process::Command;

    fn opt_pairs(argv: &[String]) -> Vec<&str> {
        argv.windows(2)
            .filter(|w| w[0] == "-o")
            .map(|w| w[1].as_str())
            .collect()
    }

    /// Drops the leading `PATH_EXPORT` so a script run under local `sh` uses
    /// exactly the PATH the test passes. On macOS runners `/opt/homebrew/bin`
    /// exists and would otherwise shadow test stubs (e.g. a fake `cmake`).
    #[cfg(unix)]
    fn without_homebrew_path(script: &str) -> &str {
        script
            .strip_prefix(PATH_EXPORT)
            .expect("remote scripts start with PATH_EXPORT")
    }

    #[test]
    fn ssh_command_is_hardened() {
        let argv = ssh_argv(HOST, "echo hi");
        assert_eq!(argv[0], "ssh");
        let opts = opt_pairs(&argv);
        for o in [
            "ControlMaster=no",
            "ControlPath=none",
            "ConnectTimeout=5",
            "ServerAliveInterval=4",
            "BatchMode=yes",
        ] {
            assert!(opts.contains(&o), "missing -o {o}");
        }
        assert_eq!(argv[argv.len() - 2], "air15");
        assert_eq!(argv[argv.len() - 1], "/bin/sh -c 'echo hi'");
    }

    #[test]
    fn sync_script_is_git_based() {
        let s = sync_script("m0/04-xr-dev-harness");
        assert!(s.starts_with(PATH_EXPORT));
        assert!(!s.contains("rsync"));
        assert!(s.contains(
            r#"git clone --recurse-submodules -b m0/04-xr-dev-harness https://github.com/blackden/xray-16.git "$HOME/openxray""#
        ));
        assert!(s.contains(
            r#"git -C "$HOME/openxray" fetch origin && git -C "$HOME/openxray" checkout m0/04-xr-dev-harness && git -C "$HOME/openxray" pull --ff-only origin m0/04-xr-dev-harness && git -C "$HOME/openxray" submodule update --init --recursive || exit 1"#
        ));
        assert!(s.contains(r#"if [ ! -d "$HOME/openxray/.git" ]; then"#));
        // Hardened ssh wrapper around it.
        let argv = ssh_argv(HOST, &s);
        let opts = opt_pairs(&argv);
        assert!(opts.contains(&"ControlMaster=no") && opts.contains(&"ControlPath=none"));
        assert_eq!(argv[argv.len() - 2], "air15");
    }

    #[test]
    fn ssh_argv_targets_the_given_host() {
        for host in [DEFAULT_MAC_HOST, HOST] {
            let argv = ssh_argv(host, "true");
            assert_eq!(argv[argv.len() - 2], host);
            assert_eq!(argv.iter().filter(|a| *a == host).count(), 1);
            assert_eq!(opt_pairs(&argv).len(), SSH_OPTIONS.len());
        }
    }

    #[test]
    fn mac_host_resolution() {
        let none = |_: &str| None;
        let set = |v: &'static str| move |k: &str| (k == MAC_HOST_ENV).then(|| v.to_string());
        // `xr-dev mac status` with no flag and no env: air13.
        assert_eq!(mac_host(None, &none), "air13");
        assert_eq!(mac_host(None, &set("air15")), "air15");
        assert_eq!(mac_host(None, &set("")), "air13", "empty env is unset");
        // `xr-dev mac --host air15 build`: the flag beats the env.
        assert_eq!(mac_host(Some("air15"), &set("air13")), "air15");
    }

    #[test]
    fn invalid_host_is_rejected_before_ssh() {
        let cwd = std::env::temp_dir().join(format!("xr-dev-air15-host-{}", std::process::id()));
        std::fs::create_dir_all(&cwd).unwrap();
        let env = |_: &str| None;
        for bad in ["-oProxyCommand=x", "../bad", "", ".x", "a b"] {
            for cmd in [
                Air15Command::Status,
                Air15Command::Logs { lines: 5 },
                Air15Command::Sync {
                    branch: Some("main".into()),
                },
            ] {
                let r = run(&cwd, bad, &cmd, &env);
                assert_eq!(r.exit_code, EXIT_USAGE, "{bad:?}");
                assert!(r.error.as_deref().unwrap().contains("invalid host name"));
                assert_eq!(
                    r.command,
                    subcommand_name(&cmd),
                    "bad host kept out of label"
                );
                assert_eq!(r.details["host"], bad);
            }
        }
        assert!(!cwd.join(crate::runner::LOG_DIR).exists(), "no log, no ssh");
        std::fs::remove_dir_all(&cwd).unwrap();
    }

    #[test]
    fn branch_names() {
        for ok in [
            "main",
            "m0/04-xr-dev-harness",
            "feature/a.b+c",
            "release-1.0",
        ] {
            assert!(is_safe_branch(ok), "{ok}");
        }
        for bad in [
            "", "-x", "a//b", "/a", "a/", "a..b", ".hidden", "a/.b", "x.lock", "a;id", "$(id)",
            "a b", "a.",
        ] {
            assert!(!is_safe_branch(bad), "{bad}");
        }
    }

    /// Runs the real sync script under local `sh` against a local bare repo
    /// (URL swapped in), with a temp HOME: clone, then fast-forward update.
    #[cfg(unix)]
    #[test]
    fn sync_script_clones_then_fast_forwards() {
        let base = std::env::temp_dir().join(format!("xr-dev-air15-sync-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let home = base.join("home");
        let upstream = base.join("upstream");
        std::fs::create_dir_all(&home).unwrap();
        std::fs::create_dir_all(&upstream).unwrap();
        let git_in = |dir: &Path, args: &[&str]| {
            let st = Command::new("git")
                .arg("-C")
                .arg(dir)
                .args(args)
                .env("GIT_CONFIG_GLOBAL", "/dev/null")
                .env("GIT_CONFIG_SYSTEM", "/dev/null")
                .stdout(std::process::Stdio::null())
                .stderr(std::process::Stdio::null())
                .status()
                .unwrap();
            assert!(st.success(), "git {args:?}");
        };
        let commit = |msg: &str| {
            std::fs::write(upstream.join("f.txt"), msg).unwrap();
            git_in(&upstream, &["add", "f.txt"]);
            git_in(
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
        git_in(&upstream, &["init", "-q", "-b", "main"]);
        commit("one");
        git_in(&upstream, &["checkout", "-q", "-b", "m0/01-x"]);
        commit("two");

        let url = format!("file://{}", upstream.display());
        let run = || {
            let script = sync_script("m0/01-x").replace(REPO_URL, &url);
            let out = Command::new("sh")
                .args(["-c", without_homebrew_path(&script)])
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
        let head = |dir: &Path| {
            let o = Command::new("git")
                .arg("-C")
                .arg(dir)
                .args(["rev-parse", "HEAD"])
                .output()
                .unwrap();
            String::from_utf8_lossy(&o.stdout).trim().to_string()
        };

        // Spotlight marker present, excluded from git exactly once, tree clean.
        let never_index_ok = || {
            assert!(home.join("openxray").join(NEVER_INDEX).is_file());
            let exclude = std::fs::read_to_string(home.join("openxray/.git/info/exclude")).unwrap();
            assert_eq!(exclude.lines().filter(|l| *l == NEVER_INDEX).count(), 1);
            let st = Command::new("git")
                .arg("-C")
                .arg(home.join("openxray"))
                .args(["status", "--porcelain"])
                .output()
                .unwrap();
            assert_eq!(String::from_utf8_lossy(&st.stdout), "", "untracked marker");
        };

        let (action, remote) = run();
        assert_eq!(action.as_deref(), Some("clone"));
        assert_eq!(remote.unwrap(), head(&upstream));
        never_index_ok();

        commit("three");
        let (action, remote) = run();
        assert_eq!(action.as_deref(), Some("update"));
        assert_eq!(remote.unwrap(), head(&upstream));
        never_index_ok();

        // A non-git ~/openxray is never touched: prerequisite error (exit 3).
        std::fs::remove_dir_all(home.join("openxray")).unwrap();
        std::fs::create_dir_all(home.join("openxray")).unwrap();
        std::fs::write(home.join("openxray/keep.txt"), "x").unwrap();
        let script = sync_script("m0/01-x").replace(REPO_URL, &url);
        let st = Command::new("sh")
            .args(["-c", without_homebrew_path(&script)])
            .env("HOME", &home)
            .stderr(std::process::Stdio::null())
            .status()
            .unwrap();
        assert_eq!(st.code(), Some(EXIT_PREREQ));
        assert!(home.join("openxray/keep.txt").is_file());
        assert!(
            !home.join("openxray").join(NEVER_INDEX).exists(),
            "untouched"
        );
        std::fs::remove_dir_all(&base).unwrap();
    }

    #[test]
    fn build_script_uses_single_build_dir_and_homebrew_path() {
        let s = build_script("macos-arm64-debug", &BuildOpts::default(), &[]);
        assert!(s.starts_with(r#"export PATH="/opt/homebrew/bin:$PATH""#));
        assert!(s.contains(r#"B="$HOME/build/openxray""#));
        assert!(s.contains(
            r#"cmake -S "$HOME/openxray" -B "$B" $fresh --preset macos-arm64-debug || exit 1"#
        ));
        assert!(s.contains("--jobserver-auth=fifo:$_xr_fifo"));
        assert!(s.ends_with(r#"cmake --build "$B" || exit 1"#));
        assert_eq!(s.matches("build/openxray").count(), 1, "only one build dir");
        assert_eq!(s.matches(" -B ").count(), 1);
        assert!(!s.contains("--parallel"));

        let opts = BuildOpts {
            target: Some("xr_3da".into()),
            jobs: Some(JobsArg::Fixed(6)),
            errors_only: false,
        };
        let s = build_script("macos-arm64-release", &opts, &[]);
        assert!(s.ends_with(r#"cmake --build "$B" --target xr_3da --parallel 6 || exit 1"#));

        let auto_opts = BuildOpts {
            target: Some("xr_3da".into()),
            jobs: Some(JobsArg::Auto),
            errors_only: false,
        };
        let s_auto = build_script("macos-arm64-release", &auto_opts, &[]);
        assert!(s_auto.contains("--jobserver-auth=fifo:$_xr_fifo"));
        assert!(s_auto.ends_with(r#"cmake --build "$B" --target xr_3da || exit 1"#));
        assert!(!s_auto.contains("--parallel"));
    }

    #[cfg(unix)]
    #[test]
    fn build_script_attaches_fifo_only_when_ninja_ge_1_12() {
        use std::os::unix::fs::PermissionsExt;
        let home = std::env::temp_dir().join(format!("xr-dev-air15-fifo-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&home);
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
             [ \"$1\" = -S ] && : > \"$HOME/build/openxray/CMakeCache.txt\"\n\
             exit 0\n",
        )
        .unwrap();
        std::fs::set_permissions(&fake_cmake, std::fs::Permissions::from_mode(0o755)).unwrap();

        let fake_ninja = bin.join("ninja");
        let run_with_ninja = |ver: &str| {
            std::fs::write(&fake_ninja, format!("#!/bin/sh\necho '{ver}'\n")).unwrap();
            std::fs::set_permissions(&fake_ninja, std::fs::Permissions::from_mode(0o755)).unwrap();
            let script = build_script(
                "macos-arm64-debug",
                &BuildOpts {
                    jobs: Some(JobsArg::Auto),
                    ..BuildOpts::default()
                },
                &[],
            );
            let st = Command::new("sh")
                .args(["-c", without_homebrew_path(&script)])
                .env("HOME", &home)
                .env("PATH", format!("{}:/usr/bin:/bin", bin.display()))
                .env_remove("XDG_STATE_HOME")
                .env_remove("MAKEFLAGS")
                .stdout(std::process::Stdio::null())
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
            last_ok.contains(&format!("MAKEFLAGS=--jobserver-auth=fifo:{}", fifo.display())),
            "{ok_calls}"
        );
        assert!(!last_ok.contains("--parallel"), "{ok_calls}");

        let old_calls = run_with_ninja("1.11.1");
        let last_old = old_calls.lines().last().unwrap();
        assert!(last_old.ends_with("MAKEFLAGS=unset"), "{old_calls}");
        assert!(!last_old.contains("--parallel"), "{old_calls}");

        std::fs::remove_dir_all(&home).unwrap();
    }

    #[test]
    fn scripts_keep_spotlight_out_of_source_and_build_dirs() {
        let b = build_script("macos-arm64-debug", &BuildOpts::default(), &[]);
        assert!(b.contains("\n: > \"$B/.metadata_never_index\"\n"));
        assert!(b.contains("\n: > \"$HOME/openxray/.metadata_never_index\"\n"));
        // After mkdir of the build dir, before configure.
        let marker = b.find("$B/.metadata_never_index").unwrap();
        assert!(b.find("mkdir -p \"$B\"").unwrap() < marker);
        assert!(marker < b.find("cmake -S").unwrap());

        let s = sync_script("main");
        assert!(s.contains("\n: > \"$HOME/openxray/.metadata_never_index\"\n"));
        assert!(
            s.contains(r#"grep -qxF '.metadata_never_index' "$HOME/openxray/.git/info/exclude""#)
        );
        // Only after clone/update succeeded (the non-git guard exits first).
        assert!(s.find("fi\n: > ").unwrap() > s.find("git clone").unwrap());
    }

    #[test]
    fn preset_environment_is_exported_before_configure() {
        let p = presets::resolve(
            crate::build::tests::PRESETS_FIXTURE,
            Path::new("/home/claude/xray"),
            "linux-headless-debug",
            &|k: &str| (k == "HOME").then(|| "/home/claude".to_string()),
        )
        .unwrap();
        let s = build_script(
            "macos-arm64-debug",
            &BuildOpts::default(),
            &p.sh_environment(REMOTE_SRC),
        );
        assert!(s.contains(
            "\nexport CCACHE_SLOPPINESS=\"pch_defines,time_macros,include_file_mtime,include_file_ctime\"\n"
        ));
        // $env{HOME} stays a remote reference, never the local /home/claude.
        assert!(s.contains("\nexport CCACHE_DIR=\"${HOME}/.cache/ccache\"\n"));
        assert!(!s.contains("/home/claude"));
        let export = s.find("export CCACHE_SLOPPINESS").unwrap();
        assert!(export < s.find("cmake -S").unwrap());
    }

    /// Runs the real script under local `sh` with a fake `cmake` and a temp
    /// HOME: checks `--fresh` on preset switch and env reaching `cmake --build`.
    #[cfg(unix)]
    #[test]
    fn preset_switch_reconfigures_fresh_and_env_reaches_build() {
        use std::os::unix::fs::PermissionsExt;
        let home = std::env::temp_dir().join(format!("xr-dev-air15-sim-{}", std::process::id()));
        let bin = home.join("fakebin");
        std::fs::create_dir_all(home.join("openxray")).unwrap();
        std::fs::create_dir_all(&bin).unwrap();
        std::fs::write(home.join("openxray/CMakePresets.json"), "{}").unwrap();
        let fake = bin.join("cmake");
        std::fs::write(
            &fake,
            "#!/bin/sh\n\
             echo \"cmake $* | SLOPPINESS=${CCACHE_SLOPPINESS:-unset}\" >> \"$HOME/calls\"\n\
             [ \"$1\" = -S ] && : > \"$HOME/build/openxray/CMakeCache.txt\"\n\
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
                .args(["-c", without_homebrew_path(&script)])
                .env("HOME", &home)
                .env("PATH", format!("{}:/usr/bin:/bin", bin.display()))
                .stdout(std::process::Stdio::null())
                .status()
                .unwrap();
            assert!(st.success());
            let calls = std::fs::read_to_string(home.join("calls")).unwrap();
            std::fs::remove_file(home.join("calls")).unwrap();
            calls
        };
        let marker = home.join("build/openxray").join(PRESET_MARKER);

        let first = run("macos-arm64-debug");
        assert!(!first.contains("--fresh"), "{first}");
        assert!(home.join("build/openxray").join(NEVER_INDEX).is_file());
        assert!(home.join("openxray").join(NEVER_INDEX).is_file());
        assert!(first.contains("--build"));
        assert!(
            first.lines().all(|l| l.ends_with("SLOPPINESS=pch_defines")),
            "preset env must reach configure and build:\n{first}"
        );
        assert_eq!(
            std::fs::read_to_string(&marker).unwrap(),
            "macos-arm64-debug\n"
        );

        assert!(
            !run("macos-arm64-debug").contains("--fresh"),
            "same preset: incremental"
        );

        let switched = run("macos-arm64-tracy");
        assert!(
            switched
                .lines()
                .next()
                .unwrap()
                .contains(" --fresh --preset macos-arm64-tracy")
        );
        assert_eq!(
            std::fs::read_to_string(&marker).unwrap(),
            "macos-arm64-tracy\n"
        );

        // Cache from an older xr-dev (no marker yet) is also rebuilt.
        std::fs::remove_file(&marker).unwrap();
        assert!(run("macos-arm64-tracy").contains("--fresh"));
        std::fs::remove_dir_all(&home).unwrap();
    }

    #[test]
    fn scripts_export_homebrew_path_and_parse_as_posix_sh() {
        let scripts = [
            status_script(),
            build_script(
                "macos-arm64-debug",
                &BuildOpts::default(),
                &[("CCACHE_SLOPPINESS".into(), "\"a,b\"".into())],
            ),
            logs_script(50),
            sync_script("m0/04-xr-dev-harness"),
        ];
        for s in &scripts {
            assert!(s.starts_with(PATH_EXPORT));
            // `sh -n`: syntax check only, nothing runs, no network.
            let ok = Command::new("sh").args(["-n", "-c", s]).status().unwrap();
            assert!(ok.success(), "sh -n rejected:\n{s}");
            // The quoted form must survive one round of shell parsing unchanged.
            let out = Command::new("sh")
                .args(["-c", &format!("printf %s {}", sh_quote(s))])
                .output()
                .unwrap();
            assert_eq!(String::from_utf8(out.stdout).unwrap(), *s);
        }
        assert!(status_script().contains(r#"du -sh "$HOME/build/openxray""#));
        assert!(status_script().contains("STALKER-CoP"));
        assert!(logs_script(50).contains("tail -n 50"));
    }

    #[test]
    fn status_parsing() {
        let log = "[xr-dev] $ ssh -o ControlMaster=no air15 '...'\n\
@@disk\n\
Filesystem     1024-blocks      Used Available Capacity  Mounted on\n\
/dev/disk3s1s1   239362496  10234567  15728640    40%    /\n\
@@build_dir\n\
3.4G\n\
@@game\n\
present\n\
@@procs\n\
4242 xr_3da\n\
@@end\n\
[xr-dev] exit: 0\n";
        let m = parse_status(log);
        assert_eq!(m["disk_avail_gib"], 15.0);
        assert_eq!(m["disk_size_gib"], 228.3);
        assert_eq!(m["disk_low"], true);
        assert_eq!(m["disk_capacity"], "40%");
        assert_eq!(m["build_dir_size"], "3.4G");
        assert_eq!(m["game_present"], true);
        assert_eq!(m["processes"], serde_json::json!(["4242 xr_3da"]));

        let m = parse_status("@@disk\n@@build_dir\nabsent\n@@game\nabsent\n@@procs\n@@end\n");
        assert_eq!(m["build_dir_size"], Value::Null);
        assert_eq!(m["game_present"], false);
        assert_eq!(m["processes"], serde_json::json!([]));
        assert!(m.get("disk_low").is_none());
    }

    #[test]
    fn logs_parsing_and_runtime_errors() {
        let log = "[xr-dev] $ ssh air15 x\n@@file\n/Users/r/Library/Application Support/OpenXRay/logs/openxray_ragnar.log\n\
@@tail\n* loading level\n! Can't find texture 'x'\n! Can't find texture 'x'\nFATAL ERROR\nfine\n[xr-dev] exit: 0\n";
        let (file, tail) = parse_logs(log);
        assert_eq!(
            file.as_deref(),
            Some("/Users/r/Library/Application Support/OpenXRay/logs/openxray_ragnar.log")
        );
        assert_eq!(tail.len(), 5);
        assert_eq!(
            runtime_errors(&tail),
            vec![
                "! Can't find texture 'x'".to_string(),
                "FATAL ERROR".to_string()
            ]
        );
        let many: Vec<String> = (0..2000).map(|i| format!("! e{i}")).collect();
        assert_eq!(runtime_errors(&many).len(), MAX_DIAGNOSTICS);
        let shown = last_lines(&many, LOGS_OUTPUT_LINES);
        assert_eq!(shown.len(), 25, "stdout stays bounded for --lines 2000");
        assert_eq!(shown.last().unwrap(), "! e1999");
        assert_eq!(last_lines(&tail, LOGS_OUTPUT_LINES), tail);
    }

    #[test]
    fn exit_mapping() {
        assert_eq!(ssh_exit(HOST, Some(0)), None);
        let (code, msg) = ssh_exit(HOST, Some(255)).unwrap();
        assert_eq!(code, EXIT_USAGE);
        assert!(msg.starts_with("ssh to air15 failed"), "{msg}");
        let (code, msg) = ssh_exit(DEFAULT_MAC_HOST, Some(EXIT_PREREQ)).unwrap();
        assert_eq!(code, EXIT_USAGE);
        assert_eq!(msg, "missing prerequisite on air13 (see log)");
        assert_eq!(ssh_exit(HOST, Some(1)).unwrap().0, EXIT_FAILURE);
        assert_eq!(ssh_exit(HOST, None).unwrap().0, EXIT_FAILURE);
    }

    #[test]
    fn build_policy() {
        let env = |_: &str| None;
        let nowhere = std::env::temp_dir().join(format!("xr-dev-air15-{}", std::process::id()));
        let mk = |preset: &str, target: Option<&str>| Air15BuildArgs {
            preset: preset.into(),
            opts: BuildOpts {
                target: target.map(String::from),
                ..BuildOpts::default()
            },
        };
        assert!(validate_build(&nowhere, &mk("macos-arm64-debug", Some("xr_3da")), &env).is_ok());
        assert!(validate_build(&nowhere, &mk("linux-release", None), &env).is_err());
        assert!(validate_build(&nowhere, &mk("macos-x;id", None), &env).is_err());
        assert!(validate_build(&nowhere, &mk("macos-arm64-debug", Some("$(id)")), &env).is_err());
    }

    #[test]
    fn build_policy_checks_local_presets_when_present() {
        let root = std::env::temp_dir().join(format!("xr-dev-air15-p-{}", std::process::id()));
        std::fs::create_dir_all(&root).unwrap();
        std::fs::write(
            root.join(presets::PRESETS_FILE),
            r#"{"configurePresets":[{"name":"macos-arm64-debug","binaryDir":"b"}]}"#,
        )
        .unwrap();
        let args = |p: &str| Air15BuildArgs {
            preset: p.into(),
            opts: BuildOpts::default(),
        };
        let env = |_: &str| None;
        assert!(validate_build(&root, &args("macos-arm64-debug"), &env).is_ok());
        let err = validate_build(&root, &args("macos-arm64-tracy"), &env).unwrap_err();
        assert!(err.contains("not found"), "{err}");
        std::fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn scp_uses_the_same_hardened_options() {
        let srcs = vec![
            "/Users/r/Games/STALKER-CoP-golden/autotest.json".to_string(),
            "/Users/r/Games/STALKER-CoP-golden/_appdata_/screenshots/golden_01_zaton_day.jpg"
                .to_string(),
        ];
        let argv = scp_argv(DEFAULT_MAC_HOST, &srcs, Path::new("/tmp/out"));
        assert_eq!(argv[0], "scp");
        assert_eq!(opt_pairs(&argv), SSH_OPTIONS);
        assert_eq!(opt_pairs(&ssh_argv(DEFAULT_MAC_HOST, "true")), SSH_OPTIONS);
        let dashdash = argv.iter().position(|a| a == "--").unwrap();
        assert!(
            argv[1..dashdash]
                .iter()
                .all(|a| a.starts_with('-') || a.contains('='))
        );
        assert_eq!(
            &argv[dashdash + 1..],
            [
                "air13:/Users/r/Games/STALKER-CoP-golden/autotest.json",
                "air13:/Users/r/Games/STALKER-CoP-golden/_appdata_/screenshots/golden_01_zaton_day.jpg",
                "/tmp/out",
            ]
        );

        let up = scp_upload_argv(
            "macmini",
            &[PathBuf::from("/tmp/saves/golden_01_zaton_day.scop")],
            "/Users/r/Games/STALKER-CoP-golden/_appdata_/savedgames",
        );
        assert_eq!(up[0], "scp");
        assert_eq!(opt_pairs(&up), SSH_OPTIONS);
        let up_dd = up.iter().position(|a| a == "--").unwrap();
        assert_eq!(
            &up[up_dd + 1..],
            [
                "/tmp/saves/golden_01_zaton_day.scop",
                "macmini:/Users/r/Games/STALKER-CoP-golden/_appdata_/savedgames/",
            ]
        );
    }

    #[test]
    fn verify_markers_parse() {
        let log = "[xr-dev] $ ssh air13 x\nxr-dev: golden_01_zaton_day: PASS \n@@autotest\n/U/g/autotest.json\n\
@@out_dir\n/U/g/_appdata_/screenshots\n@@screenshots\n/U/g/_appdata_/screenshots/a.jpg\n\
/U/g/_appdata_/screenshots/b.jpg\n@@overall_pass\ntrue\n@@end\n[xr-dev] exit: 0\n";
        let (autotest, shots) = parse_verify(log);
        assert_eq!(autotest.as_deref(), Some("/U/g/autotest.json"));
        assert_eq!(
            shots,
            [
                "/U/g/_appdata_/screenshots/a.jpg",
                "/U/g/_appdata_/screenshots/b.jpg"
            ]
        );
        assert_eq!(parse_verify("prereq failed\n"), (None, vec![]));
    }

    #[test]
    fn verify_rejects_bad_input_before_ssh() {
        let cwd = std::env::temp_dir().join(format!("xr-dev-air15-verify-{}", std::process::id()));
        std::fs::create_dir_all(&cwd).unwrap();
        let env = |_: &str| None;
        let ok = crate::verify::tests::args();
        let r = run(
            &cwd,
            "-oProxyCommand=x",
            &Air15Command::Verify(ok.clone()),
            &env,
        );
        assert_eq!(r.exit_code, EXIT_USAGE);
        assert_eq!(r.command, "verify");
        for bad in [
            Air15VerifyArgs {
                scene: vec!["golden_01_zaton_day;id".into()],
                ..ok.clone()
            },
            Air15VerifyArgs {
                scene: vec!["golden_06".into()],
                ..ok.clone()
            },
            Air15VerifyArgs {
                golden_dir: "$HOME/../../etc".into(),
                ..ok.clone()
            },
            Air15VerifyArgs {
                game_dir: "/x\ny".into(),
                ..ok.clone()
            },
            Air15VerifyArgs {
                timeout: 5,
                ..ok.clone()
            },
            Air15VerifyArgs {
                compare_dir: Some(cwd.join("no-such-compare-dir")),
                ..ok.clone()
            },
            Air15VerifyArgs {
                max_flip: Some(0.1),
                ..ok.clone()
            },
            Air15VerifyArgs {
                single_process: true,
                generate: true,
                ..ok.clone()
            },
            Air15VerifyArgs {
                single_process: true,
                compare_renderer: Some("renderer_r3".into()),
                ..ok.clone()
            },
            Air15VerifyArgs {
                single_process: true,
                isolated_processes: true,
                ..ok.clone()
            },
        ] {
            let r = run(&cwd, "air13", &Air15Command::Verify(bad.clone()), &env);
            assert_eq!(r.exit_code, EXIT_USAGE, "{bad:?}");
            assert_eq!(r.command, "air13 verify");
            assert_eq!(r.details["host"], "air13");
        }
        assert!(!cwd.join(LOG_DIR).exists(), "no log, no ssh");
        std::fs::remove_dir_all(&cwd).unwrap();
    }

    #[test]
    fn run_flip_diff_attaches_report_and_enforces_threshold() {
        let root = find_repo_root(Path::new(env!("CARGO_MANIFEST_DIR")));
        if !root.join(verify::VISUAL_DIFF_SCRIPT).is_file() {
            return;
        }
        let base = std::env::temp_dir().join(format!("xr-dev-air15-flip-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let ref_dir = base.join("ref");
        let cand_dir = base.join("cand");
        std::fs::create_dir_all(&ref_dir).unwrap();
        std::fs::create_dir_all(&cand_dir).unwrap();
        let ppm = |r: u8, g: u8, b: u8| -> Vec<u8> {
            let mut out = b"P6\n8 8\n255\n".to_vec();
            for _ in 0..64 {
                out.extend_from_slice(&[r, g, b]);
            }
            out
        };
        std::fs::write(ref_dir.join("golden_01_zaton_day.ppm"), ppm(10, 20, 30)).unwrap();
        std::fs::write(cand_dir.join("golden_01_zaton_day.ppm"), ppm(10, 20, 30)).unwrap();
        let log = LogSession::create(&base, "flip-test").unwrap();
        let env = |k: &str| std::env::var(k).ok();
        let mut rep = Report::new("air13 verify");
        run_flip_diff(
            &root,
            &log,
            &ref_dir,
            &cand_dir,
            0.15,
            0.85,
            &["golden_01_zaton_day"],
            &env,
            &mut rep,
        )
        .unwrap();
        assert_eq!(rep.details["flip_diff"]["overall_pass"], true);
        assert_eq!(
            rep.details["flip_diff"]["heatmaps"]
                .as_array()
                .unwrap()
                .len(),
            1
        );
        let hm = rep.details["flip_diff"]["heatmaps"][0].as_str().unwrap();
        assert!(Path::new(hm).is_file(), "heatmap missing: {hm}");

        // Missing expected scene in ref_dir fails closed instead of silently passing.
        let mut missing_rep = Report::new("air13 verify");
        let missing_err = run_flip_diff(
            &root,
            &log,
            &ref_dir,
            &cand_dir,
            0.15,
            0.85,
            &["golden_01_zaton_day", "golden_05_ui_pda"],
            &env,
            &mut missing_rep,
        )
        .unwrap_err();
        assert!(missing_err.contains("golden_05_ui_pda"), "{missing_err}");
        assert_eq!(missing_rep.details["flip_diff"]["overall_pass"], false);

        // Overwrite candidate with white -> exceeds 0.15 max_flip.
        std::fs::write(cand_dir.join("golden_01_zaton_day.ppm"), ppm(250, 250, 250)).unwrap();
        let mut fail_rep = Report::new("air13 verify");
        let err = run_flip_diff(
            &root,
            &log,
            &ref_dir,
            &cand_dir,
            0.15,
            0.85,
            &["golden_01_zaton_day"],
            &env,
            &mut fail_rep,
        )
        .unwrap_err();
        assert!(err.contains("golden_01_zaton_day"), "{err}");
        assert_eq!(fail_rep.details["flip_diff"]["overall_pass"], false);
        let _ = std::fs::remove_dir_all(&base);
    }

    #[test]
    fn prepare_prefixed_staged_saves_prefixes_and_cleans_up_on_drop() {
        let base = std::env::temp_dir().join(format!("xr-dev-air15-stage-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        std::fs::create_dir_all(&base).unwrap();
        let src = base.join("golden_01_zaton_day.scop");
        std::fs::write(&src, b"save-bytes").unwrap();
        let stage_dir_path;
        {
            let (guard, prefixed) = prepare_prefixed_staged_saves(&[src]).unwrap();
            stage_dir_path = guard.0.clone();
            assert_eq!(prefixed.len(), 1);
            assert_eq!(
                prefixed[0].file_name().and_then(|n| n.to_str()),
                Some("xr_cb_golden_01_zaton_day.scop")
            );
            assert_eq!(std::fs::read(&prefixed[0]).unwrap(), b"save-bytes");
        }
        assert!(!stage_dir_path.exists());
        let _ = std::fs::remove_dir_all(&base);
    }

    #[test]
    fn verify_script_is_posix_and_starts_with_homebrew_path() {
        let plan = crate::verify::validate("air13", &crate::verify::tests::args()).unwrap();
        let s = verify::verify_script(&plan, &RemoteTools::default(), PATH_EXPORT);
        assert!(s.starts_with(PATH_EXPORT));
        let ok = Command::new("sh").args(["-n", "-c", &s]).status().unwrap();
        assert!(ok.success());
        assert!(without_homebrew_path(&s).starts_with("\nprereq() {"));
    }

    #[test]
    fn verify_ref_screenshots_parse_and_preset_binary() {
        let log = "@@autotest\n/U/g/autotest.json\n@@screenshots\n/U/g/s.jpg\n@@ref_screenshots\n/U/g/ref/s.jpg\n@@overall_pass\ntrue\n@@end\n";
        assert_eq!(parse_verify_ref_screenshots(log), ["/U/g/ref/s.jpg"]);
        assert!(parse_verify_ref_screenshots("no ref").is_empty());

        let mut args = crate::verify::tests::args();
        args.preset = "macos-arm64-release".into();
        args.renderer = "renderer_sdl_gpu".into();
        args.resolution = "1920x1080".into();
        let plan = crate::verify::validate("air13", &args).unwrap();
        let s = verify::verify_script(&plan, &RemoteTools::for_preset(&plan.preset), PATH_EXPORT);
        assert!(s.contains("bin/arm64/Release/xr_3da"));
        assert!(s.contains("renderer renderer_sdl_gpu"));
        assert!(s.contains("vid_mode 1920x1080 (60Hz)"));
    }
}
