//! `xr-dev mac verify` / `xr-dev air15 verify`: golden-scene boot test on the Mac.
//!
//! One ssh call runs [`verify_script`] on the Mac: POSIX sh preflight and
//! `~/Games/STALKER-CoP-golden/` layout, then an embedded `/usr/bin/python3`
//! (stdlib only) that launches `xr_3da -golden <mode>:<scene>` per scene with a
//! hard timeout, parses the engine log, decodes screenshots through
//! `/usr/bin/sips -s format bmp`, and writes `autotest.json` (SPEC §3.3).
//! The script prints `@@autotest` / `@@out_dir` / `@@screenshots`; `air15.rs`
//! copies those files with `scp` and [`evaluate`] re-checks every gate locally
//! with the CLI thresholds, so a stale or partial `autotest.json` cannot pass.

use std::path::{Path, PathBuf};

use serde_json::{Value, json};

use crate::air15::EXIT_PREREQ;
use crate::cli::Air15VerifyArgs;
use crate::util::{is_safe_name, sh_quote};

/// The canonical golden scenes, in run order (`golden_01` first: in `--generate`
/// the other four start from its save).
pub const SCENES: [&str; 5] = [
    "golden_01_zaton_day",
    "golden_02_storm_rain",
    "golden_03_night_light",
    "golden_04_combat_efx",
    "golden_05_ui_pda",
];
/// Scene whose save every other `gen` scene loads.
pub const BASE_SCENE: &str = SCENES[0];
pub const DEFAULT_GOLDEN_DIR: &str = "$HOME/Games/STALKER-CoP-golden";
pub const DEFAULT_GAME_DIR: &str = "$HOME/Games/STALKER-CoP";
/// `XRAY_COMPILE_OUTPUT_FOLDER` of `macos-arm64-debug` (cmake/XRay.Build.cmake).
pub const XR_3DA: &str = "$HOME/openxray/bin/arm64/Debug/xr_3da";
/// Repo gamedata (shaders, `openxray.ltx`, `xr_golden.script`).
pub const REPO_GAMEDATA: &str = "$HOME/openxray/res/gamedata";
/// Preset that produces [`XR_3DA`]; recorded in `autotest.json`.
pub const VERIFY_PRESET: &str = "macos-arm64-debug";
pub const AUTOTEST_VERSION: u64 = 1;
/// SCENE_DONE → process exit must stay below this.
pub const MAX_QUIT_MS: u64 = 15_000;
pub const MAX_NEW_GL_ERRORS: u64 = 0;
pub const DEFAULT_MAX_FLIP: f64 = 0.15;
pub const VISUAL_DIFF_SCRIPT: &str = "scripts/qa/visual_diff_flip.py";
/// Game install entries linked read-only into the golden dir.
pub const GAME_LINKS: [&str; 5] = ["resources", "localization", "levels", "patches", "mp"];

/// Pinned console settings. No `rs_fullscreen off`: `CCC_Fullscreen("off")`
/// rewrites `vid_window_mode st_opt_windowed` to borderless.
pub const USER_GOLDEN_LTX: &str = "renderer renderer_r3
vid_window_mode st_opt_windowed
vid_mode 1280x720 (60Hz)
rs_v_sync off
rs_always_active on
keypress_on_start 0
debug_show_red_text 0
";

/// `res/fsgame.ltx` layout with `$fs_root$` = the golden dir (`-fsltx`), so
/// logs, screenshots and saves land in `<golden>/_appdata_/`.
pub const FSGAME_LTX: &str = r"$app_data_root$         = true|  false| $fs_root$|            _appdata_\
$arch_dir$              = false| false| $fs_root$
$game_arch_mp$          = false| false| $fs_root$|            mp\
$arch_dir_levels$       = false| false| $fs_root$|            levels\
$arch_dir_resources$    = false| false| $fs_root$|            resources\
$arch_dir_localization$ = false| false| $fs_root$|            localization\
$arch_dir_patches$      = false| true|  $fs_root$|            patches\
$game_data$             = false| true|  $fs_root$|            gamedata\
$game_ai$               = true|  false| $game_data$|          ai\
$game_spawn$            = true|  false| $game_data$|          spawns\
$game_levels$           = true|  false| $game_data$|          levels\
$game_meshes$           = true|  true|  $game_data$|          meshes\|       *.ogf;*.omf|   Game Object files
$game_anims$            = true|  true|  $game_data$|          anims\|        *.anm;*.anms|  Animation files
$game_dm$               = true|  true|  $game_data$|          meshes\|       *.dm|          Detail Model files
$game_shaders$          = true|  true|  $game_data$|          shaders\
$game_sounds$           = true|  true|  $game_data$|          sounds\
$game_textures$         = true|  true|  $game_data$|          textures\
$game_config$           = true|  false| $game_data$|          configs\
$game_weathers$         = true|  false| $game_config$|        environment\weathers
$game_weather_effects$  = true|  false| $game_config$|        environment\weather_effects
$textures$              = true|  true|  $game_data$|          textures\
$level$                 = false| false| $game_levels$
$game_scripts$          = true|  false| $game_data$|          scripts\|      *.script|      Game script files
$logs$                  = true|  false| $app_data_root$|      logs\
$screenshots$           = true|  false| $app_data_root$|      screenshots\
$game_saves$            = true|  false| $app_data_root$|      savedgames\
$downloads$             = false| false| $app_data_root$
";

/// Absolute tool paths on the Mac (tests swap in local stubs).
#[derive(Debug, Clone)]
pub struct RemoteTools {
    pub xr_3da: String,
    pub sips: String,
    pub python3: String,
    pub caffeinate: String,
}

impl Default for RemoteTools {
    fn default() -> Self {
        Self {
            xr_3da: XR_3DA.into(),
            sips: "/usr/bin/sips".into(),
            python3: "/usr/bin/python3".into(),
            caffeinate: "/usr/bin/caffeinate".into(),
        }
    }
}

/// Gate thresholds; always the CLI values, never read back from the Mac.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Thresholds {
    pub min_fps: f64,
    pub min_ssim: f64,
    pub max_quit_ms: u64,
    pub max_new_gl_errors: u64,
}

impl Thresholds {
    pub fn to_json(self) -> Value {
        json!({
            "min_fps": self.min_fps,
            "min_ssim": self.min_ssim,
            "max_quit_ms": self.max_quit_ms,
            "max_new_gl_errors": self.max_new_gl_errors,
        })
    }
}

/// Validated `verify` request: everything the remote script interpolates.
#[derive(Debug, Clone)]
pub struct VerifyPlan {
    pub host: String,
    pub generate: bool,
    /// Requested scenes in canonical order, deduplicated.
    pub scenes: Vec<&'static str>,
    /// `--golden-dir` as typed (for the report).
    pub golden_dir: String,
    /// Shell word for the golden dir (`"$HOME"/…` or quoted absolute path).
    pub golden_word: String,
    pub game_word: String,
    pub timeout: u32,
    pub thresholds: Thresholds,
    pub max_flip: f64,
}

impl VerifyPlan {
    /// `gen` or `verify` (the `-golden <mode>:` prefix and `autotest.json` mode).
    pub fn mode(&self) -> &'static str {
        if self.generate { "gen" } else { "verify" }
    }
}

/// `--scene` value parser: a canonical scene id only.
pub fn parse_scene(s: &str) -> Result<String, String> {
    canonical_scene(s)
        .map(str::to_string)
        .ok_or_else(|| format!("unknown golden scene '{s}' (one of: {})", SCENES.join(", ")))
}

fn canonical_scene(s: &str) -> Option<&'static str> {
    if !is_safe_name(s) {
        return None;
    }
    SCENES.iter().copied().find(|c| *c == s)
}

/// `--golden-dir` / `--game-dir` value parser.
pub fn parse_remote_dir(s: &str) -> Result<String, String> {
    remote_dir_word(s).map(|_| s.to_string())
}

/// Engine flags matched with a bare `strstr(Core.Params, "-flag")` (no
/// trailing space): inside the `-fsltx` path they would switch the game
/// (`-cs`/`-soc`/`-shoc`), drop xrGame (`-nogame`), change the renderer
/// (`-r1`/`-r2`/`-r4`/`-rgl`) or silence the log and sound the gates read.
pub const FLAG_COLLISIONS: [&str; 12] = [
    "-cs",
    "-soc",
    "-shoc",
    "-nogame",
    "-cache",
    "-r1",
    "-r2",
    "-r4",
    "-rgl",
    "-nolog",
    "-nosound",
    "-designer",
];

/// Shell word for a remote directory: `$HOME/x`, `~/x` or `/abs/x`.
///
/// `$HOME` / `~` stay a remote expansion (`"$HOME"/x`), the rest is
/// [`sh_quote`]d. Rejected: relative paths (they depend on the ssh cwd), `..`,
/// whitespace (the engine splits `-fsltx` at spaces), control characters,
/// any other `$`, backtick or backslash, and [`FLAG_COLLISIONS`] substrings
/// (the engine scans the whole command line, `-fsltx` path included).
pub fn remote_dir_word(s: &str) -> Result<String, String> {
    let bad = |why: &str| Err(format!("invalid remote directory '{s}': {why}"));
    if s.is_empty() {
        return bad("empty");
    }
    if let Some(flag) = FLAG_COLLISIONS.iter().find(|f| s.contains(*f)) {
        return bad(&format!(
            "contains '{flag}', which the engine would read as its {flag} command-line flag"
        ));
    }
    if s.contains("..") {
        return bad("'..' is not allowed");
    }
    if s.chars().any(|c| c.is_control() || c.is_whitespace()) {
        return bad("whitespace or control characters");
    }
    let (home, rest) = if s == "$HOME" || s == "~" {
        (true, "")
    } else if let Some(r) = s.strip_prefix("$HOME/").or_else(|| s.strip_prefix("~/")) {
        (true, r)
    } else if s.starts_with('/') {
        (false, s)
    } else {
        return bad("must start with /, ~/ or $HOME/");
    };
    if rest.chars().any(|c| "$`\\\"'".contains(c)) {
        return bad("shell metacharacters");
    }
    let rest = rest.trim_end_matches('/');
    Ok(match (home, rest.is_empty()) {
        (true, true) => r#""$HOME""#.to_string(),
        (true, false) => format!(r#""$HOME"/{}"#, sh_quote(rest)),
        (false, true) => "/".to_string(),
        (false, false) => sh_quote(rest),
    })
}

/// Policy checks before anything touches the Mac (clap checks the same, but
/// [`VerifyPlan`] is also built from code).
pub fn validate(host: &str, args: &Air15VerifyArgs) -> Result<VerifyPlan, String> {
    let mut requested = Vec::new();
    for s in &args.scene {
        requested.push(canonical_scene(s).ok_or_else(|| parse_scene(s).unwrap_err())?);
    }
    let scenes: Vec<&'static str> = SCENES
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
    if !(0.0..=1.0).contains(&args.min_ssim) {
        return Err(format!("--min-ssim {} must be within 0..=1", args.min_ssim));
    }
    if args.max_flip.is_some() && args.compare_dir.is_none() {
        return Err("--max-flip requires --compare-dir".to_string());
    }
    let max_flip = args.max_flip.unwrap_or(DEFAULT_MAX_FLIP);
    if !max_flip.is_finite() || !(0.0..=1.0).contains(&max_flip) {
        return Err(format!("--max-flip {max_flip} must be within 0..=1"));
    }
    Ok(VerifyPlan {
        host: host.to_string(),
        generate: args.generate,
        scenes,
        golden_dir: args.golden_dir.clone(),
        golden_word: remote_dir_word(&args.golden_dir)?,
        game_word: remote_dir_word(&args.game_dir)?,
        timeout: args.timeout,
        thresholds: Thresholds {
            min_fps: args.min_fps,
            min_ssim: args.min_ssim,
            max_quit_ms: MAX_QUIT_MS,
            max_new_gl_errors: MAX_NEW_GL_ERRORS,
        },
        max_flip,
    })
}

/// Resolve `--compare-dir` relative to `cwd` and verify it exists as a directory.
pub fn resolve_compare_dir(cwd: &Path, dir: &Path) -> Result<PathBuf, String> {
    let resolved = if dir.is_absolute() {
        dir.to_path_buf()
    } else {
        cwd.join(dir)
    };
    if !resolved.is_dir() {
        return Err(format!(
            "--compare-dir '{}' does not exist or is not a directory",
            resolved.display()
        ));
    }
    Ok(resolved)
}

/// Relative path under `$HOME` for the optional `xr-dev` Python QA virtualenv
/// (with `flip-evaluator`, `Pillow`, and `numpy`).
pub const QA_VENV_PYTHON_REL: &str = ".local/share/xr-dev/qa-venv/bin/python3";

/// Choose the Python interpreter for `scripts/qa/visual_diff_flip.py`:
/// 1. `$XR_DEV_PYTHON` if set and non-empty.
/// 2. `$HOME/.local/share/xr-dev/qa-venv/bin/python3` if it exists as a file.
/// 3. Fallback `"python3"`.
pub fn flip_python_executable(env: &dyn Fn(&str) -> Option<String>) -> String {
    if let Some(p) = env("XR_DEV_PYTHON").filter(|s| !s.is_empty()) {
        return p;
    }
    if let Some(home) = env("HOME").filter(|s| !s.is_empty()) {
        let venv_py = Path::new(&home).join(QA_VENV_PYTHON_REL);
        if venv_py.is_file() {
            return venv_py.display().to_string();
        }
    }
    "python3".to_string()
}

/// Build argv for `scripts/qa/visual_diff_flip.py`.
pub fn flip_diff_argv(
    python: &str,
    script: &Path,
    ref_dir: &Path,
    cand_dir: &Path,
    out_dir: &Path,
    max_flip: f64,
    scene_filters: &[&str],
) -> Vec<String> {
    let mut argv = vec![
        python.to_string(),
        script.display().to_string(),
        "--ref-dir".to_string(),
        ref_dir.display().to_string(),
        "--cand-dir".to_string(),
        cand_dir.display().to_string(),
        "--out-dir".to_string(),
        out_dir.display().to_string(),
        "--max-flip".to_string(),
        format!("{max_flip}"),
        "--json".to_string(),
    ];
    for s in scene_filters {
        argv.push("--scene".to_string());
        argv.push((*s).to_string());
    }
    argv
}

/// Local verdict over `visual_diff.json` produced by `visual_diff_flip.py`.
#[derive(Debug, Clone, PartialEq)]
pub struct FlipEvaluation {
    pub overall_pass: bool,
    pub method: String,
    pub heatmaps: Vec<String>,
    pub scenes: Vec<Value>,
    pub failed: Vec<String>,
}

/// Validate `visual_diff.json` against `max_flip`.
pub fn evaluate_flip_diff(doc: &Value, max_flip: f64) -> Result<FlipEvaluation, String> {
    let version = doc.get("version").and_then(Value::as_u64);
    if version != Some(AUTOTEST_VERSION) {
        return Err(format!("visual_diff.json version {version:?}, expected 1"));
    }
    let method = doc
        .get("method")
        .and_then(Value::as_str)
        .unwrap_or("unknown")
        .to_string();
    let reported = doc
        .get("scenes")
        .and_then(Value::as_array)
        .ok_or_else(|| "visual_diff.json missing scenes array".to_string())?;
    if reported.is_empty() {
        return Err("visual_diff.json contains 0 scenes".to_string());
    }
    let mut heatmaps = Vec::new();
    let mut failed = Vec::new();
    for s in reported {
        let id = s
            .get("id")
            .and_then(Value::as_str)
            .unwrap_or("<unknown>")
            .to_string();
        if let Some(hm) = s.get("heatmap_path").and_then(Value::as_str) {
            heatmaps.push(hm.to_string());
        }
        let scene_pass = s.get("pass").and_then(Value::as_bool) == Some(true);
        let mean_ok = s
            .get("mean_flip")
            .and_then(Value::as_f64)
            .is_some_and(|m| m.is_finite() && m <= max_flip);
        if !(scene_pass && mean_ok) {
            failed.push(id);
        }
    }
    let remote_overall = doc.get("overall_pass").and_then(Value::as_bool) == Some(true);
    Ok(FlipEvaluation {
        overall_pass: remote_overall && failed.is_empty(),
        method,
        heatmaps,
        scenes: reported.clone(),
        failed,
    })
}

/// `-start` argument (must be the last engine argument: the engine passes the
/// rest of the command line to the console verbatim). `None` = new game.
pub fn start_server(load: Option<&str>) -> String {
    match load {
        None => "server(all/single/alife/new)".to_string(),
        Some(save) => format!("server({save}/single/alife/load)"),
    }
}

/// Save loaded by `scene`: `gen` of golden_01 starts a new game, the other
/// `gen` scenes continue from golden_01, `verify` loads the scene's own save.
pub fn load_save(generate: bool, scene: &str) -> Option<&str> {
    match (generate, scene == BASE_SCENE) {
        (true, true) => None,
        (true, false) => Some(BASE_SCENE),
        (false, _) => Some(scene),
    }
}

/// Mode-specific prerequisite lines (`EXIT_PREREQ` when a file is missing).
fn prereq_checks(plan: &VerifyPlan) -> String {
    let mut out = String::new();
    let mut need = |path: String, what: &str| {
        out += &format!(
            "[ -f \"$GOLDEN_DIR/{path}\" ] || prereq \"{what} $GOLDEN_DIR/{path} missing{}\"\n",
            if plan.generate {
                " (generate golden_01_zaton_day first)"
            } else {
                " (run verify --generate first)"
            }
        );
    };
    if plan.generate {
        if !plan.scenes.contains(&BASE_SCENE) && !plan.scenes.is_empty() {
            need(
                format!("_appdata_/savedgames/{BASE_SCENE}.scop"),
                "base save",
            );
        }
    } else {
        for s in &plan.scenes {
            need(format!("reference/{s}.jpg"), "reference");
            need(format!("_appdata_/savedgames/{s}.scop"), "save");
        }
    }
    out
}

/// Configuration handed to the embedded Python as one JSON argv word.
pub fn python_config(plan: &VerifyPlan, tools: &RemoteTools) -> Value {
    let load: serde_json::Map<String, Value> = plan
        .scenes
        .iter()
        .map(|s| (s.to_string(), load_save(plan.generate, s).into()))
        .collect();
    let start: serde_json::Map<String, Value> = plan
        .scenes
        .iter()
        .map(|s| {
            (
                s.to_string(),
                start_server(load_save(plan.generate, s)).into(),
            )
        })
        .collect();
    json!({
        "base": BASE_SCENE,
        "load": load,
        "start": start,
        "mode": plan.mode(),
        "host": plan.host,
        "preset": VERIFY_PRESET,
        "scenes": plan.scenes,
        "timeout": plan.timeout,
        "thresholds": plan.thresholds.to_json(),
        "sips": tools.sips,
        "caffeinate": tools.caffeinate,
    })
}

/// The remote program (POSIX sh + stdlib Python). `path_export` is the
/// Homebrew PATH line shared by all Mac scripts.
pub fn verify_script(plan: &VerifyPlan, tools: &RemoteTools, path_export: &str) -> String {
    let links = GAME_LINKS.join(" ");
    let mode = plan.mode();
    let regen = u8::from(plan.generate);
    let checks = prereq_checks(plan);
    let cfg = sh_quote(&python_config(plan, tools).to_string());
    let xr = remote_tool_word(&tools.xr_3da);
    let (sips, py, caf) = (
        sh_quote(&tools.sips),
        sh_quote(&tools.python3),
        sh_quote(&tools.caffeinate),
    );
    format!(
        r#"{path_export}
prereq() {{ echo "xr-dev: $*" >&2; exit {EXIT_PREREQ}; }}
GOLDEN_DIR={golden}
GAME_DIR={game}
XR_BIN={xr}
GAMEDATA="{REPO_GAMEDATA}"
[ -f "$XR_BIN" ] && [ -x "$XR_BIN" ] || prereq "$XR_BIN missing or not executable (run the xr-dev build subcommand with preset {VERIFY_PRESET})"
[ -d "$GAME_DIR" ] || prereq "game dir $GAME_DIR missing"
[ -d "$GAMEDATA" ] || prereq "$GAMEDATA missing (run the xr-dev sync subcommand)"
for t in {sips} {py} {caf}; do [ -x "$t" ] || prereq "$t not found"; done
{checks}mkdir -p "$GOLDEN_DIR/reference" "$GOLDEN_DIR/_appdata_/savedgames" "$GOLDEN_DIR/_appdata_/screenshots" "$GOLDEN_DIR/_appdata_/logs" || prereq "cannot create $GOLDEN_DIR"
: > "$GOLDEN_DIR/{never_index}"
link() {{
  if [ -e "$2" ] && [ ! -L "$2" ]; then prereq "$2 exists and is not a symlink"; fi
  if [ -e "$1" ]; then ln -sfn "$1" "$2" || prereq "cannot link $2"; else echo "xr-dev: warning: $1 missing, $2 not linked" >&2; fi
}}
for d in {links}; do link "$GAME_DIR/$d" "$GOLDEN_DIR/$d"; done
link "$GAMEDATA" "$GOLDEN_DIR/gamedata"
if [ {regen} = 1 ] || [ ! -f "$GOLDEN_DIR/fsgame.ltx" ]; then
cat > "$GOLDEN_DIR/fsgame.ltx" <<'XR_FSGAME_EOF'
{FSGAME_LTX}XR_FSGAME_EOF
fi
if [ {regen} = 1 ] || [ ! -f "$GOLDEN_DIR/user_golden.ltx" ]; then
cat > "$GOLDEN_DIR/user_golden.ltx" <<'XR_LTX_EOF'
{USER_GOLDEN_LTX}XR_LTX_EOF
fi
GIT_SHA=$(git -C "$HOME/openxray" rev-parse --short=9 HEAD 2>/dev/null || echo unknown)
echo "xr-dev: {mode} {scenes} in $GOLDEN_DIR (git $GIT_SHA)" >&2
{py} - "$GOLDEN_DIR" "$XR_BIN" "$GIT_SHA" {cfg} <<'XR_PY_EOF'
{VERIFY_PY}XR_PY_EOF
"#,
        golden = plan.golden_word,
        game = plan.game_word,
        never_index = crate::air15::NEVER_INDEX,
        scenes = plan.scenes.join(","),
    )
}

/// `$HOME/…` tool paths keep the remote expansion; anything else is quoted.
fn remote_tool_word(p: &str) -> String {
    match p.strip_prefix("$HOME/") {
        Some(rest) => format!(r#""$HOME"/{}"#, sh_quote(rest)),
        None => sh_quote(p),
    }
}

/// Runs on the Mac under `/usr/bin/python3` (3.9, stdlib only). Exit 0 when
/// every scene passes, 1 otherwise; never 3 (that means a missing prerequisite).
pub const VERIFY_PY: &str = r#"import glob, json, os, re, shutil, signal, struct, subprocess, sys, tempfile, time

GOLDEN, XR_BIN, GIT_SHA, CFG = sys.argv[1], sys.argv[2], sys.argv[3], json.loads(sys.argv[4])
MODE, TH = CFG["mode"], CFG["thresholds"]
APP = os.path.join(GOLDEN, "_appdata_")
LOGS, SHOTS = os.path.join(APP, "logs"), os.path.join(APP, "screenshots")
SAVES, REF = os.path.join(APP, "savedgames"), os.path.join(GOLDEN, "reference")
DEVNULL = subprocess.DEVNULL
QUIT_GRACE_S = 5.0
POLL_S = 0.1  # proc.poll() interval
LOG_POLL_TICKS = 5  # scan the log every 5 polls (0.5 s), not every 0.1 s
RE_FATAL = re.compile(r"FATAL ERROR|Assertion failed")
RE_LUA = re.compile(r"LUA error|SCRIPT RUNTIME ERROR|SCRIPT ERROR")
RE_PANIC = re.compile(r"PANIC!")
RE_GL = re.compile(r"GL_INVALID_|glGetError|OpenGL.*error|OnDebugCallback", re.I)
RE_GOLDEN = re.compile(r"\[GOLDEN\] (FRAME_STATS|SCREENSHOT|SCENE_DONE|ERROR) (\S+)\s*(.*)")


def log(msg):
    sys.stderr.write("xr-dev: %s\n" % msg)
    sys.stderr.flush()


def log_files():
    files = sorted(glob.glob(os.path.join(LOGS, "*.log")))
    pref = [f for f in files if os.path.basename(f).startswith("openxray_")]
    return pref or files


def read_logs():
    lines = []
    for f in log_files():
        with open(f, "rb") as fh:
            lines.extend(fh.read().decode("utf-8", "replace").splitlines())
    return lines


class LogTail(object):
    """Has `needle` appeared in the logs? Reads only bytes appended since the
    last call (per-file offsets), no decoding; a needle split across two reads
    is caught through the carried tail of the previous chunk."""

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
            if size < pos:  # truncated or replaced: rescan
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


def parse_log(scene, lines):
    r = {"fatal_errors": 0, "lua_errors": 0, "lua_panics": 0, "gl_errors_count": 0,
         "gl_error_lines": [], "scene_done": False, "golden_errors": [], "stats": None,
         "screenshot_marker": None}
    for l in lines:
        if RE_FATAL.search(l):
            r["fatal_errors"] += 1
        if RE_LUA.search(l):
            r["lua_errors"] += 1
        if RE_PANIC.search(l):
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
        elif kind == "FRAME_STATS":
            kv = dict(p.split("=", 1) for p in rest.split() if "=" in p)
            try:
                r["stats"] = {k: float(kv[k]) for k in
                              ("frames", "avg_fps", "min_fps", "max_fps", "avg_ms", "p95_ms")}
            except (KeyError, ValueError):
                r["stats"] = None
    return r


def default_block(w, h):
    """Cell edge that yields a grid of about 90 cells on the short side."""
    return max(1, min(w, h) // 90)


def luma_grid(path, tmp, block=None):
    """Decode via sips -> BMP; luma averaged over block x block cells
    (default_block() unless the caller fixes the cell edge)."""
    bmp = os.path.join(tmp, os.path.basename(path) + ".bmp")
    subprocess.run([CFG["sips"], "-s", "format", "bmp", path, "--out", bmp],
                   stdin=DEVNULL, stdout=DEVNULL, stderr=DEVNULL, check=True, timeout=60)
    with open(bmp, "rb") as fh:
        data = fh.read()
    if data[:2] != b"BM":
        raise ValueError("not a BMP")
    off = struct.unpack_from("<I", data, 10)[0]
    w, h = struct.unpack_from("<ii", data, 18)
    bpp = struct.unpack_from("<H", data, 28)[0]
    if bpp not in (24, 32) or w <= 0 or h == 0:
        raise ValueError("unsupported BMP %dx%d %dbpp" % (w, h, bpp))
    top_down, h = h < 0, abs(h)
    px = bpp // 8
    stride = (bpp * w + 31) // 32 * 4
    block = default_block(w, h) if block is None else max(1, int(block))
    gw, gh = w // block, h // block
    if gw == 0 or gh == 0:
        raise ValueError("block %d too large for %dx%d" % (block, w, h))
    grid = [0.0] * (gw * gh)
    for y in range(gh * block):
        sy = y if top_down else h - 1 - y
        start = off + sy * stride
        row = data[start:start + w * px]
        b, g, r = row[0::px], row[1::px], row[2::px]
        base = (y // block) * gw
        for gx in range(gw):
            s, e = gx * block, gx * block + block
            grid[base + gx] += 0.299 * sum(r[s:e]) + 0.587 * sum(g[s:e]) + 0.114 * sum(b[s:e])
    n = float(block * block)
    return (w, h, gw, gh, [v / n for v in grid])


def mean_std(v):
    m = sum(v) / len(v)
    return m, (sum((x - m) ** 2 for x in v) / len(v)) ** 0.5


def ssim(a, b, gw, gh):
    c1, c2 = (0.01 * 255) ** 2, (0.03 * 255) ** 2
    win = max(1, min(8, gw, gh))
    vals = []
    for wy in range(0, gh - win + 1, win):
        for wx in range(0, gw - win + 1, win):
            xs = [a[(wy + j) * gw + wx + i] for j in range(win) for i in range(win)]
            ys = [b[(wy + j) * gw + wx + i] for j in range(win) for i in range(win)]
            mx, my = sum(xs) / len(xs), sum(ys) / len(ys)
            vx = sum((x - mx) ** 2 for x in xs) / len(xs)
            vy = sum((y - my) ** 2 for y in ys) / len(ys)
            cv = sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / len(xs)
            vals.append(((2 * mx * my + c1) * (2 * cv + c2)) / ((mx * mx + my * my + c1) * (vx + vy + c2)))
    return sum(vals) / len(vals)


def retina_scale(w, h, rw, rh):
    """Exact integer factor between the shot (w, h) and the reference (rw, rh),
    either way round (2x Retina shot vs 1x reference or back); None for a
    different aspect ratio or a fractional factor."""
    if w >= rw and w % rw == 0 and h == rh * (w // rw):
        return w // rw
    if rw >= w and rw % w == 0 and rh == h * (rw // w):
        return rw // w
    return None


def image_metrics(r, shot, ref, tmp):
    try:
        w, h, gw, gh, cur = luma_grid(shot, tmp)
    except Exception as e:
        r["image_error"] = str(e)[:200]
        return
    m, sd = mean_std(cur)
    r["mean_luma"], r["luma_stddev"] = round(m, 2), round(sd, 2)
    r["black_frame"] = m < 2.0 or sd < 1.0
    if not os.path.isfile(ref):
        return
    try:
        rw, rh, rgw, rgh, refg = luma_grid(ref, tmp)
    except Exception as e:
        r["image_error"] = "reference: " + str(e)[:200]
        return
    if (rw, rh) != (w, h):
        scale = retina_scale(w, h, rw, rh)
        if scale is None:
            r["image_error"] = "size %dx%d != reference %dx%d" % (w, h, rw, rh)
            return
        # Re-grid the larger image with the smaller one's cell edge times the
        # scale: (s*w)//(s*b) == w//b, so both grids match cell for cell even
        # when the sizes are not multiples of 90.
        try:
            if w > rw:
                _, _, gw, gh, cur = luma_grid(shot, tmp, default_block(rw, rh) * scale)
            else:
                _, _, rgw, rgh, refg = luma_grid(ref, tmp, default_block(w, h) * scale)
        except Exception as e:
            r["image_error"] = "rescale: " + str(e)[:200]
            return
        if (gw, gh) != (rgw, rgh):
            r["image_error"] = "grid %dx%d != reference grid %dx%d" % (gw, gh, rgw, rgh)
            return
        r["image_scale"] = scale
        log("%s: %dx%d vs reference %dx%d compared at %dx scale on a %dx%d grid"
            % (r["id"], w, h, rw, rh, scale, gw, gh))
    r["ssim"] = round(ssim(cur, refg, gw, gh), 4)
    r["mean_abs_diff"] = round(sum(abs(x - y) for x, y in zip(cur, refg)) / len(cur), 3)


def failed_checks(r):
    f = []
    if r["timed_out"]:
        f.append("timed_out")
    elif r["exit_code"] != 0:
        f.append("crash")
    if r.get("quit_hung"):
        f.append("quit_hang")
    if not r["scene_done"]:
        f.append("scene_done")
    if r["golden_errors"]:
        f.append("golden_error")
    for k in ("fatal_errors", "lua_errors", "lua_panics"):
        if r[k] > 0:
            f.append(k)
    if r["gl_errors_count"] > TH["max_new_gl_errors"]:
        f.append("gl_errors")
    q = r["quit_duration_ms"]
    if (q is None and r["scene_done"]) or (q is not None and q > TH["max_quit_ms"]):
        f.append("quit_duration")
    if r["avg_fps"] is None or r["avg_fps"] < TH["min_fps"]:
        f.append("min_fps")
    if r["screenshot"] is None:
        f.append("screenshot_missing")
    elif r["black_frame"] is not False:
        f.append("black_frame")
    if MODE == "verify" and (r["ssim"] is None or r["ssim"] < TH["min_ssim"]):
        f.append("ssim")
    if MODE == "gen" and r.get("save_missing"):
        f.append("save_missing")
    if MODE == "gen" and r.get("reference_mismatch"):
        f.append("reference")
    return f


def new_result(scene):
    return {"id": scene, "pass": False, "exit_code": None, "timed_out": False, "scene_done": False,
         "quit_duration_ms": None, "frames_measured": 0, "avg_fps": None, "min_fps": None,
         "max_fps": None, "avg_frametime_ms": None, "p95_frametime_ms": None, "fatal_errors": 0,
         "lua_errors": 0, "lua_panics": 0, "gl_errors_count": 0, "gl_error_lines": [],
         "black_frame": None, "mean_luma": None, "ssim": None, "mean_abs_diff": None,
         "screenshot": None, "golden_errors": [], "failed_checks": []}


def skipped(scene, why):
    """Scene not launched: a `prereq_*` check explains why."""
    r = new_result(scene)
    r["failed_checks"] = [why]
    return r


def run_scene(scene, tmp):
    r = new_result(scene)
    save = lambda s: os.path.join(SAVES, s + ".scop")
    load, start = CFG["load"][scene], CFG["start"][scene]
    if load is not None and not os.path.isfile(save(load)):
        return skipped(scene, "prereq_save_missing")
    shutil.copyfile(os.path.join(GOLDEN, "user_golden.ltx"), os.path.join(APP, "user_golden.ltx"))
    for f in glob.glob(os.path.join(LOGS, "*")):
        if os.path.isfile(f) or os.path.islink(f):
            os.remove(f)
    shot = os.path.join(SHOTS, scene + ".jpg")
    if os.path.exists(shot):
        os.remove(shot)
    argv = [XR_BIN, "-r3", "-nosplash", "-nointro", "-silent_error_mode", "-force_flushlog", "-i",
            "-fsltx", os.path.join(GOLDEN, "fsgame.ltx"), "-ltx", "user_golden.ltx",
            "-golden", "%s:%s" % (MODE, scene), "-start", start, "client(localhost)"]
    log("%s: %s" % (scene, " ".join(argv)))
    wake = subprocess.Popen([CFG["caffeinate"], "-u", "-t", "5"], stdin=DEVNULL, stdout=DEVNULL, stderr=DEVNULL)
    time.sleep(1)
    t_launch = time.time()
    out = open(os.path.join(LOGS, "xr_3da.stdout"), "wb")
    try:
        proc = subprocess.Popen(argv, cwd=GOLDEN, stdin=DEVNULL, stdout=out, stderr=subprocess.STDOUT,
                                start_new_session=True)
    except OSError as e:
        out.close()
        r["golden_errors"].append("launch failed: %s" % e)
        r["exit_code"] = -1
        r["failed_checks"] = failed_checks(r)
        return r
    # Keep the display and system awake exactly as long as xr_3da lives; the
    # exit status/signal comes from xr_3da itself, not from a wrapper.
    hold = subprocess.Popen([CFG["caffeinate"], "-di", "-w", str(proc.pid)], stdin=DEVNULL, stdout=DEVNULL, stderr=DEVNULL)
    t0 = time.monotonic()
    done_at = None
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
            r["timed_out"] = True
            kill_group(proc)
            break
        if done_at is not None and now - done_at > TH["max_quit_ms"] / 1000.0 + QUIT_GRACE_S:
            r["quit_hung"] = True
            kill_group(proc)
            break
        time.sleep(POLL_S)
    end = time.monotonic()
    out.close()
    for p in (hold, wake):
        try:
            p.wait(timeout=6)
        except subprocess.TimeoutExpired:
            p.kill()
    r["exit_code"] = proc.returncode
    if done_at is None and tail.seen():
        done_at = end
    if done_at is not None and not r["timed_out"] and not r.get("quit_hung"):
        r["quit_duration_ms"] = int(round((end - done_at) * 1000))
    p = parse_log(scene, read_logs())
    for k in ("fatal_errors", "lua_errors", "lua_panics", "gl_errors_count", "gl_error_lines", "scene_done", "golden_errors"):
        r[k] = p[k]
    st = p["stats"]
    if st:
        r["frames_measured"] = int(st["frames"])
        r["avg_fps"], r["min_fps"], r["max_fps"] = st["avg_fps"], st["min_fps"], st["max_fps"]
        r["avg_frametime_ms"], r["p95_frametime_ms"] = st["avg_ms"], st["p95_ms"]
    ref = os.path.join(REF, scene + ".jpg")
    if os.path.isfile(shot):
        r["screenshot"] = scene + ".jpg"
        if MODE == "gen":
            image_metrics(r, shot, "", tmp)
            sv = save(scene)
            r["save_missing"] = not (os.path.isfile(sv) and os.path.getmtime(sv) >= t_launch - 1)
            pre = failed_checks(r)
            if not pre:
                # Freeze the reference only from a clean run, then prove the copy.
                shutil.copyfile(shot, ref + ".tmp")
                os.replace(ref + ".tmp", ref)
                image_metrics(r, shot, ref, tmp)
                r["reference_mismatch"] = r["ssim"] is None or r["ssim"] < 0.999
        else:
            image_metrics(r, shot, ref, tmp)
    r["failed_checks"] = failed_checks(r)
    r["pass"] = not r["failed_checks"]
    for k in ("save_missing", "reference_mismatch", "quit_hung"):
        r.pop(k, None)
    return r


def main():
    scenes = []
    tmp = tempfile.mkdtemp(prefix="xr-dev-verify-")
    base_failed = False
    try:
        for s in CFG["scenes"]:
            if base_failed:
                # Never generate on top of a failed (or stale, older) base save.
                r = skipped(s, "prereq_base_failed")
            else:
                r = run_scene(s, tmp)
                base_failed = MODE == "gen" and s == CFG["base"] and not r["pass"]
            log("%s: %s %s" % (s, "PASS" if r["pass"] else "FAIL", ",".join(r["failed_checks"])))
            scenes.append(r)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    overall = bool(scenes) and all(r["pass"] for r in scenes)
    report = {"version": 1, "mode": MODE, "host": CFG["host"], "git_sha": GIT_SHA,
              "preset": CFG["preset"], "timestamp_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
              "overall_pass": overall, "thresholds": TH, "scenes": scenes}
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
    print("@@overall_pass")
    print("true" if overall else "false")
    print("@@end")
    sys.stdout.flush()
    return 0 if overall else 1


sys.exit(main())
"#;

/// Absolute remote file path safe to hand to `scp host:<path>`: no shell
/// metacharacters even for legacy (shell-expanding) scp.
pub fn is_safe_remote_file(p: &str) -> bool {
    p.starts_with('/')
        && !p.contains("..")
        && !p.contains("//")
        && p.len() > 1
        && p.chars()
            .all(|c| c.is_ascii_alphanumeric() || "/_-.+".contains(c))
}

fn num(v: &Value, k: &str) -> Option<f64> {
    v.get(k).and_then(Value::as_f64)
}

/// Gate failures of one `autotest.json` scene, recomputed from its metrics.
/// Names match the remote `failed_checks`.
pub fn scene_failures(scene: &Value, mode: &str, t: &Thresholds) -> Vec<String> {
    let mut f: Vec<&str> = Vec::new();
    let timed_out = scene.get("timed_out").and_then(Value::as_bool) != Some(false);
    let done = scene.get("scene_done").and_then(Value::as_bool) == Some(true);
    if timed_out {
        f.push("timed_out");
    } else if scene.get("exit_code").and_then(Value::as_i64) != Some(0) {
        f.push("crash");
    }
    if !done {
        f.push("scene_done");
    }
    for k in ["fatal_errors", "lua_errors", "lua_panics"] {
        if num(scene, k) != Some(0.0) {
            f.push(k);
        }
    }
    if num(scene, "gl_errors_count").is_none_or(|n| n > t.max_new_gl_errors as f64) {
        f.push("gl_errors");
    }
    match num(scene, "quit_duration_ms") {
        None if done => f.push("quit_duration"),
        Some(q) if q > t.max_quit_ms as f64 => f.push("quit_duration"),
        _ => {}
    }
    if num(scene, "avg_fps").is_none_or(|fps| fps < t.min_fps) {
        f.push("min_fps");
    }
    if scene.get("screenshot").and_then(Value::as_str).is_none() {
        f.push("screenshot_missing");
    } else if scene.get("black_frame").and_then(Value::as_bool) != Some(false) {
        f.push("black_frame");
    }
    if mode == "verify" && num(scene, "ssim").is_none_or(|s| s < t.min_ssim) {
        f.push("ssim");
    }
    f.into_iter().map(String::from).collect()
}

/// Local verdict over a copied `autotest.json`.
#[derive(Debug, Clone, PartialEq)]
pub struct Evaluation {
    pub overall_pass: bool,
    /// Per-scene summary for the report.
    pub scenes: Vec<Value>,
    /// Scene ids that failed (in run order).
    pub failed: Vec<String>,
}

/// Re-check `autotest.json` against the CLI thresholds: version and mode must
/// match, every requested scene must be present, and a scene passes only when
/// the Mac said so *and* every gate holds locally.
pub fn evaluate(
    autotest: &Value,
    plan_mode: &str,
    requested: &[&str],
    t: &Thresholds,
) -> Result<Evaluation, String> {
    let version = autotest.get("version").and_then(Value::as_u64);
    if version != Some(AUTOTEST_VERSION) {
        return Err(format!("autotest.json version {version:?}, expected 1"));
    }
    let mode = autotest.get("mode").and_then(Value::as_str);
    if mode != Some(plan_mode) {
        return Err(format!("autotest.json mode {mode:?}, expected {plan_mode}"));
    }
    let empty = Vec::new();
    let reported = autotest
        .get("scenes")
        .and_then(Value::as_array)
        .unwrap_or(&empty);
    let mut scenes = Vec::new();
    let mut failed = Vec::new();
    for id in requested {
        let Some(s) = reported
            .iter()
            .find(|s| s.get("id").and_then(Value::as_str) == Some(id))
        else {
            failed.push(id.to_string());
            scenes.push(json!({"id": id, "pass": false, "failed_checks": ["missing_from_report"]}));
            continue;
        };
        let mut checks: Vec<String> = s
            .get("failed_checks")
            .and_then(Value::as_array)
            .map(|a| {
                a.iter()
                    .filter_map(Value::as_str)
                    .map(String::from)
                    .collect()
            })
            .unwrap_or_default();
        // A `prereq_*` scene never launched: its empty metrics explain nothing.
        if !checks.iter().any(|c| c.starts_with("prereq_")) {
            for c in scene_failures(s, plan_mode, t) {
                if !checks.contains(&c) {
                    checks.push(c);
                }
            }
        }
        let remote_pass = s.get("pass").and_then(Value::as_bool) == Some(true);
        if !(remote_pass && checks.is_empty()) {
            if checks.is_empty() {
                checks.push("remote_fail".into());
            }
            failed.push(id.to_string());
        }
        let pick = |k: &str| s.get(k).cloned().unwrap_or(Value::Null);
        scenes.push(json!({
            "id": id,
            "pass": checks.is_empty(),
            "failed_checks": checks,
            "exit_code": pick("exit_code"),
            "timed_out": pick("timed_out"),
            "avg_fps": pick("avg_fps"),
            "quit_duration_ms": pick("quit_duration_ms"),
            "mean_luma": pick("mean_luma"),
            "ssim": pick("ssim"),
            "gl_errors_count": pick("gl_errors_count"),
            "screenshot": pick("screenshot"),
        }));
    }
    Ok(Evaluation {
        overall_pass: failed.is_empty() && !requested.is_empty(),
        scenes,
        failed,
    })
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use std::process::Command;

    pub(crate) fn args() -> Air15VerifyArgs {
        Air15VerifyArgs {
            generate: false,
            scene: vec![],
            golden_dir: DEFAULT_GOLDEN_DIR.into(),
            game_dir: DEFAULT_GAME_DIR.into(),
            out_dir: None,
            timeout: 300,
            min_fps: 15.0,
            min_ssim: 0.85,
            compare_dir: None,
            max_flip: None,
        }
    }

    fn sh_n(script: &str) {
        let ok = Command::new("sh")
            .args(["-n", "-c", script])
            .status()
            .unwrap();
        assert!(ok.success(), "sh -n rejected:\n{script}");
    }

    #[test]
    fn scene_ids_are_canonical_only() {
        for s in SCENES {
            assert_eq!(parse_scene(s).unwrap(), s);
        }
        for bad in [
            "",
            "golden_06",
            "golden_01_zaton_day;id",
            "-x",
            "../golden_01_zaton_day",
            "GOLDEN_01_ZATON_DAY",
        ] {
            let e = parse_scene(bad).unwrap_err();
            assert!(e.contains("unknown golden scene"), "{bad}: {e}");
        }
    }

    #[test]
    fn remote_dirs_keep_home_remote_and_reject_traversal() {
        assert_eq!(
            remote_dir_word(DEFAULT_GOLDEN_DIR).unwrap(),
            r#""$HOME"/Games/STALKER-CoP-golden"#
        );
        assert_eq!(remote_dir_word("~/g/").unwrap(), r#""$HOME"/g"#);
        assert_eq!(remote_dir_word("$HOME").unwrap(), r#""$HOME""#);
        assert_eq!(remote_dir_word("/Volumes/X/g").unwrap(), "/Volumes/X/g");
        assert_eq!(remote_dir_word("/a/b+c,d").unwrap(), "/a/b+c,d");
        for bad in [
            "",
            "rel/dir",
            "$HOME/../etc",
            "/a/..",
            "/a b",
            "/a\nb",
            "/a\tb",
            "/a\u{7}b",
            "$HOME/$(id)",
            "/a/`id`",
            "/a/'x",
            "/a\\b",
            "$HOMEX/a",
            "~root/a",
            "-x",
        ] {
            assert!(remote_dir_word(bad).is_err(), "{bad:?}");
            assert!(parse_remote_dir(bad).is_err(), "{bad:?}");
        }
        // strstr(Core.Params, "-cs") etc. would match inside the -fsltx path.
        for (bad, flag) in [
            ("$HOME/Games/STALKER-cs", "-cs"),
            ("/Volumes/my-csgo/g", "-cs"),
            ("~/x-soc/g", "-soc"),
            ("/g/x-shoc", "-shoc"),
            ("/g/x-nogame", "-nogame"),
            ("/g-cache/x", "-cache"),
            ("/g/old-r2a", "-r2"),
            ("/g/x-nolog", "-nolog"),
        ] {
            let e = remote_dir_word(bad).unwrap_err();
            assert!(
                e.contains(&format!("contains '{flag}'")) && e.contains("command-line flag"),
                "{bad}: {e}"
            );
        }
        // -golden is parsed with a trailing space ("-golden "): the default is fine.
        assert!(remote_dir_word("$HOME/Games/STALKER-CoP-golden-2").is_ok());
        assert!(
            remote_dir_word("/Volumes/CoP-SHOC-backup").is_ok(),
            "strstr is case-sensitive"
        );
        // Quoted words survive the shell: `printf %s <word>` with HOME=/h.
        for (input, want) in [("$HOME/Games/x", "/h/Games/x"), ("/abs/y-1", "/abs/y-1")] {
            let w = remote_dir_word(input).unwrap();
            let out = Command::new("sh")
                .args(["-c", &format!("printf %s {w}")])
                .env("HOME", "/h")
                .output()
                .unwrap();
            assert_eq!(String::from_utf8(out.stdout).unwrap(), want);
        }
    }

    #[test]
    fn validate_orders_scenes_and_checks_thresholds() {
        let p = validate("air13", &args()).unwrap();
        assert_eq!(p.scenes, SCENES);
        assert_eq!(p.mode(), "verify");
        assert_eq!(p.thresholds.max_quit_ms, 15_000);

        let mut a = args();
        a.generate = true;
        a.scene = vec![
            "golden_03_night_light".into(),
            "golden_01_zaton_day".into(),
            "golden_03_night_light".into(),
        ];
        let p = validate("air13", &a).unwrap();
        assert_eq!(
            p.scenes,
            ["golden_01_zaton_day", "golden_03_night_light"],
            "canonical order, dedup"
        );
        assert_eq!(p.mode(), "gen");

        let bad = |f: &dyn Fn(&mut Air15VerifyArgs)| {
            let mut a = args();
            f(&mut a);
            validate("air13", &a).unwrap_err()
        };
        assert!(bad(&|a| a.scene = vec!["evil;id".into()]).contains("unknown golden scene"));
        assert!(bad(&|a| a.timeout = 5).contains("--timeout"));
        assert!(bad(&|a| a.timeout = 601).contains("--timeout"));
        assert!(bad(&|a| a.min_fps = f64::NAN).contains("--min-fps"));
        assert!(bad(&|a| a.min_fps = -1.0).contains("--min-fps"));
        assert!(bad(&|a| a.min_ssim = 1.5).contains("--min-ssim"));
        assert!(bad(&|a| a.max_flip = Some(0.1)).contains("--max-flip requires --compare-dir"));
        assert!(
            bad(&|a| {
                a.compare_dir = Some(PathBuf::from("/tmp"));
                a.max_flip = Some(1.2);
            })
            .contains("--max-flip")
        );
        assert!(bad(&|a| a.golden_dir = "$HOME/../x".into()).contains("'..'"));
        assert!(bad(&|a| a.game_dir = "/a\nb".into()).contains("control"));
    }

    #[test]
    fn compare_dir_and_flip_evaluation() {
        let base = std::env::temp_dir().join(format!("xr-dev-flip-test-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let rel = PathBuf::from("refs");
        std::fs::create_dir_all(base.join(&rel)).unwrap();
        let resolved = resolve_compare_dir(&base, &rel).unwrap();
        assert_eq!(resolved, base.join("refs"));
        assert!(resolve_compare_dir(&base, Path::new("missing")).is_err());

        let argv = flip_diff_argv(
            "python3",
            Path::new("/repo/scripts/qa/visual_diff_flip.py"),
            &resolved,
            Path::new("/tmp/cand"),
            Path::new("/tmp/cand/flip"),
            0.15,
            &["golden_01_zaton_day"],
        );
        assert_eq!(
            argv,
            [
                "python3",
                "/repo/scripts/qa/visual_diff_flip.py",
                "--ref-dir",
                &resolved.display().to_string(),
                "--cand-dir",
                "/tmp/cand",
                "--out-dir",
                "/tmp/cand/flip",
                "--max-flip",
                "0.15",
                "--json",
                "--scene",
                "golden_01_zaton_day",
            ]
        );

        let ok_doc = json!({
            "version": 1,
            "method": "nvidia_flip",
            "max_flip_threshold": 0.15,
            "overall_pass": true,
            "scenes": [{
                "id": "golden_01_zaton_day",
                "method": "nvidia_flip",
                "mean_flip": 0.04,
                "max_flip": 0.2,
                "ssim": 0.99,
                "heatmap_path": "/tmp/cand/flip/golden_01_zaton_day_diff.png",
                "pass": true
            }]
        });
        let ev = evaluate_flip_diff(&ok_doc, 0.15).unwrap();
        assert!(ev.overall_pass);
        assert_eq!(ev.method, "nvidia_flip");
        assert_eq!(
            ev.heatmaps,
            ["/tmp/cand/flip/golden_01_zaton_day_diff.png"]
        );

        // Local threshold stricter than remote JSON still fails.
        let strict = evaluate_flip_diff(&ok_doc, 0.02).unwrap();
        assert!(!strict.overall_pass);
        assert_eq!(strict.failed, ["golden_01_zaton_day"]);
        let _ = std::fs::remove_dir_all(&base);
    }

    #[test]
    fn flip_python_executable_resolution() {
        let base =
            std::env::temp_dir().join(format!("xr-dev-flip-py-test-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let venv_py = base.join(QA_VENV_PYTHON_REL);
        std::fs::create_dir_all(venv_py.parent().unwrap()).unwrap();
        std::fs::write(&venv_py, "").unwrap();

        let home_str = base.display().to_string();
        let with_home = |k: &str| (k == "HOME").then(|| home_str.clone());
        assert_eq!(
            flip_python_executable(&with_home),
            venv_py.display().to_string()
        );

        // XR_DEV_PYTHON takes precedence over the venv when non-empty.
        let with_override = |k: &str| match k {
            "XR_DEV_PYTHON" => Some("/custom/python3".to_string()),
            "HOME" => Some(home_str.clone()),
            _ => None,
        };
        assert_eq!(flip_python_executable(&with_override), "/custom/python3");

        // Empty XR_DEV_PYTHON falls through to the venv; missing venv falls back to "python3".
        let with_empty_override = |k: &str| match k {
            "XR_DEV_PYTHON" => Some(String::new()),
            "HOME" => Some(home_str.clone()),
            _ => None,
        };
        assert_eq!(
            flip_python_executable(&with_empty_override),
            venv_py.display().to_string()
        );

        let none_env = |_: &str| None;
        assert_eq!(flip_python_executable(&none_env), "python3");

        let no_venv_home = base.join("empty_home").display().to_string();
        let without_venv = |k: &str| (k == "HOME").then(|| no_venv_home.clone());
        assert_eq!(flip_python_executable(&without_venv), "python3");

        let _ = std::fs::remove_dir_all(&base);
    }

    #[test]
    fn start_argument_per_mode() {
        assert_eq!(load_save(true, BASE_SCENE), None);
        assert_eq!(load_save(true, "golden_04_combat_efx"), Some(BASE_SCENE));
        assert_eq!(
            load_save(false, "golden_04_combat_efx"),
            Some("golden_04_combat_efx")
        );
        assert_eq!(start_server(None), "server(all/single/alife/new)");
        assert_eq!(
            start_server(Some("golden_02_storm_rain")),
            "server(golden_02_storm_rain/single/alife/load)"
        );
        // The embedded launcher takes them from the config, with -start last.
        let mut a = args();
        a.generate = true;
        let c = python_config(&validate("h", &a).unwrap(), &RemoteTools::default());
        assert_eq!(c["load"][BASE_SCENE], Value::Null);
        assert_eq!(c["load"]["golden_05_ui_pda"], BASE_SCENE);
        assert_eq!(c["start"][BASE_SCENE], "server(all/single/alife/new)");
        assert_eq!(
            c["start"]["golden_05_ui_pda"],
            "server(golden_01_zaton_day/single/alife/load)"
        );
        assert!(VERIFY_PY.contains(r#"load, start = CFG["load"][scene], CFG["start"][scene]"#));
        assert!(VERIFY_PY.contains(
            r#""-golden", "%s:%s" % (MODE, scene), "-start", start, "client(localhost)"]"#
        ));
    }

    #[test]
    fn script_flags_layout_and_posix_syntax() {
        let tools = RemoteTools::default();
        for generate in [false, true] {
            let mut a = args();
            a.generate = generate;
            let s = verify_script(
                &validate("air13", &a).unwrap(),
                &tools,
                "export PATH=\"/opt/homebrew/bin:$PATH\"",
            );
            sh_n(&s);
            for needle in [
                r#"XR_BIN="$HOME"/openxray/bin/arm64/Debug/xr_3da"#,
                r#"GOLDEN_DIR="$HOME"/Games/STALKER-CoP-golden"#,
                r#"GAME_DIR="$HOME"/Games/STALKER-CoP"#,
                r#"GAMEDATA="$HOME/openxray/res/gamedata""#,
                "for t in /usr/bin/sips /usr/bin/python3 /usr/bin/caffeinate; do",
                "for d in resources localization levels patches mp; do",
                r#"link "$GAMEDATA" "$GOLDEN_DIR/gamedata""#,
                r#": > "$GOLDEN_DIR/.metadata_never_index""#,
                "keypress_on_start 0\ndebug_show_red_text 0\nXR_LTX_EOF",
                "$app_data_root$         = true|  false| $fs_root$|            _appdata_\\",
                "$game_saves$            = true|  false| $app_data_root$|      savedgames\\",
            ] {
                assert!(s.contains(needle), "missing {needle}\n{s}");
            }
            assert!(
                !s.contains("rs_fullscreen"),
                "would clobber vid_window_mode"
            );
            assert!(
                !s.contains("-nogameintro"),
                "matches -nogame and disables xrGame"
            );
            for flag in [
                "\"-r3\"",
                "\"-nosplash\"",
                "\"-nointro\"",
                "\"-silent_error_mode\"",
                "\"-force_flushlog\"",
                "\"-fsltx\"",
                "\"-ltx\", \"user_golden.ltx\"",
            ] {
                assert!(s.contains(flag), "{flag}");
            }
            assert!(s.contains(r#"[CFG["caffeinate"], "-u", "-t", "5"]"#));
            assert!(s.contains(r#"[CFG["caffeinate"], "-di", "-w", str(proc.pid)]"#));
            assert!(s.contains(r#"shutil.copyfile(os.path.join(GOLDEN, "user_golden.ltx"), os.path.join(APP, "user_golden.ltx"))"#));
            assert_eq!(
                s.contains("[ 1 = 1 ]"),
                generate,
                "generate rewrites fsgame/user ltx"
            );
            // Survives sh_quote for `ssh … /bin/sh -c '<script>'`.
            let out = Command::new("sh")
                .args(["-c", &format!("printf %s {}", sh_quote(&s))])
                .output()
                .unwrap();
            assert_eq!(String::from_utf8(out.stdout).unwrap(), s);
        }
    }

    #[test]
    fn prerequisites_per_mode() {
        let mut a = args();
        a.scene = vec!["golden_02_storm_rain".into()];
        let verify = prereq_checks(&validate("h", &a).unwrap());
        assert!(
            verify.contains(r#"[ -f "$GOLDEN_DIR/reference/golden_02_storm_rain.jpg" ] || prereq"#)
        );
        assert!(verify.contains(
            r#"[ -f "$GOLDEN_DIR/_appdata_/savedgames/golden_02_storm_rain.scop" ] || prereq"#
        ));
        assert!(!verify.contains("golden_01"));

        a.generate = true;
        let gen_without_base = prereq_checks(&validate("h", &a).unwrap());
        assert_eq!(
            gen_without_base,
            "[ -f \"$GOLDEN_DIR/_appdata_/savedgames/golden_01_zaton_day.scop\" ] || prereq \"base save $GOLDEN_DIR/_appdata_/savedgames/golden_01_zaton_day.scop missing (generate golden_01_zaton_day first)\"\n"
        );
        a.scene.push(BASE_SCENE.into());
        assert_eq!(
            prereq_checks(&validate("h", &a).unwrap()),
            "",
            "base generated in the same batch"
        );
    }

    #[test]
    fn python_config_is_json_with_cli_thresholds() {
        let mut a = args();
        a.min_fps = 20.5;
        a.min_ssim = 0.9;
        a.timeout = 30;
        let c = python_config(&validate("air13", &a).unwrap(), &RemoteTools::default());
        assert_eq!(c["mode"], "verify");
        assert_eq!(c["host"], "air13");
        assert_eq!(c["base"], BASE_SCENE);
        assert_eq!(c["timeout"], 30);
        assert_eq!(c["thresholds"]["min_fps"], 20.5);
        assert_eq!(c["thresholds"]["min_ssim"], 0.9);
        assert_eq!(c["thresholds"]["max_quit_ms"], 15_000);
        assert_eq!(c["thresholds"]["max_new_gl_errors"], 0);
        assert_eq!(c["scenes"].as_array().unwrap().len(), 5);
    }

    #[test]
    fn remote_file_paths_for_scp() {
        assert!(is_safe_remote_file(
            "/Users/r/Games/STALKER-CoP-golden/autotest.json"
        ));
        for bad in [
            "", "/", "rel/x", "/a/../b", "/a b", "/a;id", "/a$(id)", "/a//b", "/a\nb", "/a'b",
        ] {
            assert!(!is_safe_remote_file(bad), "{bad:?}");
        }
    }

    pub(crate) fn passing_scene(id: &str) -> Value {
        json!({
            "id": id, "pass": true, "exit_code": 0, "timed_out": false, "scene_done": true,
            "quit_duration_ms": 420, "frames_measured": 60, "avg_fps": 58.4, "min_fps": 49.2,
            "max_fps": 62.1, "avg_frametime_ms": 17.12, "p95_frametime_ms": 19.8,
            "fatal_errors": 0, "lua_errors": 0, "lua_panics": 0, "gl_errors_count": 0,
            "gl_error_lines": [], "black_frame": false, "mean_luma": 104.3, "ssim": 0.991,
            "mean_abs_diff": 1.24, "screenshot": format!("{id}.jpg"), "failed_checks": []
        })
    }

    fn th() -> Thresholds {
        Thresholds {
            min_fps: 15.0,
            min_ssim: 0.85,
            max_quit_ms: MAX_QUIT_MS,
            max_new_gl_errors: 0,
        }
    }

    #[test]
    fn gates_on_autotest_scene_fields() {
        let ok = passing_scene("golden_01_zaton_day");
        assert!(scene_failures(&ok, "verify", &th()).is_empty());
        let with = |k: &str, v: Value| {
            let mut s = ok.clone();
            s[k] = v;
            scene_failures(&s, "verify", &th())
        };
        assert_eq!(with("fatal_errors", json!(1)), ["fatal_errors"]);
        assert_eq!(with("lua_errors", json!(2)), ["lua_errors"]);
        assert_eq!(with("lua_panics", json!(1)), ["lua_panics"]);
        assert_eq!(with("gl_errors_count", json!(1)), ["gl_errors"]);
        assert_eq!(with("avg_fps", json!(14.9)), ["min_fps"]);
        assert_eq!(with("avg_fps", Value::Null), ["min_fps"]);
        assert_eq!(with("quit_duration_ms", json!(15_001)), ["quit_duration"]);
        assert!(with("quit_duration_ms", json!(15_000)).is_empty());
        assert_eq!(with("quit_duration_ms", Value::Null), ["quit_duration"]);
        assert_eq!(with("ssim", json!(0.84)), ["ssim"]);
        assert_eq!(with("ssim", Value::Null), ["ssim"]);
        assert_eq!(with("black_frame", json!(true)), ["black_frame"]);
        assert_eq!(with("black_frame", Value::Null), ["black_frame"]);
        assert_eq!(with("screenshot", Value::Null), ["screenshot_missing"]);
        assert_eq!(with("exit_code", json!(-4)), ["crash"], "SIGILL is a crash");
        assert_eq!(with("exit_code", json!(1)), ["crash"]);
        assert_eq!(with("timed_out", json!(true)), ["timed_out"]);
        assert_eq!(with("scene_done", json!(false)), ["scene_done"]);
        // ssim is not gated while generating.
        let mut g = ok.clone();
        g["ssim"] = Value::Null;
        assert!(scene_failures(&g, "gen", &th()).is_empty());
    }

    #[test]
    fn evaluate_combines_remote_and_local_verdicts() {
        let ids = ["golden_01_zaton_day", "golden_02_storm_rain"];
        let doc = |scenes: Vec<Value>| json!({"version": 1, "mode": "verify", "overall_pass": true, "scenes": scenes});
        let e = evaluate(
            &doc(ids.iter().map(|i| passing_scene(i)).collect()),
            "verify",
            &ids,
            &th(),
        )
        .unwrap();
        assert!(e.overall_pass && e.failed.is_empty());
        assert_eq!(e.scenes[1]["id"], "golden_02_storm_rain");
        assert_eq!(e.scenes[0]["pass"], true);

        // Remote says pass, but FPS is below the CLI threshold.
        let mut slow = passing_scene(ids[1]);
        slow["avg_fps"] = json!(9.0);
        let e = evaluate(
            &doc(vec![passing_scene(ids[0]), slow]),
            "verify",
            &ids,
            &th(),
        )
        .unwrap();
        assert!(!e.overall_pass);
        assert_eq!(e.failed, ["golden_02_storm_rain"]);
        assert_eq!(e.scenes[1]["failed_checks"], json!(["min_fps"]));

        // Remote failure with its own reason, metrics clean locally.
        let mut gen_fail = passing_scene(ids[0]);
        gen_fail["pass"] = json!(false);
        gen_fail["failed_checks"] = json!(["golden_error"]);
        let e = evaluate(
            &doc(vec![gen_fail, passing_scene(ids[1])]),
            "verify",
            &ids,
            &th(),
        )
        .unwrap();
        assert_eq!(e.scenes[0]["failed_checks"], json!(["golden_error"]));
        let mut bare = passing_scene(ids[0]);
        bare["pass"] = json!(false);
        let e = evaluate(&doc(vec![bare]), "verify", &ids[..1], &th()).unwrap();
        assert_eq!(e.scenes[0]["failed_checks"], json!(["remote_fail"]));

        // Requested scene absent from the file.
        let e = evaluate(&doc(vec![passing_scene(ids[0])]), "verify", &ids, &th()).unwrap();
        assert_eq!(e.failed, ["golden_02_storm_rain"]);
        assert_eq!(e.scenes[1]["failed_checks"], json!(["missing_from_report"]));

        assert!(
            evaluate(
                &json!({"version": 2, "mode": "verify"}),
                "verify",
                &ids,
                &th()
            )
            .unwrap_err()
            .contains("version")
        );
        assert!(
            evaluate(&doc(vec![]), "gen", &ids, &th())
                .unwrap_err()
                .contains("mode")
        );
        assert!(
            !evaluate(&doc(vec![]), "verify", &[], &th())
                .unwrap()
                .overall_pass,
            "nothing ran"
        );

        // Scenes skipped remotely (prereq_*) keep only that reason.
        let skipped = json!({"id": ids[1], "pass": false, "exit_code": null, "scene_done": false,
            "failed_checks": ["prereq_base_failed"]});
        let e = evaluate(
            &doc(vec![passing_scene(ids[0]), skipped]),
            "verify",
            &ids,
            &th(),
        )
        .unwrap();
        assert_eq!(e.failed, ["golden_02_storm_rain"]);
        assert_eq!(e.scenes[1]["failed_checks"], json!(["prereq_base_failed"]));
    }

    /// `LogTail` from the embedded program: only appended bytes are read, a
    /// needle split across two appends is found, truncation rescans.
    #[test]
    fn log_tail_reads_only_appended_bytes() {
        use std::path::Path;
        if !Path::new("/usr/bin/python3").is_file() {
            eprintln!("skipped: /usr/bin/python3 not available");
            return;
        }
        let start = VERIFY_PY.find("class LogTail").unwrap();
        let end = start + VERIFY_PY[start..].find("\n\n\ndef ").unwrap();
        let class = &VERIFY_PY[start..end];
        let dir = std::env::temp_dir().join(format!("xr-dev-logtail-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let harness = format!(
            r#"import os, sys
D = sys.argv[1]
F = os.path.join(D, "openxray_t.log")
reads = []
_open = open
def open(path, mode="r"):
    fh = _open(path, mode)
    reads.append(fh)
    return fh
def log_files():
    return [F] if os.path.exists(F) else []
{class}
def app(b):
    with _open(F, "ab") as fh:
        fh.write(b)
t = LogTail("[GOLDEN] SCENE_DONE golden_01_zaton_day")
assert not t.seen()                       # no log yet
app(b"* loading\n" * 1000)
assert not t.seen()
assert t.pos[F] == 10000
app(b"\xff\xfe junk [GOLDEN] SCENE_DO")   # invalid UTF-8 + half a needle
assert not t.seen()
n = len(reads)
assert not t.seen() and len(reads) == n  # unchanged size: file not reopened
app(b"NE golden_01_zaton_day\n")
assert t.seen() and t.seen()
u = LogTail("[GOLDEN] SCENE_DONE golden_02_storm_rain")
assert not u.seen()
with _open(F, "wb") as fh:                # engine restarted the log
    fh.write(b"[GOLDEN] SCENE_DONE golden_02_storm_rain\n")
assert u.seen()
print("ok")
"#
        );
        let out = Command::new("/usr/bin/python3")
            .args(["-I", "-c", &harness])
            .arg(&dir)
            .output()
            .unwrap();
        assert_eq!(
            String::from_utf8_lossy(&out.stdout).trim(),
            "ok",
            "{}",
            String::from_utf8_lossy(&out.stderr)
        );
        assert!(VERIFY_PY.contains("tick % LOG_POLL_TICKS == 0 and tail.seen()"));
        assert!(VERIFY_PY.contains("LOG_POLL_TICKS = 5"));
        assert!(VERIFY_PY.contains("POLL_S = 0.1"));
        std::fs::remove_dir_all(&dir).unwrap();
    }

    /// 24-bit bottom-up BMP (what a fake `sips` "converts" by copying).
    fn bmp(w: u32, h: u32, px: impl Fn(u32, u32) -> [u8; 3]) -> Vec<u8> {
        let stride = (w * 3).div_ceil(4) * 4;
        let size = 54 + stride * h;
        let mut v = Vec::with_capacity(size as usize);
        v.extend_from_slice(b"BM");
        v.extend_from_slice(&size.to_le_bytes());
        v.extend_from_slice(&0u32.to_le_bytes());
        v.extend_from_slice(&54u32.to_le_bytes());
        v.extend_from_slice(&40u32.to_le_bytes());
        v.extend_from_slice(&(w as i32).to_le_bytes());
        v.extend_from_slice(&(h as i32).to_le_bytes());
        v.extend_from_slice(&1u16.to_le_bytes());
        v.extend_from_slice(&24u16.to_le_bytes());
        v.extend_from_slice(&[0u8; 24]);
        for y in (0..h).rev() {
            let mut row = 0;
            for x in 0..w {
                let [r, g, b] = px(x, y);
                v.extend_from_slice(&[b, g, r]);
                row += 3;
            }
            while row < stride {
                v.push(0);
                row += 1;
            }
        }
        v
    }

    /// Runs the real verify script under local `sh` + `/usr/bin/python3` with
    /// stub `xr_3da`, `sips` and `caffeinate` and a temp HOME: generate, then
    /// verify with passing, crashing (SIGILL), hanging, black and noisy-log
    /// scenes; checks `autotest.json`, markers, exit codes and file hygiene.
    #[cfg(unix)]
    #[test]
    fn script_end_to_end_with_stub_engine() {
        use std::os::unix::fs::PermissionsExt;
        use std::path::Path;
        if !Path::new("/usr/bin/python3").is_file() {
            eprintln!("skipped: /usr/bin/python3 not available");
            return;
        }
        let base = std::env::temp_dir().join(format!("xr-dev-verify-e2e-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let home = base.join("home");
        let bin = base.join("bin");
        let fix = base.join("fixtures");
        for d in [
            &bin,
            &fix,
            &home.join("openxray/res/gamedata"),
            &home.join("Games/STALKER-CoP/resources"),
            &home.join("Games/STALKER-CoP/levels"),
        ] {
            std::fs::create_dir_all(d).unwrap();
        }
        let exe = |p: &Path, body: &str| {
            std::fs::write(p, body).unwrap();
            std::fs::set_permissions(p, std::fs::Permissions::from_mode(0o755)).unwrap();
        };
        // Gradient frame, a slightly different one, and a black one.
        let frame = bmp(64, 48, |x, y| {
            [(x * 4) as u8, (y * 5) as u8, ((x + y) * 2) as u8]
        });
        // Same frame with one 8x8 window painted white: SSIM drops, stays > 0.85.
        let shifted = bmp(64, 48, |x, y| {
            if x < 8 && y < 8 {
                [255, 255, 255]
            } else {
                [(x * 4) as u8, (y * 5) as u8, ((x + y) * 2) as u8]
            }
        });
        let black = bmp(64, 48, |_, _| [0, 0, 0]);
        // Retina 2x copies (each 1x pixel becomes a 2x2 block) and two sizes
        // that are not an exact integer scale of 64x48: 96x48 (other aspect
        // ratio) and 100x75 (same aspect ratio, factor 1.5625).
        let frame2x = bmp(128, 96, |x, y| {
            [
                (x / 2 * 4) as u8,
                (y / 2 * 5) as u8,
                ((x / 2 + y / 2) * 2) as u8,
            ]
        });
        let shifted2x = bmp(128, 96, |x, y| {
            if x < 16 && y < 16 {
                [255, 255, 255]
            } else {
                [
                    (x / 2 * 4) as u8,
                    (y / 2 * 5) as u8,
                    ((x / 2 + y / 2) * 2) as u8,
                ]
            }
        });
        let wide = bmp(96, 48, |x, y| [(x * 2) as u8, (y * 5) as u8, (x + y) as u8]);
        let odd = bmp(100, 75, |x, y| {
            [(x * 2) as u8, (y * 3) as u8, (x + y) as u8]
        });
        for (name, data) in [
            ("frame", &frame),
            ("shifted", &shifted),
            ("black", &black),
            ("frame2x", &frame2x),
            ("shifted2x", &shifted2x),
            ("wide", &wide),
            ("odd", &odd),
        ] {
            std::fs::write(fix.join(format!("{name}.bmp")), data).unwrap();
        }

        exe(
            &bin.join("sips"),
            "#!/bin/sh\n[ \"$1 $2 $3\" = \"-s format bmp\" ] && [ \"$5\" = --out ] || exit 9\ncp \"$4\" \"$6\"\n",
        );
        exe(
            &bin.join("caffeinate"),
            "#!/bin/sh\necho \"$*\" >> \"$HOME/caffeinate.calls\"\nexit 0\n",
        );
        // Stub engine: behaviour per scene from $XR_FAKE_<n> (pass|crash|hang|noisy|nosave)
        // or the fixture to screenshot (black|shifted|frame2x|shifted2x|wide|odd).
        exe(
            &bin.join("xr_3da"),
            r#"#!/bin/sh
printf '%s\n' "$*" >> "$HOME/xr.calls"
G=; S=; M=
while [ $# -gt 0 ]; do
  case "$1" in
    -fsltx) G=$(dirname "$2"); shift ;;
    -golden) M=${2%%:*}; S=${2#*:}; shift ;;
  esac
  shift
done
L="$G/_appdata_/logs/openxray_test.log"
n=$(echo "$S" | cut -c8-9)
eval "b=\${XR_FAKE_$n:-pass}"
grep -q keypress_on_start "$G/_appdata_/user_golden.ltx" || exit 7
[ -z "$(ls "$G/_appdata_/logs" | grep -v xr_3da.stdout)" ] || exit 8
echo "* loading" > "$L"
echo "[GOLDEN] SCENE_START $S mode=$M" >> "$L"
echo "! texture 0x502 fallback" >> "$L"
case "$b" in hang) sleep 60; exit 0 ;; crash) echo "[GOLDEN] FRAME_STATS $S frames=60" >> "$L"; kill -ILL $$ ;; esac
if [ "$b" = noisy ]; then
  echo "GL_INVALID_OPERATION error generated" >> "$L"
  echo "SCRIPT RUNTIME ERROR : x" >> "$L"
  echo "PANIC!" >> "$L"
  echo "FATAL ERROR" >> "$L"
  echo "[GOLDEN] FRAME_STATS $S frames=60 avg_fps=9.5 min_fps=4 max_fps=12 avg_ms=105 p95_ms=180" >> "$L"
else
  echo "[GOLDEN] FRAME_STATS $S frames=60 avg_fps=58.4 min_fps=49.2 max_fps=62.1 avg_ms=17.12 p95_ms=19.80" >> "$L"
fi
img=frame
case "$b" in black|shifted|frame2x|shifted2x|wide|odd) img=$b ;; esac
cp "$XR_FIX/$img.bmp" "$G/_appdata_/screenshots/$S.jpg"
echo "[GOLDEN] SCREENSHOT $S $S.jpg" >> "$L"
[ "$M" = gen ] && [ "$b" != nosave ] && : > "$G/_appdata_/savedgames/$S.scop"
echo "[GOLDEN] SCENE_DONE $S" >> "$L"
echo "rs_fullscreen clobbered" > "$G/_appdata_/user_golden.ltx"
exit 0
"#,
        );
        let tools = RemoteTools {
            xr_3da: bin.join("xr_3da").display().to_string(),
            sips: bin.join("sips").display().to_string(),
            python3: "/usr/bin/python3".into(),
            caffeinate: bin.join("caffeinate").display().to_string(),
        };
        let golden = home.join("Games/STALKER-CoP-golden");
        let run = |a: &Air15VerifyArgs, timeout: u32, env: &[(&str, &str)]| {
            let mut plan = validate("air13", a).unwrap();
            plan.timeout = timeout;
            let script = verify_script(&plan, &tools, ":");
            let mut c = Command::new("sh");
            c.args(["-c", &script])
                .env("HOME", &home)
                .env("PATH", "/usr/bin:/bin")
                .env("XR_FIX", &fix);
            for (k, v) in env {
                c.env(k, v);
            }
            let out = c.output().unwrap();
            let stdout = String::from_utf8_lossy(&out.stdout).into_owned();
            let stderr = String::from_utf8_lossy(&out.stderr).into_owned();
            (out.status.code(), stdout, stderr)
        };
        let autotest = || -> Value {
            serde_json::from_str(&std::fs::read_to_string(golden.join("autotest.json")).unwrap())
                .unwrap()
        };

        // Verify before anything was generated: missing references → exit 3.
        let (code, _, err) = run(&args(), 30, &[]);
        assert_eq!(code, Some(EXIT_PREREQ), "{err}");
        assert!(err.contains("reference"), "{err}");
        // Generate 02 alone without a base save → exit 3.
        let mut a = args();
        a.generate = true;
        a.scene = vec!["golden_02_storm_rain".into()];
        let (code, _, err) = run(&a, 30, &[]);
        assert_eq!(code, Some(EXIT_PREREQ), "{err}");
        assert!(err.contains("golden_01_zaton_day.scop"), "{err}");

        // Generate all five.
        a.scene.clear();
        let (code, out, err) = run(&a, 30, &[]);
        assert_eq!(code, Some(0), "{out}\n{err}");
        let at = autotest();
        assert_eq!(at["version"], 1);
        assert_eq!(at["mode"], "gen");
        assert_eq!(at["host"], "air13");
        assert_eq!(at["preset"], VERIFY_PRESET);
        assert_eq!(at["overall_pass"], true, "{at:#}");
        assert_eq!(at["scenes"].as_array().unwrap().len(), 5);
        let s0 = &at["scenes"][0];
        assert_eq!(s0["frames_measured"], 60);
        assert_eq!(s0["avg_fps"], 58.4);
        assert_eq!(s0["gl_errors_count"], 0, "bare 0x502 is not a GL error");
        assert_eq!(s0["ssim"], 1.0, "reference is a verified copy");
        assert!(s0["quit_duration_ms"].as_u64().unwrap() < 15_000);
        for s in SCENES {
            assert!(golden.join(format!("reference/{s}.jpg")).is_file());
            assert!(
                golden
                    .join(format!("_appdata_/savedgames/{s}.scop"))
                    .is_file()
            );
        }
        for l in ["resources", "levels", "gamedata"] {
            assert!(golden.join(l).is_symlink(), "{l}");
        }
        assert!(
            !golden.join("mp").exists(),
            "missing game entries are not linked"
        );
        assert!(golden.join(".metadata_never_index").is_file());
        assert!(golden.join("fsgame.ltx").is_file());
        assert!(err.contains("warning"), "missing mp/patches warned: {err}");
        let calls = std::fs::read_to_string(home.join("xr.calls")).unwrap();
        let calls: Vec<&str> = calls.lines().collect();
        assert_eq!(calls.len(), 5);
        assert!(calls[0].ends_with("-golden gen:golden_01_zaton_day -start server(all/single/alife/new) client(localhost)"), "{}", calls[0]);
        assert!(calls[1].ends_with("-golden gen:golden_02_storm_rain -start server(golden_01_zaton_day/single/alife/load) client(localhost)"));
        assert!(
            calls[0].starts_with(
                "-r3 -nosplash -nointro -silent_error_mode -force_flushlog -i -fsltx "
            )
        );
        let caf = std::fs::read_to_string(home.join("caffeinate.calls")).unwrap();
        assert_eq!(caf.lines().filter(|l| *l == "-u -t 5").count(), 5);
        assert_eq!(caf.lines().filter(|l| l.starts_with("-di -w ")).count(), 5);
        let sections = |out: &str, k: &str| -> Vec<String> {
            let mut cur = false;
            let mut v = Vec::new();
            for l in out.lines() {
                if let Some(n) = l.strip_prefix("@@") {
                    cur = n == k;
                } else if cur {
                    v.push(l.to_string());
                }
            }
            v
        };
        assert_eq!(sections(&out, "screenshots").len(), 5);
        assert!(sections(&out, "autotest")[0].ends_with("STALKER-CoP-golden/autotest.json"));
        assert!(sections(&out, "out_dir")[0].ends_with("_appdata_/screenshots"));
        assert_eq!(sections(&out, "overall_pass"), ["true"]);
        let user = std::fs::read_to_string(golden.join("user_golden.ltx")).unwrap();
        assert_eq!(user, USER_GOLDEN_LTX, "frozen copy untouched by cfg_save");

        // Regenerate with a crashing base: 02..05 must not run on the stale
        // golden_01 save left by the previous run.
        std::fs::remove_file(home.join("xr.calls")).unwrap();
        let (code, out, err) = run(&a, 30, &[("XR_FAKE_01", "crash")]);
        assert_eq!(code, Some(1), "{out}\n{err}");
        let at = autotest();
        assert_eq!(at["overall_pass"], false);
        assert!(
            at["scenes"][0]["failed_checks"]
                .as_array()
                .unwrap()
                .contains(&json!("crash"))
        );
        for i in 1..5 {
            assert_eq!(
                at["scenes"][i]["failed_checks"],
                json!(["prereq_base_failed"]),
                "{i}"
            );
            assert_eq!(at["scenes"][i]["exit_code"], Value::Null);
        }
        let calls = std::fs::read_to_string(home.join("xr.calls")).unwrap();
        assert_eq!(
            calls.lines().count(),
            1,
            "only the base scene launched:\n{calls}"
        );
        assert!(
            err.contains("golden_05_ui_pda: FAIL prereq_base_failed"),
            "{err}"
        );
        for s in SCENES {
            assert!(
                golden.join(format!("reference/{s}.jpg")).is_file(),
                "old reference kept"
            );
        }

        // Verify: 01 pass, 02 shifted (ssim < 1 but ok), 03 SIGILL, 04 hang, 05 black;
        // a second run makes 02 noisy.
        std::fs::remove_file(home.join("xr.calls")).unwrap();
        let env = [
            ("XR_FAKE_02", "shifted"),
            ("XR_FAKE_03", "crash"),
            ("XR_FAKE_04", "hang"),
            ("XR_FAKE_05", "black"),
        ];
        let (code, out, err) = run(&args(), 2, &env);
        assert_eq!(code, Some(1), "{out}\n{err}");
        let at = autotest();
        assert_eq!(at["mode"], "verify");
        assert_eq!(at["overall_pass"], false);
        let sc = |i: usize| at["scenes"][i].clone();
        assert_eq!(sc(0)["pass"], true, "{:#}", sc(0));
        assert_eq!(sc(0)["ssim"], 1.0);
        assert_eq!(sc(0)["mean_abs_diff"], 0.0);
        assert!(sc(0)["mean_luma"].as_f64().unwrap() > 2.0);
        let ssim02 = sc(1)["ssim"].as_f64().unwrap();
        assert!(ssim02 > 0.85 && ssim02 < 1.0, "{ssim02}");
        assert!(sc(1)["mean_abs_diff"].as_f64().unwrap() > 0.0);
        assert_eq!(sc(1)["pass"], true);
        assert_eq!(sc(2)["exit_code"], -4, "SIGILL");
        assert!(
            sc(2)["failed_checks"]
                .as_array()
                .unwrap()
                .contains(&json!("crash"))
        );
        assert_eq!(sc(3)["timed_out"], true);
        assert!(
            sc(3)["failed_checks"]
                .as_array()
                .unwrap()
                .contains(&json!("timed_out"))
        );
        assert_eq!(sc(4)["black_frame"], true);
        assert_eq!(sc(4)["failed_checks"], json!(["black_frame", "ssim"]));
        assert!(calls_contain(
            &home,
            "-golden verify:golden_03_night_light -start server(golden_03_night_light/single/alife/load) client(localhost)"
        ));
        // The local verdict agrees with the remote one.
        let e = evaluate(&at, "verify", &SCENES, &th()).unwrap();
        assert_eq!(
            e.failed,
            [
                "golden_03_night_light",
                "golden_04_combat_efx",
                "golden_05_ui_pda"
            ]
        );
        assert_eq!(
            sections(&out, "screenshots").len(),
            3,
            "crashed and hung scenes captured nothing"
        );

        let mut one = args();
        one.scene = vec!["golden_02_storm_rain".into()];
        let (code, _, _) = run(&one, 10, &[("XR_FAKE_02", "noisy")]);
        assert_eq!(code, Some(1));
        let s = autotest()["scenes"][0].clone();
        for (k, v) in [
            ("fatal_errors", 1),
            ("lua_errors", 1),
            ("lua_panics", 1),
            ("gl_errors_count", 1),
        ] {
            assert_eq!(s[k], v, "{k}: {s:#}");
        }
        assert_eq!(
            s["gl_error_lines"],
            json!(["GL_INVALID_OPERATION error generated"])
        );
        assert_eq!(
            s["failed_checks"],
            json!([
                "fatal_errors",
                "lua_errors",
                "lua_panics",
                "gl_errors",
                "min_fps"
            ])
        );

        // Retina: 2x shots against the 1x references compare on the same grid;
        // a size that is not an exact integer scale still fails strictly.
        let mut four = args();
        four.scene = SCENES[..4].iter().map(|s| s.to_string()).collect();
        let env = [
            ("XR_FAKE_01", "frame2x"),
            ("XR_FAKE_02", "shifted2x"),
            ("XR_FAKE_03", "wide"),
            ("XR_FAKE_04", "odd"),
        ];
        let (code, out, err) = run(&four, 10, &env);
        assert_eq!(code, Some(1), "{out}\n{err}");
        let at = autotest();
        let sc = |i: usize| at["scenes"][i].clone();
        assert_eq!(sc(0)["pass"], true, "{:#}", sc(0));
        assert_eq!(sc(0)["ssim"], 1.0, "2x upscale of the reference");
        assert_eq!(sc(0)["mean_abs_diff"], 0.0);
        assert_eq!(sc(0)["image_scale"], 2);
        assert_eq!(sc(0)["failed_checks"], json!([]));
        assert!(
            err.contains(
                "golden_01_zaton_day: 128x96 vs reference 64x48 compared at 2x scale on a 64x48 grid"
            ),
            "{err}"
        );
        let ssim2x = sc(1)["ssim"].as_f64().unwrap();
        assert_eq!(ssim2x, ssim02, "2x grid is identical to the 1x one");
        assert!(ssim2x > 0.85 && ssim2x < 1.0, "{ssim2x}");
        assert_eq!(sc(1)["pass"], true, "{:#}", sc(1));
        for (i, size) in [(2, "96x48"), (3, "100x75")] {
            assert_eq!(sc(i)["pass"], false);
            assert_eq!(sc(i)["ssim"], Value::Null);
            assert_eq!(
                sc(i)["image_error"],
                format!("size {size} != reference 64x48"),
                "{:#}",
                sc(i)
            );
            assert_eq!(sc(i)["failed_checks"], json!(["ssim"]), "{:#}", sc(i));
            assert_eq!(sc(i).get("image_scale"), None);
        }
        let e = evaluate(&at, "verify", &SCENES[..4], &th()).unwrap();
        assert_eq!(e.failed, ["golden_03_night_light", "golden_04_combat_efx"]);

        // The other way round: a 2x reference (regenerated base scene) against
        // a 1x shot re-grids the reference.
        let mut gen01 = args();
        gen01.generate = true;
        gen01.scene = vec![SCENES[0].into()];
        let (code, out, err) = run(&gen01, 10, &[("XR_FAKE_01", "frame2x")]);
        assert_eq!(code, Some(0), "{out}\n{err}");
        let mut one = args();
        one.scene = vec![SCENES[0].into()];
        let (code, out, err) = run(&one, 10, &[]);
        assert_eq!(code, Some(0), "{out}\n{err}");
        let s = autotest()["scenes"][0].clone();
        assert_eq!(s["ssim"], 1.0, "{s:#}");
        assert_eq!(s["image_scale"], 2);
        assert!(
            err.contains("64x48 vs reference 128x96 compared at 2x scale on a 64x48 grid"),
            "{err}"
        );
        std::fs::remove_dir_all(&base).unwrap();
    }

    fn calls_contain(home: &std::path::Path, needle: &str) -> bool {
        std::fs::read_to_string(home.join("xr.calls"))
            .unwrap_or_default()
            .lines()
            .any(|l| l.ends_with(needle))
    }
}
