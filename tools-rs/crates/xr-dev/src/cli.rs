//! Command-line surface of `xr-dev` (clap derive).

use std::path::PathBuf;

use clap::{ArgGroup, Args, Parser, Subcommand, value_parser};

use crate::air15::{DEFAULT_MAC_HOST, HOST as DEFAULT_AIR15_HOST, MAC_HOST_ENV};
use crate::diff::{DEFAULT_CAND_PRESET, DEFAULT_EPS, DEFAULT_REF_PRESET, DEFAULT_SEED};
use crate::fuzz::resolve_targets;
use crate::hal::{
    DEFAULT_HAL_HOST, DEFAULT_HAL_JOBS, DEFAULT_HAL_VERIFY_DIR, DEFAULT_HAL_VERIFY_PRESET,
    HAL_HOST_ENV, parse_hal_verify_preset,
};
use crate::qa::{
    DEFAULT_QA_GAME_DIR, DEFAULT_QA_PRESET, DEFAULT_QA_RENDERER, DEFAULT_QA_TIMEOUT,
    parse_qa_preset, parse_qa_renderer, parse_qa_scenario,
};
use crate::util::{is_safe_host, is_safe_name};
use crate::verify::{
    DEFAULT_GAME_DIR, DEFAULT_GOLDEN_DIR, DEFAULT_RENDERER, DEFAULT_RESOLUTION, VERIFY_PRESET,
    VerifySuite, parse_remote_dir, parse_resolution, parse_verify_preset, parse_verify_renderer,
    parse_verify_scene,
};

/// Preset used by `xr-dev air15 build` / `xr-dev mac build` when `--preset` is omitted.
pub const DEFAULT_AIR15_PRESET: &str = "macos-arm64-debug";

/// `--jobs` argument: either `"auto"` (dynamic `node-ctl` jobserver FIFO when
/// available with Ninja >= 1.12) or a fixed integer `1..=64`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum JobsArg {
    Auto,
    Fixed(u32),
}

impl std::fmt::Display for JobsArg {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            Self::Auto => f.write_str("auto"),
            Self::Fixed(n) => write!(f, "{n}"),
        }
    }
}

/// `--jobs` value parser: `"auto"` or `1..=64`.
fn parse_jobs(s: &str) -> Result<JobsArg, String> {
    if s.eq_ignore_ascii_case("auto") {
        return Ok(JobsArg::Auto);
    }
    match s.parse::<u32>() {
        Ok(v) if (1..=64).contains(&v) => Ok(JobsArg::Fixed(v)),
        _ => Err(format!("invalid --jobs '{s}' (expected 'auto' or 1..=64)")),
    }
}

/// `--host` value parser: an ssh alias, never an ssh option or a path.
fn parse_host(s: &str) -> Result<String, String> {
    if is_safe_host(s) {
        Ok(s.to_string())
    } else {
        Err(format!(
            "invalid host name '{s}' (letters, digits, '_', '-', '.', '+'; no leading '-' or '.')"
        ))
    }
}

/// `--min-fps` value parser: a finite number >= 0.
fn parse_min_fps(s: &str) -> Result<f64, String> {
    match s.parse::<f64>() {
        Ok(v) if v.is_finite() && v >= 0.0 => Ok(v),
        _ => Err(format!("invalid --min-fps '{s}' (a number >= 0)")),
    }
}

/// `--min-ssim` value parser: a number within 0..=1.
fn parse_min_ssim(s: &str) -> Result<f64, String> {
    match s.parse::<f64>() {
        Ok(v) if (0.0..=1.0).contains(&v) => Ok(v),
        _ => Err(format!("invalid --min-ssim '{s}' (a number within 0..=1)")),
    }
}

/// `--max-flip` value parser: a finite number within 0..=1.
fn parse_max_flip(s: &str) -> Result<f64, String> {
    match s.parse::<f64>() {
        Ok(v) if v.is_finite() && (0.0..=1.0).contains(&v) => Ok(v),
        _ => Err(format!("invalid --max-flip '{s}' (a number within 0..=1)")),
    }
}

/// `--ref-preset` / `--cand-preset` value parser.
fn parse_preset_name(s: &str) -> Result<String, String> {
    if is_safe_name(s) {
        Ok(s.to_string())
    } else {
        Err(format!("invalid preset name '{s}'"))
    }
}

/// `--eps` value parser: a finite number >= 0.
fn parse_eps(s: &str) -> Result<f64, String> {
    match s.parse::<f64>() {
        Ok(v) if v.is_finite() && v >= 0.0 => Ok(v),
        _ => Err(format!(
            "invalid --eps '{s}' (must be a finite number >= 0)"
        )),
    }
}

/// `--seed` value parser: decimal or `0x` hex u32.
fn parse_seed(s: &str) -> Result<u32, String> {
    let parsed = if let Some(hex) = s.strip_prefix("0x").or_else(|| s.strip_prefix("0X")) {
        u32::from_str_radix(hex, 16)
    } else {
        s.parse::<u32>()
    };
    parsed.map_err(|_| format!("invalid --seed '{s}' (expected u32 or 0x... hex)"))
}

/// `--target` value parser for `xr-dev hal fuzz`.
fn parse_fuzz_target(s: &str) -> Result<String, String> {
    resolve_targets(s).map(|_| s.to_string())
}

#[derive(Debug, Parser)]
#[command(
    name = "xr-dev",
    version,
    about = "OpenXRay developer rails: bounded, deterministic build, test, check, graph, Mac (air15/mac) and Linux runner (hal) commands",
    after_help = "Exit codes: 0 success, 1 build/test/check failure or violation, 2 usage/preset/policy error.\n\
                  Full output is written to .xr-dev-logs/<timestamp>-<cmd>.log in the repo root."
)]
pub struct Cli {
    /// Print one JSON object instead of the compact human summary
    #[arg(long, global = true)]
    pub json: bool,

    #[command(subcommand)]
    pub command: Command,
}

#[derive(Debug, Subcommand)]
pub enum Command {
    /// Configure (when needed) and build a CMakePresets.json configure preset
    Build(BuildArgs),
    /// Run CTest in the preset build directory (compact summary, full log)
    Test(TestArgs),
    /// Quality gate: architecture ratchet, .clang-format on changed files, doc budget
    Check(CheckArgs),
    /// Module dependency X-ray, CMake link cycles, singleton refs, PR scope check
    Graph(GraphArgs),
    /// Compare differential oracle probe outputs between two local presets
    Diff(DiffArgs),
    /// Validate OpenXRay gamedata content packs (.ltx, .xml, .script)
    Pak {
        #[command(subcommand)]
        command: PakCommand,
    },
    /// Generate or verify the deterministic architecture atlas (docs/ATLAS.md)
    Atlas(AtlasArgs),
    /// Recursive #include blast-radius expansion and dormant anomaly scanner
    Audit(AuditArgs),
    /// macOS test machine bridge over ssh, host air15 (Owner & Tech Lead only)
    Air15 {
        /// ssh host alias of the Mac
        #[arg(long, value_name = "HOST", default_value = DEFAULT_AIR15_HOST, value_parser = parse_host)]
        host: String,
        #[command(subcommand)]
        command: Air15Command,
    },
    /// macOS test machine bridge over ssh, host air13 (24/7 M1 rig) by default
    #[command(after_help = format!(
        "Host: --host, else ${MAC_HOST_ENV}, else {DEFAULT_MAC_HOST}."
    ))]
    Mac {
        /// ssh host alias of the Mac [default: $XR_DEV_MAC_HOST, else air13]
        #[arg(long, value_name = "HOST", value_parser = parse_host)]
        host: Option<String>,
        #[command(subcommand)]
        command: Air15Command,
    },
    /// Remote Linux build & test runner over ssh (hal9000, WSL2; Owner & Tech Lead only)
    #[command(after_help = format!(
        "Host: --host, else ${HAL_HOST_ENV}, else {DEFAULT_HAL_HOST}."
    ))]
    Hal {
        /// ssh host alias of the remote Linux runner [default: $XR_DEV_HAL_HOST, else hal]
        #[arg(long, value_name = "HOST", value_parser = parse_host)]
        host: Option<String>,
        #[command(subcommand)]
        command: HalCommand,
    },
}

#[derive(Debug, Clone, Args)]
pub struct BuildArgs {
    /// Configure preset name from CMakePresets.json (e.g. linux-headless-debug)
    pub preset: String,

    #[command(flatten)]
    pub opts: BuildOpts,
}

/// Options shared by `build` and `air15 build`.
#[derive(Debug, Clone, Default, Args)]
pub struct BuildOpts {
    /// Build only this CMake target (module)
    #[arg(long, value_name = "MOD")]
    pub target: Option<String>,

    /// Parallel jobs (`cmake --build --parallel N`, or `auto` for dynamic
    /// `node-ctl` jobserver FIFO when Ninja >= 1.12 is available).
    #[arg(long, short = 'j', value_name = "N|auto", value_parser = parse_jobs)]
    pub jobs: Option<JobsArg>,

    /// Keep only errors (drop warnings) in the diagnostic excerpt
    #[arg(long)]
    pub errors_only: bool,
}

#[derive(Debug, Clone, Default, Args)]
pub struct TestArgs {
    /// Only tests matching this CTest -R regex (e.g. a module name)
    #[arg(conflicts_with = "all")]
    pub module: Option<String>,

    /// Run every registered test
    #[arg(long)]
    pub all: bool,

    /// Use the linux-asan-ubsan preset
    #[arg(long, conflicts_with = "headless")]
    pub asan: bool,

    /// Use the linux-headless-debug preset (the default on Linux)
    #[arg(long)]
    pub headless: bool,

    /// CMake configure preset (e.g. linux-tsan, linux-ubsan-opt)
    #[arg(
        long,
        value_name = "PRESET",
        conflicts_with_all = ["asan", "headless"],
        value_parser = parse_preset_name
    )]
    pub preset: Option<String>,

    /// Include tests labeled `flaky` (quarantined via -LE flaky by default)
    #[arg(long)]
    pub include_flaky: bool,

    /// Bypass fail-closed llvm-symbolizer check for sanitizer presets (hal test)
    #[arg(long)]
    pub no_symbolizer: bool,
}

#[derive(Debug, Clone, Default, Args)]
#[command(group(ArgGroup::new("atlas_mode").args(["write", "check"])))]
pub struct AtlasArgs {
    /// Atomically overwrite docs/ATLAS.md with the current telemetry snapshot
    #[arg(long)]
    pub write: bool,

    /// Exit non-zero if docs/ATLAS.md is missing or diverges from current sources
    #[arg(long)]
    pub check: bool,

    /// Include full per-module telemetry under `atlas` when combined with --json
    #[arg(long)]
    pub full_json: bool,
}

#[derive(Debug, Clone, Default, Args)]
pub struct CheckArgs {
    /// Rewrite changed C/C++ files with clang-format -i instead of only checking
    #[arg(long)]
    pub fix_format: bool,

    /// Write the current metrics to tools/ratchet_baseline.json and exit 0
    #[arg(long)]
    pub update_baseline: bool,

    /// Base ref for "changed files" (default: origin/main, else HEAD~1)
    #[arg(long, value_name = "REF")]
    pub base: Option<String>,

    /// Limit format check / --fix-format to files matching these repo-relative prefixes
    #[arg(long = "paths", value_name = "PREFIX")]
    pub paths: Vec<String>,

    /// Check or format only staged files (git diff --cached --name-only --diff-filter=ACMR)
    #[arg(long)]
    pub staged: bool,

    /// Allow --fix-format on more than MAX_FIX_FORMAT_FILES files without --paths or --staged
    #[arg(long)]
    pub allow_bulk_format: bool,
}

#[derive(Debug, Clone, Default, Args)]
pub struct AuditArgs {
    /// Seed file or module path/group (repeatable)
    #[arg(long = "from", value_name = "PATH_OR_MODULE")]
    pub from: Vec<String>,

    /// Seed from files changed since git BASE (e.g. origin/main)
    #[arg(long, value_name = "BASE", num_args = 0..=1, default_missing_value = "origin/main")]
    pub changed: Option<String>,

    /// Scan all active C/C++ sources under src/ and tests/
    #[arg(long)]
    pub all: bool,

    /// BFS neighbor hop depth across #include graph (0..=6)
    #[arg(long, default_value_t = 2, value_parser = value_parser!(u32).range(0..=6))]
    pub hops: u32,

    /// Exit with code 1 if any high-severity finding is reported
    #[arg(long)]
    pub strict: bool,
}

#[derive(Debug, Clone, Default, Args)]
#[command(group(
    ArgGroup::new("mode")
        .required(true)
        .args(["module", "cycles", "singletons", "scope_check"])
))]
pub struct GraphArgs {
    /// Module: legacy dir (xrSound), target module (audio), or CMake target
    pub module: Option<String>,

    /// Report dependency cycles in the CMake target_link_libraries graph
    #[arg(long)]
    pub cycles: bool,

    /// Per-module GEnv/Device/Engine/pInput/Console/g_pGameLevel refs in L0–L3
    #[arg(long)]
    pub singletons: bool,

    /// Check files changed since BASE (default origin/main) against forbidden paths
    #[arg(long, value_name = "BASE", num_args = 0..=1, default_missing_value = "origin/main")]
    pub scope_check: Option<String>,

    /// With --scope-check: allowed path prefix (repeatable); anything else fails
    #[arg(long, value_name = "PREFIX", requires = "scope_check")]
    pub allow: Vec<String>,
}

#[derive(Debug, Subcommand)]
pub enum Air15Command {
    /// Free disk space, ~/build/openxray size, game data presence, running engine processes
    Status,
    /// Clone or fast-forward ~/openxray on the Mac to a pushed branch (git, no rsync)
    Sync {
        /// Branch to check out (default: the current local branch)
        #[arg(long)]
        branch: Option<String>,
    },
    /// Configure + build on the Mac in the single build dir ~/build/openxray
    Build(Air15BuildArgs),
    /// Tail the newest OpenXRay runtime log on the Mac
    Logs {
        /// Number of trailing log lines to return
        #[arg(long, default_value_t = 80, value_parser = value_parser!(u32).range(1..=2000))]
        lines: u32,
    },
    /// Boot the 5 golden CoP scenes on the Mac and gate FPS, SSIM, logs, crashes
    Verify(Air15VerifyArgs),
}

#[derive(Debug, Clone, Args)]
pub struct Air15BuildArgs {
    /// macOS configure preset
    #[arg(long, default_value = DEFAULT_AIR15_PRESET)]
    pub preset: String,

    #[command(flatten)]
    pub opts: BuildOpts,
}

#[derive(Debug, Subcommand)]
pub enum HalCommand {
    /// Free disk, nproc, ~/build/openxray-* sizes, ccache size, running build/test processes
    Status,
    /// Clone or fast-forward ~/openxray on the runner to a pushed branch (git, no rsync)
    Sync {
        /// Branch to check out (default: the current local branch)
        #[arg(long)]
        branch: Option<String>,
    },
    /// Configure (when needed) + build in the per-preset dir ~/build/openxray-<preset>
    Build(HalBuildArgs),
    /// Run CTest in ~/build/openxray-<preset> on the runner
    Test(TestArgs),
    /// Run differential oracle probe on the runner (and optionally a Mac host)
    Diff(HalDiffArgs),
    /// Run Zaton QA scenarios (defaults to offscreen renderer_sdl_gpu + 290-shader SPIR-V corpus gate) on the runner
    Qa(HalQaArgs),
    /// Build `linux-fuzzer` and run libFuzzer parser targets on the runner
    Fuzz(HalFuzzArgs),
    /// Verify real CoP .xr archives via remote xrUnpack and local unpack-xr/pack-xr SHA-256 round-trip
    XrGolden(HalXrGoldenArgs),
    /// Boot golden scenes offscreen on hal9000 (Vulkan) and copy autotest.json + screenshots back
    Verify(HalVerifyArgs),
}

#[derive(Debug, Clone, Args)]
pub struct HalVerifyArgs {
    /// Linux configure preset whose xr_3da binary to run
    #[arg(long, value_name = "PRESET", default_value = DEFAULT_HAL_VERIFY_PRESET, value_parser = parse_hal_verify_preset)]
    pub preset: String,

    /// Renderer token to pass to xr_3da (`renderer_r3`, `renderer_sdl_gpu`)
    #[arg(long, value_name = "TOKEN", default_value = DEFAULT_RENDERER, value_parser = parse_verify_renderer)]
    pub renderer: String,

    /// Scene suite (`canonical` or `cross-backend`)
    #[arg(long, value_enum, default_value_t = VerifySuite::Canonical)]
    pub suite: VerifySuite,

    /// Video mode resolution `<W>x<H>` written into `user_golden.ltx`
    #[arg(long, value_name = "WxH", default_value = DEFAULT_RESOLUTION, value_parser = parse_resolution)]
    pub resolution: String,

    /// Only this golden scene (repeatable; default: all scenes in --suite)
    #[arg(long, value_name = "ID", value_parser = parse_verify_scene)]
    pub scene: Vec<String>,

    /// Read-only CoP install on the runner
    #[arg(long, value_name = "PATH", default_value = DEFAULT_QA_GAME_DIR, value_parser = parse_remote_dir)]
    pub game_dir: String,

    /// Staging directory on the runner for _appdata_ and symlinks
    #[arg(long, value_name = "PATH", default_value = DEFAULT_HAL_VERIFY_DIR, value_parser = parse_remote_dir)]
    pub golden_dir: String,

    /// Local directory for autotest.json + screenshots [default: .xr-dev-logs/hal-verify-<utc>/]
    #[arg(long, value_name = "PATH")]
    pub out_dir: Option<PathBuf>,

    /// Per-scene engine timeout in seconds
    #[arg(long, value_name = "SECS", default_value_t = 300, value_parser = value_parser!(u32).range(10..=600))]
    pub timeout: u32,

    /// Minimum average FPS per scene
    #[arg(long, value_name = "F64", default_value_t = 15.0, value_parser = parse_min_fps)]
    pub min_fps: f64,

    /// Run all requested verify scenes sequentially inside one xr_3da process
    #[arg(long, conflicts_with = "isolated_processes")]
    pub single_process: bool,

    /// Run each golden scene in an isolated xr_3da process (default)
    #[arg(long, conflicts_with = "single_process")]
    pub isolated_processes: bool,
}

#[derive(Debug, Clone, Args)]
pub struct HalXrGoldenArgs {
    /// Read-only CoP install on the runner
    #[arg(long, value_name = "PATH", default_value = DEFAULT_QA_GAME_DIR, value_parser = parse_remote_dir)]
    pub game_dir: String,

    /// Local JSON manifest of golden .xr SHA-256 digests
    #[arg(
        long,
        value_name = "FILE",
        default_value = "scripts/qa/xr_golden_sha256.json"
    )]
    pub manifest: PathBuf,
}

#[derive(Debug, Clone, Args)]
pub struct HalQaArgs {
    /// Linux configure preset whose xr_3da binary to run
    #[arg(long, value_name = "PRESET", default_value = DEFAULT_QA_PRESET, value_parser = parse_qa_preset)]
    pub preset: String,

    /// Renderer token (`renderer_null`, `renderer_r3`, `renderer_sdl_gpu`)
    #[arg(long, value_name = "TOKEN", default_value = DEFAULT_QA_RENDERER, value_parser = parse_qa_renderer)]
    pub renderer: String,

    /// QA scenario to execute (or 'all' to run each in an isolated xr_3da process)
    #[arg(long, value_name = "ID", default_value = "all", value_parser = parse_qa_scenario)]
    pub scenario: String,

    /// Read-only CoP install on the runner
    #[arg(long, value_name = "PATH", default_value = DEFAULT_QA_GAME_DIR, value_parser = parse_remote_dir)]
    pub game_dir: String,

    /// Per-scenario engine timeout in seconds
    #[arg(long, value_name = "SECS", default_value_t = DEFAULT_QA_TIMEOUT, value_parser = value_parser!(u32).range(10..=3600))]
    pub timeout: u32,
}

#[derive(Debug, Subcommand)]
pub enum PakCommand {
    /// Validate .ltx, .xml and .script files inside a gamedata directory
    Verify(PakVerifyArgs),
    /// Convert a binary .xr registry (gamemtl.xr, particles.xr, senvironment.xr) into editable TOML
    UnpackXr(PakUnpackXrArgs),
    /// Compile a TOML registry back into its exact binary .xr format
    PackXr(PakPackXrArgs),
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, clap::ValueEnum)]
pub enum XrKindArg {
    Auto,
    Gamemtl,
    Particles,
    Senvironment,
    Lanims,
}

#[derive(Debug, Clone, Args)]
pub struct PakUnpackXrArgs {
    /// Binary .xr file to unpack
    pub input: PathBuf,

    /// Output .toml path [default: <input>.toml]
    #[arg(long, short = 'o', value_name = "FILE")]
    pub output: Option<PathBuf>,

    /// Registry format override
    #[arg(long, value_enum, default_value_t = XrKindArg::Auto)]
    pub kind: XrKindArg,
}

#[derive(Debug, Clone, Args)]
pub struct PakPackXrArgs {
    /// Input .toml file produced by `xr-dev pak unpack-xr`
    pub input: PathBuf,

    /// Output .xr path [default: <input>.xr]
    #[arg(long, short = 'o', value_name = "FILE")]
    pub output: Option<PathBuf>,
}

#[derive(Debug, Clone, Args)]
pub struct PakVerifyArgs {
    /// Gamedata directory to validate
    pub dir: PathBuf,

    /// Require strict UTF-8 across all .ltx, .xml and .script files
    #[arg(long)]
    pub strict_utf8: bool,

    /// Fail on unresolved #include targets (by default recorded as diagnostics for overlay mods)
    #[arg(long)]
    pub strict_includes: bool,

    /// Optional JSON allowlist for frozen legacy content anomalies
    #[arg(long, value_name = "FILE")]
    pub allowlist: Option<PathBuf>,
}

#[derive(Debug, Clone, Args)]
pub struct DiffArgs {
    /// Reference configure preset
    #[arg(long, value_name = "PRESET", default_value = DEFAULT_REF_PRESET, value_parser = parse_preset_name)]
    pub ref_preset: String,

    /// Candidate configure preset
    #[arg(long, value_name = "PRESET", default_value = DEFAULT_CAND_PRESET, value_parser = parse_preset_name)]
    pub cand_preset: String,

    /// Maximum allowed absolute difference for floating-point values
    #[arg(long, value_name = "F64", default_value_t = DEFAULT_EPS, value_parser = parse_eps)]
    pub eps: f64,

    /// Deterministic PRNG seed passed to differential_oracle_probe
    #[arg(long, value_name = "U32", default_value_t = DEFAULT_SEED, value_parser = parse_seed)]
    pub seed: u32,
}

#[derive(Debug, Clone, Args)]
pub struct HalDiffArgs {
    /// Reference configure preset on hal
    #[arg(long, value_name = "PRESET", default_value = DEFAULT_REF_PRESET, value_parser = parse_preset_name)]
    pub ref_preset: String,

    /// Candidate configure preset on hal
    #[arg(long, value_name = "PRESET", default_value = DEFAULT_CAND_PRESET, value_parser = parse_preset_name)]
    pub cand_preset: String,

    /// Also compare hal reference preset against this Mac ssh host
    #[arg(long, value_name = "HOST", value_parser = parse_host)]
    pub with_mac: Option<String>,

    /// Maximum allowed absolute difference for floating-point values
    #[arg(long, value_name = "F64", default_value_t = DEFAULT_EPS, value_parser = parse_eps)]
    pub eps: f64,

    /// Deterministic PRNG seed passed to differential_oracle_probe
    #[arg(long, value_name = "U32", default_value_t = DEFAULT_SEED, value_parser = parse_seed)]
    pub seed: u32,
}

#[derive(Debug, Clone, Args)]
#[command(after_help = format!(
    "--jobs defaults to auto (dynamic node-ctl jobserver FIFO when Ninja >= 1.12, else {DEFAULT_HAL_JOBS} on the 12-thread runner)."
))]
pub struct HalBuildArgs {
    /// Linux configure preset
    #[arg(long, default_value = "linux-headless-debug")]
    pub preset: String,

    #[command(flatten)]
    pub opts: BuildOpts,
}

#[derive(Debug, Clone, Args)]
pub struct HalFuzzArgs {
    /// Fuzz target (`all`, `fuzz_inifile`, `fuzz_xml_encoding`, `fuzz_level_node`, or `fuzz_vfs_header`)
    #[arg(long, value_name = "TARGET", default_value = "all", value_parser = parse_fuzz_target)]
    pub target: String,

    /// Seconds to fuzz per target (1..=3600)
    #[arg(long, value_name = "SECS", default_value_t = 60, value_parser = value_parser!(u32).range(1..=3600))]
    pub seconds: u32,
}

/// `verify` options (shared by `xr-dev mac verify` and `xr-dev air15 verify`).
#[derive(Debug, Clone, Args)]
#[command(group(
    ArgGroup::new("compare_source")
        .args(["compare_dir", "compare_renderer"])
        .multiple(true)
))]
pub struct Air15VerifyArgs {
    /// Generate mode: new saves, reference screenshots and autotest.json in --golden-dir
    #[arg(long)]
    pub generate: bool,

    /// Scene suite (`canonical` or `cross-backend`)
    #[arg(long, value_enum, default_value_t = VerifySuite::Canonical)]
    pub suite: VerifySuite,

    /// Renderer token to pass to xr_3da (`renderer_r3`, `renderer_sdl_gpu`)
    #[arg(long, value_name = "TOKEN", default_value = DEFAULT_RENDERER, value_parser = parse_verify_renderer)]
    pub renderer: String,

    /// Reference renderer token for FLIP/SSIM and shader_census parity comparison
    #[arg(long, value_name = "TOKEN", value_parser = parse_verify_renderer)]
    pub compare_renderer: Option<String>,

    /// macOS configure preset whose xr_3da binary to run
    #[arg(long, value_name = "PRESET", default_value = VERIFY_PRESET, value_parser = parse_verify_preset)]
    pub preset: String,

    /// Video mode resolution `<W>x<H>` written into `user_golden.ltx`
    #[arg(long, value_name = "WxH", default_value = DEFAULT_RESOLUTION, value_parser = parse_resolution)]
    pub resolution: String,

    /// Only this golden scene (repeatable; default: all scenes in --suite)
    #[arg(long, value_name = "ID", value_parser = parse_verify_scene)]
    pub scene: Vec<String>,

    /// Frozen golden archive on the Mac
    #[arg(long, value_name = "PATH", default_value = DEFAULT_GOLDEN_DIR, value_parser = parse_remote_dir)]
    pub golden_dir: String,

    /// Read-only CoP install on the Mac
    #[arg(long, value_name = "PATH", default_value = DEFAULT_GAME_DIR, value_parser = parse_remote_dir)]
    pub game_dir: String,

    /// Local directory for autotest.json + screenshots [default: .xr-dev-logs/verify-<utc>/]
    #[arg(long, value_name = "PATH")]
    pub out_dir: Option<PathBuf>,

    /// Per-scene engine timeout in seconds (cold Debug GL shader build + new game on M1)
    #[arg(long, value_name = "SECS", default_value_t = 300, value_parser = value_parser!(u32).range(10..=600))]
    pub timeout: u32,

    /// Minimum average FPS per scene
    #[arg(long, value_name = "F64", default_value_t = 15.0, value_parser = parse_min_fps)]
    pub min_fps: f64,

    /// Minimum luminance SSIM against the reference [default: 0.85, or 0.98 with --compare-renderer]
    #[arg(long, value_name = "F64", value_parser = parse_min_ssim)]
    pub min_ssim: Option<f64>,

    /// Local reference screenshot directory for NVIDIA FLIP visual diffing
    #[arg(long, value_name = "PATH")]
    pub compare_dir: Option<PathBuf>,

    /// Maximum allowed mean FLIP error (0..=1; default 0.15 when --compare-dir or --compare-renderer is set)
    #[arg(
        long,
        value_name = "F64",
        requires = "compare_source",
        value_parser = parse_max_flip
    )]
    pub max_flip: Option<f64>,

    /// Disable Metal validation layer (MTL_DEBUG_LAYER=1, METAL_DEVICE_WRAPPER_TYPE=1)
    #[arg(long)]
    pub no_metal_validation: bool,

    /// Run all requested verify scenes sequentially inside one xr_3da process
    #[arg(
        long,
        conflicts_with_all = ["isolated_processes", "generate", "compare_renderer"]
    )]
    pub single_process: bool,

    /// Run each golden scene in an isolated xr_3da process (default)
    #[arg(long, conflicts_with = "single_process")]
    pub isolated_processes: bool,
}

#[cfg(test)]
mod tests {
    use super::*;
    use clap::CommandFactory;

    fn parse(args: &[&str]) -> Result<Cli, clap::Error> {
        Cli::try_parse_from(std::iter::once("xr-dev").chain(args.iter().copied()))
    }

    #[test]
    fn clap_definition_is_consistent() {
        Cli::command().debug_assert();
    }

    #[test]
    fn build_with_all_options() {
        let cli = parse(&[
            "build",
            "linux-headless-debug",
            "--target",
            "xrCore",
            "--jobs",
            "2",
            "--errors-only",
        ])
        .unwrap();
        assert!(!cli.json);
        let Command::Build(b) = cli.command else {
            panic!("expected build")
        };
        assert_eq!(b.preset, "linux-headless-debug");
        assert_eq!(b.opts.target.as_deref(), Some("xrCore"));
        assert_eq!(b.opts.jobs, Some(JobsArg::Fixed(2)));
        assert!(b.opts.errors_only);
    }

    #[test]
    fn build_defaults_and_json_after_subcommand() {
        let cli = parse(&["build", "linux-release", "--json"]).unwrap();
        assert!(cli.json);
        let Command::Build(b) = cli.command else {
            panic!("expected build")
        };
        assert_eq!(b.opts.jobs, None);
        assert_eq!(b.opts.target, None);
        assert!(!b.opts.errors_only);
    }

    #[test]
    fn json_before_subcommand() {
        assert!(parse(&["--json", "build", "x"]).unwrap().json);
    }

    #[test]
    fn build_requires_preset() {
        let err = parse(&["build"]).unwrap_err();
        assert_eq!(err.exit_code(), 2);
    }

    #[test]
    fn jobs_must_be_positive_or_auto() {
        assert!(parse(&["build", "p", "--jobs", "0"]).is_err());
        assert!(parse(&["build", "p", "--jobs", "65"]).is_err());
        assert!(parse(&["build", "p", "-j", "abc"]).is_err());
        assert_eq!(
            match parse(&["build", "p", "-j", "4"]).unwrap().command {
                Command::Build(b) => b.opts.jobs,
                _ => panic!("expected build"),
            },
            Some(JobsArg::Fixed(4))
        );
        assert_eq!(
            match parse(&["build", "p", "--jobs", "auto"]).unwrap().command {
                Command::Build(b) => b.opts.jobs,
                _ => panic!("expected build"),
            },
            Some(JobsArg::Auto)
        );
        assert_eq!(
            match parse(&["build", "p", "-j", "auto"]).unwrap().command {
                Command::Build(b) => b.opts.jobs,
                _ => panic!("expected build"),
            },
            Some(JobsArg::Auto)
        );
    }

    #[test]
    fn air15_subcommands() {
        let Command::Air15 {
            host,
            command: Air15Command::Status,
        } = parse(&["air15", "status"]).unwrap().command
        else {
            panic!("expected air15 status")
        };
        assert_eq!(host, "air15", "air15 keeps its own default host");
        assert!(matches!(
            parse(&["air15", "sync", "--json"]).unwrap().command,
            Command::Air15 {
                command: Air15Command::Sync { branch: None },
                ..
            }
        ));
        let Command::Air15 {
            command: Air15Command::Sync { branch },
            ..
        } = parse(&["air15", "sync", "--branch", "m0/04-x"])
            .unwrap()
            .command
        else {
            panic!("expected sync")
        };
        assert_eq!(branch.as_deref(), Some("m0/04-x"));
        let Command::Air15 {
            command: Air15Command::Logs { lines },
            ..
        } = parse(&["air15", "logs"]).unwrap().command
        else {
            panic!("expected logs")
        };
        assert_eq!(lines, 80);
        let Command::Air15 {
            command: Air15Command::Logs { lines },
            ..
        } = parse(&["air15", "logs", "--lines", "200"]).unwrap().command
        else {
            panic!("expected logs")
        };
        assert_eq!(lines, 200);
        assert!(parse(&["air15", "logs", "--lines", "0"]).is_err());
        assert!(parse(&["air15", "run-save", "1"]).is_err());
        assert!(parse(&["air15"]).is_err());
    }

    #[test]
    fn test_args() {
        let Command::Test(t) = parse(&["test", "xrCore"]).unwrap().command else {
            panic!("expected test")
        };
        assert_eq!(t.module.as_deref(), Some("xrCore"));
        assert!(!t.include_flaky && !t.no_symbolizer && t.preset.is_none());
        let Command::Test(t) = parse(&["test", "--asan", "--no-symbolizer", "--all"])
            .unwrap()
            .command
        else {
            panic!("expected test")
        };
        assert!(t.asan && t.no_symbolizer && t.all && t.module.is_none());
        let Command::Test(t) = parse(&[
            "test",
            "--preset",
            "linux-tsan",
            "--include-flaky",
            "xrCore",
        ])
        .unwrap()
        .command
        else {
            panic!("expected test")
        };
        assert_eq!(t.preset.as_deref(), Some("linux-tsan"));
        assert!(t.include_flaky);
        assert_eq!(t.module.as_deref(), Some("xrCore"));
        assert!(parse(&["test", "--asan", "--headless"]).is_err());
        assert!(parse(&["test", "--preset", "linux-tsan", "--asan"]).is_err());
        assert!(parse(&["test", "--preset", "linux-tsan", "--headless"]).is_err());
        assert_eq!(
            parse(&["test", "--preset", "../bad"])
                .unwrap_err()
                .exit_code(),
            2
        );
        assert!(parse(&["test", "core", "--all"]).is_err());
    }

    #[test]
    fn check_args() {
        let Command::Check(c) = parse(&["check", "--fix-format", "--base", "main"])
            .unwrap()
            .command
        else {
            panic!("expected check")
        };
        assert!(c.fix_format && !c.update_baseline && !c.staged && !c.allow_bulk_format);
        assert_eq!(c.base.as_deref(), Some("main"));
        assert!(c.paths.is_empty());

        let Command::Check(c) = parse(&[
            "check",
            "--fix-format",
            "--paths",
            "src/core/",
            "--paths",
            "src/vfs/",
            "--staged",
            "--allow-bulk-format",
        ])
        .unwrap()
        .command
        else {
            panic!("expected check")
        };
        assert!(c.fix_format && c.staged && c.allow_bulk_format);
        assert_eq!(c.paths, ["src/core/", "src/vfs/"]);
    }

    #[test]
    fn graph_modes_are_exclusive_and_required() {
        let g = |a: &[&str]| match parse(a).map(|c| c.command) {
            Ok(Command::Graph(g)) => Ok(g),
            Ok(_) => panic!("expected graph"),
            Err(e) => Err(e),
        };
        assert_eq!(
            g(&["graph", "xrSound"]).unwrap().module.as_deref(),
            Some("xrSound")
        );
        assert!(g(&["graph", "--cycles"]).unwrap().cycles);
        assert!(g(&["graph", "--singletons", "--json"]).unwrap().singletons);
        assert_eq!(
            g(&["graph", "--scope-check"])
                .unwrap()
                .scope_check
                .as_deref(),
            Some("origin/main")
        );
        let s = g(&[
            "graph",
            "--scope-check",
            "dev",
            "--allow",
            "src/audio/",
            "--allow",
            "docs/",
        ])
        .unwrap();
        assert_eq!(s.scope_check.as_deref(), Some("dev"));
        assert_eq!(s.allow, ["src/audio/", "docs/"]);
        assert!(g(&["graph"]).is_err());
        assert!(g(&["graph", "xrSound", "--cycles"]).is_err());
        assert!(g(&["graph", "--allow", "src/"]).is_err());
    }

    #[test]
    fn air15_build_defaults_to_macos_debug() {
        let Command::Air15 {
            command: Air15Command::Build(b),
            ..
        } = parse(&["air15", "build"]).unwrap().command
        else {
            panic!("expected air15 build")
        };
        assert_eq!(b.preset, DEFAULT_AIR15_PRESET);
        assert_eq!(b.opts.jobs, None);

        let Command::Air15 {
            command: Air15Command::Build(b),
            ..
        } = parse(&[
            "air15",
            "build",
            "--preset",
            "macos-arm64-release",
            "--target",
            "xr_3da",
            "-j",
            "6",
            "--errors-only",
        ])
        .unwrap()
        .command
        else {
            panic!("expected air15 build")
        };
        assert_eq!(b.preset, "macos-arm64-release");
        assert_eq!(b.opts.target.as_deref(), Some("xr_3da"));
        assert_eq!(b.opts.jobs, Some(JobsArg::Fixed(6)));
        assert!(b.opts.errors_only);

        let Command::Air15 {
            command: Air15Command::Build(b),
            ..
        } = parse(&["air15", "build", "--jobs", "auto"])
            .unwrap()
            .command
        else {
            panic!("expected air15 build")
        };
        assert_eq!(b.opts.jobs, Some(JobsArg::Auto));
    }

    #[test]
    fn mac_status_leaves_host_to_env_or_air13() {
        // `None` here: main resolves it via air15::mac_host (env, else air13).
        let Command::Mac {
            host,
            command: Air15Command::Status,
        } = parse(&["mac", "status"]).unwrap().command
        else {
            panic!("expected mac status")
        };
        assert_eq!(host, None);
        assert!(parse(&["mac"]).is_err(), "subcommand required");
    }

    #[test]
    fn mac_host_flag_targets_air15() {
        let Command::Mac {
            host,
            command: Air15Command::Build(b),
        } = parse(&["mac", "--host", "air15", "build"]).unwrap().command
        else {
            panic!("expected mac build")
        };
        assert_eq!(host.as_deref(), Some("air15"));
        assert_eq!(b.preset, DEFAULT_AIR15_PRESET);

        let Command::Air15 { host, .. } = parse(&["air15", "--host", "air13", "status"])
            .unwrap()
            .command
        else {
            panic!("expected air15 status")
        };
        assert_eq!(host, "air13", "explicit --host overrides the air15 default");
    }

    #[test]
    fn invalid_host_is_a_usage_error() {
        for args in [
            ["mac", "--host", "-oProxyCommand=x", "status"],
            ["mac", "--host=-oProxyCommand=x", "status", "--json"],
            ["mac", "--host", "../bad", "status"],
            ["air15", "--host", "../bad", "build"],
            ["air15", "--host=-p", "status", "--json"],
            ["mac", "--host", ".hidden", "logs"],
        ] {
            let err = parse(&args).unwrap_err();
            assert_eq!(err.exit_code(), 2, "{args:?}");
        }
        let msg = parse(&["mac", "--host", "../bad", "status"])
            .unwrap_err()
            .to_string();
        assert!(msg.contains("invalid host name '../bad'"), "{msg}");
    }

    fn verify_args(a: &[&str]) -> Result<(Option<String>, Air15VerifyArgs), clap::Error> {
        match parse(a)?.command {
            Command::Mac {
                host,
                command: Air15Command::Verify(v),
            } => Ok((host, v)),
            Command::Air15 {
                host,
                command: Air15Command::Verify(v),
            } => Ok((Some(host), v)),
            other => panic!("expected verify, got {other:?}"),
        }
    }

    #[test]
    fn verify_defaults() {
        let (host, v) = verify_args(&["mac", "verify"]).unwrap();
        assert_eq!(host, None);
        assert!(!v.generate);
        assert_eq!(v.renderer, DEFAULT_RENDERER);
        assert_eq!(v.compare_renderer, None);
        assert_eq!(v.preset, VERIFY_PRESET);
        assert_eq!(v.resolution, DEFAULT_RESOLUTION);
        assert!(v.scene.is_empty());
        assert_eq!(v.golden_dir, "$HOME/Games/STALKER-CoP-golden");
        assert_eq!(v.game_dir, "$HOME/Games/STALKER-CoP");
        assert_eq!(v.out_dir, None);
        assert_eq!(v.timeout, 300);
        assert_eq!(v.min_fps, 15.0);
        assert_eq!(v.min_ssim, None);
        assert_eq!(v.compare_dir, None);
        assert_eq!(v.max_flip, None);
        assert!(!v.no_metal_validation);
        assert!(!v.single_process);
        assert!(!v.isolated_processes);
        let (host, _) = verify_args(&["air15", "verify", "--json"]).unwrap();
        assert_eq!(host.as_deref(), Some("air15"));
    }

    #[test]
    fn verify_all_options() {
        let (host, v) = verify_args(&[
            "mac",
            "--host",
            "air15",
            "verify",
            "--generate",
            "--renderer",
            "renderer_sdl_gpu",
            "--compare-renderer",
            "renderer_r3",
            "--preset",
            "macos-arm64-release",
            "--resolution",
            "1920x1080",
            "--scene",
            "golden_01_zaton_day",
            "--scene=golden_05_ui_pda",
            "--golden-dir",
            "~/g",
            "--game-dir",
            "/Volumes/CoP",
            "--out-dir",
            "/tmp/out",
            "--timeout",
            "600",
            "--min-fps",
            "20.5",
            "--min-ssim",
            "1",
            "--compare-dir",
            "/tmp/ref",
            "--max-flip",
            "0.1",
            "--no-metal-validation",
            "--isolated-processes",
        ])
        .unwrap();
        assert_eq!(host.as_deref(), Some("air15"));
        assert!(v.generate);
        assert!(v.no_metal_validation);
        assert!(!v.single_process);
        assert!(v.isolated_processes);
        assert_eq!(v.renderer, "renderer_sdl_gpu");
        assert_eq!(v.compare_renderer.as_deref(), Some("renderer_r3"));
        assert_eq!(v.preset, "macos-arm64-release");
        assert_eq!(v.resolution, "1920x1080");
        assert_eq!(v.scene, ["golden_01_zaton_day", "golden_05_ui_pda"]);
        assert_eq!(v.golden_dir, "~/g");
        assert_eq!(v.game_dir, "/Volumes/CoP");
        assert_eq!(v.out_dir, Some(PathBuf::from("/tmp/out")));
        assert_eq!(v.timeout, 600);
        assert_eq!(v.min_fps, 20.5);
        assert_eq!(v.min_ssim, Some(1.0));
        assert_eq!(v.compare_dir, Some(PathBuf::from("/tmp/ref")));
        assert_eq!(v.max_flip, Some(0.1));
    }

    #[test]
    fn verify_rejects_bad_values_with_exit_2() {
        for a in [
            &["mac", "verify", "--scene", "golden_06_nope"][..],
            &["mac", "verify", "--scene", "golden_01_zaton_day;id"],
            &["mac", "verify", "--scene", "-x"],
            &["mac", "verify", "--timeout", "9"],
            &["mac", "verify", "--timeout", "601"],
            &["mac", "verify", "--min-fps", "-1"],
            &["mac", "verify", "--min-fps", "NaN"],
            &["mac", "verify", "--min-fps", "inf"],
            &["mac", "verify", "--min-ssim", "1.01"],
            &["mac", "verify", "--min-ssim", "x"],
            &["mac", "verify", "--renderer", "renderer_null"],
            &["mac", "verify", "--renderer", "evil;id"],
            &["mac", "verify", "--compare-renderer", "renderer_null"],
            &["mac", "verify", "--compare-renderer", "bad"],
            &["mac", "verify", "--preset", "linux-release"],
            &["mac", "verify", "--preset", "macos-unknown"],
            &["mac", "verify", "--resolution", "1280"],
            &["mac", "verify", "--resolution", "0x0"],
            &["mac", "verify", "--resolution", "100x100"],
            &["mac", "verify", "--resolution", "9999x9999"],
            &["mac", "verify", "--resolution", "1280x720;id"],
            &["mac", "verify", "--max-flip", "0.1"],
            &[
                "mac",
                "verify",
                "--compare-dir",
                "/tmp",
                "--max-flip",
                "-0.1",
            ],
            &[
                "mac",
                "verify",
                "--compare-dir",
                "/tmp",
                "--max-flip",
                "1.01",
            ],
            &[
                "mac",
                "verify",
                "--compare-dir",
                "/tmp",
                "--max-flip",
                "NaN",
            ],
            &["mac", "verify", "--golden-dir", "$HOME/../etc"],
            &["mac", "verify", "--golden-dir", "relative"],
            &["air15", "verify", "--game-dir", "/a b"],
            &["air15", "verify", "--game-dir", "/a\nb"],
            &["air15", "verify", "--generate=yes"],
        ] {
            let err = verify_args(a).unwrap_err();
            assert_eq!(err.exit_code(), 2, "{a:?}");
        }
        let msg = verify_args(&["mac", "verify", "--scene", "x"])
            .unwrap_err()
            .to_string();
        assert!(msg.contains("unknown golden scene 'x'"), "{msg}");

        let (_, sp) = verify_args(&["mac", "verify", "--single-process"]).unwrap();
        assert!(sp.single_process);
        assert!(!sp.isolated_processes);

        for conflict in [
            &["mac", "verify", "--single-process", "--isolated-processes"][..],
            &["mac", "verify", "--single-process", "--generate"][..],
            &[
                "mac",
                "verify",
                "--single-process",
                "--compare-renderer",
                "renderer_r3",
            ][..],
        ] {
            let err = verify_args(conflict).unwrap_err();
            assert_eq!(err.exit_code(), 2, "{conflict:?}");
        }
    }

    fn hal(a: &[&str]) -> Result<(Option<String>, HalCommand), clap::Error> {
        match parse(a)?.command {
            Command::Hal { host, command } => Ok((host, command)),
            other => panic!("expected hal, got {other:?}"),
        }
    }

    #[test]
    fn hal_status_and_sync() {
        let (host, cmd) = hal(&["hal", "status"]).unwrap();
        assert_eq!(host, None, "main resolves it via hal::hal_host");
        assert!(matches!(cmd, HalCommand::Status));
        let (host, cmd) = hal(&["hal", "--host", "hal9000", "sync", "--json"]).unwrap();
        assert_eq!(host.as_deref(), Some("hal9000"));
        assert!(matches!(cmd, HalCommand::Sync { branch: None }));
        let (_, cmd) = hal(&["hal", "sync", "--branch", "m1/10-x"]).unwrap();
        let HalCommand::Sync { branch } = cmd else {
            panic!("expected sync")
        };
        assert_eq!(branch.as_deref(), Some("m1/10-x"));
        assert!(parse(&["hal"]).is_err(), "subcommand required");
        assert!(parse(&["hal", "logs"]).is_err(), "no logs on hal");
        assert!(parse(&["hal", "unknown-cmd"]).is_err());
    }

    #[test]
    fn hal_build_defaults_and_overrides() {
        let (_, cmd) = hal(&["hal", "build"]).unwrap();
        let HalCommand::Build(b) = cmd else {
            panic!("expected hal build")
        };
        assert_eq!(b.preset, "linux-headless-debug");
        assert_eq!(b.opts.jobs, None, "hal::run applies DEFAULT_HAL_JOBS");
        assert_eq!(b.opts.target, None);
        assert!(!b.opts.errors_only);

        let (_, cmd) = hal(&[
            "hal",
            "build",
            "--preset",
            "linux-asan-ubsan",
            "--target",
            "xrCore",
            "--jobs",
            "4",
            "--errors-only",
        ])
        .unwrap();
        let HalBuildArgs { preset, opts } = match cmd {
            HalCommand::Build(b) => b,
            _ => panic!("expected hal build"),
        };
        assert_eq!(preset, "linux-asan-ubsan");
        assert_eq!(opts.target.as_deref(), Some("xrCore"));
        assert_eq!(opts.jobs, Some(JobsArg::Fixed(4)));
        assert!(opts.errors_only);
        assert!(parse(&["hal", "build", "--jobs", "0"]).is_err());
        assert!(matches!(
            hal(&["hal", "build", "--jobs", "auto"]).unwrap().1,
            HalCommand::Build(HalBuildArgs {
                opts: BuildOpts {
                    jobs: Some(JobsArg::Auto),
                    ..
                },
                ..
            })
        ));
        assert!(
            parse(&["hal", "build", "linux-release"]).is_err(),
            "--preset only"
        );
    }

    #[test]
    fn hal_test_args() {
        let t = |a: &[&str]| match hal(a) {
            Ok((host, HalCommand::Test(t))) => Ok((host, t)),
            Ok((_, other)) => panic!("expected hal test, got {other:?}"),
            Err(e) => Err(e),
        };
        let (host, a) = t(&["hal", "test"]).unwrap();
        assert_eq!(host, None);
        assert!(!a.asan && !a.headless && !a.all && a.module.is_none());
        let (_, a) = t(&["hal", "test", "--asan", "--all"]).unwrap();
        assert!(a.asan && a.all && a.module.is_none());
        let (_, a) = t(&["hal", "test", "--headless", "core_utf8"]).unwrap();
        assert!(a.headless);
        assert_eq!(a.module.as_deref(), Some("core_utf8"));
        let (host, a) = t(&["hal", "--host", "hal9000", "test", "xrCore", "--json"]).unwrap();
        assert_eq!(host.as_deref(), Some("hal9000"));
        assert_eq!(a.module.as_deref(), Some("xrCore"));
        let (_, a) = t(&[
            "hal",
            "test",
            "--preset",
            "linux-ubsan-opt",
            "--include-flaky",
            "--all",
        ])
        .unwrap();
        assert_eq!(a.preset.as_deref(), Some("linux-ubsan-opt"));
        assert!(a.include_flaky);
        assert!(a.all);
        assert!(t(&["hal", "test", "--asan", "--headless"]).is_err());
        assert!(t(&["hal", "test", "--preset", "linux-tsan", "--asan"]).is_err());
        assert!(t(&["hal", "test", "--preset", "linux-tsan", "--headless"]).is_err());
        assert!(t(&["hal", "test", "--preset", "bad;cmd"]).is_err());
        assert!(t(&["hal", "test", "core", "--all"]).is_err());
    }

    #[test]
    fn hal_invalid_host_is_a_usage_error() {
        for args in [
            &["hal", "--host", "-oProxyCommand=x", "status"][..],
            &["hal", "--host=-p", "build", "--json"],
            &["hal", "--host", "../bad", "test"],
            &["hal", "--host", ".hidden", "sync"],
            &["hal", "--host", "a b", "status"],
        ] {
            let err = parse(args).unwrap_err();
            assert_eq!(err.exit_code(), 2, "{args:?}");
        }
        let msg = parse(&["hal", "--host", "../bad", "status"])
            .unwrap_err()
            .to_string();
        assert!(msg.contains("invalid host name '../bad'"), "{msg}");
    }

    #[test]
    fn diff_and_hal_diff_defaults_and_overrides() {
        let Command::Diff(d) = parse(&["diff"]).unwrap().command else {
            panic!("expected diff")
        };
        assert_eq!(d.ref_preset, DEFAULT_REF_PRESET);
        assert_eq!(d.cand_preset, DEFAULT_CAND_PRESET);
        assert_eq!(d.eps, DEFAULT_EPS);
        assert_eq!(d.seed, DEFAULT_SEED);

        let Command::Diff(d) = parse(&[
            "diff",
            "--ref-preset",
            "linux-asan-ubsan",
            "--cand-preset",
            "linux-ubsan-opt",
            "--eps",
            "0.001",
            "--seed",
            "0x1234",
        ])
        .unwrap()
        .command
        else {
            panic!("expected diff")
        };
        assert_eq!(d.ref_preset, "linux-asan-ubsan");
        assert_eq!(d.cand_preset, "linux-ubsan-opt");
        assert_eq!(d.eps, 0.001);
        assert_eq!(d.seed, 0x1234);

        let (_, cmd) = hal(&["hal", "diff"]).unwrap();
        let HalCommand::Diff(hd) = cmd else {
            panic!("expected hal diff")
        };
        assert_eq!(hd.ref_preset, DEFAULT_REF_PRESET);
        assert_eq!(hd.cand_preset, DEFAULT_CAND_PRESET);
        assert_eq!(hd.with_mac, None);
        assert_eq!(hd.eps, DEFAULT_EPS);
        assert_eq!(hd.seed, DEFAULT_SEED);

        let (_, cmd) = hal(&[
            "hal",
            "diff",
            "--with-mac",
            "air13",
            "--eps",
            "0",
            "--seed",
            "42",
        ])
        .unwrap();
        let HalCommand::Diff(hd) = cmd else {
            panic!("expected hal diff")
        };
        assert_eq!(hd.with_mac.as_deref(), Some("air13"));
        assert_eq!(hd.eps, 0.0);
        assert_eq!(hd.seed, 42);

        for bad in [
            &["diff", "--eps", "-0.1"][..],
            &["diff", "--eps", "NaN"],
            &["diff", "--eps", "inf"],
            &["diff", "--ref-preset", "../bad"],
            &["diff", "--cand-preset", "a;b"],
            &["diff", "--seed", "not-a-num"],
            &["hal", "diff", "--with-mac", "-oProxyCommand=x"],
            &["hal", "diff", "--with-mac", "../bad"],
            &["hal", "diff", "--eps", "-1"],
        ] {
            let err = parse(bad).unwrap_err();
            assert_eq!(err.exit_code(), 2, "{bad:?}");
        }
    }

    #[test]
    fn pak_verify_args() {
        let Command::Pak {
            command: PakCommand::Verify(v),
        } = parse(&["pak", "verify", "res/gamedata"]).unwrap().command
        else {
            panic!("expected pak verify")
        };
        assert_eq!(v.dir, PathBuf::from("res/gamedata"));
        assert!(!v.strict_utf8);
        assert!(!v.strict_includes);
        assert_eq!(v.allowlist, None);

        let Command::Pak {
            command: PakCommand::Verify(v),
        } = parse(&[
            "pak",
            "verify",
            "mods/cop-directors-cut/gamedata",
            "--strict-utf8",
            "--strict-includes",
            "--allowlist",
            "scripts/qa/pak_legacy_allowlist.json",
        ])
        .unwrap()
        .command
        else {
            panic!("expected pak verify")
        };
        assert!(v.strict_utf8);
        assert!(v.strict_includes);
        assert_eq!(
            v.allowlist,
            Some(PathBuf::from("scripts/qa/pak_legacy_allowlist.json"))
        );

        assert_eq!(parse(&["pak"]).unwrap_err().exit_code(), 2);
        assert_eq!(parse(&["pak", "verify"]).unwrap_err().exit_code(), 2);
    }

    #[test]
    fn hal_qa_args() {
        let (_, cmd) = hal(&["hal", "qa"]).unwrap();
        let HalCommand::Qa(q) = cmd else {
            panic!("expected hal qa")
        };
        assert_eq!(q.preset, "linux-asan-ubsan");
        assert_eq!(q.renderer, "renderer_sdl_gpu");
        assert_eq!(q.scenario, "all");
        assert_eq!(q.game_dir, "$HOME/Games/STALKER-CoP");
        assert_eq!(q.timeout, 180);

        let (_, cmd) = hal(&["hal", "qa", "--renderer", "renderer_null"]).unwrap();
        let HalCommand::Qa(q) = cmd else {
            panic!("expected hal qa")
        };
        assert_eq!(q.renderer, "renderer_null");

        let (_, cmd) = hal(&["hal", "qa", "--renderer", "renderer_r3"]).unwrap();
        let HalCommand::Qa(q) = cmd else {
            panic!("expected hal qa")
        };
        assert_eq!(q.renderer, "renderer_r3");

        let (_, cmd) = hal(&[
            "hal",
            "qa",
            "--preset",
            "linux-release",
            "--scenario",
            "weapon_fire_cdb",
            "--game-dir",
            "/srv/cop",
            "--timeout",
            "120",
        ])
        .unwrap();
        let HalCommand::Qa(q) = cmd else {
            panic!("expected hal qa")
        };
        assert_eq!(q.preset, "linux-release");
        assert_eq!(q.scenario, "weapon_fire_cdb");
        assert_eq!(q.game_dir, "/srv/cop");
        assert_eq!(q.timeout, 120);

        let (_, cmd) = hal(&[
            "hal",
            "qa",
            "--renderer",
            "renderer_sdl_gpu",
            "--scenario",
            "skadovsk_door",
        ])
        .unwrap();
        let HalCommand::Qa(q) = cmd else {
            panic!("expected hal qa")
        };
        assert_eq!(q.renderer, "renderer_sdl_gpu");
        assert_eq!(q.scenario, "skadovsk_door");

        let (_, cmd) = hal(&[
            "hal",
            "qa",
            "--scenario",
            "level_transitions",
            "--timeout",
            "1200",
        ])
        .unwrap();
        let HalCommand::Qa(q) = cmd else {
            panic!("expected hal qa")
        };
        assert_eq!(q.scenario, "level_transitions");
        assert_eq!(q.timeout, 1200);

        let (_, cmd) = hal(&[
            "hal",
            "qa",
            "--preset",
            "linux-tsan",
            "--scenario",
            "soak_stability",
            "--timeout",
            "3600",
        ])
        .unwrap();
        let HalCommand::Qa(q) = cmd else {
            panic!("expected hal qa")
        };
        assert_eq!(q.preset, "linux-tsan");
        assert_eq!(q.scenario, "soak_stability");
        assert_eq!(q.timeout, 3600);

        // --compare-renderer satisfies --max-flip requirement without --compare-dir.
        let (_, v) = verify_args(&[
            "mac",
            "verify",
            "--renderer",
            "renderer_sdl_gpu",
            "--compare-renderer",
            "renderer_r3",
            "--preset",
            "macos-arm64-tracy",
            "--resolution",
            "1920x1080",
            "--max-flip",
            "0.12",
        ])
        .unwrap();
        assert_eq!(v.renderer, "renderer_sdl_gpu");
        assert_eq!(v.compare_renderer.as_deref(), Some("renderer_r3"));
        assert_eq!(v.preset, "macos-arm64-tracy");
        assert_eq!(v.resolution, "1920x1080");
        assert_eq!(v.max_flip, Some(0.12));

        for bad in [
            &["hal", "qa", "--preset", "linux-headless-debug"][..],
            &["hal", "qa", "--renderer", "renderer_unknown"][..],
            &["hal", "qa", "--renderer", "evil;id"][..],
            &["hal", "qa", "--scenario", "unknown"][..],
            &["hal", "qa", "--timeout", "9"][..],
            &["hal", "qa", "--timeout", "3601"][..],
            &["hal", "qa", "--game-dir", "relative"][..],
        ] {
            let err = parse(bad).unwrap_err();
            assert_eq!(err.exit_code(), 2, "{bad:?}");
        }
    }

    #[test]
    fn hal_fuzz_defaults_and_validation() {
        let (_, cmd) = hal(&["hal", "fuzz"]).unwrap();
        let HalCommand::Fuzz(f) = cmd else {
            panic!("expected hal fuzz")
        };
        assert_eq!(f.target, "all");
        assert_eq!(f.seconds, 60);

        let (_, cmd) =
            hal(&["hal", "fuzz", "--target", "fuzz_inifile", "--seconds", "45"]).unwrap();
        let HalCommand::Fuzz(f) = cmd else {
            panic!("expected hal fuzz")
        };
        assert_eq!(f.target, "fuzz_inifile");
        assert_eq!(f.seconds, 45);

        for bad in [
            &["hal", "fuzz", "--target", "fuzz_unknown"][..],
            &["hal", "fuzz", "--seconds", "0"],
            &["hal", "fuzz", "--seconds", "3601"],
        ] {
            let err = parse(bad).unwrap_err();
            assert_eq!(err.exit_code(), 2, "{bad:?}");
        }
    }

    #[test]
    fn pak_xr_subcommands_parse() {
        let Command::Pak {
            command: PakCommand::UnpackXr(u),
        } = parse(&[
            "pak",
            "unpack-xr",
            "gamemtl.xr",
            "-o",
            "gamemtl.toml",
            "--kind",
            "gamemtl",
        ])
        .unwrap()
        .command
        else {
            panic!("expected pak unpack-xr")
        };
        assert_eq!(u.input, PathBuf::from("gamemtl.xr"));
        assert_eq!(u.output, Some(PathBuf::from("gamemtl.toml")));
        assert_eq!(u.kind, XrKindArg::Gamemtl);

        let Command::Pak {
            command: PakCommand::PackXr(p),
        } = parse(&["pak", "pack-xr", "gamemtl.toml", "-o", "out.xr"])
            .unwrap()
            .command
        else {
            panic!("expected pak pack-xr")
        };
        assert_eq!(p.input, PathBuf::from("gamemtl.toml"));
        assert_eq!(p.output, Some(PathBuf::from("out.xr")));
    }

    #[test]
    fn hal_xr_golden_defaults_and_validation() {
        let (_, cmd) = hal(&["hal", "xr-golden"]).unwrap();
        let HalCommand::XrGolden(g) = cmd else {
            panic!("expected hal xr-golden")
        };
        assert_eq!(g.game_dir, "$HOME/Games/STALKER-CoP");
        assert_eq!(
            g.manifest,
            PathBuf::from("scripts/qa/xr_golden_sha256.json")
        );

        let (_, cmd) = hal(&[
            "hal",
            "xr-golden",
            "--game-dir",
            "/srv/cop",
            "--manifest",
            "/tmp/m.json",
        ])
        .unwrap();
        let HalCommand::XrGolden(g) = cmd else {
            panic!("expected hal xr-golden")
        };
        assert_eq!(g.game_dir, "/srv/cop");
        assert_eq!(g.manifest, PathBuf::from("/tmp/m.json"));
        assert_eq!(
            parse(&["hal", "xr-golden", "--game-dir", "relative"])
                .unwrap_err()
                .exit_code(),
            2
        );
    }

    #[test]
    fn hal_verify_and_suite_options() {
        let (_, cmd) = hal(&["hal", "verify"]).unwrap();
        let HalCommand::Verify(v) = cmd else {
            panic!("expected hal verify")
        };
        assert_eq!(v.preset, DEFAULT_HAL_VERIFY_PRESET);
        assert_eq!(v.renderer, DEFAULT_RENDERER);
        assert_eq!(v.suite, VerifySuite::Canonical);
        assert_eq!(v.resolution, DEFAULT_RESOLUTION);
        assert!(v.scene.is_empty());
        assert_eq!(v.game_dir, DEFAULT_QA_GAME_DIR);
        assert_eq!(v.golden_dir, DEFAULT_HAL_VERIFY_DIR);
        assert_eq!(v.out_dir, None);
        assert_eq!(v.timeout, 300);
        assert_eq!(v.min_fps, 15.0);
        assert!(!v.single_process);

        let (_, cmd) = hal(&[
            "hal",
            "verify",
            "--preset",
            "linux-release",
            "--renderer",
            "renderer_sdl_gpu",
            "--suite",
            "cross-backend",
            "--scene",
            "golden_06_main_menu",
            "--scene",
            "golden_08_jupiter_day",
            "--out-dir",
            "/tmp/hal-shots",
            "--single-process",
        ])
        .unwrap();
        let HalCommand::Verify(v) = cmd else {
            panic!("expected hal verify")
        };
        assert_eq!(v.suite, VerifySuite::CrossBackend);
        assert_eq!(v.scene, ["golden_06_main_menu", "golden_08_jupiter_day"]);
        assert_eq!(v.out_dir, Some(PathBuf::from("/tmp/hal-shots")));
        assert!(v.single_process);

        let (_, mac_v) = verify_args(&[
            "mac",
            "verify",
            "--suite",
            "cross-backend",
            "--compare-dir",
            "/tmp/hal-shots",
            "--scene",
            "golden_07_hud_ammo",
        ])
        .unwrap();
        assert_eq!(mac_v.suite, VerifySuite::CrossBackend);
        assert_eq!(mac_v.scene, ["golden_07_hud_ammo"]);

        for bad in [
            &["hal", "verify", "--preset", "macos-arm64-debug"][..],
            &["hal", "verify", "--suite", "bogus"][..],
            &["hal", "verify", "--single-process", "--isolated-processes"][..],
            &["hal", "verify", "--scene", "golden_06_nope"][..],
        ] {
            assert_eq!(parse(bad).unwrap_err().exit_code(), 2, "{bad:?}");
        }
    }
}
