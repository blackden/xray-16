//! `xr-dev hal qa`: Zaton QA bot runner (`-platform null -qa_headless` or `-platform linux -renderer <token>` with `SDL_VIDEODRIVER=offscreen`).

use std::collections::HashSet;

use serde_json::{Value, json};

use crate::air15::{EXIT_PREREQ, REMOTE_SRC, sections};
use crate::cli::HalQaArgs;
use crate::report::{EXIT_FAILURE, EXIT_USAGE, Report};
use crate::util::{is_safe_name, sh_quote};
use crate::verify::{FSGAME_LTX, GAME_LINKS, remote_dir_word};

pub const DEFAULT_QA_PRESET: &str = "linux-asan-ubsan";
pub const DEFAULT_QA_RENDERER: &str = "renderer_null";
pub const DEFAULT_QA_GAME_DIR: &str = "$HOME/Games/STALKER-CoP";
pub const DEFAULT_QA_TIMEOUT: u32 = 180;
pub const QA_PRESETS: [&str; 4] = [
    "linux-asan-ubsan",
    "linux-release",
    "linux-tsan",
    "linux-ubsan-opt",
];
pub const QA_RENDERERS: [&str; 3] = ["renderer_null", "renderer_r3", "renderer_sdl_gpu"];
pub const SCENARIOS: [&str; 5] = [
    "skadovsk_door",
    "npc_talk_trade",
    "weapon_fire_cdb",
    "save_load_cycle",
    "level_transitions",
];
pub const STANDALONE_SCENARIOS: [&str; 1] = ["soak_stability"];

#[allow(dead_code)]
pub const USER_QA_LTX: &str = "renderer renderer_null
rs_always_active on
rs_fps_limit 30
keypress_on_start 0
debug_show_red_text 0
";

pub fn user_qa_ltx(renderer: &str) -> String {
    format!(
        "renderer {renderer}\n\
         rs_always_active on\n\
         rs_fps_limit 30\n\
         keypress_on_start 0\n\
         debug_show_red_text 0\n"
    )
}

pub fn parse_qa_renderer(s: &str) -> Result<String, String> {
    if is_safe_name(s) && QA_RENDERERS.contains(&s) {
        Ok(s.to_string())
    } else {
        Err(format!(
            "invalid --renderer '{s}' (expected one of: {})",
            QA_RENDERERS.join(", ")
        ))
    }
}

pub fn parse_qa_preset(s: &str) -> Result<String, String> {
    if is_safe_name(s) && QA_PRESETS.contains(&s) {
        Ok(s.to_string())
    } else {
        Err(format!(
            "invalid --preset '{s}' (expected one of: {})",
            QA_PRESETS.join(", ")
        ))
    }
}

pub fn parse_qa_scenario(s: &str) -> Result<String, String> {
    if s == "all"
        || (is_safe_name(s) && (SCENARIOS.contains(&s) || STANDALONE_SCENARIOS.contains(&s)))
    {
        Ok(s.to_string())
    } else {
        Err(format!(
            "unknown QA scenario '{s}' (expected 'all' or one of: {}, {})",
            SCENARIOS.join(", "),
            STANDALONE_SCENARIOS.join(", ")
        ))
    }
}

#[derive(Debug, Clone)]
pub struct QaPlan {
    pub preset: String,
    pub renderer: String,
    pub scenarios: Vec<&'static str>,
    pub game_dir: String,
    pub game_word: String,
    pub timeout: u32,
}

impl QaPlan {
    pub fn config_subdir(&self) -> &'static str {
        match self.preset.as_str() {
            "linux-release" => "Release",
            "linux-asan-ubsan" => "AsanUbsan",
            "linux-tsan" => "Tsan",
            "linux-ubsan-opt" => "UbsanOpt",
            _ => "Debug",
        }
    }

    pub fn require_asan(&self) -> bool {
        self.preset == "linux-asan-ubsan"
    }

    pub fn require_tsan(&self) -> bool {
        self.preset == "linux-tsan"
    }

    pub fn require_ubsan(&self) -> bool {
        matches!(self.preset.as_str(), "linux-asan-ubsan" | "linux-ubsan-opt")
    }
}

pub fn validate(args: &HalQaArgs) -> Result<QaPlan, String> {
    parse_qa_preset(&args.preset)?;
    parse_qa_renderer(&args.renderer)?;
    parse_qa_scenario(&args.scenario)?;
    if !(10..=3600).contains(&args.timeout) {
        return Err(format!("--timeout {} out of range 10..=3600", args.timeout));
    }
    let game_word = remote_dir_word(&args.game_dir)?;
    let scenarios: Vec<&'static str> = if args.scenario == "all" {
        SCENARIOS.to_vec()
    } else {
        SCENARIOS
            .iter()
            .chain(STANDALONE_SCENARIOS.iter())
            .copied()
            .filter(|s| *s == args.scenario)
            .collect()
    };
    Ok(QaPlan {
        preset: args.preset.clone(),
        renderer: args.renderer.clone(),
        scenarios,
        game_dir: args.game_dir.clone(),
        game_word,
        timeout: args.timeout,
    })
}

/// POSIX sh snippet probing `llvm-symbolizer` (unversioned, 21..18, or
/// `/usr/lib/llvm-*/bin/llvm-symbolizer`) and exporting
/// `UBSAN_SYMBOLIZER_PATH` and `ASAN_SYMBOLIZER_PATH`.
/// When `require_fail_closed` is true, exits [`EXIT_PREREQ`] if missing.
pub fn symbolizer_export_sh(require_fail_closed: bool) -> String {
    let missing = if require_fail_closed {
        format!(
            "else\n  \
             echo 'xr-dev: llvm-symbolizer not found (install llvm, or pass --no-symbolizer)' >&2\n  \
             exit {EXIT_PREREQ}\n"
        )
    } else {
        String::new()
    };
    format!(
        r#"SYM_BIN=""
for s in llvm-symbolizer llvm-symbolizer-21 llvm-symbolizer-20 llvm-symbolizer-19 llvm-symbolizer-18; do
  p=$(command -v "$s" 2>/dev/null || true)
  if [ -n "$p" ] && [ -x "$p" ]; then SYM_BIN="$p"; break; fi
done
if [ -z "$SYM_BIN" ]; then
  SYM_BIN=$(ls -1 /usr/lib/llvm-*/bin/llvm-symbolizer 2>/dev/null | sort -V | tail -n1 || true)
fi
if [ -n "$SYM_BIN" ] && [ -x "$SYM_BIN" ]; then
  export UBSAN_SYMBOLIZER_PATH="$SYM_BIN"
  export ASAN_SYMBOLIZER_PATH="$SYM_BIN"
  export TSAN_SYMBOLIZER_PATH="$SYM_BIN"
{missing}fi
"#
    )
}

pub fn qa_script(plan: &QaPlan, path_export: &str) -> String {
    let links = GAME_LINKS.join(" ");
    let cfg_subdir = plan.config_subdir();
    let require_asan = u8::from(plan.require_asan());
    let require_ubsan = u8::from(plan.require_ubsan());
    let sym_export = symbolizer_export_sh(true);
    let tsan_guard = if plan.require_tsan() {
        format!(
            r#"elif [ 1 = 1 ]; then
  if ! ( (command -v ldd >/dev/null 2>&1 && ldd "$XR_BIN" 2>/dev/null | grep -qE 'libclang_rt\.tsan|libtsan') || \
         (command -v nm >/dev/null 2>&1 && (nm -D "$XR_BIN" 2>/dev/null | grep -q '__tsan_init' || nm "$XR_BIN" 2>/dev/null | grep -q '__tsan_init')) ); then
    prereq "$XR_BIN is not TSan-instrumented (run: xr-dev hal build --preset linux-tsan --target xr_3da)"
  fi
{sym_export}  export TSAN_OPTIONS="halt_on_error=1:second_deadlock_stack=1:external_symbolizer_path=$SYM_BIN:suppressions={REMOTE_SRC}/tools/tsan_suppressions.txt"
"#
        )
    } else {
        String::new()
    };
    let user_ltx = user_qa_ltx(&plan.renderer);
    let cfg_json = sh_quote(
        &json!({
            "preset": plan.preset,
            "renderer": plan.renderer,
            "game_dir": plan.game_dir,
            "scenarios": plan.scenarios,
            "timeout": plan.timeout,
        })
        .to_string(),
    );

    format!(
        r#"{path_export}
prereq() {{ echo "xr-dev: $*" >&2; exit {EXIT_PREREQ}; }}
ARCH=$(uname -m)
XR_BIN="{REMOTE_SRC}/bin/$ARCH/{cfg_subdir}/xr_3da"
GAME_DIR={game}
GAMEDATA="{REMOTE_SRC}/res/gamedata"
QA_DIR="$HOME/.cache/xr-dev-qa/{preset}"
[ -f "$XR_BIN" ] && [ -x "$XR_BIN" ] || prereq "$XR_BIN missing or not executable (run: xr-dev hal build --preset {preset} --target xr_3da)"
if [ {require_asan} = 1 ]; then
  ASAN_SO_DIR=""
  for cc in clang++ clang++-19 g++; do
    if command -v "$cc" >/dev/null 2>&1; then
      p=$("$cc" -print-file-name=libclang_rt.asan-x86_64.so 2>/dev/null || true)
      if [ -f "$p" ]; then ASAN_SO_DIR=$(dirname "$p"); break; fi
    fi
  done
  if [ -z "$ASAN_SO_DIR" ]; then
    ASAN_SO_DIR=$(find /usr/lib/llvm-* /usr/local/lib -name 'libclang_rt.asan*.so' -printf '%h\n' 2>/dev/null | head -n1 || true)
  fi
  if [ -n "$ASAN_SO_DIR" ]; then
    export LD_LIBRARY_PATH="${{ASAN_SO_DIR}}${{LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}}"
  fi
  export ASAN_OPTIONS="detect_leaks=0:halt_on_error=1:abort_on_error=0:detect_stack_use_after_return=1:strict_string_checks=1"
  export UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1"
  if ! ( (command -v ldd >/dev/null 2>&1 && ldd "$XR_BIN" 2>/dev/null | grep -qE 'libclang_rt\.asan|libasan') || \
         (command -v nm >/dev/null 2>&1 && (nm -D "$XR_BIN" 2>/dev/null | grep -q '__asan_init' || nm "$XR_BIN" 2>/dev/null | grep -q '__asan_init')) ); then
    prereq "$XR_BIN is not ASan-instrumented (run: xr-dev hal build --preset linux-asan-ubsan --target xr_3da)"
  fi
{tsan_guard}elif [ {require_ubsan} = 1 ]; then
  export UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=1"
  if ! (command -v nm >/dev/null 2>&1 && (nm -D "$XR_BIN" 2>/dev/null | grep -q '__ubsan_handle_' || nm "$XR_BIN" 2>/dev/null | grep -q '__ubsan_handle_')); then
    prereq "$XR_BIN is not UBSan-instrumented (run: xr-dev hal build --preset linux-ubsan-opt --target xr_3da)"
  fi
else
  if (command -v ldd >/dev/null 2>&1 && ldd "$XR_BIN" 2>/dev/null | grep -qE 'libclang_rt\.(asan|ubsan|tsan)|libasan|libubsan|libtsan') || \
     (command -v nm >/dev/null 2>&1 && (nm -D "$XR_BIN" 2>/dev/null | grep -qE '__asan_init|__ubsan_handle_|__tsan_init' || nm "$XR_BIN" 2>/dev/null | grep -qE '__asan_init|__ubsan_handle_|__tsan_init')); then
    prereq "$XR_BIN is sanitizer-instrumented for clean release QA (run: xr-dev hal build --preset linux-release --target xr_3da)"
  fi
fi
[ -d "$GAME_DIR" ] || prereq "game dir $GAME_DIR missing"
[ -d "$GAMEDATA" ] || prereq "$GAMEDATA missing (run: xr-dev hal sync)"
PY_BIN=$(command -v python3 || true)
[ -n "$PY_BIN" ] || prereq "python3 not found on the runner"
mkdir -p "$QA_DIR/_appdata_/savedgames" "$QA_DIR/_appdata_/logs" "$QA_DIR/_appdata_/screenshots" || prereq "cannot create $QA_DIR"
link() {{
  if [ -e "$2" ] && [ ! -L "$2" ]; then prereq "$2 exists and is not a symlink"; fi
  if [ -e "$1" ]; then ln -sfn "$1" "$2" || prereq "cannot link $2"; else echo "xr-dev: warning: $1 missing, $2 not linked" >&2; fi
}}
for d in {links}; do link "$GAME_DIR/$d" "$QA_DIR/$d"; done
link "$GAMEDATA" "$QA_DIR/gamedata"
cat > "$QA_DIR/fsgame.ltx" <<'XR_FSGAME_EOF'
{FSGAME_LTX}XR_FSGAME_EOF
cat > "$QA_DIR/user_qa.ltx" <<'XR_LTX_EOF'
{user_ltx}XR_LTX_EOF
if [ {require_ubsan} = 1 ]; then
{sym_export}fi
echo "xr-dev: hal qa ({preset}, {renderer}) scenarios={scenarios}" >&2
"$PY_BIN" - "$QA_DIR" "$XR_BIN" {cfg_json} <<'XR_QA_PY_EOF'
{QA_PY}XR_QA_PY_EOF
"#,
        preset = plan.preset,
        renderer = plan.renderer,
        game = plan.game_word,
        scenarios = plan.scenarios.join(","),
    )
}

pub const QA_PY: &str = r#"import glob, json, os, re, shutil, signal, subprocess, sys, time

QA_DIR, XR_BIN, CFG = sys.argv[1], sys.argv[2], json.loads(sys.argv[3])
APP = os.path.join(QA_DIR, "_appdata_")
LOGS = os.path.join(APP, "logs")
SAVES = os.path.join(APP, "savedgames")
TIMEOUT = int(CFG["timeout"])
RENDERER = CFG.get("renderer", "renderer_null")

RE_QA_START = re.compile(r"\[QA\]\s+START\s+(\S+)")
RE_QA_OK = re.compile(r"\[QA\]\s+ASSERT_OK\s+(\S+)\s*(.*)")
RE_QA_FAIL = re.compile(r"\[QA\]\s+FAIL\s+(\S+)\s*(.*)")
RE_QA_DONE = re.compile(r"\[QA\]\s+DONE\s+(\S+)")

RE_ORACLE_ERRORS = [
    ("lua_error", re.compile(r"!\s*\[LUA\]|LUA error|SCRIPT RUNTIME ERROR|SCRIPT ERROR|PANIC!")),
    ("fatal_error", re.compile(r"FATAL ERROR|Assertion failed")),
    ("sanitizer_error", re.compile(r"ERROR:\s+(?:AddressSanitizer|LeakSanitizer|UndefinedBehaviorSanitizer)|runtime error:")),
    ("shader_fallback", re.compile(r"fallback.*stub_default|Replacing.*stub_default|stub_default.*fallback|CreateShader.*missing", re.I)),
    ("sdl_gpu_error", re.compile(r"\[sdl\]\[gpu\]\[(?:error|critical)\]|\[sdl\]\[gpu\](?!\[(?:trace|verbose|debug|info|warn)\]).*(?:error|critical|fail|validation)|\bSDL_GPU[ _:\[]+(?:error|critical|fail|validation)", re.I)),
    ("engine_error", re.compile(r"\bERROR\b")),
]


def read_all_logs():
    lines = []
    files = sorted(glob.glob(os.path.join(LOGS, "*.log")))
    stdout_path = os.path.join(LOGS, "xr_3da.stdout")
    if os.path.isfile(stdout_path):
        files.append(stdout_path)
    for path in files:
        with open(path, "rb") as fh:
            lines.extend(fh.read().decode("utf-8", "replace").splitlines())
    return lines


def kill_group(proc):
    for sig, wait in ((signal.SIGTERM, 5), (signal.SIGKILL, 5)):
        try:
            os.killpg(proc.pid, sig)
        except OSError:
            pass
        try:
            proc.wait(timeout=wait)
            return
        except subprocess.TimeoutExpired:
            pass


def run_one(scenario):
    for f in glob.glob(os.path.join(LOGS, "*")):
        if os.path.isfile(f) or os.path.islink(f):
            os.remove(f)
    stale_saves = []
    for base in ("qa_bot_test", "qa_pripyat_test", "qa_soak_test"):
        stale_saves.append(os.path.join(SAVES, base + ".scop"))
        stale_saves.append(os.path.join(SAVES, base + ".dds"))
    stale_saves.extend(glob.glob(os.path.join(SAVES, "*autosave.*")))
    for save_file in stale_saves:
        if os.path.isfile(save_file) or os.path.islink(save_file):
            os.remove(save_file)
    shutil.copyfile(os.path.join(QA_DIR, "user_qa.ltx"), os.path.join(APP, "user_qa.ltx"))

    if RENDERER != "renderer_null":
        platform_args = ["-platform", "linux", "-renderer", RENDERER]
        env = os.environ.copy()
        env["SDL_VIDEODRIVER"] = "offscreen"
    else:
        platform_args = ["-platform", "null", "-qa_headless"]
        env = None

    argv = [
        XR_BIN,
        *platform_args,
        "-nosplash",
        "-nointro",
        "-nosound",
        "-silent_error_mode",
        "-force_flushlog",
        "-i",
        "-fsltx", os.path.join(QA_DIR, "fsgame.ltx"),
        "-ltx", "user_qa.ltx",
        "-qa", scenario,
        "-start", "server(all/single/alife/new)", "client(localhost)",
    ]
    sys.stderr.write("xr-dev: qa [%s] %s\n" % (scenario, " ".join(argv)))
    sys.stderr.flush()

    timed_out = False
    exit_code = None
    out_path = os.path.join(LOGS, "xr_3da.stdout")
    with open(out_path, "wb") as out:
        try:
            proc = subprocess.Popen(
                argv, cwd=QA_DIR, stdin=subprocess.DEVNULL, stdout=out,
                stderr=subprocess.STDOUT, start_new_session=True, env=env
            )
        except OSError as exc:
            return {
                "id": scenario,
                "pass": False,
                "exit_code": -1,
                "timed_out": False,
                "asserts_ok": [],
                "failures": ["launch_failed: %s" % exc],
                "log_tail": [],
            }

        t0 = time.monotonic()
        while True:
            rc = proc.poll()
            if rc is not None:
                exit_code = rc
                break
            if time.monotonic() - t0 >= TIMEOUT:
                timed_out = True
                kill_group(proc)
                exit_code = proc.returncode
                break
            time.sleep(0.1)

    lines = read_all_logs()
    saw_start = False
    saw_done = False
    asserts_ok = []
    failures = []
    seen_fail = set()

    def add_failure(msg):
        if msg not in seen_fail:
            seen_fail.add(msg)
            failures.append(msg[:300])

    if timed_out:
        add_failure("timed_out")
    elif exit_code != 0:
        add_failure("non_zero_exit:%s" % exit_code)

    for line in lines:
        m = RE_QA_START.search(line)
        if m and m.group(1) == scenario:
            saw_start = True
        m = RE_QA_OK.search(line)
        if m and m.group(1) == scenario:
            detail = m.group(2).strip()
            asserts_ok.append(detail if detail else "ok")
        m = RE_QA_FAIL.search(line)
        if m:
            add_failure("qa_fail: %s" % line.strip())
        m = RE_QA_DONE.search(line)
        if m and m.group(1) == scenario:
            saw_done = True
        for kind, pat in RE_ORACLE_ERRORS:
            if pat.search(line):
                add_failure("%s: %s" % (kind, line.strip()))

    if not saw_start:
        add_failure("missing_qa_start")
    if not saw_done:
        add_failure("missing_qa_done")

    return {
        "id": scenario,
        "pass": (len(failures) == 0 and saw_done and exit_code == 0 and not timed_out),
        "exit_code": exit_code,
        "timed_out": timed_out,
        "asserts_ok": asserts_ok,
        "failures": failures,
        "log_tail": [l[:300] for l in lines[-25:]],
    }


def main():
    results = [run_one(s) for s in CFG["scenarios"]]
    overall = all(r["pass"] for r in results)
    doc = {
        "preset": CFG["preset"],
        "renderer": RENDERER,
        "game_dir": CFG["game_dir"],
        "overall_pass": overall,
        "scenarios": results,
    }
    sys.stdout.write("@@qa_json\n")
    sys.stdout.write(json.dumps(doc))
    sys.stdout.write("\n@@end\n")
    sys.stdout.flush()
    sys.exit(0 if overall else 1)


if __name__ == "__main__":
    main()
"#;

pub fn parse_qa_json(text: &str) -> Result<Value, String> {
    let lines = sections(text)
        .remove("qa_json")
        .ok_or_else(|| "missing @@qa_json output from hal qa runner".to_string())?;
    let body = lines.join("\n");
    serde_json::from_str::<Value>(&body).map_err(|e| format!("malformed @@qa_json output ({e})"))
}

pub fn evaluate_report(r: &mut Report, plan: &QaPlan, doc: &Value) {
    let Some(scenarios_arr) = doc.get("scenarios").and_then(|v| v.as_array()) else {
        r.fail(EXIT_USAGE, "qa report missing 'scenarios' array");
        return;
    };

    let mut seen: HashSet<&str> = HashSet::new();
    let mut failed_ids: Vec<String> = Vec::new();
    let mut evaluated_scenarios: Vec<Value> = Vec::with_capacity(scenarios_arr.len());

    for item in scenarios_arr {
        let Some(id) = item.get("id").and_then(|v| v.as_str()) else {
            r.fail(EXIT_USAGE, "qa scenario entry missing 'id'");
            return;
        };
        if let Some(&canon) = plan.scenarios.iter().find(|&&s| s == id) {
            seen.insert(canon);
        }
        let exit_ok = item.get("exit_code").and_then(|v| v.as_i64()) == Some(0);
        let not_timed_out = item.get("timed_out").and_then(|v| v.as_bool()) == Some(false);
        let no_failures = item
            .get("failures")
            .and_then(|v| v.as_array())
            .is_some_and(|a| a.is_empty());
        let remote_pass = item.get("pass").and_then(|v| v.as_bool()) == Some(true);
        let scenario_pass = exit_ok && not_timed_out && no_failures && remote_pass;
        if !scenario_pass {
            failed_ids.push(id.to_string());
        }
        let mut entry = item.clone();
        if let Some(obj) = entry.as_object_mut() {
            obj.insert("pass".into(), Value::Bool(scenario_pass));
        }
        evaluated_scenarios.push(entry);
    }

    for &expected in &plan.scenarios {
        if !seen.contains(expected) {
            failed_ids.push(format!("{expected}(missing)"));
        }
    }

    let overall_pass = failed_ids.is_empty() && seen.len() == plan.scenarios.len();
    r.set("preset", plan.preset.as_str());
    r.set("renderer", plan.renderer.as_str());
    r.set("game_dir", plan.game_dir.as_str());
    r.set("overall_pass", overall_pass);
    r.set("scenarios", Value::Array(evaluated_scenarios));

    if !overall_pass {
        r.fail(
            EXIT_FAILURE,
            format!("QA scenarios failed: {}", failed_ids.join(", ")),
        );
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::path::PathBuf;
    use std::process::Command;

    fn default_args() -> HalQaArgs {
        HalQaArgs {
            preset: DEFAULT_QA_PRESET.into(),
            renderer: DEFAULT_QA_RENDERER.into(),
            scenario: "all".into(),
            game_dir: DEFAULT_QA_GAME_DIR.into(),
            timeout: DEFAULT_QA_TIMEOUT,
        }
    }

    #[test]
    fn validate_accepts_valid_plans_and_rejects_bad_inputs() {
        let p = validate(&default_args()).unwrap();
        assert_eq!(p.preset, "linux-asan-ubsan");
        assert_eq!(p.scenarios, SCENARIOS);
        assert_eq!(p.config_subdir(), "AsanUbsan");
        assert!(p.require_asan());
        assert!(p.require_ubsan());

        let ubsan_opt = validate(&HalQaArgs {
            preset: "linux-ubsan-opt".into(),
            scenario: "skadovsk_door".into(),
            ..default_args()
        })
        .unwrap();
        assert_eq!(ubsan_opt.config_subdir(), "UbsanOpt");
        assert!(!ubsan_opt.require_asan());
        assert!(ubsan_opt.require_ubsan());

        let rel = validate(&HalQaArgs {
            preset: "linux-release".into(),
            scenario: "skadovsk_door".into(),
            ..default_args()
        })
        .unwrap();
        assert_eq!(rel.scenarios, ["skadovsk_door"]);
        assert_eq!(rel.config_subdir(), "Release");
        assert!(!rel.require_asan());
        assert!(!rel.require_ubsan());

        let sdl = validate(&HalQaArgs {
            renderer: "renderer_sdl_gpu".into(),
            ..default_args()
        })
        .unwrap();
        assert_eq!(sdl.renderer, "renderer_sdl_gpu");

        let r3 = validate(&HalQaArgs {
            renderer: "renderer_r3".into(),
            ..default_args()
        })
        .unwrap();
        assert_eq!(r3.renderer, "renderer_r3");

        let lt = validate(&HalQaArgs {
            scenario: "level_transitions".into(),
            ..default_args()
        })
        .unwrap();
        assert_eq!(lt.scenarios, ["level_transitions"]);
        assert!(p.scenarios.contains(&"level_transitions"));
        assert!(!p.scenarios.contains(&"soak_stability"));

        let soak = validate(&HalQaArgs {
            preset: "linux-tsan".into(),
            scenario: "soak_stability".into(),
            timeout: 1200,
            ..default_args()
        })
        .unwrap();
        assert_eq!(soak.scenarios, ["soak_stability"]);
        assert_eq!(soak.timeout, 1200);

        let max_to = validate(&HalQaArgs {
            timeout: 3600,
            ..default_args()
        })
        .unwrap();
        assert_eq!(max_to.timeout, 3600);

        for bad in [
            HalQaArgs {
                preset: "linux-headless-debug".into(),
                ..default_args()
            },
            HalQaArgs {
                preset: "macos-arm64-debug".into(),
                ..default_args()
            },
            HalQaArgs {
                renderer: "renderer_unknown".into(),
                ..default_args()
            },
            HalQaArgs {
                renderer: "renderer_sdl_gpu;id".into(),
                ..default_args()
            },
            HalQaArgs {
                scenario: "unknown_scene".into(),
                ..default_args()
            },
            HalQaArgs {
                timeout: 5,
                ..default_args()
            },
            HalQaArgs {
                timeout: 3601,
                ..default_args()
            },
            HalQaArgs {
                game_dir: "relative/path".into(),
                ..default_args()
            },
        ] {
            assert!(validate(&bad).is_err(), "should reject {bad:?}");
        }
    }

    #[test]
    fn qa_script_passes_posix_sh_syntax_check() {
        assert_eq!(user_qa_ltx("renderer_null"), USER_QA_LTX);
        let path_export = r#"export PATH="/usr/local/bin:$PATH""#;
        for preset in QA_PRESETS {
            for renderer in QA_RENDERERS {
                let plan = validate(&HalQaArgs {
                    preset: preset.into(),
                    renderer: renderer.into(),
                    ..default_args()
                })
                .unwrap();
                let script = qa_script(&plan, path_export);
                assert!(script.contains("-qa_headless"));
                assert!(script.contains(&format!("renderer {renderer}\n")));
                assert!(script.contains("rs_fps_limit 30\n"));
                if renderer != "renderer_null" {
                    assert!(!script.contains("renderer renderer_null\n"));
                    assert!(script.contains("SDL_VIDEODRIVER"));
                    assert!(script.contains("offscreen"));
                    assert!(script.contains("-platform"));
                    assert!(script.contains("-renderer"));
                }
                assert!(script.contains(&format!("/{}/xr_3da", plan.config_subdir())));
                assert!(script.contains("halt_on_error=1"));
                assert!(script.contains("UBSAN_SYMBOLIZER_PATH"));
                if preset == "linux-tsan" {
                    assert!(script.contains("tools/tsan_suppressions.txt"));
                    assert!(script.contains("TSAN_OPTIONS="));
                } else {
                    assert!(!script.contains("suppressions="));
                }
                assert!(!script.contains("ubsan_supp.txt"));
                let ok = Command::new("sh")
                    .args(["-n", "-c", &script])
                    .status()
                    .unwrap();
                assert!(
                    ok.success(),
                    "sh -n rejected qa_script for {preset}/{renderer}"
                );
            }
            let plan = validate(&HalQaArgs {
                preset: preset.into(),
                ..default_args()
            })
            .unwrap();
            let script = qa_script(&plan, path_export);
            match preset {
                "linux-asan-ubsan" => {
                    assert!(script.contains("if [ 1 = 1 ]; then"));
                    assert!(script.contains("__asan_init"));
                    assert!(script.contains("print_stacktrace=1:halt_on_error=1"));
                }
                "linux-ubsan-opt" => {
                    assert!(script.contains("if [ 0 = 1 ]; then"));
                    assert!(script.contains("elif [ 1 = 1 ]; then"));
                    assert!(script.contains("__ubsan_handle_"));
                    assert!(script.contains("print_stacktrace=1:halt_on_error=1"));
                }
                "linux-tsan" => {
                    assert!(script.contains("if [ 0 = 1 ]; then"));
                    assert!(script.contains("elif [ 1 = 1 ]; then"));
                    assert!(script.contains("__tsan_init"));
                    assert!(script.contains("tools/tsan_suppressions.txt"));
                }
                "linux-release" => {
                    assert!(script.contains("if [ 0 = 1 ]; then"));
                    assert!(script.contains("elif [ 0 = 1 ]; then"));
                }
                _ => unreachable!("unexpected preset {preset}"),
            }
            let ok = Command::new("sh")
                .args(["-n", "-c", &script])
                .status()
                .unwrap();
            assert!(ok.success(), "sh -n rejected qa_script for {preset}");
        }
    }

    #[test]
    fn evaluate_report_enforces_oracle_and_missing_scenarios() {
        let plan = validate(&default_args()).unwrap();
        let make_item = |id: &str, pass: bool, rc: i64, failures: Vec<&str>| {
            json!({
                "id": id,
                "pass": pass,
                "exit_code": rc,
                "timed_out": false,
                "asserts_ok": ["ok"],
                "failures": failures,
                "log_tail": []
            })
        };

        let mut r_ok = Report::new("hal qa");
        let good = json!({
            "preset": "linux-asan-ubsan",
            "game_dir": DEFAULT_QA_GAME_DIR,
            "overall_pass": true,
            "scenarios": [
                make_item("skadovsk_door", true, 0, vec![]),
                make_item("npc_talk_trade", true, 0, vec![]),
                make_item("weapon_fire_cdb", true, 0, vec![]),
                make_item("save_load_cycle", true, 0, vec![]),
                make_item("level_transitions", true, 0, vec![]),
            ]
        });
        evaluate_report(&mut r_ok, &plan, &good);
        assert!(r_ok.ok);
        assert_eq!(r_ok.details["overall_pass"], true);

        // Tampered remote overall_pass:true with non-empty failure MUST fail locally.
        let mut r_bad = Report::new("hal qa");
        let bad = json!({
            "overall_pass": true,
            "scenarios": [
                make_item("skadovsk_door", true, 0, vec![]),
                make_item("npc_talk_trade", true, 0, vec!["lua_error: ! [LUA] crash"]),
                make_item("weapon_fire_cdb", true, 0, vec![]),
                make_item("save_load_cycle", true, 0, vec![]),
                make_item("level_transitions", true, 0, vec![]),
            ]
        });
        evaluate_report(&mut r_bad, &plan, &bad);
        assert!(!r_bad.ok);
        assert_eq!(r_bad.exit_code, EXIT_FAILURE);
        assert_eq!(r_bad.details["overall_pass"], false);

        // Standalone soak_stability evaluates properly when explicitly requested.
        let soak_plan = validate(&HalQaArgs {
            scenario: "soak_stability".into(),
            timeout: 1200,
            ..default_args()
        })
        .unwrap();
        let mut r_soak = Report::new("hal qa");
        let soak_doc = json!({
            "overall_pass": true,
            "scenarios": [make_item("soak_stability", true, 0, vec![])]
        });
        evaluate_report(&mut r_soak, &soak_plan, &soak_doc);
        assert!(r_soak.ok);
        assert_eq!(r_soak.details["overall_pass"], true);

        // Missing scenario MUST fail even if present scenarios passed.
        let mut r_missing = Report::new("hal qa");
        let missing = json!({
            "overall_pass": true,
            "scenarios": [
                make_item("skadovsk_door", true, 0, vec![]),
            ]
        });
        evaluate_report(&mut r_missing, &plan, &missing);
        assert!(!r_missing.ok);
        assert_eq!(r_missing.exit_code, EXIT_FAILURE);
    }

    #[cfg(unix)]
    #[test]
    fn qa_script_simulates_asan_guard_and_log_oracle() {
        use std::os::unix::fs::PermissionsExt;

        let base: PathBuf =
            std::env::temp_dir().join(format!("xr-dev-qa-sim-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let home = base.join("home");
        let bin_dir = home.join("openxray/bin/fake_arch/AsanUbsan");
        let game_dir = home.join("Games/STALKER-CoP");
        let gamedata = home.join("openxray/res/gamedata");
        let fakebin = base.join("fakebin");
        std::fs::create_dir_all(&bin_dir).unwrap();
        std::fs::create_dir_all(&gamedata).unwrap();
        std::fs::create_dir_all(&fakebin).unwrap();
        for link in GAME_LINKS {
            std::fs::create_dir_all(game_dir.join(link)).unwrap();
        }

        // Fake uname, nm, ldd
        let write_exe = |path: &PathBuf, content: &str| {
            std::fs::write(path, content).unwrap();
            std::fs::set_permissions(path, std::fs::Permissions::from_mode(0o755)).unwrap();
        };
        write_exe(&fakebin.join("uname"), "#!/bin/sh\necho fake_arch\n");
        write_exe(&fakebin.join("ldd"), "#!/bin/sh\necho 'not dynamic'\n");
        write_exe(
            &fakebin.join("llvm-symbolizer"),
            "#!/bin/sh\nexit 0\n",
        );
        write_exe(
            &fakebin.join("nm"),
            "#!/bin/sh\nif [ \"$ASAN_PRESENT\" = 1 ]; then echo 'T __asan_init'; fi\n",
        );

        let xr_bin = bin_dir.join("xr_3da");
        write_exe(
            &xr_bin,
            "#!/bin/sh\n\
             sc=\"\"\n\
             prev=\"\"\n\
             for a in \"$@\"; do\n\
               if [ \"$prev\" = \"-qa\" ]; then sc=\"$a\"; fi\n\
               prev=\"$a\"\n\
             done\n\
             echo \"[QA] START $sc\"\n\
             echo \"[QA] ASSERT_OK $sc ok\"\n\
             if [ \"$FAIL_SCENARIO\" = \"$sc\" ]; then\n\
               echo \"! [LUA] simulated lua failure in $sc\"\n\
               echo \"[QA] FAIL $sc simulated\"\n\
               exit 1\n\
             fi\n\
             echo \"[QA] DONE $sc\"\n\
             exit 0\n",
        );

        let plan = validate(&default_args()).unwrap();
        let script = qa_script(
            &plan,
            &format!("export PATH=\"{}:/usr/bin:/bin\"", fakebin.display()),
        );

        // 1. Without __asan_init, Debug/xr_3da MUST exit EXIT_PREREQ (3).
        let out_no_asan = Command::new("sh")
            .args(["-c", &script])
            .env("HOME", &home)
            .env("ASAN_PRESENT", "0")
            .output()
            .unwrap();
        assert_eq!(out_no_asan.status.code(), Some(EXIT_PREREQ));

        // 2. With __asan_init and clean logs, all 4 scenarios pass.
        let out_pass = Command::new("sh")
            .args(["-c", &script])
            .env("HOME", &home)
            .env("ASAN_PRESENT", "1")
            .output()
            .unwrap();
        assert!(
            out_pass.status.success(),
            "stderr: {}",
            String::from_utf8_lossy(&out_pass.stderr)
        );
        let doc = parse_qa_json(&String::from_utf8_lossy(&out_pass.stdout)).unwrap();
        let mut r = Report::new("hal qa");
        evaluate_report(&mut r, &plan, &doc);
        assert!(r.ok);
        assert_eq!(r.details["overall_pass"], true);

        // 3. With a LUA error in one scenario, log oracle fails.
        let out_fail = Command::new("sh")
            .args(["-c", &script])
            .env("HOME", &home)
            .env("ASAN_PRESENT", "1")
            .env("FAIL_SCENARIO", "npc_talk_trade")
            .output()
            .unwrap();
        assert_eq!(out_fail.status.code(), Some(1));
        let doc_fail = parse_qa_json(&String::from_utf8_lossy(&out_fail.stdout)).unwrap();
        let mut r_fail = Report::new("hal qa");
        evaluate_report(&mut r_fail, &plan, &doc_fail);
        assert!(!r_fail.ok);
        assert_eq!(r_fail.exit_code, EXIT_FAILURE);

        let _ = std::fs::remove_dir_all(&base);
    }

    #[cfg(unix)]
    #[test]
    fn qa_script_simulates_ubsan_opt_and_release_guards() {
        use std::os::unix::fs::PermissionsExt;

        let base: PathBuf =
            std::env::temp_dir().join(format!("xr-dev-qa-ubsan-rel-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let home = base.join("home");
        let game_dir = home.join("Games/STALKER-CoP");
        let gamedata = home.join("openxray/res/gamedata");
        let fakebin = base.join("fakebin");
        std::fs::create_dir_all(&gamedata).unwrap();
        std::fs::create_dir_all(&fakebin).unwrap();
        for link in GAME_LINKS {
            std::fs::create_dir_all(game_dir.join(link)).unwrap();
        }

        let write_exe = |path: &PathBuf, content: &str| {
            std::fs::write(path, content).unwrap();
            std::fs::set_permissions(path, std::fs::Permissions::from_mode(0o755)).unwrap();
        };
        write_exe(&fakebin.join("uname"), "#!/bin/sh\necho fake_arch\n");
        write_exe(&fakebin.join("ldd"), "#!/bin/sh\necho 'not dynamic'\n");
        write_exe(
            &fakebin.join("llvm-symbolizer"),
            "#!/bin/sh\nexit 0\n",
        );
        write_exe(
            &fakebin.join("nm"),
            "#!/bin/sh\n\
             if [ \"$ASAN_PRESENT\" = 1 ]; then echo 'T __asan_init'; fi\n\
             if [ \"$UBSAN_PRESENT\" = 1 ]; then echo 'T __ubsan_handle_type_mismatch_v1'; fi\n",
        );

        let fake_xr_body = "#!/bin/sh\n\
             sc=\"\"\n\
             prev=\"\"\n\
             for a in \"$@\"; do\n\
               if [ \"$prev\" = \"-qa\" ]; then sc=\"$a\"; fi\n\
               prev=\"$a\"\n\
             done\n\
             echo \"[QA] START $sc\"\n\
             echo \"[QA] ASSERT_OK $sc ok\"\n\
             echo \"[QA] DONE $sc\"\n\
             exit 0\n";

        let ubsan_dir = home.join("openxray/bin/fake_arch/UbsanOpt");
        let release_dir = home.join("openxray/bin/fake_arch/Release");
        std::fs::create_dir_all(&ubsan_dir).unwrap();
        std::fs::create_dir_all(&release_dir).unwrap();
        write_exe(&ubsan_dir.join("xr_3da"), fake_xr_body);
        write_exe(&release_dir.join("xr_3da"), fake_xr_body);

        let path_export = format!("export PATH=\"{}:/usr/bin:/bin\"", fakebin.display());

        // 1. linux-ubsan-opt: rejects clean binary lacking __ubsan_handle_.
        let ubsan_plan = validate(&HalQaArgs {
            preset: "linux-ubsan-opt".into(),
            ..default_args()
        })
        .unwrap();
        let ubsan_script = qa_script(&ubsan_plan, &path_export);

        let out_no_ubsan = Command::new("sh")
            .args(["-c", &ubsan_script])
            .env("HOME", &home)
            .output()
            .unwrap();
        assert_eq!(out_no_ubsan.status.code(), Some(EXIT_PREREQ));

        // 2. linux-ubsan-opt: passes with __ubsan_handle_ and does not create ubsan_supp.txt.
        let out_ubsan_ok = Command::new("sh")
            .args(["-c", &ubsan_script])
            .env("HOME", &home)
            .env("UBSAN_PRESENT", "1")
            .output()
            .unwrap();
        assert!(
            out_ubsan_ok.status.success(),
            "stderr: {}",
            String::from_utf8_lossy(&out_ubsan_ok.stderr)
        );
        assert!(
            !home
                .join(".cache/xr-dev-qa/linux-ubsan-opt/ubsan_supp.txt")
                .exists(),
            "ubsan_supp.txt must not be created"
        );

        // 3. linux-release: rejects binaries carrying __asan_init or __ubsan_handle_.
        let rel_plan = validate(&HalQaArgs {
            preset: "linux-release".into(),
            ..default_args()
        })
        .unwrap();
        let rel_script = qa_script(&rel_plan, &path_export);

        let out_rel_asan = Command::new("sh")
            .args(["-c", &rel_script])
            .env("HOME", &home)
            .env("ASAN_PRESENT", "1")
            .output()
            .unwrap();
        assert_eq!(out_rel_asan.status.code(), Some(EXIT_PREREQ));

        let out_rel_ubsan = Command::new("sh")
            .args(["-c", &rel_script])
            .env("HOME", &home)
            .env("UBSAN_PRESENT", "1")
            .output()
            .unwrap();
        assert_eq!(out_rel_ubsan.status.code(), Some(EXIT_PREREQ));

        // 4. linux-release: passes clean uninstrumented binary.
        let out_rel_ok = Command::new("sh")
            .args(["-c", &rel_script])
            .env("HOME", &home)
            .output()
            .unwrap();
        assert!(
            out_rel_ok.status.success(),
            "stderr: {}",
            String::from_utf8_lossy(&out_rel_ok.stderr)
        );
        let doc_rel = parse_qa_json(&String::from_utf8_lossy(&out_rel_ok.stdout)).unwrap();
        let mut r_rel = Report::new("hal qa");
        evaluate_report(&mut r_rel, &rel_plan, &doc_rel);
        assert!(r_rel.ok);
        assert_eq!(r_rel.details["overall_pass"], true);

        // 5. linux-tsan: rejects clean binary lacking __tsan_init, accepts TSan binary.
        let tsan_plan = validate(&HalQaArgs {
            preset: "linux-tsan".into(),
            ..default_args()
        })
        .unwrap();
        assert_eq!(tsan_plan.config_subdir(), "Tsan");
        assert!(tsan_plan.require_tsan());
        let tsan_script = qa_script(&tsan_plan, &path_export);
        assert!(tsan_script.contains("tools/tsan_suppressions.txt"));
        assert!(tsan_script.contains("TSAN_OPTIONS="));
        let tsan_dir = home.join("openxray/bin/fake_arch/Tsan");
        std::fs::create_dir_all(&tsan_dir).unwrap();
        write_exe(&tsan_dir.join("xr_3da"), fake_xr_body);
        let out_no_tsan = Command::new("sh")
            .args(["-c", &tsan_script])
            .env("HOME", &home)
            .output()
            .unwrap();
        assert_eq!(out_no_tsan.status.code(), Some(EXIT_PREREQ));

        let _ = std::fs::remove_dir_all(&base);
    }

    #[cfg(unix)]
    #[test]
    fn qa_script_simulates_sdl_gpu_offscreen_and_oracle_errors() {
        use std::os::unix::fs::PermissionsExt;

        let base: PathBuf =
            std::env::temp_dir().join(format!("xr-dev-qa-sdlgpu-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let home = base.join("home");
        let bin_dir = home.join("openxray/bin/fake_arch/AsanUbsan");
        let game_dir = home.join("Games/STALKER-CoP");
        let gamedata = home.join("openxray/res/gamedata");
        let fakebin = base.join("fakebin");
        std::fs::create_dir_all(&bin_dir).unwrap();
        std::fs::create_dir_all(&gamedata).unwrap();
        std::fs::create_dir_all(&fakebin).unwrap();
        for link in GAME_LINKS {
            std::fs::create_dir_all(game_dir.join(link)).unwrap();
        }

        let write_exe = |path: &PathBuf, content: &str| {
            std::fs::write(path, content).unwrap();
            std::fs::set_permissions(path, std::fs::Permissions::from_mode(0o755)).unwrap();
        };
        write_exe(&fakebin.join("uname"), "#!/bin/sh\necho fake_arch\n");
        write_exe(&fakebin.join("ldd"), "#!/bin/sh\necho 'not dynamic'\n");
        write_exe(
            &fakebin.join("llvm-symbolizer"),
            "#!/bin/sh\nexit 0\n",
        );
        write_exe(&fakebin.join("nm"), "#!/bin/sh\necho 'T __asan_init'\n");

        write_exe(
            &bin_dir.join("xr_3da"),
            "#!/bin/sh\n\
             [ \"$SDL_VIDEODRIVER\" = offscreen ] || exit 11\n\
             grep -q '^renderer renderer_sdl_gpu$' _appdata_/user_qa.ltx || exit 12\n\
             printf '%s\n' \"$*\" >> \"$HOME/xr_qa.calls\"\n\
             sc=\"\"\n\
             prev=\"\"\n\
             for a in \"$@\"; do\n\
               if [ \"$prev\" = \"-qa\" ]; then sc=\"$a\"; fi\n\
               prev=\"$a\"\n\
             done\n\
             echo \"= [sdl][gpu][info]: Lavapipe device ready\"\n\
             echo \"[QA] START $sc\"\n\
             echo \"[QA] ASSERT_OK $sc ok\"\n\
             if [ -n \"$INJECT_ERR\" ]; then\n\
               echo \"$INJECT_ERR\"\n\
             fi\n\
             echo \"[QA] DONE $sc\"\n\
             exit 0\n",
        );

        let plan = validate(&HalQaArgs {
            renderer: "renderer_sdl_gpu".into(),
            scenario: "skadovsk_door".into(),
            ..default_args()
        })
        .unwrap();
        let script = qa_script(
            &plan,
            &format!("export PATH=\"{}:/usr/bin:/bin\"", fakebin.display()),
        );
        assert!(!script.contains("ubsan_supp.txt"));

        // Clean SDL_GPU offscreen run passes and ignores [sdl][gpu][info].
        let out_ok = Command::new("sh")
            .args(["-c", &script])
            .env("HOME", &home)
            .output()
            .unwrap();
        assert!(
            out_ok.status.success(),
            "stderr: {}",
            String::from_utf8_lossy(&out_ok.stderr)
        );
        let calls = std::fs::read_to_string(home.join("xr_qa.calls")).unwrap();
        assert!(calls.contains("-platform linux -renderer renderer_sdl_gpu"));
        assert!(!calls.contains("-qa_headless"));
        assert!(!calls.contains("-platform null"));

        let doc = parse_qa_json(&String::from_utf8_lossy(&out_ok.stdout)).unwrap();
        assert_eq!(doc["renderer"], "renderer_sdl_gpu");
        let mut r = Report::new("hal qa");
        evaluate_report(&mut r, &plan, &doc);
        assert!(r.ok);
        assert!(
            !home
                .join(".cache/xr-dev-qa/linux-asan-ubsan/ubsan_supp.txt")
                .exists()
        );

        // Legitimate SHADER_CENSUS / RM_Dump lines mentioning stub_default MUST pass.
        for ok_line in [
            "[GOLDEN] SHADER_CENSUS golden_05_ui_pda vs=stub_default ps=stub_default draw_calls=62",
            "* RM_Dump:        :   2: stub_default",
            "command line -platform linux -renderer renderer_sdl_gpu -nosplash -nointro -nosound -silent_error_mode",
            "= [sdl][gpu][info]: initialized driver='vulkan' (0 errors)",
        ] {
            let out_pass = Command::new("sh")
                .args(["-c", &script])
                .env("HOME", &home)
                .env("INJECT_ERR", ok_line)
                .output()
                .unwrap();
            assert!(
                out_pass.status.success(),
                "false positive on: {ok_line}; stderr: {}",
                String::from_utf8_lossy(&out_pass.stderr)
            );
            let doc_pass = parse_qa_json(&String::from_utf8_lossy(&out_pass.stdout)).unwrap();
            let mut r_pass = Report::new("hal qa");
            evaluate_report(&mut r_pass, &plan, &doc_pass);
            assert!(r_pass.ok, "evaluate_report false positive on: {ok_line}");
        }

        // Each shader-fallback / SDL_GPU error line MUST fail the oracle.
        for err_line in [
            "! shader fallback to stub_default",
            "CreateShader: x.ps is missing. Replacing it with stub_default.ps",
            "! CreateShader deffer_base_flat missing",
            "! [sdl][gpu][error]: validation layer error",
            "$ [sdl][gpu][critical]: device lost",
            "SDL_GPU error: CreateGraphicsPipeline failed",
            "SDL_GPU: failed to create pipeline",
            "SDL_GPU validation layer error",
        ] {
            let out_bad = Command::new("sh")
                .args(["-c", &script])
                .env("HOME", &home)
                .env("INJECT_ERR", err_line)
                .output()
                .unwrap();
            assert_eq!(out_bad.status.code(), Some(1), "should fail on: {err_line}");
            let doc_bad = parse_qa_json(&String::from_utf8_lossy(&out_bad.stdout)).unwrap();
            let mut r_bad = Report::new("hal qa");
            evaluate_report(&mut r_bad, &plan, &doc_bad);
            assert!(!r_bad.ok, "evaluate_report should fail on: {err_line}");
        }

        let _ = std::fs::remove_dir_all(&base);
    }

    #[cfg(unix)]
    #[test]
    fn qa_script_cleans_stale_saves_before_run() {
        use std::os::unix::fs::PermissionsExt;

        let base: PathBuf =
            std::env::temp_dir().join(format!("xr-dev-qa-cleanup-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let home = base.join("home");
        let bin_dir = home.join("openxray/bin/fake_arch/Release");
        let game_dir = home.join("Games/STALKER-CoP");
        let gamedata = home.join("openxray/res/gamedata");
        let fakebin = base.join("fakebin");
        let saves_dir = home.join(".cache/xr-dev-qa/linux-release/_appdata_/savedgames");
        std::fs::create_dir_all(&bin_dir).unwrap();
        std::fs::create_dir_all(&gamedata).unwrap();
        std::fs::create_dir_all(&fakebin).unwrap();
        std::fs::create_dir_all(&saves_dir).unwrap();
        for link in GAME_LINKS {
            std::fs::create_dir_all(game_dir.join(link)).unwrap();
        }

        for stale in [
            "qa_bot_test.scop",
            "qa_bot_test.dds",
            "qa_pripyat_test.scop",
            "qa_pripyat_test.dds",
            "qa_soak_test.scop",
            "qa_soak_test.dds",
            "claude - autosave.scop",
            "claude - autosave.dds",
            "unrelated.scop",
        ] {
            std::fs::write(saves_dir.join(stale), b"stale").unwrap();
        }

        let write_exe = |path: &PathBuf, content: &str| {
            std::fs::write(path, content).unwrap();
            std::fs::set_permissions(path, std::fs::Permissions::from_mode(0o755)).unwrap();
        };
        write_exe(&fakebin.join("uname"), "#!/bin/sh\necho fake_arch\n");
        write_exe(&fakebin.join("ldd"), "#!/bin/sh\necho 'not dynamic'\n");
        write_exe(&fakebin.join("nm"), "#!/bin/sh\necho ''\n");
        write_exe(
            &bin_dir.join("xr_3da"),
            "#!/bin/sh\n\
             ls -1 _appdata_/savedgames > \"$HOME/seen_saves.txt\"\n\
             echo '[QA] START level_transitions'\n\
             echo '[QA] ASSERT_OK level_transitions ok'\n\
             echo '[QA] DONE level_transitions'\n\
             exit 0\n",
        );

        let plan = validate(&HalQaArgs {
            preset: "linux-release".into(),
            scenario: "level_transitions".into(),
            ..default_args()
        })
        .unwrap();
        let script = qa_script(
            &plan,
            &format!("export PATH=\"{}:/usr/bin:/bin\"", fakebin.display()),
        );
        let out = Command::new("sh")
            .args(["-c", &script])
            .env("HOME", &home)
            .output()
            .unwrap();
        assert!(
            out.status.success(),
            "stderr: {}",
            String::from_utf8_lossy(&out.stderr)
        );
        let seen = std::fs::read_to_string(home.join("seen_saves.txt")).unwrap();
        assert_eq!(seen.trim(), "unrelated.scop");
        for stale in [
            "qa_bot_test.scop",
            "qa_bot_test.dds",
            "qa_pripyat_test.scop",
            "qa_pripyat_test.dds",
            "qa_soak_test.scop",
            "qa_soak_test.dds",
            "claude - autosave.scop",
            "claude - autosave.dds",
        ] {
            assert!(!saves_dir.join(stale).exists(), "stale {stale} survived");
        }
        assert!(saves_dir.join("unrelated.scop").exists());
        let _ = std::fs::remove_dir_all(&base);
    }
}
