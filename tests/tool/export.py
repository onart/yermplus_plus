"""Game export integration test (spec-17 T8).

Drives the sample game tool (ouroboros_sample_<backend>.exe) headless with --export on a copy of tests/tool/sample_game
(firstStage set, a journal left by an earlier --batch save, a source file newer than its baked file):
  A  --export windows --backend <b>: result lines consolidate, pack, packSteps, build, assemble, swap, done (all ok), exit 0;
     export/windows-vulkan = Sample.exe + game.json {name, stage, backend, scripts} + .yrexport + assets/ (stages, prefab, no journal,
     scripts.yrpack with the interpreted unit mods);
     export/symbols/windows-vulkan = Sample.pdb + .yrexport; the project's journal is consolidated away (the exported stage has the
     edit); the stale source gives a "stale baked asset" line; no .tmp-* left behind; packSteps (default copy, stripShaders — spec-26):
     assets/props.yrpack (a SHADER + a BLOB) becomes a common pack (no SHADER, no marker) + props.shaders.<b>.yrpack (the SHADER only,
     marker = the backend's blob target), no other side pack
  B  the exported exe alone: --hidden --frames 3 --capture <png> -> exit 0, a PNG, "[host] stage" in its log, both props packs attached,
     the interpreted unit mods loaded from assets/scripts.yrpack (game.json "scripts" — spec-51 JR6d)
     (the exe itself is built with YERM_SHADER_STRIP — its shader arrays hold the backend's blobs only)
  B2 the exported exe in a visible window: PrintWindow of its client area shows the stage (the floor's bright pixels), not the
     clear colour alone — the host lays the stage view on the window with DrawList::addScreen (the capture of B reads the view only)
  C  export again (a stray file in the old folder is gone — the folder is replaced, the marker lets the tool clear it)
  D  a folder without the marker (--out to a folder holding windows-vulkan/keep.txt) -> fails at pack, keep.txt untouched
  E  failure leaves the last export as it was: packSteps [copy, amalgamate] -> packSteps failed "not implemented yet";
     packSteps [] -> "no copy step"; no first stage (firstStage removed, no --stage) -> consolidate failed; exe untouched
  F  placeholder targets: --export android / web -> exit 1, one "done" line, error not_implemented or tools_missing
  G  a hidden tool holding the project -> --export is refused (exit 1, error project_open); bad arguments -> exit 2
  H  a project with no code/ (app request E21: engine parts only) exports and its exe runs (--hidden --frames 3 -> 0); the same project
     exported again through MCP stage_operate op.export (E20): the call waits, returns every step ok and exportDir, writes the exe;
     op.export target android is refused. The project has "export".modules ["MIN2D"] (spec-61 Z2): the engine build reports no module on
     and the exe is smaller than Sample.exe (all modules)
Every tool and game process this script starts is stopped at the end. The first export builds the engine in Release
(build/export-vulkan in the project copy — minutes); the later ones reuse it.

  python tests/tool/export.py [--config Debug|Release] [--backend vulkan|d3d11|d3d12]

Holds the GPU test lock (tools/yr_gpulock, shared: behaviour test) for the whole run: re-runs itself under the lock. Exit code 0 = all good.
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
import struct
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


def window_bright_fraction(pid, wait=8.0):
    """PrintWindow (client area, full content) of the first visible top-level window of pid; the fraction of pixels whose RGB
    mean is over 160. None if no window showed up within wait seconds."""
    import ctypes
    from ctypes import wintypes
    user32, gdi32 = ctypes.windll.user32, ctypes.windll.gdi32
    found = []
    proc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

    def each(hwnd, _):
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user32.IsWindowVisible(hwnd):
            found.append(hwnd)
        return True
    end = time.time() + wait
    while not found and time.time() < end:
        user32.EnumWindows(proc(each), 0)
        if not found:
            time.sleep(0.2)
    if not found:
        return None
    time.sleep(2.0)   # a few frames on screen
    hwnd = found[0]
    rc = wintypes.RECT()
    user32.GetClientRect(hwnd, ctypes.byref(rc))
    w, h = rc.right - rc.left, rc.bottom - rc.top
    if w <= 0 or h <= 0:
        return None
    wdc = user32.GetDC(hwnd)
    mdc = gdi32.CreateCompatibleDC(wdc)
    bmp = gdi32.CreateCompatibleBitmap(wdc, w, h)
    gdi32.SelectObject(mdc, bmp)
    user32.PrintWindow(hwnd, mdc, 3)   # PW_CLIENTONLY | PW_RENDERFULLCONTENT
    info = struct.pack("<IiiHHIIiiII", 40, w, -h, 1, 32, 0, 0, 0, 0, 0, 0)
    buf = ctypes.create_string_buffer(w * h * 4)
    rows = gdi32.GetDIBits(mdc, bmp, 0, h, buf, info, 0)
    gdi32.DeleteObject(bmp)
    gdi32.DeleteDC(mdc)
    user32.ReleaseDC(hwnd, wdc)
    if rows != h:
        return None
    raw = buf.raw
    bright = 0
    for i in range(0, len(raw), 4 * 7):   # every 7th pixel
        if raw[i] + raw[i + 1] + raw[i + 2] > 480:
            bright += 1
    return bright / float(len(raw) // (4 * 7))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default="Debug")
    ap.add_argument("--backend", default="vulkan")
    ap.add_argument("--inner", action="store_true")
    ap.add_argument("--keep", action="store_true", help="keep the work folder (and its export build) for a look")
    args = ap.parse_args()
    build = "windows-release" if args.config.lower() == "release" else "windows-debug"
    exe = os.path.join(ROOT, "build", build, "bin", args.config, "ouroboros_sample_%s.exe" % args.backend)
    if not os.path.exists(exe):
        print("missing", exe)
        return 2
    if not args.inner:
        lock = os.path.join(ROOT, "build", "tools", "yr_gpulock", "bin", "yr_gpulock.exe")
        inner = [sys.executable, os.path.abspath(__file__), "--config", args.config, "--backend", args.backend, "--inner"] + (["--keep"] if args.keep else [])
        return subprocess.call([lock, "--lock-shared", "--"] + inner)

    env = dict(os.environ)
    env["VK_LOADER_LAYERS_DISABLE"] = "~implicit~"
    env["YR_TEST"] = "1"
    work = tempfile.mkdtemp(prefix="t8export_")
    settings = os.path.join(work, "settings.json")
    procs = []
    mcp_err = None
    b = args.backend

    def read(path):
        with open(path, "rb") as f:
            return f.read()

    def write_project(p, **fields):
        path = os.path.join(p, "project.yrproject")
        with open(path, "r", encoding="utf-8") as f:
            j = json.load(f)
        for k, v in fields.items():
            if v is None:
                j.pop(k, None)
            else:
                j[k] = v
        with open(path, "w", encoding="utf-8") as f:
            json.dump(j, f, indent=2)

    def run_export(p, extra=(), timeout=1800):
        t = time.time()
        r = subprocess.run([exe, "--project", p, "--settings", settings, "--export", "windows", "--backend", b] + list(extra),
                           capture_output=True, timeout=timeout, env=env)
        out = [json.loads(l) for l in r.stdout.decode("utf-8", "replace").splitlines() if l.strip()]
        print("  export %s: exit %d, %.0f s" % (" ".join(extra) or "-", r.returncode, time.time() - t), flush=True)
        return r.returncode, out, r.stderr.decode("utf-8", "replace")

    def steps(out):
        return [(o.get("op"), o.get("step"), o.get("result")) for o in out]

    # 팩 머리·항목 타입(yr_pack_format.h: 머리 40 B, 묶음 16 B, 영역 32 B, 항목 40 B — 타입이 앞 4 B)
    def pack_info(path):
        data = read(path)
        magic, version, size, nb, nr, ne, pb, targets, _ = struct.unpack_from("<IIQIIIIII", data, 0)
        at = 40 + nb * 16 + nr * 32
        types = [struct.unpack_from("<I", data, at + i * 40)[0] for i in range(ne)]
        return {"version": version, "targets": targets, "types": types}

    def leftovers(root):
        return [n for n in os.listdir(root) if n.startswith(".tmp-")] if os.path.isdir(root) else []

    try:
        p = os.path.join(work, "game")
        shutil.copytree(os.path.join(ROOT, "tests", "tool", "sample_game"), p)
        write_project(p, firstStage="stages/demo.yrstage")
        stage = os.path.join(p, "assets", "stages", "demo.yrstage")
        # 저널 하나(T6): 헤드리스 저장이 바탕 옆에 줄을 붙임
        req = os.path.join(work, "req.jsonl")
        with open(req, "w", encoding="utf-8") as f:
            f.write(json.dumps({"id": "c", "op": "command.apply", "args": {"commands": [{"cmd": "setKey", "node": "0000000000000a02", "after": "exportedsun"}]}}) + "\n")
            f.write(json.dumps({"id": "s", "op": "op.save"}) + "\n")
        r = subprocess.run([exe, "--project", p, "--settings", settings, "--batch", req, "--stage", "stages/demo.yrstage"], capture_output=True, timeout=180, env=env)
        check(r.returncode == 0 and os.path.exists(stage + ".journal"), "setup: journal written (exit %d)" % r.returncode)
        # 구운 것보다 새 원본(P5 ① — 장은 정리가 다시 쓰므로 따로 낱개 파일 하나)
        os.makedirs(os.path.join(p, "source", "textures"), exist_ok=True)
        os.makedirs(os.path.join(p, "assets", "textures"), exist_ok=True)
        src = os.path.join(p, "source", "textures", "wood.png")
        baked = os.path.join(p, "assets", "textures", "wood.ktx2")
        for path, text in ((src, "newer source"), (baked, "baked")):
            with open(path, "w") as f:
                f.write(text)
        now = time.time()
        os.utime(baked, (now - 3600, now - 3600))
        os.utime(src, (now, now))
        # 셰이더 든 팩 하나(spec-26): 견본 셰이더를 굽고(spirv·glsl·dxbc·dxil) BLOB 하나와 함께 assets/props.yrpack
        tools = os.path.join(ROOT, "build", "tools")
        yrsh = os.path.join(work, "props.vert.yrsh")
        r = subprocess.run([os.path.join(tools, "yr_shaderc", "bin", "yr_shaderc.exe"), os.path.join(ROOT, "tests", "unit", "shaderstrip", "strip.vert"),
                            "-o", yrsh, "--targets", "spirv,glsl,dxbc,dxil"], capture_output=True, timeout=120)
        with open(os.path.join(work, "props.txt"), "w") as f:
            f.write("props")
        with open(os.path.join(work, "props.list"), "w") as f:
            f.write("props zstd SHADER props/strip.vert props.vert.yrsh\nprops zstd BLOB props/note props.txt\n")
        r2 = subprocess.run([os.path.join(tools, "yr_pack", "bin", "yr_pack.exe"), os.path.join(work, "props.list"), "-o", os.path.join(p, "assets", "props.yrpack")],
                            capture_output=True, timeout=120)
        check(r.returncode == 0 and r2.returncode == 0, "setup: props pack baked (%d %d)" % (r.returncode, r2.returncode))

        # ---- A
        out_dir = os.path.join(p, "export", "windows-" + b)
        sym_dir = os.path.join(p, "export", "symbols", "windows-" + b)
        code, out, err = run_export(p)
        want = [("export", s, "ok") for s in ("consolidate", "pack", "packSteps", "build", "assemble", "swap", "done")]
        check(code == 0 and steps(out) == want, "A exit %d lines %s %s" % (code, steps(out), err[-1500:] if code else ""))
        check(os.path.isfile(os.path.join(out_dir, "Sample.exe")), "A Sample.exe")
        game = json.loads(read(os.path.join(out_dir, "game.json")).decode("utf-8")) if os.path.isfile(os.path.join(out_dir, "game.json")) else {}
        check(game == {"name": "Sample", "stage": "stages/demo.yrstage", "backend": b, "scripts": ["mods"]}, "A game.json %s" % game)
        check(os.path.isfile(os.path.join(out_dir, ".yrexport")) and os.path.isfile(os.path.join(sym_dir, ".yrexport")), "A markers")
        check(os.path.isfile(os.path.join(sym_dir, "Sample.pdb")) and not os.path.exists(os.path.join(out_dir, "Sample.pdb")), "A PDB under symbols only")
        names = sorted(os.listdir(out_dir)) if os.path.isdir(out_dir) else []
        check(names == [".yrexport", "Sample.exe", "assets", "game.json"], "A folder shape %s" % names)
        exported = os.path.join(out_dir, "assets", "stages", "demo.yrstage")
        check(os.path.isfile(exported) and os.path.isfile(os.path.join(out_dir, "assets", "stages", "prefabs", "pillar.yrstage")), "A stages copied")
        check(not any(f.endswith(".journal") for _, _, fs in os.walk(out_dir) for f in fs), "A no journal exported")
        check(not os.path.exists(stage + ".journal"), "A the project's journal consolidated away")
        check(os.path.isfile(exported) and b"exportedsun" in read(exported) and read(exported) == read(stage), "A exported stage has the journaled edit")
        check("stale baked asset: textures/wood.ktx2 older than textures/wood.png" in err, "A stale line")
        check(os.path.isfile(os.path.join(out_dir, "assets", "textures", "wood.ktx2")), "A loose baked file copied")
        check(not os.path.exists(os.path.join(out_dir, "source")) and not os.path.exists(os.path.join(out_dir, "code")), "A no source/ or code/")
        check(leftovers(os.path.join(p, "export")) == [], "A no temp folder left")
        target_bit = {"vulkan": 1 << 0, "d3d11": 1 << 3, "d3d12": 1 << 4}[b]
        common = os.path.join(out_dir, "assets", "props.yrpack")
        side = os.path.join(out_dir, "assets", "props.shaders.%s.yrpack" % b)
        ci = pack_info(common) if os.path.isfile(common) else {}
        si = pack_info(side) if os.path.isfile(side) else {}
        check(ci.get("version") == 3 and ci.get("targets") == 0 and 0 not in ci.get("types", [0]) and ci.get("types") == [5], "A common pack %s" % ci)
        check(si.get("targets") == target_bit and si.get("types") == [0], "A side pack %s" % si)
        packs = sorted(f for f in os.listdir(os.path.join(out_dir, "assets")) if f.endswith(".yrpack")) if os.path.isdir(out_dir) else []
        check(packs == ["props.shaders.%s.yrpack" % b, "props.yrpack", "scripts.yrpack"], "A packs %s" % packs)
        si2 = pack_info(os.path.join(out_dir, "assets", "scripts.yrpack")) if os.path.isfile(os.path.join(out_dir, "assets", "scripts.yrpack")) else {}
        check(si2.get("types") == [20], "A interpreted unit pack (one SCRIPT, spec-51 JR6d) %s" % si2)
        check(pack_info(os.path.join(p, "assets", "props.yrpack")).get("types") == [0, 5], "A the project's pack untouched")

        # ---- B
        if os.path.isfile(os.path.join(out_dir, "Sample.exe")):
            png = os.path.join(work, "first.png")
            g = subprocess.Popen([os.path.join(out_dir, "Sample.exe"), "--hidden", "--frames", "3", "--capture", png],
                                 stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
            procs.append(g)
            try:
                log = g.communicate(timeout=120)[0].decode("utf-8", "replace")
            except subprocess.TimeoutExpired:
                g.kill()
                log = g.communicate()[0].decode("utf-8", "replace")
            check(g.returncode == 0, "B exported exe exit %s %s" % (g.returncode, log[-800:]))
            check(os.path.isfile(png) and read(png)[:8] == b"\x89PNG\r\n\x1a\n", "B first frame PNG")
            check("[host] stage stages/demo.yrstage" in log and "[host] frames 3 done" in log, "B host log %s" % log[-400:])
            check("[host] export Sample" in log, "B exported form (game.json)")
            check("[host] script units 1 of 1" in log and "unknown part" not in log, "B interpreted unit mods loaded from scripts.yrpack %s" % log[-600:])
            check("props.yrpack" in log and ("props.shaders.%s.yrpack" % b) in log and "pack attach failed" not in log, "B props packs attached %s" % log[-600:])

            # ---- B2: the window itself (not the view texture)
            g = subprocess.Popen([os.path.join(out_dir, "Sample.exe")], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env)
            procs.append(g)
            try:
                frac = window_bright_fraction(g.pid)
            finally:
                g.kill()
                g.wait(timeout=30)
            print("  B2 window bright fraction %s" % (("%.3f" % frac) if frac is not None else "-"), flush=True)
            check(frac is not None and frac > 0.2, "B2 window shows the stage (bright fraction %s)" % frac)

        # ---- C
        with open(os.path.join(out_dir, "stray.txt"), "w") as f:
            f.write("x")
        code, out, err = run_export(p)
        check(code == 0 and steps(out) == want, "C re-export exit %d %s" % (code, steps(out)))
        check(not os.path.exists(os.path.join(out_dir, "stray.txt")) and os.path.isfile(os.path.join(out_dir, "Sample.exe")), "C folder replaced")

        # ---- D
        foreign = os.path.join(work, "foreign")
        os.makedirs(os.path.join(foreign, "windows-" + b))
        keep = os.path.join(foreign, "windows-" + b, "keep.txt")
        with open(keep, "w") as f:
            f.write("mine")
        code, out, err = run_export(p, ["--out", foreign])
        check(code == 1 and out and out[-1]["step"] == "done" and out[-1]["result"] == "failed" and ("export", "pack", "failed") in steps(out),
              "D no marker -> pack failed %s" % steps(out))
        check(os.listdir(os.path.join(foreign, "windows-" + b)) == ["keep.txt"] and read(keep) == b"mine", "D foreign folder untouched")
        check(leftovers(foreign) == [], "D no temp folder left")

        # ---- E
        exe_out = os.path.join(out_dir, "Sample.exe")
        before = (os.path.getmtime(exe_out), read(os.path.join(out_dir, ".yrexport")))
        write_project(p, export={"packSteps": ["copy", "amalgamate"]})
        code, out, err = run_export(p)
        check(code == 1 and ("export", "packSteps", "failed") in steps(out) and any(o.get("detail") == "Pack step not implemented yet: amalgamate" for o in out),
              "E amalgamate -> not implemented %s" % out[-2:])
        write_project(p, export={"packSteps": []})
        code, out, err = run_export(p)
        check(code == 1 and any("no copy step" in o.get("detail", "") for o in out), "E no copy step %s" % out[-1:])
        write_project(p, export=None, firstStage=None)
        code, out, err = run_export(p)
        check(code == 1 and steps(out) == [("export", "consolidate", "failed"), ("export", "done", "failed")] and "no first stage" in out[-1].get("detail", ""),
              "E no first stage %s" % out)
        check((os.path.getmtime(exe_out), read(os.path.join(out_dir, ".yrexport"))) == before, "E last export untouched")
        check(leftovers(os.path.join(p, "export")) == [], "E no temp folder left")
        write_project(p, firstStage="stages/demo.yrstage")

        # ---- F
        for target in ("android", "web"):
            r = subprocess.run([exe, "--project", p, "--settings", settings, "--export", target], capture_output=True, timeout=60, env=env)
            lines = [json.loads(l) for l in r.stdout.decode("utf-8", "replace").splitlines() if l.strip()]
            check(r.returncode == 1 and len(lines) == 1 and lines[0]["step"] == "done" and lines[0]["result"] == "failed"
                  and lines[0].get("error") in ("not_implemented", "tools_missing") and "not implemented yet: " + target in lines[0]["detail"],
                  "F %s placeholder %s" % (target, lines))

        # ---- G
        gui = subprocess.Popen([exe, p, "--settings", settings, "--hidden"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env)
        procs.append(gui)
        up = False
        deadline = time.time() + 90
        att = os.path.join(work, "att.jsonl")
        with open(att, "w", encoding="utf-8") as f:
            f.write(json.dumps({"id": 1, "op": "query.status"}) + "\n")
        while time.time() < deadline and gui.poll() is None:
            r = subprocess.run([exe, "--project", p, "--attach", "--batch", att], capture_output=True, timeout=60, env=env)
            if r.returncode == 0:
                up = True
                break
            time.sleep(0.5)
        check(up, "G hidden tool came up")
        if up:
            code, out, err = run_export(p, timeout=120)
            check(code == 1 and out and out[-1].get("error") == "project_open" and "export from its Export window" in out[-1].get("detail", ""),
                  "G refused while the tool holds the project %s" % out)
        gui.terminate()
        try:
            gui.wait(timeout=30)
        except subprocess.TimeoutExpired:
            gui.kill()
        for bad in (["--export", "linux"], ["--export", "windows", "--backend", "gl9"], ["--backend", "vulkan"], ["--export", "windows", "--batch", req]):
            r = subprocess.run([exe, "--project", p, "--settings", settings] + bad, capture_output=True, timeout=60, env=env)
            check(r.returncode == 2, "G bad arguments %s -> exit %d" % (bad, r.returncode))

        # ---- H: 코드 없는 프로젝트(앱 요청 E21 — code/ 없음, 엔진 기본 부품만)를 CLI 로, 다시 MCP op.export(E20)로
        bare = os.path.join(work, "bare")
        os.makedirs(os.path.join(bare, "assets", "stages"))
        with open(os.path.join(bare, "project.yrproject"), "w", encoding="utf-8") as f:
            json.dump({"version": 1, "name": "Bare", "assets": "assets", "source": "source", "code": "code", "build": "static",
                       "firstStage": "stages/bare.yrstage", "export": {"modules": ["MIN2D"]}}, f, indent=2)
        with open(os.path.join(bare, "assets", "stages", "bare.yrstage"), "w", encoding="utf-8") as f:
            json.dump({"stage": 1, "nodes": [{"key": "ground", "parts": [{"type": "Transform", "position": [0, 0, 0]},
                                                                       {"type": "RenderItem", "mesh": "yr:plane 4 4"}]}]}, f, indent=2)
        bare_exe = os.path.join(bare, "export", "windows-" + b, "Bare.exe")
        code, out, err = run_export(bare)
        check(code == 0 and steps(out) == want, "H code-less export exit %d lines %s %s" % (code, steps(out), err[-1500:] if code else ""))
        check(os.path.isfile(bare_exe), "H Bare.exe")
        listed = [l.split("yerm modules:", 1)[1].strip() for l in err.splitlines() if "yerm modules:" in l]
        check(listed == [""] and " modules MIN2D" in err, "H export.modules MIN2D reaches the engine build (all six modules off) %s" % listed)
        if os.path.isfile(bare_exe):
            print("  Bare.exe (MIN2D) %d bytes, Sample.exe (all modules) %d bytes" % (os.path.getsize(bare_exe), os.path.getsize(exe_out)), flush=True)
            check(os.path.getsize(bare_exe) < os.path.getsize(exe_out), "H MIN2D exe is smaller")
        if os.path.isfile(bare_exe):
            g = subprocess.run([bare_exe, "--hidden", "--frames", "3"], capture_output=True, timeout=120, env=env)
            check(g.returncode == 0, "H exported code-less exe exit %d" % g.returncode)
            os.remove(bare_exe)
        # stderr 는 파일로(빌드 로그가 파이프를 채우면 툴이 쓰다 멈추고 답이 안 옴)
        mcp_err = open(os.path.join(work, "mcp_err.log"), "wb")
        m = subprocess.Popen([exe, "--mcp", "--project", bare, "--settings", settings], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                             stderr=mcp_err, env=env)
        procs.append(m)
        def mcp(n, method, params):
            m.stdin.write((json.dumps({"jsonrpc": "2.0", "id": n, "method": method, "params": params}) + "\n").encode("utf-8"))
            m.stdin.flush()
            line = m.stdout.readline()
            return json.loads(line) if line else None
        mcp(1, "initialize", {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t8", "version": "1"}})
        r = mcp(2, "tools/list", {})
        ops = [t for t in r["result"]["tools"] if t["name"] == "stage_operate"][0]["inputSchema"]["properties"]["op"]["enum"] if r else []
        check("op.export" in ops, "H stage_operate lists op.export")
        t = time.time()
        r = mcp(3, "tools/call", {"name": "stage_operate", "arguments": {"op": "op.export", "args": {"target": "windows", "backend": b}}})
        print("  mcp op.export: %.0f s" % (time.time() - t), flush=True)
        res = json.loads(r["result"]["content"][0]["text"]) if r and not r["result"]["isError"] else {}
        check(res.get("result") == "ok" and [(x["step"], x["result"]) for x in res.get("steps", [])] == [(w[1], w[2]) for w in want]
              and os.path.normcase(os.path.normpath(res.get("exportDir", ""))) == os.path.normcase(os.path.join(bare, "export")),
              "H mcp op.export result %s" % (r["result"]["content"][0]["text"][:600] if r else None))
        check(os.path.isfile(bare_exe), "H mcp op.export wrote Bare.exe")
        r = mcp(4, "tools/call", {"name": "stage_operate", "arguments": {"op": "op.export", "args": {"target": "android"}}})
        check(r and r["result"]["isError"] and "not supported" in r["result"]["content"][0]["text"], "H mcp op.export android refused")
        m.stdin.close()
        try:
            check(m.wait(timeout=60) == 0, "H mcp exit")
        except subprocess.TimeoutExpired:
            check(False, "H mcp exit (timeout)")
    finally:
        for q in procs:
            if q.poll() is None:
                q.kill()
                q.wait(timeout=30)
        if mcp_err:
            mcp_err.close()
        if args.keep:
            print("kept", work)
        else:
            shutil.rmtree(work, ignore_errors=True)
    print("export: %d checks, %d failed" % (CHECKS[0], len(FAILS)), flush=True)
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
