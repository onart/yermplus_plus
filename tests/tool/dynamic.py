"""Tool dynamic form integration test (spec-17 T5).

Needs both builds of the tool for each backend:
  static : build/windows-<cfg>/bin/<Cfg>/ouroboros_sample_<b>.exe        (cmake --build build/windows-debug --target ouroboros_sample_<b>)
  dynamic: build/windows-dynamic-<cfg>/bin/<Cfg>/ouroboros_<b>.exe, yerm_host_<b>.exe, yerm_engine_<b>.dll, yerm_engine.cmake
           (cmake --preset windows-dynamic-debug, then cmake --build build/windows-dynamic-debug --target ouroboros_<b> yerm_host_<b>)
and Visual Studio (vswhere) for the game builds. On copies of tests/tool/sample_game (one kept static, one set to "build": "dynamic"):
  1. the game DLL is built the way the tool's Build does (vswhere -> vcvars64 -> VS CMake/Ninja, -DYERM_ENGINE_DIR=<tool folder>)
  2. capture: the dynamic tool (game DLL loaded at project open) and the static game tool draw the stage layout and the stagepick
     layout; the pictures are the same except the top bar (project path, "(dynamic)"/"(static)" label); stagepick picks pillarL
  3. --batch: the same requests (tree, parts, setField, node) give the same result lines on both
  4. a hidden dynamic tool: the test edits the game code (Spin gets a field "boost"), presses Build (F7, posted to the window) ->
     the tool builds, swaps the DLL and reopens the stage: query.parts lists the new field, the node values are kept
  5. Run (F5) starts yerm_host_<b> as the tool's child; Stop (Shift+F5) ends it and removes its DLL copy folder
  6. a syntax error in the game code -> Build -> notice "Build failed (see log)", the old DLL stays loaded
  7. a tool with settings "visualStudio" pointing nowhere -> Build -> notice "Visual Studio not found (...)"
  8. the host alone: --frames 30 --hidden -> exit 0, "[host] stage ... nodes 12", "[host] frames 30 done", the interpreted unit mods
     loaded from its folder ("[host] script units 1 of 1" — spec-51 JR6d)
  9. after the tools stop: no pipe, no host process; the next tool start sweeps the DLL copy folders of ended processes

  python tests/tool/dynamic.py [--config Debug|Release] [--backend vulkan|d3d11|d3d12 | --all]

Holds the GPU test lock (tools/yr_gpulock, shared: behaviour test) for the whole run. Exit code 0 = all good.
"""

import argparse
import ctypes
import ctypes.wintypes as wt
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
FAILS = []
CHECKS = [0]


def check(ok, what):
    CHECKS[0] += 1
    if not ok:
        FAILS.append(what)
        print("FAIL", what, flush=True)


def find_vs():
    vswhere = os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"), "Microsoft Visual Studio", "Installer", "vswhere.exe")
    r = subprocess.run([vswhere, "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                        "-property", "installationPath", "-utf8"], capture_output=True, timeout=60)
    return r.stdout.decode("utf-8").strip().splitlines()[0]


def build_game(vs, code, build, engine_dir, backend, config, project):
    """The tool's Build line (tool/ouroboros/yr_tool_game.cpp): project = the project file (-DYERM_PROJECT_FILE — baked scripts, spec-37)."""
    cm = os.path.join(vs, "Common7", "IDE", "CommonExtensions", "Microsoft", "CMake")
    cmake, ninja = os.path.join(cm, "CMake", "bin", "cmake.exe"), os.path.join(cm, "Ninja", "ninja.exe")
    vcvars = os.path.join(vs, "VC", "Auxiliary", "Build", "vcvars64.bat")
    line = ('"%s" >nul && "%s" -S "%s" -B "%s" -G Ninja "-DCMAKE_MAKE_PROGRAM=%s" -DCMAKE_BUILD_TYPE=%s "-DYERM_ENGINE_DIR=%s" -DYERM_BACKENDS=%s'
            ' "-DYERM_PROJECT_FILE=%s" && "%s" --build "%s"'
            % (vcvars, cmake, code, build, ninja, config, engine_dir.replace("\\", "/"), backend, project.replace("\\", "/"), cmake, build))
    r = subprocess.run('cmd /d /s /c "%s"' % line, capture_output=True, timeout=600, shell=False)
    if r.returncode != 0:
        print(r.stdout.decode("utf-8", "replace")[-2000:])
    return r.returncode == 0


# ---- posting keys to the hidden tool window (the tool reads the keyboard through GLFW's window procedure) ----
user32 = ctypes.WinDLL("user32", use_last_error=True)
WNDENUMPROC = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
user32.EnumWindows.argtypes = [WNDENUMPROC, wt.LPARAM]
user32.GetWindowThreadProcessId.argtypes = [wt.HWND, ctypes.POINTER(wt.DWORD)]
user32.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
WM_KEYDOWN, WM_KEYUP = 0x0100, 0x0101
VK = {"F5": (0x74, 0x3F), "F7": (0x76, 0x41), "SHIFT": (0x10, 0x2A)}


def window_of(pid):
    found = []

    def cb(hwnd, _):
        p = wt.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(p))
        if p.value == pid:
            found.append(hwnd)
        return True
    user32.EnumWindows(WNDENUMPROC(cb), 0)
    return found


def post_key(pid, keys):
    """keys: list like ["F7"] or ["SHIFT", "F5"] (held in order, released in reverse)."""
    for hwnd in window_of(pid):
        for k in keys:
            vk, sc = VK[k]
            user32.PostMessageW(hwnd, WM_KEYDOWN, vk, 1 | (sc << 16))
        time.sleep(0.15)
        for k in reversed(keys):
            vk, sc = VK[k]
            user32.PostMessageW(hwnd, WM_KEYUP, vk, 1 | (sc << 16) | (1 << 30) | (1 << 31))


def children(pid):
    r = subprocess.run(["powershell", "-NoProfile", "-Command",
                        "Get-CimInstance Win32_Process -Filter \"ParentProcessId=%d\" | ForEach-Object { \"$($_.ProcessId) $($_.Name)\" }" % pid],
                       capture_output=True, timeout=60)
    out = []
    for l in r.stdout.decode("utf-8", "replace").splitlines():
        parts = l.strip().split(" ", 1)
        if len(parts) == 2:
            out.append((int(parts[0]), parts[1]))
    return out


def temp_root():
    return os.path.join(tempfile.gettempdir(), "ouroboros")


def cmp_images(cmp, a, b, top_bar_bottom):
    """yr_imgcmp with every differing pixel listed; ok if all of them are in the top bar (y < top_bar_bottom)."""
    r = subprocess.run([cmp, a, b, "--show", "1000000"], capture_output=True, timeout=120)
    text = r.stdout.decode("utf-8", "replace") + r.stderr.decode("utf-8", "replace")
    if r.returncode == 0:
        return True, 0, 0
    ys = [int(m.group(2)) for m in re.finditer(r"\((\d+),\s*(\d+)\)", text)]
    outside = [y for y in ys if y >= top_bar_bottom]
    return len(ys) > 0 and not outside, len(ys), len(outside)


def run_backend(static_exe, dyn_dir, backend, config, lock_cmp, vs):
    env = dict(os.environ)
    env["VK_LOADER_LAYERS_DISABLE"] = "~implicit~"
    env["YR_TEST"] = "1"   # debug alerts: log and go on (no dialog)
    tool = os.path.join(dyn_dir, "ouroboros_%s.exe" % backend)
    host = os.path.join(dyn_dir, "yerm_host_%s.exe" % backend)
    work = tempfile.mkdtemp(prefix="t5dyn_")
    sg_static = os.path.join(work, "sg_static")
    sg_dyn = os.path.join(work, "sg_dyn")
    shutil.copytree(os.path.join(ROOT, "tests", "tool", "sample_game"), sg_static)
    shutil.copytree(os.path.join(ROOT, "tests", "tool", "sample_game"), sg_dyn)
    pf = os.path.join(sg_dyn, "project.yrproject")
    proj = json.load(open(pf, encoding="utf-8"))
    proj["build"] = "dynamic"
    json.dump(proj, open(pf, "w", encoding="utf-8"), indent=2)
    game_build = os.path.join(sg_dyn, "build", "game_%s_%s" % (backend, config.lower()))
    layouts = os.path.join(ROOT, "tests", "tool", "layouts")
    shots = os.path.join(work, "shots")
    os.makedirs(shots)
    procs = []
    tag = "[%s] " % backend
    cmp = lock_cmp

    def attach(lines, timeout=60):
        path = os.path.join(work, "att.jsonl")
        with open(path, "w", encoding="utf-8") as f:
            f.write("\n".join(json.dumps(l) for l in lines) + "\n")
        r = subprocess.run([tool, "--project", sg_dyn, "--attach", "--batch", path], capture_output=True, timeout=timeout, env=env)
        out = [json.loads(l) for l in r.stdout.decode("utf-8", "replace").splitlines() if l.strip()]
        return r.returncode, out

    def status():
        code, out = attach([{"id": 1, "op": "query.status"}])
        return out[0]["result"] if code == 0 and out else None

    def parts():
        code, out = attach([{"id": 1, "op": "query.parts"}])
        return out[0]["result"]["parts"] if code == 0 and out and out[0]["ok"] else None

    def wait_build(before_at, timeout=300):
        deadline = time.time() + timeout
        while time.time() < deadline:
            st = status() or {}
            b = (st.get("game") or {}).get("build")
            if b and b.get("at") != before_at and b.get("result") != "running":
                return st
            time.sleep(0.5)
        return None

    def start_gui(settings):
        gui = subprocess.Popen([tool, sg_dyn, "--settings", settings, "--stage", "stages/demo.yrstage", "--hidden", "--size", "1280x720"],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env)
        procs.append(gui)
        deadline = time.time() + 90
        while time.time() < deadline and gui.poll() is None:
            st = status()
            if st and st.get("stage") == "stages/demo.yrstage":
                time.sleep(1.0)
                return gui
            time.sleep(0.5)
        return None

    def stop_gui(gui):
        gui.terminate()
        try:
            gui.wait(timeout=30)
        except subprocess.TimeoutExpired:
            gui.kill()

    try:
        # ---- 1 game DLL (the tool's Build command line) ----
        ok = build_game(vs, os.path.join(sg_dyn, "code"), game_build, dyn_dir, backend, config, os.path.join(sg_dyn, "project.yrproject"))
        check(ok and os.path.isfile(os.path.join(game_build, "yerm_game_%s.txt" % backend)), tag + "game dll built")
        if not ok:
            return
        # ---- 2 capture: dynamic vs static ----
        for lay, extra in (("stage", ["--select", "satellite"]), ("stagepick", ["--pick", "507,73"])):
            outs = {}
            game_parts = {}
            for kind, exe, proj_dir in (("static", static_exe, sg_static), ("dynamic", tool, sg_dyn)):
                out = os.path.join(shots, "%s_%s" % (lay, kind))
                r = subprocess.run([exe, proj_dir, "--stage", "stages/demo.yrstage"] + extra + ["--settings", os.path.join(layouts, lay + ".json"),
                                    "--size", "1280x720", "--capture", out], capture_output=True, timeout=300, env=env)
                log = (r.stdout + r.stderr).decode("utf-8", "replace")
                check(r.returncode == 0, tag + "%s capture %s exit %d" % (kind, lay, r.returncode))
                if lay == "stagepick":
                    check("[tool] pick 507 73 -> pillarL" in log, tag + "%s stagepick picks pillarL" % kind)
                # game part count: the dynamic tool registers the same parts (C++ and baked scripts) as the static game tool
                # (the dynamic tool logs the line once before the game DLL loads — 0 game parts — and again after; the last one counts)
                counts = re.findall(r"stage parts: built-in \d+ game (\d+)", log)
                game_parts[kind] = counts[-1] if counts else None
                if kind == "dynamic":
                    check("[tool] game dll loaded" in log and game_parts["dynamic"] is not None and game_parts["dynamic"] == game_parts["static"] and int(game_parts["static"]) >= 3,
                          tag + "dynamic tool loaded the game dll (game parts %s, static %s, logged %s)" % (game_parts["dynamic"], game_parts["static"], ",".join(counts)))
                outs[kind] = out + ".yrimg"
            same, n, outside = cmp_images(cmp, outs["static"], outs["dynamic"], 62)
            check(same, tag + "%s: dynamic == static outside the top bar (%d px differ, %d outside)" % (lay, n, outside))
        # ---- 3 --batch: same result lines ----
        sp = "0000000000000a03"
        reqs = [{"id": 1, "op": "query.tree"}, {"id": 2, "op": "query.parts"},
                {"id": 3, "op": "command.apply", "args": {"commands": [{"cmd": "setField", "node": sp, "part": "Spin", "field": "speed", "after": 4.25}]}},
                {"id": 4, "op": "query.node", "args": {"id": sp}}]
        req = os.path.join(work, "req.jsonl")
        with open(req, "w", encoding="utf-8") as f:
            f.write("\n".join(json.dumps(l) for l in reqs) + "\n")
        res = {}
        for kind, exe, proj_dir in (("static", static_exe, sg_static), ("dynamic", tool, sg_dyn)):
            r = subprocess.run([exe, "--project", proj_dir, "--stage", "stages/demo.yrstage", "--batch", req], capture_output=True, timeout=300, env=env)
            check(r.returncode == 0, tag + "%s batch exit %d" % (kind, r.returncode))
            res[kind] = [l for l in r.stdout.decode("utf-8", "replace").splitlines() if l.strip()]
        check(len(res["static"]) == 4 and res["static"] == res["dynamic"], tag + "batch lines equal (%s)" % (
            [i for i, (a, b) in enumerate(zip(res["static"], res["dynamic"])) if a != b]))

        # ---- 4 hidden dynamic tool: edit the game code, Build (F7) -> swap ----
        settings = os.path.join(work, "settings.json")
        gui = start_gui(settings)
        check(gui is not None, tag + "hidden tool came up")
        if gui is None:
            return
        st = status() or {}
        check((st.get("game") or {}).get("loaded") is True and (st.get("game") or {}).get("abi") == 2, tag + "status.game loaded: %s" % st.get("game"))
        attach([{"id": 1, "op": "command.apply", "args": {"commands": [{"cmd": "setField", "node": sp, "part": "Spin", "field": "speed", "after": 3.5}]}},
                {"id": 2, "op": "op.save"}])
        src = os.path.join(sg_dyn, "code", "sample_parts.cpp")
        text = open(src, encoding="utf-8").read()
        text2 = text.replace("float speed = 1.0f;", "float speed = 1.0f;\n        float boost = 2.0f;").replace(
            'StageRegistry::field<&Spin::axis>("axis"),', 'StageRegistry::field<&Spin::axis>("axis"),\n            StageRegistry::field<&Spin::boost>("boost"),')
        check(text2 != text, tag + "game code edited")
        open(src, "w", encoding="utf-8").write(text2)
        before = ((status() or {}).get("game") or {}).get("build")
        post_key(gui.pid, ["F7"])
        st = wait_build(before.get("at") if before else None)
        b = ((st or {}).get("game") or {}).get("build") or {}
        check(b.get("result") == "ok", tag + "build ok: %s" % b)
        time.sleep(1.5)
        ps = parts() or []
        spin = [p for p in ps if p["type"] == "Spin"]
        names = [f.get("name") for f in spin[0]["fields"]] if spin else []
        check("boost" in names, tag + "reloaded Spin has boost: %s" % names)
        code, out = attach([{"id": 1, "op": "query.node", "args": {"id": sp}}])
        node = json.dumps(out[0]["result"]) if out else ""
        check('"speed"' in node and "3.5" in node, tag + "node value kept after the swap")
        st = status() or {}
        check(st.get("stage") == "stages/demo.yrstage" and (st.get("game") or {}).get("loaded") is True, tag + "stage reopened, dll loaded")

        # ---- 5 Run (F5) / Stop (Shift+F5) ----
        post_key(gui.pid, ["F5"])
        hosts = []
        deadline = time.time() + 60
        while time.time() < deadline and not hosts:
            hosts = [c for c in children(gui.pid) if c[1].lower().startswith("yerm_host_")]
            time.sleep(0.5)
        check(len(hosts) == 1, tag + "Run started the host: %s" % hosts)
        time.sleep(3.0)
        post_key(gui.pid, ["SHIFT", "F5"])
        deadline = time.time() + 30
        gone = False
        while time.time() < deadline and not gone:
            gone = not [c for c in children(gui.pid) if c[1].lower().startswith("yerm_host_")]
            time.sleep(0.5)
        check(gone, tag + "Stop ended the host")
        if hosts:
            time.sleep(0.5)
            folder = os.path.join(temp_root(), str(hosts[0][0]))
            check(not os.path.exists(folder), tag + "host dll copy folder removed")
            if os.path.exists(folder):
                code, out = attach([{"id": 1, "op": "query.log", "args": {"lines": 20}}])
                for l in (out[0]["result"]["lines"] if out else []):
                    print("   log:", l["text"][-200:])

        # ---- 6 build failure ----
        open(src, "w", encoding="utf-8").write(text2 + "\nthis is not c++;\n")
        before = ((status() or {}).get("game") or {}).get("build")
        post_key(gui.pid, ["F7"])
        st = wait_build(before.get("at") if before else None) or {}
        check(((st.get("game") or {}).get("build") or {}).get("result") == "failed", tag + "broken code: build failed")
        check(st.get("notice") == "Build failed (see log)", tag + "notice: %s" % st.get("notice"))
        check((st.get("game") or {}).get("loaded") is True, tag + "old dll still loaded")
        stop_gui(gui)
        code, _ = attach([{"id": 1, "op": "query.status"}])
        check(code == 3, tag + "pipe gone after the tool stopped (%s)" % code)

        # ---- 7 no Visual Studio ----
        bad = os.path.join(work, "bad_settings.json")
        json.dump({"visualStudio": os.path.join(work, "no_vs")}, open(bad, "w", encoding="utf-8"))
        gui = start_gui(bad)
        check(gui is not None, tag + "second hidden tool came up")
        if gui is not None:
            before = ((status() or {}).get("game") or {}).get("build")
            post_key(gui.pid, ["F7"])
            st = wait_build(before.get("at") if before else None, timeout=60) or {}
            check(((st.get("game") or {}).get("build") or {}).get("result") == "no_vs", tag + "build no_vs: %s" % (st.get("game") or {}).get("build"))
            check(st.get("notice") == "Visual Studio not found (set visualStudio in the tool settings)", tag + "notice: %s" % st.get("notice"))
            stop_gui(gui)

        # ---- 8 the host alone ----
        open(src, "w", encoding="utf-8").write(text)
        dll = open(os.path.join(game_build, "yerm_game_%s.txt" % backend), encoding="utf-8").read().strip()
        r = subprocess.run([host, sg_dyn, "--stage", "stages/demo.yrstage", "--game", dll, "--frames", "30", "--hidden"], capture_output=True, timeout=120, env=env)
        log = (r.stdout + r.stderr).decode("utf-8", "replace")
        check(r.returncode == 0, tag + "host exit %d" % r.returncode)
        check("[host] stage stages/demo.yrstage nodes 12" in log and "[host] frames 30 done" in log, tag + "host log")
        check("[host] script units 1 of 1" in log and "unknown part" not in log, tag + "host loaded the interpreted unit mods")
        check("[host] game dll loaded" in log, tag + "host loaded the game dll")

        # ---- 9 sweep: the next start removes the copy folders of ended processes ----
        r = subprocess.run([tool, "--project", sg_dyn, "--stage", "stages/demo.yrstage", "--batch", req], capture_output=True, timeout=300, env=env)
        left = [d for d in os.listdir(temp_root()) if d.isdigit()] if os.path.isdir(temp_root()) else []
        alive = []
        for d in left:
            h = ctypes.windll.kernel32.OpenProcess(0x00100000, False, int(d))
            if h:
                ctypes.windll.kernel32.CloseHandle(h)
                alive.append(d)
        check(r.returncode == 0, tag + "batch after the runs exit %d: %s" % (r.returncode, r.stdout.decode("utf-8", "replace")[-600:]))
        check(not [d for d in left if d not in alive], tag + "copy folders left only for live processes: %s (alive %s)" % (left, alive))
    finally:
        for p in procs:
            if p.poll() is None:
                p.kill()
                p.wait(timeout=30)
        keep = os.environ.get("YR_DYN_KEEP")
        if keep:
            shutil.copytree(shots, os.path.join(keep, backend), dirs_exist_ok=True)
        shutil.rmtree(work, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default="Debug")
    ap.add_argument("--backend", default="vulkan")
    ap.add_argument("--all", action="store_true")
    ap.add_argument("--inner", action="store_true")
    args = ap.parse_args()
    if not args.inner:
        lock = os.path.join(ROOT, "build", "tools", "yr_gpulock", "bin", "yr_gpulock.exe")
        cmd = [lock, "--lock-shared", "--", sys.executable, os.path.abspath(__file__), "--config", args.config, "--backend", args.backend, "--inner"]
        if args.all:
            cmd.append("--all")
        return subprocess.call(cmd)
    rel = args.config.lower() == "release"
    static_dir = os.path.join(ROOT, "build", "windows-release" if rel else "windows-debug", "bin", args.config)
    dyn_dir = os.path.join(ROOT, "build", "windows-dynamic-release" if rel else "windows-dynamic-debug", "bin", args.config)
    cmp = os.path.join(ROOT, "build", "tools", "yr_imgcmp", "bin", "yr_imgcmp.exe")
    vs = find_vs()
    for backend in (["vulkan", "d3d11", "d3d12"] if args.all else [args.backend]):
        static_exe = os.path.join(static_dir, "ouroboros_sample_%s.exe" % backend)
        need = [static_exe, os.path.join(dyn_dir, "ouroboros_%s.exe" % backend), os.path.join(dyn_dir, "yerm_host_%s.exe" % backend), cmp]
        missing = [p for p in need if not os.path.exists(p)]
        if missing:
            check(False, "missing %s" % missing)
            continue
        run_backend(static_exe, dyn_dir, backend, args.config, cmp, vs)
    print("dynamic: %d checks, %d failed" % (CHECKS[0], len(FAILS)), flush=True)
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
