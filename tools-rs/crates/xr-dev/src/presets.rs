//! Minimal `CMakePresets.json` reader: finds a configure preset, follows its
//! `inherits` chain, and expands the macros CMake allows in `binaryDir` and
//! `environment`.
//!
//! Not supported (not used by this repo): `include`, `CMakeUserPresets.json`,
//! `condition`. A preset hidden behind those is reported as not found.

use std::collections::{BTreeMap, HashMap};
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
    /// `null` values unset an inherited variable.
    #[serde(default)]
    environment: BTreeMap<String, Option<String>>,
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
    /// Merged `environment` (child over parent, earlier parent over later),
    /// expanded for this host, sorted by name. An entry whose `$env{X}` is
    /// unset here is dropped instead of becoming a broken path.
    pub environment: Vec<(String, String)>,
    /// The same merged entries before macro expansion, for another host.
    pub environment_raw: Vec<(String, String)>,
}

impl ResolvedPreset {
    /// `environment_raw` as `(NAME, "double-quoted shell word")` for a remote
    /// POSIX shell: `$env{X}` becomes `${X}` (resolved remotely, so `HOME` is
    /// the remote home) and `${sourceDir}` becomes `remote_src`, a trusted
    /// shell expression such as `${HOME}/openxray`.
    pub fn sh_environment(&self, remote_src: &str) -> Vec<(String, String)> {
        self.environment_raw
            .iter()
            .filter_map(|(k, v)| {
                sh_word(v, &self.name, self.generator.as_deref(), remote_src)
                    .map(|w| (k.clone(), w))
            })
            .collect()
    }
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
                write!(f, "preset '{preset}': unsupported macro in '{value}'")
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
    let bad_macro = |value: &str| PresetError::BadMacro {
        preset: name.to_string(),
        value: value.to_string(),
    };
    // CMake substitutes an unset $env{} with "" in binaryDir.
    let (expanded, _) = expand_local(raw_dir, &ctx).ok_or_else(|| bad_macro(raw_dir))?;
    let dir = PathBuf::from(expanded);
    // CMake: a relative binaryDir is relative to the source directory.
    let binary_dir = if dir.is_absolute() {
        dir
    } else {
        source_dir.join(dir)
    };

    let mut environment_raw = Vec::new();
    let mut environment = Vec::new();
    for (key, value) in merged_env(&by_name, name) {
        if !is_env_name(key) {
            return Err(PresetError::Invalid(format!(
                "preset '{name}': invalid environment variable name '{key}'"
            )));
        }
        // `null` in a child unsets an inherited variable.
        let Some(value) = value else { continue };
        let (expanded, complete) = expand_local(value, &ctx).ok_or_else(|| bad_macro(value))?;
        environment_raw.push((key.to_string(), value.to_string()));
        if complete {
            environment.push((key.to_string(), expanded));
        }
    }

    Ok(ResolvedPreset {
        name: name.to_string(),
        binary_dir,
        generator,
        environment,
        environment_raw,
    })
}

/// Own entries first, then each parent (depth-first, in `inherits` order)
/// fills only the names not yet set.
fn merged_env<'a>(
    by_name: &HashMap<&str, &'a RawPreset>,
    name: &str,
) -> BTreeMap<&'a str, Option<&'a str>> {
    let preset = by_name[name];
    let mut out: BTreeMap<&'a str, Option<&'a str>> = preset
        .environment
        .iter()
        .map(|(k, v)| (k.as_str(), v.as_deref()))
        .collect();
    for parent in preset.parents() {
        for (k, v) in merged_env(by_name, parent) {
            out.entry(k).or_insert(v);
        }
    }
    out
}

fn is_env_name(s: &str) -> bool {
    let mut chars = s.chars();
    chars
        .next()
        .is_some_and(|c| c.is_ascii_alphabetic() || c == '_')
        && chars.all(|c| c.is_ascii_alphanumeric() || c == '_')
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

/// Macros accepted inside `${…}`.
const MACROS: [&str; 7] = [
    "sourceDir",
    "sourceParentDir",
    "sourceDirName",
    "presetName",
    "generator",
    "hostSystemName",
    "dollar",
];

#[derive(Debug, PartialEq, Eq)]
enum Tok<'a> {
    Text(&'a str),
    /// `${name}`, one of [`MACROS`].
    Macro(&'a str),
    /// `$env{X}` or `$penv{X}` (both read the process environment here).
    Env(&'a str),
}

/// Split a preset string into text and macros. `None` on an unknown or
/// unterminated macro.
fn tokenize(value: &str) -> Option<Vec<Tok<'_>>> {
    let mut out = Vec::new();
    let mut rest = value;
    while let Some(pos) = rest.find('$') {
        if pos > 0 {
            out.push(Tok::Text(&rest[..pos]));
        }
        let tail = &rest[pos..];
        let (is_env, start) = if tail.starts_with("${") {
            (false, 2)
        } else if tail.starts_with("$env{") {
            (true, 5)
        } else if tail.starts_with("$penv{") {
            (true, 6)
        } else {
            out.push(Tok::Text("$"));
            rest = &tail[1..];
            continue;
        };
        let body = &tail[start..];
        let end = body.find('}')?;
        let key = &body[..end];
        if is_env {
            out.push(Tok::Env(key));
        } else if MACROS.contains(&key) {
            out.push(Tok::Macro(key));
        } else {
            return None;
        }
        rest = &body[end + 1..];
    }
    if !rest.is_empty() {
        out.push(Tok::Text(rest));
    }
    Some(out)
}

struct MacroCtx<'a> {
    source_dir: &'a Path,
    preset_name: &'a str,
    generator: Option<&'a str>,
    env: &'a dyn Fn(&str) -> Option<String>,
}

/// Expand for this host. The flag is `false` when some `$env{X}` was unset
/// or empty (it was substituted with "").
fn expand_local(value: &str, ctx: &MacroCtx<'_>) -> Option<(String, bool)> {
    let mut out = String::with_capacity(value.len());
    let mut complete = true;
    for tok in tokenize(value)? {
        match tok {
            Tok::Text(t) => out.push_str(t),
            Tok::Env(k) => match (ctx.env)(k).filter(|v| !v.is_empty()) {
                Some(v) => out.push_str(&v),
                None => complete = false,
            },
            Tok::Macro(m) => out.push_str(&match m {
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
                _ => "$".to_string(), // dollar
            }),
        }
    }
    Some((out, complete))
}

/// Render as one double-quoted word for a remote POSIX shell (air15, macOS).
fn sh_word(
    value: &str,
    preset_name: &str,
    generator: Option<&str>,
    remote_src: &str,
) -> Option<String> {
    let (parent, dir_name) = remote_src.rsplit_once('/').unwrap_or(("", remote_src));
    let mut w = String::from("\"");
    for tok in tokenize(value)? {
        match tok {
            Tok::Text(t) => w.push_str(&dq_escape(t)),
            Tok::Env(k) if is_env_name(k) => w.push_str(&format!("${{{k}}}")),
            Tok::Env(_) => return None,
            Tok::Macro(m) => w.push_str(&match m {
                "sourceDir" => remote_src.to_string(),
                "sourceParentDir" => parent.to_string(),
                "sourceDirName" => dq_escape(dir_name),
                "presetName" => dq_escape(preset_name),
                "generator" => dq_escape(generator.unwrap_or_default()),
                "hostSystemName" => "Darwin".to_string(),
                _ => "\\$".to_string(), // dollar
            }),
        }
    }
    w.push('"');
    Some(w)
}

/// Escape the characters that stay special inside POSIX double quotes.
fn dq_escape(s: &str) -> String {
    let mut out = String::with_capacity(s.len());
    for c in s.chars() {
        if matches!(c, '\\' | '"' | '$' | '`') {
            out.push('\\');
        }
        out.push(c);
    }
    out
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
            expand_local(
                "${sourceParentDir}|${sourceDirName}|${generator}|${dollar}|$penv{HOME}|$x",
                &ctx
            )
            .unwrap(),
            ("/a/b|xray|Ninja|$|/home/u|$x".to_string(), true)
        );
        assert_eq!(
            expand_local("$env{UNSET}/x", &ctx).unwrap(),
            ("/x".to_string(), false)
        );
        assert_eq!(expand_local("${sourceDir", &ctx), None);
        assert_eq!(expand_local("${vendorThing}", &ctx), None);
    }

    #[test]
    fn remote_shell_words() {
        let w = |v: &str| sh_word(v, "macos-arm64-debug", Some("Ninja"), "${HOME}/openxray");
        assert_eq!(
            w("$env{HOME}/.cache/ccache").unwrap(),
            r#""${HOME}/.cache/ccache""#
        );
        assert_eq!(
            w("${sourceDir}/build/${presetName}").unwrap(),
            r#""${HOME}/openxray/build/macos-arm64-debug""#
        );
        assert_eq!(w(r#"a"b`c\d$e${dollar}"#).unwrap(), r#""a\"b\`c\\d\$e\$""#);
        assert_eq!(w("$env{BAD-NAME}"), None);
        assert_eq!(w("${nope}"), None);
    }

    const ENV_FIXTURE: &str = r#"{
      "version": 4,
      "configurePresets": [
        { "name": "base", "hidden": true, "binaryDir": "${sourceDir}/build/${presetName}",
          "environment": { "CCACHE_SLOPPINESS": "pch_defines,time_macros",
                           "XR_DROP": "base", "XR_OVERRIDE": "base" } },
        { "name": "linux-base", "hidden": true, "inherits": "base",
          "environment": { "CCACHE_DIR": "$env{HOME}/.cache/ccache", "XR_OVERRIDE": "linux" } },
        { "name": "linux-headless-debug", "inherits": "linux-base",
          "environment": { "XR_DROP": null, "XR_SRC": "${sourceDir}/x" } },
        { "name": "macos-base", "hidden": true, "inherits": "base" },
        { "name": "macos-arm64-debug", "inherits": "macos-base" },
        { "name": "bad-env", "binaryDir": "b", "environment": { "A-B": "x" } }
      ]
    }"#;

    #[test]
    fn environment_merges_along_inherits() {
        let p = resolve(
            ENV_FIXTURE,
            Path::new("/src/xray"),
            "linux-headless-debug",
            &env,
        )
        .unwrap();
        assert_eq!(
            p.environment,
            vec![
                ("CCACHE_DIR".into(), "/home/u/.cache/ccache".into()),
                ("CCACHE_SLOPPINESS".into(), "pch_defines,time_macros".into()),
                ("XR_OVERRIDE".into(), "linux".into()),
                ("XR_SRC".into(), "/src/xray/x".into()),
            ]
        );
        let mac = resolve(
            ENV_FIXTURE,
            Path::new("/src/xray"),
            "macos-arm64-debug",
            &env,
        )
        .unwrap();
        assert_eq!(
            mac.environment,
            vec![
                ("CCACHE_SLOPPINESS".into(), "pch_defines,time_macros".into()),
                ("XR_DROP".into(), "base".into()),
                ("XR_OVERRIDE".into(), "base".into()),
            ]
        );
        assert!(matches!(
            resolve(ENV_FIXTURE, Path::new("/s"), "bad-env", &env).unwrap_err(),
            PresetError::Invalid(_)
        ));
    }

    #[test]
    fn unset_home_drops_entry_locally_but_not_remotely() {
        let no_env = |_: &str| None;
        let p = resolve(
            ENV_FIXTURE,
            Path::new("/s"),
            "linux-headless-debug",
            &no_env,
        )
        .unwrap();
        assert!(p.environment.iter().all(|(k, _)| k != "CCACHE_DIR"));
        let remote = p.sh_environment("${HOME}/openxray");
        assert!(remote.contains(&(
            "CCACHE_DIR".to_string(),
            r#""${HOME}/.cache/ccache""#.to_string()
        )));
        assert!(remote.contains(&("XR_SRC".to_string(), r#""${HOME}/openxray/x""#.to_string())));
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
