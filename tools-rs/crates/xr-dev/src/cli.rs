//! Command-line surface of `xr-dev` (clap derive).

use clap::{Args, Parser, Subcommand, value_parser};

/// Preset used by `xr-dev air15 build` when `--preset` is omitted.
pub const DEFAULT_AIR15_PRESET: &str = "macos-arm64-debug";

#[derive(Debug, Parser)]
#[command(
    name = "xr-dev",
    version,
    about = "OpenXRay developer rails: bounded, deterministic build and air15 commands",
    after_help = "Exit codes: 0 success, 1 build/command failure, 2 usage/preset/policy error.\n\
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
    /// macOS test machine bridge over ssh (Owner & Tech Lead only)
    Air15 {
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

#[derive(Debug, Subcommand)]
pub enum Air15Command {
    /// Free disk space, ~/build/openxray size, game data presence, running engine processes
    Status,
    /// rsync the repo root to air15:~/openxray/ (with --delete)
    Sync,
    /// Configure + build on air15 in the single build dir ~/build/openxray
    Build(Air15BuildArgs),
    /// Tail the newest OpenXRay runtime log on air15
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
        assert!(matches!(
            parse(&["air15", "status"]).unwrap().command,
            Command::Air15 {
                command: Air15Command::Status
            }
        ));
        assert!(matches!(
            parse(&["air15", "sync", "--json"]).unwrap().command,
            Command::Air15 {
                command: Air15Command::Sync
            }
        ));
        let Command::Air15 {
            command: Air15Command::Logs { lines },
        } = parse(&["air15", "logs"]).unwrap().command
        else {
            panic!("expected logs")
        };
        assert_eq!(lines, 80);
        let Command::Air15 {
            command: Air15Command::Logs { lines },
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
    fn air15_build_defaults_to_macos_debug() {
        let Command::Air15 {
            command: Air15Command::Build(b),
        } = parse(&["air15", "build"]).unwrap().command
        else {
            panic!("expected air15 build")
        };
        assert_eq!(b.preset, DEFAULT_AIR15_PRESET);
        assert_eq!(b.opts.jobs, None);

        let Command::Air15 {
            command: Air15Command::Build(b),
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
}
