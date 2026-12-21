//! Run external commands with all stdout+stderr appended to one log file under
//! `<repo>/.xr-dev-logs/`. Nothing from the child reaches our stdout directly.

use std::fs::{self, OpenOptions};
use std::io::{self, Write};
use std::path::{Path, PathBuf};
use std::process::{Command, ExitStatus, Stdio};
use std::time::SystemTime;

use crate::util::{sh_join, utc_timestamp};

pub const LOG_DIR: &str = ".xr-dev-logs";
/// Prefix of the lines xr-dev itself writes into a log (command header, exit trailer).
pub const MARK: &str = "[xr-dev]";

pub struct LogSession {
    pub path: PathBuf,
}

impl LogSession {
    /// Create `<root>/.xr-dev-logs/<UTC timestamp>-<slug>.log`. The directory gets
    /// its own `.gitignore` (`*`) so logs never show up in `git status`.
    pub fn create(root: &Path, slug: &str) -> io::Result<Self> {
        let dir = root.join(LOG_DIR);
        fs::create_dir_all(&dir)?;
        let ignore = dir.join(".gitignore");
        if !ignore.exists() {
            fs::write(&ignore, "*\n")?;
        }
        let stem = format!("{}-{}", utc_timestamp(SystemTime::now()), sanitize(slug));
        for n in 0u32.. {
            let name = if n == 0 {
                format!("{stem}.log")
            } else {
                format!("{stem}-{n}.log")
            };
            let path = dir.join(name);
            match OpenOptions::new().write(true).create_new(true).open(&path) {
                Ok(_) => return Ok(Self { path }),
                Err(e) if e.kind() == io::ErrorKind::AlreadyExists => continue,
                Err(e) => return Err(e),
            }
        }
        unreachable!("u32 range exhausted")
    }

    /// Run `argv` in `cwd` with extra `env`; child output is appended to the log.
    pub fn run(
        &self,
        cwd: &Path,
        argv: &[String],
        env: &[(String, String)],
    ) -> io::Result<ExitStatus> {
        let (program, args) = argv
            .split_first()
            .ok_or_else(|| io::Error::new(io::ErrorKind::InvalidInput, "empty argv"))?;
        let mut log = OpenOptions::new().append(true).open(&self.path)?;
        let env_prefix: String = env.iter().map(|(k, v)| format!("{k}={v} ")).collect();
        // One header line, even for multi-line remote scripts.
        let header = format!("{MARK} $ {env_prefix}{}", sh_join(argv)).replace('\n', "\\n");
        writeln!(log, "{header}")?;
        let status = Command::new(program)
            .args(args)
            .current_dir(cwd)
            .envs(env.iter().map(|(k, v)| (k, v)))
            .stdin(Stdio::null())
            .stdout(log.try_clone()?)
            .stderr(log.try_clone()?)
            .status()?;
        let code = status
            .code()
            .map_or_else(|| "signal".to_string(), |c| c.to_string());
        writeln!(log, "{MARK} exit: {code}")?;
        Ok(status)
    }

    /// Whole log (lossy UTF-8: compiler output is not guaranteed valid UTF-8).
    pub fn read(&self) -> String {
        fs::read(&self.path)
            .map(|b| String::from_utf8_lossy(&b).into_owned())
            .unwrap_or_default()
    }
}

/// Child output only: drops the `[xr-dev]` header/trailer lines.
pub fn child_lines(log: &str) -> impl Iterator<Item = &str> {
    log.lines().filter(|l| !l.starts_with(MARK))
}

fn sanitize(slug: &str) -> String {
    slug.chars()
        .map(|c| {
            if c.is_ascii_alphanumeric() || "-_.".contains(c) {
                c
            } else {
                '-'
            }
        })
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn logs_output_and_exit_code() {
        let root = std::env::temp_dir().join(format!("xr-dev-runner-{}", std::process::id()));
        fs::create_dir_all(&root).unwrap();
        let a = LogSession::create(&root, "air15 status").unwrap();
        let b = LogSession::create(&root, "air15 status").unwrap();
        assert_ne!(a.path, b.path, "same-second logs must not collide");
        let name = a.path.file_name().unwrap().to_string_lossy().into_owned();
        assert!(name.ends_with("-air15-status.log"), "{name}");
        assert_eq!(
            fs::read_to_string(root.join(LOG_DIR).join(".gitignore")).unwrap(),
            "*\n"
        );

        let argv: Vec<String> = ["sh", "-c", "echo out; echo err >&2; echo \"$XR_T\"; exit 3"]
            .map(String::from)
            .to_vec();
        let status = a
            .run(&root, &argv, &[("XR_T".into(), "v1".into())])
            .unwrap();
        assert_eq!(status.code(), Some(3));
        let text = a.read();
        assert!(text.starts_with("[xr-dev] $ XR_T=v1 sh -c"), "{text}");
        assert!(text.ends_with("[xr-dev] exit: 3\n"), "{text}");
        let child: Vec<&str> = child_lines(&text).collect();
        assert_eq!(child.len(), 3);
        assert!(child.contains(&"err") && child.contains(&"out") && child.contains(&"v1"));

        let missing = a.run(&root, &["xr-dev-no-such-binary".to_string()], &[]);
        assert_eq!(missing.unwrap_err().kind(), io::ErrorKind::NotFound);
        fs::remove_dir_all(&root).unwrap();
    }
}
