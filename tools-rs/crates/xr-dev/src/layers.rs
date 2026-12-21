//! The L0–L4 module map (ROADMAP.md §2.1) and the `#include` layer rules
//! (ROADMAP.md §3.2) used by `forbidden_layer_includes` and `graph`.
//!
//! Directories not listed here (`editors`, `dummy`, `xrGameSpy`,
//! `utils/xrLC_Light`, `utils/mp_*`, `Include/editor`, files directly in
//! `src/`) are outside the layer model: includes from or into them are not
//! checked.
//!
//! Rules for an include from module A (layer a) into a different module B
//! (layer b):
//! - `b > a` (upward) is forbidden for every layer: `L0->L1`, `L2->L3`, …
//! - L2 → L2 is forbidden when the services differ (`audio`, `render`,
//!   `physics`, `scripting`, `ui_core`, `devtools`): rule `L2->L2`.
//! - L4 → L0..L3 is forbidden only into a *migrated* (non-legacy) module and
//!   only outside its public `include/` tree: rule `L4->L<b>-private`. Legacy
//!   directories (`xrCore`, `xrEngine`, …) have no public/private split yet, so
//!   `xrGame` → `xrCore/…` is not counted; the rule bites once a module moves
//!   to its target directory.

/// One directory (relative to `src/`) and its place in the target architecture.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct ModuleDef {
    pub path: &'static str,
    pub layer: u8,
    /// Target module / L2 service name (`core`, `audio`, `render`, `game/cop`, …).
    pub group: &'static str,
    /// Legacy X-Ray directory (true) or target-architecture directory (false).
    pub legacy: bool,
}

const fn m(path: &'static str, layer: u8, group: &'static str, legacy: bool) -> ModuleDef {
    ModuleDef {
        path,
        layer,
        group,
        legacy,
    }
}

pub const MODULES: &[ModuleDef] = &[
    // L0 legacy
    m("xrCore", 0, "core", true),
    m("xrCommon", 0, "core", true),
    m("Common", 0, "core", true),
    m("xrCDB", 0, "cdb", true),
    m("xrMaterialSystem", 0, "materials", true),
    m("utils/xrMiscMath", 0, "math", true),
    // L2 legacy
    m("xrSound", 2, "audio", true),
    m("Layers/xrRender", 2, "render", true),
    m("Layers/xrRenderGL", 2, "render", true),
    m("Layers/xrRenderPC_GL", 2, "render", true),
    m("Layers/xrRender_R2", 2, "render", true),
    m("Layers/xrRenderDX11", 2, "render", true),
    m("Layers/xrRenderPC_R4", 2, "render", true),
    // Render interface headers shared with the engine (part of render).
    m("Include/xrRender", 2, "render", true),
    m("xrParticles", 2, "render", true),
    m("xrPhysics", 2, "physics", true),
    m("xrScriptEngine", 2, "scripting", true),
    m("xrUICore", 2, "ui_core", true),
    m("utils/xrCompress", 2, "devtools", true),
    // L3 legacy (`Include/xrAPI/xrAPI.h` is the `GEnv` header of xrAPI).
    m("xrEngine", 3, "engine", true),
    m("xr_3da", 3, "engine", true),
    m("Layers/xrAPI", 3, "engine", true),
    m("Include/xrAPI", 3, "engine", true),
    m("xrNetServer", 3, "engine", true),
    // L4 legacy
    m("xrGame", 4, "game/cop", true),
    m("xrServerEntities", 4, "game/cop", true),
    m("xrAICore", 4, "game/cop", true),
    // Target directories
    m("core", 0, "core", false),
    m("vfs", 0, "vfs", false),
    m("math", 0, "math", false),
    m("cdb", 0, "cdb", false),
    m("materials", 0, "materials", false),
    m("platform", 1, "platform", false),
    m("audio", 2, "audio", false),
    m("render", 2, "render", false),
    m("physics", 2, "physics", false),
    m("scripting", 2, "scripting", false),
    m("ui_core", 2, "ui_core", false),
    m("devtools", 2, "devtools", false),
    m("engine", 3, "engine", false),
    m("game/cop", 4, "game/cop", false),
];

/// Module of a repo-relative path (`src/xrSound/x.cpp`), longest prefix wins.
pub fn module_of(repo_path: &str) -> Option<&'static ModuleDef> {
    let rel = repo_path.strip_prefix("src/")?;
    MODULES
        .iter()
        .filter(|m| {
            rel.strip_prefix(m.path)
                .is_some_and(|r| r.is_empty() || r.starts_with('/'))
        })
        .max_by_key(|m| m.path.len())
}

/// Path inside the module directory (`src/audio/include/a.h` → `include/a.h`).
fn inside<'a>(repo_path: &'a str, m: &ModuleDef) -> &'a str {
    repo_path
        .strip_prefix("src/")
        .and_then(|r| r.strip_prefix(m.path))
        .map_or("", |r| r.trim_start_matches('/'))
}

/// Rule name when an include from `from` into the file `to_path` (module `to`)
/// is forbidden, else `None`.
pub fn violation(from: &ModuleDef, to: &ModuleDef, to_path: &str) -> Option<String> {
    if from.path == to.path {
        return None;
    }
    let (a, b) = (from.layer, to.layer);
    if a == 4 {
        let public = inside(to_path, to).starts_with("include/");
        return (b < 4 && !to.legacy && !public).then(|| format!("L4->L{b}-private"));
    }
    if b > a {
        return Some(format!("L{a}->L{b}"));
    }
    if a == 2 && b == 2 && from.group != to.group {
        return Some("L2->L2".to_string());
    }
    None
}

pub fn layer_name(layer: u8) -> String {
    format!("L{layer}")
}

#[cfg(test)]
mod tests {
    use super::*;

    fn rule(from: &str, to: &str) -> Option<String> {
        violation(module_of(from).unwrap(), module_of(to).unwrap(), to)
    }

    #[test]
    fn mapping() {
        assert_eq!(module_of("src/xrSound/a.cpp").unwrap().group, "audio");
        assert_eq!(module_of("src/utils/xrMiscMath/x.h").unwrap().layer, 0);
        assert_eq!(
            module_of("src/Layers/xrRenderPC_GL/x.cpp").unwrap().group,
            "render"
        );
        assert_eq!(
            module_of("src/Layers/xrRender/x.cpp").unwrap().path,
            "Layers/xrRender"
        );
        assert_eq!(module_of("src/Layers/xrAPI/x.cpp").unwrap().layer, 3);
        assert_eq!(module_of("src/game/cop/x.cpp").unwrap().layer, 4);
        assert!(!module_of("src/audio/src/x.cpp").unwrap().legacy);
        assert!(module_of("src/editors/x.cpp").is_none());
        assert!(module_of("src/xrGameSpy/x.cpp").is_none());
        assert!(
            module_of("src/xrCoreX/x.cpp").is_none(),
            "component match, not prefix"
        );
        assert!(module_of("Externals/x.h").is_none());
    }

    #[test]
    fn layer_rules() {
        // Upward
        assert_eq!(
            rule("src/xrCDB/a.cpp", "src/Include/xrAPI/xrAPI.h").unwrap(),
            "L0->L3"
        );
        assert_eq!(
            rule("src/core/a.cpp", "src/platform/x.h").unwrap(),
            "L0->L1"
        );
        assert_eq!(
            rule("src/platform/a.cpp", "src/audio/x.h").unwrap(),
            "L1->L2"
        );
        assert_eq!(
            rule("src/xrSound/a.cpp", "src/xrEngine/Environment.h").unwrap(),
            "L2->L3"
        );
        assert_eq!(
            rule("src/xrEngine/a.cpp", "src/xrGame/x.h").unwrap(),
            "L3->L4"
        );
        // Peer L2 services
        assert_eq!(
            rule("src/xrSound/a.cpp", "src/xrPhysics/x.h").unwrap(),
            "L2->L2"
        );
        assert_eq!(
            rule("src/xrUICore/a.cpp", "src/xrScriptEngine/x.h").unwrap(),
            "L2->L2"
        );
        // Allowed
        assert_eq!(
            rule("src/xrParticles/a.cpp", "src/Layers/xrRender/x.h"),
            None
        );
        assert_eq!(rule("src/xrEngine/a.cpp", "src/xrSound/x.h"), None);
        assert_eq!(rule("src/xrCDB/a.cpp", "src/xrCore/x.h"), None);
        assert_eq!(rule("src/xrEngine/a.cpp", "src/Layers/xrAPI/x.h"), None);
        assert_eq!(rule("src/xrSound/a.cpp", "src/xrSound/x.h"), None);
        // L4: legacy dirs are whole-public, migrated modules only via include/
        assert_eq!(rule("src/xrGame/a.cpp", "src/xrEngine/x.h"), None);
        assert_eq!(
            rule("src/xrGame/a.cpp", "src/audio/include/audio/IAudio.h"),
            None
        );
        assert_eq!(
            rule("src/xrGame/a.cpp", "src/audio/src/impl.h").unwrap(),
            "L4->L2-private"
        );
        assert_eq!(rule("src/game/cop/a.cpp", "src/xrServerEntities/x.h"), None);
    }
}
