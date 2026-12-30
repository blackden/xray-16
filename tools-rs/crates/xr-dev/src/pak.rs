//! `xr-dev pak verify`: validate OpenXRay gamedata packs (`.ltx`, `.xml`, `.script`).
//!
//! Exit codes:
//! - 0: all checked files pass (with optional `--allowlist` for frozen legacy anomalies)
//! - 1: one or more syntax, encoding, duplicate-ID, tag-balance, or strict-include errors
//! - 2: invalid arguments, missing/non-directory target, or unreadable/invalid allowlist

use std::collections::{BTreeMap, HashMap, HashSet};
use std::fs;
use std::path::{Component, Path, PathBuf};
use std::process::Command;

use serde::{Deserialize, Serialize};
use serde_json::json;

use crate::cli::{PakCommand, PakVerifyArgs};
use crate::report::{EXIT_FAILURE, Report};

const MAX_REPORT_ERRORS: usize = 100;
const MAX_REPORT_INCLUDES: usize = 50;

#[derive(Debug, Clone, Deserialize)]
struct AllowDupStringId {
    file: String,
    lang: String,
    id: String,
    #[serde(default)]
    #[allow(dead_code)]
    reason: Option<String>,
    #[serde(default)]
    #[allow(dead_code)]
    issue: Option<String>,
}

#[derive(Debug, Clone, Deserialize)]
struct AllowXmlTagMismatch {
    file: String,
    open: String,
    close: String,
    #[serde(default)]
    #[allow(dead_code)]
    reason: Option<String>,
    #[serde(default)]
    #[allow(dead_code)]
    issue: Option<String>,
}

#[derive(Debug, Clone, Deserialize)]
struct RawAllowlist {
    version: u32,
    #[serde(default)]
    duplicate_string_ids: Vec<AllowDupStringId>,
    #[serde(default)]
    xml_tag_mismatches: Vec<AllowXmlTagMismatch>,
}

struct AllowlistState {
    dup_ids: Vec<(AllowDupStringId, bool)>,
    tag_mismatches: Vec<(AllowXmlTagMismatch, bool)>,
}

impl AllowlistState {
    fn load(path: &Path) -> Result<Self, String> {
        let content = fs::read_to_string(path)
            .map_err(|e| format!("cannot read allowlist '{}': {e}", path.display()))?;
        let raw: RawAllowlist = serde_json::from_str(&content)
            .map_err(|e| format!("invalid allowlist JSON '{}': {e}", path.display()))?;
        if !matches!(raw.version, 1 | 2) {
            return Err(format!(
                "unsupported allowlist version {} in '{}' (expected 1 or 2)",
                raw.version,
                path.display()
            ));
        }
        Ok(Self {
            dup_ids: raw
                .duplicate_string_ids
                .into_iter()
                .map(|e| (e, false))
                .collect(),
            tag_mismatches: raw
                .xml_tag_mismatches
                .into_iter()
                .map(|e| (e, false))
                .collect(),
        })
    }

    fn match_dup_id(&mut self, rel_file: &str, lang: &str, id: &str) -> bool {
        let mut matched = false;
        for (entry, used) in &mut self.dup_ids {
            if entry.file == rel_file && entry.lang == lang && entry.id == id {
                *used = true;
                matched = true;
            }
        }
        matched
    }

    fn match_tag_mismatch(&mut self, rel_file: &str, open: &str, close: &str) -> bool {
        let mut matched = false;
        for (entry, used) in &mut self.tag_mismatches {
            if entry.file == rel_file && entry.open == open && entry.close == close {
                *used = true;
                matched = true;
            }
        }
        matched
    }
}

/// Total number of frozen anomaly entries in a pak legacy allowlist JSON file.
pub fn allowlist_entry_count(path: &Path) -> Result<usize, String> {
    let state = AllowlistState::load(path)?;
    Ok(state.dup_ids.len() + state.tag_mismatches.len())
}

#[derive(Debug, Clone, Serialize)]
struct PakError {
    file: String,
    kind: &'static str,
    #[serde(skip_serializing_if = "Option::is_none")]
    line: Option<usize>,
    message: String,
}

#[derive(Debug, Clone, Serialize)]
struct UnresolvedInclude {
    file: String,
    line: usize,
    include: String,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum LuaChecker {
    LuaJit,
    Luac51,
    None,
}

impl LuaChecker {
    fn probe() -> Self {
        if let Ok(out) = Command::new("luajit").arg("-v").output()
            && out.status.success()
        {
            return Self::LuaJit;
        }
        if let Ok(out) = Command::new("luac").arg("-v").output()
            && out.status.success()
        {
            let ver = String::from_utf8_lossy(&out.stdout);
            if ver.trim_start().starts_with("Lua 5.1") {
                return Self::Luac51;
            }
        }
        Self::None
    }

    fn label(self) -> &'static str {
        match self {
            Self::LuaJit => "luajit",
            Self::Luac51 => "luac-5.1",
            Self::None => "skipped_lua_check",
        }
    }
}

pub fn run(cwd: &Path, command: &PakCommand) -> Report {
    match command {
        PakCommand::Verify(args) => run_verify(cwd, args),
        PakCommand::UnpackXr(args) => crate::xr_formats::run_unpack_xr(cwd, args),
        PakCommand::PackXr(args) => crate::xr_formats::run_pack_xr(cwd, args),
    }
}

fn run_verify(cwd: &Path, args: &PakVerifyArgs) -> Report {
    let target_dir = if args.dir.is_absolute() {
        args.dir.clone()
    } else {
        cwd.join(&args.dir)
    };
    if !target_dir.is_dir() {
        return Report::usage(
            "pak verify",
            format!(
                "target '{}' does not exist or is not a directory",
                target_dir.display()
            ),
        );
    }

    let mut allowlist = match &args.allowlist {
        Some(p) => {
            let ap = if p.is_absolute() {
                p.clone()
            } else {
                cwd.join(p)
            };
            match AllowlistState::load(&ap) {
                Ok(s) => Some(s),
                Err(e) => return Report::usage("pak verify", e),
            }
        }
        None => None,
    };

    let files = match collect_files(&target_dir) {
        Ok(f) => f,
        Err(e) => return Report::usage("pak verify", e),
    };

    let lua_checker = LuaChecker::probe();
    let mut errors: Vec<PakError> = Vec::new();
    let mut total_errors: usize = 0;
    let mut unresolved_includes: Vec<UnresolvedInclude> = Vec::new();
    let mut total_unresolved: usize = 0;
    let mut allowlisted_count: usize = 0;

    let mut ltx_count: usize = 0;
    let mut xml_count: usize = 0;
    let mut script_count: usize = 0;

    // Language -> set of seen <string id="..."> across configs/text/<lang>/*.xml
    let mut lang_string_ids: HashMap<String, HashSet<String>> = HashMap::new();

    let push_err = |errors: &mut Vec<PakError>,
                    total_errors: &mut usize,
                    file: &str,
                    kind: &'static str,
                    line: Option<usize>,
                    message: String| {
        *total_errors += 1;
        if errors.len() < MAX_REPORT_ERRORS {
            errors.push(PakError {
                file: file.to_string(),
                kind,
                line,
                message,
            });
        }
    };

    for path in &files {
        let rel = rel_slash(&target_dir, path);
        let ext = path
            .extension()
            .and_then(|s| s.to_str())
            .map(str::to_ascii_lowercase);
        match ext.as_deref() {
            Some("ltx") => {
                ltx_count += 1;
                let res = validate_ltx_file(
                    &target_dir,
                    path,
                    &rel,
                    args.strict_utf8,
                    args.strict_includes,
                );
                for inc in res.unresolved_includes {
                    total_unresolved += 1;
                    if unresolved_includes.len() < MAX_REPORT_INCLUDES {
                        unresolved_includes.push(inc);
                    }
                }
                for err in res.errors {
                    push_err(
                        &mut errors,
                        &mut total_errors,
                        &err.file,
                        err.kind,
                        err.line,
                        err.message,
                    );
                }
            }
            Some("xml") => {
                xml_count += 1;
                let res = validate_xml_file(
                    path,
                    &rel,
                    args.strict_utf8,
                    &mut lang_string_ids,
                    allowlist.as_mut(),
                );
                allowlisted_count += res.allowlisted;
                for err in res.errors {
                    push_err(
                        &mut errors,
                        &mut total_errors,
                        &err.file,
                        err.kind,
                        err.line,
                        err.message,
                    );
                }
            }
            Some("script") => {
                script_count += 1;
                let errs = validate_script_file(path, &rel, args.strict_utf8, lua_checker);
                for err in errs {
                    push_err(
                        &mut errors,
                        &mut total_errors,
                        &err.file,
                        err.kind,
                        err.line,
                        err.message,
                    );
                }
            }
            _ => {}
        }
    }

    // Fail if any allowlisted anomaly's file exists in target_dir yet no longer reproduces.
    if let Some(al) = &allowlist {
        for (entry, used) in &al.dup_ids {
            if !*used && target_dir.join(&entry.file).is_file() {
                push_err(
                    &mut errors,
                    &mut total_errors,
                    &entry.file,
                    "stale_allowlist",
                    None,
                    format!(
                        "allowlisted duplicate string id '{}' ({}) no longer reproduces; remove it from allowlist",
                        entry.id, entry.lang
                    ),
                );
            }
        }
        for (entry, used) in &al.tag_mismatches {
            if !*used && target_dir.join(&entry.file).is_file() {
                push_err(
                    &mut errors,
                    &mut total_errors,
                    &entry.file,
                    "stale_allowlist",
                    None,
                    format!(
                        "allowlisted XML tag mismatch <{}>...</{}> no longer reproduces; remove it from allowlist",
                        entry.open, entry.close
                    ),
                );
            }
        }
    }

    let mut report = Report::new("pak verify");
    report.set("dir", args.dir.display().to_string());
    report.set("strict_utf8", args.strict_utf8);
    report.set("strict_includes", args.strict_includes);
    report.set(
        "files_checked",
        json!({
            "ltx": ltx_count,
            "xml": xml_count,
            "script": script_count,
            "total": ltx_count + xml_count + script_count,
        }),
    );
    report.set("lua_check", lua_checker.label());
    report.set("skipped_lua_check", lua_checker == LuaChecker::None);
    report.set("error_count", total_errors);
    report.set("errors", serde_json::to_value(&errors).unwrap_or(json!([])));
    report.set("unresolved_include_count", total_unresolved);
    report.set(
        "unresolved_includes",
        serde_json::to_value(&unresolved_includes).unwrap_or(json!([])),
    );
    if args.allowlist.is_some() {
        report.set("allowlisted_count", allowlisted_count);
    }

    if total_errors > 0 {
        report.fail(
            EXIT_FAILURE,
            format!("pak verify found {total_errors} error(s)"),
        );
    }
    report
}

fn collect_files(root: &Path) -> Result<Vec<PathBuf>, String> {
    let mut out = Vec::new();
    let mut stack = vec![root.to_path_buf()];
    while let Some(dir) = stack.pop() {
        let entries = fs::read_dir(&dir)
            .map_err(|e| format!("cannot read directory '{}': {e}", dir.display()))?;
        let mut children: Vec<PathBuf> =
            entries.filter_map(|e| e.ok().map(|de| de.path())).collect();
        children.sort();
        for p in children {
            if p.is_dir() {
                stack.push(p);
            } else if p.is_file() {
                out.push(p);
            }
        }
    }
    out.sort();
    Ok(out)
}

fn rel_slash(root: &Path, path: &Path) -> String {
    let rel = path.strip_prefix(root).unwrap_or(path);
    rel.components()
        .map(|c| c.as_os_str().to_string_lossy().into_owned())
        .collect::<Vec<_>>()
        .join("/")
}

fn strip_utf8_bom(bytes: &[u8]) -> &[u8] {
    bytes.strip_prefix(b"\xEF\xBB\xBF").unwrap_or(bytes)
}

fn bytes_to_latin1_string(bytes: &[u8]) -> String {
    bytes.iter().map(|&b| char::from(b)).collect()
}

fn validate_text_encoding(bytes: &[u8], strict_utf8: bool) -> Result<String, &'static str> {
    if bytes.contains(&0) {
        return Err("contains NUL byte");
    }
    let stripped = strip_utf8_bom(bytes);
    match std::str::from_utf8(stripped) {
        Ok(s) => Ok(s.to_string()),
        Err(_) if strict_utf8 => Err("invalid UTF-8 under --strict-utf8"),
        Err(_) => Ok(bytes_to_latin1_string(stripped)),
    }
}

struct LtxResult {
    errors: Vec<PakError>,
    unresolved_includes: Vec<UnresolvedInclude>,
}

/// Strip `;` and `//` comments outside double quotes `"..."`, then trim.
fn strip_ltx_comment(line: &str) -> &str {
    let bytes = line.as_bytes();
    let mut in_quotes = false;
    let mut i = 0;
    while i < bytes.len() {
        match bytes[i] {
            b'"' => in_quotes = !in_quotes,
            b';' if !in_quotes => return line[..i].trim(),
            b'/' if !in_quotes && i + 1 < bytes.len() && bytes[i + 1] == b'/' => {
                return line[..i].trim();
            }
            _ => {}
        }
        i += 1;
    }
    line.trim()
}

fn is_safe_relative_include(norm_slash: &str) -> bool {
    if norm_slash.is_empty()
        || norm_slash.starts_with('/')
        || norm_slash.starts_with('\\')
        || norm_slash.contains('\0')
    {
        return false;
    }
    // Reject Windows drive prefixes like C:...
    let bytes = norm_slash.as_bytes();
    if bytes.len() >= 2 && bytes[0].is_ascii_alphabetic() && bytes[1] == b':' {
        return false;
    }
    for comp in Path::new(norm_slash).components() {
        match comp {
            Component::Normal(_) | Component::CurDir => {}
            Component::ParentDir | Component::RootDir | Component::Prefix(_) => return false,
        }
    }
    true
}

fn resolve_ltx_include(root_dir: &Path, file_path: &Path, norm_inc: &str) -> bool {
    let mut candidates = Vec::new();
    if let Some(parent) = file_path.parent() {
        candidates.push(parent.join(norm_inc));
    }
    candidates.push(root_dir.join("configs").join(norm_inc));

    for cand in candidates {
        if norm_inc.contains('*') || norm_inc.contains('?') {
            if let (Some(dir), Some(pat)) =
                (cand.parent(), cand.file_name().and_then(|s| s.to_str()))
                && dir.is_dir()
                && let Ok(entries) = fs::read_dir(dir)
            {
                for entry in entries.flatten() {
                    if entry.path().is_file()
                        && let Some(name) = entry.file_name().to_str()
                        && wildcard_match(pat, name)
                    {
                        return true;
                    }
                }
            }
        } else if cand.is_file() {
            return true;
        }
    }
    false
}

fn wildcard_match(pat: &str, text: &str) -> bool {
    let p: Vec<char> = pat.chars().collect();
    let t: Vec<char> = text.chars().collect();
    let (mut pi, mut ti) = (0usize, 0usize);
    let (mut star_pi, mut star_ti) = (None, 0usize);
    while ti < t.len() {
        if pi < p.len() && (p[pi] == '?' || p[pi].eq_ignore_ascii_case(&t[ti])) {
            pi += 1;
            ti += 1;
        } else if pi < p.len() && p[pi] == '*' {
            star_pi = Some(pi);
            star_ti = ti;
            pi += 1;
        } else if let Some(sp) = star_pi {
            pi = sp + 1;
            star_ti += 1;
            ti = star_ti;
        } else {
            return false;
        }
    }
    while pi < p.len() && p[pi] == '*' {
        pi += 1;
    }
    pi == p.len()
}

fn validate_ltx_file(
    root_dir: &Path,
    path: &Path,
    rel: &str,
    strict_utf8: bool,
    strict_includes: bool,
) -> LtxResult {
    let mut errors = Vec::new();
    let mut unresolved_includes = Vec::new();

    let bytes = match fs::read(path) {
        Ok(b) => b,
        Err(e) => {
            errors.push(PakError {
                file: rel.to_string(),
                kind: "io",
                line: None,
                message: format!("cannot read file: {e}"),
            });
            return LtxResult {
                errors,
                unresolved_includes,
            };
        }
    };

    let text = match validate_text_encoding(&bytes, strict_utf8) {
        Ok(t) => t,
        Err(msg) => {
            errors.push(PakError {
                file: rel.to_string(),
                kind: "encoding",
                line: None,
                message: msg.to_string(),
            });
            return LtxResult {
                errors,
                unresolved_includes,
            };
        }
    };

    let mut seen_sections: BTreeMap<String, usize> = BTreeMap::new();

    for (idx, raw_line) in text.lines().enumerate() {
        let line_no = idx + 1;
        let line = strip_ltx_comment(raw_line.trim());
        if line.is_empty() {
            continue;
        }

        if let Some(rest) = line.strip_prefix("#include")
            && (rest.is_empty() || rest.starts_with(char::is_whitespace) || rest.starts_with('"'))
        {
            let rest = rest.trim_start();
            let Some(after_open) = rest.strip_prefix('"') else {
                errors.push(PakError {
                    file: rel.to_string(),
                    kind: "ltx_include",
                    line: Some(line_no),
                    message: "malformed #include directive: missing opening quote".to_string(),
                });
                continue;
            };
            let Some(end_q) = after_open.find('"') else {
                errors.push(PakError {
                    file: rel.to_string(),
                    kind: "ltx_include",
                    line: Some(line_no),
                    message: "malformed #include directive: unclosed quote".to_string(),
                });
                continue;
            };
            let raw_inc = &after_open[..end_q];
            let norm_inc = raw_inc.replace('\\', "/");
            if !is_safe_relative_include(&norm_inc) {
                errors.push(PakError {
                    file: rel.to_string(),
                    kind: "ltx_include",
                    line: Some(line_no),
                    message: format!("unsafe #include path '{raw_inc}'"),
                });
                continue;
            }
            if !resolve_ltx_include(root_dir, path, &norm_inc) {
                unresolved_includes.push(UnresolvedInclude {
                    file: rel.to_string(),
                    line: line_no,
                    include: raw_inc.to_string(),
                });
                if strict_includes {
                    errors.push(PakError {
                        file: rel.to_string(),
                        kind: "ltx_unresolved_include",
                        line: Some(line_no),
                        message: format!("unresolved #include \"{raw_inc}\""),
                    });
                }
            }
            continue;
        }

        if line.starts_with('[') {
            let Some(close_idx) = line.find(']') else {
                errors.push(PakError {
                    file: rel.to_string(),
                    kind: "ltx_section",
                    line: Some(line_no),
                    message: format!("unclosed section header '{line}'"),
                });
                continue;
            };
            let sec_raw = line[1..close_idx].trim();
            if sec_raw.is_empty() {
                errors.push(PakError {
                    file: rel.to_string(),
                    kind: "ltx_section",
                    line: Some(line_no),
                    message: "empty section name '[]'".to_string(),
                });
                continue;
            }
            let sec_key = sec_raw.to_ascii_lowercase();
            if let Some(prev_line) = seen_sections.get(&sec_key) {
                errors.push(PakError {
                    file: rel.to_string(),
                    kind: "ltx_duplicate_section",
                    line: Some(line_no),
                    message: format!(
                        "duplicate section '[{sec_raw}]' (previously defined at line {prev_line})"
                    ),
                });
            } else {
                seen_sections.insert(sec_key, line_no);
            }
        }
    }

    LtxResult {
        errors,
        unresolved_includes,
    }
}

struct XmlResult {
    errors: Vec<PakError>,
    allowlisted: usize,
}

fn extract_xml_declared_encoding(head_latin1: &str) -> Option<String> {
    let trimmed = head_latin1.trim_start();
    let decl_start = trimmed.strip_prefix("<?xml")?;
    let decl_end = decl_start.find("?>")?;
    let decl = &decl_start[..decl_end];
    extract_attr(decl, "encoding").map(|s| s.to_ascii_lowercase())
}

fn is_single_byte_win_encoding(enc: &str) -> bool {
    matches!(
        enc,
        "windows-1250" | "windows-1251" | "windows-1252" | "cp1250" | "cp1251" | "cp1252"
    )
}

fn extract_lang_from_rel(rel: &str) -> Option<String> {
    let rest = rel.strip_prefix("configs/text/")?;
    let (lang, _) = rest.split_once('/')?;
    if lang.is_empty() {
        None
    } else {
        Some(lang.to_string())
    }
}

/// Extract attribute `name="val"`, `name='val'`, or unquoted `name=val` from inside a tag.
fn extract_attr<'a>(inside: &'a str, target_name: &str) -> Option<&'a str> {
    let bytes = inside.as_bytes();
    let mut i = 0;
    while i < bytes.len() {
        // Skip whitespace or '/'
        while i < bytes.len() && (bytes[i].is_ascii_whitespace() || bytes[i] == b'/') {
            i += 1;
        }
        if i >= bytes.len() {
            break;
        }
        // Read identifier/token
        let name_start = i;
        while i < bytes.len()
            && !bytes[i].is_ascii_whitespace()
            && bytes[i] != b'='
            && bytes[i] != b'/'
        {
            i += 1;
        }
        let attr_name = &inside[name_start..i];
        while i < bytes.len() && bytes[i].is_ascii_whitespace() {
            i += 1;
        }
        if i < bytes.len() && bytes[i] == b'=' {
            i += 1;
            while i < bytes.len() && bytes[i].is_ascii_whitespace() {
                i += 1;
            }
            if i >= bytes.len() {
                break;
            }
            let val = if bytes[i] == b'"' || bytes[i] == b'\'' {
                let quote = bytes[i];
                i += 1;
                let v_start = i;
                while i < bytes.len() && bytes[i] != quote {
                    i += 1;
                }
                let v = &inside[v_start..i];
                if i < bytes.len() {
                    i += 1;
                }
                v
            } else {
                let v_start = i;
                while i < bytes.len() && !bytes[i].is_ascii_whitespace() && bytes[i] != b'/' {
                    i += 1;
                }
                &inside[v_start..i]
            };
            if attr_name.eq_ignore_ascii_case(target_name) {
                return Some(val);
            }
        }
    }
    None
}

fn validate_xml_file(
    path: &Path,
    rel: &str,
    strict_utf8: bool,
    lang_string_ids: &mut HashMap<String, HashSet<String>>,
    mut allowlist: Option<&mut AllowlistState>,
) -> XmlResult {
    let mut errors = Vec::new();
    let mut allowlisted = 0;

    let bytes = match fs::read(path) {
        Ok(b) => b,
        Err(e) => {
            errors.push(PakError {
                file: rel.to_string(),
                kind: "io",
                line: None,
                message: format!("cannot read file: {e}"),
            });
            return XmlResult {
                errors,
                allowlisted,
            };
        }
    };

    if bytes.contains(&0) {
        errors.push(PakError {
            file: rel.to_string(),
            kind: "encoding",
            line: None,
            message: "contains NUL byte".to_string(),
        });
        return XmlResult {
            errors,
            allowlisted,
        };
    }

    let stripped = strip_utf8_bom(&bytes);
    let head_end = stripped.len().min(512);
    let head_latin1 = bytes_to_latin1_string(&stripped[..head_end]);
    let decl_enc = extract_xml_declared_encoding(&head_latin1);

    let utf8_ok = std::str::from_utf8(stripped);
    let text = if strict_utf8 {
        match utf8_ok {
            Ok(s) => s.to_string(),
            Err(_) => {
                errors.push(PakError {
                    file: rel.to_string(),
                    kind: "encoding",
                    line: None,
                    message: "invalid UTF-8 under --strict-utf8".to_string(),
                });
                return XmlResult {
                    errors,
                    allowlisted,
                };
            }
        }
    } else {
        match decl_enc.as_deref() {
            Some(enc) if is_single_byte_win_encoding(enc) => match utf8_ok {
                Ok(s) => s.to_string(),
                Err(_) => bytes_to_latin1_string(stripped),
            },
            Some("utf-8") | Some("utf8") | None | Some(_) => match utf8_ok {
                Ok(s) => s.to_string(),
                Err(_) => {
                    errors.push(PakError {
                        file: rel.to_string(),
                        kind: "encoding",
                        line: None,
                        message: match decl_enc {
                            Some(enc) => format!("invalid UTF-8 (declared encoding='{enc}')"),
                            None => {
                                "invalid UTF-8 (no windows-125x XML encoding declared)".to_string()
                            }
                        },
                    });
                    return XmlResult {
                        errors,
                        allowlisted,
                    };
                }
            },
        }
    };

    // Strip `#include` preprocessor lines while preserving line numbers.
    let mut preprocessed = String::with_capacity(text.len());
    for raw_line in text.split('\n') {
        if raw_line.trim_start().starts_with("#include") {
            preprocessed.push('\n');
        } else {
            preprocessed.push_str(raw_line);
            preprocessed.push('\n');
        }
    }

    let lang_opt = extract_lang_from_rel(rel);
    let mut stack: Vec<(String, usize)> = Vec::new();
    let bytes_pp = preprocessed.as_bytes();
    let n = bytes_pp.len();
    let mut i = 0usize;
    let mut line = 1usize;

    while i < n {
        if bytes_pp[i] == b'\n' {
            line += 1;
            i += 1;
            continue;
        }
        if bytes_pp[i] != b'<' {
            i += 1;
            continue;
        }

        // Comment: <!-- ... --> (non-nested, stops at first -->)
        if preprocessed[i..].starts_with("<!--") {
            let start_line = line;
            let search_from = i + 4;
            if let Some(rel_end) = preprocessed[search_from..].find("-->") {
                let end = search_from + rel_end + 3;
                line += bytes_pp[i..end].iter().filter(|&&b| b == b'\n').count();
                i = end;
                continue;
            } else {
                errors.push(PakError {
                    file: rel.to_string(),
                    kind: "xml_comment",
                    line: Some(start_line),
                    message: "unclosed XML comment '<!--'".to_string(),
                });
                return XmlResult {
                    errors,
                    allowlisted,
                };
            }
        }

        // Processing instruction: <? ... ?>
        if preprocessed[i..].starts_with("<?") {
            let start_line = line;
            let search_from = i + 2;
            if let Some(rel_end) = preprocessed[search_from..].find("?>") {
                let end = search_from + rel_end + 2;
                line += bytes_pp[i..end].iter().filter(|&&b| b == b'\n').count();
                i = end;
                continue;
            } else {
                errors.push(PakError {
                    file: rel.to_string(),
                    kind: "xml_syntax",
                    line: Some(start_line),
                    message: "unclosed processing instruction '<?'".to_string(),
                });
                return XmlResult {
                    errors,
                    allowlisted,
                };
            }
        }

        // CDATA: <![CDATA[ ... ]]>
        if preprocessed[i..].starts_with("<![CDATA[") {
            let start_line = line;
            let search_from = i + 9;
            if let Some(rel_end) = preprocessed[search_from..].find("]]>") {
                let end = search_from + rel_end + 3;
                line += bytes_pp[i..end].iter().filter(|&&b| b == b'\n').count();
                i = end;
                continue;
            } else {
                errors.push(PakError {
                    file: rel.to_string(),
                    kind: "xml_syntax",
                    line: Some(start_line),
                    message: "unclosed CDATA section".to_string(),
                });
                return XmlResult {
                    errors,
                    allowlisted,
                };
            }
        }

        // Declaration <!...>
        if preprocessed[i..].starts_with("<!") {
            let start_line = line;
            let mut j = i + 2;
            let mut quote: Option<u8> = None;
            while j < n {
                let b = bytes_pp[j];
                if let Some(q) = quote {
                    if b == q {
                        quote = None;
                    }
                } else if b == b'"' || b == b'\'' {
                    quote = Some(b);
                } else if b == b'>' {
                    break;
                }
                j += 1;
            }
            if j >= n {
                errors.push(PakError {
                    file: rel.to_string(),
                    kind: "xml_syntax",
                    line: Some(start_line),
                    message: "unclosed '<!' declaration".to_string(),
                });
                return XmlResult {
                    errors,
                    allowlisted,
                };
            }
            line += bytes_pp[i..=j].iter().filter(|&&b| b == b'\n').count();
            i = j + 1;
            continue;
        }

        // Regular tag <...>
        let start_line = line;
        let mut j = i + 1;
        let mut quote: Option<u8> = None;
        while j < n {
            let b = bytes_pp[j];
            if let Some(q) = quote {
                if b == q {
                    quote = None;
                }
            } else if b == b'"' || b == b'\'' {
                quote = Some(b);
            } else if b == b'>' {
                break;
            }
            j += 1;
        }
        if j >= n {
            errors.push(PakError {
                file: rel.to_string(),
                kind: "xml_syntax",
                line: Some(start_line),
                message: "unclosed '<' tag".to_string(),
            });
            return XmlResult {
                errors,
                allowlisted,
            };
        }

        let inside = preprocessed[i + 1..j].trim();
        line += bytes_pp[i..=j].iter().filter(|&&b| b == b'\n').count();
        i = j + 1;

        if inside.is_empty() {
            errors.push(PakError {
                file: rel.to_string(),
                kind: "xml_syntax",
                line: Some(start_line),
                message: "empty '<>' tag".to_string(),
            });
            continue;
        }

        if let Some(close_rest) = inside.strip_prefix('/') {
            let close_name = close_rest.trim().split_whitespace().next().unwrap_or("");
            if close_name.is_empty() {
                errors.push(PakError {
                    file: rel.to_string(),
                    kind: "xml_syntax",
                    line: Some(start_line),
                    message: "empty closing tag '</>'".to_string(),
                });
                continue;
            }
            if let Some((open_name, _)) = stack.last() {
                if open_name == close_name {
                    stack.pop();
                } else if let Some(al) = allowlist.as_deref_mut()
                    && al.match_tag_mismatch(rel, open_name, close_name)
                {
                    allowlisted += 1;
                    stack.pop();
                } else {
                    errors.push(PakError {
                        file: rel.to_string(),
                        kind: "xml_tag_mismatch",
                        line: Some(start_line),
                        message: format!(
                            "mismatched closing tag '</{close_name}>' (expected '</{open_name}>')"
                        ),
                    });
                    if let Some(pos) = stack.iter().rposition(|(name, _)| name == close_name) {
                        stack.truncate(pos);
                    }
                }
            } else {
                errors.push(PakError {
                    file: rel.to_string(),
                    kind: "xml_tag_mismatch",
                    line: Some(start_line),
                    message: format!("unexpected closing tag '</{close_name}>' with empty stack"),
                });
            }
        } else {
            let self_closing = inside.ends_with('/');
            let tag_name = inside
                .trim_end_matches('/')
                .split_whitespace()
                .next()
                .unwrap_or("");
            if tag_name.is_empty() {
                errors.push(PakError {
                    file: rel.to_string(),
                    kind: "xml_syntax",
                    line: Some(start_line),
                    message: "missing tag name".to_string(),
                });
                continue;
            }

            if tag_name == "string"
                && let Some(lang) = &lang_opt
                && let Some(id_val) = extract_attr(inside, "id")
            {
                let set = lang_string_ids.entry(lang.clone()).or_default();
                if !set.insert(id_val.to_string()) {
                    if let Some(al) = allowlist.as_deref_mut()
                        && al.match_dup_id(rel, lang, id_val)
                    {
                        allowlisted += 1;
                    } else {
                        errors.push(PakError {
                            file: rel.to_string(),
                            kind: "xml_duplicate_string_id",
                            line: Some(start_line),
                            message: format!(
                                "duplicate <string id=\"{id_val}\"> in language '{lang}'"
                            ),
                        });
                    }
                }
            }

            if !self_closing {
                stack.push((tag_name.to_string(), start_line));
            }
        }
    }

    if let Some((open_name, open_line)) = stack.last() {
        errors.push(PakError {
            file: rel.to_string(),
            kind: "xml_unclosed_tag",
            line: Some(*open_line),
            message: format!(
                "unclosed XML tag '<{open_name}>' ({} unclosed tag(s) at EOF)",
                stack.len()
            ),
        });
    }

    XmlResult {
        errors,
        allowlisted,
    }
}

fn validate_script_file(
    path: &Path,
    rel: &str,
    strict_utf8: bool,
    lua_checker: LuaChecker,
) -> Vec<PakError> {
    let mut errors = Vec::new();
    let bytes = match fs::read(path) {
        Ok(b) => b,
        Err(e) => {
            errors.push(PakError {
                file: rel.to_string(),
                kind: "io",
                line: None,
                message: format!("cannot read file: {e}"),
            });
            return errors;
        }
    };

    if let Err(msg) = validate_text_encoding(&bytes, strict_utf8) {
        errors.push(PakError {
            file: rel.to_string(),
            kind: "encoding",
            line: None,
            message: msg.to_string(),
        });
        return errors;
    }

    match lua_checker {
        LuaChecker::LuaJit => {
            let null_sink = if cfg!(windows) { "NUL" } else { "/dev/null" };
            match Command::new("luajit")
                .arg("-bl")
                .arg(path)
                .arg(null_sink)
                .output()
            {
                Ok(out) if !out.status.success() => {
                    let msg = String::from_utf8_lossy(&out.stderr).trim().to_string();
                    errors.push(PakError {
                        file: rel.to_string(),
                        kind: "lua_syntax",
                        line: None,
                        message: if msg.is_empty() {
                            "luajit bytecode check failed".to_string()
                        } else {
                            msg
                        },
                    });
                }
                Err(e) => {
                    errors.push(PakError {
                        file: rel.to_string(),
                        kind: "lua_syntax",
                        line: None,
                        message: format!("failed to run luajit: {e}"),
                    });
                }
                Ok(_) => {}
            }
        }
        LuaChecker::Luac51 => match Command::new("luac").arg("-p").arg(path).output() {
            Ok(out) if !out.status.success() => {
                let msg = String::from_utf8_lossy(&out.stderr).trim().to_string();
                errors.push(PakError {
                    file: rel.to_string(),
                    kind: "lua_syntax",
                    line: None,
                    message: if msg.is_empty() {
                        "luac 5.1 syntax check failed".to_string()
                    } else {
                        msg
                    },
                });
            }
            Err(e) => {
                errors.push(PakError {
                    file: rel.to_string(),
                    kind: "lua_syntax",
                    line: None,
                    message: format!("failed to run luac: {e}"),
                });
            }
            Ok(_) => {}
        },
        LuaChecker::None => {}
    }

    errors.extend(check_script_autodelete_leaks(&bytes, rel));
    errors
}

/// Strip Lua comments (`--[[ ... ]]` and `-- ...`) while keeping line breaks so
/// returned line numbers remain 1-based against the original file.
fn strip_lua_comments(text: &str) -> Vec<(usize, String)> {
    let bytes = text.as_bytes();
    let n = bytes.len();
    let mut i = 0usize;
    let mut line = 1usize;
    let mut cur_line = String::new();
    let mut out = Vec::new();

    while i < n {
        if bytes[i] == b'\n' {
            let trimmed = cur_line.trim();
            if !trimmed.is_empty() {
                out.push((line, trimmed.to_string()));
            }
            cur_line.clear();
            line += 1;
            i += 1;
            continue;
        }
        if bytes[i] == b'-' && i + 1 < n && bytes[i + 1] == b'-' {
            // Check for Lua long-bracket comment `--[=[ ... ]=]`.
            let mut eqs = None;
            if i + 2 < n && bytes[i + 2] == b'[' {
                let mut k = i + 3;
                while k < n && bytes[k] == b'=' {
                    k += 1;
                }
                if k < n && bytes[k] == b'[' {
                    eqs = Some(k - (i + 3));
                    i = k + 1;
                }
            }
            if let Some(eq_count) = eqs {
                let mut close = String::with_capacity(eq_count + 2);
                close.push(']');
                for _ in 0..eq_count {
                    close.push('=');
                }
                close.push(']');
                let close_bytes = close.as_bytes();
                while i < n {
                    if i + close_bytes.len() <= n && &bytes[i..i + close_bytes.len()] == close_bytes
                    {
                        i += close_bytes.len();
                        break;
                    }
                    if bytes[i] == b'\n' {
                        let trimmed = cur_line.trim();
                        if !trimmed.is_empty() {
                            out.push((line, trimmed.to_string()));
                        }
                        cur_line.clear();
                        line += 1;
                    }
                    i += 1;
                }
                continue;
            }
            // Single-line comment: skip to end of line.
            while i < n && bytes[i] != b'\n' {
                i += 1;
            }
            continue;
        }
        if let Some(ch) = text[i..].chars().next() {
            cur_line.push(ch);
            i += ch.len_utf8();
        } else {
            break;
        }
    }
    let trimmed = cur_line.trim();
    if !trimmed.is_empty() {
        out.push((line, trimmed.to_string()));
    }
    out
}

fn check_script_autodelete_leaks(bytes: &[u8], rel: &str) -> Vec<PakError> {
    let text = String::from_utf8_lossy(bytes);
    let code_lines = strip_lua_comments(&text);
    let mut errors = Vec::new();
    for (idx, (line_no, code)) in code_lines.iter().enumerate() {
        let compact: String = code.chars().filter(|c| !c.is_whitespace()).collect();
        if !compact.contains(":SetAutoDelete(false)") {
            continue;
        }
        let window_end = (idx + 1 + 5).min(code_lines.len());
        let restored = code_lines[idx + 1..window_end].iter().any(|(_, next_code)| {
            let next_compact: String = next_code.chars().filter(|c| !c.is_whitespace()).collect();
            if next_compact.contains(":SetAutoDelete(true)") {
                return true;
            }
            if let Some(pos) = next_compact.find(":AddWindow(")
                && let Some(end) = next_compact[pos..].find(')')
            {
                let args = &next_compact[pos + ":AddWindow(".len()..pos + end];
                return args.split(',').any(|a| a == "true");
            }
            false
        });
        if !restored {
            errors.push(PakError {
                file: rel.to_string(),
                kind: "ui_autodelete_leak",
                line: Some(*line_no),
                message: "widget SetAutoDelete(false) without restoring C++ parent ownership (SetAutoDelete(true) or AddWindow(..., true))".to_string(),
            });
        }
    }
    errors
}

#[cfg(test)]
mod tests {
    use super::*;

    fn temp_pak_dir(tag: &str) -> PathBuf {
        let d = std::env::temp_dir().join(format!("xr-dev-pak-{tag}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&d);
        fs::create_dir_all(&d).unwrap();
        d
    }

    fn verify(
        dir: &Path,
        strict_utf8: bool,
        strict_includes: bool,
        allowlist: Option<PathBuf>,
    ) -> Report {
        run_verify(
            dir,
            &PakVerifyArgs {
                dir: dir.to_path_buf(),
                strict_utf8,
                strict_includes,
                allowlist,
            },
        )
    }

    #[test]
    fn missing_dir_is_exit_2() {
        let base = temp_pak_dir("missing");
        let missing = base.join("nope");
        let r = verify(&missing, false, false, None);
        assert_eq!(r.exit_code, crate::report::EXIT_USAGE);
        fs::remove_dir_all(&base).unwrap();
    }

    #[test]
    fn valid_ltx_xml_script_and_overlay_includes_pass_without_strict_includes() {
        let d = temp_pak_dir("valid");
        fs::create_dir_all(d.join("configs/text/eng")).unwrap();
        fs::create_dir_all(d.join("configs/ui")).unwrap();
        fs::create_dir_all(d.join("scripts")).unwrap();

        fs::write(
            d.join("configs/system.ltx"),
            b"; [broken_in_comment\n\
              // [also_in_comment\n\
              #include \"missing_base.ltx\"\n\
              [actor]:base_actor ; trailing comment\n\
              [00:00:00]\n\
              foo = \"a;b\"\n",
        )
        .unwrap();
        fs::write(
            d.join("configs/ui/hud.xml"),
            b"<?xml version=\"1.0\" encoding=\"utf-8\"?>\n\
              #include \"ui\\missing_ui.xml\"\n\
              <w>\n\
                <!-- outer <!-- inner -->\n\
                <main x=0 y=0 width=1024 height=768/>\n\
              </w>\n",
        )
        .unwrap();
        fs::write(
            d.join("configs/text/eng/ui.xml"),
            b"<?xml version=\"1.0\" encoding=\"windows-1251\"?>\n\
              <string_table>\n\
                <string id=\"st_ok\"><text>\xef\xf0\xe8\xe2\xe5\xf2</text></string>\n\
              </string_table>\n",
        )
        .unwrap();
        fs::write(
            d.join("scripts/test.script"),
            b"-- \xef\xf0\xe8\xe2\xe5\xf2\nfunction f() return 1 end\n",
        )
        .unwrap();

        let r = verify(&d, false, false, None);
        assert_eq!(r.exit_code, 0, "{r:?}");
        assert_eq!(r.details["unresolved_include_count"], 1);

        // --strict-includes fails on unresolved #include
        let r_inc = verify(&d, false, true, None);
        assert_eq!(r_inc.exit_code, EXIT_FAILURE);

        // --strict-utf8 fails on CP1251 bytes in XML/script
        let r_u8 = verify(&d, true, false, None);
        assert_eq!(r_u8.exit_code, EXIT_FAILURE);

        fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn broken_ltx_section_and_duplicate_section_fail() {
        let d = temp_pak_dir("badltx");
        fs::create_dir_all(d.join("configs")).unwrap();
        fs::write(d.join("configs/bad.ltx"), b"[unclosed\n[dup]:a\n[DUP]:b\n").unwrap();

        let r = verify(&d, false, false, None);
        assert_eq!(r.exit_code, EXIT_FAILURE);
        assert_eq!(r.details["error_count"], 2);
        fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn broken_ltx_include_escape_and_unbalanced_quotes_fail() {
        let d = temp_pak_dir("badinc");
        fs::create_dir_all(d.join("configs")).unwrap();
        fs::write(
            d.join("configs/bad.ltx"),
            b"#include \"../secret.ltx\"\n#include \"unclosed.ltx\n",
        )
        .unwrap();

        let r = verify(&d, false, false, None);
        assert_eq!(r.exit_code, EXIT_FAILURE);
        assert_eq!(r.details["error_count"], 2);
        fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn broken_xml_tags_and_duplicate_string_ids_fail_unless_allowlisted() {
        let d = temp_pak_dir("badxml");
        fs::create_dir_all(d.join("configs/text/ger")).unwrap();
        fs::create_dir_all(d.join("configs/ui")).unwrap();

        fs::write(
            d.join("configs/text/ger/a.xml"),
            b"<string_table><string id=\"x\"><text>1</text></string></string_table>",
        )
        .unwrap();
        fs::write(
            d.join("configs/text/ger/b.xml"),
            b"<string_table><string id=\"x\"><text>2</text></string></string_table>",
        )
        .unwrap();
        fs::write(d.join("configs/ui/m.xml"), b"<_window><item/></window>").unwrap();

        // Default strict run fails on both anomalies (dup id + mismatch + resulting unclosed _window).
        let r = verify(&d, false, false, None);
        assert_eq!(r.exit_code, EXIT_FAILURE);
        assert_eq!(r.details["error_count"], 3);

        // Explicit allowlist permits exact known anomalies.
        let allow_path = d.join("allow.json");
        fs::write(
            &allow_path,
            r#"{
              "version": 1,
              "duplicate_string_ids": [
                { "file": "configs/text/ger/b.xml", "lang": "ger", "id": "x" }
              ],
              "xml_tag_mismatches": [
                { "file": "configs/ui/m.xml", "open": "_window", "close": "window" }
              ]
            }"#,
        )
        .unwrap();
        let r_allow = verify(&d, false, false, Some(allow_path.clone()));
        assert_eq!(r_allow.exit_code, 0, "{r_allow:?}");
        assert_eq!(r_allow.details["allowlisted_count"], 2);

        // Fixing one anomaly without updating allowlist triggers stale_allowlist failure.
        fs::write(d.join("configs/ui/m.xml"), b"<window><item/></window>").unwrap();
        let r_stale = verify(&d, false, false, Some(allow_path));
        assert_eq!(r_stale.exit_code, EXIT_FAILURE);
        assert_eq!(r_stale.details["errors"][0]["kind"], "stale_allowlist");

        fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn nul_byte_in_script_fails() {
        let d = temp_pak_dir("nulscript");
        fs::create_dir_all(d.join("scripts")).unwrap();
        fs::write(d.join("scripts/bad.script"), b"local x = 1\0").unwrap();
        let r = verify(&d, false, false, None);
        assert_eq!(r.exit_code, EXIT_FAILURE);
        assert_eq!(r.details["errors"][0]["kind"], "encoding");
        fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn allowlist_v2_metadata_and_entry_count() {
        let d = temp_pak_dir("al_v2");
        let path = d.join("allow.json");
        fs::write(
            &path,
            r##"{
              "version": 2,
              "duplicate_string_ids": [
                { "file": "configs/text/ger/a.xml", "lang": "ger", "id": "cze", "reason": "legacy upstream", "issue": "#129" }
              ],
              "xml_tag_mismatches": [
                { "file": "configs/ui/a.xml", "open": "_window", "close": "window", "reason": "legacy CS style" }
              ]
            }"##,
        )
        .unwrap();
        assert_eq!(allowlist_entry_count(&path).unwrap(), 2);

        fs::write(&path, r#"{"version": 3}"#).unwrap();
        assert!(allowlist_entry_count(&path).unwrap_err().contains("expected 1 or 2"));
        fs::remove_dir_all(&d).unwrap();
    }

    #[test]
    fn set_autodelete_false_without_restore_fails() {
        let d = temp_pak_dir("autodel");
        fs::create_dir_all(d.join("scripts")).unwrap();

        fs::write(
            d.join("scripts/legacy_leak.script"),
            b"function f(self, j)\n\
              \tself.scroll_v:AddWindow(j.control, true)\n\
              \tj.control:SetAutoDelete(false)\n\
              end\n",
        )
        .unwrap();
        let r_bad = verify(&d, false, false, None);
        assert_eq!(r_bad.exit_code, EXIT_FAILURE);
        assert_eq!(r_bad.details["errors"][0]["kind"], "ui_autodelete_leak");
        assert_eq!(r_bad.details["errors"][0]["line"], 3);

        fs::remove_file(d.join("scripts/legacy_leak.script")).unwrap();
        fs::write(
            d.join("scripts/reparent_ok.script"),
            b"function f(self, j)\n\
              \t-- j.control:SetAutoDelete(false)\n\
              \tj.control:SetAutoDelete(false)\n\
              \tself.m_preconditions_pool:DetachChild(j.control)\n\
              \tself.scroll_v:AddWindow(j.control, true)\n\
              \tj.control:SetAutoDelete(false)\n\
              \tself.scroll_v:RemoveWindow(j.control)\n\
              \tj.control:SetAutoDelete(true)\n\
              end\n",
        )
        .unwrap();
        let r_ok = verify(&d, false, false, None);
        assert_eq!(r_ok.exit_code, 0, "{r_ok:?}");
        fs::remove_dir_all(&d).unwrap();
    }
}
