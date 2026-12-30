//! `xr-dev hal qa`: Zaton QA bot runner (`-platform null -qa_headless` or `-platform linux -renderer <token>` with `SDL_VIDEODRIVER=offscreen`).

use std::collections::HashSet;

use serde_json::{Value, json};

use crate::air15::{EXIT_PREREQ, REMOTE_SRC, sections};
use crate::cli::HalQaArgs;
use crate::hal::{managed_stdin_fifo_setup_sh, ram_tmpdir_setup_sh};
use crate::report::{EXIT_FAILURE, EXIT_USAGE, Report};
use crate::util::{is_safe_name, sh_quote};
use crate::verify::{FSGAME_LTX, GAME_LINKS, remote_dir_word};

pub const DEFAULT_QA_PRESET: &str = "linux-asan-ubsan";
pub const DEFAULT_QA_RENDERER: &str = "renderer_sdl_gpu";
pub const DEFAULT_QA_GAME_DIR: &str = "$HOME/Games/STALKER-CoP";
pub const DEFAULT_QA_TIMEOUT: u32 = 180;
pub const SHADER_CORPUS_DIR_REL: &str = "res/gamedata/shaders/gpu";
pub const EXPECTED_SHADER_CORPUS_FILES: usize = 290;
pub const QA_PRESETS: [&str; 5] = [
    "linux-asan-ubsan",
    "linux-stl-debug-asan",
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
            "linux-stl-debug-asan" => "StlDebugAsan",
            "linux-tsan" => "Tsan",
            "linux-ubsan-opt" => "UbsanOpt",
            _ => "Debug",
        }
    }

    pub fn require_asan(&self) -> bool {
        matches!(
            self.preset.as_str(),
            "linux-asan-ubsan" | "linux-stl-debug-asan"
        )
    }

    pub fn require_tsan(&self) -> bool {
        self.preset == "linux-tsan"
    }

    pub fn require_ubsan(&self) -> bool {
        matches!(
            self.preset.as_str(),
            "linux-asan-ubsan" | "linux-stl-debug-asan" | "linux-ubsan-opt"
        )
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
    let require_sdl_gpu = u8::from(plan.renderer == "renderer_sdl_gpu");
    let corpus_bin = format!(
        "$HOME/build/openxray-{}/tests/render/shader_corpus_parity_test",
        plan.preset
    );
    let cfg_json = sh_quote(
        &json!({
            "preset": plan.preset,
            "renderer": plan.renderer,
            "game_dir": plan.game_dir,
            "scenarios": plan.scenarios,
            "timeout": plan.timeout,
            "corpus_bin": corpus_bin,
            "expected_shader_files": EXPECTED_SHADER_CORPUS_FILES,
            "shader_corpus_dir": SHADER_CORPUS_DIR_REL,
        })
        .to_string(),
    );

    let tmpdir_setup = ram_tmpdir_setup_sh();
    let stdin_setup = managed_stdin_fifo_setup_sh();
    format!(
        r#"{path_export}
{tmpdir_setup}
{stdin_setup}
export SDL_AUDIODRIVER=dummy SDL_MAC_BACKGROUND_APP=1 CRASHREPORTER_DISABLE=1
prereq() {{ echo "xr-dev: $*" >&2; exit {EXIT_PREREQ}; }}
ARCH=$(uname -m)
XR_BIN="{REMOTE_SRC}/bin/$ARCH/{cfg_subdir}/xr_3da"
CORPUS_BIN="$HOME/build/openxray-{preset}/tests/render/shader_corpus_parity_test"
GAME_DIR={game}
GAMEDATA="{REMOTE_SRC}/res/gamedata"
QA_DIR="$HOME/.cache/xr-dev-qa/{preset}"
[ -f "$XR_BIN" ] && [ -x "$XR_BIN" ] || prereq "$XR_BIN missing or not executable (run: xr-dev hal build --preset {preset} --target xr_3da)"
if [ {require_sdl_gpu} = 1 ]; then
  [ -f "$CORPUS_BIN" ] && [ -x "$CORPUS_BIN" ] || prereq "$CORPUS_BIN missing or not executable (run: xr-dev hal build --preset {preset} --target shader_corpus_parity_test)"
fi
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
    prereq "$XR_BIN is not ASan-instrumented (run: xr-dev hal build --preset {preset} --target xr_3da)"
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

pub const QA_PY: &str = r#"import glob, json, os, re, shutil, signal, stat, subprocess, sys, time

QA_DIR, XR_BIN, CFG = sys.argv[1], sys.argv[2], json.loads(sys.argv[3])
APP = os.path.join(QA_DIR, "_appdata_")
LOGS = os.path.join(APP, "logs")
SAVES = os.path.join(APP, "savedgames")
TIMEOUT = int(CFG["timeout"])
RENDERER = CFG.get("renderer", "renderer_null")
HOME_DIR = os.environ.get("HOME", "")
NODE_CTL_BIN = os.path.join(HOME_DIR, ".local", "bin", "node-ctl")
NODE_CTL_FIFO = os.path.join(HOME_DIR, ".local", "state", "node-ctl", "jobserver.fifo")

RE_QA_START = re.compile(r"\[QA\]\s+START\s+(\S+)")
RE_QA_OK = re.compile(r"\[QA\]\s+ASSERT_OK\s+(\S+)\s*(.*)")
RE_QA_FAIL = re.compile(r"\[QA\]\s+FAIL\s+(\S+)\s*(.*)")
RE_QA_DONE = re.compile(r"\[QA\]\s+DONE\s+(\S+)")
RE_STORM_STATS = re.compile(
    r"\[QA\]\s+STORM_STATS\s+(\S+)\s+ticks=(\d+)\s+events=(\d+)\s+hotplugs=(\d+)\s+"
    r"failures=(\d+)\s+queue_leaks=(\d+)\s+i_process_avg_ms=([0-9.]+)\s+i_process_max_ms=([0-9.]+)"
)
RE_STORM_QUIT = re.compile(r"\[QA\]\s+STORM_QUIT\s+quit_frames=(\d+)")
RE_LOAD_STATS = re.compile(
    r"\[LOAD_STATS\]\s+.*?cdb=([0-9.]+)ms\s+spawn=([0-9.]+)ms.*?"
    r"upload_cpu=([0-9.]+)ms\s+upload_gpu=([0-9.]+)ms\(textures=(\d+)\).*?"
    r"total=([0-9.]+)ms"
)

RE_ORACLE_ERRORS = [
    ("lua_error", re.compile(r"!\s*\[LUA\]|LUA error|SCRIPT RUNTIME ERROR|SCRIPT ERROR|PANIC!")),
    ("fatal_error", re.compile(r"FATAL ERROR|Assertion failed")),
    ("sanitizer_error", re.compile(r"ERROR:\s+(?:AddressSanitizer|LeakSanitizer|UndefinedBehaviorSanitizer)|runtime error:")),
    ("shader_fallback", re.compile(r"fallback.*stub_default|Replacing.*stub_default|stub_default.*fallback|CreateShader.*missing", re.I)),
    ("sdl_gpu_error", re.compile(r"\[sdl\]\[gpu\]\[(?:error|critical)\]|\[sdl\]\[gpu\](?!\[(?:trace|verbose|debug|info|warn)\]).*(?:error|critical|fail|validation)|\bSDL_GPU[ _:\[]+(?:error|critical|fail|validation)", re.I)),
    ("vulkan_validation", re.compile(r"VUID-[A-Za-z0-9_-]+|validation(?: layer)?.*error|VK_ERROR_", re.I)),
    ("engine_error", re.compile(r"\bERROR\b")),
]


def node_ctl_available():
    if not (os.path.isfile(NODE_CTL_BIN) and os.access(NODE_CTL_BIN, os.X_OK)):
        return False
    try:
        return stat.S_ISFIFO(os.stat(NODE_CTL_FIFO).st_mode)
    except OSError:
        return False


def wrap_node_ctl(cmd):
    if node_ctl_available():
        return [
            NODE_CTL_BIN, "run", "hal9000",
            "--min-slots", "1",
            "--max-slots", "4",
            "--mem-per-slot-mib", "1024",
            "--", *cmd,
        ], True
    return cmd, False


def wrap_headless_x11(cmd, env):
    nvidia_dev = env.get("XR_DEV_NVIDIA_DEV_PATH", "/dev/nvidia0")
    icd = (env.get("VK_ICD_FILENAMES", "") + ":" + env.get("VK_DRIVER_FILES", "")).lower()
    xvfb = shutil.which("xvfb-run")
    needs_xvfb = (
        not env.get("DISPLAY")
        and not env.get("WAYLAND_DISPLAY")
        and os.path.exists(nvidia_dev)
        and "lvp_icd" not in icd
    )
    if needs_xvfb and xvfb:
        env["SDL_VIDEODRIVER"] = "x11"
        return [
            xvfb, "-a", "-s",
            "-screen 0 1920x1080x24 +extension GLX +render -noreset",
            *cmd,
        ]
    if needs_xvfb and not xvfb:
        sys.stderr.write(
            "warning: headless NVIDIA detected (%s) without xvfb-run; "
            "falling back to SDL_VIDEODRIVER=offscreen\n" % nvidia_dev
        )
    env["SDL_VIDEODRIVER"] = "offscreen"
    return cmd


def child_stdin_for(using_node_ctl):
    if using_node_ctl:
        try:
            if stat.S_ISFIFO(os.fstat(9).st_mode):
                return 9
        except OSError:
            pass
    return subprocess.DEVNULL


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


def count_live_in_pgid(pgid):
    if not os.path.isdir("/proc"):
        try:
            os.killpg(pgid, 0)
            return 1
        except ProcessLookupError:
            return 0
        except OSError:
            return 0
    count = 0
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        try:
            with open(os.path.join("/proc", entry, "stat"), "rb") as fh:
                raw = fh.read().decode("utf-8", "replace")
            rp = raw.rfind(")")
            if rp == -1:
                continue
            fields = raw[rp + 2:].split()
            if len(fields) >= 3 and fields[0] != "Z" and int(fields[2]) == pgid:
                count += 1
        except (OSError, ValueError):
            continue
    return count


def cleanup_pgid(pgid):
    if pgid is None:
        return 0
    if count_live_in_pgid(pgid) == 0:
        return 0
    for sig, max_wait in ((signal.SIGTERM, 1.0), (signal.SIGKILL, 1.0)):
        if count_live_in_pgid(pgid) == 0:
            return 0
        try:
            os.killpg(pgid, sig)
        except ProcessLookupError:
            return 0
        except OSError:
            pass
        deadline = time.monotonic() + max_wait
        while time.monotonic() < deadline:
            if count_live_in_pgid(pgid) == 0:
                return 0
            time.sleep(0.05)
    return count_live_in_pgid(pgid)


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

    env = os.environ.copy()
    env["SDL_AUDIODRIVER"] = "dummy"
    env["SDL_MAC_BACKGROUND_APP"] = "1"
    env["CRASHREPORTER_DISABLE"] = "1"
    if RENDERER != "renderer_null":
        platform_args = ["-platform", "linux", "-renderer", RENDERER]
        env["XR_SDL_GPU_VALIDATION"] = "1"
    else:
        platform_args = ["-platform", "null", "-qa_headless"]

    raw_argv = [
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
    if RENDERER != "renderer_null":
        raw_argv = wrap_headless_x11(raw_argv, env)
    argv, using_nctl = wrap_node_ctl(raw_argv)
    sys.stderr.write("xr-dev: qa [%s] %s\n" % (scenario, " ".join(argv)))
    sys.stderr.flush()

    timed_out = False
    exit_code = None
    orphans = 0
    proc = None
    out_path = os.path.join(LOGS, "xr_3da.stdout")
    with open(out_path, "wb") as out:
        try:
            proc = subprocess.Popen(
                argv, cwd=QA_DIR, stdin=child_stdin_for(using_nctl), stdout=out,
                stderr=subprocess.STDOUT, start_new_session=True, env=env
            )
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
        except OSError as exc:
            return {
                "id": scenario,
                "pass": False,
                "exit_code": -1,
                "timed_out": False,
                "orphans": 0,
                "asserts_ok": [],
                "failures": ["launch_failed: %s" % exc],
                "log_tail": [],
            }
        finally:
            if proc is not None:
                orphans = cleanup_pgid(proc.pid)

    lines = read_all_logs()
    saw_start = False
    saw_done = False
    asserts_ok = []
    failures = []
    seen_fail = set()
    load_stats = []
    storm_stats = None
    storm_quit_frames = None

    def add_failure(msg):
        if msg not in seen_fail:
            seen_fail.add(msg)
            failures.append(msg[:300])

    if timed_out:
        add_failure("timed_out")
    elif exit_code != 0:
        add_failure("non_zero_exit:%s" % exit_code)
    if orphans > 0:
        add_failure("orphan_processes:%d" % orphans)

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
        sm = RE_STORM_STATS.search(line)
        if sm and sm.group(1) == scenario:
            storm_stats = {
                "ticks": int(sm.group(2)),
                "events": int(sm.group(3)),
                "hotplugs": int(sm.group(4)),
                "failures": int(sm.group(5)),
                "queue_leaks": int(sm.group(6)),
                "i_process_avg_ms": float(sm.group(7)),
                "i_process_max_ms": float(sm.group(8)),
            }
        qm = RE_STORM_QUIT.search(line)
        if qm:
            storm_quit_frames = int(qm.group(1))
        lm = RE_LOAD_STATS.search(line)
        if lm:
            load_stats.append({
                "cdb_ms": float(lm.group(1)),
                "spawn_ms": float(lm.group(2)),
                "upload_cpu_ms": float(lm.group(3)),
                "upload_gpu_ms": float(lm.group(4)),
                "textures_uploaded": int(lm.group(5)),
                "total_ms": float(lm.group(6)),
            })
        for kind, pat in RE_ORACLE_ERRORS:
            if pat.search(line):
                add_failure("%s: %s" % (kind, line.strip()))

    if not saw_start:
        add_failure("missing_qa_start")
    if not saw_done:
        add_failure("missing_qa_done")

    if scenario == "soak_stability" and RENDERER != "renderer_null":
        if storm_stats is None:
            add_failure("missing_storm_stats")
        else:
            if storm_quit_frames is not None:
                storm_stats["quit_frames"] = storm_quit_frames
            else:
                add_failure("missing_storm_quit")
            if storm_stats["ticks"] <= 0 or storm_stats["events"] <= 0 or storm_stats["hotplugs"] <= 0:
                add_failure("storm_insufficient_activity")
            if storm_stats["failures"] > 0:
                add_failure("storm_push_failures:%d" % storm_stats["failures"])
            if storm_stats["queue_leaks"] > 0:
                add_failure("storm_queue_leaks:%d" % storm_stats["queue_leaks"])
            if storm_stats["i_process_avg_ms"] >= 2.0:
                add_failure("storm_i_process_budget_exceeded:%.4f" % storm_stats["i_process_avg_ms"])
            if storm_quit_frames is not None and storm_quit_frames > 1:
                add_failure("storm_quit_delayed:%d" % storm_quit_frames)
    elif storm_stats is not None:
        if storm_quit_frames is not None:
            storm_stats["quit_frames"] = storm_quit_frames
        if storm_stats["queue_leaks"] > 0:
            add_failure("storm_queue_leaks:%d" % storm_stats["queue_leaks"])
        if storm_stats["i_process_avg_ms"] >= 2.0:
            add_failure("storm_i_process_budget_exceeded:%.4f" % storm_stats["i_process_avg_ms"])

    if storm_stats is not None:
        sys.stderr.write(
            "xr-dev: qa [%s] storm ticks=%d events=%d hotplugs=%d queue_leaks=%d i_process_avg_ms=%.4f quit_frames=%s\n"
            % (
                scenario,
                storm_stats["ticks"],
                storm_stats["events"],
                storm_stats["hotplugs"],
                storm_stats["queue_leaks"],
                storm_stats["i_process_avg_ms"],
                storm_stats.get("quit_frames", "n/a"),
            )
        )
        sys.stderr.flush()

    if load_stats:
        summary_parts = ["cold_load=%.1fms" % load_stats[0]["total_ms"]]
        if len(load_stats) >= 2:
            summary_parts.append(
                "quickload=%.1fms(upload_cpu=%.1fms,upload_gpu=%.1fms,textures=%d)"
                % (
                    load_stats[1]["total_ms"],
                    load_stats[1]["upload_cpu_ms"],
                    load_stats[1]["upload_gpu_ms"],
                    load_stats[1]["textures_uploaded"],
                )
            )
        sys.stderr.write("xr-dev: qa [%s] %s\n" % (scenario, " ".join(summary_parts)))
        sys.stderr.flush()

    res = {
        "id": scenario,
        "pass": (len(failures) == 0 and saw_done and exit_code == 0 and not timed_out and orphans == 0),
        "exit_code": exit_code,
        "timed_out": timed_out,
        "orphans": orphans,
        "asserts_ok": asserts_ok,
        "failures": failures,
        "load_stats": load_stats,
        "log_tail": [l[:300] for l in lines[-25:]],
    }
    if storm_stats is not None:
        res["storm_stats"] = storm_stats
    if load_stats:
        res["cold_load_ms"] = load_stats[0]["total_ms"]
        if len(load_stats) >= 2:
            res["quickload_ms"] = load_stats[1]["total_ms"]
    return res


def run_shader_corpus():
    gamedata_real = os.path.realpath(os.path.join(QA_DIR, "gamedata"))
    shader_dir = os.path.join(gamedata_real, "shaders", "gpu")
    expected_min = int(CFG.get("expected_shader_files", 290))
    variants_exists = os.path.isfile(os.path.join(shader_dir, "variants.ltx"))
    file_count = 0
    if os.path.isdir(shader_dir):
        for _, _, files in os.walk(shader_dir):
            file_count += len(files)

    failures = []
    seen_fail = set()

    def add_failure(msg):
        if msg not in seen_fail:
            seen_fail.add(msg)
            failures.append(msg[:300])

    if not os.path.isdir(shader_dir):
        add_failure("missing_shader_corpus_dir")
    if not variants_exists:
        add_failure("missing_variants_ltx")
    if file_count < expected_min:
        add_failure("shader_corpus_count:%d<%d" % (file_count, expected_min))

    corpus_bin = CFG.get("corpus_bin", "")
    if corpus_bin.startswith("$HOME"):
        corpus_bin = os.environ.get("HOME", "") + corpus_bin[len("$HOME"):]
    else:
        corpus_bin = os.path.expandvars(corpus_bin)

    env = os.environ.copy()
    env["SDL_VIDEODRIVER"] = "offscreen"
    env["SDL_AUDIODRIVER"] = "dummy"
    env["SDL_MAC_BACKGROUND_APP"] = "1"
    env["CRASHREPORTER_DISABLE"] = "1"
    env["XR_SDL_GPU_VALIDATION"] = "1"

    repo_root = os.path.dirname(os.path.dirname(gamedata_real))
    corpus_cwd = repo_root if os.path.isdir(repo_root) else QA_DIR

    timed_out = False
    exit_code = -1
    orphans = 0
    proc = None
    out_path = os.path.join(LOGS, "shader_corpus_parity_test.stdout")
    lines = []
    corpus_argv, using_nctl = wrap_node_ctl([corpus_bin])
    sys.stderr.write("xr-dev: qa [shader_corpus] %s\n" % " ".join(corpus_argv))
    sys.stderr.flush()

    with open(out_path, "wb") as out:
        try:
            proc = subprocess.Popen(
                corpus_argv, cwd=corpus_cwd, stdin=child_stdin_for(using_nctl), stdout=out,
                stderr=subprocess.STDOUT, start_new_session=True, env=env
            )
            t0 = time.monotonic()
            while True:
                rc = proc.poll()
                if rc is not None:
                    exit_code = rc
                    break
                if time.monotonic() - t0 >= TIMEOUT:
                    timed_out = True
                    kill_group(proc)
                    exit_code = proc.returncode if proc.returncode is not None else -1
                    break
                time.sleep(0.1)
        except OSError as exc:
            add_failure("launch_failed: %s" % exc)
        finally:
            if proc is not None:
                orphans = cleanup_pgid(proc.pid)

    if os.path.isfile(out_path):
        with open(out_path, "rb") as fh:
            lines = fh.read().decode("utf-8", "replace").splitlines()

    if timed_out:
        add_failure("timed_out")
    elif exit_code != 0:
        add_failure("non_zero_exit:%s" % exit_code)
    if orphans > 0:
        add_failure("orphan_processes:%d" % orphans)

    for line in lines:
        for kind, pat in RE_ORACLE_ERRORS:
            if pat.search(line):
                add_failure("%s: %s" % (kind, line.strip()))

    return {
        "pass": (len(failures) == 0 and exit_code == 0 and not timed_out and orphans == 0 and variants_exists and file_count >= expected_min),
        "file_count": file_count,
        "expected_min": expected_min,
        "exit_code": exit_code,
        "timed_out": timed_out,
        "orphans": orphans,
        "failures": failures,
    }


def main():
    corpus = run_shader_corpus() if RENDERER == "renderer_sdl_gpu" else None
    results = [run_one(s) for s in CFG["scenarios"]]
    total_orphans = (corpus.get("orphans", 0) if corpus is not None else 0) + sum(
        r.get("orphans", 0) for r in results
    )
    sys.stderr.write("xr-dev: qa ORPHANS=%d\n" % total_orphans)
    sys.stderr.flush()
    corpus_ok = True if corpus is None else corpus["pass"]
    overall = corpus_ok and all(r["pass"] for r in results) and total_orphans == 0
    doc = {
        "preset": CFG["preset"],
        "renderer": RENDERER,
        "game_dir": CFG["game_dir"],
        "orphans": total_orphans,
        "overall_pass": overall,
        "scenarios": results,
    }
    if corpus is not None:
        doc["shader_corpus"] = corpus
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

    let mut corpus_ok = true;
    let mut evaluated_corpus: Option<Value> = None;
    if plan.renderer == "renderer_sdl_gpu" {
        if let Some(sc) = doc.get("shader_corpus").filter(|v| v.is_object()) {
            let exit_ok = sc.get("exit_code").and_then(|v| v.as_i64()) == Some(0);
            let not_timed_out = sc.get("timed_out").and_then(|v| v.as_bool()) == Some(false);
            let no_failures = sc
                .get("failures")
                .and_then(|v| v.as_array())
                .is_some_and(|a| a.is_empty());
            let count_ok = sc
                .get("file_count")
                .and_then(|v| v.as_u64())
                .is_some_and(|n| n >= EXPECTED_SHADER_CORPUS_FILES as u64);
            let no_orphans = sc.get("orphans").and_then(|v| v.as_u64()).unwrap_or(0) == 0;
            let remote_pass = sc.get("pass").and_then(|v| v.as_bool()) == Some(true);
            corpus_ok =
                exit_ok && not_timed_out && no_failures && count_ok && no_orphans && remote_pass;
            let mut entry = sc.clone();
            if let Some(obj) = entry.as_object_mut() {
                obj.insert("pass".into(), Value::Bool(corpus_ok));
            }
            evaluated_corpus = Some(entry);
        } else {
            corpus_ok = false;
            evaluated_corpus = Some(Value::Null);
        }
    } else if let Some(sc) = doc.get("shader_corpus") {
        evaluated_corpus = Some(sc.clone());
    }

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
        let no_orphans = item.get("orphans").and_then(|v| v.as_u64()).unwrap_or(0) == 0;
        let remote_pass = item.get("pass").and_then(|v| v.as_bool()) == Some(true);
        let storm_ok = match item.get("storm_stats") {
            Some(st) => {
                let ticks_ok = st.get("ticks").and_then(|v| v.as_u64()).unwrap_or(0) > 0;
                let events_ok = st.get("events").and_then(|v| v.as_u64()).unwrap_or(0) > 0;
                let hotplugs_ok = st.get("hotplugs").and_then(|v| v.as_u64()).unwrap_or(0) > 0;
                let failures_ok = st.get("failures").and_then(|v| v.as_u64()) == Some(0);
                let leaks_ok = st.get("queue_leaks").and_then(|v| v.as_u64()) == Some(0);
                let budget_ok = st
                    .get("i_process_avg_ms")
                    .and_then(|v| v.as_f64())
                    .is_some_and(|ms| ms < 2.0);
                let quit_ok = st
                    .get("quit_frames")
                    .and_then(|v| v.as_u64())
                    .is_none_or(|qf| qf <= 1);
                ticks_ok
                    && events_ok
                    && hotplugs_ok
                    && failures_ok
                    && leaks_ok
                    && budget_ok
                    && quit_ok
            }
            None => id != "soak_stability",
        };
        let scenario_pass =
            exit_ok && not_timed_out && no_failures && no_orphans && remote_pass && storm_ok;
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

    let doc_orphans_ok = doc.get("orphans").and_then(|v| v.as_u64()).unwrap_or(0) == 0;
    let overall_pass =
        corpus_ok && doc_orphans_ok && failed_ids.is_empty() && seen.len() == plan.scenarios.len();
    r.set("preset", plan.preset.as_str());
    r.set("renderer", plan.renderer.as_str());
    r.set("game_dir", plan.game_dir.as_str());
    r.set("overall_pass", overall_pass);
    if let Some(sc) = evaluated_corpus {
        r.set("shader_corpus", sc);
    }
    r.set("scenarios", Value::Array(evaluated_scenarios));

    if !overall_pass {
        let mut msgs = Vec::new();
        if !corpus_ok {
            msgs.push("shader_corpus".to_string());
        }
        if !doc_orphans_ok {
            msgs.push("orphans".to_string());
        }
        if !failed_ids.is_empty() {
            msgs.push(format!("scenarios: {}", failed_ids.join(", ")));
        }
        r.fail(EXIT_FAILURE, format!("QA failed: {}", msgs.join("; ")));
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

    fn populate_fake_shader_corpus(home: &std::path::Path, count: usize, with_variants: bool) {
        let gpu_dir = home.join(format!("openxray/{SHADER_CORPUS_DIR_REL}"));
        let _ = std::fs::remove_dir_all(&gpu_dir);
        std::fs::create_dir_all(&gpu_dir).unwrap();
        let mut remaining = count;
        if with_variants && remaining > 0 {
            std::fs::write(gpu_dir.join("variants.ltx"), "[variants]\n").unwrap();
            remaining -= 1;
        }
        for i in 0..remaining {
            std::fs::write(gpu_dir.join(format!("s_{i}.ps")), "// shader\n").unwrap();
        }
    }

    fn write_fake_corpus_bin(home: &std::path::Path, preset: &str, content: &str) {
        use std::os::unix::fs::PermissionsExt;
        let bin = home.join(format!(
            "build/openxray-{preset}/tests/render/shader_corpus_parity_test"
        ));
        std::fs::create_dir_all(bin.parent().unwrap()).unwrap();
        std::fs::write(&bin, content).unwrap();
        std::fs::set_permissions(&bin, std::fs::Permissions::from_mode(0o755)).unwrap();
    }

    #[test]
    fn validate_accepts_valid_plans_and_rejects_bad_inputs() {
        let p = validate(&default_args()).unwrap();
        assert_eq!(p.preset, "linux-asan-ubsan");
        assert_eq!(p.renderer, "renderer_sdl_gpu");
        assert_eq!(p.scenarios, SCENARIOS);
        assert_eq!(p.config_subdir(), "AsanUbsan");
        assert!(p.require_asan());
        assert!(p.require_ubsan());

        let null_p = validate(&HalQaArgs {
            renderer: "renderer_null".into(),
            ..default_args()
        })
        .unwrap();
        assert_eq!(null_p.renderer, "renderer_null");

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
                assert!(script.contains(&format!(
                    "CORPUS_BIN=\"$HOME/build/openxray-{preset}/tests/render/shader_corpus_parity_test\""
                )));
                assert!(script.contains("SDL_AUDIODRIVER"));
                assert!(script.contains("XR_SDL_GPU_VALIDATION"));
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
                assert!(!script.contains("rm -rf"));
                assert!(script.contains("/dev/shm"));
                assert!(script.contains("MemAvailable"));
                assert!(script.contains("/var/tmp"));
                assert!(script.contains("trap '_xr_cleanup_tmpdir' EXIT"));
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
                "linux-stl-debug-asan" => {
                    assert!(script.contains("if [ 1 = 1 ]; then"));
                    assert!(script.contains("StlDebugAsan/xr_3da"));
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
        let good_corpus = || {
            json!({
                "pass": true,
                "file_count": EXPECTED_SHADER_CORPUS_FILES,
                "expected_min": EXPECTED_SHADER_CORPUS_FILES,
                "exit_code": 0,
                "timed_out": false,
                "failures": []
            })
        };

        let mut r_ok = Report::new("hal qa");
        let good = json!({
            "preset": "linux-asan-ubsan",
            "renderer": "renderer_sdl_gpu",
            "game_dir": DEFAULT_QA_GAME_DIR,
            "overall_pass": true,
            "shader_corpus": good_corpus(),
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
        assert_eq!(r_ok.details["shader_corpus"]["pass"], true);

        // Tampered remote overall_pass:true with non-empty failure MUST fail locally.
        let mut r_bad = Report::new("hal qa");
        let bad = json!({
            "overall_pass": true,
            "shader_corpus": good_corpus(),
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

        // Tampered or missing shader_corpus MUST fail for renderer_sdl_gpu.
        for bad_corpus in [
            None,
            Some(json!({
                "pass": true, "file_count": 289, "expected_min": 290,
                "exit_code": 0, "timed_out": false, "failures": []
            })),
            Some(json!({
                "pass": true, "file_count": 290, "expected_min": 290,
                "exit_code": 1, "timed_out": false, "failures": []
            })),
            Some(json!({
                "pass": true, "file_count": 290, "expected_min": 290,
                "exit_code": 0, "timed_out": true, "failures": []
            })),
            Some(json!({
                "pass": true, "file_count": 290, "expected_min": 290,
                "exit_code": 0, "timed_out": false, "failures": ["non_zero_exit:1"]
            })),
        ] {
            let mut r_c = Report::new("hal qa");
            let mut doc = json!({
                "overall_pass": true,
                "scenarios": [
                    make_item("skadovsk_door", true, 0, vec![]),
                    make_item("npc_talk_trade", true, 0, vec![]),
                    make_item("weapon_fire_cdb", true, 0, vec![]),
                    make_item("save_load_cycle", true, 0, vec![]),
                    make_item("level_transitions", true, 0, vec![]),
                ]
            });
            if let Some(c) = bad_corpus {
                doc.as_object_mut()
                    .unwrap()
                    .insert("shader_corpus".into(), c);
            }
            evaluate_report(&mut r_c, &plan, &doc);
            assert!(!r_c.ok);
            assert_eq!(r_c.exit_code, EXIT_FAILURE);
            assert_eq!(r_c.details["overall_pass"], false);
        }

        // Explicit renderer_null does not require shader_corpus.
        let null_plan = validate(&HalQaArgs {
            renderer: "renderer_null".into(),
            scenario: "skadovsk_door".into(),
            ..default_args()
        })
        .unwrap();
        let mut r_null = Report::new("hal qa");
        evaluate_report(
            &mut r_null,
            &null_plan,
            &json!({
                "overall_pass": true,
                "scenarios": [make_item("skadovsk_door", true, 0, vec![])]
            }),
        );
        assert!(r_null.ok);

        // Standalone soak_stability requires storm_stats and passes when valid.
        let soak_plan = validate(&HalQaArgs {
            scenario: "soak_stability".into(),
            timeout: 1200,
            ..default_args()
        })
        .unwrap();
        let mut r_soak_missing = Report::new("hal qa");
        let soak_missing_doc = json!({
            "overall_pass": true,
            "shader_corpus": good_corpus(),
            "scenarios": [make_item("soak_stability", true, 0, vec![])]
        });
        evaluate_report(&mut r_soak_missing, &soak_plan, &soak_missing_doc);
        assert!(!r_soak_missing.ok);
        assert_eq!(r_soak_missing.exit_code, EXIT_FAILURE);
        assert_eq!(r_soak_missing.details["overall_pass"], false);

        let mut soak_item = make_item("soak_stability", true, 0, vec![]);
        soak_item["storm_stats"] = json!({
            "ticks": 1500,
            "events": 9000,
            "hotplugs": 60,
            "failures": 0,
            "queue_leaks": 0,
            "i_process_avg_ms": 0.25,
            "i_process_max_ms": 0.50,
            "quit_frames": 1
        });
        let mut r_soak = Report::new("hal qa");
        let soak_doc = json!({
            "overall_pass": true,
            "shader_corpus": good_corpus(),
            "scenarios": [soak_item]
        });
        evaluate_report(&mut r_soak, &soak_plan, &soak_doc);
        assert!(r_soak.ok);
        assert_eq!(r_soak.details["overall_pass"], true);

        // Missing scenario MUST fail even if present scenarios passed.
        let mut r_missing = Report::new("hal qa");
        let missing = json!({
            "overall_pass": true,
            "shader_corpus": good_corpus(),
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
        populate_fake_shader_corpus(&home, EXPECTED_SHADER_CORPUS_FILES, true);
        write_fake_corpus_bin(&home, "linux-asan-ubsan", "#!/bin/sh\nexit 0\n");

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
            &format!(
                "export PATH=\"{}:/usr/bin:/bin\" XR_DEV_NVIDIA_DEV_PATH=\"{}\"",
                fakebin.display(),
                base.join("no-nvidia").display()
            ),
        );

        // 1. Without __asan_init, Debug/xr_3da MUST exit EXIT_PREREQ (3).
        let out_no_asan = Command::new("sh")
            .args(["-c", &script])
            .env("HOME", &home)
            .env("ASAN_PRESENT", "0")
            .output()
            .unwrap();
        assert_eq!(out_no_asan.status.code(), Some(EXIT_PREREQ));

        // 2. With __asan_init and clean logs, all 5 scenarios + shader corpus pass.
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
        assert_eq!(r.details["shader_corpus"]["pass"], true);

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
        populate_fake_shader_corpus(&home, EXPECTED_SHADER_CORPUS_FILES, true);
        for p in ["linux-ubsan-opt", "linux-release", "linux-tsan"] {
            write_fake_corpus_bin(&home, p, "#!/bin/sh\nexit 0\n");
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
        populate_fake_shader_corpus(&home, EXPECTED_SHADER_CORPUS_FILES, true);
        write_fake_corpus_bin(
            &home,
            "linux-asan-ubsan",
            "#!/bin/sh\n\
             [ \"$SDL_VIDEODRIVER\" = offscreen ] || exit 21\n\
             [ \"$SDL_AUDIODRIVER\" = dummy ] || exit 22\n\
             [ \"$SDL_MAC_BACKGROUND_APP\" = 1 ] || exit 23\n\
             [ \"$XR_SDL_GPU_VALIDATION\" = 1 ] || exit 24\n\
             echo 'shader_corpus_parity_test: 290/290 ok'\n\
             exit 0\n",
        );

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
             [ \"$SDL_AUDIODRIVER\" = dummy ] || exit 13\n\
             [ \"$SDL_MAC_BACKGROUND_APP\" = 1 ] || exit 14\n\
             [ \"$XR_SDL_GPU_VALIDATION\" = 1 ] || exit 15\n\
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
            &format!(
                "export PATH=\"{}:/usr/bin:/bin\" XR_DEV_NVIDIA_DEV_PATH=\"{}\"",
                fakebin.display(),
                base.join("no-nvidia").display()
            ),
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
        assert_eq!(doc["shader_corpus"]["pass"], true);
        assert_eq!(doc["shader_corpus"]["file_count"], EXPECTED_SHADER_CORPUS_FILES);
        let mut r = Report::new("hal qa");
        evaluate_report(&mut r, &plan, &doc);
        assert!(r.ok);
        assert_eq!(r.details["shader_corpus"]["pass"], true);
        assert!(
            !home
                .join(".cache/xr-dev-qa/linux-asan-ubsan/ubsan_supp.txt")
                .exists()
        );

        // Legitimate SHADER_CENSUS / RM_Dump / validation=1 lines MUST pass.
        for ok_line in [
            "[GOLDEN] SHADER_CENSUS golden_05_ui_pda vs=stub_default ps=stub_default draw_calls=62",
            "* RM_Dump:        :   2: stub_default",
            "command line -platform linux -renderer renderer_sdl_gpu -nosplash -nointro -nosound -silent_error_mode",
            "= [sdl][gpu][info]: initialized driver='vulkan' (0 errors)",
            "= [sdl][gpu][info]: initialized driver='vulkan' device='llvmpipe' depth_fmt=56 claimed_window=0 validation=1",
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

        // Each shader-fallback / SDL_GPU / Vulkan validation error line MUST fail the oracle.
        for err_line in [
            "! shader fallback to stub_default",
            "CreateShader: x.ps is missing. Replacing it with stub_default.ps",
            "! CreateShader deffer_base_flat missing",
            "! [sdl][gpu][error]: validation layer error",
            "$ [sdl][gpu][critical]: device lost",
            "SDL_GPU error: CreateGraphicsPipeline failed",
            "SDL_GPU: failed to create pipeline",
            "SDL_GPU validation layer error",
            "Validation Error: [ VUID-VkGraphicsPipelineCreateInfo-layout-00756 ] Object 0: handle = 0x1",
            "VUID-vkCmdDraw-None-02699: descriptor set not bound",
            "Vulkan validation layer error: invalid image layout",
            "VK_ERROR_DEVICE_LOST in SDL_SubmitGPUCommandBuffer",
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
    fn qa_script_enforces_corpus_prereq_count_and_vulkan_oracle_in_level_transitions() {
        use std::os::unix::fs::PermissionsExt;

        let base: PathBuf =
            std::env::temp_dir().join(format!("xr-dev-qa-corpus-gate-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let home = base.join("home");
        let bin_dir = home.join("openxray/bin/fake_arch/Release");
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
        write_exe(&fakebin.join("nm"), "#!/bin/sh\necho ''\n");
        write_exe(
            &bin_dir.join("xr_3da"),
            "#!/bin/sh\n\
             echo '[QA] START level_transitions'\n\
             echo '[QA] ASSERT_OK level_transitions ok'\n\
             if [ -n \"$VULKAN_VUID_ERR\" ]; then\n\
               echo \"$VULKAN_VUID_ERR\"\n\
             fi\n\
             echo '[QA] DONE level_transitions'\n\
             exit 0\n",
        );

        let path_export = format!("export PATH=\"{}:/usr/bin:/bin\"", fakebin.display());
        let plan = validate(&HalQaArgs {
            preset: "linux-release".into(),
            renderer: "renderer_sdl_gpu".into(),
            scenario: "level_transitions".into(),
            ..default_args()
        })
        .unwrap();
        let script = qa_script(&plan, &path_export);

        // 1. Missing shader_corpus_parity_test MUST exit EXIT_PREREQ (3).
        populate_fake_shader_corpus(&home, EXPECTED_SHADER_CORPUS_FILES, true);
        let out_missing = Command::new("sh")
            .args(["-c", &script])
            .env("HOME", &home)
            .output()
            .unwrap();
        assert_eq!(out_missing.status.code(), Some(EXIT_PREREQ));
        assert!(
            String::from_utf8_lossy(&out_missing.stderr).contains("shader_corpus_parity_test")
        );

        // Explicit --renderer renderer_null succeeds without shader_corpus_parity_test.
        let null_plan = validate(&HalQaArgs {
            preset: "linux-release".into(),
            renderer: "renderer_null".into(),
            scenario: "level_transitions".into(),
            ..default_args()
        })
        .unwrap();
        let null_script = qa_script(&null_plan, &path_export);
        let out_null = Command::new("sh")
            .args(["-c", &null_script])
            .env("HOME", &home)
            .output()
            .unwrap();
        assert!(out_null.status.success());

        // 2. < 290 shader files fails overall_pass even when corpus binary exits 0.
        write_fake_corpus_bin(&home, "linux-release", "#!/bin/sh\nexit 0\n");
        populate_fake_shader_corpus(&home, EXPECTED_SHADER_CORPUS_FILES - 1, true);
        let out_short = Command::new("sh")
            .args(["-c", &script])
            .env("HOME", &home)
            .output()
            .unwrap();
        assert_eq!(out_short.status.code(), Some(1));
        let doc_short = parse_qa_json(&String::from_utf8_lossy(&out_short.stdout)).unwrap();
        assert_eq!(doc_short["overall_pass"], false);
        assert_eq!(doc_short["shader_corpus"]["pass"], false);
        assert_eq!(doc_short["shader_corpus"]["file_count"], 289);
        let mut r_short = Report::new("hal qa");
        evaluate_report(&mut r_short, &plan, &doc_short);
        assert!(!r_short.ok);

        // 3. Failing shader_corpus_parity_test fails overall_pass.
        populate_fake_shader_corpus(&home, EXPECTED_SHADER_CORPUS_FILES, true);
        write_fake_corpus_bin(
            &home,
            "linux-release",
            "#!/bin/sh\necho 'compile failed'\nexit 1\n",
        );
        let out_corpus_fail = Command::new("sh")
            .args(["-c", &script])
            .env("HOME", &home)
            .output()
            .unwrap();
        assert_eq!(out_corpus_fail.status.code(), Some(1));
        let doc_cf = parse_qa_json(&String::from_utf8_lossy(&out_corpus_fail.stdout)).unwrap();
        assert_eq!(doc_cf["overall_pass"], false);
        assert_eq!(doc_cf["shader_corpus"]["pass"], false);
        assert_eq!(doc_cf["shader_corpus"]["exit_code"], 1);
        let mut r_cf = Report::new("hal qa");
        evaluate_report(&mut r_cf, &plan, &doc_cf);
        assert!(!r_cf.ok);

        // 4. Passing corpus + VUID validation error in level_transitions fails the oracle.
        write_fake_corpus_bin(&home, "linux-release", "#!/bin/sh\nexit 0\n");
        let out_vuid = Command::new("sh")
            .args(["-c", &script])
            .env("HOME", &home)
            .env(
                "VULKAN_VUID_ERR",
                "Validation Error: [ VUID-VkImageViewCreateInfo-usage-02274 ] invalid view",
            )
            .output()
            .unwrap();
        assert_eq!(out_vuid.status.code(), Some(1));
        let doc_vuid = parse_qa_json(&String::from_utf8_lossy(&out_vuid.stdout)).unwrap();
        assert_eq!(doc_vuid["shader_corpus"]["pass"], true);
        assert_eq!(doc_vuid["scenarios"][0]["id"], "level_transitions");
        assert_eq!(doc_vuid["scenarios"][0]["pass"], false);
        let mut r_vuid = Report::new("hal qa");
        evaluate_report(&mut r_vuid, &plan, &doc_vuid);
        assert!(!r_vuid.ok);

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
        populate_fake_shader_corpus(&home, EXPECTED_SHADER_CORPUS_FILES, true);
        write_fake_corpus_bin(&home, "linux-release", "#!/bin/sh\nexit 0\n");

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
            &format!(
                "export PATH=\"{}:/usr/bin:/bin\" XR_DEV_NVIDIA_DEV_PATH=\"{}\"",
                fakebin.display(),
                base.join("no-nvidia").display()
            ),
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

    #[cfg(unix)]
    #[test]
    fn qa_script_parses_cold_and_quickload_load_stats() {
        use std::os::unix::fs::PermissionsExt;

        let base: PathBuf =
            std::env::temp_dir().join(format!("xr-dev-qa-loadstats-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let home = base.join("home");
        let bin_dir = home.join("openxray/bin/fake_arch/Release");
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
        write_exe(&fakebin.join("nm"), "#!/bin/sh\necho ''\n");
        write_exe(
            &bin_dir.join("xr_3da"),
            "#!/bin/sh\n\
             echo '[QA] START save_load_cycle'\n\
             echo '* [LOAD_STATS] vfs=12.0ms xsgc_read=5.0ms xsgc_compile=0.0ms(hits=10,misses=0) cdb=120.5ms spawn=450.2ms lua=30.0ms obj_prefetch=10.0ms models_prefetch=20.0ms upload_cpu=80.0ms upload_gpu=40.0ms(textures=120) load_draw=5.0ms(draws=4,skipped=1) total=4100.5ms'\n\
             echo '[QA] ASSERT_OK save_load_cycle saved qa_bot_test.scop rss_kb=512000'\n\
             echo '* [LOAD_STATS] vfs=0.0ms xsgc_read=0.0ms xsgc_compile=0.0ms(hits=0,misses=0) cdb=0.0ms spawn=310.4ms lua=12.0ms obj_prefetch=0.0ms models_prefetch=0.0ms upload_cpu=0.0ms upload_gpu=0.0ms(textures=0) load_draw=1.0ms(draws=2,skipped=0) total=850.2ms'\n\
             echo '[QA] ASSERT_OK save_load_cycle reloaded actor_alive=true pda_hint_preserved=true rss_kb=518000'\n\
             echo '[QA] DONE save_load_cycle'\n\
             exit 0\n",
        );

        let plan = validate(&HalQaArgs {
            preset: "linux-release".into(),
            renderer: "renderer_null".into(),
            scenario: "save_load_cycle".into(),
            ..default_args()
        })
        .unwrap();
        let script = qa_script(
            &plan,
            &format!(
                "export PATH=\"{}:/usr/bin:/bin\" XR_DEV_NVIDIA_DEV_PATH=\"{}\"",
                fakebin.display(),
                base.join("no-nvidia").display()
            ),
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
        let doc = parse_qa_json(&String::from_utf8_lossy(&out.stdout)).unwrap();
        let sc = &doc["scenarios"][0];
        assert_eq!(sc["cold_load_ms"], 4100.5);
        assert_eq!(sc["quickload_ms"], 850.2);
        assert_eq!(sc["load_stats"].as_array().unwrap().len(), 2);
        assert_eq!(sc["load_stats"][1]["textures_uploaded"], 0);
        let _ = std::fs::remove_dir_all(&base);
    }

    #[cfg(unix)]
    #[test]
    fn qa_script_exports_ephemeral_ram_tmpdir_and_cleans_up() {
        use std::os::unix::fs::PermissionsExt;

        let base: PathBuf =
            std::env::temp_dir().join(format!("xr-dev-qa-tmpdir-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let home = base.join("home");
        let shm = base.join("shm");
        let disk = base.join("disk");
        let meminfo = base.join("meminfo");
        let bin_dir = home.join("openxray/bin/fake_arch/Release");
        let game_dir = home.join("Games/STALKER-CoP");
        let gamedata = home.join("openxray/res/gamedata");
        let fakebin = base.join("fakebin");
        std::fs::create_dir_all(&shm).unwrap();
        std::fs::create_dir_all(&disk).unwrap();
        std::fs::create_dir_all(&bin_dir).unwrap();
        std::fs::create_dir_all(&gamedata).unwrap();
        std::fs::create_dir_all(&fakebin).unwrap();
        for link in GAME_LINKS {
            std::fs::create_dir_all(game_dir.join(link)).unwrap();
        }
        std::fs::write(&meminfo, "MemTotal: 16384000 kB\nMemAvailable: 5242880 kB\n").unwrap();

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
             printf '%s|%s|%s\\n' \"$TMPDIR\" \"$TMP\" \"$TEMP\" > \"$HOME/seen_tmpdir.txt\"\n\
             : > \"$TMPDIR/scratch.tmp\"\n\
             echo '[QA] START skadovsk_door'\n\
             echo '[QA] ASSERT_OK skadovsk_door ok'\n\
             echo '[QA] DONE skadovsk_door'\n\
             exit 0\n",
        );

        let plan = validate(&HalQaArgs {
            preset: "linux-release".into(),
            renderer: "renderer_null".into(),
            scenario: "skadovsk_door".into(),
            ..default_args()
        })
        .unwrap();
        let script = qa_script(
            &plan,
            &format!(
                "export PATH=\"{}:/usr/bin:/bin\" XR_DEV_NVIDIA_DEV_PATH=\"{}\"",
                fakebin.display(),
                base.join("no-nvidia").display()
            ),
        );
        let out = Command::new("sh")
            .args(["-c", &script])
            .env("HOME", &home)
            .env("XR_DEV_SHM_DIR", &shm)
            .env("XR_DEV_DISK_TMP_DIR", &disk)
            .env("XR_DEV_MEMINFO_PATH", &meminfo)
            .env_remove("NODE_CTL_DISABLE_RAM_TMPDIR")
            .output()
            .unwrap();
        assert!(
            out.status.success(),
            "stderr: {}",
            String::from_utf8_lossy(&out.stderr)
        );
        let seen = std::fs::read_to_string(home.join("seen_tmpdir.txt")).unwrap();
        let parts: Vec<&str> = seen.trim().split('|').collect();
        assert_eq!(parts.len(), 3);
        assert_eq!(parts[0], parts[1]);
        assert_eq!(parts[1], parts[2]);
        assert!(
            parts[0].starts_with(&format!("{}/node-ctl-", shm.display()))
                && parts[0].contains("/tmp-"),
            "got {seen}"
        );
        assert!(
            !std::path::Path::new(parts[0]).exists(),
            "ephemeral tmpdir should be cleaned up on exit: {}",
            parts[0]
        );
        let _ = std::fs::remove_dir_all(&base);
    }

    #[cfg(unix)]
    #[test]
    fn qa_script_wraps_xr_and_corpus_with_node_ctl_managed_stdin_and_enforces_orphans_zero() {
        use std::os::unix::fs::PermissionsExt;

        let base: PathBuf =
            std::env::temp_dir().join(format!("xr-dev-qa-nctl-orphans-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let home = base.join("home");
        let bin_dir = home.join("openxray/bin/fake_arch/StlDebugAsan");
        let game_dir = home.join("Games/STALKER-CoP");
        let gamedata = home.join("openxray/res/gamedata");
        let fakebin = base.join("fakebin");
        std::fs::create_dir_all(&bin_dir).unwrap();
        std::fs::create_dir_all(&gamedata).unwrap();
        std::fs::create_dir_all(&fakebin).unwrap();
        std::fs::create_dir_all(home.join(".local/bin")).unwrap();
        std::fs::create_dir_all(home.join(".local/state/node-ctl")).unwrap();
        for link in GAME_LINKS {
            std::fs::create_dir_all(game_dir.join(link)).unwrap();
        }
        populate_fake_shader_corpus(&home, EXPECTED_SHADER_CORPUS_FILES, true);
        write_fake_corpus_bin(
            &home,
            "linux-stl-debug-asan",
            "#!/bin/sh\n\
             [ \"$SDL_AUDIODRIVER\" = dummy ] || exit 31\n\
             [ \"$SDL_MAC_BACKGROUND_APP\" = 1 ] || exit 32\n\
             [ \"$CRASHREPORTER_DISABLE\" = 1 ] || exit 33\n\
             exit 0\n",
        );

        let write_exe = |path: &PathBuf, content: &str| {
            std::fs::write(path, content).unwrap();
            std::fs::set_permissions(path, std::fs::Permissions::from_mode(0o755)).unwrap();
        };
        write_exe(&fakebin.join("uname"), "#!/bin/sh\necho fake_arch\n");
        write_exe(&fakebin.join("ldd"), "#!/bin/sh\necho 'not dynamic'\n");
        write_exe(&fakebin.join("llvm-symbolizer"), "#!/bin/sh\nexit 0\n");
        write_exe(&fakebin.join("nm"), "#!/bin/sh\necho 'T __asan_init'\n");

        // Fake node-ctl verifies FIFO non-EOF stdin even when outer sh runs with Stdio::null().
        let fake_nctl = home.join(".local/bin/node-ctl");
        write_exe(
            &fake_nctl,
            "#!/bin/sh\n\
             python3 -c 'import os, select, stat; \
             st = os.fstat(0); \
             assert stat.S_ISFIFO(st.st_mode), \"node-ctl stdin must be FIFO\"; \
             p = select.poll(); p.register(0, select.POLLHUP); \
             ev = p.poll(20); \
             assert not any(r & select.POLLHUP for _, r in ev), f\"unexpected POLLHUP: {ev}\"' || exit 42\n\
             printf '%s\\n' \"$*\" >> \"$HOME/nctl_qa.calls\"\n\
             while [ \"$#\" -gt 0 ]; do\n\
               if [ \"$1\" = \"--\" ]; then shift; break; fi\n\
               shift\n\
             done\n\
             exec \"$@\"\n",
        );
        assert!(
            Command::new("mkfifo")
                .arg(home.join(".local/state/node-ctl/jobserver.fifo"))
                .status()
                .unwrap()
                .success()
        );

        // Fake xr_3da spawns a lingering background sleep in the same process group to verify
        // QA_PY reaps lingering child processes via os.killpg and enforces ORPHANS=0.
        write_exe(
            &bin_dir.join("xr_3da"),
            "#!/bin/sh\n\
             [ \"$SDL_AUDIODRIVER\" = dummy ] || exit 41\n\
             [ \"$SDL_MAC_BACKGROUND_APP\" = 1 ] || exit 42\n\
             [ \"$CRASHREPORTER_DISABLE\" = 1 ] || exit 43\n\
             sleep 30 </dev/null >/dev/null 2>&1 &\n\
             echo $! > \"$HOME/orphan.pid\"\n\
             echo '[QA] START skadovsk_door'\n\
             echo '[QA] ASSERT_OK skadovsk_door ok'\n\
             echo '[QA] DONE skadovsk_door'\n\
             exit 0\n",
        );

        let plan = validate(&HalQaArgs {
            preset: "linux-stl-debug-asan".into(),
            renderer: "renderer_sdl_gpu".into(),
            scenario: "skadovsk_door".into(),
            ..default_args()
        })
        .unwrap();
        assert_eq!(plan.config_subdir(), "StlDebugAsan");
        assert!(plan.require_asan());
        assert!(plan.require_ubsan());

        let script = qa_script(
            &plan,
            &format!(
                "export PATH=\"{}:/usr/bin:/bin\" XR_DEV_NVIDIA_DEV_PATH=\"{}\"",
                fakebin.display(),
                base.join("no-nvidia").display()
            ),
        );
        let out = Command::new("sh")
            .args(["-c", &script])
            .env("HOME", &home)
            .stdin(std::process::Stdio::null())
            .output()
            .unwrap();
        assert!(
            out.status.success(),
            "stdout:\n{}\nstderr:\n{}",
            String::from_utf8_lossy(&out.stdout),
            String::from_utf8_lossy(&out.stderr)
        );
        let stderr = String::from_utf8_lossy(&out.stderr);
        assert!(stderr.contains("ORPHANS=0"), "stderr: {stderr}");

        let calls = std::fs::read_to_string(home.join("nctl_qa.calls")).unwrap();
        let call_lines: Vec<&str> = calls.lines().collect();
        assert_eq!(call_lines.len(), 2, "expected corpus + xr_3da wrapped: {calls}");
        assert!(call_lines[0].contains("run hal9000") && call_lines[0].contains("shader_corpus_parity_test"));
        assert!(call_lines[1].contains("run hal9000") && call_lines[1].contains("xr_3da"));

        fn is_pid_terminated(pid: i32) -> bool {
            let alive = Command::new("kill")
                .args(["-0", &pid.to_string()])
                .stderr(std::process::Stdio::null())
                .status()
                .unwrap()
                .success();
            if !alive {
                return true;
            }
            // Under a PR_SET_CHILD_SUBREAPER parent (e.g. agent-exec, systemd --user),
            // a killed grandchild remains as a zombie ('Z') until reaped by the subreaper.
            match std::fs::read_to_string(format!("/proc/{pid}/stat")) {
                Ok(stat) => stat
                    .rfind(')')
                    .and_then(|rp| stat[rp + 1..].split_whitespace().next())
                    .is_some_and(|state| state == "Z" || state == "X"),
                Err(e) if e.kind() == std::io::ErrorKind::NotFound => true,
                Err(_) => false,
            }
        }

        let orphan_pid: i32 = std::fs::read_to_string(home.join("orphan.pid"))
            .unwrap()
            .trim()
            .parse()
            .unwrap();
        // Verify the lingering sleep grandchild in the process group was terminated.
        assert!(
            is_pid_terminated(orphan_pid),
            "orphan pid {orphan_pid} survived cleanup_pgid"
        );

        let doc = parse_qa_json(&String::from_utf8_lossy(&out.stdout)).unwrap();
        assert_eq!(doc["orphans"], 0);
        assert_eq!(doc["shader_corpus"]["orphans"], 0);
        assert_eq!(doc["scenarios"][0]["orphans"], 0);

        let mut r = Report::new("hal qa");
        evaluate_report(&mut r, &plan, &doc);
        assert!(r.ok);

        // Non-zero orphans in JSON report MUST fail evaluate_report.
        let mut bad_doc = doc.clone();
        bad_doc["orphans"] = json!(1);
        let mut r_bad = Report::new("hal qa");
        evaluate_report(&mut r_bad, &plan, &bad_doc);
        assert!(!r_bad.ok);
        assert_eq!(r_bad.exit_code, EXIT_FAILURE);

        let _ = std::fs::remove_dir_all(&base);
    }

    #[cfg(unix)]
    #[test]
    fn qa_script_parses_and_enforces_soak_storm_budgets() {
        use std::os::unix::fs::PermissionsExt;

        let base: PathBuf =
            std::env::temp_dir().join(format!("xr-dev-qa-storm-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let home = base.join("home");
        let bin_dir = home.join("openxray/bin/fake_arch/Release");
        let game_dir = home.join("Games/STALKER-CoP");
        let gamedata = home.join("openxray/res/gamedata");
        let fakebin = base.join("fakebin");
        std::fs::create_dir_all(&bin_dir).unwrap();
        std::fs::create_dir_all(&gamedata).unwrap();
        std::fs::create_dir_all(&fakebin).unwrap();
        for link in GAME_LINKS {
            std::fs::create_dir_all(game_dir.join(link)).unwrap();
        }
        populate_fake_shader_corpus(&home, EXPECTED_SHADER_CORPUS_FILES, true);
        write_fake_corpus_bin(&home, "linux-release", "#!/bin/sh\nexit 0\n");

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
             echo '[QA] START soak_stability'\n\
             if [ \"$STORM_MODE\" != \"missing\" ]; then\n\
               leaks=\"${STORM_LEAKS:-0}\"\n\
               avg_ms=\"${STORM_AVG_MS:-0.1250}\"\n\
               qframes=\"${STORM_QUIT_FRAMES:-0}\"\n\
               echo \"[QA] STORM_STATS soak_stability ticks=1500 events=9000 hotplugs=60 failures=0 queue_leaks=$leaks i_process_avg_ms=$avg_ms i_process_max_ms=0.4500\"\n\
               echo \"* [QA] STORM_QUIT quit_frames=$qframes\"\n\
             fi\n\
             echo '[QA] DONE soak_stability'\n\
             exit 0\n",
        );

        let plan = validate(&HalQaArgs {
            preset: "linux-release".into(),
            renderer: "renderer_sdl_gpu".into(),
            scenario: "soak_stability".into(),
            ..default_args()
        })
        .unwrap();
        let script = qa_script(
            &plan,
            &format!(
                "export PATH=\"{}:/usr/bin:/bin\" XR_DEV_NVIDIA_DEV_PATH=\"{}\"",
                fakebin.display(),
                base.join("no-nvidia").display()
            ),
        );

        // 1. Clean 500 Hz storm run passes and records parsed metrics.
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
        let doc_ok = parse_qa_json(&String::from_utf8_lossy(&out_ok.stdout)).unwrap();
        let st = &doc_ok["scenarios"][0]["storm_stats"];
        assert_eq!(st["ticks"], 1500);
        assert_eq!(st["events"], 9000);
        assert_eq!(st["hotplugs"], 60);
        assert_eq!(st["queue_leaks"], 0);
        assert_eq!(st["quit_frames"], 0);
        let mut r_ok = Report::new("hal qa");
        evaluate_report(&mut r_ok, &plan, &doc_ok);
        assert!(r_ok.ok);

        // 2. Missing STORM_STATS under renderer_sdl_gpu fails.
        let out_missing = Command::new("sh")
            .args(["-c", &script])
            .env("HOME", &home)
            .env("STORM_MODE", "missing")
            .output()
            .unwrap();
        assert_eq!(out_missing.status.code(), Some(1));

        // 3. Non-zero queue leak, >= 2.0 ms i_Process avg, and delayed quit fail both QA_PY & evaluate_report.
        for (env_k, env_v) in [
            ("STORM_LEAKS", "3"),
            ("STORM_AVG_MS", "2.1500"),
            ("STORM_QUIT_FRAMES", "2"),
        ] {
            let out_bad = Command::new("sh")
                .args(["-c", &script])
                .env("HOME", &home)
                .env(env_k, env_v)
                .output()
                .unwrap();
            assert_eq!(out_bad.status.code(), Some(1), "expected fail for {env_k}={env_v}");
            let doc_bad = parse_qa_json(&String::from_utf8_lossy(&out_bad.stdout)).unwrap();
            let mut r_bad = Report::new("hal qa");
            evaluate_report(&mut r_bad, &plan, &doc_bad);
            assert!(!r_bad.ok, "evaluate_report should fail for {env_k}={env_v}");
        }

        // 4. Tampered remote pass=true with queue_leaks=2 must still fail evaluate_report.
        let mut tampered = doc_ok.clone();
        tampered["overall_pass"] = json!(true);
        tampered["scenarios"][0]["pass"] = json!(true);
        tampered["scenarios"][0]["storm_stats"]["queue_leaks"] = json!(2);
        let mut r_tampered = Report::new("hal qa");
        evaluate_report(&mut r_tampered, &plan, &tampered);
        assert!(!r_tampered.ok);
        assert_eq!(r_tampered.exit_code, EXIT_FAILURE);

        let _ = std::fs::remove_dir_all(&base);
    }
}
