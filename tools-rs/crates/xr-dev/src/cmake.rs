//! Minimal CMake reader for the ratchet and `graph`: targets
//! (`add_library`/`add_executable`), their `target_include_directories` and
//! `target_link_libraries`. Commands are read wherever they appear (also inside
//! `if()` blocks); generator expressions in link lists are ignored.

use std::collections::BTreeMap;
use std::path::Path;

use crate::scan::{normalize, read_lossy, strip_cmake, walk};

/// Root `src/` include directory spellings counted by `root_src_include_targets`.
pub const ROOT_SRC_INCLUDES: [&str; 2] = ["${XRAY_SOURCE_DIR}/src", "${CMAKE_SOURCE_DIR}/src"];

const SCOPE_KEYWORDS: [&str; 9] = [
    "PUBLIC",
    "PRIVATE",
    "INTERFACE",
    "SYSTEM",
    "BEFORE",
    "AFTER",
    "LINK_PUBLIC",
    "LINK_PRIVATE",
    "LINK_INTERFACE_LIBRARIES",
];
const LINK_KEYWORDS: [&str; 3] = ["debug", "optimized", "general"];

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct CmakeCommand {
    /// Lower-case command name.
    pub name: String,
    /// Arguments with quotes removed.
    pub args: Vec<String>,
}

/// Split CMake text into commands (comments already handled here).
pub fn parse_commands(text: &str) -> Vec<CmakeCommand> {
    let text = strip_cmake(text);
    let chars: Vec<char> = text.chars().collect();
    let mut out = Vec::new();
    let mut i = 0;
    while i < chars.len() {
        let c = chars[i];
        if !(c.is_ascii_alphabetic() || c == '_') || (i > 0 && is_word(chars[i - 1])) {
            i += 1;
            continue;
        }
        let start = i;
        while i < chars.len() && is_word(chars[i]) {
            i += 1;
        }
        let name: String = chars[start..i].iter().collect();
        let mut j = i;
        while j < chars.len() && (chars[j] == ' ' || chars[j] == '\t') {
            j += 1;
        }
        if chars.get(j) != Some(&'(') {
            continue;
        }
        let (args, end) = parse_args(&chars, j + 1);
        out.push(CmakeCommand {
            name: name.to_ascii_lowercase(),
            args,
        });
        i = end;
    }
    out
}

fn is_word(c: char) -> bool {
    c.is_ascii_alphanumeric() || c == '_'
}

/// Arguments from just after `(` up to the matching `)`; returns the index after it.
fn parse_args(chars: &[char], mut i: usize) -> (Vec<String>, usize) {
    let mut args = Vec::new();
    let mut cur = String::new();
    let mut has_arg = false;
    let mut depth = 1;
    let mut in_quote = false;
    while i < chars.len() {
        let c = chars[i];
        i += 1;
        if in_quote {
            match c {
                '\\' => {
                    if let Some(&n) = chars.get(i) {
                        cur.push(n);
                        i += 1;
                    }
                }
                '"' => in_quote = false,
                _ => cur.push(c),
            }
            continue;
        }
        match c {
            '"' => {
                in_quote = true;
                has_arg = true;
            }
            '(' => {
                depth += 1;
                cur.push(c);
                has_arg = true;
            }
            ')' => {
                depth -= 1;
                if depth == 0 {
                    break;
                }
                cur.push(c);
            }
            c if c.is_whitespace() => {
                if has_arg {
                    args.push(std::mem::take(&mut cur));
                    has_arg = false;
                }
            }
            _ => {
                cur.push(c);
                has_arg = true;
            }
        }
    }
    if has_arg {
        args.push(cur);
    }
    (args, i)
}

#[derive(Debug, Clone, Default, PartialEq, Eq)]
pub struct Target {
    pub name: String,
    /// Repo-relative directory of the CMakeLists.txt that defines it (or first
    /// mentions it, when not defined by `add_library`/`add_executable` here).
    pub dir: String,
    /// Defined by `add_library`/`add_executable` in the scanned files.
    pub defined: bool,
    /// `target_include_directories` contains a [`ROOT_SRC_INCLUDES`] entry.
    pub root_src_include: bool,
    /// Include directories resolved to repo-relative paths, in order.
    pub include_dirs: Vec<String>,
    /// Plain link items (no keywords, generator expressions or `ns::` imports).
    pub links: Vec<String>,
}

#[derive(Debug, Clone, Default)]
pub struct CmakeModel {
    pub targets: BTreeMap<String, Target>,
}

/// Strip a `$<BUILD_INTERFACE:…>`-style wrapper and a trailing `/`.
fn unwrap_genex(arg: &str) -> &str {
    let mut a = arg;
    if a.starts_with("$<")
        && let Some(colon) = a.find(':')
    {
        a = a[colon + 1..].trim_end_matches('>');
    }
    a.trim_end_matches('/')
}

pub fn is_root_src_include(arg: &str) -> bool {
    ROOT_SRC_INCLUDES.contains(&unwrap_genex(arg))
}

/// Resolve an include-directory argument to a repo-relative path.
fn resolve_dir(arg: &str, file_dir: &str) -> Option<String> {
    let a = unwrap_genex(arg);
    let mut s = a.to_string();
    for root_var in [
        "${XRAY_SOURCE_DIR}",
        "${CMAKE_SOURCE_DIR}",
        "${PROJECT_SOURCE_DIR}",
    ] {
        if let Some(rest) = s.strip_prefix(root_var) {
            s = rest.trim_start_matches('/').to_string();
            return (!s.contains("${")).then(|| normalize(&s)).flatten();
        }
    }
    for cur in ["${CMAKE_CURRENT_SOURCE_DIR}", "${CMAKE_CURRENT_LIST_DIR}"] {
        if let Some(rest) = s.strip_prefix(cur) {
            s = format!("{file_dir}/{rest}");
            return (!s.contains("${")).then(|| normalize(&s)).flatten();
        }
    }
    if s.is_empty() || s.contains("${") || s.contains("$<") || s.starts_with('/') {
        return None;
    }
    normalize(&format!("{file_dir}/{s}"))
}

impl CmakeModel {
    /// Feed one CMakeLists.txt (`dir` is its repo-relative directory).
    pub fn add_file(&mut self, dir: &str, text: &str) {
        for cmd in parse_commands(text) {
            let Some(name) = cmd.args.first() else {
                continue;
            };
            if name.contains("${") {
                continue;
            }
            match cmd.name.as_str() {
                "add_library" | "add_executable" => {
                    if cmd.args.iter().any(|a| a == "ALIAS" || a == "IMPORTED") {
                        continue;
                    }
                    let t = self.entry(name, dir);
                    t.defined = true;
                    t.dir = dir.to_string();
                }
                "target_include_directories" => {
                    let t = self.entry(name, dir);
                    for a in &cmd.args[1..] {
                        if SCOPE_KEYWORDS.contains(&a.as_str()) {
                            continue;
                        }
                        t.root_src_include |= is_root_src_include(a);
                        if let Some(d) = resolve_dir(a, dir)
                            && !t.include_dirs.contains(&d)
                        {
                            t.include_dirs.push(d);
                        }
                    }
                }
                "target_link_libraries" => {
                    let t = self.entry(name, dir);
                    for a in &cmd.args[1..] {
                        let plain = !a.is_empty()
                            && !a.contains("::")
                            && !a.contains('$')
                            && !a.starts_with('-')
                            && !SCOPE_KEYWORDS.contains(&a.as_str())
                            && !LINK_KEYWORDS.contains(&a.as_str());
                        if plain && !t.links.contains(a) {
                            t.links.push(a.clone());
                        }
                    }
                }
                _ => {}
            }
        }
    }

    fn entry(&mut self, name: &str, dir: &str) -> &mut Target {
        self.targets
            .entry(name.to_string())
            .or_insert_with(|| Target {
                name: name.to_string(),
                dir: dir.to_string(),
                ..Target::default()
            })
    }

    /// Read the root `CMakeLists.txt` and every `src/**/CMakeLists.txt`.
    pub fn load(root: &Path) -> Self {
        let mut m = Self::default();
        let mut files: Vec<String> = walk(root, "src")
            .into_iter()
            .filter(|p| p.ends_with("/CMakeLists.txt"))
            .collect();
        files.insert(0, "CMakeLists.txt".to_string());
        for rel in files {
            let path = root.join(&rel);
            if !path.is_file() {
                continue;
            }
            let dir = rel.rsplit_once('/').map_or("", |(d, _)| d);
            m.add_file(dir, &read_lossy(&path));
        }
        m
    }

    /// Defined targets whose `target_include_directories` has the root `src/`.
    pub fn root_src_include_targets(&self) -> Vec<&str> {
        self.targets
            .values()
            .filter(|t| t.root_src_include)
            .map(|t| t.name.as_str())
            .collect()
    }

    pub fn defined(&self) -> impl Iterator<Item = &Target> {
        self.targets.values().filter(|t| t.defined)
    }

    /// Directory → include dirs of all targets defined there.
    pub fn include_dirs_by_dir(&self) -> BTreeMap<String, Vec<String>> {
        let mut m: BTreeMap<String, Vec<String>> = BTreeMap::new();
        for t in self.defined() {
            let v = m.entry(t.dir.clone()).or_default();
            for d in &t.include_dirs {
                if !v.contains(d) {
                    v.push(d.clone());
                }
            }
        }
        m
    }

    /// Dependency cycles among defined targets (Tarjan SCC), each sorted, plus
    /// self-links. Deterministic order.
    pub fn cycles(&self) -> Vec<Vec<String>> {
        let nodes: Vec<&str> = self.defined().map(|t| t.name.as_str()).collect();
        let idx = |n: &str| nodes.iter().position(|x| *x == n);
        let edges: Vec<Vec<usize>> = nodes
            .iter()
            .map(|n| {
                self.targets[*n]
                    .links
                    .iter()
                    .filter_map(|l| idx(l))
                    .collect()
            })
            .collect();
        let mut t = Tarjan {
            edges: &edges,
            index: vec![None; nodes.len()],
            low: vec![0; nodes.len()],
            on_stack: vec![false; nodes.len()],
            stack: Vec::new(),
            next: 0,
            sccs: Vec::new(),
        };
        for v in 0..nodes.len() {
            if t.index[v].is_none() {
                t.visit(v);
            }
        }
        let mut out: Vec<Vec<String>> = t
            .sccs
            .into_iter()
            .filter(|c| c.len() > 1 || edges[c[0]].contains(&c[0]))
            .map(|c| {
                let mut names: Vec<String> = c.iter().map(|&i| nodes[i].to_string()).collect();
                names.sort();
                names
            })
            .collect();
        out.sort();
        out
    }
}

struct Tarjan<'a> {
    edges: &'a [Vec<usize>],
    index: Vec<Option<usize>>,
    low: Vec<usize>,
    on_stack: Vec<bool>,
    stack: Vec<usize>,
    next: usize,
    sccs: Vec<Vec<usize>>,
}

impl Tarjan<'_> {
    fn visit(&mut self, v: usize) {
        self.index[v] = Some(self.next);
        self.low[v] = self.next;
        self.next += 1;
        self.stack.push(v);
        self.on_stack[v] = true;
        for &w in &self.edges[v] {
            match self.index[w] {
                None => {
                    self.visit(w);
                    self.low[v] = self.low[v].min(self.low[w]);
                }
                Some(iw) if self.on_stack[w] => self.low[v] = self.low[v].min(iw),
                Some(_) => {}
            }
        }
        if Some(self.low[v]) == self.index[v] {
            let mut scc = Vec::new();
            while let Some(w) = self.stack.pop() {
                self.on_stack[w] = false;
                scc.push(w);
                if w == v {
                    break;
                }
            }
            self.sccs.push(scc);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const SOUND: &str = r#"add_library(xrSound)
# target_include_directories(xrSound PRIVATE "${XRAY_SOURCE_DIR}/src") commented
target_include_directories(xrSound
    PRIVATE
    "${XRAY_SOURCE_DIR}/src"
    "${XRAY_SOURCE_DIR}/src/xrEngine"
)
target_link_libraries(xrSound
    PRIVATE
    xrCore
    xrMiscMath
    xrAPI
    OpenAL::OpenAL
    $<$<BOOL:${X}>:mimalloc>
)
"#;

    #[test]
    fn parses_targets_includes_and_links() {
        let mut m = CmakeModel::default();
        m.add_file("src/xrSound", SOUND);
        let t = &m.targets["xrSound"];
        assert!(t.defined && t.root_src_include);
        assert_eq!(t.dir, "src/xrSound");
        assert_eq!(t.include_dirs, ["src", "src/xrEngine"]);
        assert_eq!(t.links, ["xrCore", "xrMiscMath", "xrAPI"]);
    }

    #[test]
    fn root_src_include_matches_both_spellings_only_exactly() {
        for arg in [
            "${XRAY_SOURCE_DIR}/src",
            "${CMAKE_SOURCE_DIR}/src",
            "${CMAKE_SOURCE_DIR}/src/",
            "$<BUILD_INTERFACE:${XRAY_SOURCE_DIR}/src>",
        ] {
            assert!(is_root_src_include(arg), "{arg}");
        }
        for arg in [
            "${XRAY_SOURCE_DIR}/src/xrEngine",
            "${CMAKE_CURRENT_SOURCE_DIR}",
            "${XRAY_SOURCE_DIR}/Externals",
            "${PROJECT_SOURCE_DIR}/src",
        ] {
            assert!(!is_root_src_include(arg), "{arg}");
        }
        let mut m = CmakeModel::default();
        m.add_file(
            "src/a",
            "add_library(a)\ntarget_include_directories(a PRIVATE ${CMAKE_SOURCE_DIR}/src)\n\
             add_executable(b)\ntarget_include_directories(b PUBLIC \"${XRAY_SOURCE_DIR}/src/b\")\n\
             if(X)\n  target_include_directories(a PRIVATE \"${XRAY_SOURCE_DIR}/src\")\nendif()\n",
        );
        assert_eq!(m.root_src_include_targets(), ["a"], "counted per target");
    }

    #[test]
    fn include_dirs_resolve_relative_forms() {
        assert_eq!(
            resolve_dir("${CMAKE_CURRENT_SOURCE_DIR}", "src/x").unwrap(),
            "src/x"
        );
        assert_eq!(
            resolve_dir("${CMAKE_CURRENT_SOURCE_DIR}/../y", "src/x").unwrap(),
            "src/y"
        );
        assert_eq!(resolve_dir("sub", "src/x").unwrap(), "src/x/sub");
        assert_eq!(
            resolve_dir("${XRAY_SOURCE_DIR}/Externals", "src/x").unwrap(),
            "Externals"
        );
        assert_eq!(resolve_dir("${SDL_INCLUDE}", "src/x"), None);
        assert_eq!(resolve_dir("/usr/include", "src/x"), None);
    }

    #[test]
    fn cycles_are_found() {
        let mut m = CmakeModel::default();
        m.add_file(
            "src",
            "add_library(a)\nadd_library(b)\nadd_library(c)\nadd_library(d)\n\
             target_link_libraries(a PRIVATE b)\ntarget_link_libraries(b PUBLIC c ext)\n\
             target_link_libraries(c PRIVATE a)\ntarget_link_libraries(d PRIVATE d a)\n",
        );
        assert_eq!(
            m.cycles(),
            vec![
                vec!["a".to_string(), "b".into(), "c".into()],
                vec!["d".to_string()]
            ]
        );
        let mut acyclic = CmakeModel::default();
        acyclic.add_file("src", SOUND);
        assert!(acyclic.cycles().is_empty());
    }

    #[test]
    fn nested_parens_and_quotes() {
        let cmds = parse_commands("if((A) AND \"x)y\")\nset(V \"a\\\"b\" c)\nendif()\n");
        assert_eq!(cmds[0].name, "if");
        assert_eq!(cmds[0].args, ["(A)", "AND", "x)y"]);
        assert_eq!(cmds[1].args, ["V", "a\"b", "c"]);
        assert_eq!(cmds[2].name, "endif");
    }
}
