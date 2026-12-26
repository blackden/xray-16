//! `xr-dev atlas`: deterministic architecture, technical-debt, shader, binary
//! format, and dead-ballast map for OpenXRay, plus `docs/ATLAS.md` generation
//! and freshness verification (`--check`).
//!
//! Determinism invariant: never embeds wall-clock timestamps or `HEAD` SHAs into
//! the generated Markdown so `xr-dev atlas --check` stays clean after commit.
//!
//! Exit codes:
//! - 0: summary printed, `docs/ATLAS.md` written, or `--check` matches disk
//! - 1: `--check` found missing or stale `docs/ATLAS.md`
//! - 2: usage error (not an OpenXRay checkout, write failure)

use std::collections::{BTreeMap, BTreeSet};
use std::fmt::Write as _;
use std::fs;
use std::io::Write as _;
use std::path::Path;

use serde::Serialize;
use serde_json::{Value, json};

use crate::cli::AtlasArgs;
use crate::cmake::CmakeModel;
use crate::layers::{self, ModuleDef};
use crate::report::{EXIT_FAILURE, EXIT_USAGE, Report};
use crate::scan::{self, CPP_EXTS};
use crate::util::find_repo_root;

pub const ATLAS_FILE: &str = "docs/ATLAS.md";

const LEGACY_L0_L3_PREFIXES: &[&str] = &[
    "xrCore/",
    "xrCommon/",
    "Common/",
    "xrEngine/",
    "xrUICore/",
    "xrPhysics/",
    "Include/xrRender/",
    "xrRender/",
    "xrScriptEngine/",
    "xrNetServer/",
    "xrSound/",
    "xrCDB/",
    "xrMaterialSystem/",
    "xrParticles/",
    "Layers/xrRender",
    "Layers/xrAPI",
    "Include/xrAPI/",
];

const CANONICAL_L0_L3_PREFIXES: &[&str] = &[
    "core/",
    "vfs/",
    "math/",
    "cdb/",
    "materials/",
    "platform/",
    "audio/",
    "render/",
    "physics/",
    "scripting/",
    "ui_core/",
    "devtools/",
    "engine/",
];

const DEAD_SHADER_DIRS: &[&str] = &["r1", "r2", "r3", "gl"];
const DEAD_SHADER_FILES: &[&str] = &["compile.py"];
const DEAD_MP_SCRIPTS: &[&str] = &[
    "ui_mp_main.script",
    "ui_mm_mp_gamespy.script",
    "ui_mm_mp_localnet.script",
];

const BINARY_FORMAT_PATTERNS: &[(&str, &str, &str)] = &[
    ("gamemtl.xr", "Game materials & interaction pairs", "gamemtl.xr"),
    ("particles.xr", "Particle effects & groups", "particles.xr"),
    ("shaders.xr", "Compiled shader/blender library", "shaders.xr"),
    ("senvironment.xr", "Audio EFX/reverb environments", "senvironment.xr"),
    ("lanims.xr", "Light animation curves", "lanims.xr"),
    ("level.cform", "Static level collision geometry", "level.cform"),
    ("level.geom", "Static level render geometry", "level.geom"),
    ("level.hom", "Hierarchical occlusion mesh", "level.hom"),
    ("level.som", "Sound occlusion mesh", "level.som"),
    ("level.details", "Detail grass/foliage placement", "level.details"),
    ("level.ai", "Static AI navigation graph", "level.ai"),
    ("level.gct", "Game/AI level cross table", "level.gct"),
    ("level.spawn", "Level spawn entities", "level.spawn"),
    ("game.spawn", "Global A-Life spawn archive", "game.spawn"),
    (".ogf", "Object geometry format meshes", ".ogf"),
    (".omf", "Skeletal motion animations", ".omf"),
    (".dm", "Detail object meshes", ".dm"),
    (".anm", "Camera/object animations", ".anm"),
    (".ogg", "Ogg Vorbis audio (+ legacy binary comment)", ".ogg"),
    (".thm", "Texture metadata descriptors", ".thm"),
    (".db / .xdb", "Packed game data archives", ".xdb"),
    (".scop", "Call of Pripyat savegame snapshots", ".scop"),
];

#[derive(Debug, Clone, Default, Serialize)]
pub struct MarkerCounts {
    pub cpp20: u64,
    pub win32_types: u64,
    pub luabind_fastdelegate: u64,
    pub net_packet_cse: u64,
    pub if_zero: u64,
    pub todo_fixme: u64,
}

impl MarkerCounts {
    fn add(&mut self, other: &Self) {
        self.cpp20 += other.cpp20;
        self.win32_types += other.win32_types;
        self.luabind_fastdelegate += other.luabind_fastdelegate;
        self.net_packet_cse += other.net_packet_cse;
        self.if_zero += other.if_zero;
        self.todo_fixme += other.todo_fixme;
    }
}

#[derive(Debug, Clone, Serialize)]
pub struct ModuleStats {
    pub id: String,
    pub layer: u8,
    pub group: String,
    pub files: u64,
    pub lines: u64,
    pub cmake_targets: Vec<String>,
    pub ctest_targets: Vec<String>,
    pub markers: MarkerCounts,
}

#[derive(Debug, Clone, Default, Serialize)]
pub struct BridgeStats {
    pub legacy_total: u64,
    pub canonical_total: u64,
    pub legacy_by_prefix: BTreeMap<String, u64>,
    pub canonical_by_prefix: BTreeMap<String, u64>,
}

#[derive(Debug, Clone, Default, Serialize)]
pub struct MultithreadStats {
    pub total: u64,
    pub task_scheduler: u64,
    pub xr_parallel_for: u64,
    pub parallel_for: u64,
    pub seq_frame_mt: u64,
    pub by_module: BTreeMap<String, u64>,
}

#[derive(Debug, Clone, Serialize)]
pub struct ShaderCorpusEntry {
    pub name: String,
    pub files: u64,
    pub lines: u64,
    pub active: bool,
}

#[derive(Debug, Clone, Serialize)]
pub struct BinaryFormatEntry {
    pub format: String,
    pub description: String,
    pub readers: Vec<String>,
}

#[derive(Debug, Clone, Default, Serialize)]
pub struct DeadBallast {
    pub total_files: u64,
    pub total_lines: u64,
    pub shader_dirs: BTreeMap<String, u64>,
    pub shader_files: Vec<String>,
    pub mp_scripts: Vec<String>,
}

#[derive(Debug, Clone, Serialize)]
pub struct ContourSummary {
    pub src_files: u64,
    pub src_lines: u64,
    pub tests_files: u64,
    pub tests_lines: u64,
    pub gamedata_files: u64,
    pub gamedata_lines: u64,
    pub tools_rs_files: u64,
    pub tools_rs_lines: u64,
}

#[derive(Debug, Clone, Serialize)]
pub struct AtlasSnapshot {
    pub schema_version: u32,
    pub summary: ContourSummary,
    pub layer_lines: BTreeMap<String, u64>,
    pub modules: Vec<ModuleStats>,
    pub render_submodules: Vec<ModuleStats>,
    pub totals: MarkerCounts,
    pub l4_bridge: BridgeStats,
    pub multithreading: MultithreadStats,
    pub shader_corpora: Vec<ShaderCorpusEntry>,
    pub binary_formats: Vec<BinaryFormatEntry>,
    pub dead_ballast: DeadBallast,
}

#[derive(Debug, Default)]
struct ScannedFile {
    path: String,
    module_id: Option<String>,
    render_sub: Option<String>,
    layer: Option<u8>,
    group: Option<String>,
    lines: u64,
    markers: MarkerCounts,
    legacy_incs: Vec<String>,
    canonical_incs: Vec<String>,
    mt_task_scheduler: u64,
    mt_xr_parallel_for: u64,
    mt_parallel_for: u64,
    mt_seq_frame_mt: u64,
    format_hits: Vec<usize>,
}

fn count_lines(text: &str) -> u64 {
    if text.is_empty() {
        0
    } else {
        text.lines().count() as u64
    }
}

fn is_ident(b: u8) -> bool {
    b.is_ascii_alphanumeric() || b == b'_'
}

fn count_if_zero(raw: &str) -> u64 {
    let mut count = 0u64;
    for line in raw.lines() {
        let trimmed = line.trim_start();
        let Some(rest) = trimmed.strip_prefix('#') else {
            continue;
        };
        let Some(rest) = rest.trim_start().strip_prefix("if") else {
            continue;
        };
        let rest = rest.trim_start();
        if rest == "0"
            || rest
                .strip_prefix('0')
                .is_some_and(|r| r.starts_with(char::is_whitespace) || r.starts_with("//") || r.starts_with("/*"))
        {
            count += 1;
        }
    }
    count
}

fn count_todo_comments(raw: &str) -> u64 {
    let bytes = raw.as_bytes();
    let mut count = 0u64;
    let mut i = 0;
    while i < bytes.len() {
        if i + 1 < bytes.len() && bytes[i] == b'/' && bytes[i + 1] == b'/' {
            let start = i + 2;
            while i < bytes.len() && bytes[i] != b'\n' {
                i += 1;
            }
            count += count_todo_tokens(&raw[start..i]);
        } else if i + 1 < bytes.len() && bytes[i] == b'/' && bytes[i + 1] == b'*' {
            let start = i + 2;
            i += 2;
            while i + 1 < bytes.len() && !(bytes[i] == b'*' && bytes[i + 1] == b'/') {
                i += 1;
            }
            let end = i.min(bytes.len());
            count += count_todo_tokens(&raw[start..end]);
            i = (i + 2).min(bytes.len());
        } else {
            i += 1;
        }
    }
    count
}

fn count_todo_tokens(comment: &str) -> u64 {
    let mut count = 0u64;
    let b = comment.as_bytes();
    let mut i = 0;
    while i < b.len() {
        if is_ident(b[i]) {
            let s = i;
            while i < b.len() && is_ident(b[i]) {
                i += 1;
            }
            let w = &comment[s..i];
            if matches!(w, "TODO" | "FIXME" | "HACK" | "XXX") {
                count += 1;
            }
        } else {
            i += 1;
        }
    }
    count
}

fn count_cpp20_markers(code: &str) -> u64 {
    let mut total = scan::count_tokens(
        code,
        &[
            "constexpr",
            "consteval",
            "constinit",
            "concept",
            "nodiscard",
            "string_view",
            "span",
            "co_await",
            "co_return",
            "co_yield",
        ],
    )
    .into_iter()
    .sum::<u64>();
    if code.contains("<format>") {
        total += 1;
    }
    if code.contains("<span>") {
        total += 1;
    }
    if code.contains("<concepts>") {
        total += 1;
    }
    if code.contains("<ranges>") {
        total += 1;
    }
    total
}

fn classify_render_sub(path: &str) -> Option<String> {
    let rest = path.strip_prefix("src/render/")?;
    let (sub, _) = rest.split_once('/')?;
    if sub == "include" {
        return Some("render/include".to_string());
    }
    Some(format!("render/{sub}"))
}

fn scan_src_file(root: &Path, path: &str) -> ScannedFile {
    let raw = scan::read_lossy(&root.join(path));
    let lines = count_lines(&raw);
    let mod_def: Option<&ModuleDef> = layers::module_of(path);
    let module_id = mod_def.map(|d| format!("src/{}", d.path));
    let render_sub = classify_render_sub(path);
    let layer = mod_def.map(|d| d.layer);
    let group = mod_def.map(|d| d.group.to_string());

    let no_comments = scan::strip_cpp(&raw, false);
    let code = scan::strip_cpp(&no_comments, true);

    let win32_types = scan::count_tokens(
        &code,
        &[
            "LPCSTR", "LPSTR", "DWORD", "BOOL", "HWND", "HANDLE", "HRESULT",
        ],
    )
    .into_iter()
    .sum();
    let luabind_fastdelegate = scan::count_tokens(&code, &["luabind", "fastdelegate"])
        .into_iter()
        .sum();
    let net_packet_cse =
        scan::count_tokens(&code, &["NET_Packet", "CSE_Abstract", "CSE_ALife"])
            .into_iter()
            .sum();

    let markers = MarkerCounts {
        cpp20: count_cpp20_markers(&code),
        win32_types,
        luabind_fastdelegate,
        net_packet_cse,
        if_zero: count_if_zero(&no_comments),
        todo_fixme: count_todo_comments(&raw),
    };

    let mut legacy_incs = Vec::new();
    let mut canonical_incs = Vec::new();
    if layer == Some(4) {
        for inc in scan::includes(&no_comments) {
            let norm = inc.path.replace('\\', "/");
            if let Some(pref) = LEGACY_L0_L3_PREFIXES.iter().find(|p| norm.starts_with(**p)) {
                legacy_incs.push((*pref).to_string());
            } else if let Some(pref) = CANONICAL_L0_L3_PREFIXES
                .iter()
                .find(|p| norm.starts_with(**p))
            {
                canonical_incs.push((*pref).to_string());
            }
        }
    }

    let mt_counts = scan::count_tokens(
        &code,
        &["TaskScheduler", "xr_parallel_for", "ParallelFor", "seqFrameMT"],
    );

    let raw_lower = raw.to_ascii_lowercase();
    let mut format_hits = Vec::new();
    for (idx, (_, _, needle)) in BINARY_FORMAT_PATTERNS.iter().enumerate() {
        if raw_lower.contains(&needle.to_ascii_lowercase()) {
            format_hits.push(idx);
        }
    }

    ScannedFile {
        path: path.to_string(),
        module_id,
        render_sub,
        layer,
        group,
        lines,
        markers,
        legacy_incs,
        canonical_incs,
        mt_task_scheduler: mt_counts[0],
        mt_xr_parallel_for: mt_counts[1],
        mt_parallel_for: mt_counts[2],
        mt_seq_frame_mt: mt_counts[3],
        format_hits,
    }
}

#[derive(Debug, Default)]
struct CtestIndex {
    /// CTest names grouped by `tests/<subdir>/`.
    by_subdir: BTreeMap<String, BTreeSet<String>>,
    /// CTest names attributed directly to module IDs by linked target or oracle convention.
    by_module: BTreeMap<String, BTreeSet<String>>,
}

const LINKED_TARGET_MODULES: &[(&str, &str)] = &[
    ("xrAICore", "src/xrAICore"),
    ("xrMaterialSystem", "src/materials"),
    ("xrCDB", "src/cdb"),
    ("xrMiscMath", "src/math"),
];

fn linked_target_module(target: &str) -> Option<&'static str> {
    LINKED_TARGET_MODULES
        .iter()
        .find(|(t, _)| *t == target)
        .map(|(_, m)| *m)
}

fn is_cmake_link_keyword(arg: &str) -> bool {
    matches!(
        arg,
        "PUBLIC"
            | "PRIVATE"
            | "INTERFACE"
            | "LINK_PUBLIC"
            | "LINK_PRIVATE"
            | "LINK_INTERFACE_LIBRARIES"
            | "debug"
            | "optimized"
            | "general"
    )
}

fn is_l0_test_keyword(arg: &str) -> bool {
    matches!(arg, "SOURCES" | "LIBS" | "LABELS" | "ICONV" | "LAYER")
}

fn record_test_libs<'a>(
    index: &mut CtestIndex,
    test_name: &str,
    libs: impl IntoIterator<Item = &'a str>,
) {
    for lib in libs {
        if let Some(mod_id) = linked_target_module(lib) {
            index
                .by_module
                .entry(mod_id.to_string())
                .or_default()
                .insert(test_name.to_string());
        }
    }
}

/// Extract registered CTest target names and module attributions from `tests/*/CMakeLists.txt`.
fn scan_ctest_targets(root: &Path) -> CtestIndex {
    let mut index = CtestIndex::default();
    for rel in scan::walk(root, "tests") {
        if !rel.ends_with("/CMakeLists.txt") {
            continue;
        }
        let Some(rest) = rel.strip_prefix("tests/") else {
            continue;
        };
        let Some((subdir, _)) = rest.split_once('/') else {
            continue;
        };
        let text = scan::strip_cmake(&scan::read_lossy(&root.join(&rel)));
        let cmds = crate::cmake::parse_commands(&text);
        let mut executables: BTreeSet<String> = BTreeSet::new();
        let mut exe_libs: BTreeMap<String, Vec<String>> = BTreeMap::new();
        let mut pending_tests: Vec<(String, Option<String>)> = Vec::new();

        for cmd in &cmds {
            match cmd.name.as_str() {
                "xr_add_l0_test" => {
                    let Some(test_name) = cmd.args.first() else {
                        continue;
                    };
                    if test_name.contains("${") {
                        continue;
                    }
                    index
                        .by_subdir
                        .entry(subdir.to_string())
                        .or_default()
                        .insert(test_name.clone());
                    let mut in_libs = false;
                    let mut libs = Vec::new();
                    for arg in &cmd.args[1..] {
                        if is_l0_test_keyword(arg) {
                            in_libs = arg == "LIBS";
                            continue;
                        }
                        if in_libs && !arg.contains("${") && !arg.starts_with("$<") {
                            libs.push(arg.as_str());
                        }
                    }
                    record_test_libs(&mut index, test_name, libs);
                }
                "add_executable" => {
                    if let Some(exe) = cmd.args.first()
                        && !exe.contains("${")
                    {
                        executables.insert(exe.clone());
                    }
                }
                "target_link_libraries" => {
                    let Some(target) = cmd.args.first() else {
                        continue;
                    };
                    if target.contains("${") {
                        continue;
                    }
                    let entry = exe_libs.entry(target.clone()).or_default();
                    for arg in &cmd.args[1..] {
                        if is_cmake_link_keyword(arg)
                            || arg.contains("${")
                            || arg.starts_with("$<")
                        {
                            continue;
                        }
                        entry.push(arg.clone());
                    }
                }
                "add_test" => {
                    let (name, exe) = if cmd.args.first().map(String::as_str) == Some("NAME") {
                        let name = cmd.args.get(1);
                        let exe = if cmd.args.get(2).map(String::as_str) == Some("COMMAND") {
                            cmd.args.get(3)
                        } else {
                            None
                        };
                        (name, exe)
                    } else {
                        (cmd.args.first(), cmd.args.get(1))
                    };
                    if let Some(test_name) = name
                        && !test_name.contains("${")
                    {
                        let exe_opt = exe.filter(|e| !e.contains("${")).cloned();
                        pending_tests.push((test_name.clone(), exe_opt));
                    }
                }
                _ => {}
            }
        }

        for (test_name, exe_opt) in pending_tests {
            index
                .by_subdir
                .entry(subdir.to_string())
                .or_default()
                .insert(test_name.clone());
            if let Some(exe) = exe_opt.as_deref()
                && executables.contains(exe)
                && let Some(libs) = exe_libs.get(exe)
            {
                record_test_libs(&mut index, &test_name, libs.iter().map(String::as_str));
            }
            if subdir == "oracle" && test_name.starts_with("game_") {
                index
                    .by_module
                    .entry("src/xrGame".to_string())
                    .or_default()
                    .insert(test_name);
            }
        }
    }
    index
}

fn ctests_for_group(
    module_id: Option<&str>,
    group: &str,
    sub_id: Option<&str>,
    ctests: &CtestIndex,
) -> Vec<String> {
    let mut set = BTreeSet::new();
    let key = match group {
        "game/cop" => "game",
        other => other,
    };
    if let Some(v) = ctests.by_subdir.get(key) {
        set.extend(v.iter().cloned());
    }
    if let Some(mid) = module_id
        && let Some(v) = ctests.by_module.get(mid)
    {
        set.extend(v.iter().cloned());
    }
    if let Some(sid) = sub_id {
        if sid.ends_with("/shader_compiler") {
            if let Some(v) = ctests.by_subdir.get("render") {
                for t in v {
                    if t.contains("shader_compiler") || t.contains("shader_corpus") {
                        set.insert(t.clone());
                    }
                }
            }
        } else if sid.ends_with("/backend_sdl_gpu")
            && let Some(v) = ctests.by_subdir.get("render")
        {
            for t in v {
                if t.contains("sdl_gpu") || t.contains("shader_ab") {
                    set.insert(t.clone());
                }
            }
        }
    }
    set.into_iter().collect()
}

fn scan_shader_corpora_and_ballast(root: &Path, gamedata_files: &[String]) -> (Vec<ShaderCorpusEntry>, DeadBallast) {
    let mut dir_stats: BTreeMap<String, (u64, u64)> = BTreeMap::new();
    let mut ballast = DeadBallast::default();

    for rel in gamedata_files {
        if let Some(rest) = rel.strip_prefix("res/gamedata/shaders/") {
            if let Some((sub, _)) = rest.split_once('/') {
                let text = scan::read_lossy(&root.join(rel));
                let lines = count_lines(&text);
                let e = dir_stats.entry(sub.to_string()).or_default();
                e.0 += 1;
                e.1 += lines;
                if DEAD_SHADER_DIRS.contains(&sub) {
                    *ballast.shader_dirs.entry(format!("res/gamedata/shaders/{sub}")).or_default() += 1;
                    ballast.total_files += 1;
                    ballast.total_lines += lines;
                }
            } else if DEAD_SHADER_FILES.contains(&rest) {
                let lines = count_lines(&scan::read_lossy(&root.join(rel)));
                ballast.shader_files.push(rel.clone());
                ballast.total_files += 1;
                ballast.total_lines += lines;
            }
        } else if let Some(rest) = rel.strip_prefix("res/gamedata/scripts/")
            && DEAD_MP_SCRIPTS.contains(&rest)
        {
            let lines = count_lines(&scan::read_lossy(&root.join(rel)));
            ballast.mp_scripts.push(rel.clone());
            ballast.total_files += 1;
            ballast.total_lines += lines;
        }
    }

    ballast.shader_files.sort();
    ballast.mp_scripts.sort();

    let corpora = dir_stats
        .into_iter()
        .map(|(name, (files, lines))| ShaderCorpusEntry {
            active: name == "gpu",
            name,
            files,
            lines,
        })
        .collect();

    (corpora, ballast)
}

fn count_tree_lines(root: &Path, files: &[String]) -> u64 {
    files
        .iter()
        .filter(|p| !p.contains("/target/"))
        .map(|p| count_lines(&scan::read_lossy(&root.join(p))))
        .sum()
}

pub fn analyze(root: &Path) -> AtlasSnapshot {
    let cmake = CmakeModel::load(root);
    let ctests = scan_ctest_targets(root);

    let all_src_files = scan::walk(root, "src");
    let cpp_src_files: Vec<String> = all_src_files
        .into_iter()
        .filter(|p| scan::has_ext(p, &CPP_EXTS))
        .collect();

    let tests_files: Vec<String> = scan::walk(root, "tests")
        .into_iter()
        .filter(|p| scan::has_ext(p, &CPP_EXTS) || p.ends_with("CMakeLists.txt"))
        .collect();
    let gamedata_files = scan::walk(root, "res/gamedata");
    let tools_rs_files: Vec<String> = scan::walk(root, "tools-rs/crates")
        .into_iter()
        .filter(|p| p.ends_with(".rs"))
        .collect();

    let threads = std::thread::available_parallelism().map_or(1, |n| n.get().min(8));
    let chunk = cpp_src_files.len().div_ceil(threads).max(1);
    let mut scanned: Vec<ScannedFile> = std::thread::scope(|s| {
        let handles: Vec<_> = cpp_src_files
            .chunks(chunk)
            .map(|part| s.spawn(move || part.iter().map(|p| scan_src_file(root, p)).collect::<Vec<_>>()))
            .collect();
        handles
            .into_iter()
            .flat_map(|h| h.join().expect("atlas scan thread panicked"))
            .collect()
    });
    scanned.sort_by(|a, b| a.path.cmp(&b.path));

    let mut targets_by_module: BTreeMap<String, BTreeSet<String>> = BTreeMap::new();
    let mut targets_by_render_sub: BTreeMap<String, BTreeSet<String>> = BTreeMap::new();
    for t in cmake.defined() {
        let dir_path = format!("{}/x.cpp", t.dir);
        if let Some(def) = layers::module_of(&dir_path) {
            targets_by_module
                .entry(format!("src/{}", def.path))
                .or_default()
                .insert(t.name.clone());
        }
        if let Some(sub) = classify_render_sub(&dir_path) {
            targets_by_render_sub
                .entry(sub)
                .or_default()
                .insert(t.name.clone());
        }
    }

    let mut mod_map: BTreeMap<String, (u8, String, u64, u64, MarkerCounts)> = BTreeMap::new();
    let mut render_map: BTreeMap<String, (u64, u64, MarkerCounts)> = BTreeMap::new();
    let mut layer_lines: BTreeMap<String, u64> = BTreeMap::new();
    let mut totals = MarkerCounts::default();
    let mut l4_bridge = BridgeStats::default();
    let mut multithreading = MultithreadStats::default();
    let mut fmt_readers: Vec<BTreeSet<String>> = vec![BTreeSet::new(); BINARY_FORMAT_PATTERNS.len()];

    let mut src_lines = 0u64;
    for sf in scanned {
        src_lines += sf.lines;
        totals.add(&sf.markers);

        if let (Some(mid), Some(layer), Some(group)) = (&sf.module_id, sf.layer, &sf.group) {
            let entry = mod_map
                .entry(mid.clone())
                .or_insert_with(|| (layer, group.clone(), 0, 0, MarkerCounts::default()));
            entry.2 += 1;
            entry.3 += sf.lines;
            entry.4.add(&sf.markers);
            *layer_lines.entry(format!("L{layer}")).or_default() += sf.lines;
        }

        if let Some(rsub) = &sf.render_sub {
            let entry = render_map
                .entry(rsub.clone())
                .or_insert_with(|| (0, 0, MarkerCounts::default()));
            entry.0 += 1;
            entry.1 += sf.lines;
            entry.2.add(&sf.markers);
        }

        for p in sf.legacy_incs {
            l4_bridge.legacy_total += 1;
            *l4_bridge.legacy_by_prefix.entry(p).or_default() += 1;
        }
        for p in sf.canonical_incs {
            l4_bridge.canonical_total += 1;
            *l4_bridge.canonical_by_prefix.entry(p).or_default() += 1;
        }

        let mt_sum = sf.mt_task_scheduler
            + sf.mt_xr_parallel_for
            + sf.mt_parallel_for
            + sf.mt_seq_frame_mt;
        if mt_sum > 0 {
            multithreading.total += mt_sum;
            multithreading.task_scheduler += sf.mt_task_scheduler;
            multithreading.xr_parallel_for += sf.mt_xr_parallel_for;
            multithreading.parallel_for += sf.mt_parallel_for;
            multithreading.seq_frame_mt += sf.mt_seq_frame_mt;
            let key = sf.module_id.unwrap_or_else(|| "src/other".to_string());
            *multithreading.by_module.entry(key).or_default() += mt_sum;
        }

        for idx in sf.format_hits {
            if fmt_readers[idx].len() < 4 {
                fmt_readers[idx].insert(sf.path.clone());
            }
        }
    }

    let mut modules: Vec<ModuleStats> = mod_map
        .into_iter()
        .map(|(id, (layer, group, files, lines, markers))| {
            let cmake_targets = targets_by_module
                .get(&id)
                .map(|s| s.iter().cloned().collect())
                .unwrap_or_default();
            let ctest_targets = ctests_for_group(Some(&id), &group, None, &ctests);
            ModuleStats {
                id,
                layer,
                group,
                files,
                lines,
                cmake_targets,
                ctest_targets,
                markers,
            }
        })
        .collect();
    modules.sort_by(|a, b| a.layer.cmp(&b.layer).then(b.lines.cmp(&a.lines)).then(a.id.cmp(&b.id)));

    let mut render_submodules: Vec<ModuleStats> = render_map
        .into_iter()
        .map(|(sub, (files, lines, markers))| {
            let id = format!("src/{sub}");
            let cmake_targets = targets_by_render_sub
                .get(&sub)
                .map(|s| s.iter().cloned().collect())
                .unwrap_or_default();
            let ctest_targets = ctests_for_group(None, "render", Some(&id), &ctests);
            ModuleStats {
                id,
                layer: 2,
                group: "render".to_string(),
                files,
                lines,
                cmake_targets,
                ctest_targets,
                markers,
            }
        })
        .collect();
    render_submodules.sort_by(|a, b| b.lines.cmp(&a.lines).then(a.id.cmp(&b.id)));

    let (shader_corpora, dead_ballast) = scan_shader_corpora_and_ballast(root, &gamedata_files);

    let binary_formats = BINARY_FORMAT_PATTERNS
        .iter()
        .enumerate()
        .map(|(idx, (fmt, desc, _))| BinaryFormatEntry {
            format: (*fmt).to_string(),
            description: (*desc).to_string(),
            readers: fmt_readers[idx].iter().cloned().collect(),
        })
        .collect();

    let summary = ContourSummary {
        src_files: cpp_src_files.len() as u64,
        src_lines,
        tests_files: tests_files.len() as u64,
        tests_lines: count_tree_lines(root, &tests_files),
        gamedata_files: gamedata_files.len() as u64,
        gamedata_lines: count_tree_lines(root, &gamedata_files),
        tools_rs_files: tools_rs_files.len() as u64,
        tools_rs_lines: count_tree_lines(root, &tools_rs_files),
    };

    AtlasSnapshot {
        schema_version: 1,
        summary,
        layer_lines,
        modules,
        render_submodules,
        totals,
        l4_bridge,
        multithreading,
        shader_corpora,
        binary_formats,
        dead_ballast,
    }
}

/// Escape characters that break Mermaid node labels inside double quotes.
pub fn mermaid_quote(label: &str) -> String {
    let cleaned = label.replace('"', "'").replace('\n', " ").replace('\r', "");
    format!("\"{cleaned}\"")
}

/// Render deterministic Markdown (`docs/ATLAS.md`).
pub fn render_markdown(snap: &AtlasSnapshot) -> String {
    let mut s = String::new();
    let _ = writeln!(s, "# OpenXRay Architecture Atlas");
    let _ = writeln!(s);
    let _ = writeln!(
        s,
        "Auto-generated by `xr-dev atlas --write`. Do not edit manually; verify freshness with `xr-dev atlas --check`."
    );
    let _ = writeln!(s);

    // 1. Repository overview
    let _ = writeln!(s, "## 1. Repository Scale");
    let _ = writeln!(s);
    let _ = writeln!(s, "| Contour | Files | Lines |");
    let _ = writeln!(s, "|---|---:|---:|");
    let _ = writeln!(s, "| `src/` (C/C++) | {} | {} |", snap.summary.src_files, snap.summary.src_lines);
    let _ = writeln!(s, "| `tests/` (C++/CMake) | {} | {} |", snap.summary.tests_files, snap.summary.tests_lines);
    let _ = writeln!(
        s,
        "| `res/gamedata/` (content overlay) | {} | {} |",
        snap.summary.gamedata_files, snap.summary.gamedata_lines
    );
    let _ = writeln!(
        s,
        "| `tools-rs/crates/` (Rust) | {} | {} |",
        snap.summary.tools_rs_files, snap.summary.tools_rs_lines
    );
    let _ = writeln!(s);

    // Mermaid bar chart for layer LOC distribution
    let layers_order = ["L0", "L1", "L2", "L3", "L4"];
    let mut max_k = 10u64;
    let mut values_k = Vec::new();
    for l in layers_order {
        let v = snap.layer_lines.get(l).copied().unwrap_or(0);
        let k = ((v as f64) / 1000.0).round() as u64;
        if k > max_k {
            max_k = k;
        }
        values_k.push(k);
    }
    let y_max = ((max_k / 50) + 1) * 50;
    let _ = writeln!(s, "```mermaid");
    let _ = writeln!(s, "xychart-beta");
    let _ = writeln!(s, "    title {}", mermaid_quote("Lines of code in src/ by layer (kLOC)"));
    let _ = writeln!(s, "    x-axis [\"L0\", \"L1\", \"L2\", \"L3\", \"L4\"]");
    let _ = writeln!(s, "    y-axis \"kLOC\" 0 --> {y_max}");
    let _ = writeln!(
        s,
        "    bar [{}, {}, {}, {}, {}]",
        values_k[0], values_k[1], values_k[2], values_k[3], values_k[4]
    );
    let _ = writeln!(s, "```");
    let _ = writeln!(s);

    // Architecture sectors diagram (Mermaid flowchart TD with quoted labels)
    let _ = writeln!(s, "```mermaid");
    let _ = writeln!(s, "flowchart TD");
    let _ = writeln!(
        s,
        "    L4[{}]",
        mermaid_quote(&format!(
            "L4 game/cop ({} lines, {} legacy includes)",
            snap.layer_lines.get("L4").copied().unwrap_or(0),
            snap.l4_bridge.legacy_total
        ))
    );
    let _ = writeln!(
        s,
        "    L3[{}]",
        mermaid_quote(&format!(
            "L3 engine ({} lines)",
            snap.layer_lines.get("L3").copied().unwrap_or(0)
        ))
    );
    let _ = writeln!(
        s,
        "    L2[{}]",
        mermaid_quote(&format!(
            "L2 services ({} lines)",
            snap.layer_lines.get("L2").copied().unwrap_or(0)
        ))
    );
    let _ = writeln!(
        s,
        "    L1[{}]",
        mermaid_quote(&format!(
            "L1 platform ({} lines)",
            snap.layer_lines.get("L1").copied().unwrap_or(0)
        ))
    );
    let _ = writeln!(
        s,
        "    L0[{}]",
        mermaid_quote(&format!(
            "L0 foundation ({} lines)",
            snap.layer_lines.get("L0").copied().unwrap_or(0)
        ))
    );
    let _ = writeln!(s, "    L4 --> L3 --> L2 --> L1 --> L0");
    let _ = writeln!(s, "```");
    let _ = writeln!(s);

    // 2. Module matrix
    let _ = writeln!(s, "## 2. Module Matrix (`L0–L4`)");
    let _ = writeln!(s);
    let _ = writeln!(
        s,
        "| Layer | Module | Files | Lines | CMake Targets | CTest Targets | `C++20` | Win32 Types | `luabind`/`fd` | `NET_Packet`/`CSE` | `#if 0` | `TODO`/`HACK` |"
    );
    let _ = writeln!(
        s,
        "|---|---|---:|---:|---|---|---:|---:|---:|---:|---:|---:|"
    );
    for m in &snap.modules {
        let targets = if m.cmake_targets.is_empty() {
            "—".to_string()
        } else {
            m.cmake_targets.join(", ")
        };
        let tests = if m.ctest_targets.is_empty() {
            "—".to_string()
        } else if m.ctest_targets.len() > 4 {
            format!("{} (+{})", m.ctest_targets[..4].join(", "), m.ctest_targets.len() - 4)
        } else {
            m.ctest_targets.join(", ")
        };
        let _ = writeln!(
            s,
            "| L{} | `{}` | {} | {} | {} | {} | {} | {} | {} | {} | {} | {} |",
            m.layer,
            m.id,
            m.files,
            m.lines,
            targets,
            tests,
            m.markers.cpp20,
            m.markers.win32_types,
            m.markers.luabind_fastdelegate,
            m.markers.net_packet_cse,
            m.markers.if_zero,
            m.markers.todo_fixme,
        );
    }
    let _ = writeln!(
        s,
        "| **Total** | `src/` | **{}** | **{}** | — | — | **{}** | **{}** | **{}** | **{}** | **{}** | **{}** |",
        snap.summary.src_files,
        snap.summary.src_lines,
        snap.totals.cpp20,
        snap.totals.win32_types,
        snap.totals.luabind_fastdelegate,
        snap.totals.net_packet_cse,
        snap.totals.if_zero,
        snap.totals.todo_fixme,
    );
    let _ = writeln!(s);

    // 2b. Render sub-breakdown
    if !snap.render_submodules.is_empty() {
        let _ = writeln!(s, "### Render Submodules (`src/render/*`)");
        let _ = writeln!(s);
        let _ = writeln!(
            s,
            "| Submodule | Files | Lines | CMake Targets | `C++20` | Win32 Types | `TODO`/`HACK` |"
        );
        let _ = writeln!(s, "|---|---:|---:|---|---:|---:|---:|");
        for m in &snap.render_submodules {
            let targets = if m.cmake_targets.is_empty() {
                "—".to_string()
            } else {
                m.cmake_targets.join(", ")
            };
            let _ = writeln!(
                s,
                "| `{}` | {} | {} | {} | {} | {} | {} |",
                m.id, m.files, m.lines, targets, m.markers.cpp20, m.markers.win32_types, m.markers.todo_fixme
            );
        }
        let _ = writeln!(s);
    }

    // 3. L4 transitional #include bridge
    let _ = writeln!(s, "## 3. L4 Transitional `#include` Bridge");
    let _ = writeln!(s);
    let _ = writeln!(
        s,
        "- Legacy `L0–L3` header includes from `L4`: **{}**",
        snap.l4_bridge.legacy_total
    );
    let _ = writeln!(
        s,
        "- Canonical `L0–L3` contract includes from `L4`: **{}**",
        snap.l4_bridge.canonical_total
    );
    let _ = writeln!(s);
    let _ = writeln!(s, "| Header Prefix | Kind | Count |");
    let _ = writeln!(s, "|---|---|---:|");
    for (p, c) in &snap.l4_bridge.legacy_by_prefix {
        let _ = writeln!(s, "| `{p}` | legacy | {c} |");
    }
    for (p, c) in &snap.l4_bridge.canonical_by_prefix {
        let _ = writeln!(s, "| `{p}` | canonical | {c} |");
    }
    let _ = writeln!(s);

    // 4. Multithreading map
    let _ = writeln!(s, "## 4. Multithreading Map");
    let _ = writeln!(s);
    let _ = writeln!(
        s,
        "| Marker | Occurrences |\n|---|---:|\n| `TaskScheduler` | {} |\n| `xr_parallel_for` | {} |\n| `ParallelFor` | {} |\n| `seqFrameMT` | {} |\n| **Total** | **{}** |",
        snap.multithreading.task_scheduler,
        snap.multithreading.xr_parallel_for,
        snap.multithreading.parallel_for,
        snap.multithreading.seq_frame_mt,
        snap.multithreading.total
    );
    let _ = writeln!(s);
    if !snap.multithreading.by_module.is_empty() {
        let _ = writeln!(s, "| Module | References |");
        let _ = writeln!(s, "|---|---:|");
        for (m, c) in &snap.multithreading.by_module {
            let _ = writeln!(s, "| `{m}` | {c} |");
        }
        let _ = writeln!(s);
    }

    // 5. Shader corpus inventory
    let _ = writeln!(s, "## 5. Shader Corpora (`res/gamedata/shaders/`)");
    let _ = writeln!(s);
    let _ = writeln!(s, "| Corpus | Files | Lines | Status |");
    let _ = writeln!(s, "|---|---:|---:|---|");
    for c in &snap.shader_corpora {
        let status = if c.active { "active" } else { "legacy" };
        let _ = writeln!(s, "| `res/gamedata/shaders/{}` | {} | {} | {status} |", c.name, c.files, c.lines);
    }
    let _ = writeln!(s);

    // 6. Binary format readers
    let _ = writeln!(s, "## 6. Binary Format Readers");
    let _ = writeln!(s);
    let _ = writeln!(s, "| Format | Description | Sample Readers |");
    let _ = writeln!(s, "|---|---|---|");
    for f in &snap.binary_formats {
        let readers = if f.readers.is_empty() {
            "—".to_string()
        } else {
            f.readers
                .iter()
                .map(|r| format!("`{r}`"))
                .collect::<Vec<_>>()
                .join(", ")
        };
        let _ = writeln!(s, "| `{}` | {} | {} |", f.format, f.description, readers);
    }
    let _ = writeln!(s);

    // 7. Dead ballast detector
    let _ = writeln!(s, "## 7. Orphan / Dead Ballast (`res/gamedata/`)");
    let _ = writeln!(s);
    if snap.dead_ballast.total_files == 0 {
        let _ = writeln!(s, "No known legacy shader directories or GameSpy scripts remain in `res/gamedata/`.");
    } else {
        let _ = writeln!(
            s,
            "Detected **{}** legacy ballast file(s) (**{}** lines):",
            snap.dead_ballast.total_files, snap.dead_ballast.total_lines
        );
        let _ = writeln!(s);
        for (dir, count) in &snap.dead_ballast.shader_dirs {
            let _ = writeln!(s, "- `{dir}/` ({count} files)");
        }
        for file in &snap.dead_ballast.shader_files {
            let _ = writeln!(s, "- `{file}`");
        }
        for file in &snap.dead_ballast.mp_scripts {
            let _ = writeln!(s, "- `{file}`");
        }
    }

    s
}

/// Write `docs/ATLAS.md` atomically via a temporary file in `docs/` + rename.
pub fn write_atomic(root: &Path, markdown: &str) -> std::io::Result<()> {
    let target = root.join(ATLAS_FILE);
    let dir = target.parent().expect("docs/ATLAS.md has parent");
    fs::create_dir_all(dir)?;
    let tmp = dir.join(format!(".ATLAS.md.tmp.{}", std::process::id()));
    {
        let mut f = fs::File::create(&tmp)?;
        f.write_all(markdown.as_bytes())?;
        f.sync_all()?;
    }
    fs::rename(&tmp, &target)
}

/// Returns `Ok(())` when `docs/ATLAS.md` exists and matches the current source tree byte-for-byte.
pub fn check_fresh(root: &Path) -> Result<(), String> {
    let target = root.join(ATLAS_FILE);
    let existing = match fs::read_to_string(&target) {
        Ok(s) => s,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
            return Err(format!("{ATLAS_FILE} missing (run: xr-dev atlas --write)"));
        }
        Err(e) => return Err(format!("cannot read {ATLAS_FILE}: {e}")),
    };
    let snap = analyze(root);
    let expected = render_markdown(&snap);
    if existing != expected {
        return Err(format!(
            "{ATLAS_FILE} is out of date (run: xr-dev atlas --write)"
        ));
    }
    Ok(())
}

pub fn run(cwd: &Path, args: &AtlasArgs) -> Report {
    let root = find_repo_root(cwd);
    let mut r = Report::new("atlas");
    if !root.join("src").is_dir() {
        r.fail(
            EXIT_USAGE,
            format!("{} has no src/ (not an OpenXRay checkout)", root.display()),
        );
        return r;
    }

    let snap = analyze(&root);
    let markdown = render_markdown(&snap);

    if args.write {
        if let Err(e) = write_atomic(&root, &markdown) {
            r.fail(EXIT_USAGE, format!("cannot write {ATLAS_FILE}: {e}"));
            return r;
        }
        r.set("atlas_written", ATLAS_FILE);
    } else if args.check {
        let target = root.join(ATLAS_FILE);
        match fs::read_to_string(&target) {
            Ok(existing) if existing == markdown => {
                r.set("atlas_sync", "ok");
            }
            Ok(_) => {
                r.set("atlas_sync", "stale");
                r.fail(
                    EXIT_FAILURE,
                    format!("{ATLAS_FILE} is out of date (run: xr-dev atlas --write)"),
                );
            }
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {
                r.set("atlas_sync", "missing");
                r.fail(
                    EXIT_FAILURE,
                    format!("{ATLAS_FILE} missing (run: xr-dev atlas --write)"),
                );
            }
            Err(e) => {
                r.fail(EXIT_USAGE, format!("cannot read {ATLAS_FILE}: {e}"));
            }
        }
    }

    r.set("schema_version", snap.schema_version);
    r.set("summary", serde_json::to_value(&snap.summary).unwrap_or(Value::Null));
    r.set(
        "layer_lines",
        serde_json::to_value(&snap.layer_lines).unwrap_or(Value::Null),
    );
    r.set(
        "l4_bridge",
        json!({
            "legacy_total": snap.l4_bridge.legacy_total,
            "canonical_total": snap.l4_bridge.canonical_total,
        }),
    );
    r.set(
        "multithreading_total",
        snap.multithreading.total,
    );
    r.set(
        "dead_ballast_files",
        snap.dead_ballast.total_files,
    );
    r.set(
        "shader_corpora",
        serde_json::to_value(&snap.shader_corpora).unwrap_or(Value::Null),
    );
    if args.full_json {
        r.set("atlas", serde_json::to_value(&snap).unwrap_or(Value::Null));
    }
    r
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;

    fn make_fixture(tag: &str) -> PathBuf {
        let root = std::env::temp_dir().join(format!("xr-dev-atlas-{tag}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        let w = |p: &str, s: &str| {
            let f = root.join(p);
            fs::create_dir_all(f.parent().unwrap()).unwrap();
            fs::write(f, s).unwrap();
        };
        w("CMakeLists.txt", "project(OpenXRay)\n");
        w(
            "src/core/CMakeLists.txt",
            "add_library(xrCore STATIC)\n",
        );
        w(
            "src/core/src/a.cpp",
            "constexpr int x = 1;\n#if 0\n// TODO: old\n#endif\nvoid f() { ParallelFor(0, 1); }\n",
        );
        w(
            "src/xrGame/CMakeLists.txt",
            "add_library(xrGame STATIC)\n",
        );
        w(
            "src/xrGame/obj.cpp",
            "#include \"xrEngine/Environment.h\"\n#include \"core/xrCore.h\"\nDWORD d = 0;\nNET_Packet P;\n",
        );
        w(
            "tests/core/CMakeLists.txt",
            "xr_add_l0_test(core_smoke SOURCES core_smoke.cpp LIBS xrCore)\n",
        );
        w("res/gamedata/shaders/gpu/main.vs", "#version 450\nvoid main() {}\n");
        w("res/gamedata/shaders/r1/old.vs", "float4 main() : SV_Target {}\n");
        w("res/gamedata/shaders/compile.py", "print('fxc')\n");
        w("res/gamedata/scripts/ui_mp_main.script", "-- dead mp\n");
        w("tools-rs/crates/xr-dev/src/main.rs", "fn main() {}\n");
        root
    }

    #[test]
    fn deterministic_output_and_json_schema() {
        let root = make_fixture("det");
        let a = analyze(&root);
        let b = analyze(&root);
        let ma = render_markdown(&a);
        let mb = render_markdown(&b);
        assert_eq!(ma, mb);
        assert!(ma.contains("# OpenXRay Architecture Atlas"));
        assert!(ma.contains("```mermaid"));
        assert!(ma.contains("xr_add_l0_test") == false);
        assert!(ma.contains("core_smoke"));
        assert_eq!(a.l4_bridge.legacy_total, 1);
        assert_eq!(a.l4_bridge.canonical_total, 1);
        assert_eq!(a.dead_ballast.total_files, 3);
        assert_eq!(a.multithreading.parallel_for, 1);

        let v: Value = serde_json::to_value(&a).unwrap();
        assert_eq!(v["schema_version"], 1);
        assert!(v.get("modules").is_some());
        assert!(v.get("l4_bridge").is_some());
        assert!(v.get("shader_corpora").is_some());
        assert!(v.get("dead_ballast").is_some());
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn write_and_check_detect_drift() {
        let root = make_fixture("drift");
        // Missing -> check fails (exit 1)
        let r_missing = run(
            &root,
            &AtlasArgs {
                write: false,
                check: true,
                full_json: false,
            },
        );
        assert_eq!(r_missing.exit_code, EXIT_FAILURE);
        assert_eq!(r_missing.details["atlas_sync"], "missing");

        // Write -> check passes (exit 0)
        let r_write = run(
            &root,
            &AtlasArgs {
                write: true,
                check: false,
                full_json: false,
            },
        );
        assert_eq!(r_write.exit_code, 0);
        assert!(root.join(ATLAS_FILE).is_file());
        assert!(check_fresh(&root).is_ok());

        // Mutate file -> check fails with stale
        fs::write(root.join("src/core/src/a.cpp"), "constexpr int x = 2;\n// extra\n").unwrap();
        let r_stale = run(
            &root,
            &AtlasArgs {
                write: false,
                check: true,
                full_json: false,
            },
        );
        assert_eq!(r_stale.exit_code, EXIT_FAILURE);
        assert_eq!(r_stale.details["atlas_sync"], "stale");
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn mermaid_quote_escapes_special_chars() {
        assert_eq!(
            mermaid_quote("L4 \"game\"\ncop"),
            "\"L4 'game' cop\""
        );
    }

    #[test]
    fn linked_ctests_and_case_insensitive_formats() {
        let root = std::env::temp_dir().join(format!(
            "xr-dev-atlas-linked-{}-{}",
            std::process::id(),
            std::thread::current().name().unwrap_or("t")
        ));
        let _ = fs::remove_dir_all(&root);
        let w = |p: &str, s: &str| {
            let f = root.join(p);
            fs::create_dir_all(f.parent().unwrap()).unwrap();
            fs::write(f, s).unwrap();
        };
        w("CMakeLists.txt", "project(OpenXRay)\n");
        w("src/audio/include/Sound.h", "constexpr const char* ENV = \"sEnvironment.xr\";\n");
        w("src/materials/CMakeLists.txt", "add_library(xrMaterialSystem STATIC)\n");
        w("src/materials/mtl.cpp", "int m = 0;\n");
        w("src/cdb/CMakeLists.txt", "add_library(xrCDB STATIC)\n");
        w("src/cdb/c.cpp", "int c = 0;\n");
        w("src/math/CMakeLists.txt", "add_library(xrMiscMath STATIC)\n");
        w("src/math/m.cpp", "int x = 0;\n");
        w("src/xrAICore/CMakeLists.txt", "add_library(xrAICore STATIC)\n");
        w("src/xrAICore/ai.cpp", "int a = 0;\n");
        w("src/xrGame/CMakeLists.txt", "add_library(xrGame STATIC)\n");
        w("src/xrGame/g.cpp", "int g = 0;\n");
        w(
            "tests/materials/CMakeLists.txt",
            "xr_add_l0_test(mtl_smoke SOURCES mtl.cpp LIBS xrMaterialSystem xrCore LABELS materials)\n",
        );
        w(
            "tests/oracle/CMakeLists.txt",
            concat!(
                "add_executable(differential_oracle_probe probe.cpp)\n",
                "target_link_libraries(differential_oracle_probe PRIVATE xrCore xrMiscMath xrCDB)\n",
                "add_test(NAME oracle_probe COMMAND differential_oracle_probe)\n",
                "add_executable(ai_level_graph level.cpp)\n",
                "target_link_libraries(ai_level_graph PRIVATE xrAICore xrMiscMath xrCore)\n",
                "add_test(NAME ai_level_graph COMMAND ai_level_graph)\n",
                "add_executable(game_secure_messaging sec.cpp)\n",
                "target_link_libraries(game_secure_messaging PRIVATE xrCore)\n",
                "add_test(NAME game_secure_messaging COMMAND game_secure_messaging)\n",
            ),
        );
        w(
            "tests/fuzz/CMakeLists.txt",
            concat!(
                "add_executable(fuzz_corpus_replay replay.cpp)\n",
                "target_link_libraries(fuzz_corpus_replay PRIVATE xrVfs xrCore xrMiscMath)\n",
                "add_test(NAME fuzz_corpus_replay COMMAND fuzz_corpus_replay \"${CMAKE_CURRENT_SOURCE_DIR}/seed_corpus\")\n",
            ),
        );

        let snap = analyze(&root);
        let mod_tests = |id: &str| -> Vec<String> {
            snap.modules
                .iter()
                .find(|m| m.id == id)
                .map(|m| m.ctest_targets.clone())
                .unwrap_or_default()
        };

        assert_eq!(mod_tests("src/xrAICore"), vec!["ai_level_graph"]);
        assert_eq!(mod_tests("src/xrGame"), vec!["game_secure_messaging"]);
        assert_eq!(mod_tests("src/materials"), vec!["mtl_smoke"]);
        assert_eq!(mod_tests("src/cdb"), vec!["oracle_probe"]);
        assert_eq!(
            mod_tests("src/math"),
            vec!["ai_level_graph", "fuzz_corpus_replay", "oracle_probe"]
        );

        let env_fmt = snap
            .binary_formats
            .iter()
            .find(|f| f.format == "senvironment.xr")
            .unwrap();
        assert_eq!(env_fmt.readers, vec!["src/audio/include/Sound.h"]);

        // Ensure `add_test(NAME ...)` never records the literal keyword `NAME`.
        for m in &snap.modules {
            assert!(!m.ctest_targets.iter().any(|t| t == "NAME"));
        }

        fs::remove_dir_all(&root).unwrap();
    }
}
