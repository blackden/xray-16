//! `xr-dev check`: the unified quality gate — 4-metric ratchet against
//! `tools/ratchet_baseline.json`, `.clang-format` on changed files, and the
//! documentation budget (WORKFLOW.md §6).
//!
//! Exit: 0 all pass; 1 ratchet regression, format or doc-budget failure;
//! 2 baseline missing/invalid, unknown `--base`, `clang-format` missing, or
//! (with `CI` set) no base to diff the format check against.

use std::io;
use std::path::Path;

use serde_json::{Map, Value};

use crate::atlas;
use crate::cli::CheckArgs;
use crate::git;
use crate::ratchet::{self, BASELINE_FILE};
use crate::report::{EXIT_FAILURE, EXIT_USAGE, Report};
use crate::runner::{LogSession, child_lines};
use crate::scan::{self, FORMAT_EXTS};
use crate::util::find_repo_root;

pub const DOC_LINE_LIMIT: usize = 150;
/// Paths that must never exist in the repo (WORKFLOW.md §6.2).
pub const FORBIDDEN_PATHS: [&str; 2] = ["notes", ".claude/agents"];
/// Default bases for the format check, first existing wins.
pub const DEFAULT_BASES: [&str; 2] = ["origin/main", "HEAD~1"];
/// Safety ceiling on un-scoped `xr-dev check --fix-format`.
pub const MAX_FIX_FORMAT_FILES: usize = 25;
/// Path to the frozen legacy pak allowlist.
pub const PAK_ALLOWLIST_FILE: &str = "scripts/qa/pak_legacy_allowlist.json";
/// Hard ceiling on total entries permitted in `pak_legacy_allowlist.json`.
pub const PAK_ALLOWLIST_CEILING: usize = 4;
const MAX_LISTED: usize = 25;

fn line_count(path: &Path) -> Option<usize> {
    std::fs::read(path)
        .ok()
        .map(|b| String::from_utf8_lossy(&b).lines().count())
}

/// Documentation budget violations (empty = pass).
pub fn docs_budget(root: &Path) -> Vec<String> {
    let mut v = Vec::new();
    for p in FORBIDDEN_PATHS {
        if root.join(p).exists() {
            v.push(format!("{p}/ must not exist (WORKFLOW.md §6.2)"));
        }
    }
    if let Some(n) = line_count(&root.join("AGENTS.md"))
        && n > DOC_LINE_LIMIT
    {
        v.push(format!("AGENTS.md has {n} lines (limit {DOC_LINE_LIMIT})"));
    }
    let modules = root.join("docs/modules");
    if let Ok(entries) = std::fs::read_dir(&modules) {
        let mut files: Vec<_> = entries
            .flatten()
            .map(|e| e.path())
            .filter(|p| p.is_file() && p.extension().is_some_and(|e| e == "md"))
            .collect();
        files.sort();
        for f in files {
            if let Some(n) = line_count(&f)
                && n > DOC_LINE_LIMIT
            {
                let name = f.file_name().unwrap_or_default().to_string_lossy();
                v.push(format!(
                    "docs/modules/{name} has {n} lines (limit {DOC_LINE_LIMIT})"
                ));
            }
        }
    }
    v
}

/// Outcome of the `.clang-format` step.
#[derive(Debug, PartialEq, Eq)]
pub enum Format {
    Skipped(String),
    Passed { base: String, files: usize },
    Fixed { base: String, files: Vec<String> },
    Failed { base: String, files: Vec<String> },
    Error(String),
}

/// Changed C/C++ files to check (existing files only, `Externals/` excluded).
pub fn format_candidates(changed: &[String], root: &Path) -> Vec<String> {
    changed
        .iter()
        .filter(|p| scan::has_ext(p, &FORMAT_EXTS) && !p.starts_with("Externals/"))
        .filter(|p| root.join(p).is_file())
        .cloned()
        .collect()
}

/// Files named in `clang-format --dry-run` diagnostics (`file:line:col: …`).
pub fn files_with_format_errors(log: &str, candidates: &[String]) -> Vec<String> {
    let mut out: Vec<String> = candidates
        .iter()
        .filter(|f| {
            child_lines(log).any(|l| {
                l.strip_prefix(f.as_str())
                    .is_some_and(|rest| rest.starts_with(':'))
            })
        })
        .cloned()
        .collect();
    out.dedup();
    out
}

/// Base for the format diff: `--base` as given, else the first of
/// `DEFAULT_BASES` that differs from HEAD. Without one, local runs skip
/// the check; under CI (`ci`) it is an error, so a shallow clone or a
/// missing `origin/main` cannot pass silently.
fn format_base(root: &Path, args: &CheckArgs, ci: bool) -> Result<String, Format> {
    match &args.base {
        Some(b) if git::rev_exists(root, b) => Ok(b.clone()),
        Some(b) => Err(Format::Error(format!("--base '{b}' is not a commit"))),
        None => match git::diff_base(root, &DEFAULT_BASES) {
            Some(b) => Ok(b.to_string()),
            None if ci => Err(Format::Error(
                "CI: no base to diff against (origin/main missing or equal to HEAD, \
                 no HEAD~1; fetch more history or pass --base)"
                    .into(),
            )),
            None => Err(Format::Skipped(
                "no origin/main or HEAD~1 to diff against".into(),
            )),
        },
    }
}

fn format_check(root: &Path, args: &CheckArgs, ci: bool, report: &mut Report) -> Format {
    let style = root.join(".clang-format");
    if !style.is_file() {
        return Format::Skipped("no .clang-format".into());
    }
    let (base, changed) = if args.staged {
        match git::staged_files(root) {
            Ok(c) => ("INDEX".to_string(), c),
            Err(e) => return Format::Error(e),
        }
    } else {
        let base = match format_base(root, args, ci) {
            Ok(b) => b,
            Err(f) => return f,
        };
        let changed = match git::changed_files(root, &base, Some("ACMR")) {
            Ok(c) => c,
            Err(e) => return Format::Error(e),
        };
        (base, changed)
    };
    let mut files = format_candidates(&changed, root);
    if !args.paths.is_empty() {
        files.retain(|f| args.paths.iter().any(|p| f.starts_with(p.as_str())));
    }
    if files.is_empty() {
        return Format::Passed { base, files: 0 };
    }
    if args.fix_format
        && files.len() > MAX_FIX_FORMAT_FILES
        && !args.allow_bulk_format
        && args.paths.is_empty()
        && !args.staged
    {
        return Format::Error(format!(
            "refusing to run clang-format -i on {} files (limit {MAX_FIX_FORMAT_FILES}); \
             pass --paths <PREFIX>, --staged, or --allow-bulk-format",
            files.len()
        ));
    }
    let log = match LogSession::create(root, "check-format") {
        Ok(l) => l,
        Err(e) => return Format::Error(format!("cannot create log: {e}")),
    };
    report.log_path = Some(log.path.clone());
    // Always the root style, even if a subdirectory has its own .clang-format.
    let mut argv: Vec<String> = vec![
        "clang-format".into(),
        format!("--style=file:{}", style.display()),
    ];
    if args.fix_format {
        argv.push("-i".into());
    } else {
        argv.extend(["--dry-run".into(), "--Werror".into()]);
    }
    argv.extend(files.iter().cloned());
    match log.run(root, &argv, &[]) {
        Err(e) if e.kind() == io::ErrorKind::NotFound => {
            Format::Error("clang-format not found in PATH (missing prerequisite)".into())
        }
        Err(e) => Format::Error(format!("failed to start clang-format: {e}")),
        Ok(st) if st.success() && args.fix_format => Format::Fixed { base, files },
        Ok(st) if st.success() => Format::Passed {
            base,
            files: files.len(),
        },
        Ok(_) if args.fix_format => Format::Error("clang-format -i failed (see log)".into()),
        Ok(_) => {
            let mut bad = files_with_format_errors(&log.read(), &files);
            if bad.is_empty() {
                bad = files;
            }
            Format::Failed { base, files: bad }
        }
    }
}

fn list(items: &[String]) -> Value {
    items
        .iter()
        .take(MAX_LISTED)
        .cloned()
        .collect::<Vec<_>>()
        .into()
}

fn metrics_obj(m: &ratchet::Metrics) -> Map<String, Value> {
    m.named()
        .into_iter()
        .map(|(k, v)| (k.to_string(), v.into()))
        .collect()
}

pub fn run(cwd: &Path, args: &CheckArgs) -> Report {
    let root = find_repo_root(cwd);
    let mut r = Report::new("check");
    if !root.join("src").is_dir() {
        r.fail(
            EXIT_USAGE,
            format!("{} has no src/ (not an OpenXRay checkout)", root.display()),
        );
        return r;
    }
    let analysis = ratchet::analyze(&root);
    let metrics = analysis.metrics();
    r.set("metrics", metrics_obj(&metrics));

    if args.update_baseline {
        if let Err(e) = ratchet::write_baseline(&root, &metrics) {
            r.fail(EXIT_USAGE, format!("cannot write {BASELINE_FILE}: {e}"));
        } else {
            r.set("baseline_written", BASELINE_FILE);
        }
        return r;
    }

    let mut usage_errors = Vec::new();
    let mut failures = Vec::new();
    match ratchet::load_baseline(&root) {
        Ok(Some(b)) => {
            r.set("baseline", metrics_obj(&b.metrics));
            let reg: Vec<String> = ratchet::regressions(&metrics, &b.metrics)
                .into_iter()
                .map(|(n, v, base)| format!("{n}: {v} > baseline {base}"))
                .collect();
            let imp: Vec<String> = ratchet::improvements(&metrics, &b.metrics)
                .into_iter()
                .map(|(n, v, base)| {
                    format!("{n}: {v} < baseline {base} (lock in with --update-baseline)")
                })
                .collect();
            if !reg.is_empty() {
                failures.push(format!("ratchet regression: {}", reg.join("; ")));
            }
            r.set("regressions", reg);
            if !imp.is_empty() {
                r.set("improvements", imp);
            }
        }
        Ok(None) => {
            r.set("baseline", Value::Null);
            usage_errors.push(format!(
                "{BASELINE_FILE} missing (create it with: xr-dev check --update-baseline)"
            ));
        }
        Err(e) => usage_errors.push(e),
    }

    let docs = docs_budget(&root);
    if !docs.is_empty() {
        failures.push(format!("documentation budget: {}", docs.join("; ")));
    }
    r.set(
        "docs_budget",
        if docs.is_empty() {
            "ok".into()
        } else {
            list(&docs)
        },
    );

    if root.join(atlas::ATLAS_FILE).is_file() || root.join("ROADMAP.md").is_file() {
        match atlas::check_fresh(&root) {
            Ok(()) => r.set("atlas_sync", "ok"),
            Err(msg) => {
                r.set("atlas_sync", "stale");
                failures.push(msg);
            }
        }
    }

    let allowlist_path = root.join(PAK_ALLOWLIST_FILE);
    if allowlist_path.is_file() {
        match crate::pak::allowlist_entry_count(&allowlist_path) {
            Ok(count) => {
                r.set("pak_allowlist_entries", count);
                if count > PAK_ALLOWLIST_CEILING {
                    failures.push(format!(
                        "{PAK_ALLOWLIST_FILE} has {count} entries (ceiling {PAK_ALLOWLIST_CEILING})"
                    ));
                }
            }
            Err(e) => {
                r.set("pak_allowlist_entries", Value::Null);
                failures.push(e);
            }
        }
    }

    let ci = std::env::var_os("CI").is_some();
    match format_check(&root, args, ci, &mut r) {
        Format::Skipped(why) => r.set("format_check", format!("skipped ({why})")),
        Format::Passed { base, files } => {
            r.set("format_check", "ok");
            r.set("format_base", base);
            r.set("format_files_checked", files);
        }
        Format::Fixed { base, files } => {
            r.set("format_check", "fixed");
            r.set("format_base", base);
            r.set("format_files_fixed", list(&files));
        }
        Format::Failed { base, files } => {
            failures.push(format!(
                "{} changed file(s) not clang-formatted (run: xr-dev check --fix-format)",
                files.len()
            ));
            r.set("format_check", "failed");
            r.set("format_base", base);
            r.set("format_files_unformatted", list(&files));
        }
        Format::Error(e) => {
            r.set("format_check", format!("error: {e}"));
            usage_errors.push(e);
        }
    }

    if !usage_errors.is_empty() {
        usage_errors.extend(failures);
        r.fail(EXIT_USAGE, usage_errors.join("; "));
    } else if !failures.is_empty() {
        r.fail(EXIT_FAILURE, failures.join("; "));
    }
    r
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::ratchet::tests::fixture;
    use std::fs;

    fn args() -> CheckArgs {
        CheckArgs::default()
    }

    #[test]
    fn docs_budget_rules() {
        let root = fixture("docs");
        assert!(docs_budget(&root).is_empty());
        fs::write(root.join("AGENTS.md"), "x\n".repeat(150)).unwrap();
        fs::create_dir_all(root.join("docs/modules")).unwrap();
        fs::write(root.join("docs/modules/audio.md"), "x\n".repeat(151)).unwrap();
        fs::write(root.join("docs/modules/core.md"), "x\n".repeat(10)).unwrap();
        assert_eq!(
            docs_budget(&root),
            ["docs/modules/audio.md has 151 lines (limit 150)"]
        );
        fs::write(root.join("AGENTS.md"), "x\n".repeat(151)).unwrap();
        fs::create_dir_all(root.join("notes")).unwrap();
        fs::create_dir_all(root.join(".claude/agents")).unwrap();
        let v = docs_budget(&root);
        assert_eq!(v.len(), 4, "{v:?}");
        assert!(v[0].starts_with("notes/") && v[1].starts_with(".claude/agents/"));
        assert!(v[2].starts_with("AGENTS.md has 151"));
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn baseline_lifecycle() {
        let root = fixture("check");
        // No baseline yet: exit 2, metrics still reported.
        let r = run(&root, &args());
        assert_eq!(r.exit_code, EXIT_USAGE, "{:?}", r.error);
        assert_eq!(r.details["metrics"]["forbidden_layer_includes"], 3);
        assert_eq!(r.details["format_check"], "skipped (no .clang-format)");

        let r = run(
            &root,
            &CheckArgs {
                update_baseline: true,
                ..args()
            },
        );
        assert_eq!(r.exit_code, 0);
        assert!(root.join(BASELINE_FILE).is_file());

        let r = run(&root, &args());
        assert_eq!(r.exit_code, 0, "{:?}", r.error);
        assert_eq!(r.details["regressions"], serde_json::json!([]));
        assert_eq!(r.details["docs_budget"], "ok");

        // A new forbidden include and a new singleton ref: exit 1.
        fs::create_dir_all(root.join("src/xrCDB")).unwrap();
        fs::write(
            root.join("src/xrCDB/new.cpp"),
            "#include \"xrEngine/Environment.h\"\nint x = GEnv;\n",
        )
        .unwrap();
        let r = run(&root, &args());
        assert_eq!(r.exit_code, EXIT_FAILURE);
        let reg = r.details["regressions"].as_array().unwrap();
        assert_eq!(reg.len(), 2, "{reg:?}");
        assert!(
            reg[0]
                .as_str()
                .unwrap()
                .starts_with("forbidden_layer_includes: 4 > baseline 3")
        );

        // Removing it again plus one more: improvement, still exit 0.
        fs::remove_file(root.join("src/xrCDB/new.cpp")).unwrap();
        fs::write(root.join("src/xrCore/xrCore.h"), "#pragma once\n").unwrap();
        let r = run(&root, &args());
        assert_eq!(r.exit_code, 0);
        assert!(
            r.details["improvements"][0]
                .as_str()
                .unwrap()
                .starts_with("legacy_platform_macros: 4 < baseline 5")
        );

        // Doc budget failure is exit 1.
        fs::create_dir_all(root.join("notes")).unwrap();
        assert_eq!(run(&root, &args()).exit_code, EXIT_FAILURE);
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn format_helpers() {
        let root = fixture("fmt");
        let changed = vec![
            "src/xrCore/log.cpp".to_string(),
            "src/xrCore/gone.cpp".to_string(),
            "Externals/x.cpp".to_string(),
            "README.md".to_string(),
            "src/xrCore/xrCore.h".to_string(),
        ];
        let c = format_candidates(&changed, &root);
        assert_eq!(c, ["src/xrCore/log.cpp", "src/xrCore/xrCore.h"]);
        let log = "[xr-dev] $ clang-format --dry-run\n\
                   src/xrCore/xrCore.h:2:5: error: code should be clang-formatted [-Wclang-format-violations]\n\
                   [xr-dev] exit: 1\n";
        assert_eq!(files_with_format_errors(log, &c), ["src/xrCore/xrCore.h"]);
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn format_check_with_clang_format_file_in_git_repo() {
        let root = crate::git::tests::repo("fmtgit");
        fs::create_dir_all(root.join("src")).unwrap();
        fs::write(root.join(".clang-format"), "BasedOnStyle: LLVM\n").unwrap();
        let mut r = Report::new("check");
        // `nope` is not a commit: usage error.
        let bad = CheckArgs {
            base: Some("nope".into()),
            ..args()
        };
        assert!(matches!(
            format_check(&root, &bad, false, &mut r),
            Format::Error(_)
        ));
        // No C/C++ change vs main: passes with 0 files, no clang-format run.
        let ok = CheckArgs {
            base: Some("main".into()),
            ..args()
        };
        assert_eq!(
            format_check(&root, &ok, false, &mut r),
            Format::Passed {
                base: "main".into(),
                files: 0
            }
        );
        // Single commit, no origin/main, no HEAD~1: local skip, CI error.
        assert!(matches!(
            format_check(&root, &args(), false, &mut r),
            Format::Skipped(_)
        ));
        assert!(matches!(
            format_check(&root, &args(), true, &mut r),
            Format::Error(e) if e.starts_with("CI: no base")
        ));
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn default_base_skips_origin_main_equal_to_head() {
        // GitHub Actions push to `main`: origin/main == HEAD, so the
        // default base must fall through to HEAD~1.
        let root = crate::git::tests::repo("fmtpush");
        fs::write(root.join(".clang-format"), "BasedOnStyle: LLVM\n").unwrap();
        let git = |a: &[&str]| crate::git::git(&root, a).unwrap();
        git(&["add", ".clang-format"]);
        git(&[
            "-c",
            "user.name=t",
            "-c",
            "user.email=t@t",
            "commit",
            "-qm",
            "style",
        ]);
        git(&["update-ref", "refs/remotes/origin/main", "HEAD"]);
        assert_eq!(format_base(&root, &args(), true), Ok("HEAD~1".to_string()));
        let mut r = Report::new("check");
        assert_eq!(
            format_check(&root, &args(), true, &mut r),
            Format::Passed {
                base: "HEAD~1".into(),
                files: 0
            }
        );
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn fix_format_bulk_guard_paths_and_staged() {
        let root = crate::git::tests::repo("fmtguard");
        fs::write(root.join(".clang-format"), "BasedOnStyle: LLVM\n").unwrap();
        fs::create_dir_all(root.join("src/a")).unwrap();
        fs::create_dir_all(root.join("src/b")).unwrap();
        for i in 0..=MAX_FIX_FORMAT_FILES {
            fs::write(root.join(format!("src/a/f{i}.cpp")), format!("int x{i};\n")).unwrap();
        }
        fs::write(root.join("src/b/only.cpp"), "int only;\n").unwrap();
        let mut r = Report::new("check");

        // Un-scoped --fix-format over 27 files is refused with Format::Error (EXIT_USAGE).
        let bulk = CheckArgs {
            fix_format: true,
            base: Some("main".into()),
            ..args()
        };
        assert!(matches!(
            format_check(&root, &bulk, false, &mut r),
            Format::Error(msg) if msg.contains("refusing to run clang-format -i on 27 files")
        ));

        // --paths filters to src/b/ (1 file) and skips unrelated src/a/*.cpp.
        let scoped = CheckArgs {
            base: Some("main".into()),
            paths: vec!["src/b/".into()],
            ..args()
        };
        if std::process::Command::new("clang-format")
            .arg("--version")
            .output()
            .is_ok()
        {
            assert_eq!(
                format_check(&root, &scoped, false, &mut r),
                Format::Passed {
                    base: "main".into(),
                    files: 1
                }
            );
        }

        // --staged checks only index entries with base label "INDEX".
        crate::git::git(&root, &["add", "src/b/only.cpp"]).unwrap();
        let staged_none = CheckArgs {
            staged: true,
            paths: vec!["src/a/".into()],
            ..args()
        };
        assert_eq!(
            format_check(&root, &staged_none, false, &mut r),
            Format::Passed {
                base: "INDEX".into(),
                files: 0
            }
        );
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn pak_allowlist_ceiling_enforced() {
        let root = fixture("alceil");
        let r_base = run(
            &root,
            &CheckArgs {
                update_baseline: true,
                ..args()
            },
        );
        assert_eq!(r_base.exit_code, 0);

        let al_dir = root.join("scripts/qa");
        fs::create_dir_all(&al_dir).unwrap();
        let al = al_dir.join("pak_legacy_allowlist.json");
        fs::write(
            &al,
            r#"{
              "version": 1,
              "duplicate_string_ids": [
                { "file": "a.xml", "lang": "ger", "id": "1", "reason": "legacy" },
                { "file": "a.xml", "lang": "ger", "id": "2", "reason": "legacy" }
              ],
              "xml_tag_mismatches": [
                { "file": "b.xml", "open": "a", "close": "b", "reason": "legacy" },
                { "file": "c.xml", "open": "a", "close": "b", "reason": "legacy" }
              ]
            }"#,
        )
        .unwrap();
        let ok = run(&root, &args());
        assert_eq!(ok.exit_code, 0, "{:?}", ok.error);
        assert_eq!(ok.details["pak_allowlist_entries"], 4);

        fs::write(
            &al,
            r#"{
              "version": 2,
              "duplicate_string_ids": [
                { "file": "a.xml", "lang": "ger", "id": "1" },
                { "file": "a.xml", "lang": "ger", "id": "2" },
                { "file": "a.xml", "lang": "ger", "id": "3" }
              ],
              "xml_tag_mismatches": [
                { "file": "b.xml", "open": "a", "close": "b" },
                { "file": "c.xml", "open": "a", "close": "b" }
              ]
            }"#,
        )
        .unwrap();
        let bad = run(&root, &args());
        assert_eq!(bad.exit_code, EXIT_FAILURE);
        assert_eq!(bad.details["pak_allowlist_entries"], 5);
        assert!(bad.error.as_deref().unwrap().contains("ceiling 4"));
        fs::remove_dir_all(&root).unwrap();
    }
}
