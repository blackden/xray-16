//! The 4-metric architecture ratchet (ROADMAP.md §3.2): one pass over
//! `CMakeLists.txt`, `src/**` and `cmake/**`, shared by `check` and `graph`.
//!
//! 1. `root_src_include_targets` — CMake targets (counted once each) whose
//!    `target_include_directories` lists `${XRAY_SOURCE_DIR}/src` or
//!    `${CMAKE_SOURCE_DIR}/src`.
//! 2. `forbidden_layer_includes` — `#include` directives in `src/**` that break
//!    a [`layers`] rule. An include is resolved like the compiler would: the
//!    including file's directory (quoted form only), then the owning target's
//!    `target_include_directories`, then `src/`. Unresolved includes (system,
//!    `Externals/`, generated) are ignored.
//! 3. `global_singleton_refs_l0_l3` — whole-identifier `GEnv`, `Device`,
//!    `Engine`, `pInput`, `Console`, `g_pGameLevel` in C/C++ files of L0–L3
//!    modules, comments and string/char literals excluded.
//! 4. `legacy_platform_macros` — whole-identifier [`LEGACY_MACROS`] in C/C++
//!    files (comments and literals excluded) and CMake files (comments
//!    excluded) under `src/**` and `cmake/**`.

use std::collections::{BTreeMap, HashMap, HashSet};
use std::path::Path;

use serde::{Deserialize, Serialize};

use crate::cmake::CmakeModel;
use crate::layers::{self, ModuleDef};
use crate::scan::{self, CPP_EXTS};

pub const BASELINE_FILE: &str = "tools/ratchet_baseline.json";
pub const SINGLETONS: [&str; 6] = [
    "GEnv",
    "Device",
    "Engine",
    "pInput",
    "Console",
    "g_pGameLevel",
];
pub const LEGACY_MACROS: [&str; 12] = [
    "XR_PLATFORM_WINDOWS",
    "USE_DX11",
    "XRCORE_API",
    "XRENGINE_API",
    "XRGAME_API",
    "XRSOUND_API",
    "XRCDB_API",
    "ShadowOfChernobylMode",
    "ClearSkyMode",
    "XR_PLATFORM_ANDROID",
    "XR_PLATFORM_FREEBSD",
    "__EMSCRIPTEN__",
];

#[derive(Debug, Clone, Copy, Default, PartialEq, Eq, Serialize, Deserialize)]
pub struct Metrics {
    pub root_src_include_targets: u64,
    pub forbidden_layer_includes: u64,
    pub global_singleton_refs_l0_l3: u64,
    pub legacy_platform_macros: u64,
}

impl Metrics {
    pub fn named(&self) -> [(&'static str, u64); 4] {
        [
            ("root_src_include_targets", self.root_src_include_targets),
            ("forbidden_layer_includes", self.forbidden_layer_includes),
            (
                "global_singleton_refs_l0_l3",
                self.global_singleton_refs_l0_l3,
            ),
            ("legacy_platform_macros", self.legacy_platform_macros),
        ]
    }
}

/// `tools/ratchet_baseline.json`.
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Baseline {
    pub version: u32,
    #[serde(flatten)]
    pub metrics: Metrics,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct IncludeViolation {
    pub file: String,
    pub line: usize,
    /// Include text as written.
    pub target: String,
    pub rule: String,
}

/// Per-file results of the parallel scan.
#[derive(Debug, Default)]
struct FileResult {
    path: String,
    violations: Vec<IncludeViolation>,
    singletons: [u64; 6],
    macros: u64,
}

#[derive(Debug, Default)]
pub struct Analysis {
    pub cmake: CmakeModel,
    /// Sorted by file, then line.
    pub violations: Vec<IncludeViolation>,
    /// Singleton counts per C/C++ file of a mapped module (zero rows dropped).
    pub singletons_by_file: BTreeMap<String, [u64; 6]>,
    pub macro_count: u64,
}

impl Analysis {
    pub fn metrics(&self) -> Metrics {
        let l0_l3 = self
            .singletons_by_file
            .iter()
            .filter(|(p, _)| layers::module_of(p).is_some_and(|m| m.layer <= 3))
            .map(|(_, c)| c.iter().sum::<u64>())
            .sum();
        Metrics {
            root_src_include_targets: self.cmake.root_src_include_targets().len() as u64,
            forbidden_layer_includes: self.violations.len() as u64,
            global_singleton_refs_l0_l3: l0_l3,
            legacy_platform_macros: self.macro_count,
        }
    }

    /// Per-name singleton totals over files whose module satisfies `pick`.
    pub fn singleton_totals(&self, pick: &dyn Fn(&ModuleDef) -> bool) -> [u64; 6] {
        let mut t = [0u64; 6];
        for (p, c) in &self.singletons_by_file {
            if layers::module_of(p).is_some_and(pick) {
                for (a, b) in t.iter_mut().zip(c) {
                    *a += b;
                }
            }
        }
        t
    }
}

fn is_cmake_file(p: &str) -> bool {
    p.ends_with("CMakeLists.txt") || p.ends_with(".cmake") || p.ends_with(".cmake.in")
}

/// Resolve an include of `file` to an existing repo-relative path.
fn resolve(
    file: &str,
    inc: &scan::Include,
    files: &HashSet<String>,
    dirs: &BTreeMap<String, Vec<String>>,
) -> Option<String> {
    let file_dir = file.rsplit_once('/').map_or("", |(d, _)| d);
    let found =
        |base: &str| scan::normalize(&format!("{base}/{}", inc.path)).filter(|p| files.contains(p));
    if inc.quoted
        && let Some(p) = found(file_dir)
    {
        return Some(p);
    }
    // Owning target: the nearest directory (up to src/) that defines targets.
    let mut d = file_dir;
    while d.starts_with("src") {
        if let Some(inc_dirs) = dirs.get(d) {
            if let Some(p) = inc_dirs.iter().find_map(|i| found(i)) {
                return Some(p);
            }
            break;
        }
        d = d.rsplit_once('/').map_or("", |(p, _)| p);
    }
    found("src")
}

fn scan_file(
    root: &Path,
    path: &str,
    files: &HashSet<String>,
    dirs: &BTreeMap<String, Vec<String>>,
) -> FileResult {
    let mut r = FileResult {
        path: path.to_string(),
        ..FileResult::default()
    };
    let text = scan::read_lossy(&root.join(path));
    if is_cmake_file(path) {
        r.macros = scan::count_tokens(&scan::strip_cmake(&text), &LEGACY_MACROS)
            .iter()
            .sum();
        return r;
    }
    let no_comments = scan::strip_cpp(&text, false);
    let code = scan::strip_cpp(&no_comments, true);
    r.macros = scan::count_tokens(&code, &LEGACY_MACROS).iter().sum();
    let Some(from) = layers::module_of(path) else {
        return r;
    };
    let counts = scan::count_tokens(&code, &SINGLETONS);
    r.singletons.copy_from_slice(&counts);
    for inc in scan::includes(&no_comments) {
        let Some(target) = resolve(path, &inc, files, dirs) else {
            continue;
        };
        let Some(to) = layers::module_of(&target) else {
            continue;
        };
        if let Some(rule) = layers::violation(from, to, &target) {
            r.violations.push(IncludeViolation {
                file: path.to_string(),
                line: inc.line,
                target: inc.path,
                rule,
            });
        }
    }
    r
}

/// Scan the repo at `root`. Deterministic: results do not depend on thread count.
pub fn analyze(root: &Path) -> Analysis {
    let cmake = CmakeModel::load(root);
    let dirs = cmake.include_dirs_by_dir();
    let src_files = scan::walk(root, "src");
    let file_set: HashSet<String> = src_files.iter().cloned().collect();
    let mut work: Vec<String> = src_files
        .into_iter()
        .filter(|p| scan::has_ext(p, &CPP_EXTS) || is_cmake_file(p))
        .collect();
    work.extend(
        scan::walk(root, "cmake")
            .into_iter()
            .filter(|p| is_cmake_file(p)),
    );

    let threads = std::thread::available_parallelism().map_or(1, |n| n.get().min(8));
    let chunk = work.len().div_ceil(threads).max(1);
    let mut results: Vec<FileResult> = std::thread::scope(|s| {
        let handles: Vec<_> = work
            .chunks(chunk)
            .map(|part| {
                let (files, dirs) = (&file_set, &dirs);
                s.spawn(move || {
                    part.iter()
                        .map(|p| scan_file(root, p, files, dirs))
                        .collect::<Vec<_>>()
                })
            })
            .collect();
        handles
            .into_iter()
            .flat_map(|h| h.join().expect("scan thread panicked"))
            .collect()
    });
    results.sort_by(|a, b| a.path.cmp(&b.path));

    let mut a = Analysis {
        cmake,
        ..Analysis::default()
    };
    for r in results {
        a.macro_count += r.macros;
        if r.singletons.iter().any(|&c| c > 0) {
            a.singletons_by_file.insert(r.path, r.singletons);
        }
        a.violations.extend(r.violations);
    }
    a
}

pub fn load_baseline(root: &Path) -> Result<Option<Baseline>, String> {
    let path = root.join(BASELINE_FILE);
    let text = match std::fs::read_to_string(&path) {
        Ok(t) => t,
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(None),
        Err(e) => return Err(format!("cannot read {BASELINE_FILE}: {e}")),
    };
    serde_json::from_str(&text)
        .map(Some)
        .map_err(|e| format!("{BASELINE_FILE} is not valid: {e}"))
}

pub fn write_baseline(root: &Path, metrics: &Metrics) -> std::io::Result<()> {
    let path = root.join(BASELINE_FILE);
    if let Some(dir) = path.parent() {
        std::fs::create_dir_all(dir)?;
    }
    let b = Baseline {
        version: 1,
        metrics: *metrics,
    };
    let text = serde_json::to_string_pretty(&b).expect("baseline serializes");
    std::fs::write(path, text + "\n")
}

/// Metrics above their ceiling: `(name, value, baseline)`.
pub fn regressions(m: &Metrics, b: &Metrics) -> Vec<(&'static str, u64, u64)> {
    m.named()
        .into_iter()
        .zip(b.named())
        .filter(|((_, v), (_, base))| v > base)
        .map(|((n, v), (_, base))| (n, v, base))
        .collect()
}

/// Metrics below their ceiling (lock them in with `--update-baseline`).
pub fn improvements(m: &Metrics, b: &Metrics) -> Vec<(&'static str, u64, u64)> {
    m.named()
        .into_iter()
        .zip(b.named())
        .filter(|((_, v), (_, base))| v < base)
        .map(|((n, v), (_, base))| (n, v, base))
        .collect()
}

/// Per-module singleton map (`{"GEnv": 19, …}`), zero entries dropped.
pub fn singleton_map(counts: &[u64; 6]) -> serde_json::Map<String, serde_json::Value> {
    SINGLETONS
        .iter()
        .zip(counts)
        .filter(|(_, c)| **c > 0)
        .map(|(n, c)| (n.to_string(), (*c).into()))
        .collect()
}

/// Group singleton totals by module path for `graph --singletons`.
pub fn singletons_by_module(a: &Analysis) -> Vec<(&'static ModuleDef, [u64; 6])> {
    let mut m: HashMap<&'static str, (&'static ModuleDef, [u64; 6])> = HashMap::new();
    for (p, c) in &a.singletons_by_file {
        let Some(def) = layers::module_of(p).filter(|d| d.layer <= 3) else {
            continue;
        };
        let e = m.entry(def.path).or_insert((def, [0; 6]));
        for (x, y) in e.1.iter_mut().zip(c) {
            *x += y;
        }
    }
    let mut v: Vec<_> = m.into_values().collect();
    v.sort_by(|a, b| {
        let (ta, tb) = (a.1.iter().sum::<u64>(), b.1.iter().sum::<u64>());
        tb.cmp(&ta).then(a.0.path.cmp(b.0.path))
    });
    v
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use std::fs;
    use std::path::PathBuf;

    /// A miniature repo exercising every metric.
    pub(crate) fn fixture(tag: &str) -> PathBuf {
        let root =
            std::env::temp_dir().join(format!("xr-dev-ratchet-{tag}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        let w = |p: &str, s: &str| {
            let f = root.join(p);
            fs::create_dir_all(f.parent().unwrap()).unwrap();
            fs::write(f, s).unwrap();
        };
        w(
            "CMakeLists.txt",
            "set(XRAY_SOURCE_DIR \"${CMAKE_CURRENT_SOURCE_DIR}\")\n",
        );
        w(
            "src/xrCore/CMakeLists.txt",
            "add_library(xrCore)\ntarget_include_directories(xrCore PRIVATE \"${XRAY_SOURCE_DIR}/src\")\n",
        );
        w(
            "src/xrSound/CMakeLists.txt",
            "add_library(xrSound)\ntarget_include_directories(xrSound PRIVATE\n  \
             \"${CMAKE_SOURCE_DIR}/src\"\n  \"${XRAY_SOURCE_DIR}/src/xrEngine\")\n\
             target_link_libraries(xrSound PRIVATE xrCore xrAPI OpenAL::OpenAL)\n# USE_DX11\n",
        );
        w(
            "src/xrEngine/CMakeLists.txt",
            "add_library(xrEngine)\ntarget_link_libraries(xrEngine PRIVATE xrCore xrSound)\n\
             if(USE_DX11)\nendif()\n",
        );
        w(
            "src/xrCore/xrCore.h",
            "#pragma once\nclass XRCORE_API xrCore {};\n",
        );
        w(
            "src/xrCore/log.cpp",
            "#include \"xrCore.h\"\n#include \"Include/xrAPI/xrAPI.h\"\n// Device GEnv\nvoid f() { GEnv.x = \"Device\"; }\n",
        );
        w(
            "src/Include/xrAPI/xrAPI.h",
            "#pragma once\nextern int GEnv;\n",
        );
        w("src/xrEngine/Environment.h", "#pragma once\n");
        w(
            "src/xrEngine/device.cpp",
            "#include \"xrSound/Sound.h\"\nvoid g() { Device.x(); Engine.y(); }\n",
        );
        w("src/xrSound/Sound.h", "#pragma once\n");
        w(
            "src/xrSound/Sound.cpp",
            "#include \"Sound.h\"\n#include \"Environment.h\"\n#include \"xrPhysics/Phys.h\"\n\
             #include <vector>\n#if defined(XR_PLATFORM_WINDOWS) || defined(__EMSCRIPTEN__)\n#endif\n\
             int x = Device.y;\n",
        );
        w("src/xrPhysics/Phys.h", "#pragma once\nint pInput;\n");
        w(
            "src/xrGame/Level.cpp",
            "#include \"xrEngine/Environment.h\"\nint a = g_pGameLevel + GEnv;\n",
        );
        w(
            "src/editors/x.cpp",
            "#include \"xrGame/Level.cpp\"\nint d = Device;\n",
        );
        w(
            "cmake/XRay.Build.cmake",
            "if(XR_PLATFORM_ANDROID) # ClearSkyMode\nendif()\n",
        );
        root
    }

    #[test]
    fn fixture_metrics() {
        let root = fixture("metrics");
        let a = analyze(&root);
        let m = a.metrics();
        assert_eq!(m.root_src_include_targets, 2, "xrCore + xrSound");
        let rules: Vec<(&str, usize, &str, &str)> = a
            .violations
            .iter()
            .map(|v| (v.file.as_str(), v.line, v.target.as_str(), v.rule.as_str()))
            .collect();
        assert_eq!(
            rules,
            vec![
                ("src/xrCore/log.cpp", 2, "Include/xrAPI/xrAPI.h", "L0->L3"),
                ("src/xrSound/Sound.cpp", 2, "Environment.h", "L2->L3"),
                ("src/xrSound/Sound.cpp", 3, "xrPhysics/Phys.h", "L2->L2"),
            ]
        );
        assert_eq!(m.forbidden_layer_includes, 3);
        // log.cpp GEnv(1) + xrAPI.h GEnv(1) + device.cpp Device+Engine(2) + Sound.cpp Device(1)
        // + Phys.h pInput(1); xrGame (L4) and editors (unmapped) excluded.
        assert_eq!(m.global_singleton_refs_l0_l3, 6);
        // XRCORE_API, XR_PLATFORM_WINDOWS, __EMSCRIPTEN__, USE_DX11 (xrEngine CMake),
        // XR_PLATFORM_ANDROID (cmake/); comments excluded.
        assert_eq!(m.legacy_platform_macros, 5);
        assert_eq!(a.singleton_totals(&|d| d.layer == 4), [1, 0, 0, 0, 0, 1]);
        let by_mod = singletons_by_module(&a);
        assert_eq!(by_mod[0].0.path, "xrEngine");
        assert_eq!(by_mod[0].1.iter().sum::<u64>(), 2);
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn baseline_roundtrip_and_comparison() {
        let root = fixture("baseline");
        assert_eq!(load_baseline(&root).unwrap(), None);
        let m = analyze(&root).metrics();
        write_baseline(&root, &m).unwrap();
        let text = fs::read_to_string(root.join(BASELINE_FILE)).unwrap();
        assert!(text.contains("\"root_src_include_targets\": 2"), "{text}");
        assert!(text.starts_with("{\n  \"version\": 1,"), "{text}");
        let b = load_baseline(&root).unwrap().unwrap();
        assert_eq!(b.metrics, m);
        assert!(regressions(&m, &b.metrics).is_empty());

        let worse = Metrics {
            forbidden_layer_includes: m.forbidden_layer_includes + 1,
            legacy_platform_macros: m.legacy_platform_macros - 1,
            ..m
        };
        assert_eq!(
            regressions(&worse, &b.metrics),
            vec![("forbidden_layer_includes", 4, 3)]
        );
        assert_eq!(
            improvements(&worse, &b.metrics),
            vec![("legacy_platform_macros", 4, 5)]
        );
        fs::write(root.join(BASELINE_FILE), "{not json").unwrap();
        assert!(load_baseline(&root).is_err());
        fs::remove_dir_all(&root).unwrap();
    }
}
