//! `xr-dev diff`: compare deterministic `differential_oracle_probe` JSON
//! outputs between two local CMake presets (typically `linux-headless-debug`
//! vs `linux-release`).
//!
//! Exit codes:
//! - 0: all cases match within `--eps` (diagnostic `crc32` may differ)
//! - 1: one or more differential mismatches (or non-finite float)
//! - 2: invalid args, missing preset/probe binary, or malformed probe JSON

use std::fs::OpenOptions;
use std::io::{self, Write};
use std::path::Path;
use std::process::{Command, Stdio};

use serde::Serialize;
use serde_json::{Value, json};

use crate::cli::DiffArgs;
use crate::presets::{self, PRESETS_FILE};
use crate::report::{EXIT_FAILURE, EXIT_USAGE, Report};
use crate::runner::LogSession;
use crate::util::{find_presets_root, is_safe_name};

pub const DEFAULT_REF_PRESET: &str = "linux-headless-debug";
pub const DEFAULT_CAND_PRESET: &str = "linux-release";
pub const DEFAULT_EPS: f64 = 1e-5;
pub const DEFAULT_SEED: u32 = 0x5852_4159;
pub const MAX_MISMATCHES: usize = 25;
pub const PROBE_REL_PATH: &str = "tests/oracle/differential_oracle_probe";

#[derive(Debug, Clone, Serialize, PartialEq)]
pub struct Mismatch {
    pub index: usize,
    pub id: String,
    pub field: String,
    pub ref_val: Value,
    pub cand_val: Value,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub delta: Option<f64>,
}

#[derive(Debug, Clone, Serialize, PartialEq)]
pub struct DiffVerdict {
    pub mismatch_count: usize,
    pub mismatches: Vec<Mismatch>,
    pub cases_compared: usize,
    pub ref_crc32: Option<String>,
    pub cand_crc32: Option<String>,
}

fn push_mismatch(verdict: &mut DiffVerdict, m: Mismatch) {
    verdict.mismatch_count += 1;
    if verdict.mismatches.len() < MAX_MISMATCHES {
        verdict.mismatches.push(m);
    }
}

fn req_i64(obj: &Value, key: &str, side: &str) -> Result<i64, String> {
    obj.get(key)
        .and_then(Value::as_i64)
        .ok_or_else(|| format!("{side} probe JSON missing integer '{key}'"))
}

fn req_str<'a>(obj: &'a Value, key: &str, side: &str, idx: usize) -> Result<&'a str, String> {
    obj.get(key)
        .and_then(Value::as_str)
        .ok_or_else(|| format!("{side} case[{idx}] missing string '{key}'"))
}

fn req_array<'a>(obj: &'a Value, key: &str, side: &str, idx: usize) -> Result<&'a [Value], String> {
    obj.get(key)
        .and_then(Value::as_array)
        .map(Vec::as_slice)
        .ok_or_else(|| format!("{side} case[{idx}] missing array '{key}'"))
}

/// Pure comparison of two `differential_oracle_probe` JSON documents.
///
/// Requires exact match on `version`, `seed`, `cases.len()`, case `id`, and
/// integer `i` elements; requires finite floats within `eps` on `f` elements.
/// `crc32` is captured as diagnostic metadata only and never fails a run when
/// all integer and float comparisons pass.
pub fn compare_probes(ref_doc: &Value, cand_doc: &Value, eps: f64) -> Result<DiffVerdict, String> {
    if !eps.is_finite() || eps < 0.0 {
        return Err(format!("invalid eps {eps} (must be finite >= 0)"));
    }
    let ref_ver = req_i64(ref_doc, "version", "reference")?;
    let cand_ver = req_i64(cand_doc, "version", "candidate")?;
    let ref_seed = req_i64(ref_doc, "seed", "reference")?;
    let cand_seed = req_i64(cand_doc, "seed", "candidate")?;

    let ref_cases = ref_doc
        .get("cases")
        .and_then(Value::as_array)
        .ok_or_else(|| "reference probe JSON missing 'cases' array".to_string())?;
    let cand_cases = cand_doc
        .get("cases")
        .and_then(Value::as_array)
        .ok_or_else(|| "candidate probe JSON missing 'cases' array".to_string())?;

    let ref_crc32 = ref_doc
        .get("crc32")
        .and_then(Value::as_str)
        .map(str::to_string);
    let cand_crc32 = cand_doc
        .get("crc32")
        .and_then(Value::as_str)
        .map(str::to_string);

    let compared = ref_cases.len().min(cand_cases.len());
    let mut verdict = DiffVerdict {
        mismatch_count: 0,
        mismatches: Vec::new(),
        cases_compared: compared,
        ref_crc32,
        cand_crc32,
    };

    if ref_ver != cand_ver {
        push_mismatch(
            &mut verdict,
            Mismatch {
                index: 0,
                id: "<header>".into(),
                field: "version".into(),
                ref_val: json!(ref_ver),
                cand_val: json!(cand_ver),
                delta: None,
            },
        );
    }
    if ref_seed != cand_seed {
        push_mismatch(
            &mut verdict,
            Mismatch {
                index: 0,
                id: "<header>".into(),
                field: "seed".into(),
                ref_val: json!(ref_seed),
                cand_val: json!(cand_seed),
                delta: None,
            },
        );
    }
    if ref_cases.len() != cand_cases.len() {
        push_mismatch(
            &mut verdict,
            Mismatch {
                index: 0,
                id: "<header>".into(),
                field: "cases.len()".into(),
                ref_val: json!(ref_cases.len()),
                cand_val: json!(cand_cases.len()),
                delta: None,
            },
        );
    }

    for idx in 0..compared {
        let rc = &ref_cases[idx];
        let cc = &cand_cases[idx];
        let rid = req_str(rc, "id", "reference", idx)?;
        let cid = req_str(cc, "id", "candidate", idx)?;
        if rid != cid {
            push_mismatch(
                &mut verdict,
                Mismatch {
                    index: idx,
                    id: rid.to_string(),
                    field: "id".into(),
                    ref_val: json!(rid),
                    cand_val: json!(cid),
                    delta: None,
                },
            );
        }

        let ri = req_array(rc, "i", "reference", idx)?;
        let ci = req_array(cc, "i", "candidate", idx)?;
        if ri.len() != ci.len() {
            push_mismatch(
                &mut verdict,
                Mismatch {
                    index: idx,
                    id: rid.to_string(),
                    field: "i.len()".into(),
                    ref_val: json!(ri.len()),
                    cand_val: json!(ci.len()),
                    delta: None,
                },
            );
        } else {
            for (k, (rv, cv)) in ri.iter().zip(ci.iter()).enumerate() {
                let r_int = rv
                    .as_i64()
                    .ok_or_else(|| format!("reference case[{idx}].i[{k}] is not an integer"))?;
                let c_int = cv
                    .as_i64()
                    .ok_or_else(|| format!("candidate case[{idx}].i[{k}] is not an integer"))?;
                if r_int != c_int {
                    push_mismatch(
                        &mut verdict,
                        Mismatch {
                            index: idx,
                            id: rid.to_string(),
                            field: format!("i[{k}]"),
                            ref_val: json!(r_int),
                            cand_val: json!(c_int),
                            delta: None,
                        },
                    );
                }
            }
        }

        let rf = req_array(rc, "f", "reference", idx)?;
        let cf = req_array(cc, "f", "candidate", idx)?;
        if rf.len() != cf.len() {
            push_mismatch(
                &mut verdict,
                Mismatch {
                    index: idx,
                    id: rid.to_string(),
                    field: "f.len()".into(),
                    ref_val: json!(rf.len()),
                    cand_val: json!(cf.len()),
                    delta: None,
                },
            );
        } else {
            for (k, (rv, cv)) in rf.iter().zip(cf.iter()).enumerate() {
                let r_f = rv.as_f64().filter(|v| v.is_finite());
                let c_f = cv.as_f64().filter(|v| v.is_finite());
                match (r_f, c_f) {
                    (Some(a), Some(b)) => {
                        let delta = (a - b).abs();
                        if !delta.is_finite() || delta > eps {
                            push_mismatch(
                                &mut verdict,
                                Mismatch {
                                    index: idx,
                                    id: rid.to_string(),
                                    field: format!("f[{k}]"),
                                    ref_val: rv.clone(),
                                    cand_val: cv.clone(),
                                    delta: delta.is_finite().then_some(delta),
                                },
                            );
                        }
                    }
                    _ => {
                        push_mismatch(
                            &mut verdict,
                            Mismatch {
                                index: idx,
                                id: rid.to_string(),
                                field: format!("f[{k}]"),
                                ref_val: rv.clone(),
                                cand_val: cv.clone(),
                                delta: None,
                            },
                        );
                    }
                }
            }
        }
    }

    Ok(verdict)
}

pub fn apply_verdict(r: &mut Report, verdict: &DiffVerdict) {
    r.set("cases_compared", verdict.cases_compared);
    r.set("mismatch_count", verdict.mismatch_count);
    r.set(
        "mismatches",
        serde_json::to_value(&verdict.mismatches).expect("serializes"),
    );
    r.set("ref_crc32", verdict.ref_crc32.clone());
    r.set("cand_crc32", verdict.cand_crc32.clone());
}

fn run_local_probe(
    root: &Path,
    log: &LogSession,
    preset: &str,
    bin: &Path,
    seed: u32,
) -> Result<Value, String> {
    let seed_str = seed.to_string();
    let out = match Command::new(bin)
        .args(["--seed", &seed_str])
        .current_dir(root)
        .stdin(Stdio::null())
        .output()
    {
        Ok(o) => o,
        Err(e) if e.kind() == io::ErrorKind::NotFound => {
            return Err(format!(
                "{preset} probe binary not found at {}",
                bin.display()
            ));
        }
        Err(e) => {
            return Err(format!(
                "failed to launch {preset} probe ({}): {e}",
                bin.display()
            ));
        }
    };

    if let Ok(mut fh) = OpenOptions::new().append(true).open(&log.path) {
        let _ = writeln!(
            fh,
            "[xr-dev] $ {} --seed {seed_str} ({preset})",
            bin.display()
        );
        if !out.stderr.is_empty() {
            let _ = writeln!(fh, "{}", String::from_utf8_lossy(&out.stderr));
        }
        let _ = writeln!(
            fh,
            "[xr-dev] exit: {}",
            out.status
                .code()
                .map_or_else(|| "signal".to_string(), |c| c.to_string())
        );
    }

    if !out.status.success() {
        let code = out
            .status
            .code()
            .map_or_else(|| "signal".to_string(), |c| c.to_string());
        return Err(format!(
            "{preset} probe exited with {code} (see {})",
            log.path.display()
        ));
    }
    serde_json::from_slice::<Value>(&out.stdout).map_err(|e| {
        format!(
            "{preset} probe produced malformed JSON ({e}; see {})",
            log.path.display()
        )
    })
}

pub fn run(cwd: &Path, args: &DiffArgs, env: &dyn Fn(&str) -> Option<String>) -> Report {
    let command = "diff";
    if !is_safe_name(&args.ref_preset) {
        return Report::usage(
            command,
            format!("invalid --ref-preset '{}'", args.ref_preset),
        );
    }
    if !is_safe_name(&args.cand_preset) {
        return Report::usage(
            command,
            format!("invalid --cand-preset '{}'", args.cand_preset),
        );
    }
    if !args.eps.is_finite() || args.eps < 0.0 {
        return Report::usage(
            command,
            format!("invalid --eps '{}' (must be finite >= 0)", args.eps),
        );
    }

    let Some(root) = find_presets_root(cwd) else {
        return Report::usage(
            command,
            format!(
                "{PRESETS_FILE} not found in {} or any parent directory",
                cwd.display()
            ),
        );
    };

    let ref_p = match presets::load(&root, &args.ref_preset, env) {
        Ok(p) => p,
        Err(e) => {
            let mut r = Report::usage(command, e.to_string());
            r.set("ref_preset", args.ref_preset.as_str());
            return r;
        }
    };
    let cand_p = match presets::load(&root, &args.cand_preset, env) {
        Ok(p) => p,
        Err(e) => {
            let mut r = Report::usage(command, e.to_string());
            r.set("cand_preset", args.cand_preset.as_str());
            return r;
        }
    };

    let ref_bin = ref_p.binary_dir.join(PROBE_REL_PATH);
    let cand_bin = cand_p.binary_dir.join(PROBE_REL_PATH);

    let mut r = Report::new(command);
    r.set("ref_preset", args.ref_preset.as_str());
    r.set("cand_preset", args.cand_preset.as_str());
    r.set("eps", args.eps);
    r.set("seed", args.seed);

    if !ref_bin.is_file() {
        r.fail(
            EXIT_USAGE,
            format!(
                "missing probe binary {} (run: xr-dev build {} --target differential_oracle_probe)",
                ref_bin.display(),
                args.ref_preset
            ),
        );
        return r;
    }
    if !cand_bin.is_file() {
        r.fail(
            EXIT_USAGE,
            format!(
                "missing probe binary {} (run: xr-dev build {} --target differential_oracle_probe)",
                cand_bin.display(),
                args.cand_preset
            ),
        );
        return r;
    }

    let log = match LogSession::create(&root, "diff") {
        Ok(l) => l,
        Err(e) => {
            r.fail(
                EXIT_USAGE,
                format!("cannot create log under {}: {e}", root.display()),
            );
            return r;
        }
    };
    r.log_path = Some(log.path.clone());

    let ref_doc = match run_local_probe(&root, &log, &args.ref_preset, &ref_bin, args.seed) {
        Ok(d) => d,
        Err(msg) => {
            r.fail(EXIT_USAGE, msg);
            return r;
        }
    };
    let cand_doc = match run_local_probe(&root, &log, &args.cand_preset, &cand_bin, args.seed) {
        Ok(d) => d,
        Err(msg) => {
            r.fail(EXIT_USAGE, msg);
            return r;
        }
    };

    let verdict = match compare_probes(&ref_doc, &cand_doc, args.eps) {
        Ok(v) => v,
        Err(msg) => {
            r.fail(EXIT_USAGE, msg);
            return r;
        }
    };
    apply_verdict(&mut r, &verdict);
    if verdict.mismatch_count > 0 {
        r.fail(
            EXIT_FAILURE,
            format!(
                "{} differential mismatch(es) between {} and {}",
                verdict.mismatch_count, args.ref_preset, args.cand_preset
            ),
        );
    }
    r
}

#[cfg(test)]
mod tests {
    use super::*;

    fn doc(crc: &str, cases: Vec<Value>) -> Value {
        json!({
            "version": 1,
            "seed": DEFAULT_SEED,
            "build_config": "Debug",
            "arch": "x86_64",
            "counts": { "fbox": 1, "cdb": 0, "level_structure": 0, "ode": 0 },
            "crc32": crc,
            "cases": cases,
        })
    }

    #[test]
    fn matching_docs_pass_even_when_crc32_differs_within_eps() {
        let a = doc(
            "0x11112222",
            vec![
                json!({"id": "fbox:0", "i": [2], "f": [0.0, 0.0, 0.1]}),
                json!({"id": "ode:0", "i": [0, 1], "f": [1.0, 2.0, 3.0]}),
            ],
        );
        let b = doc(
            "0xdeadbeef",
            vec![
                json!({"id": "fbox:0", "i": [2], "f": [0.0, 0.0, 0.100005]}),
                json!({"id": "ode:0", "i": [0, 1], "f": [1.000004, 1.999996, 3.0]}),
            ],
        );
        let v = compare_probes(&a, &b, 1e-5).unwrap();
        assert_eq!(v.mismatch_count, 0);
        assert!(v.mismatches.is_empty());
        assert_eq!(v.cases_compared, 2);
        assert_eq!(v.ref_crc32.as_deref(), Some("0x11112222"));
        assert_eq!(v.cand_crc32.as_deref(), Some("0xdeadbeef"));
    }

    #[test]
    fn detects_integer_mismatch() {
        let a = doc(
            "0x1",
            vec![json!({"id": "cdb:0", "i": [2, 5, 7], "f": [1.0]})],
        );
        let b = doc(
            "0x1",
            vec![json!({"id": "cdb:0", "i": [1, 5, 7], "f": [1.0]})],
        );
        let v = compare_probes(&a, &b, 1e-5).unwrap();
        assert_eq!(v.mismatch_count, 1);
        assert_eq!(v.mismatches[0].id, "cdb:0");
        assert_eq!(v.mismatches[0].field, "i[0]");
        assert_eq!(v.mismatches[0].ref_val, json!(2));
        assert_eq!(v.mismatches[0].cand_val, json!(1));
        assert_eq!(v.mismatches[0].delta, None);
    }

    #[test]
    fn detects_float_divergence_above_eps() {
        let a = doc(
            "0x1",
            vec![json!({"id": "fbox:7", "i": [2], "f": [0.0, 1.0, 2.0]})],
        );
        let b = doc(
            "0x2",
            vec![json!({"id": "fbox:7", "i": [2], "f": [0.0, 1.001, 2.0]})],
        );
        let v = compare_probes(&a, &b, 1e-5).unwrap();
        assert_eq!(v.mismatch_count, 1);
        assert_eq!(v.mismatches[0].field, "f[1]");
        assert!(v.mismatches[0].delta.unwrap() > 1e-5);
    }

    #[test]
    fn detects_non_finite_float_as_mismatch() {
        // `serde_json::json!(f64::NAN)` becomes `Value::Null`.
        let a = doc("0x1", vec![json!({"id": "ode:3", "i": [3, 0], "f": [1.0]})]);
        let b = doc(
            "0x1",
            vec![json!({"id": "ode:3", "i": [3, 0], "f": [f64::NAN]})],
        );
        let v = compare_probes(&a, &b, 1e-5).unwrap();
        assert_eq!(v.mismatch_count, 1);
        assert_eq!(v.mismatches[0].field, "f[0]");
        assert_eq!(v.mismatches[0].delta, None);

        let c = doc(
            "0x1",
            vec![json!({"id": "ode:3", "i": [3, 0], "f": ["Inf"]})],
        );
        let v = compare_probes(&a, &c, 1e-5).unwrap();
        assert_eq!(v.mismatch_count, 1);
    }

    #[test]
    fn detects_header_and_length_mismatches_and_caps_at_25() {
        let mut ac = Vec::new();
        let mut bc = Vec::new();
        for idx in 0..30 {
            ac.push(json!({"id": format!("fbox:{idx}"), "i": [1], "f": [0.0]}));
            bc.push(json!({"id": format!("fbox:{idx}"), "i": [0], "f": [0.0]}));
        }
        let a = doc("0x1", ac);
        let b = doc("0x2", bc);
        let v = compare_probes(&a, &b, 1e-5).unwrap();
        assert_eq!(v.mismatch_count, 30);
        assert_eq!(v.mismatches.len(), MAX_MISMATCHES);

        let mut b_diff_seed = doc("0x1", vec![json!({"id": "fbox:0", "i": [1], "f": [0.0]})]);
        b_diff_seed["seed"] = json!(99);
        let a_one = doc("0x1", vec![json!({"id": "fbox:0", "i": [1], "f": [0.0]})]);
        let v = compare_probes(&a_one, &b_diff_seed, 1e-5).unwrap();
        assert_eq!(v.mismatch_count, 1);
        assert_eq!(v.mismatches[0].field, "seed");
    }

    #[test]
    fn rejects_malformed_schema_or_invalid_eps() {
        let a = doc("0x1", vec![]);
        assert!(compare_probes(&a, &a, -1.0).is_err());
        assert!(compare_probes(&a, &a, f64::NAN).is_err());
        assert!(compare_probes(&json!({"version": 1}), &a, 1e-5).is_err());
    }
}
