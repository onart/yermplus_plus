"""Tool hot reload integration test (spec-17 T4).

On a copy of tests/tool/sample_game with a pack (assets/packs/t4.yrpack) holding a texture, a material that uses it and a mesh
(baked outputs of tests/gpu/models/mesh_sample.gltf in the build tree, packed by yr_pack), and a stage node drawing them:
  1. a hidden normal tool (--hidden) opens the stage; capture A (--attach op.capture)
  2. the pack is baked again with another texture and another mesh under the same paths (yr_pack: tmp -> rename)
     -> the tool's watcher reattaches the pack and reloads; wait for query.status reload.swapped; capture B
  3. reference: a headless --batch run on the new pack captures C; B must equal C (yr_imgcmp-like compare in python,
     tolerance 1 per channel) and differ from A
  4. a broken pack (tmp -> rename): the reload fails, capture D equals B (old content kept), the notice says "Reload failed"
  5. op.reload with nothing changed swaps nothing
  6. interpreted unit mods (spec-51 "JR left-overs" 2): the tool registered its part Pulse (the pulser node shows it with its fields);
     a new field in code/mods/pulse.yrs (tmp -> rename) -> the tool reloads the unit (notice "Script unit mods reloaded"), the node keeps
     Pulse with the old field values and the new field at its initial value; a broken pulse.yrs -> notice "reload failed", Pulse stays
The tool process is stopped at the end (its pipe must be gone).

  python tests/tool/hot_reload.py [--config Debug|Release] [--backend vulkan|d3d11|d3d12 | --all]

Holds the GPU test lock (tools/yr_gpulock, shared: behaviour test) for the whole run. Exit code 0 = all good.
"""

import argparse
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
FAILS = []
CHECKS = [0]


def check(ok, what):
    CHECKS[0] += 1
    if not ok:
        FAILS.append(what)
        print("FAIL", what, flush=True)


def read_png(path):
    """RGBA8 / RGB8 non-interlaced PNG -> (w, h, bytes RGBA)."""
    data = open(path, "rb").read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    pos, idat, w, h, ctype = 8, b"", 0, 0, 0
    while pos < len(data):
        n, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        if kind == b"IHDR":
            w, h, depth, ctype = struct.unpack(">IIBB", body[:10])
            assert depth == 8 and ctype in (2, 6)
        elif kind == b"IDAT":
            idat += body
        pos += 12 + n
    raw = zlib.decompress(idat)
    bpp = 4 if ctype == 6 else 3
    stride = w * bpp
    out = bytearray(h * w * 4)
    prev = bytearray(stride)
    i = 0
    for y in range(h):
        f = raw[i]
        line = bytearray(raw[i + 1:i + 1 + stride])
        i += 1 + stride
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + b) & 255
            elif f == 3:
                line[x] = (line[x] + ((a + b) >> 1)) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        for x in range(w):
            o = (y * w + x) * 4
            out[o:o + 3] = line[x * bpp:x * bpp + 3]
            out[o + 3] = line[x * bpp + 3] if bpp == 4 else 255
        prev = line
    return w, h, bytes(out)


def differ(a, b, tol):
    """count of pixels whose channel difference is over tol"""
    if a[0] != b[0] or a[1] != b[1]:
        return a[0] * a[1] + 1
    n = 0
    pa, pb = a[2], b[2]
    for k in range(0, len(pa), 4):
        if abs(pa[k] - pb[k]) > tol or abs(pa[k + 1] - pb[k + 1]) > tol or abs(pa[k + 2] - pb[k + 2]) > tol:
            n += 1
    return n


def run_backend(exe, pack_tool, baked, backend):
    env = dict(os.environ)
    env["VK_LOADER_LAYERS_DISABLE"] = "~implicit~"
    env["YR_TEST"] = "1"   # debug alerts: log and go on (no dialog)
    work = tempfile.mkdtemp(prefix="t4hot_")
    project = os.path.join(work, "sample_game")
    shutil.copytree(os.path.join(ROOT, "tests", "tool", "sample_game"), project)
    settings = os.path.join(work, "settings.json")
    packs = os.path.join(project, "assets", "packs")
    os.makedirs(packs)
    src = os.path.join(work, "src")
    os.makedirs(src)
    procs = []

    def bake(texture, mesh, out_name="t4.yrpack"):
        # a list per version; the files keep their virtual paths, the bytes change
        for d in ("textures", "materials", "meshes"):
            os.makedirs(os.path.join(src, d), exist_ok=True)
        shutil.copy(os.path.join(baked, "textures", texture), os.path.join(src, "textures", "0_srgb.ktx2"))
        for t in ("1_srgb.ktx2", "2_linear.ktx2"):
            shutil.copy(os.path.join(baked, "textures", t), os.path.join(src, "textures", t))
        shutil.copy(os.path.join(baked, "materials", "0_quadrants.yrmat"), os.path.join(src, "materials", "0_quadrants.yrmat"))
        shutil.copy(os.path.join(baked, "meshes", mesh), os.path.join(src, "meshes", "0_board.yrmesh"))
        lst = os.path.join(src, "t4.lst")
        with open(lst, "w", encoding="utf-8") as f:
            f.write("t4 none TEXTURE m/f/textures/0_srgb textures/0_srgb.ktx2\n")
            f.write("t4 none TEXTURE m/f/textures/1_srgb textures/1_srgb.ktx2\n")
            f.write("t4 none TEXTURE m/f/textures/2_linear textures/2_linear.ktx2\n")
            f.write("t4 zstd MATERIAL m/f/materials/0_quadrants materials/0_quadrants.yrmat\n")
            f.write("t4 zstd MESH m/f/meshes/0_board meshes/0_board.yrmesh\n")
        r = subprocess.run([pack_tool, lst, "-o", os.path.join(packs, out_name), "--root", src], capture_output=True, timeout=120)
        return r.returncode == 0

    def attach(lines, timeout=60):
        path = os.path.join(work, "att.jsonl")
        with open(path, "w", encoding="utf-8") as f:
            f.write("\n".join(json.dumps(l) for l in lines) + "\n")
        r = subprocess.run([exe, "--project", project, "--attach", "--batch", path], capture_output=True, timeout=timeout, env=env)
        out = [json.loads(l) for l in r.stdout.decode("utf-8", "replace").splitlines() if l.strip()]
        return r.returncode, out

    def status():
        code, out = attach([{"id": 1, "op": "query.status"}])
        return out[0]["result"] if code == 0 and out else None

    def capture(name):
        path = os.path.join(project, "shots", name)
        code, out = attach([{"id": 1, "op": "op.capture", "args": {"path": "shots/" + name}}])
        return read_png(path) if code == 0 and out and out[0]["ok"] else None

    def wait_reload(before_at, want_failed=False, timeout=30):
        deadline = time.time() + timeout
        while time.time() < deadline:
            st = status()
            rl = st and st.get("reload")
            if rl and rl.get("at") != before_at and ((len(rl.get("failed", [])) > 0) == want_failed):
                return rl
            time.sleep(0.2)
        return None

    tag = "[%s] " % backend
    try:
        check(bake("0_srgb.ktx2", "0_board.yrmesh"), tag + "bake v1")
        stage = os.path.join(project, "assets", "stages", "demo.yrstage")
        doc = json.load(open(stage, encoding="utf-8"))
        doc["nodes"].append({"key": "board", "id": "0000000000000b01",
                             "parts": [{"type": "Transform", "position": [0, 1.2, 1.5], "scale": [1.5, 1.5, 1.5]},
                                       {"type": "RenderItem", "mesh": "m/f/meshes/0_board", "material": "m/f/materials/0_quadrants"}]})
        json.dump(doc, open(stage, "w", encoding="utf-8"), indent=2)

        # baseline: a headless run on v1 (the hidden tool's first picture must be the same)
        req0 = os.path.join(work, "ref0.jsonl")
        with open(req0, "w", encoding="utf-8") as f:
            f.write(json.dumps({"id": 1, "op": "op.capture", "args": {"path": "shots/a0.png"}}) + "\n")
        r0 = subprocess.run([exe, "--project", project, "--settings", settings, "--stage", "stages/demo.yrstage", "--batch", req0, "--size", "1280x720"],
                            capture_output=True, timeout=180, env=env)
        a0 = read_png(os.path.join(project, "shots", "a0.png")) if r0.returncode == 0 else None
        check(a0 is not None, tag + "headless capture on v1")
        gui = subprocess.Popen([exe, project, "--settings", settings, "--stage", "stages/demo.yrstage", "--hidden", "--size", "1280x720"],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env)
        procs.append(gui)
        up = False
        deadline = time.time() + 90
        while time.time() < deadline and gui.poll() is None:
            st = status()
            if st and st.get("stage") == "stages/demo.yrstage":
                up = True
                break
            time.sleep(0.5)
        check(up, tag + "tool came up")
        if not up:
            return
        time.sleep(1.0)
        a = capture("a.png")
        check(a is not None, tag + "capture A")
        check(a is not None and a0 is not None and differ(a, a0, 1) == 0, tag + "hidden tool == headless on v1 (%s px differ)" % (differ(a, a0, 1) if a and a0 else "-"))
        before = (status() or {}).get("reload")
        before_at = before.get("at") if before else None
        # 2. bake again (another texture, another mesh under the same paths)
        check(bake("1_srgb.ktx2", "5_sphere.yrmesh"), tag + "bake v2")
        rl = wait_reload(before_at)
        check(rl is not None and rl.get("swapped", 0) >= 2 and "m/f/meshes/0_board" in rl.get("assets", []) and "m/f/materials/0_quadrants" in rl.get("assets", []),
              tag + "watcher reloaded (mesh, the material using the texture): %s" % rl)
        if os.environ.get("YR_HOT_DEBUG"):
            code, out = attach([{"id": 1, "op": "query.node", "args": {"path": "board"}}])
            print("   board:", json.dumps(out[0] if out else code)[:600])
            code, out = attach([{"id": 1, "op": "query.log", "args": {"lines": 80}}])
            for l in (out[0]["result"]["lines"] if out else []):
                if "[tool]" in l["text"] or "pack" in l["text"].lower():
                    print("   log:", l["text"][-200:])
        time.sleep(0.5)
        b = capture("b.png")
        check(a is not None and b is not None and differ(a, b, 1) > 100, tag + "the picture changed (%s px)" % (differ(a, b, 1) if a and b else "-"))
        if os.environ.get("YR_HOT_DEBUG"):
            code, out = attach([{"id": 1, "op": "op.open", "args": {"path": "stages/demo.yrstage", "discard": True}}])
            time.sleep(0.5)
            e = capture("e.png")
            print("   reopen:", out[0]["ok"] if out else code, "e vs b", differ(e, b, 1) if e and b else "-")
        # 3. reference: a fresh headless run on the new pack
        req = os.path.join(work, "ref.jsonl")
        with open(req, "w", encoding="utf-8") as f:
            f.write(json.dumps({"id": 1, "op": "op.capture", "args": {"path": "shots/c.png"}}) + "\n")
        r = subprocess.run([exe, "--project", project, "--settings", settings, "--stage", "stages/demo.yrstage", "--batch", req, "--size", "1280x720"],
                           capture_output=True, timeout=180, env=env)
        c = read_png(os.path.join(project, "shots", "c.png")) if r.returncode == 0 else None
        if os.environ.get("YR_HOT_DEBUG") and c:
            e2 = read_png(os.path.join(project, "shots", "e.png"))
            print("   e vs c", differ(e2, c, 1))
        check(c is not None and b is not None and differ(b, c, 1) == 0, tag + "reloaded == fresh (%s px differ)" % (differ(b, c, 1) if b and c else "-"))
        # 4. a broken pack: the old content stays
        at = rl.get("at") if rl else None
        tmp = os.path.join(packs, "t4.yrpack.tmp")
        with open(tmp, "wb") as f:
            f.write(b"YRPK" + b"\0" * 60)
        os.replace(tmp, os.path.join(packs, "t4.yrpack"))
        rf = wait_reload(at, want_failed=True)
        check(rf is not None and len(rf.get("failed", [])) >= 1, tag + "broken pack reported: %s" % rf)
        time.sleep(0.5)
        d = capture("d.png")
        check(d is not None and b is not None and differ(b, d, 1) == 0, tag + "old content kept after a broken pack")
        st = status() or {}
        check("Reload failed" in st.get("notice", ""), tag + "notice: %s" % st.get("notice"))
        # 5. op.reload with nothing changed (restore v2 first)
        check(bake("1_srgb.ktx2", "5_sphere.yrmesh"), tag + "bake v2 again")
        time.sleep(1.0)
        code, out = attach([{"id": 1, "op": "op.reload"}])
        check(code == 0 and out and out[0]["ok"] and len(out[0]["result"]["swapped"]) == 0, tag + "op.reload with no change: %s" % (out[0] if out else code))
        # 6. interpreted unit: registered, reloaded on a .yrs change, the old version kept on a compile error
        def pulse():
            code, out = attach([{"id": 1, "op": "query.node", "args": {"path": "pulser"}}])
            if code != 0 or not out or not out[0].get("ok"):
                return None
            for part in out[0]["result"]["parts"]:
                if part["type"] == "Pulse":
                    return {f["name"]: f["value"] for f in part["fields"]}
            return None

        def wait_notice(text, timeout=30):
            deadline = time.time() + timeout
            while time.time() < deadline:
                st = status() or {}
                if text in st.get("notice", ""):
                    return True
                time.sleep(0.2)
            return False

        def write_script(text):
            path = os.path.join(project, "code", "mods", "pulse.yrs")
            with open(path + ".tmp", "w", encoding="utf-8") as f:
                f.write(text)
            os.replace(path + ".tmp", path)

        p0 = pulse()
        check(p0 is not None and abs(p0.get("rate", 0) - 1.5) < 1e-6 and "extra" not in p0, tag + "editor registered the interpreted part Pulse: %s" % p0)
        original = open(os.path.join(project, "code", "mods", "pulse.yrs"), encoding="utf-8").read()
        write_script(original.replace("float depth = 0.35;", "float depth = 0.35;\n    float extra = 7;", 1))
        check(wait_notice("Script unit mods reloaded"), tag + "script unit reloaded on a .yrs change: %s" % (status() or {}).get("notice"))
        p1 = pulse()
        check(p1 is not None and abs(p1.get("rate", 0) - 1.5) < 1e-6 and abs(p1.get("extra", 0) - 7) < 1e-6, tag + "fields after the reload: %s" % p1)
        write_script(original.replace("part Pulse {", "part Pulse { broken", 1))
        check(wait_notice("Script unit mods reload failed"), tag + "broken script reported: %s" % (status() or {}).get("notice"))
        p2 = pulse()
        check(p2 is not None and abs(p2.get("extra", 0) - 7) < 1e-6, tag + "old version kept after a broken script: %s" % p2)
        gui.terminate()
        try:
            gui.wait(timeout=30)
        except subprocess.TimeoutExpired:
            gui.kill()
        code, _ = attach([{"id": 1, "op": "query.status"}])
        check(code == 3, tag + "pipe gone after the tool stopped (%s)" % code)
    finally:
        for p in procs:
            if p.poll() is None:
                p.kill()
                p.wait(timeout=30)
        keep = os.environ.get("YR_HOT_KEEP")
        if keep and os.path.isdir(os.path.join(project, "shots")):
            shutil.copytree(os.path.join(project, "shots"), os.path.join(keep, backend), dirs_exist_ok=True)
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
    build = "windows-release" if args.config.lower() == "release" else "windows-debug"
    pack_tool = os.path.join(ROOT, "build", "tools", "yr_pack", "bin", "yr_pack.exe")
    baked = os.path.join(ROOT, "build", build, "yr_gputest_mesh_f")
    for backend in (["vulkan", "d3d11", "d3d12"] if args.all else [args.backend]):
        exe = os.path.join(ROOT, "build", build, "bin", args.config, "ouroboros_sample_%s.exe" % backend)
        if not os.path.exists(exe) or not os.path.isdir(baked):
            check(False, "missing %s or %s" % (exe, baked))
            continue
        run_backend(exe, pack_tool, baked, backend)
    print("hot_reload: %d checks, %d failed" % (CHECKS[0], len(FAILS)), flush=True)
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
