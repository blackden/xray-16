//! `xr-dev graph`: module dependency X-ray, CMake link cycles, singleton
//! breakdown, and PR scope check.
//!
//! Exit: `<module>` and `--singletons` 0 (informational, 2 for an unknown
//! module); `--cycles` 1 when a cycle exists; `--scope-check` 1 on a scope
//! violation, 2 when the base ref is unknown.

use std::collections::BTreeSet;
use std::path::Path;

use serde_json::{Value, json};

use crate::check::FORBIDDEN_PATHS;
use crate::cli::GraphArgs;
use crate::git;
use crate::layers::{self, MODULES, ModuleDef, layer_name};
use crate::ratchet::{self, Analysis};
use crate::report::{EXIT_FAILURE, EXIT_USAGE, Report};
use crate::util::find_repo_root;

/// `graph <module>` lists at most this many forbidden includes.
pub const MAX_LISTED_INCLUDES: usize = 100;
const MAX_LISTED_FILES: usize = 50;

/// Module directories selected by a query, first rule that matches wins: a
/// target module / L2 service (`audio`, `core`: legacy and target dirs), an
/// exact `src/`-relative path (`Layers/xrRender`), a CMake target
/// (`xrRender_GL`), or a last path component (`xrSound`).
pub fn select(query: &str, a: &Analysis) -> Vec<&'static ModuleDef> {
    let q = query.trim_start_matches("src/").trim_end_matches('/');
    let by = |f: &dyn Fn(&ModuleDef) -> bool| -> Vec<&'static ModuleDef> {
        MODULES.iter().filter(|m| f(m)).collect()
    };
    // Service first: `audio` = legacy `xrSound` + target `src/audio`.
    let group = by(&|m| m.group == q);
    if !group.is_empty() {
        return group;
    }
    let exact = by(&|m| m.path == q);
    if !exact.is_empty() {
        return exact;
    }
    if let Some(t) = a.cmake.targets.get(q).filter(|t| t.defined)
        && let Some(m) = layers::module_of(&format!("{}/", t.dir))
    {
        return vec![m];
    }
    by(&|m| m.path.rsplit('/').next() == Some(q))
}

fn in_modules(path: &str, mods: &[&ModuleDef]) -> bool {
    layers::module_of(path).is_some_and(|m| mods.iter().any(|s| s.path == m.path))
}

pub fn module_report(query: &str, a: &Analysis, r: &mut Report) {
    let mods = select(query, a);
    if mods.is_empty() {
        let known: BTreeSet<&str> = MODULES.iter().flat_map(|m| [m.path, m.group]).collect();
        r.fail(
            EXIT_USAGE,
            format!(
                "unknown module '{query}'; known: {}",
                known.into_iter().collect::<Vec<_>>().join(", ")
            ),
        );
        return;
    }
    let layer = mods.iter().map(|m| m.layer).min().unwrap_or(0);
    let targets: Vec<_> = a
        .cmake
        .defined()
        .filter(|t| in_modules(&format!("{}/", t.dir), &mods))
        .collect();
    let mut links: Vec<String> = Vec::new();
    for t in &targets {
        for l in &t.links {
            if !links.contains(l) {
                links.push(l.clone());
            }
        }
    }
    let forbidden: Vec<_> = a
        .violations
        .iter()
        .filter(|v| in_modules(&v.file, &mods))
        .collect();
    let picked = |d: &ModuleDef| mods.iter().any(|m| m.path == d.path);
    let singles = a.singleton_totals(&picked);

    r.set("module", query);
    r.set("target_layer", layer_name(layer));
    r.set("target_module", mods[0].group);
    r.set(
        "paths",
        mods.iter()
            .map(|m| format!("src/{}", m.path))
            .collect::<Vec<_>>(),
    );
    r.set(
        "cmake_targets",
        targets.iter().map(|t| t.name.clone()).collect::<Vec<_>>(),
    );
    r.set(
        "has_root_src_include",
        targets.iter().any(|t| t.root_src_include),
    );
    r.set("cmake_links", links);
    r.set("forbidden_includes_total", forbidden.len());
    r.set(
        "forbidden_includes",
        serde_json::to_value(
            forbidden
                .iter()
                .take(MAX_LISTED_INCLUDES)
                .collect::<Vec<_>>(),
        )
        .expect("serializes"),
    );
    r.set("singleton_refs", ratchet::singleton_map(&singles));
}

pub fn singletons_report(a: &Analysis, r: &mut Report) {
    let rows = ratchet::singletons_by_module(a);
    let total: u64 = rows.iter().map(|(_, c)| c.iter().sum::<u64>()).sum();
    r.set("global_singleton_refs_l0_l3", total);
    let modules: Vec<Value> = rows
        .iter()
        .map(|(m, c)| {
            json!({
                "module": format!("src/{}", m.path),
                "layer": layer_name(m.layer),
                "total": c.iter().sum::<u64>(),
                "refs": ratchet::singleton_map(c),
            })
        })
        .collect();
    r.set("modules", modules);
}

pub fn cycles_report(a: &Analysis, r: &mut Report) {
    let cycles = a.cmake.cycles();
    r.set("targets", a.cmake.defined().count());
    r.set("cycles", cycles.clone());
    if !cycles.is_empty() {
        r.fail(
            EXIT_FAILURE,
            format!("{} CMake link cycle(s) found", cycles.len()),
        );
    }
}

/// Scope violations among `changed`: forbidden paths, then (with `allow`)
/// anything outside the allowed prefixes.
pub fn scope_violations(changed: &[String], allow: &[String]) -> Vec<String> {
    changed
        .iter()
        .filter_map(|f| {
            if let Some(p) = FORBIDDEN_PATHS
                .iter()
                .find(|p| f.starts_with(&format!("{p}/")))
            {
                Some(format!("{f} (forbidden: {p}/)"))
            } else if !allow.is_empty() && !allow.iter().any(|a| Path::new(f).starts_with(a)) {
                Some(format!("{f} (outside --allow)"))
            } else {
                None
            }
        })
        .collect()
}

pub fn scope_report(root: &Path, base: &str, allow: &[String], r: &mut Report) {
    r.set("base", base);
    if !allow.is_empty() {
        r.set("allow", allow.to_vec());
    }
    if !git::rev_exists(root, base) {
        r.fail(EXIT_USAGE, format!("base ref '{base}' is not a commit"));
        return;
    }
    let changed = match git::changed_files(root, base, None) {
        Ok(c) => c,
        Err(e) => {
            r.fail(EXIT_USAGE, e);
            return;
        }
    };
    let violations = scope_violations(&changed, allow);
    r.set("changed_files_total", changed.len());
    r.set(
        "changed_files",
        changed
            .iter()
            .take(MAX_LISTED_FILES)
            .cloned()
            .collect::<Vec<_>>(),
    );
    r.set("violations_total", violations.len());
    r.set(
        "violations",
        violations
            .iter()
            .take(MAX_LISTED_FILES)
            .cloned()
            .collect::<Vec<_>>(),
    );
    if !violations.is_empty() {
        r.fail(
            EXIT_FAILURE,
            format!("{} file(s) out of scope", violations.len()),
        );
    }
}

pub fn run(cwd: &Path, args: &GraphArgs) -> Report {
    let root = find_repo_root(cwd);
    let mut r = Report::new("graph");
    if let Some(base) = &args.scope_check {
        scope_report(&root, base, &args.allow, &mut r);
        return r;
    }
    if !root.join("src").is_dir() {
        r.fail(
            EXIT_USAGE,
            format!("{} has no src/ (not an OpenXRay checkout)", root.display()),
        );
        return r;
    }
    let a = ratchet::analyze(&root);
    if args.cycles {
        cycles_report(&a, &mut r);
    } else if args.singletons {
        singletons_report(&a, &mut r);
    } else if let Some(m) = &args.module {
        module_report(m, &a, &mut r);
    }
    r
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::ratchet::tests::fixture;
    use std::fs;

    #[test]
    fn module_report_matches_tooling_shape() {
        let root = fixture("graph");
        let a = ratchet::analyze(&root);
        let mut r = Report::new("graph");
        module_report("xrSound", &a, &mut r);
        assert!(r.ok);
        let v: Value = serde_json::from_str(&r.to_json()).unwrap();
        assert_eq!(v["module"], "xrSound");
        assert_eq!(v["target_layer"], "L2");
        assert_eq!(v["target_module"], "audio");
        assert_eq!(v["has_root_src_include"], true);
        assert_eq!(v["cmake_links"], json!(["xrCore", "xrAPI"]));
        assert_eq!(
            v["forbidden_includes"][0],
            json!({"file": "src/xrSound/Sound.cpp", "line": 2, "target": "Environment.h", "rule": "L2->L3"})
        );
        assert_eq!(v["forbidden_includes_total"], 2);
        assert_eq!(v["singleton_refs"], json!({"Device": 1}));

        // Same module by service name and by CMake target name.
        let audio: Vec<&str> = select("audio", &a).iter().map(|m| m.path).collect();
        assert_eq!(audio, ["xrSound", "audio"]);
        assert_eq!(select("xrEngine", &a)[0].path, "xrEngine");
        assert_eq!(select("src/Layers/xrRender", &a)[0].path, "Layers/xrRender");
        assert_eq!(
            select("core", &a).len(),
            4,
            "xrCore, xrCommon, Common, core"
        );

        let mut r = Report::new("graph");
        module_report("nope", &a, &mut r);
        assert_eq!(r.exit_code, EXIT_USAGE);
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn cycles_and_singletons() {
        let root = fixture("cycles");
        let a = ratchet::analyze(&root);
        let mut r = Report::new("graph");
        cycles_report(&a, &mut r);
        assert!(r.ok, "fixture is acyclic");
        assert_eq!(r.details["cycles"], json!([]));

        fs::write(
            root.join("src/xrCore/CMakeLists.txt"),
            "add_library(xrCore)\ntarget_link_libraries(xrCore PRIVATE xrEngine)\n",
        )
        .unwrap();
        let a = ratchet::analyze(&root);
        let mut r = Report::new("graph");
        cycles_report(&a, &mut r);
        assert_eq!(r.exit_code, EXIT_FAILURE);
        assert_eq!(
            r.details["cycles"],
            json!([["xrCore", "xrEngine", "xrSound"]])
        );

        let mut r = Report::new("graph");
        singletons_report(&a, &mut r);
        assert_eq!(r.details["global_singleton_refs_l0_l3"], 6);
        assert_eq!(r.details["modules"][0]["module"], "src/xrEngine");
        assert_eq!(
            r.details["modules"][0]["refs"],
            json!({"Device": 1, "Engine": 1})
        );
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn scope_rules() {
        let changed: Vec<String> = [
            "notes/x.md",
            ".claude/agents/a.md",
            "src/audio/a.cpp",
            "README.md",
        ]
        .map(String::from)
        .to_vec();
        assert_eq!(
            scope_violations(&changed, &[]),
            [
                "notes/x.md (forbidden: notes/)",
                ".claude/agents/a.md (forbidden: .claude/agents/)"
            ]
        );
        let allow = vec!["src/audio/".to_string()];
        assert_eq!(scope_violations(&changed, &allow).len(), 3);
        assert!(scope_violations(&changed[2..3], &allow).is_empty());

        // Prefixes match whole path components, with or without a slash.
        let near: Vec<String> = ["src/audio_old/x.cpp", "src/audio/y.cpp", "src/audio"]
            .map(String::from)
            .to_vec();
        for a in ["src/audio", "src/audio/"] {
            assert_eq!(
                scope_violations(&near, &[a.to_string()]),
                ["src/audio_old/x.cpp (outside --allow)"],
                "{a}"
            );
        }
    }

    #[test]
    fn scope_check_against_git() {
        let root = crate::git::tests::repo("scope");
        let mut r = Report::new("graph");
        scope_report(&root, "main", &[], &mut r);
        assert!(r.ok);
        assert_eq!(r.details["changed_files_total"], 0);

        fs::create_dir_all(root.join("notes")).unwrap();
        fs::write(root.join("notes/diary.md"), "x").unwrap();
        let mut r = Report::new("graph");
        scope_report(&root, "main", &[], &mut r);
        assert_eq!(r.exit_code, EXIT_FAILURE);

        let mut r = Report::new("graph");
        scope_report(&root, "origin/main", &[], &mut r);
        assert_eq!(r.exit_code, EXIT_USAGE);
        fs::remove_dir_all(&root).unwrap();
    }
}
