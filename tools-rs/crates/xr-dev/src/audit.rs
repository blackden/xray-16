//! `xr-dev audit`: recursive `#include` blast-radius expansion and dormant
//! anomaly scanner across `src/`, `tests/`, and macOS bundle scripts.
//!
//! Exit: 0 clean (or non-`--strict`), 1 when `--strict` and at least one
//! `high`-severity finding exists, 2 usage error / unknown `--changed` base.

use std::collections::{BTreeMap, BTreeSet, VecDeque};
use std::fs;
use std::path::Path;

use serde::Serialize;
use serde_json::json;

use crate::cli::AuditArgs;
use crate::git;
use crate::layers;
use crate::report::{EXIT_FAILURE, EXIT_USAGE, Report};
use crate::scan::{self, CPP_EXTS};
use crate::util::find_repo_root;

#[derive(Debug, Clone, Serialize, PartialEq, Eq)]
pub struct AuditFinding {
    pub severity: &'static str,
    pub rule: &'static str,
    pub file: String,
    pub line: usize,
    pub message: String,
}

fn is_excluded_rel(rel: &str) -> bool {
    rel.contains("/Externals/")
        || rel.starts_with("Externals/")
        || rel.contains("/backend_null/")
        || rel.contains("/null/")
        || rel.contains("/empty/")
}

fn collect_cpp_files(root: &Path, dir: &Path, out: &mut Vec<String>) {
    let Ok(entries) = fs::read_dir(dir) else {
        return;
    };
    let mut paths: Vec<_> = entries.flatten().map(|e| e.path()).collect();
    paths.sort();
    for p in paths {
        let name = p.file_name().and_then(|n| n.to_str()).unwrap_or("");
        if name.starts_with('.') || name == "Externals" || name == "build" || name == "dist" {
            continue;
        }
        if p.is_dir() {
            collect_cpp_files(root, &p, out);
        } else if p.is_file()
            && let Ok(rel) = p.strip_prefix(root)
        {
            let rel_s = rel.to_string_lossy().replace('\\', "/");
            if scan::has_ext(&rel_s, &CPP_EXTS) {
                out.push(rel_s);
            }
        }
    }
}

fn build_include_graph(
    all_files: &[String],
    stripped_map: &BTreeMap<String, String>,
) -> BTreeMap<String, BTreeSet<String>> {
    let file_set: BTreeSet<&str> = all_files.iter().map(String::as_str).collect();
    let mut by_basename: BTreeMap<&str, Vec<&str>> = BTreeMap::new();
    for f in all_files {
        let base = f.rsplit('/').next().unwrap_or(f.as_str());
        by_basename.entry(base).or_default().push(f.as_str());
    }

    let mut adj: BTreeMap<String, BTreeSet<String>> = BTreeMap::new();
    for f in all_files {
        adj.entry(f.clone()).or_default();
        let Some(src) = stripped_map.get(f) else {
            continue;
        };
        let dir = f.rsplit_once('/').map_or("", |(d, _)| d);
        for inc in scan::includes(src) {
            if !inc.quoted {
                continue;
            }
            let inc_norm = inc.path.replace('\\', "/");
            let mut target: Option<String> = None;

            if !dir.is_empty() {
                let candidate = format!("{dir}/{inc_norm}");
                if file_set.contains(candidate.as_str()) {
                    target = Some(candidate);
                }
            } else if file_set.contains(inc_norm.as_str()) {
                target = Some(inc_norm.clone());
            }

            if target.is_none() {
                let base = inc_norm.rsplit('/').next().unwrap_or(inc_norm.as_str());
                if let Some(cands) = by_basename.get(base) {
                    let suffix = format!("/{inc_norm}");
                    let matches: Vec<&&str> = cands
                        .iter()
                        .filter(|c| **c == inc_norm.as_str() || c.ends_with(&suffix))
                        .collect();
                    if matches.len() == 1 {
                        target = Some((*matches[0]).to_string());
                    }
                }
            }

            if let Some(t) = target
                && t != *f
            {
                adj.entry(f.clone()).or_default().insert(t.clone());
                adj.entry(t).or_default().insert(f.clone());
            }
        }
    }
    adj
}

fn expand_bfs(
    seeds: &BTreeSet<String>,
    adj: &BTreeMap<String, BTreeSet<String>>,
    max_hops: u32,
) -> (BTreeMap<String, u32>, Vec<usize>) {
    let mut dist: BTreeMap<String, u32> = BTreeMap::new();
    let mut q: VecDeque<String> = VecDeque::new();
    for s in seeds {
        if dist.insert(s.clone(), 0).is_none() {
            q.push_back(s.clone());
        }
    }
    while let Some(cur) = q.pop_front() {
        let d = dist[&cur];
        if d >= max_hops {
            continue;
        }
        if let Some(nbs) = adj.get(&cur) {
            for nb in nbs {
                if !dist.contains_key(nb) {
                    dist.insert(nb.clone(), d + 1);
                    q.push_back(nb.clone());
                }
            }
        }
    }
    let mut per_hop = vec![0usize; (max_hops + 1) as usize];
    for &d in dist.values() {
        if let Some(slot) = per_hop.get_mut(d as usize) {
            *slot += 1;
        }
    }
    (dist, per_hop)
}

fn is_ident_byte(b: u8) -> bool {
    b.is_ascii_alphanumeric() || b == b'_'
}

fn line_number_of(s: &str, byte_idx: usize) -> usize {
    s[..byte_idx.min(s.len())]
        .bytes()
        .filter(|&b| b == b'\n')
        .count()
        + 1
}

fn find_matching_brace(s: &str, open_idx: usize) -> Option<usize> {
    let bytes = s.as_bytes();
    let mut depth = 0usize;
    for (i, &b) in bytes.iter().enumerate().skip(open_idx) {
        if b == b'{' {
            depth += 1;
        } else if b == b'}' {
            depth -= 1;
            if depth == 0 {
                return Some(i);
            }
        }
    }
    None
}

fn contains_word(haystack: &str, word: &str) -> bool {
    let hb = haystack.as_bytes();
    let wb = word.as_bytes();
    if wb.is_empty() || hb.len() < wb.len() {
        return false;
    }
    let mut i = 0;
    while let Some(pos) = haystack[i..].find(word) {
        let abs = i + pos;
        let left_ok = abs == 0 || !is_ident_byte(hb[abs - 1]);
        let right_idx = abs + wb.len();
        let right_ok = right_idx == hb.len() || !is_ident_byte(hb[right_idx]);
        if left_ok && right_ok {
            return true;
        }
        i = abs + wb.len();
    }
    false
}

/// Detector 1: `empty-switch-case` — a `switch` block with >= 1 non-empty arm
/// and a `case <LABEL>: break;` arm without an explicit intentional/no-op note.
pub fn check_empty_switch_cases(rel: &str, raw: &str, stripped: &str) -> Vec<AuditFinding> {
    if !rel.starts_with("src/") || is_excluded_rel(rel) {
        return Vec::new();
    }
    let raw_lines: Vec<&str> = raw.lines().collect();
    let mut findings = Vec::new();
    let bytes = stripped.as_bytes();
    let mut idx = 0;

    while let Some(pos) = stripped[idx..].find("switch") {
        let abs = idx + pos;
        idx = abs + 6;
        let left_ok = abs == 0 || !is_ident_byte(bytes[abs - 1]);
        let right_ok = idx >= bytes.len() || !is_ident_byte(bytes[idx]);
        if !left_ok || !right_ok {
            continue;
        }
        // Locate `(` ... `)` then `{` ... `}`
        let Some(open_paren) = stripped[idx..].find('(').map(|p| idx + p) else {
            continue;
        };
        let mut p_depth = 0usize;
        let mut close_paren = None;
        for (i, &b) in bytes.iter().enumerate().skip(open_paren) {
            if b == b'(' {
                p_depth += 1;
            } else if b == b')' {
                p_depth -= 1;
                if p_depth == 0 {
                    close_paren = Some(i);
                    break;
                }
            }
        }
        let Some(cp) = close_paren else { continue };
        let after_paren = stripped[cp + 1..].trim_start();
        if !after_paren.starts_with('{') {
            continue;
        }
        let open_brace = cp + 1 + (stripped[cp + 1..].len() - after_paren.len());
        let Some(close_brace) = find_matching_brace(stripped, open_brace) else {
            continue;
        };

        let body = &stripped[open_brace + 1..close_brace];
        let mut depth = 0usize;
        let mut arm_positions: Vec<(usize, usize, &str)> = Vec::new(); // (kw_start, stmt_start, label)
        let bb = body.as_bytes();
        let mut i = 0;
        while i < bb.len() {
            match bb[i] {
                b'{' => {
                    depth += 1;
                    i += 1;
                }
                b'}' => {
                    depth = depth.saturating_sub(1);
                    i += 1;
                }
                b'c' if depth == 0 && body[i..].starts_with("case") => {
                    let prev_ok = i == 0 || !is_ident_byte(bb[i - 1]);
                    let next_ok = i + 4 < bb.len() && !is_ident_byte(bb[i + 4]);
                    if prev_ok && next_ok {
                        let mut p_depth = 0usize;
                        let mut ternary_depth = 0usize;
                        let mut colon_pos = None;
                        for (j, &ch) in bb.iter().enumerate().skip(i + 4) {
                            match ch {
                                b'(' => p_depth += 1,
                                b')' => p_depth = p_depth.saturating_sub(1),
                                b'?' if p_depth == 0 => ternary_depth += 1,
                                b':' if p_depth == 0 => {
                                    if ternary_depth > 0 {
                                        ternary_depth -= 1;
                                    } else {
                                        colon_pos = Some(j);
                                        break;
                                    }
                                }
                                _ => {}
                            }
                        }
                        if let Some(colon) = colon_pos {
                            let label = body[i + 4..colon].trim();
                            arm_positions.push((i, colon + 1, label));
                            i = colon + 1;
                            continue;
                        }
                    }
                    i += 1;
                }
                b'd' if depth == 0 && body[i..].starts_with("default") => {
                    let prev_ok = i == 0 || !is_ident_byte(bb[i - 1]);
                    let next_ok = i + 7 < bb.len() && !is_ident_byte(bb[i + 7]);
                    if prev_ok
                        && next_ok
                        && let Some(colon) = body[i + 7..].find(':')
                    {
                        let abs_colon = i + 7 + colon;
                        arm_positions.push((i, abs_colon + 1, "default"));
                        i = abs_colon + 1;
                        continue;
                    }
                    i += 1;
                }
                _ => i += 1,
            }
        }

        if arm_positions.len() < 2 {
            continue;
        }

        let mut non_empty_arms = 0usize;
        let mut empty_arms: Vec<(usize, String)> = Vec::new();
        for w in 0..arm_positions.len() {
            let (_kw_start, stmt_start, label) = arm_positions[w];
            let stmt_end = if w + 1 < arm_positions.len() {
                arm_positions[w + 1].0
            } else {
                body.len()
            };
            if label == "default" {
                let stmt = body[stmt_start..stmt_end].trim();
                if stmt != "break;" && !stmt.is_empty() {
                    non_empty_arms += 1;
                }
                continue;
            }
            let stmt = body[stmt_start..stmt_end].trim();
            if stmt == "break;" {
                let line = line_number_of(stripped, open_brace + 1 + stmt_start);
                let lo = line.saturating_sub(2);
                let hi = (line + 2).min(raw_lines.len());
                let ctx = raw_lines[lo..hi].join(" ").to_ascii_lowercase();
                if !ctx.contains("intentional") && !ctx.contains("no-op") && !ctx.contains("noop") {
                    empty_arms.push((line, label.to_string()));
                }
            } else if !stmt.is_empty() {
                non_empty_arms += 1;
            }
        }

        if non_empty_arms > 0 {
            for (line, label) in empty_arms {
                findings.push(AuditFinding {
                    severity: "high",
                    rule: "empty-switch-case",
                    file: rel.to_string(),
                    line,
                    message: format!(
                        "empty `case {label}: break;` alongside {non_empty_arms} active arm(s)"
                    ),
                });
            }
        }
    }
    findings
}

/// Detector 2: `tls-lambda-capture` — a function-local `thread_local` variable
/// referenced directly inside a `[&` lambda passed to `xr_parallel_for` /
/// `ParallelFor` / `AddTask` in the same function (each worker gets its own empty TLS copy).
pub fn check_tls_lambda_capture(rel: &str, stripped: &str) -> Vec<AuditFinding> {
    if !rel.starts_with("src/") && !rel.starts_with("tests/") {
        return Vec::new();
    }
    let mut findings = Vec::new();
    let mut search_from = 0;

    while let Some(pos) = stripped[search_from..].find("thread_local") {
        let abs = search_from + pos;
        search_from = abs + 12;
        let left_ok = abs == 0 || !is_ident_byte(stripped.as_bytes()[abs - 1]);
        let right_ok =
            search_from >= stripped.len() || !is_ident_byte(stripped.as_bytes()[search_from]);
        if !left_ok || !right_ok {
            continue;
        }
        // Only local declarations ending with `;` (skip namespace/global variables).
        let Some(semi_rel) = stripped[search_from..].find(';') else {
            continue;
        };
        let decl_slice = &stripped[search_from..search_from + semi_rel];
        if decl_slice.contains('\n') && decl_slice.lines().count() > 3 {
            continue;
        }
        let lhs = decl_slice.split('=').next().unwrap_or(decl_slice).trim();
        let lhs = lhs.split('{').next().unwrap_or(lhs).trim();
        let var_name = lhs
            .rsplit(|c: char| !c.is_ascii_alphanumeric() && c != '_')
            .find(|tok| !tok.is_empty())
            .unwrap_or("");
        if var_name.is_empty() {
            continue;
        }
        let decl_line = line_number_of(stripped, abs);

        // Scan the enclosing function body up to the matching closing brace.
        let mut depth = 0i32;
        let mut fn_end = stripped.len();
        for (i, b) in stripped
            .bytes()
            .enumerate()
            .skip(search_from + semi_rel + 1)
        {
            if b == b'{' {
                depth += 1;
            } else if b == b'}' {
                if depth == 0 {
                    fn_end = i;
                    break;
                }
                depth -= 1;
            }
        }
        if fn_end == stripped.len() {
            // Likely namespace/file-scope TLS (no enclosing `{ ... }`).
            continue;
        }

        let after_decl = &stripped[search_from + semi_rel + 1..fn_end];
        let dispatches_parallel = after_decl.contains("xr_parallel_for")
            || after_decl.contains("ParallelFor")
            || after_decl.contains("AddTask");
        if !dispatches_parallel {
            continue;
        }

        // Inspect each `[&` lambda in the remainder of the function body.
        let mut l_from = 0;
        while let Some(lpos) = after_decl[l_from..].find("[&") {
            let labs = l_from + lpos;
            l_from = labs + 2;
            let Some(close_br) = after_decl[labs..].find(']').map(|p| labs + p) else {
                continue;
            };
            let capture_list = &after_decl[labs + 1..close_br];
            // If explicitly captured by pointer/value via another name (not listed in capture list), skip only if not referenced inside body.
            let Some(body_open) = after_decl[close_br + 1..]
                .find('{')
                .map(|p| close_br + 1 + p)
            else {
                continue;
            };
            let Some(body_close) = find_matching_brace(after_decl, body_open) else {
                continue;
            };
            let lambda_body = &after_decl[body_open + 1..body_close];
            if contains_word(lambda_body, var_name) && !contains_word(capture_list, var_name) {
                let line = line_number_of(stripped, search_from + semi_rel + 1 + body_open);
                findings.push(AuditFinding {
                    severity: "high",
                    rule: "tls-lambda-capture",
                    file: rel.to_string(),
                    line,
                    message: format!(
                        "`thread_local` `{var_name}` (line {decl_line}) referenced inside `[&]` parallel lambda — capture `{var_name}.data()` or value pointer before dispatch"
                    ),
                });
            }
        }
    }
    findings
}

/// Detector 3: `vfs-overlay-parity` — every `shader_overlay_dir` subpath
/// mounted in `LocatorAPI.cpp` is bundled in `scripts/mac/package_app.sh`, and
/// `FS_Path::FS_Path` guards missing trailing separators between `_Root` and `_Add`.
pub fn check_vfs_overlay_parity(root: &Path) -> Vec<AuditFinding> {
    let mut findings = Vec::new();
    let loc_path = root.join("src/vfs/src/LocatorAPI.cpp");
    let pkg_path = root.join("scripts/mac/package_app.sh");
    let defs_path = root.join("src/vfs/src/LocatorAPI_defs.cpp");

    if let (Ok(loc_src), Ok(pkg_src)) =
        (fs::read_to_string(&loc_path), fs::read_to_string(&pkg_path))
    {
        if loc_src.contains("mount_shader_overlay") && !pkg_src.contains("shaders/gpu") {
            findings.push(AuditFinding {
                severity: "high",
                rule: "vfs-overlay-parity",
                file: "scripts/mac/package_app.sh".to_string(),
                line: 1,
                message: "LocatorAPI mounts $game_shaders$ overlay but package_app.sh does not copy shaders/gpu".to_string(),
            });
        }
        if loc_src.contains("mount_fonts_overlay") && !pkg_src.contains("gamedata/fonts") {
            findings.push(AuditFinding {
                severity: "high",
                rule: "vfs-overlay-parity",
                file: "scripts/mac/package_app.sh".to_string(),
                line: 1,
                message: "LocatorAPI mounts $game_fonts$ overlay but package_app.sh does not copy gamedata/fonts".to_string(),
            });
        }
        if loc_src.contains("mount_config_overlay") && !pkg_src.contains("gamedata/configs") {
            findings.push(AuditFinding {
                severity: "high",
                rule: "vfs-overlay-parity",
                file: "scripts/mac/package_app.sh".to_string(),
                line: 1,
                message: "LocatorAPI mounts $game_config$ overlay but package_app.sh does not copy gamedata/configs".to_string(),
            });
        }
        if loc_src.contains("mount_scripts_overlay") && !pkg_src.contains("gamedata/scripts") {
            findings.push(AuditFinding {
                severity: "high",
                rule: "vfs-overlay-parity",
                file: "scripts/mac/package_app.sh".to_string(),
                line: 1,
                message: "LocatorAPI mounts $game_scripts$ overlay but package_app.sh does not copy gamedata/scripts".to_string(),
            });
        }
    }

    if let Ok(defs_src) = fs::read_to_string(&defs_path) {
        let stripped = scan::strip_cpp(&defs_src, false);
        if let Some(pos) = stripped.find("FS_Path::FS_Path(")
            && let Some(open) = stripped[pos..].find('{').map(|p| pos + p)
            && let Some(close) = find_matching_brace(&stripped, open)
        {
            let ctor = &stripped[open..close];
            let adds_sep = ctor.contains("!= _DELIMITER") && ctor.contains("xr_strcat(root_buf")
                || (ctor.contains("xr_strcat(temp, DELIMITER)")
                    && ctor.find("DELIMITER") < ctor.find("_Add"));
            if !adds_sep {
                findings.push(AuditFinding {
                    severity: "high",
                    rule: "vfs-overlay-parity",
                    file: "src/vfs/src/LocatorAPI_defs.cpp".to_string(),
                    line: line_number_of(&stripped, pos),
                    message: "FS_Path::FS_Path concatenates _Root and _Add without guaranteeing a separator".to_string(),
                });
            }
        }
    }
    findings
}

fn resolve_seeds(
    root: &Path,
    args: &AuditArgs,
    all_files: &[String],
) -> Result<BTreeSet<String>, String> {
    let mut seeds = BTreeSet::new();
    if !args.from.is_empty() {
        for q in &args.from {
            let norm = q
                .trim_start_matches("./")
                .trim_end_matches('/')
                .replace('\\', "/");
            if all_files.iter().any(|f| f == &norm) {
                seeds.insert(norm);
                continue;
            }
            let mut matched = 0usize;
            for f in all_files {
                if f.starts_with(&format!("{norm}/"))
                    || layers::module_of(f).is_some_and(|m| m.group == norm || m.path == norm)
                {
                    seeds.insert(f.clone());
                    matched += 1;
                }
            }
            if matched == 0 {
                return Err(format!(
                    "--from '{q}' matched no C/C++ files under src/ or tests/"
                ));
            }
        }
    } else if let Some(base) = &args.changed {
        let changed = git::changed_files(root, base, Some("ACMR"))?;
        let file_set: BTreeSet<&str> = all_files.iter().map(String::as_str).collect();
        for c in changed {
            if file_set.contains(c.as_str()) {
                seeds.insert(c);
            }
        }
    } else {
        for f in all_files {
            seeds.insert(f.clone());
        }
    }
    Ok(seeds)
}

pub fn run(cwd: &Path, args: &AuditArgs) -> Report {
    let mut r = Report::new("audit");
    let root = find_repo_root(cwd);

    let mut all_files = Vec::new();
    collect_cpp_files(&root, &root.join("src"), &mut all_files);
    collect_cpp_files(&root, &root.join("tests"), &mut all_files);
    all_files.sort();
    all_files.dedup();

    let seeds = match resolve_seeds(&root, args, &all_files) {
        Ok(s) => s,
        Err(e) => {
            r.fail(EXIT_USAGE, e);
            return r;
        }
    };

    let mut stripped_map: BTreeMap<String, String> = BTreeMap::new();
    let mut inc_stripped_map: BTreeMap<String, String> = BTreeMap::new();
    let mut raw_map: BTreeMap<String, String> = BTreeMap::new();
    for f in &all_files {
        if let Ok(raw) = fs::read_to_string(root.join(f)) {
            let inc_stripped = scan::strip_cpp(&raw, false);
            let stripped = scan::strip_cpp(&raw, true);
            raw_map.insert(f.clone(), raw);
            inc_stripped_map.insert(f.clone(), inc_stripped);
            stripped_map.insert(f.clone(), stripped);
        }
    }

    let is_all_mode = args.from.is_empty() && args.changed.is_none();
    let (reached_dist, per_hop) = if is_all_mode {
        let mut d = BTreeMap::new();
        for f in &all_files {
            d.insert(f.clone(), 0);
        }
        (d, vec![all_files.len()])
    } else {
        let adj = build_include_graph(&all_files, &inc_stripped_map);
        expand_bfs(&seeds, &adj, args.hops)
    };

    let mut findings: Vec<AuditFinding> = Vec::new();
    let mut reached_modules: BTreeSet<String> = BTreeSet::new();
    for f in reached_dist.keys() {
        if let Some(m) = layers::module_of(f)
            && m.layer <= 3
            && !m.legacy
        {
            reached_modules.insert(m.group.to_string());
        }
        let Some(raw) = raw_map.get(f) else { continue };
        let Some(stripped) = stripped_map.get(f) else {
            continue;
        };
        findings.extend(check_empty_switch_cases(f, raw, stripped));
        findings.extend(check_tls_lambda_capture(f, stripped));
    }

    findings.extend(check_vfs_overlay_parity(&root));

    let untested_modules: Vec<String> = reached_modules
        .iter()
        .filter(|m| !root.join("tests").join(m.as_str()).is_dir())
        .cloned()
        .collect();

    findings.sort_by(|a, b| {
        a.file
            .cmp(&b.file)
            .then(a.line.cmp(&b.line))
            .then(a.rule.cmp(b.rule))
    });
    let high_count = findings.iter().filter(|f| f.severity == "high").count();

    r.set(
        "mode",
        if is_all_mode {
            "all"
        } else if args.changed.is_some() {
            "changed"
        } else {
            "from"
        },
    );
    r.set("hops", args.hops);
    r.set("seeds_count", seeds.len());
    r.set("files_scanned", reached_dist.len());
    r.set("files_per_hop", json!(per_hop));
    r.set("untested_neighbor_modules", json!(untested_modules));
    r.set("high_findings", high_count);
    r.set("total_findings", findings.len());
    r.set("findings", json!(findings));

    if args.strict && high_count > 0 {
        r.fail(
            EXIT_FAILURE,
            format!("{high_count} high-severity anomaly finding(s)"),
        );
    }
    r
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn empty_switch_case_flags_stub_and_respects_intentional() {
        let bad = r#"
void CRender::Screenshot(int mode) {
    switch (mode) {
    case SM_NORMAL:
        do_shot();
        break;
    case SM_FOR_GAMESAVE:
        break;
    default:
        break;
    }
}
"#;
        let stripped = scan::strip_cpp(bad, true);
        let hits = check_empty_switch_cases(
            "src/render/backend_sdl_gpu/SdlGpuScreenshot.cpp",
            bad,
            &stripped,
        );
        assert_eq!(hits.len(), 1);
        assert_eq!(hits[0].rule, "empty-switch-case");
        assert!(hits[0].message.contains("SM_FOR_GAMESAVE"));

        let ok = r#"
void f(int mode) {
    switch (mode) {
    case A:
        run();
        break;
    case B: // intentional no-op
        break;
    }
}
"#;
        let ok_stripped = scan::strip_cpp(ok, true);
        assert!(check_empty_switch_cases("src/engine/f.cpp", ok, &ok_stripped).is_empty());
        // Null backend stubs are ignored.
        assert!(
            check_empty_switch_cases("src/render/backend_null/Null.cpp", bad, &stripped).is_empty()
        );
    }

    #[test]
    fn tls_lambda_capture_flags_direct_ref_and_allows_raw_ptr() {
        let bad = r#"
void RenderRain() {
    thread_local std::vector<int> step_results;
    auto job = [&](int i) {
        step_results[i] = 1;
    };
    xr_parallel_for(0, 10, job);
}
"#;
        let bad_stripped = scan::strip_cpp(bad, true);
        let hits = check_tls_lambda_capture("src/render/dxRain.cpp", &bad_stripped);
        assert_eq!(hits.len(), 1);
        assert_eq!(hits[0].rule, "tls-lambda-capture");

        let good = r#"
void RenderRain() {
    thread_local std::vector<int> step_results;
    int* const results_ptr = step_results.data();
    auto job = [&, results_ptr](int i) {
        results_ptr[i] = 1;
    };
    xr_parallel_for(0, 10, job);
}
"#;
        let good_stripped = scan::strip_cpp(good, true);
        assert!(check_tls_lambda_capture("src/render/dxRain.cpp", &good_stripped).is_empty());
    }

    #[test]
    fn bfs_expands_two_hops_bidirectionally() {
        let files = vec![
            "src/a/a.h".to_string(),
            "src/b/b.cpp".to_string(),
            "src/c/c.cpp".to_string(),
            "src/d/d.cpp".to_string(),
        ];
        let mut stripped = BTreeMap::new();
        stripped.insert("src/a/a.h".to_string(), String::new());
        stripped.insert(
            "src/b/b.cpp".to_string(),
            "#include \"a/a.h\"\n".to_string(),
        );
        stripped.insert(
            "src/c/c.cpp".to_string(),
            "#include \"b/b.cpp\"\n".to_string(),
        );
        stripped.insert(
            "src/d/d.cpp".to_string(),
            "#include \"c/c.cpp\"\n".to_string(),
        );

        let adj = build_include_graph(&files, &stripped);
        let seeds: BTreeSet<String> = ["src/a/a.h".to_string()].into_iter().collect();
        let (dist, per_hop) = expand_bfs(&seeds, &adj, 2);
        assert_eq!(per_hop, vec![1, 1, 1]);
        assert!(dist.contains_key("src/a/a.h"));
        assert!(dist.contains_key("src/b/b.cpp"));
        assert!(dist.contains_key("src/c/c.cpp"));
        assert!(!dist.contains_key("src/d/d.cpp"));
    }

    #[test]
    fn vfs_overlay_parity_detects_missing_font_copy() {
        let tmp = std::env::temp_dir().join(format!("xr-dev-audit-test-{}", std::process::id()));
        let _ = fs::remove_dir_all(&tmp);
        fs::create_dir_all(tmp.join("src/vfs/src")).unwrap();
        fs::create_dir_all(tmp.join("scripts/mac")).unwrap();
        fs::write(
            tmp.join("src/vfs/src/LocatorAPI.cpp"),
            "void mount_fonts_overlay() {}\nvoid mount_shader_overlay() {}\n",
        )
        .unwrap();
        fs::write(
            tmp.join("scripts/mac/package_app.sh"),
            "cp shaders/gpu dst\n",
        )
        .unwrap();
        fs::write(
            tmp.join("src/vfs/src/LocatorAPI_defs.cpp"),
            "FS_Path::FS_Path(pcstr _Root, pcstr _Add) { xr_strcat(temp, _Add); }\n",
        )
        .unwrap();

        let hits = check_vfs_overlay_parity(&tmp);
        assert_eq!(hits.len(), 2);
        let _ = fs::remove_dir_all(&tmp);
    }

    #[test]
    fn vfs_overlay_parity_detects_missing_config_copy() {
        let tmp = std::env::temp_dir().join(format!("xr-dev-audit-cfg-{}", std::process::id()));
        let _ = fs::remove_dir_all(&tmp);
        fs::create_dir_all(tmp.join("src/vfs/src")).unwrap();
        fs::create_dir_all(tmp.join("scripts/mac")).unwrap();
        fs::write(
            tmp.join("src/vfs/src/LocatorAPI.cpp"),
            "void mount_shader_overlay() {}\nvoid mount_fonts_overlay() {}\nvoid mount_config_overlay() {}\n",
        )
        .unwrap();
        fs::write(
            tmp.join("scripts/mac/package_app.sh"),
            "cp shaders/gpu dst\ncp gamedata/fonts dst\n",
        )
        .unwrap();
        fs::write(
            tmp.join("src/vfs/src/LocatorAPI_defs.cpp"),
            "FS_Path::FS_Path(pcstr _Root, pcstr _Add) { if (x != _DELIMITER) xr_strcat(root_buf, DELIMITER); xr_strcat(temp, _Add); }\n",
        )
        .unwrap();

        let hits = check_vfs_overlay_parity(&tmp);
        assert_eq!(hits.len(), 1);
        assert!(hits[0].message.contains("gamedata/configs"));
        let _ = fs::remove_dir_all(&tmp);
    }

    #[test]
    fn vfs_overlay_parity_detects_missing_scripts_copy() {
        let tmp = std::env::temp_dir().join(format!("xr-dev-audit-scr-{}", std::process::id()));
        let _ = fs::remove_dir_all(&tmp);
        fs::create_dir_all(tmp.join("src/vfs/src")).unwrap();
        fs::create_dir_all(tmp.join("scripts/mac")).unwrap();
        fs::write(
            tmp.join("src/vfs/src/LocatorAPI.cpp"),
            "void mount_shader_overlay() {}\nvoid mount_fonts_overlay() {}\nvoid mount_config_overlay() {}\nvoid mount_scripts_overlay() {}\n",
        )
        .unwrap();
        fs::write(
            tmp.join("scripts/mac/package_app.sh"),
            "cp shaders/gpu dst\ncp gamedata/fonts dst\ncp gamedata/configs dst\n",
        )
        .unwrap();
        fs::write(
            tmp.join("src/vfs/src/LocatorAPI_defs.cpp"),
            "FS_Path::FS_Path(pcstr _Root, pcstr _Add) { if (x != _DELIMITER) xr_strcat(root_buf, DELIMITER); xr_strcat(temp, _Add); }\n",
        )
        .unwrap();

        let hits = check_vfs_overlay_parity(&tmp);
        assert_eq!(hits.len(), 1);
        assert!(hits[0].message.contains("gamedata/scripts"));
        let _ = fs::remove_dir_all(&tmp);
    }
}
