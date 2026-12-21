//! Minimal `CMakePresets.json` reader: finds a configure preset, follows its
//! `inherits` chain and expands the macros CMake allows in `binaryDir`.
//!
//! Not supported (not used by this repo): `include`, `CMakeUserPresets.json`,
//! `condition`. A preset hidden behind those is reported as not found.

use std::collections::HashMap;
use std::fmt;
use std::path::{Path, PathBuf};

use serde::Deserialize;

pub const PRESETS_FILE: &str = "CMakePresets.json";

#[derive(Debug, Deserialize)]
struct PresetsFile {
    #[serde(default, rename = "configurePresets")]
    configure_presets: Vec<RawPreset>,
}

#[derive(Debug, Deserialize)]
struct RawPreset {
    name: String,
    #[serde(default)]
    hidden: bool,
    #[serde(default)]
    inherits: Option<Inherits>,
    #[serde(rename = "binaryDir")]
    binary_dir: Option<String>,
    generator: Option<String>,
}

#[derive(Debug, Deserialize)]
#[serde(untagged)]
enum Inherits {
    One(String),
    Many(Vec<String>),
}

impl RawPreset {
    fn parents(&self) -> &[String] {
        match &self.inherits {
            None => &[],
            Some(Inherits::One(p)) => std::slice::from_ref(p),
            Some(Inherits::Many(ps)) => ps,
        }
    }
}

/// A configure preset with inheritance and macros resolved.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct ResolvedPreset {
    pub name: String,
    pub binary_dir: PathBuf,
    pub generator: Option<String>,
}

#[derive(Debug, PartialEq, Eq)]
pub enum PresetError {
    MissingFile(PathBuf),
    Invalid(String),
    NotFound {
        name: String,
        available: Vec<String>,
    },
    Hidden(String),
    UnknownParent {
        preset: String,
        parent: String,
    },
    Cycle(String),
    NoBinaryDir(String),
    BadMacro {
        preset: String,
        value: String,
    },
}

impl fmt::Display for PresetError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Self::MissingFile(p) => write!(f, "{} not found", p.display()),
            Self::Invalid(e) => write!(f, "{PRESETS_FILE} is not valid: {e}"),
            Self::NotFound { name, available } => write!(
                f,
                "configure preset '{name}' not found; available: {}",
                if available.is_empty() {
                    "(none)".to_string()
                } else {
                    available.join(", ")
                }
            ),
            Self::Hidden(n) => write!(f, "preset '{n}' is hidden (base preset only)"),
            Self::UnknownParent { preset, parent } => {
                write!(f, "preset '{preset}' inherits unknown preset '{parent}'")
            }
            Self::Cycle(chain) => write!(f, "inherits cycle: {chain}"),
            Self::NoBinaryDir(n) => write!(f, "preset '{n}' has no binaryDir (own or inherited)"),
            Self::BadMacro { preset, value } => {
                write!(
                    f,
                    "preset '{preset}': unsupported macro in binaryDir '{value}'"
                )
            }
        }
    }
}

/// Read `<source_dir>/CMakePresets.json` and resolve `name`.
pub fn load(
    source_dir: &Path,
    name: &str,
    env: &dyn Fn(&str) -> Option<String>,
) -> Result<ResolvedPreset, PresetError> {
    let path = source_dir.join(PRESETS_FILE);
    let json = std::fs::read_to_string(&path).map_err(|_| PresetError::MissingFile(path))?;
    resolve(&json, source_dir, name, env)
}

/// Resolve configure preset `name` from presets JSON text.
pub fn resolve(
    json: &str,
    source_dir: &Path,
    name: &str,
    env: &dyn Fn(&str) -> Option<String>,
) -> Result<ResolvedPreset, PresetError> {
    let file: PresetsFile =
        serde_json::from_str(json).map_err(|e| PresetError::Invalid(e.to_string()))?;
    let by_name: HashMap<&str, &RawPreset> = file
        .configure_presets
        .iter()
        .map(|p| (p.name.as_str(), p))
        .collect();

    let Some(preset) = by_name.get(name) else {
        let mut available: Vec<String> = file
            .configure_presets
            .iter()
            .filter(|p| !p.hidden)
            .map(|p| p.name.clone())
            .collect();
        available.sort();
        return Err(PresetError::NotFound {
            name: name.to_string(),
            available,
        });
    };
    if preset.hidden {
        return Err(PresetError::Hidden(name.to_string()));
    }
    check_chain(&by_name, name, &mut Vec::new())?;

    let raw_dir = inherited(&by_name, name, |p| p.binary_dir.as_deref())
        .ok_or_else(|| PresetError::NoBinaryDir(name.to_string()))?;
    let generator = inherited(&by_name, name, |p| p.generator.as_deref()).map(str::to_string);

    let ctx = MacroCtx {
        source_dir,
        preset_name: name,
        generator: generator.as_deref(),
        env,
    };
    let expanded = expand_macros(raw_dir, &ctx).ok_or_else(|| PresetError::BadMacro {
        preset: name.to_string(),
        value: raw_dir.to_string(),
    })?;
    let dir = PathBuf::from(expanded);
    // CMake: a relative binaryDir is relative to the source directory.
    let binary_dir = if dir.is_absolute() {
        dir
    } else {
        source_dir.join(dir)
    };
    Ok(ResolvedPreset {
        name: name.to_string(),
        binary_dir,
        generator,
    })
}

/// Walk every ancestor once: reject unknown parents and cycles.
fn check_chain(
    by_name: &HashMap<&str, &RawPreset>,
    name: &str,
    stack: &mut Vec<String>,
) -> Result<(), PresetError> {
    if stack.iter().any(|s| s == name) {
        stack.push(name.to_string());
        return Err(PresetError::Cycle(stack.join(" -> ")));
    }
    stack.push(name.to_string());
    for parent in by_name[name].parents() {
        if !by_name.contains_key(parent.as_str()) {
            return Err(PresetError::UnknownParent {
                preset: name.to_string(),
                parent: parent.clone(),
            });
        }
        check_chain(by_name, parent, stack)?;
    }
    stack.pop();
    Ok(())
}

/// CMake rule: own value first, then parents depth-first in `inherits` order.
/// Requires a chain already validated by [`check_chain`].
fn inherited<'a>(
    by_name: &HashMap<&str, &'a RawPreset>,
    name: &str,
    field: fn(&'a RawPreset) -> Option<&'a str>,
) -> Option<&'a str> {
    let preset = by_name[name];
    field(preset).or_else(|| {
        preset
            .parents()
            .iter()
            .find_map(|parent| inherited(by_name, parent, field))
    })
}

struct MacroCtx<'a> {
    source_dir: &'a Path,
    preset_name: &'a str,
    generator: Option<&'a str>,
    env: &'a dyn Fn(&str) -> Option<String>,
}

/// Expand `${sourceDir}`, `${sourceParentDir}`, `${sourceDirName}`, `${presetName}`,
/// `${generator}`, `${hostSystemName}`, `${dollar}`, `$env{X}`, `$penv{X}`.
/// Returns `None` on an unknown or unterminated macro.
fn expand_macros(value: &str, ctx: &MacroCtx<'_>) -> Option<String> {
    let mut out = String::with_capacity(value.len());
    let mut rest = value;
    while let Some(pos) = rest.find('$') {
        out.push_str(&rest[..pos]);
        let tail = &rest[pos..];
        let (kind, body_start) = if tail.starts_with("${") {
            ("", 2)
        } else if tail.starts_with("$env{") {
            ("env", 5)
        } else if tail.starts_with("$penv{") {
            ("env", 6)
        } else {
            out.push('$');
            rest = &tail[1..];
            continue;
        };
        let body = &tail[body_start..];
        let end = body.find('}')?;
        let key = &body[..end];
        let replacement = if kind == "env" {
            (ctx.env)(key).unwrap_or_default()
        } else {
            match key {
                "sourceDir" => ctx.source_dir.to_string_lossy().into_owned(),
                "sourceParentDir" => ctx
                    .source_dir
                    .parent()
                    .map(|p| p.to_string_lossy().into_owned())
                    .unwrap_or_default(),
                "sourceDirName" => ctx
                    .source_dir
                    .file_name()
                    .map(|n| n.to_string_lossy().into_owned())
                    .unwrap_or_default(),
                "presetName" => ctx.preset_name.to_string(),
                "generator" => ctx.generator.unwrap_or_default().to_string(),
                "hostSystemName" => host_system_name().to_string(),
                "dollar" => "$".to_string(),
                _ => return None,
            }
        };
        out.push_str(&replacement);
        rest = &body[end + 1..];
    }
    out.push_str(rest);
    Some(out)
}

fn host_system_name() -> &'static str {
    match std::env::consts::OS {
        "linux" => "Linux",
        "macos" => "Darwin",
        "windows" => "Windows",
        other => other,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const FIXTURE: &str = r#"{
      "version": 6,
      "configurePresets": [
        { "name": "base", "hidden": true, "generator": "Ninja",
          "binaryDir": "${sourceDir}/build/${presetName}" },
        { "name": "linux-base", "hidden": true, "inherits": "base",
          "cacheVariables": { "XRAY_LINKER": "lld" } },
        { "name": "linux-headless-debug", "inherits": ["linux-base"] },
        { "name": "linux-release", "inherits": "linux-base",
          "binaryDir": "${sourceDir}/build/rel-${presetName}" },
        { "name": "macos-arm64-debug", "inherits": ["mac-dir", "base"] },
        { "name": "mac-dir", "hidden": true, "binaryDir": "$env{HOME}/build/openxray" },
        { "name": "relative", "binaryDir": "out/${presetName}" },
        { "name": "orphan" },
        { "name": "bad-parent", "inherits": "nope" },
        { "name": "loop-a", "inherits": "loop-b" },
        { "name": "loop-b", "inherits": "loop-a", "binaryDir": "x" },
        { "name": "bad-macro", "binaryDir": "${vendorThing}/x" }
      ]
    }"#;

    fn env(key: &str) -> Option<String> {
        (key == "HOME").then(|| "/home/u".to_string())
    }

    fn get(name: &str) -> Result<ResolvedPreset, PresetError> {
        resolve(FIXTURE, Path::new("/src/xray"), name, &env)
    }

    #[test]
    fn inherits_chain_resolves_binary_dir_and_generator() {
        let p = get("linux-headless-debug").unwrap();
        assert_eq!(
            p.binary_dir,
            PathBuf::from("/src/xray/build/linux-headless-debug")
        );
        assert_eq!(p.generator.as_deref(), Some("Ninja"));
    }

    #[test]
    fn own_binary_dir_wins_over_parent() {
        let p = get("linux-release").unwrap();
        assert_eq!(
            p.binary_dir,
            PathBuf::from("/src/xray/build/rel-linux-release")
        );
    }

    #[test]
    fn earlier_parent_wins_and_env_macro_expands() {
        let p = get("macos-arm64-debug").unwrap();
        assert_eq!(p.binary_dir, PathBuf::from("/home/u/build/openxray"));
        // generator comes from the second parent
        assert_eq!(p.generator.as_deref(), Some("Ninja"));
    }

    #[test]
    fn relative_binary_dir_is_under_source_dir() {
        assert_eq!(
            get("relative").unwrap().binary_dir,
            PathBuf::from("/src/xray/out/relative")
        );
    }

    #[test]
    fn missing_preset_lists_visible_presets() {
        let PresetError::NotFound { name, available } = get("linux-nope").unwrap_err() else {
            panic!("expected NotFound")
        };
        assert_eq!(name, "linux-nope");
        assert!(available.contains(&"linux-headless-debug".to_string()));
        assert!(
            !available.contains(&"base".to_string()),
            "hidden presets are not offered"
        );
    }

    #[test]
    fn errors() {
        assert_eq!(get("base").unwrap_err(), PresetError::Hidden("base".into()));
        assert_eq!(
            get("orphan").unwrap_err(),
            PresetError::NoBinaryDir("orphan".into())
        );
        assert!(matches!(
            get("bad-parent").unwrap_err(),
            PresetError::UnknownParent { .. }
        ));
        assert_eq!(
            get("loop-a").unwrap_err(),
            PresetError::Cycle("loop-a -> loop-b -> loop-a".into())
        );
        assert!(matches!(
            get("bad-macro").unwrap_err(),
            PresetError::BadMacro { .. }
        ));
        assert!(matches!(
            resolve("{ not json", Path::new("/s"), "x", &env).unwrap_err(),
            PresetError::Invalid(_)
        ));
    }

    #[test]
    fn macro_expansion() {
        let ctx = MacroCtx {
            source_dir: Path::new("/a/b/xray"),
            preset_name: "p",
            generator: Some("Ninja"),
            env: &env,
        };
        assert_eq!(
            expand_macros(
                "${sourceParentDir}|${sourceDirName}|${generator}|${dollar}|$penv{HOME}|$x",
                &ctx
            )
            .unwrap(),
            "/a/b|xray|Ninja|$|/home/u|$x"
        );
        assert_eq!(expand_macros("$env{UNSET}/x", &ctx).unwrap(), "/x");
        assert_eq!(expand_macros("${sourceDir", &ctx), None);
    }

    #[test]
    fn load_reports_missing_file() {
        let dir =
            std::env::temp_dir().join(format!("xr-dev-presets-missing-{}", std::process::id()));
        assert!(matches!(
            load(&dir, "x", &env).unwrap_err(),
            PresetError::MissingFile(_)
        ));
    }
}
