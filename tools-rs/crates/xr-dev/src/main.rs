//! `xr-dev`: narrow, deterministic rails for building, testing and checking
//! OpenXRay (see TOOLING.md).
//!
//! Exit codes: 0 success, 1 build/test/check failure or violation,
//! 2 usage/preset/policy error.

mod air15;
mod atlas;
mod audit;
mod build;
mod check;
mod cli;
mod cmake;
mod ctest;
mod diag;
mod diff;
mod fuzz;
mod git;
mod graph;
mod hal;
mod layers;
mod pak;
mod presets;
mod qa;
mod ratchet;
mod report;
mod runner;
mod scan;
mod util;
mod verify;
mod xr_formats;

use std::process::ExitCode;
use std::time::Instant;

use clap::Parser;

use crate::cli::{Cli, Command};
use crate::report::{EXIT_USAGE, Report};

fn process_env(key: &str) -> Option<String> {
    std::env::var(key).ok()
}

fn main() -> ExitCode {
    let args: Vec<std::ffi::OsString> = std::env::args_os().collect();
    let wants_json = args.iter().any(|a| a == "--json");
    let cli = match Cli::try_parse_from(&args) {
        Ok(cli) => cli,
        // --help / --version print normally; usage errors stay JSON under --json.
        Err(e) if wants_json && e.use_stderr() => {
            let msg = e.render().to_string();
            let first = msg.lines().next().unwrap_or("usage error");
            let r = Report::usage("usage", first.trim_start_matches("error: "));
            println!("{}", r.to_json());
            return ExitCode::from(EXIT_USAGE as u8);
        }
        Err(e) => e.exit(),
    };

    let start = Instant::now();
    let mut report = match std::env::current_dir() {
        Err(e) => Report::usage("xr-dev", format!("cannot read current directory: {e}")),
        Ok(cwd) => match &cli.command {
            Command::Build(args) => build::run(&cwd, args, &process_env),
            Command::Test(args) => ctest::run(&cwd, args, &process_env),
            Command::Check(args) => check::run(&cwd, args),
            Command::Graph(args) => graph::run(&cwd, args),
            Command::Diff(args) => diff::run(&cwd, args, &process_env),
            Command::Pak { command } => pak::run(&cwd, command),
            Command::Atlas(args) => atlas::run(&cwd, args),
            Command::Audit(args) => audit::run(&cwd, args),
            Command::Air15 { host, command } => air15::run(&cwd, host, command, &process_env),
            Command::Mac { host, command } => {
                let host = air15::mac_host(host.as_deref(), &process_env);
                air15::run(&cwd, &host, command, &process_env)
            }
            Command::Hal { host, command } => {
                let host = hal::hal_host(host.as_deref(), &process_env);
                hal::run(&cwd, &host, command, &process_env)
            }
        },
    };
    report.duration_ms = u64::try_from(start.elapsed().as_millis()).unwrap_or(u64::MAX);

    if cli.json {
        println!("{}", report.to_json());
    } else {
        print!("{}", report.to_human());
    }
    ExitCode::from(u8::try_from(report.exit_code).unwrap_or(1))
}
