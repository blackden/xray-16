//! Command-line surface of `xr-dev` (clap derive).

use clap::{ArgGroup, Args, Parser, Subcommand, value_parser};

use crate::air15::{DEFAULT_MAC_HOST, HOST as DEFAULT_AIR15_HOST, MAC_HOST_ENV};
use crate::util::is_safe_host;

/// Preset used by `xr-dev air15 build` / `xr-dev mac build` when `--preset` is omitted.
pub const DEFAULT_AIR15_PRESET: &str = "macos-arm64-debug";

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

#[derive(Debug, Parser)]
#[command(
    name = "xr-dev",
    version,
    about = "OpenXRay developer rails: bounded, deterministic build, test, check, graph and Mac (air15/mac) commands",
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

    /// Parallel jobs (`cmake --build --parallel N`). Omitted: CMake/Ninja default
    /// or CMAKE_BUILD_PARALLEL_LEVEL. Use 2 on forge with parallel worktrees.
    #[arg(long, short = 'j', value_name = "N", value_parser = value_parser!(u32).range(1..=64))]
    pub jobs: Option<u32>,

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
}

#[derive(Debug, Clone, Args)]
pub struct Air15BuildArgs {
    /// macOS configure preset
    #[arg(long, default_value = DEFAULT_AIR15_PRESET)]
    pub preset: String,

    #[command(flatten)]
    pub opts: BuildOpts,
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
        assert_eq!(b.opts.jobs, Some(2));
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
    fn jobs_must_be_positive() {
        assert!(parse(&["build", "p", "--jobs", "0"]).is_err());
        assert!(parse(&["build", "p", "-j", "abc"]).is_err());
        assert!(parse(&["build", "p", "-j", "4"]).is_ok());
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
        let Command::Test(t) = parse(&["test", "--asan", "--all"]).unwrap().command else {
            panic!("expected test")
        };
        assert!(t.asan && t.all && t.module.is_none());
        assert!(parse(&["test", "--asan", "--headless"]).is_err());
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
        assert!(c.fix_format && !c.update_baseline);
        assert_eq!(c.base.as_deref(), Some("main"));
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
        assert_eq!(b.opts.jobs, Some(6));
        assert!(b.opts.errors_only);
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
}
