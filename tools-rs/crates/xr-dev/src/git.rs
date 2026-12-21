//! Read-only git queries (`rev-parse`, `diff --name-only`, `ls-files`).
//! Output is small, so it is captured directly instead of going to a log.

use std::path::Path;
use std::process::{Command, Stdio};

/// `git -C <root> <args>` → trimmed stdout, or the first stderr line as error.
pub fn git(root: &Path, args: &[&str]) -> Result<String, String> {
    let out = Command::new("git")
        .arg("-C")
        .arg(root)
        .args(args)
        .stdin(Stdio::null())
        .output()
        .map_err(|e| format!("cannot run git: {e}"))?;
    if out.status.success() {
        Ok(String::from_utf8_lossy(&out.stdout).trim_end().to_string())
    } else {
        let err = String::from_utf8_lossy(&out.stderr);
        Err(format!(
            "git {} failed: {}",
            args.join(" "),
            err.lines().next().unwrap_or("(no output)")
        ))
    }
}

/// True when `rev` names a commit.
pub fn rev_exists(root: &Path, rev: &str) -> bool {
    !rev.starts_with('-')
        && git(
            root,
            &[
                "rev-parse",
                "--verify",
                "--quiet",
                &format!("{rev}^{{commit}}"),
            ],
        )
        .is_ok()
}

/// First existing ref of `candidates`.
pub fn first_existing<'a>(root: &Path, candidates: &[&'a str]) -> Option<&'a str> {
    candidates.iter().copied().find(|r| rev_exists(root, r))
}

fn lines(s: &str) -> impl Iterator<Item = String> + '_ {
    s.lines().filter(|l| !l.is_empty()).map(str::to_string)
}

/// Files changed on this branch since it forked from `base` (`base...HEAD`),
/// plus staged/unstaged changes and untracked files. Sorted, unique.
/// `diff_filter` (e.g. `ACMR`) limits the kinds of change reported.
pub fn changed_files(
    root: &Path,
    base: &str,
    diff_filter: Option<&str>,
) -> Result<Vec<String>, String> {
    let filter = diff_filter.map(|f| format!("--diff-filter={f}"));
    let mut committed = vec!["diff", "--name-only", "--no-renames"];
    let mut worktree = committed.clone();
    if let Some(f) = &filter {
        committed.push(f);
        worktree.push(f);
    }
    let range = format!("{base}...HEAD");
    committed.push(&range);
    worktree.push("HEAD");
    let mut files: Vec<String> = lines(&git(root, &committed)?).collect();
    files.extend(lines(&git(root, &worktree)?));
    files.extend(lines(&git(
        root,
        &["ls-files", "--others", "--exclude-standard"],
    )?));
    files.sort();
    files.dedup();
    Ok(files)
}

/// Current branch name; error when HEAD is detached.
pub fn current_branch(root: &Path) -> Result<String, String> {
    let b = git(root, &["rev-parse", "--abbrev-ref", "HEAD"])?;
    if b == "HEAD" || b.is_empty() {
        Err("HEAD is detached; pass --branch <name>".to_string())
    } else {
        Ok(b)
    }
}

#[cfg(test)]
pub(crate) mod tests {
    use super::*;
    use std::fs;
    use std::path::PathBuf;

    /// Throwaway repo with one commit on `main` and a feature branch.
    pub(crate) fn repo(tag: &str) -> PathBuf {
        let root = std::env::temp_dir().join(format!("xr-dev-git-{tag}-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        fs::create_dir_all(&root).unwrap();
        let run = |args: &[&str]| {
            let st = Command::new("git")
                .arg("-C")
                .arg(&root)
                .args(args)
                .env("GIT_CONFIG_GLOBAL", "/dev/null")
                .env("GIT_CONFIG_SYSTEM", "/dev/null")
                .stdout(Stdio::null())
                .stderr(Stdio::null())
                .status()
                .unwrap();
            assert!(st.success(), "git {args:?}");
        };
        run(&["init", "-q", "-b", "main"]);
        fs::write(root.join("README.md"), "x\n").unwrap();
        run(&["add", "README.md"]);
        run(&[
            "-c",
            "user.name=t",
            "-c",
            "user.email=t@t",
            "commit",
            "-q",
            "-m",
            "init",
        ]);
        run(&["checkout", "-q", "-b", "m0/01-x"]);
        root
    }

    #[test]
    fn changed_files_cover_commits_worktree_and_untracked() {
        let root = repo("changed");
        assert!(rev_exists(&root, "main"));
        assert!(!rev_exists(&root, "origin/main"));
        assert!(!rev_exists(&root, "--all"));
        assert_eq!(
            first_existing(&root, &["origin/main", "main"]),
            Some("main")
        );
        assert_eq!(current_branch(&root).unwrap(), "m0/01-x");
        assert!(changed_files(&root, "main", None).unwrap().is_empty());

        fs::create_dir_all(root.join("notes")).unwrap();
        fs::write(root.join("notes/a.md"), "x").unwrap();
        fs::write(root.join("README.md"), "changed\n").unwrap();
        assert_eq!(
            changed_files(&root, "main", None).unwrap(),
            ["README.md", "notes/a.md"]
        );
        assert!(changed_files(&root, "nope", None).is_err());
        fs::remove_dir_all(&root).unwrap();
    }
}
