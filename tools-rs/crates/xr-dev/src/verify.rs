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

use std::collections::HashSet;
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
/// Cross-backend Metal-vs-Vulkan scene suite (`--suite cross-backend`).
pub const CROSS_BACKEND_SCENES: [&str; 6] = [
    "golden_06_main_menu",
    "golden_07_hud_ammo",
    "golden_05_ui_pda",
    "golden_01_zaton_day",
    "golden_08_jupiter_day",
    "golden_09_pripyat_day",
];

#[derive(Debug, Clone, Copy, PartialEq, Eq, Default, clap::ValueEnum)]
pub enum VerifySuite {
    #[default]
    Canonical,
    #[value(name = "cross-backend")]
    CrossBackend,
}

impl VerifySuite {
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Canonical => "canonical",
            Self::CrossBackend => "cross-backend",
        }
    }

    pub fn scenes(self) -> &'static [&'static str] {
        match self {
            Self::Canonical => &SCENES,
            Self::CrossBackend => &CROSS_BACKEND_SCENES,
        }
    }
}

/// Scene whose save every other `gen` scene loads.
pub const BASE_SCENE: &str = SCENES[0];
/// Prefix for temporary cross-backend `.scop` saves staged onto Mac so they
/// never overwrite canonical `golden_*.scop` saves in `_appdata_/savedgames/`.
pub const STAGED_SAVE_PREFIX: &str = "xr_cb_";

pub fn staged_save_name(scene: &str) -> String {
    format!("{STAGED_SAVE_PREFIX}{scene}")
}
pub const DEFAULT_GOLDEN_DIR: &str = "$HOME/Games/STALKER-CoP-golden";
pub const DEFAULT_GAME_DIR: &str = "$HOME/Games/STALKER-CoP";
/// `XRAY_COMPILE_OUTPUT_FOLDER` of `macos-arm64-debug` (cmake/XRay.Build.cmake).
pub const XR_3DA: &str = "$HOME/openxray/bin/arm64/Debug/xr_3da";
/// Repo gamedata (shaders, `openxray.ltx`, `xr_golden.script`).
pub const REPO_GAMEDATA: &str = "$HOME/openxray/res/gamedata";
/// Preset that produces [`XR_3DA`]; recorded in `autotest.json`.
pub const VERIFY_PRESET: &str = "macos-arm64-debug";
pub const VERIFY_PRESETS: [&str; 3] = [
    "macos-arm64-debug",
    "macos-arm64-release",
    "macos-arm64-tracy",
];
pub const DEFAULT_RENDERER: &str = "renderer_sdl_gpu";
pub const VERIFY_RENDERERS: [&str; 2] = ["renderer_r3", "renderer_sdl_gpu"];
pub const DEFAULT_RESOLUTION: &str = "1280x720";
pub const DEFAULT_MIN_SSIM: f64 = 0.85;
pub const DEFAULT_COMPARE_MIN_SSIM: f64 = 0.98;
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
#[cfg_attr(not(test), allow(dead_code))]
pub const USER_GOLDEN_LTX: &str = "renderer renderer_sdl_gpu
vid_window_mode st_opt_windowed
vid_mode 1280x720 (60Hz)
rs_v_sync off
rs_always_active on
keypress_on_start 0
debug_show_red_text 0
";

/// Generate `user_golden.ltx` contents for the active renderer and resolution.
pub fn user_golden_ltx(renderer: &str, resolution: &str) -> String {
    format!(
        "renderer {renderer}\n\
         vid_window_mode st_opt_windowed\n\
         vid_mode {resolution} (60Hz)\n\
         rs_v_sync off\n\
         rs_always_active on\n\
         keypress_on_start 0\n\
         debug_show_red_text 0\n"
    )
}

/// `--renderer` / `--compare-renderer` value parser for `mac verify`.
pub fn parse_verify_renderer(s: &str) -> Result<String, String> {
    if is_safe_name(s) && VERIFY_RENDERERS.contains(&s) {
        Ok(s.to_string())
    } else {
        Err(format!(
            "invalid renderer '{s}' (expected one of: {})",
            VERIFY_RENDERERS.join(", ")
        ))
    }
}

/// `--preset` value parser for `mac verify`.
pub fn parse_verify_preset(s: &str) -> Result<String, String> {
    if is_safe_name(s) && VERIFY_PRESETS.contains(&s) {
        Ok(s.to_string())
    } else {
        Err(format!(
            "invalid --preset '{s}' (expected one of: {})",
            VERIFY_PRESETS.join(", ")
        ))
    }
}

/// `--resolution` value parser (`<W>x<H>`, e.g. `1280x720` or `1920x1080`).
pub fn parse_resolution(s: &str) -> Result<String, String> {
    let Some((w_str, h_str)) = s.split_once('x') else {
        return Err(format!(
            "invalid --resolution '{s}' (expected <W>x<H>, e.g. 1280x720)"
        ));
    };
    if w_str.is_empty()
        || h_str.is_empty()
        || !w_str.chars().all(|c| c.is_ascii_digit())
        || !h_str.chars().all(|c| c.is_ascii_digit())
    {
        return Err(format!(
            "invalid --resolution '{s}' (expected <W>x<H>, e.g. 1280x720)"
        ));
    }
    let w: u32 = w_str
        .parse()
        .map_err(|_| format!("invalid --resolution width '{w_str}'"))?;
    let h: u32 = h_str
        .parse()
        .map_err(|_| format!("invalid --resolution height '{h_str}'"))?;
    if !(320..=7680).contains(&w) || !(240..=4320).contains(&h) {
        return Err(format!(
            "invalid --resolution '{s}' (width 320..=7680, height 240..=4320)"
        ));
    }
    Ok(format!("{w}x{h}"))
}

/// Dynamic `xr_3da` binary path on the Mac for `preset`.
pub fn preset_xr_3da(preset: &str) -> &'static str {
    match preset {
        "macos-arm64-release" => "$HOME/openxray/bin/arm64/Release/xr_3da",
        // `macos-arm64-debug` and `macos-arm64-tracy` both build under Debug.
        _ => XR_3DA,
    }
}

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

impl RemoteTools {
    pub fn for_preset(preset: &str) -> Self {
        Self {
            xr_3da: preset_xr_3da(preset).into(),
            sips: "/usr/bin/sips".into(),
            python3: "/usr/bin/python3".into(),
            caffeinate: "/usr/bin/caffeinate".into(),
        }
    }
}

impl Default for RemoteTools {
    fn default() -> Self {
        Self::for_preset(VERIFY_PRESET)
    }
}

/// Gate thresholds; always the CLI values, never read back from the Mac.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Thresholds {
    pub min_fps: f64,
    pub min_ssim: f64,
    pub max_quit_ms: u64,
    pub max_new_gl_errors: u64,
    pub require_shader_census: bool,
    pub require_remote_ssim: bool,
}

impl Thresholds {
    pub fn to_json(self) -> Value {
        json!({
            "min_fps": self.min_fps,
            "min_ssim": self.min_ssim,
            "max_quit_ms": self.max_quit_ms,
            "max_new_gl_errors": self.max_new_gl_errors,
            "require_shader_census": self.require_shader_census,
            "require_remote_ssim": self.require_remote_ssim,
        })
    }
}

/// Validated `verify` request: everything the remote script interpolates.
#[derive(Debug, Clone)]
pub struct VerifyPlan {
    pub host: String,
    pub generate: bool,
    pub suite: VerifySuite,
    pub renderer: String,
    pub compare_renderer: Option<String>,
    pub preset: String,
    pub resolution: String,
    /// Requested scenes in suite order, deduplicated.
    pub scenes: Vec<&'static str>,
    /// `--golden-dir` as typed (for the report).
    pub golden_dir: String,
    /// Shell word for the golden dir (`"$HOME"/…` or quoted absolute path).
    pub golden_word: String,
    pub game_word: String,
    pub timeout: u32,
    pub thresholds: Thresholds,
    pub max_flip: f64,
    pub metal_validation: bool,
    pub single_process: bool,
    pub use_new_game: bool,
    pub use_staged_saves: bool,
    pub cross_backend_freeze: bool,
}

impl VerifyPlan {
    /// `gen` or `verify` (the `-golden <mode>:` prefix and `autotest.json` mode).
    pub fn mode(&self) -> &'static str {
        if self.generate { "gen" } else { "verify" }
    }

    /// Switches a `cross-backend` verify plan from fresh-game start to loading
    /// shared `.scop` saves exported under `<compare_dir>/saves/` when every
    /// requested scene has a `.scop` file there.
    pub fn apply_staged_saves(&mut self, compare_dir: &Path) -> Vec<PathBuf> {
        if self.suite != VerifySuite::CrossBackend
            || self.generate
            || self.compare_renderer.is_some()
        {
            return Vec::new();
        }
        let saves = collect_staged_saves(compare_dir, &self.scenes);
        if !saves.is_empty() {
            self.use_staged_saves = true;
            self.cross_backend_freeze = true;
            self.use_new_game = false;
            self.thresholds.require_remote_ssim = false;
        }
        saves
    }
}

/// Returns `<compare_dir>/saves/<scene>.scop` for every requested scene when all
/// exist as regular files, or an empty vector otherwise.
pub fn collect_staged_saves(compare_dir: &Path, scenes: &[&str]) -> Vec<PathBuf> {
    if scenes.is_empty() {
        return Vec::new();
    }
    let saves_dir = compare_dir.join("saves");
    let mut paths = Vec::with_capacity(scenes.len());
    for s in scenes {
        let p = saves_dir.join(format!("{s}.scop"));
        if !p.is_file() {
            return Vec::new();
        }
        paths.push(p);
    }
    paths
}

/// `--scene` value parser: a canonical scene id only.
#[cfg_attr(not(test), allow(dead_code))]
pub fn parse_scene(s: &str) -> Result<String, String> {
    canonical_scene(s)
        .map(str::to_string)
        .ok_or_else(|| format!("unknown golden scene '{s}' (one of: {})", SCENES.join(", ")))
}

/// `--scene` value parser accepting either canonical or cross-backend scene ids.
pub fn parse_verify_scene(s: &str) -> Result<String, String> {
    if is_safe_name(s) && (SCENES.contains(&s) || CROSS_BACKEND_SCENES.contains(&s)) {
        return Ok(s.to_string());
    }
    Err(format!(
        "unknown golden scene '{s}' (canonical: {}; cross-backend: {})",
        SCENES.join(", "),
        CROSS_BACKEND_SCENES.join(", ")
    ))
}

pub fn suite_scene(suite: VerifySuite, s: &str) -> Result<&'static str, String> {
    if is_safe_name(s)
        && let Some(&found) = suite.scenes().iter().find(|c| **c == s)
    {
        return Ok(found);
    }
    Err(format!(
        "unknown golden scene '{s}' for suite '{}' (one of: {})",
        suite.as_str(),
        suite.scenes().join(", ")
    ))
}

#[cfg_attr(not(test), allow(dead_code))]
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
    if args.single_process && args.isolated_processes {
        return Err("--single-process conflicts with --isolated-processes".to_string());
    }
    if args.single_process && args.generate {
        return Err("--single-process cannot be used with --generate".to_string());
    }
    let renderer = parse_verify_renderer(&args.renderer)?;
    let compare_renderer = args
        .compare_renderer
        .as_deref()
        .map(parse_verify_renderer)
        .transpose()?;
    if args.single_process && compare_renderer.is_some() {
        return Err("--single-process cannot be used with --compare-renderer".to_string());
    }
    let preset = parse_verify_preset(&args.preset)?;
    let resolution = parse_resolution(&args.resolution)?;

    let mut requested = Vec::new();
    for s in &args.scene {
        requested.push(suite_scene(args.suite, s)?);
    }
    let mut scenes: Vec<&'static str> = args
        .suite
        .scenes()
        .iter()
        .copied()
        .filter(|s| requested.is_empty() || requested.contains(s))
        .collect();
    if args.generate
        && let Some(pos) = scenes.iter().position(|s| *s == BASE_SCENE)
        && pos > 0
    {
        scenes.remove(pos);
        scenes.insert(0, BASE_SCENE);
    }
    if !(10..=600).contains(&args.timeout) {
        return Err(format!("--timeout {} out of range 10..=600", args.timeout));
    }
    if !args.min_fps.is_finite() || args.min_fps < 0.0 {
        return Err(format!(
            "--min-fps {} must be a finite number >= 0",
            args.min_fps
        ));
    }
    let min_ssim = match args.min_ssim {
        Some(v) => {
            if !v.is_finite() || !(0.0..=1.0).contains(&v) {
                return Err(format!("--min-ssim {v} must be within 0..=1"));
            }
            v
        }
        None => {
            if compare_renderer.is_some() {
                DEFAULT_COMPARE_MIN_SSIM
            } else {
                DEFAULT_MIN_SSIM
            }
        }
    };
    if args.max_flip.is_some() && args.compare_dir.is_none() && compare_renderer.is_none() {
        return Err("--max-flip requires --compare-dir or --compare-renderer".to_string());
    }
    let max_flip = args.max_flip.unwrap_or(DEFAULT_MAX_FLIP);
    if !max_flip.is_finite() || !(0.0..=1.0).contains(&max_flip) {
        return Err(format!("--max-flip {max_flip} must be within 0..=1"));
    }
    let require_shader_census = compare_renderer.is_some();
    let use_new_game = args.suite == VerifySuite::CrossBackend
        && args.compare_dir.is_some()
        && !args.generate
        && compare_renderer.is_none();
    let require_remote_ssim = !use_new_game;
    let mut plan = VerifyPlan {
        host: host.to_string(),
        generate: args.generate,
        suite: args.suite,
        renderer,
        compare_renderer,
        preset,
        resolution,
        scenes,
        golden_dir: args.golden_dir.clone(),
        golden_word: remote_dir_word(&args.golden_dir)?,
        game_word: remote_dir_word(&args.game_dir)?,
        timeout: args.timeout,
        thresholds: Thresholds {
            min_fps: args.min_fps,
            min_ssim,
            max_quit_ms: MAX_QUIT_MS,
            max_new_gl_errors: MAX_NEW_GL_ERRORS,
            require_shader_census,
            require_remote_ssim,
        },
        max_flip,
        metal_validation: !args.no_metal_validation,
        single_process: args.single_process,
        use_new_game,
        use_staged_saves: false,
        cross_backend_freeze: false,
    };
    if let Some(cmp) = &args.compare_dir
        && cmp.is_absolute()
    {
        let _ = plan.apply_staged_saves(cmp);
    }
    Ok(plan)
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
    min_ssim: f64,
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
        "--min-ssim".to_string(),
        format!("{min_ssim}"),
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

/// Validate `visual_diff.json` against `max_flip` and `expected_scenes`.
pub fn evaluate_flip_diff(
    doc: &Value,
    max_flip: f64,
    expected_scenes: &[&str],
) -> Result<FlipEvaluation, String> {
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
    let min_ssim_threshold = doc
        .get("min_ssim_threshold")
        .and_then(Value::as_f64)
        .unwrap_or(DEFAULT_MIN_SSIM);
    let mut heatmaps = Vec::new();
    let mut failed = Vec::new();
    let mut present = HashSet::new();
    for s in reported {
        let id = s
            .get("id")
            .and_then(Value::as_str)
            .unwrap_or("<unknown>")
            .to_string();
        present.insert(id.clone());
        if let Some(hm) = s.get("heatmap_path").and_then(Value::as_str) {
            heatmaps.push(hm.to_string());
        }
        let scene_pass = s.get("pass").and_then(Value::as_bool) == Some(true);
        let mean_ok = s
            .get("mean_flip")
            .and_then(Value::as_f64)
            .is_some_and(|m| m.is_finite() && m <= max_flip);
        let ssim_ok = s
            .get("ssim")
            .and_then(Value::as_f64)
            .is_some_and(|v| v.is_finite() && v >= min_ssim_threshold);
        let y_ok = s.get("y_axis_inverted").and_then(Value::as_bool) != Some(true);
        let luma_ok = s.get("black_or_flat_screen").and_then(Value::as_bool) != Some(true);
        if !(scene_pass && mean_ok && ssim_ok && y_ok && luma_ok) {
            failed.push(id);
        }
    }
    for &expected in expected_scenes {
        if !present.contains(expected) {
            failed.push(format!("{expected}(missing)"));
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
    } else if plan.use_staged_saves {
        for s in &plan.scenes {
            let save = staged_save_name(s);
            need(format!("_appdata_/savedgames/{save}.scop"), "save");
        }
    } else if !plan.use_new_game {
        for s in &plan.scenes {
            if plan.compare_renderer.is_none() {
                need(format!("reference/{s}.jpg"), "reference");
            }
            need(format!("_appdata_/savedgames/{s}.scop"), "save");
        }
    }
    out
}

/// Configuration handed to the embedded Python as one JSON argv word.
pub fn python_config(plan: &VerifyPlan, tools: &RemoteTools) -> Value {
    let scene_save = |s: &str| -> Option<String> {
        if plan.use_staged_saves {
            Some(staged_save_name(s))
        } else if plan.use_new_game {
            None
        } else {
            load_save(plan.generate, s).map(str::to_string)
        }
    };
    let load: serde_json::Map<String, Value> = plan
        .scenes
        .iter()
        .map(|s| (s.to_string(), scene_save(s).into()))
        .collect();
    let start: serde_json::Map<String, Value> = plan
        .scenes
        .iter()
        .map(|s| {
            let sv = scene_save(s);
            (s.to_string(), start_server(sv.as_deref()).into())
        })
        .collect();
    let ref_ltx = plan
        .compare_renderer
        .as_deref()
        .map(|r| user_golden_ltx(r, &plan.resolution));
    json!({
        "base": BASE_SCENE,
        "load": load,
        "start": start,
        "mode": plan.mode(),
        "suite": plan.suite.as_str(),
        "host": plan.host,
        "preset": plan.preset,
        "renderer": plan.renderer,
        "compare_renderer": plan.compare_renderer,
        "resolution": plan.resolution,
        "user_golden_ltx": user_golden_ltx(&plan.renderer, &plan.resolution),
        "ref_user_golden_ltx": ref_ltx,
        "scenes": plan.scenes,
        "canonical_scenes": SCENES,
        "single_process": plan.single_process,
        "cross_backend_freeze": plan.cross_backend_freeze,
        "cleanup_staged_saves": plan.use_staged_saves,
        "staged_save_prefix": STAGED_SAVE_PREFIX,
        "timeout": plan.timeout,
        "thresholds": plan.thresholds.to_json(),
        "metal_validation": plan.metal_validation,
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
    let ltx = user_golden_ltx(&plan.renderer, &plan.resolution);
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
[ -f "$XR_BIN" ] && [ -x "$XR_BIN" ] || prereq "$XR_BIN missing or not executable (run the xr-dev build subcommand with preset {preset})"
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
cat > "$GOLDEN_DIR/user_golden.ltx" <<'XR_LTX_EOF'
{ltx}XR_LTX_EOF
GIT_SHA=$(git -C "$HOME/openxray" rev-parse --short=9 HEAD 2>/dev/null || echo unknown)
echo "xr-dev: {mode} {scenes} in $GOLDEN_DIR (git $GIT_SHA)" >&2
{py} - "$GOLDEN_DIR" "$XR_BIN" "$GIT_SHA" {cfg} <<'XR_PY_EOF'
{VERIFY_PY}XR_PY_EOF
"#,
        golden = plan.golden_word,
        game = plan.game_word,
        preset = plan.preset,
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
RENDERER = CFG.get("renderer", "renderer_sdl_gpu")
COMPARE_RENDERER = CFG.get("compare_renderer")
RESOLUTION = CFG.get("resolution", "1280x720")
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
RE_GL = re.compile(
    r"GL_INVALID_|glGetError|OpenGL.*error|OnDebugCallback"
    r"|\[sdl\]\[gpu\]\[(?:error|critical)\]|\[sdl\]\[gpu\](?!\[(?:trace|verbose|debug|info|warn)\]).*(?:error|critical|fail|validation)|\bSDL_GPU[ _:\[]+(?:error|critical|fail|validation)"
    r"|VK_ERROR_|MTL.*validation|AGXMetal.*Code=|MTLDebugDevice|fallback.*stub_default|Replacing.*stub_default|stub_default.*fallback|CreateShader.*missing",
    re.I,
)
RE_GOLDEN = re.compile(r"\[GOLDEN\] (FRAME_STATS|SCREENSHOT|SCENE_DONE|ERROR|RSS_BEFORE|RSS_AFTER) (\S+)\s*(.*)")
RE_CENSUS = re.compile(r"\[GOLDEN\]\s+SHADER_CENSUS\s+(.*)")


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


def parse_shader_census(scene, lines):
    pairs = set()
    for l in lines:
        m = RE_CENSUS.search(l)
        if not m:
            continue
        rest = m.group(1).strip()
        if not rest:
            continue
        payload = rest
        if not rest.startswith("{") and not rest.startswith("["):
            first, _, tail = rest.partition(" ")
            if "=" not in first:
                if first.startswith("golden_") and first != scene:
                    continue
                payload = tail.strip()
        if not payload:
            continue
        if payload.startswith("{") or payload.startswith("["):
            try:
                obj = json.loads(payload)
            except ValueError:
                continue
            items = obj if isinstance(obj, list) else [obj]
            for it in items:
                if not isinstance(it, dict):
                    continue
                vs = it.get("logical_vs") or it.get("vs")
                ps = it.get("logical_ps") or it.get("ps")
                if vs and ps:
                    pairs.add("%s+%s" % (vs, ps))
        else:
            kv = dict(p.split("=", 1) for p in payload.split() if "=" in p)
            vs = kv.get("logical_vs") or kv.get("vs")
            ps = kv.get("logical_ps") or kv.get("ps")
            if vs and ps:
                pairs.add("%s+%s" % (vs, ps))
    return sorted(pairs)


def parse_log(scene, lines):
    r = {"fatal_errors": 0, "lua_errors": 0, "lua_panics": 0, "gl_errors_count": 0,
         "gl_error_lines": [], "scene_done": False, "golden_errors": [], "stats": None,
         "screenshot_marker": None, "census_pairs": parse_shader_census(scene, lines),
         "rss_before_kb": None, "rss_after_kb": None}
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
        elif kind in ("RSS_BEFORE", "RSS_AFTER"):
            kv = dict(p.split("=", 1) for p in rest.split() if "=" in p)
            if "rss_kb" in kv:
                try:
                    val = int(kv["rss_kb"])
                except ValueError:
                    val = None
                if val is not None:
                    r["rss_before_kb" if kind == "RSS_BEFORE" else "rss_after_kb"] = val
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


def failed_checks(r, is_final_in_batch=True):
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
    if MODE == "verify" and TH.get("require_remote_ssim", True) and (r["ssim"] is None or r["ssim"] < TH["min_ssim"]):
        f.append("ssim")
    if MODE == "verify" and TH.get("require_shader_census"):
        sc = r.get("shader_census") or {}
        if not sc.get("parity"):
            f.append("shader_census")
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


def write_user_golden_ltx(text):
    path = os.path.join(GOLDEN, "user_golden.ltx")
    with open(path + ".tmp", "w") as fh:
        fh.write(text)
    os.replace(path + ".tmp", path)


def launch_scene(scene, renderer, mode, start):
    shutil.copyfile(os.path.join(GOLDEN, "user_golden.ltx"), os.path.join(APP, "user_golden.ltx"))
    for f in glob.glob(os.path.join(LOGS, "*")):
        if os.path.isfile(f) or os.path.islink(f):
            os.remove(f)
    shot = os.path.join(SHOTS, scene + ".jpg")
    if os.path.exists(shot):
        os.remove(shot)
    argv = [XR_BIN, "-renderer", renderer, "-nosplash", "-nointro", "-silent_error_mode", "-force_flushlog", "-i",
            "-fsltx", os.path.join(GOLDEN, "fsgame.ltx"), "-ltx", "user_golden.ltx"]
    if CFG.get("cross_backend_freeze"):
        argv.append("-cross_backend_freeze")
    argv.extend(["-golden", "%s:%s" % (mode, scene), "-start", start, "client(localhost)"])
    log("%s (%s): %s" % (scene, renderer, " ".join(argv)))
    wake = subprocess.Popen([CFG["caffeinate"], "-u", "-t", "5"], stdin=DEVNULL, stdout=DEVNULL, stderr=DEVNULL)
    time.sleep(1)
    t_launch = time.time()
    out = open(os.path.join(LOGS, "xr_3da.stdout"), "wb")
    env = os.environ.copy()
    if CFG.get("metal_validation", True):
        env["MTL_DEBUG_LAYER"] = "1"
        env["METAL_DEVICE_WRAPPER_TYPE"] = "1"
    try:
        proc = subprocess.Popen(argv, cwd=GOLDEN, stdin=DEVNULL, stdout=out, stderr=subprocess.STDOUT,
                                start_new_session=True, env=env)
    except OSError as e:
        out.close()
        return {"launch_error": str(e), "exit_code": -1, "timed_out": False, "quit_hung": False,
                "quit_duration_ms": None, "t_launch": t_launch, "shot": shot, "parsed": None}
    # Keep the display and system awake exactly as long as xr_3da lives; the
    # exit status/signal comes from xr_3da itself, not from a wrapper.
    hold = subprocess.Popen([CFG["caffeinate"], "-di", "-w", str(proc.pid)], stdin=DEVNULL, stdout=DEVNULL, stderr=DEVNULL)
    t0 = time.monotonic()
    done_at = None
    tail = LogTail("[GOLDEN] SCENE_DONE " + scene)
    tick = 0
    timed_out = False
    quit_hung = False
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
    out.close()
    for p in (hold, wake):
        try:
            p.wait(timeout=6)
        except subprocess.TimeoutExpired:
            p.kill()
    if done_at is None and tail.seen():
        done_at = end
    quit_ms = None
    if done_at is not None and not timed_out and not quit_hung:
        quit_ms = int(round((end - done_at) * 1000))
    return {"launch_error": None, "exit_code": proc.returncode, "timed_out": timed_out,
            "quit_hung": quit_hung, "quit_duration_ms": quit_ms, "t_launch": t_launch,
            "shot": shot, "parsed": parse_log(scene, read_logs())}


def ensure_reference_captures(ref_cache_dir, tmp):
    os.makedirs(ref_cache_dir, exist_ok=True)
    ref_failed = {}
    ref_ltx = CFG.get("ref_user_golden_ltx")
    wrote_ref_ltx = False
    for scene in CFG["scenes"]:
        ref_shot = os.path.join(ref_cache_dir, scene + ".jpg")
        ref_census_path = os.path.join(ref_cache_dir, scene + ".census.json")
        if os.path.isfile(ref_shot) and os.path.isfile(ref_census_path):
            try:
                with open(ref_census_path, "r") as fh:
                    cached = json.load(fh)
                if isinstance(cached.get("pairs"), list) and len(cached["pairs"]) > 0:
                    continue
            except (OSError, ValueError):
                pass
        save_path = os.path.join(SAVES, CFG["load"][scene] + ".scop") if CFG["load"][scene] else None
        if save_path is not None and not os.path.isfile(save_path):
            ref_failed[scene] = "prereq_save_missing"
            continue
        if not wrote_ref_ltx and ref_ltx:
            write_user_golden_ltx(ref_ltx)
            wrote_ref_ltx = True
        run = launch_scene(scene, COMPARE_RENDERER, "verify", CFG["start"][scene])
        if run["launch_error"] is not None:
            ref_failed[scene] = "ref_launch_failed: %s" % run["launch_error"]
            continue
        p = run["parsed"]
        if run["timed_out"] or run["exit_code"] != 0 or not p["scene_done"]:
            ref_failed[scene] = "ref_run_failed (exit=%s, done=%s)" % (run["exit_code"], p["scene_done"])
            continue
        if p["fatal_errors"] or p["lua_errors"] or p["lua_panics"] or p["gl_errors_count"] > TH["max_new_gl_errors"] or p["golden_errors"]:
            ref_failed[scene] = "ref_errors_detected"
            continue
        if not os.path.isfile(run["shot"]):
            ref_failed[scene] = "ref_screenshot_missing"
            continue
        probe = new_result(scene)
        image_metrics(probe, run["shot"], "", tmp)
        if probe["black_frame"] is not False:
            ref_failed[scene] = "ref_black_frame"
            continue
        if not p["census_pairs"]:
            ref_failed[scene] = "ref_shader_census_missing"
            continue
        shutil.copyfile(run["shot"], ref_shot + ".tmp")
        os.replace(ref_shot + ".tmp", ref_shot)
        census_doc = {"renderer": COMPARE_RENDERER, "resolution": RESOLUTION,
                      "scene": scene, "pairs": p["census_pairs"]}
        with open(ref_census_path + ".tmp", "w") as fh:
            json.dump(census_doc, fh, indent=2)
            fh.write("\n")
        os.replace(ref_census_path + ".tmp", ref_census_path)
    if wrote_ref_ltx and CFG.get("user_golden_ltx"):
        write_user_golden_ltx(CFG["user_golden_ltx"])
    return ref_failed


def run_scene(scene, tmp, ref_cache_dir=None):
    r = new_result(scene)
    save = lambda s: os.path.join(SAVES, s + ".scop")
    load, start = CFG["load"][scene], CFG["start"][scene]
    if load is not None and not os.path.isfile(save(load)):
        return skipped(scene, "prereq_save_missing")
    run = launch_scene(scene, RENDERER, MODE, start)
    if run["launch_error"] is not None:
        r["golden_errors"].append("launch failed: %s" % run["launch_error"])
        r["exit_code"] = -1
        r["failed_checks"] = failed_checks(r)
        return r
    r["timed_out"] = run["timed_out"]
    r["quit_hung"] = run["quit_hung"]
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
    if ref_cache_dir is not None:
        ref = os.path.join(ref_cache_dir, scene + ".jpg")
        ref_census_path = os.path.join(ref_cache_dir, scene + ".census.json")
        ref_pairs = []
        if os.path.isfile(ref_census_path):
            try:
                with open(ref_census_path, "r") as fh:
                    ref_pairs = sorted(set(json.load(fh).get("pairs", [])))
            except (OSError, ValueError):
                ref_pairs = []
        cand_pairs = sorted(set(p["census_pairs"]))
        missing = sorted(set(ref_pairs) - set(cand_pairs))
        extra = sorted(set(cand_pairs) - set(ref_pairs))
        r["shader_census"] = {
            "ref_pairs": ref_pairs,
            "cand_pairs": cand_pairs,
            "missing_in_cand": missing,
            "extra_in_cand": extra,
            "parity": bool(ref_pairs) and bool(cand_pairs) and not missing and not extra,
        }
    elif TH.get("require_remote_ssim", True):
        ref = os.path.join(REF, scene + ".jpg")
    else:
        ref = ""
    if os.path.isfile(shot):
        r["screenshot"] = scene + ".jpg"
        if MODE == "gen":
            image_metrics(r, shot, "", tmp)
            sv = save(scene)
            r["save_missing"] = not (os.path.isfile(sv) and os.path.getmtime(sv) >= run["t_launch"] - 1)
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


def slice_batch_logs(scenes_list, lines):
    n = len(scenes_list)
    total = len(lines)
    slices = []
    start = 0
    for k in range(n):
        if k == n - 1:
            end = total
        else:
            s_cur = scenes_list[k]
            s_next = scenes_list[k + 1]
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
    save = lambda s: os.path.join(SAVES, s + ".scop")
    ref_path = lambda s: os.path.join(REF, s + ".jpg")

    missing_save = {s for s in scenes_list if CFG["load"][s] is not None and not os.path.isfile(save(CFG["load"][s]))}
    if missing_save:
        return [
            skipped(s, "prereq_save_missing" if s in missing_save else "prereq_batch_aborted")
            for s in scenes_list
        ]
    if TH.get("require_remote_ssim", True):
        missing_ref = {s for s in scenes_list if not os.path.isfile(ref_path(s))}
        if missing_ref:
            return [
                skipped(s, "prereq_ref_missing" if s in missing_ref else "prereq_batch_aborted")
                for s in scenes_list
            ]

    shutil.copyfile(os.path.join(GOLDEN, "user_golden.ltx"), os.path.join(APP, "user_golden.ltx"))
    for f in glob.glob(os.path.join(LOGS, "*")):
        if os.path.isfile(f) or os.path.islink(f):
            os.remove(f)
    for s in scenes_list:
        shot = os.path.join(SHOTS, s + ".jpg")
        if os.path.exists(shot):
            os.remove(shot)

    canon = CFG.get("canonical_scenes", [])
    scene_spec = "all" if scenes_list == canon else ",".join(scenes_list)
    start0 = CFG["start"][scenes_list[0]]
    argv = [XR_BIN, "-renderer", RENDERER, "-nosplash", "-nointro", "-silent_error_mode", "-force_flushlog", "-i",
            "-fsltx", os.path.join(GOLDEN, "fsgame.ltx"), "-ltx", "user_golden.ltx"]
    if CFG.get("cross_backend_freeze"):
        argv.append("-cross_backend_freeze")
    argv.extend(["-golden", "%s:%s" % (MODE, scene_spec), "-start", start0, "client(localhost)"])
    log("single-process (%s): %s" % (RENDERER, " ".join(argv)))
    wake = subprocess.Popen([CFG["caffeinate"], "-u", "-t", "5"], stdin=DEVNULL, stdout=DEVNULL, stderr=DEVNULL)
    time.sleep(1)
    out = open(os.path.join(LOGS, "xr_3da.stdout"), "wb")
    env = os.environ.copy()
    if CFG.get("metal_validation", True):
        env["MTL_DEBUG_LAYER"] = "1"
        env["METAL_DEVICE_WRAPPER_TYPE"] = "1"
    try:
        proc = subprocess.Popen(argv, cwd=GOLDEN, stdin=DEVNULL, stdout=out, stderr=subprocess.STDOUT,
                                start_new_session=True, env=env)
    except OSError as e:
        out.close()
        for p in (wake,):
            try:
                p.wait(timeout=6)
            except subprocess.TimeoutExpired:
                p.kill()
        out_res = []
        for idx, s in enumerate(scenes_list):
            if idx == 0:
                r = new_result(s)
                r["golden_errors"].append("launch failed: %s" % e)
                r["exit_code"] = -1
                r["failed_checks"] = failed_checks(r, is_final_in_batch=(n == 1))
                out_res.append(r)
            else:
                out_res.append(skipped(s, "prereq_batch_aborted"))
        return out_res

    hold = subprocess.Popen([CFG["caffeinate"], "-di", "-w", str(proc.pid)], stdin=DEVNULL, stdout=DEVNULL, stderr=DEVNULL)
    t0 = time.monotonic()
    done_at = None
    last_scene = scenes_list[-1]
    tail = LogTail("[GOLDEN] SCENE_DONE " + last_scene)
    tick = 0
    timed_out = False
    quit_hung = False
    total_timeout = CFG["timeout"] * n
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
    out.close()
    for p in (hold, wake):
        try:
            p.wait(timeout=6)
        except subprocess.TimeoutExpired:
            p.kill()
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
        else:
            r["exit_code"] = proc.returncode
            r["timed_out"] = timed_out
            r["quit_hung"] = quit_hung
            r["quit_duration_ms"] = quit_ms if k == n - 1 else None
        shot = os.path.join(SHOTS, s + ".jpg")
        if os.path.isfile(shot):
            r["screenshot"] = s + ".jpg"
            ref = ref_path(s) if TH.get("require_remote_ssim", True) else ""
            image_metrics(r, shot, ref, tmp)
        is_final = (k == n - 1)
        r["failed_checks"] = failed_checks(r, is_final_in_batch=is_final)
        r["pass"] = not r["failed_checks"]
        r.pop("quit_hung", None)
        results.append(r)
    return results


def main():
    scenes = []
    tmp = tempfile.mkdtemp(prefix="xr-dev-verify-")
    base_failed = False
    ref_cache_dir = None
    ref_failed = {}
    if MODE == "verify" and COMPARE_RENDERER:
        ref_cache_dir = os.path.join(GOLDEN, "reference_by_renderer", COMPARE_RENDERER, RESOLUTION)
    try:
        if CFG.get("single_process"):
            scenes = run_single_process(tmp)
            for r in scenes:
                log("%s: %s %s" % (r["id"], "PASS" if r["pass"] else "FAIL", ",".join(r["failed_checks"])))
        else:
            if ref_cache_dir is not None:
                ref_failed = ensure_reference_captures(ref_cache_dir, tmp)
            for s in CFG["scenes"]:
                if base_failed:
                    # Never generate on top of a failed (or stale, older) base save.
                    r = skipped(s, "prereq_base_failed")
                elif s in ref_failed:
                    r = skipped(s, "prereq_ref_failed")
                    r["golden_errors"] = [ref_failed[s]]
                else:
                    r = run_scene(s, tmp, ref_cache_dir=ref_cache_dir)
                    base_failed = MODE == "gen" and s == CFG["base"] and not r["pass"]
                log("%s: %s %s" % (s, "PASS" if r["pass"] else "FAIL", ",".join(r["failed_checks"])))
                scenes.append(r)
    finally:
        if CFG.get("cleanup_staged_saves"):
            prefix = CFG.get("staged_save_prefix", "xr_cb_")
            for s in CFG.get("scenes", []):
                sp = os.path.join(SAVES, prefix + s + ".scop")
                try:
                    if os.path.isfile(sp):
                        os.remove(sp)
                except OSError:
                    pass
        shutil.rmtree(tmp, ignore_errors=True)
    overall = bool(scenes) and all(r["pass"] for r in scenes)
    report = {"version": 1, "mode": MODE, "host": CFG["host"], "git_sha": GIT_SHA,
              "preset": CFG["preset"], "renderer": RENDERER, "compare_renderer": COMPARE_RENDERER,
              "resolution": RESOLUTION,
              "single_process": bool(CFG.get("single_process", False)),
              "metal_validation_enabled": bool(CFG.get("metal_validation", True)),
              "timestamp_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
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
    print("@@ref_screenshots")
    if ref_cache_dir is not None:
        for r in scenes:
            rp = os.path.join(ref_cache_dir, r["id"] + ".jpg")
            if os.path.isfile(rp):
                print(os.path.realpath(rp))
    print("@@overall_pass")
    print("true" if overall else "false")
    print("@@end")
    sys.stdout.flush()
    return 0 if overall else 1


sys.exit(main())
"#;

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
#[cfg_attr(not(test), allow(dead_code))]
pub fn scene_failures(scene: &Value, mode: &str, t: &Thresholds) -> Vec<String> {
    scene_failures_with_batch(scene, mode, t, false, true)
}

/// Gate failures with explicit `single_process` batch context: in `single_process`
/// mode, non-final scenes (`is_final_in_batch == false`) transition via `load`
/// without quitting, so `quit_duration_ms: null` does not fail `quit_duration`.
pub fn scene_failures_with_batch(
    scene: &Value,
    mode: &str,
    t: &Thresholds,
    single_process: bool,
    is_final_in_batch: bool,
) -> Vec<String> {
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
    if !single_process || is_final_in_batch {
        match num(scene, "quit_duration_ms") {
            None if done => f.push("quit_duration"),
            Some(q) if q > t.max_quit_ms as f64 => f.push("quit_duration"),
            _ => {}
        }
    }
    if num(scene, "avg_fps").is_none_or(|fps| fps < t.min_fps) {
        f.push("min_fps");
    }
    if scene.get("screenshot").and_then(Value::as_str).is_none() {
        f.push("screenshot_missing");
    } else if scene.get("black_frame").and_then(Value::as_bool) != Some(false) {
        f.push("black_frame");
    }
    if mode == "verify" && t.require_remote_ssim && num(scene, "ssim").is_none_or(|s| s < t.min_ssim) {
        f.push("ssim");
    }
    if mode == "verify" && t.require_shader_census {
        let census_ok = scene.get("shader_census").is_some_and(|sc| {
            let arr = |k: &str| -> Option<Vec<String>> {
                sc.get(k)?
                    .as_array()?
                    .iter()
                    .map(|v| v.as_str().map(str::to_string))
                    .collect()
            };
            if let (Some(ref_pairs), Some(cand_pairs)) = (arr("ref_pairs"), arr("cand_pairs")) {
                let (parity, _, _) = check_shader_census_parity(&ref_pairs, &cand_pairs);
                parity && sc.get("parity").and_then(Value::as_bool) == Some(true)
            } else {
                false
            }
        });
        if !census_ok {
            f.push("shader_census");
        }
    }
    f.into_iter().map(String::from).collect()
}

/// Parse `[GOLDEN] SHADER_CENSUS` log lines for `scene` into deduplicated `"<vs>+<ps>"` pairs.
#[cfg_attr(not(test), allow(dead_code))]
pub fn parse_shader_census_lines(scene: &str, lines: &[&str]) -> Vec<String> {
    use std::collections::BTreeSet;
    let mut pairs = BTreeSet::new();
    for line in lines {
        let Some(pos) = line.find("[GOLDEN]") else {
            continue;
        };
        let after = line[pos + "[GOLDEN]".len()..].trim_start();
        let Some(rest) = after.strip_prefix("SHADER_CENSUS") else {
            continue;
        };
        if !rest.starts_with(char::is_whitespace) {
            continue;
        }
        let rest = rest.trim();
        if rest.is_empty() {
            continue;
        }
        let payload = if !rest.starts_with('{') && !rest.starts_with('[') {
            let mut parts = rest.splitn(2, char::is_whitespace);
            let first = parts.next().unwrap_or("");
            let tail = parts.next().unwrap_or("").trim();
            if !first.contains('=') {
                if first.starts_with("golden_") && first != scene {
                    continue;
                }
                tail
            } else {
                rest
            }
        } else {
            rest
        };
        if payload.is_empty() {
            continue;
        }
        if payload.starts_with('{') || payload.starts_with('[') {
            if let Ok(val) = serde_json::from_str::<Value>(payload) {
                let items = match val {
                    Value::Array(arr) => arr,
                    other => vec![other],
                };
                for it in items {
                    let vs = it
                        .get("logical_vs")
                        .or_else(|| it.get("vs"))
                        .and_then(Value::as_str);
                    let ps = it
                        .get("logical_ps")
                        .or_else(|| it.get("ps"))
                        .and_then(Value::as_str);
                    if let (Some(vs), Some(ps)) = (vs, ps)
                        && !vs.is_empty()
                        && !ps.is_empty()
                    {
                        pairs.insert(format!("{vs}+{ps}"));
                    }
                }
            }
        } else {
            let mut vs = None;
            let mut ps = None;
            for tok in payload.split_whitespace() {
                if let Some((k, val)) = tok.split_once('=') {
                    match k {
                        "logical_vs" | "vs" => vs = Some(val),
                        "logical_ps" | "ps" => ps = Some(val),
                        _ => {}
                    }
                }
            }
            if let (Some(vs), Some(ps)) = (vs, ps)
                && !vs.is_empty()
                && !ps.is_empty()
            {
                pairs.insert(format!("{vs}+{ps}"));
            }
        }
    }
    pairs.into_iter().collect()
}

/// Compare candidate vs reference `(logical_vs, logical_ps)` sets for 100% parity (non-empty).
pub fn check_shader_census_parity(
    ref_pairs: &[String],
    cand_pairs: &[String],
) -> (bool, Vec<String>, Vec<String>) {
    use std::collections::BTreeSet;
    let ref_set: BTreeSet<&str> = ref_pairs.iter().map(String::as_str).collect();
    let cand_set: BTreeSet<&str> = cand_pairs.iter().map(String::as_str).collect();
    let missing_in_cand: Vec<String> = ref_set
        .difference(&cand_set)
        .map(|s| (*s).to_string())
        .collect();
    let extra_in_cand: Vec<String> = cand_set
        .difference(&ref_set)
        .map(|s| (*s).to_string())
        .collect();
    let parity = !ref_set.is_empty()
        && !cand_set.is_empty()
        && missing_in_cand.is_empty()
        && extra_in_cand.is_empty();
    (parity, missing_in_cand, extra_in_cand)
}

/// Local verdict over a copied `autotest.json`.
#[derive(Debug, Clone, PartialEq)]
pub struct Evaluation {
    pub overall_pass: bool,
    /// Per-scene summary for the report.
    pub scenes: Vec<Value>,
    /// Scene ids that failed (in run order).
    pub failed: Vec<String>,
    /// Whether `MTL_DEBUG_LAYER=1` / `METAL_DEVICE_WRAPPER_TYPE=1` ran.
    pub metal_validation_enabled: Option<bool>,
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
    let single_process = autotest.get("single_process").and_then(Value::as_bool) == Some(true);
    let empty = Vec::new();
    let reported = autotest
        .get("scenes")
        .and_then(Value::as_array)
        .unwrap_or(&empty);
    let mut scenes = Vec::new();
    let mut failed = Vec::new();
    for (idx, id) in requested.iter().enumerate() {
        let is_final_in_batch = idx + 1 == requested.len();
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
            for c in scene_failures_with_batch(s, plan_mode, t, single_process, is_final_in_batch) {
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
        let mut entry = json!({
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
            "shader_census": pick("shader_census"),
        });
        if let Some(obj) = entry.as_object_mut() {
            for k in ["rss_before_kb", "rss_after_kb"] {
                if let Some(v) = s.get(k).filter(|v| !v.is_null()) {
                    obj.insert(k.to_string(), v.clone());
                }
            }
        }
        scenes.push(entry);
    }
    Ok(Evaluation {
        overall_pass: failed.is_empty() && !requested.is_empty(),
        scenes,
        failed,
        metal_validation_enabled: autotest
            .get("metal_validation_enabled")
            .and_then(Value::as_bool),
    })
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use std::process::Command;

    pub(crate) fn args() -> Air15VerifyArgs {
        Air15VerifyArgs {
            generate: false,
            suite: VerifySuite::Canonical,
            renderer: DEFAULT_RENDERER.into(),
            compare_renderer: None,
            preset: VERIFY_PRESET.into(),
            resolution: DEFAULT_RESOLUTION.into(),
            scene: vec![],
            golden_dir: DEFAULT_GOLDEN_DIR.into(),
            game_dir: DEFAULT_GAME_DIR.into(),
            out_dir: None,
            timeout: 300,
            min_fps: 15.0,
            min_ssim: None,
            compare_dir: None,
            max_flip: None,
            no_metal_validation: false,
            single_process: false,
            isolated_processes: false,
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
        assert!(bad(&|a| a.min_ssim = Some(1.5)).contains("--min-ssim"));
        assert!(
            bad(&|a| a.max_flip = Some(0.1))
                .contains("--max-flip requires --compare-dir or --compare-renderer")
        );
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
            0.90,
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
                "--min-ssim",
                "0.9",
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
        let ev = evaluate_flip_diff(&ok_doc, 0.15, &["golden_01_zaton_day"]).unwrap();
        assert!(ev.overall_pass);
        assert_eq!(ev.method, "nvidia_flip");
        assert_eq!(ev.heatmaps, ["/tmp/cand/flip/golden_01_zaton_day_diff.png"]);

        // Missing expected scene fails even when all reported scenes pass.
        let missing = evaluate_flip_diff(
            &ok_doc,
            0.15,
            &["golden_01_zaton_day", "golden_05_ui_pda"],
        )
        .unwrap();
        assert!(!missing.overall_pass);
        assert_eq!(missing.failed, ["golden_05_ui_pda(missing)"]);

        // Local threshold stricter than remote JSON still fails.
        let strict = evaluate_flip_diff(&ok_doc, 0.02, &["golden_01_zaton_day"]).unwrap();
        assert!(!strict.overall_pass);
        assert_eq!(strict.failed, ["golden_01_zaton_day"]);
        let _ = std::fs::remove_dir_all(&base);
    }

    #[test]
    fn flip_python_executable_resolution() {
        let base = std::env::temp_dir().join(format!("xr-dev-flip-py-test-{}", std::process::id()));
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
            r#""-golden", "%s:%s" % (mode, scene), "-start", start, "client(localhost)"]"#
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
            assert!(
                !s.contains("\"-r3\""),
                "hardcoded -r3 must be replaced with -renderer"
            );
            for flag in [
                "\"-renderer\"",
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
                "generate rewrites fsgame"
            );
            assert!(
                !s.contains("[ ! -f \"$GOLDEN_DIR/user_golden.ltx\" ]"),
                "user_golden.ltx must be overwritten unconditionally"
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
        a.min_ssim = Some(0.9);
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
        assert_eq!(c["metal_validation"], true);
        assert_eq!(c["scenes"].as_array().unwrap().len(), 5);

        a.no_metal_validation = true;
        let c_off = python_config(&validate("air13", &a).unwrap(), &RemoteTools::default());
        assert_eq!(c_off["metal_validation"], false);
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
            require_shader_census: false,
            require_remote_ssim: true,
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
        assert_eq!(e.metal_validation_enabled, None);
        let doc_mv = json!({"version": 1, "mode": "verify", "overall_pass": true,
            "metal_validation_enabled": true, "scenes": [passing_scene(ids[0])]});
        assert_eq!(
            evaluate(&doc_mv, "verify", &ids[..1], &th())
                .unwrap()
                .metal_validation_enabled,
            Some(true)
        );
        let doc_no_mv = json!({"version": 1, "mode": "verify", "overall_pass": true,
            "metal_validation_enabled": false, "scenes": [passing_scene(ids[0])]});
        assert_eq!(
            evaluate(&doc_no_mv, "verify", &ids[..1], &th())
                .unwrap()
                .metal_validation_enabled,
            Some(false)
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
printf '%s|%s\n' "${MTL_DEBUG_LAYER:-unset}" "${METAL_DEVICE_WRAPPER_TYPE:-unset}" >> "$HOME/xr.metal_env"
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
        assert_eq!(at["metal_validation_enabled"], true);
        let metal_env = std::fs::read_to_string(home.join("xr.metal_env")).unwrap();
        assert!(metal_env.lines().all(|l| l == "1|1"), "metal_env:\n{metal_env}");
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
                "-renderer renderer_sdl_gpu -nosplash -nointro -silent_error_mode -force_flushlog -i -fsltx "
            ),
            "{}",
            calls[0]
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
        // --no-metal-validation disables env injection and emits false in autotest.json.
        std::fs::remove_file(home.join("xr.metal_env")).unwrap();
        let mut no_mv = args();
        no_mv.scene = vec![SCENES[0].into()];
        no_mv.no_metal_validation = true;
        let (code, out, err) = run(&no_mv, 10, &[]);
        assert_eq!(code, Some(0), "{out}\n{err}");
        assert_eq!(autotest()["metal_validation_enabled"], false);
        let metal_env = std::fs::read_to_string(home.join("xr.metal_env")).unwrap();
        assert_eq!(metal_env.trim(), "unset|unset");
        std::fs::remove_dir_all(&base).unwrap();
    }

    #[test]
    fn user_golden_ltx_and_preset_binary_paths() {
        assert_eq!(user_golden_ltx("renderer_sdl_gpu", "1280x720"), USER_GOLDEN_LTX);
        let ltx = user_golden_ltx("renderer_sdl_gpu", "1920x1080");
        assert!(ltx.contains("renderer renderer_sdl_gpu\n"));
        assert!(ltx.contains("vid_mode 1920x1080 (60Hz)\n"));

        assert_eq!(
            preset_xr_3da("macos-arm64-debug"),
            "$HOME/openxray/bin/arm64/Debug/xr_3da"
        );
        assert_eq!(
            preset_xr_3da("macos-arm64-tracy"),
            "$HOME/openxray/bin/arm64/Debug/xr_3da"
        );
        assert_eq!(
            preset_xr_3da("macos-arm64-release"),
            "$HOME/openxray/bin/arm64/Release/xr_3da"
        );

        let mut a = args();
        a.renderer = "renderer_sdl_gpu".into();
        a.preset = "macos-arm64-release".into();
        a.resolution = "1920x1080".into();
        let plan = validate("air13", &a).unwrap();
        let s = verify_script(
            &plan,
            &RemoteTools::for_preset(&plan.preset),
            "export PATH=\"/opt/homebrew/bin:$PATH\"",
        );
        sh_n(&s);
        assert!(s.contains(r#"XR_BIN="$HOME"/openxray/bin/arm64/Release/xr_3da"#));
        assert!(s.contains("renderer renderer_sdl_gpu\n"));
        assert!(s.contains("vid_mode 1920x1080 (60Hz)\n"));
        assert!(s.contains("preset macos-arm64-release"));
    }

    #[test]
    fn compare_renderer_defaults_ssim_and_prereqs() {
        let p_default = validate("air13", &args()).unwrap();
        assert_eq!(p_default.thresholds.min_ssim, 0.85);
        assert!(!p_default.thresholds.require_shader_census);

        let mut a = args();
        a.renderer = "renderer_sdl_gpu".into();
        a.compare_renderer = Some("renderer_r3".into());
        let p_cmp = validate("air13", &a).unwrap();
        assert_eq!(p_cmp.thresholds.min_ssim, 0.98);
        assert_eq!(p_cmp.max_flip, 0.15);
        assert!(p_cmp.thresholds.require_shader_census);

        // Explicit --min-ssim overrides the 0.98 default.
        a.min_ssim = Some(0.92);
        assert_eq!(validate("air13", &a).unwrap().thresholds.min_ssim, 0.92);

        // With --compare-renderer, prereq_checks requires saves but not static reference/*.jpg.
        a.scene = vec!["golden_02_storm_rain".into()];
        let checks = prereq_checks(&validate("air13", &a).unwrap());
        assert!(checks.contains("_appdata_/savedgames/golden_02_storm_rain.scop"));
        assert!(!checks.contains("reference/golden_02_storm_rain.jpg"));
    }

    #[test]
    fn shader_census_parser_and_parity_gate() {
        let lines = [
            "[GOLDEN] SHADER_CENSUS golden_01_zaton_day vs=deffer_base_flat ps=deffer_base_flat draw_calls=12 primitives=400",
            "[GOLDEN] SHADER_CENSUS golden_01_zaton_day logical_vs=sky2 logical_ps=sky2 draw_calls=1 primitives=24",
            "[GOLDEN] SHADER_CENSUS golden_01_zaton_day {\"logical_vs\": \"combine_1\", \"logical_ps\": \"combine_1\", \"draw_calls\": 1, \"primitives\": 2}",
            "[GOLDEN] SHADER_CENSUS golden_02_storm_rain vs=ignored ps=ignored",
            "[GOLDEN] SHADER_CENSUS vs=deffer_base_flat ps=deffer_base_flat",
        ];
        let parsed = parse_shader_census_lines("golden_01_zaton_day", &lines);
        assert_eq!(
            parsed,
            vec![
                "combine_1+combine_1",
                "deffer_base_flat+deffer_base_flat",
                "sky2+sky2",
            ]
        );

        let (ok, miss, extra) = check_shader_census_parity(&parsed, &parsed);
        assert!(ok && miss.is_empty() && extra.is_empty());

        let subset = vec![
            "combine_1+combine_1".to_string(),
            "deffer_base_flat+deffer_base_flat".to_string(),
        ];
        let (ok, miss, extra) = check_shader_census_parity(&parsed, &subset);
        assert!(!ok);
        assert_eq!(miss, vec!["sky2+sky2"]);
        assert!(extra.is_empty());

        let (ok_empty, _, _) = check_shader_census_parity(&[], &[]);
        assert!(!ok_empty, "empty shader census must fail");

        let mut cmp_th = th();
        cmp_th.min_ssim = 0.98;
        cmp_th.require_shader_census = true;

        let mut s = passing_scene("golden_01_zaton_day");
        s["ssim"] = json!(0.99);
        assert_eq!(scene_failures(&s, "verify", &cmp_th), ["shader_census"]);

        // Tampered parity=true with mismatched pairs MUST fail locally.
        s["shader_census"] = json!({
            "ref_pairs": ["sky2+sky2", "combine_1+combine_1"],
            "cand_pairs": ["sky2+sky2"],
            "parity": true
        });
        assert_eq!(scene_failures(&s, "verify", &cmp_th), ["shader_census"]);

        s["shader_census"] = json!({
            "ref_pairs": ["sky2+sky2", "combine_1+combine_1"],
            "cand_pairs": ["combine_1+combine_1", "sky2+sky2"],
            "parity": true
        });
        assert!(scene_failures(&s, "verify", &cmp_th).is_empty());
    }

    #[test]
    fn re_gl_catches_sdl_gpu_vulkan_metal_and_stub_default() {
        use std::path::Path;
        if !Path::new("/usr/bin/python3").is_file() {
            return;
        }
        let line = VERIFY_PY
            .lines()
            .skip_while(|l| !l.starts_with("RE_GL = "))
            .take_while(|l| !l.starts_with("RE_GOLDEN = "))
            .collect::<Vec<_>>()
            .join("\n");
        let harness = format!(
            r#"import re
{line}
bad = [
    "GL_INVALID_OPERATION error generated",
    "! [sdl][gpu][error]: CreateGraphicsPipeline failed",
    "$ [sdl][gpu][critical]: device lost",
    "SDL_GPU error: buffer overflow",
    "SDL_GPU: failed to create pipeline",
    "SDL_GPU validation layer error",
    "VK_ERROR_DEVICE_LOST",
    "AGXMetalG13G Code=502 Internal Error",
    "MTLDebugDevice validation error: texture usage",
    "fallback to stub_default",
    "CreateShader: x.ps is missing. Replacing it with stub_default.ps",
    "CreateShader accum_sun missing",
]
good = [
    "= [sdl][gpu][info]: Apple M1 Metal device initialized",
    "command line -renderer renderer_sdl_gpu -golden verify:golden_01_zaton_day -silent_error_mode",
    "! texture 0x502 fallback",
    "[GOLDEN] SHADER_CENSUS golden_05_ui_pda vs=stub_default ps=stub_default draw_calls=62",
    "* RM_Dump:        :   2: stub_default",
]
for b in bad:
    assert RE_GL.search(b), "missed: " + b
for g in good:
    assert not RE_GL.search(g), "false positive: " + g
print("ok")
"#
        );
        let out = Command::new("/usr/bin/python3")
            .args(["-I", "-c", &harness])
            .output()
            .unwrap();
        assert_eq!(
            String::from_utf8_lossy(&out.stdout).trim(),
            "ok",
            "{}",
            String::from_utf8_lossy(&out.stderr)
        );
    }

    #[cfg(unix)]
    #[test]
    fn script_end_to_end_compare_renderer_and_unconditional_ltx() {
        use std::os::unix::fs::PermissionsExt;
        use std::path::Path;
        if !Path::new("/usr/bin/python3").is_file() {
            return;
        }
        let base = std::env::temp_dir().join(format!("xr-dev-verify-cmp-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let home = base.join("home");
        let bin = base.join("bin");
        let fix = base.join("fixtures");
        let golden = home.join("Games/STALKER-CoP-golden");
        for d in [
            &bin,
            &fix,
            &home.join("openxray/res/gamedata"),
            &home.join("Games/STALKER-CoP/resources"),
            &golden.join("_appdata_/savedgames"),
        ] {
            std::fs::create_dir_all(d).unwrap();
        }
        // Seed stale user_golden.ltx and save file.
        std::fs::write(
            golden.join("user_golden.ltx"),
            "renderer renderer_r3\nvid_mode 800x600 (60Hz)\n",
        )
        .unwrap();
        std::fs::write(
            golden.join("_appdata_/savedgames/golden_01_zaton_day.scop"),
            b"save",
        )
        .unwrap();

        let frame = bmp(64, 48, |x, y| {
            [(x * 4) as u8, (y * 5) as u8, ((x + y) * 2) as u8]
        });
        std::fs::write(fix.join("frame.bmp"), frame).unwrap();

        let exe = |p: &Path, body: &str| {
            std::fs::write(p, body).unwrap();
            std::fs::set_permissions(p, std::fs::Permissions::from_mode(0o755)).unwrap();
        };
        exe(
            &bin.join("sips"),
            "#!/bin/sh\n[ \"$1 $2 $3\" = \"-s format bmp\" ] && [ \"$5\" = --out ] || exit 9\ncp \"$4\" \"$6\"\n",
        );
        exe(&bin.join("caffeinate"), "#!/bin/sh\nexit 0\n");
        exe(
            &bin.join("xr_3da"),
            r#"#!/bin/sh
printf '%s
' "$*" >> "$HOME/xr.calls"
G=; S=; R=
while [ $# -gt 0 ]; do
  case "$1" in
    -fsltx) G=$(dirname "$2"); shift ;;
    -golden) S=${2#*:}; shift ;;
    -renderer) R="$2"; shift ;;
  esac
  shift
done
grep -q "renderer $R" "$G/_appdata_/user_golden.ltx" || exit 7
grep -q "vid_mode 1920x1080 (60Hz)" "$G/_appdata_/user_golden.ltx" || exit 8
L="$G/_appdata_/logs/openxray_test.log"
echo "[GOLDEN] SCENE_START $S mode=verify" > "$L"
echo "[GOLDEN] FRAME_STATS $S frames=60 avg_fps=72.0 min_fps=64.0 max_fps=80.0 avg_ms=13.8 p95_ms=15.5" >> "$L"
echo "[GOLDEN] SHADER_CENSUS $S vs=deffer_base ps=deffer_base draw_calls=10 primitives=100" >> "$L"
if [ "$XR_CENSUS_DROP" != 1 ] || [ "$R" = renderer_r3 ]; then
  echo "[GOLDEN] SHADER_CENSUS $S vs=sky2 ps=sky2 draw_calls=1 primitives=24" >> "$L"
fi
cp "$XR_FIX/frame.bmp" "$G/_appdata_/screenshots/$S.jpg"
echo "[GOLDEN] SCREENSHOT $S $S.jpg" >> "$L"
echo "[GOLDEN] SCENE_DONE $S" >> "$L"
exit 0
"#,
        );

        let tools = RemoteTools {
            xr_3da: bin.join("xr_3da").display().to_string(),
            sips: bin.join("sips").display().to_string(),
            python3: "/usr/bin/python3".into(),
            caffeinate: bin.join("caffeinate").display().to_string(),
        };

        let mut a = args();
        a.renderer = "renderer_sdl_gpu".into();
        a.compare_renderer = Some("renderer_r3".into());
        a.resolution = "1920x1080".into();
        a.scene = vec!["golden_01_zaton_day".into()];
        let mut plan = validate("air13", &a).unwrap();
        plan.timeout = 30;
        let script = verify_script(&plan, &tools, ":");

        // 1. First run captures reference (renderer_r3) + candidate (renderer_sdl_gpu).
        let out1 = Command::new("sh")
            .args(["-c", &script])
            .env("HOME", &home)
            .env("PATH", "/usr/bin:/bin")
            .env("XR_FIX", &fix)
            .output()
            .unwrap();
        assert!(
            out1.status.success(),
            "stderr: {}",
            String::from_utf8_lossy(&out1.stderr)
        );
        let calls1 = std::fs::read_to_string(home.join("xr.calls")).unwrap();
        let calls1_lines: Vec<&str> = calls1.lines().collect();
        assert_eq!(calls1_lines.len(), 2);
        assert!(calls1_lines[0].starts_with("-renderer renderer_r3 "));
        assert!(calls1_lines[1].starts_with("-renderer renderer_sdl_gpu "));

        let ltx_after = std::fs::read_to_string(golden.join("user_golden.ltx")).unwrap();
        assert!(ltx_after.contains("renderer renderer_sdl_gpu\n"));
        assert!(ltx_after.contains("vid_mode 1920x1080 (60Hz)\n"));

        let stdout1 = String::from_utf8_lossy(&out1.stdout);
        assert!(stdout1.contains("@@ref_screenshots"));
        assert!(
            stdout1.contains("reference_by_renderer/renderer_r3/1920x1080/golden_01_zaton_day.jpg")
        );

        let at1: Value =
            serde_json::from_str(&std::fs::read_to_string(golden.join("autotest.json")).unwrap())
                .unwrap();
        assert_eq!(at1["overall_pass"], true);
        assert_eq!(at1["renderer"], "renderer_sdl_gpu");
        assert_eq!(at1["compare_renderer"], "renderer_r3");
        assert_eq!(at1["resolution"], "1920x1080");
        assert_eq!(at1["scenes"][0]["shader_census"]["parity"], true);
        assert_eq!(at1["scenes"][0]["ssim"], 1.0);

        let ev = evaluate(&at1, "verify", &["golden_01_zaton_day"], &plan.thresholds).unwrap();
        assert!(ev.overall_pass);

        // 2. Second run reuses cached reference and detects missing shader_census pair.
        std::fs::remove_file(home.join("xr.calls")).unwrap();
        let out2 = Command::new("sh")
            .args(["-c", &script])
            .env("HOME", &home)
            .env("PATH", "/usr/bin:/bin")
            .env("XR_FIX", &fix)
            .env("XR_CENSUS_DROP", "1")
            .output()
            .unwrap();
        assert_eq!(out2.status.code(), Some(1));
        let calls2 = std::fs::read_to_string(home.join("xr.calls")).unwrap();
        assert_eq!(calls2.lines().count(), 1, "ref must be reused");
        let at2: Value =
            serde_json::from_str(&std::fs::read_to_string(golden.join("autotest.json")).unwrap())
                .unwrap();
        assert_eq!(at2["overall_pass"], false);
        assert_eq!(at2["scenes"][0]["failed_checks"], json!(["shader_census"]));
        assert_eq!(
            at2["scenes"][0]["shader_census"]["missing_in_cand"],
            json!(["sky2+sky2"])
        );

        let _ = std::fs::remove_dir_all(&base);
    }

    #[test]
    fn single_process_validation_and_quit_duration_gating() {
        let mut a = args();
        a.single_process = true;
        let plan = validate("air13", &a).unwrap();
        assert!(plan.single_process);
        let cfg = python_config(&plan, &RemoteTools::default());
        assert_eq!(cfg["single_process"], true);
        assert_eq!(cfg["canonical_scenes"], json!(SCENES));

        let bad_gen = Air15VerifyArgs {
            single_process: true,
            generate: true,
            ..args()
        };
        assert!(validate("air13", &bad_gen).unwrap_err().contains("--generate"));

        let bad_cmp = Air15VerifyArgs {
            single_process: true,
            compare_renderer: Some("renderer_r3".into()),
            ..args()
        };
        assert!(
            validate("air13", &bad_cmp)
                .unwrap_err()
                .contains("--compare-renderer")
        );

        let bad_iso = Air15VerifyArgs {
            single_process: true,
            isolated_processes: true,
            ..args()
        };
        assert!(
            validate("air13", &bad_iso)
                .unwrap_err()
                .contains("--isolated-processes")
        );

        // Non-final scenes in single_process mode allow quit_duration_ms: null;
        // final scene still requires quit_duration_ms <= MAX_QUIT_MS.
        let mut non_final = passing_scene("golden_01_zaton_day");
        non_final["quit_duration_ms"] = Value::Null;
        non_final["rss_before_kb"] = json!(100_000);
        non_final["rss_after_kb"] = json!(112_000);
        assert!(scene_failures_with_batch(&non_final, "verify", &th(), true, false).is_empty());
        assert_eq!(
            scene_failures_with_batch(&non_final, "verify", &th(), true, true),
            ["quit_duration"]
        );
        assert_eq!(
            scene_failures_with_batch(&non_final, "verify", &th(), false, false),
            ["quit_duration"]
        );

        let mut final_ok = passing_scene("golden_02_storm_rain");
        final_ok["rss_before_kb"] = json!(112_000);
        final_ok["rss_after_kb"] = json!(118_000);

        let doc_ok = json!({
            "version": 1,
            "mode": "verify",
            "single_process": true,
            "overall_pass": true,
            "scenes": [non_final.clone(), final_ok.clone()]
        });
        let ids = ["golden_01_zaton_day", "golden_02_storm_rain"];
        let ev = evaluate(&doc_ok, "verify", &ids, &th()).unwrap();
        assert!(ev.overall_pass, "{ev:?}");
        assert_eq!(ev.scenes[0]["rss_before_kb"], 100_000);
        assert_eq!(ev.scenes[0]["rss_after_kb"], 112_000);
        assert_eq!(ev.scenes[1]["rss_after_kb"], 118_000);

        // Final scene missing quit_duration_ms in single_process mode MUST fail.
        let mut final_missing_quit = final_ok;
        final_missing_quit["quit_duration_ms"] = Value::Null;
        let doc_bad = json!({
            "version": 1,
            "mode": "verify",
            "single_process": true,
            "overall_pass": true,
            "scenes": [non_final, final_missing_quit]
        });
        let ev_bad = evaluate(&doc_bad, "verify", &ids, &th()).unwrap();
        assert!(!ev_bad.overall_pass);
        assert_eq!(ev_bad.failed, ["golden_02_storm_rain"]);
        assert_eq!(ev_bad.scenes[1]["failed_checks"], json!(["quit_duration"]));
    }

    #[cfg(unix)]
    #[test]
    fn script_single_process_end_to_end_and_log_slicing() {
        use std::os::unix::fs::PermissionsExt;
        use std::path::Path;
        if !Path::new("/usr/bin/python3").is_file() {
            return;
        }
        let base = std::env::temp_dir().join(format!("xr-dev-verify-sp-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let home = base.join("home");
        let bin = base.join("bin");
        let fix = base.join("fixtures");
        let golden = home.join("Games/STALKER-CoP-golden");
        for d in [
            &bin,
            &fix,
            &home.join("openxray/res/gamedata"),
            &home.join("Games/STALKER-CoP/resources"),
            &golden.join("reference"),
            &golden.join("_appdata_/savedgames"),
        ] {
            std::fs::create_dir_all(d).unwrap();
        }
        let frame = bmp(64, 48, |x, y| {
            [(x * 4) as u8, (y * 5) as u8, ((x + y) * 2) as u8]
        });
        std::fs::write(fix.join("frame.bmp"), &frame).unwrap();
        for s in SCENES {
            std::fs::write(golden.join(format!("reference/{s}.jpg")), &frame).unwrap();
            std::fs::write(golden.join(format!("_appdata_/savedgames/{s}.scop")), b"save").unwrap();
        }

        let exe = |p: &Path, body: &str| {
            std::fs::write(p, body).unwrap();
            std::fs::set_permissions(p, std::fs::Permissions::from_mode(0o755)).unwrap();
        };
        exe(
            &bin.join("sips"),
            "#!/bin/sh\n[ \"$1 $2 $3\" = \"-s format bmp\" ] && [ \"$5\" = --out ] || exit 9\ncp \"$4\" \"$6\"\n",
        );
        exe(&bin.join("caffeinate"), "#!/bin/sh\nexit 0\n");
        exe(
            &bin.join("xr_3da"),
            r#"#!/bin/sh
printf '%s\n' "$*" >> "$HOME/xr.calls"
G=; SPEC=
while [ $# -gt 0 ]; do
  case "$1" in
    -fsltx) G=$(dirname "$2"); shift ;;
    -golden) SPEC=${2#*:}; shift ;;
  esac
  shift
done
L="$G/_appdata_/logs/openxray_test.log"
: > "$L"
if [ "$SPEC" = "all" ]; then
  SCENES="golden_01_zaton_day golden_02_storm_rain golden_03_night_light golden_04_combat_efx golden_05_ui_pda"
else
  SCENES=$(echo "$SPEC" | tr ',' ' ')
fi
idx=0
for S in $SCENES; do
  idx=$((idx + 1))
  if [ "$XR_SP_CASE" = "load_error_before_02" ] && [ "$idx" = 2 ]; then
    echo "[GOLDEN] ERROR $S missing_or_invalid_save" >> "$L"
    exit 1
  fi
  if [ "$XR_SP_CASE" = "silent_crash_after_02" ] && [ "$idx" = 3 ]; then
    kill -ILL $$
  fi
  if [ "$XR_SP_CASE" = "transition_gl_error_02" ] && [ "$idx" = 2 ]; then
    echo "GL_INVALID_OPERATION during transition load" >> "$L"
  fi
  echo "[GOLDEN] SCENE_START $S mode=verify" >> "$L"
  echo "[GOLDEN] RSS_BEFORE $S rss_kb=$((100000 + idx * 1000))" >> "$L"
  if [ "$XR_SP_CASE" = "crash_02" ] && [ "$idx" = 2 ]; then
    echo "FATAL ERROR in $S" >> "$L"
    kill -ILL $$
  fi
  echo "[GOLDEN] FRAME_STATS $S frames=60 avg_fps=58.4 min_fps=49.2 max_fps=62.1 avg_ms=17.12 p95_ms=19.80" >> "$L"
  cp "$XR_FIX/frame.bmp" "$G/_appdata_/screenshots/$S.jpg"
  echo "[GOLDEN] SCREENSHOT $S $S.jpg" >> "$L"
  echo "[GOLDEN] RSS_AFTER $S rss_kb=$((100500 + idx * 1000))" >> "$L"
  echo "[GOLDEN] SCENE_DONE $S" >> "$L"
done
exit 0
"#,
        );
        let tools = RemoteTools {
            xr_3da: bin.join("xr_3da").display().to_string(),
            sips: bin.join("sips").display().to_string(),
            python3: "/usr/bin/python3".into(),
            caffeinate: bin.join("caffeinate").display().to_string(),
        };

        let run_sp = |scenes: Vec<String>, case: &str| {
            let _ = std::fs::remove_file(home.join("xr.calls"));
            let mut a = args();
            a.single_process = true;
            a.scene = scenes;
            let mut plan = validate("air13", &a).unwrap();
            plan.timeout = 10;
            let script = verify_script(&plan, &tools, ":");
            let out = Command::new("sh")
                .args(["-c", &script])
                .env("HOME", &home)
                .env("PATH", "/usr/bin:/bin")
                .env("XR_FIX", &fix)
                .env("XR_SP_CASE", case)
                .output()
                .unwrap();
            let at: Value = serde_json::from_str(
                &std::fs::read_to_string(golden.join("autotest.json")).unwrap(),
            )
            .unwrap();
            let calls = std::fs::read_to_string(home.join("xr.calls")).unwrap();
            (out.status.code(), at, calls, plan)
        };

        // 1. Full 5/5 single-process pass with -golden verify:all and RSS telemetry.
        let (code, at, calls, plan) = run_sp(vec![], "pass");
        assert_eq!(code, Some(0), "{at:#}");
        assert_eq!(calls.lines().count(), 1, "one xr_3da process:\n{calls}");
        assert!(calls.contains("-golden verify:all -start server(golden_01_zaton_day/single/alife/load) client(localhost)"));
        assert_eq!(at["single_process"], true);
        assert_eq!(at["overall_pass"], true);
        for i in 0..4 {
            assert_eq!(at["scenes"][i]["pass"], true);
            assert_eq!(at["scenes"][i]["exit_code"], 0);
            assert_eq!(at["scenes"][i]["quit_duration_ms"], Value::Null);
            assert_eq!(at["scenes"][i]["rss_before_kb"], 100_000 + (i + 1) * 1000);
            assert_eq!(at["scenes"][i]["rss_after_kb"], 100_500 + (i + 1) * 1000);
        }
        assert_eq!(at["scenes"][4]["pass"], true);
        assert!(at["scenes"][4]["quit_duration_ms"].as_u64().is_some());
        assert_eq!(at["scenes"][4]["rss_before_kb"], 105_000);
        assert_eq!(at["scenes"][4]["rss_after_kb"], 105_500);
        let ev = evaluate(&at, "verify", &plan.scenes, &plan.thresholds).unwrap();
        assert!(ev.overall_pass);

        // 2. Subset passes comma-separated -golden verify:<s1,s2>.
        let (code, at_sub, calls_sub, plan_sub) = run_sp(
            vec!["golden_01_zaton_day".into(), "golden_03_night_light".into()],
            "pass",
        );
        assert_eq!(code, Some(0));
        assert!(calls_sub.contains("-golden verify:golden_01_zaton_day,golden_03_night_light "));
        assert!(evaluate(&at_sub, "verify", &plan_sub.scenes, &plan_sub.thresholds).unwrap().overall_pass);

        // 3. Transition error between SCENE_DONE[0] and SCENE_START[1] is attributed to scene[1], not scene[0].
        let (code, at_tr, _, plan_tr) = run_sp(vec![], "transition_gl_error_02");
        assert_eq!(code, Some(1));
        assert_eq!(at_tr["scenes"][0]["pass"], true);
        assert_eq!(at_tr["scenes"][0]["gl_errors_count"], 0);
        assert_eq!(at_tr["scenes"][1]["pass"], false);
        assert_eq!(at_tr["scenes"][1]["gl_errors_count"], 1);
        assert_eq!(at_tr["scenes"][1]["failed_checks"], json!(["gl_errors"]));
        let ev_tr = evaluate(&at_tr, "verify", &plan_tr.scenes, &plan_tr.thresholds).unwrap();
        assert_eq!(ev_tr.failed, ["golden_02_storm_rain"]);

        // 4. Crash on scene[1]: scene[0] passes, scene[1] gets crash/fatal, scenes[2..4] get prereq_batch_aborted.
        let (code, at_cr, _, plan_cr) = run_sp(vec![], "crash_02");
        assert_eq!(code, Some(1));
        assert_eq!(at_cr["scenes"][0]["pass"], true);
        assert_eq!(at_cr["scenes"][0]["exit_code"], 0);
        assert_eq!(at_cr["scenes"][1]["exit_code"], -4);
        assert!(
            at_cr["scenes"][1]["failed_checks"]
                .as_array()
                .unwrap()
                .contains(&json!("crash"))
        );
        for i in 2..5 {
            assert_eq!(at_cr["scenes"][i]["exit_code"], Value::Null);
            assert_eq!(at_cr["scenes"][i]["timed_out"], false);
            assert_eq!(at_cr["scenes"][i]["scene_done"], false);
            assert_eq!(
                at_cr["scenes"][i]["failed_checks"],
                json!(["prereq_batch_aborted"])
            );
        }
        let ev_cr = evaluate(&at_cr, "verify", &plan_cr.scenes, &plan_cr.thresholds).unwrap();
        assert_eq!(
            ev_cr.failed,
            [
                "golden_02_storm_rain",
                "golden_03_night_light",
                "golden_04_combat_efx",
                "golden_05_ui_pda"
            ]
        );

        // 5. Load failure after SCENE_DONE[0] before SCENE_START[1]: scene[0] passes, scene[1] captures golden_error, [2..4] prereq_batch_aborted.
        let (code, at_ld, _, _) = run_sp(vec![], "load_error_before_02");
        assert_eq!(code, Some(1));
        assert_eq!(at_ld["scenes"][0]["pass"], true);
        assert_eq!(at_ld["scenes"][1]["exit_code"], 1);
        assert_eq!(
            at_ld["scenes"][1]["golden_errors"],
            json!(["missing_or_invalid_save"])
        );
        for i in 2..5 {
            assert_eq!(
                at_ld["scenes"][i]["failed_checks"],
                json!(["prereq_batch_aborted"])
            );
        }

        // 6. Silent crash after SCENE_DONE[1] with empty slice for scene[2]:
        // scenes[0..=1] pass cleanly; scene[2] receives crash; scenes[3..=4] prereq_batch_aborted.
        let (code, at_sc, _, plan_sc) = run_sp(vec![], "silent_crash_after_02");
        assert_eq!(code, Some(1));
        for i in 0..2 {
            assert_eq!(at_sc["scenes"][i]["pass"], true, "scene {i}: {at_sc:#}");
            assert_eq!(at_sc["scenes"][i]["exit_code"], 0);
        }
        assert_eq!(at_sc["scenes"][2]["pass"], false);
        assert_eq!(at_sc["scenes"][2]["exit_code"], -4);
        assert!(
            at_sc["scenes"][2]["failed_checks"]
                .as_array()
                .unwrap()
                .contains(&json!("crash"))
        );
        for i in 3..5 {
            assert_eq!(
                at_sc["scenes"][i]["failed_checks"],
                json!(["prereq_batch_aborted"])
            );
        }
        let ev_sc = evaluate(&at_sc, "verify", &plan_sc.scenes, &plan_sc.thresholds).unwrap();
        assert_eq!(
            ev_sc.failed,
            [
                "golden_03_night_light",
                "golden_04_combat_efx",
                "golden_05_ui_pda"
            ]
        );

        let _ = std::fs::remove_dir_all(&base);
    }

    fn calls_contain(home: &std::path::Path, needle: &str) -> bool {
        std::fs::read_to_string(home.join("xr.calls"))
            .unwrap_or_default()
            .lines()
            .any(|l| l.ends_with(needle))
    }

    #[test]
    fn cross_backend_suite_validation_and_new_game_mode() {
        let mut a = args();
        a.suite = VerifySuite::CrossBackend;
        a.compare_dir = Some(PathBuf::from("/tmp"));
        let plan = validate("macmini", &a).unwrap();
        assert_eq!(plan.suite, VerifySuite::CrossBackend);
        assert_eq!(plan.scenes, CROSS_BACKEND_SCENES);
        assert!(plan.use_new_game);
        assert!(!plan.thresholds.require_remote_ssim);

        // No remote reference/*.jpg or *.scop prereqs when comparing cross-backend against --compare-dir.
        assert_eq!(prereq_checks(&plan), "");
        let cfg = python_config(&plan, &RemoteTools::default());
        assert_eq!(cfg["suite"], "cross-backend");
        assert_eq!(cfg["thresholds"]["require_remote_ssim"], false);
        for s in CROSS_BACKEND_SCENES {
            assert_eq!(cfg["load"][s], Value::Null);
            assert_eq!(cfg["start"][s], "server(all/single/alife/new)");
        }

        // Reject canonical-only scenes under cross-backend and vice versa.
        let mut bad_cb = args();
        bad_cb.suite = VerifySuite::CrossBackend;
        bad_cb.scene = vec!["golden_02_storm_rain".into()];
        assert!(validate("macmini", &bad_cb).unwrap_err().contains("cross-backend"));

        let mut bad_canon = args();
        bad_canon.suite = VerifySuite::Canonical;
        bad_canon.scene = vec!["golden_06_main_menu".into()];
        assert!(validate("macmini", &bad_canon).unwrap_err().contains("canonical"));

        // --generate under cross-backend places golden_01_zaton_day first.
        let mut gen_cb = args();
        gen_cb.suite = VerifySuite::CrossBackend;
        gen_cb.generate = true;
        let gen_plan = validate("macmini", &gen_cb).unwrap();
        assert_eq!(gen_plan.scenes[0], BASE_SCENE);
        assert!(!gen_plan.use_new_game);
    }

    #[test]
    fn evaluate_flip_diff_rejects_y_inverted_black_flat_and_low_ssim() {
        let base_scene = |id: &str| {
            json!({
                "id": id,
                "method": "nvidia_flip",
                "mean_flip": 0.05,
                "mean_flip_y_flipped": 0.45,
                "y_flip_ratio": 9.0,
                "y_axis_inverted": false,
                "max_flip": 0.2,
                "ssim": 0.94,
                "ref_mean_luma": 100.0,
                "cand_mean_luma": 99.0,
                "ref_std_luma": 25.0,
                "cand_std_luma": 24.5,
                "black_or_flat_screen": false,
                "heatmap_path": format!("/tmp/{id}_diff.png"),
                "pass": true
            })
        };

        // 1. Clean cross-backend pass.
        let ok = json!({
            "version": 1,
            "method": "nvidia_flip",
            "max_flip_threshold": 0.15,
            "min_ssim_threshold": 0.85,
            "overall_pass": true,
            "scenes": [base_scene("golden_06_main_menu")]
        });
        assert!(evaluate_flip_diff(&ok, 0.15, &["golden_06_main_menu"]).unwrap().overall_pass);

        // 2. y_axis_inverted == true fails even if remote JSON had tampered pass/overall_pass=true.
        let mut y_inv = base_scene("golden_06_main_menu");
        y_inv["y_axis_inverted"] = json!(true);
        let y_doc = json!({
            "version": 1,
            "method": "nvidia_flip",
            "min_ssim_threshold": 0.85,
            "overall_pass": true,
            "scenes": [y_inv]
        });
        let ev_y = evaluate_flip_diff(&y_doc, 0.15, &["golden_06_main_menu"]).unwrap();
        assert!(!ev_y.overall_pass);
        assert_eq!(ev_y.failed, ["golden_06_main_menu"]);

        // 3. black_or_flat_screen == true fails even if tampered pass=true.
        let mut black = base_scene("golden_07_hud_ammo");
        black["black_or_flat_screen"] = json!(true);
        let b_doc = json!({
            "version": 1,
            "method": "nvidia_flip",
            "min_ssim_threshold": 0.85,
            "overall_pass": true,
            "scenes": [black]
        });
        let ev_b = evaluate_flip_diff(&b_doc, 0.15, &["golden_07_hud_ammo"]).unwrap();
        assert!(!ev_b.overall_pass);
        assert_eq!(ev_b.failed, ["golden_07_hud_ammo"]);

        // 4. SSIM below min_ssim_threshold fails even when mean_flip <= max_flip.
        let mut low_ssim = base_scene("golden_08_jupiter_day");
        low_ssim["ssim"] = json!(0.80);
        let s_doc = json!({
            "version": 1,
            "method": "nvidia_flip",
            "min_ssim_threshold": 0.85,
            "overall_pass": true,
            "scenes": [low_ssim]
        });
        let ev_s = evaluate_flip_diff(&s_doc, 0.15, &["golden_08_jupiter_day"]).unwrap();
        assert!(!ev_s.overall_pass);
        assert_eq!(ev_s.failed, ["golden_08_jupiter_day"]);
    }

    #[test]
    fn cross_backend_staged_saves_override_new_game_and_emit_freeze_flag() {
        let base = std::env::temp_dir().join(format!("xr-dev-staged-saves-{}", std::process::id()));
        let saves_dir = base.join("saves");
        std::fs::create_dir_all(&saves_dir).unwrap();

        // Missing saves -> stays in new-game mode.
        let mut a = args();
        a.suite = VerifySuite::CrossBackend;
        a.compare_dir = Some(base.clone());
        let partial_plan = validate("macmini", &a).unwrap();
        assert!(partial_plan.use_new_game);
        assert!(!partial_plan.use_staged_saves);
        assert!(!partial_plan.cross_backend_freeze);
        assert!(collect_staged_saves(&base, &CROSS_BACKEND_SCENES).is_empty());

        // Populate all 6 saves -> switches to staged save load + freeze.
        for s in CROSS_BACKEND_SCENES {
            std::fs::write(saves_dir.join(format!("{s}.scop")), b"fake-scop").unwrap();
        }
        let mut plan = validate("macmini", &a).unwrap();
        assert!(!plan.use_new_game);
        assert!(plan.use_staged_saves);
        assert!(plan.cross_backend_freeze);
        assert!(!plan.thresholds.require_remote_ssim);

        let staged = plan.apply_staged_saves(&base);
        assert_eq!(staged.len(), CROSS_BACKEND_SCENES.len());

        let pre = prereq_checks(&plan);
        for s in CROSS_BACKEND_SCENES {
            assert!(pre.contains(&format!("_appdata_/savedgames/xr_cb_{s}.scop")));
            assert!(!pre.contains(&format!("reference/{s}.jpg")));
        }

        let cfg = python_config(&plan, &RemoteTools::default());
        assert_eq!(cfg["cross_backend_freeze"], true);
        assert_eq!(cfg["cleanup_staged_saves"], true);
        assert_eq!(cfg["staged_save_prefix"], "xr_cb_");
        for s in CROSS_BACKEND_SCENES {
            assert_eq!(cfg["load"][s], format!("xr_cb_{s}"));
            assert_eq!(cfg["start"][s], format!("server(xr_cb_{s}/single/alife/load)"));
        }
        assert!(VERIFY_PY.contains("\"-cross_backend_freeze\""));
        assert!(VERIFY_PY.contains("cleanup_staged_saves"));
        assert!(VERIFY_PY.contains("save(CFG[\"load\"][s])"));

        let _ = std::fs::remove_dir_all(&base);
    }
}
