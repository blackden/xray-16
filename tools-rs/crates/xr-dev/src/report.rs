//! The single result object every subcommand returns: printed as JSON
//! (`--json`) or as a compact human summary.

use std::fmt::Write as _;
use std::path::PathBuf;

use serde::Serialize;
use serde_json::{Map, Value};

use crate::diag::DiagSummary;

pub const EXIT_OK: i32 = 0;
/// Build error, failed remote command.
pub const EXIT_FAILURE: i32 = 1;
/// Invalid preset, usage error, missing prerequisite, policy violation.
pub const EXIT_USAGE: i32 = 2;

#[derive(Debug, Serialize)]
pub struct Report {
    pub command: String,
    pub ok: bool,
    pub exit_code: i32,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub error: Option<String>,
    pub duration_ms: u64,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub log_path: Option<PathBuf>,
    /// Subcommand-specific fields, emitted at the top level of the JSON object.
    #[serde(flatten)]
    pub details: Map<String, Value>,
    #[serde(flatten)]
    pub diag: Option<DiagSummary>,
    /// Bounded excerpt of command output (log tail, failure context).
    #[serde(skip_serializing_if = "Vec::is_empty")]
    pub output: Vec<String>,
}

impl Report {
    pub fn new(command: impl Into<String>) -> Self {
        Self {
            command: command.into(),
            ok: true,
            exit_code: EXIT_OK,
            error: None,
            duration_ms: 0,
            log_path: None,
            details: Map::new(),
            diag: None,
            output: Vec::new(),
        }
    }

    /// Report for a usage/preset/policy error (exit 2).
    pub fn usage(command: impl Into<String>, msg: impl Into<String>) -> Self {
        let mut r = Self::new(command);
        r.fail(EXIT_USAGE, msg);
        r
    }

    pub fn fail(&mut self, code: i32, msg: impl Into<String>) {
        self.ok = false;
        self.exit_code = code;
        self.error = Some(msg.into());
    }

    pub fn set(&mut self, key: &str, value: impl Into<Value>) {
        self.details.insert(key.to_string(), value.into());
    }

    pub fn to_json(&self) -> String {
        serde_json::to_string(self).expect("report serializes")
    }

    pub fn to_human(&self) -> String {
        let mut s = String::new();
        let status = if self.ok { "ok" } else { "FAILED" };
        let _ = writeln!(
            s,
            "xr-dev {}: {status} (exit {}, {:.1}s)",
            self.command,
            self.exit_code,
            self.duration_ms as f64 / 1000.0
        );
        if let Some(e) = &self.error {
            let _ = writeln!(s, "  error: {e}");
        }
        for (k, v) in &self.details {
            let label = if k == "quarantined_flaky_count" {
                "quarantined_flaky"
            } else {
                k.as_str()
            };
            match v {
                Value::Null => {}
                Value::Array(items) if items.is_empty() => {
                    let _ = writeln!(s, "  {label}: (none)");
                }
                Value::Array(items) => {
                    let _ = writeln!(s, "  {label}:");
                    for item in items {
                        let _ = writeln!(s, "    {}", plain(item));
                    }
                }
                Value::Object(fields) if fields.is_empty() => {
                    let _ = writeln!(s, "  {label}: (none)");
                }
                Value::Object(fields) => {
                    let _ = writeln!(s, "  {label}:");
                    for (fk, fv) in fields {
                        let _ = writeln!(s, "    {fk}: {}", plain(fv));
                    }
                }
                other => {
                    let _ = writeln!(s, "  {label}: {}", plain(other));
                }
            }
        }
        if let Some(p) = &self.log_path {
            let _ = writeln!(s, "  log: {}", p.display());
        }
        if let Some(d) = &self.diag
            && d.error_count + d.warning_count > 0
        {
            let more = if d.diagnostics_truncated {
                format!(", showing {}", d.diagnostics.len())
            } else {
                String::new()
            };
            let _ = writeln!(
                s,
                "  diagnostics: {} errors, {} warnings{more}",
                d.error_count, d.warning_count
            );
            for diag in &d.diagnostics {
                let _ = writeln!(s, "    {diag}");
            }
        }
        for line in &self.output {
            let _ = writeln!(s, "  | {line}");
        }
        s
    }
}

fn plain(v: &Value) -> String {
    match v {
        Value::String(s) => s.clone(),
        other => other.to_string(),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::diag;

    #[test]
    fn json_shape() {
        let mut r = Report::new("build");
        r.set("preset", "linux-release");
        r.log_path = Some(PathBuf::from("/r/.xr-dev-logs/x.log"));
        r.diag = Some(diag::extract("a.cpp:1:2: error: e\n", true));
        r.fail(EXIT_FAILURE, "build failed");
        r.duration_ms = 1234;
        let v: Value = serde_json::from_str(&r.to_json()).unwrap();
        assert_eq!(v["command"], "build");
        assert_eq!(v["ok"], false);
        assert_eq!(v["exit_code"], 1);
        assert_eq!(v["duration_ms"], 1234);
        assert_eq!(v["preset"], "linux-release");
        assert_eq!(v["log_path"], "/r/.xr-dev-logs/x.log");
        assert_eq!(v["error_count"], 1);
        assert_eq!(v["diagnostics"][0]["file"], "a.cpp");
        assert!(v.get("output").is_none());
    }

    #[test]
    fn usage_report_is_exit_2_without_diag_fields() {
        let r = Report::usage("build", "preset 'x' not found");
        let v: Value = serde_json::from_str(&r.to_json()).unwrap();
        assert_eq!(v["exit_code"], 2);
        assert_eq!(v["error"], "preset 'x' not found");
        assert!(v.get("diagnostics").is_none());
        assert!(r.to_human().contains("FAILED (exit 2"));
    }

    #[test]
    fn human_is_compact() {
        let mut r = Report::new("air15 status");
        r.set("processes", Vec::<String>::new());
        r.set("game_present", true);
        let h = r.to_human();
        assert!(h.starts_with("xr-dev air15 status: ok (exit 0, 0.0s)\n"));
        assert!(h.contains("  processes: (none)\n"));
        assert!(h.contains("  game_present: true\n"));
        let mut r = Report::new("check");
        r.set("metrics", serde_json::json!({"a": 1, "b": 2}));
        r.set("baseline", serde_json::json!({}));
        let h = r.to_human();
        assert!(h.contains("  metrics:\n    a: 1\n    b: 2\n"), "{h}");
        assert!(h.contains("  baseline: (none)\n"), "{h}");

        let mut r = Report::new("test");
        r.set("quarantined_flaky_count", 2u64);
        assert!(r.to_human().contains("  quarantined_flaky: 2\n"));
        let v: Value = serde_json::from_str(&r.to_json()).unwrap();
        assert_eq!(v["quarantined_flaky_count"], 2);
    }
}
