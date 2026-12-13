"""Tool 2D stage test (spec-53 J2D-3).

Drives the sample game tool (ouroboros_sample_<backend>.exe, headless --batch) on a copy of tests/tool/sample_game with a 2D-only
stage (built-in "yr:" materials, no textures — the view has no Camera2D, so world origin = viewport top left, 1 unit = 1 pixel):
  A  open + query + capture: Transform2D rotation carries the "angle" hint, Polyline points come back as {"list": 2, "values": [...]},
     the capture shows the shapes at their pixel places (red round rect, green line, blue bar, gradient ellipse) over the 3D view.
  B  command.apply setField: rotation (radians), points (list), gradientColors (list of 4) -> query shows the new values, the capture
     shows the bar turned upright and the line moved, op.save writes the journal.
  C  a fresh --batch reopens the saved stage: the values are the saved ones and the capture equals B's (tolerance 1 per channel).
J2D-4 (passes and effects) rides along: a LIT shape under a Light2D with the stage's Lighting2D (the view's G-buffer -> Lighting2D -> blend
chain: lit in A, ambient only once B turns the light's intensity to 0, background untouched around it), and a white rect with a scissor
that keeps its left half (B clears the scissor -> whole rect).

  python tests/tool/stage2d.py [--config Debug|Release] [--backend vulkan|d3d11|d3d12]

Holds the GPU test lock (tools/yr_gpulock, shared: behaviour test) for the whole run: re-runs itself under the lock. Exit code 0 = all good.
"""

import argparse
import json
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
FAILS = []
CHECKS = [0]

STAGE = """{
  "stage": 1,
  "nodes": [
    { "key": "box", "id": "0000000000000b01",
      "parts": [ { "type": "Transform2D", "position": [120, 100] },
                 { "type": "Shape", "size": [100, 60], "cornerRadius": 8, "color": [1, 0, 0, 1] } ] },
    { "key": "orb", "id": "0000000000000b02",
      "parts": [ { "type": "Transform2D", "position": [300, 100] },
                 { "type": "Shape", "shape": "ELLIPSE", "size": [80, 80], "gradient": "RADIAL", "gradientTo": [40, 40],
                   "gradientOffsets": [0, 1], "gradientColors": [[1, 1, 0, 1], [1, 0, 1, 1]] } ] },
    { "key": "line", "id": "0000000000000b03",
      "parts": [ { "type": "Polyline", "points": [[40, 200], [200, 200]], "width": 8, "color": [0, 1, 0, 1] } ] },
    { "key": "turn", "id": "0000000000000b04",
      "parts": [ { "type": "Transform2D", "position": [300, 220] } ],
      "children": [
        { "key": "bar", "id": "0000000000000b05",
          "parts": [ { "type": "Transform2D" },
                     { "type": "Polygon", "points": [[-40, -8], [40, -8], [40, 8], [-40, 8]], "color": [0, 0, 1, 1] } ] }
      ] },
    { "key": "lit", "id": "0000000000000b06",
      "parts": [ { "type": "Transform2D", "position": [225, 160] },
                 { "type": "Shape", "size": [40, 30], "color": [0.6, 0.6, 1, 1], "material": "yr:shape-lit" } ] },
    { "key": "lamp", "id": "0000000000000b07",
      "parts": [ { "type": "Transform2D", "position": [225, 160] },
                 { "type": "Light2D", "color": [1, 0.9, 0.8], "intensity": 0.8, "range": 200, "height": 40 } ] },
    { "key": "env", "id": "0000000000000b08", "parts": [ { "type": "Lighting2D", "ambient": [0.1, 0.1, 0.1] } ] },
    { "key": "clip", "id": "0000000000000b09",
      "parts": [ { "type": "Transform2D", "position": [230, 40] },
                 { "type": "Shape", "size": [40, 20], "color": [1, 1, 1, 1], "scissor": [210, 30, 20, 20] } ] }
  ]
}
"""

BOX, ORB, LINE, TURN = "0000000000000b01", "0000000000000b02", "0000000000000b03", "0000000000000b04"
LIT, LAMP, CLIP = "0000000000000b06", "0000000000000b07", "0000000000000b09"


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


class Image:
    def __init__(self, path):
        self.w, self.h, self.px = read_png(path)

    def at(self, x, y):
        o = (y * self.w + x) * 4
        return self.px[o], self.px[o + 1], self.px[o + 2]

    def share(self, x0, y0, x1, y1, test):
        """Share of pixels in [x0, x1) x [y0, y1) that pass test(r, g, b)."""
        n = hit = 0
        for y in range(y0, y1):
            for x in range(x0, x1):
                n += 1
                hit += 1 if test(*self.at(x, y)) else 0
        return hit / n if n else 0.0


def red(r, g, b):
    return r > 200 and g < 60 and b < 60


def green(r, g, b):
    return g > 200 and r < 60 and b < 60


def blue(r, g, b):
    return b > 200 and r < 60 and g < 60


def white(r, g, b):
    return r > 200 and g > 200 and b > 200


def field(node, part, name):
    for p in node["parts"]:
        if p["type"] == part:
            for f in p["fields"]:
                if f["name"] == name:
                    return f
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default="Debug")
    ap.add_argument("--backend", default="vulkan")
    ap.add_argument("--inner", action="store_true")
    args = ap.parse_args()
    build = "windows-release" if args.config.lower() == "release" else "windows-debug"
    exe = os.path.join(ROOT, "build", build, "bin", args.config, "ouroboros_sample_%s.exe" % args.backend)
    if not os.path.exists(exe):
        print("missing", exe)
        return 2
    if not args.inner:
        lock = os.path.join(ROOT, "build", "tools", "yr_gpulock", "bin", "yr_gpulock.exe")
        return subprocess.call([lock, "--lock-shared", "--", sys.executable, os.path.abspath(__file__), "--config", args.config, "--backend", args.backend, "--inner"])

    env = dict(os.environ)
    env["VK_LOADER_LAYERS_DISABLE"] = "~implicit~"
    env["YR_TEST"] = "1"   # debug alerts: log and go on (no dialog)
    work = tempfile.mkdtemp(prefix="j2d3_")
    project = os.path.join(work, "sample_game")
    shutil.copytree(os.path.join(ROOT, "tests", "tool", "sample_game"), project)
    settings = os.path.join(work, "settings.json")
    stage_file = os.path.join(project, "assets", "stages", "flat.yrstage")
    with open(stage_file, "w", encoding="utf-8", newline="\n") as f:
        f.write(STAGE)

    def batch(lines, timeout=180):
        path = os.path.join(work, "req.jsonl")
        with open(path, "w", encoding="utf-8") as f:
            f.write("\n".join(json.dumps(l) for l in lines) + "\n")
        cmd = [exe, "--project", project, "--settings", settings, "--batch", path, "--stage", "stages/flat.yrstage"]
        r = subprocess.run(cmd, capture_output=True, timeout=timeout, env=env)
        out = [json.loads(l) for l in r.stdout.decode("utf-8", "replace").splitlines() if l.strip()]
        return r.returncode, out, r.stderr.decode("utf-8", "replace")

    try:
        # ---- A: open, query, capture
        code, out, err = batch([
            {"id": 1, "op": "query.node", "args": {"id": TURN}},
            {"id": 2, "op": "query.node", "args": {"id": LINE}},
            {"id": 3, "op": "query.node", "args": {"id": ORB}},
            {"id": 4, "op": "op.capture", "args": {"path": "shots/a.png"}},
            {"id": 5, "op": "query.node", "args": {"id": CLIP}},
        ])
        check(code == 0 and len(out) == 5 and all(o["ok"] for o in out), "A batch exit %s lines %d %s" % (code, len(out), out[-1:] if out else err[-600:]))
        if len(out) == 5 and all(o["ok"] for o in out):
            sc = field(out[4]["result"], "Shape", "scissor")
            check(sc is not None and sc["value"] == [210, 30, 20, 20], "A scissor field %s" % sc)
            check(field(out[4]["result"], "Shape", "mask") is not None, "A mask field listed")
            rot = field(out[0]["result"], "Transform2D", "rotation")
            check(rot is not None and rot.get("hint", {}).get("kind") == "angle" and rot["type"] == "float" and rot["value"] == 0, "A rotation hint angle %s" % rot)
            pts = field(out[1]["result"], "Polyline", "points")
            check(pts is not None and pts["type"] == "vec2_array" and pts["value"] == {"list": 2, "values": [40, 200, 200, 200]}, "A points list %s" % pts)
            cols = field(out[2]["result"], "Shape", "gradientColors")
            check(cols is not None and cols["type"] == "vec4_array" and cols["value"] == {"list": 4, "values": [1, 1, 0, 1, 1, 0, 1, 1]}, "A gradientColors %s" % cols)
            a = Image(os.path.join(project, "shots", "a.png"))
            check(a.w >= 360 and a.h >= 280, "A viewport %dx%d too small for the stage" % (a.w, a.h))
            if a.w >= 360 and a.h >= 280:
                check(a.share(80, 80, 160, 120, red) > 0.9, "A red box at (70..170, 70..130): %.3f" % a.share(80, 80, 160, 120, red))
                check(a.share(50, 198, 190, 202, green) > 0.9, "A green line at y 200: %.3f" % a.share(50, 198, 190, 202, green))
                check(a.share(270, 216, 330, 224, blue) > 0.9, "A blue bar flat at y 220: %.3f" % a.share(270, 216, 330, 224, blue))
                check(a.share(296, 245, 304, 255, blue) < 0.1, "A no bar below (300, 250): %.3f" % a.share(296, 245, 304, 255, blue))
                c = a.at(300, 100)
                check(c[0] > 200 and c[1] > 150 and c[2] < 100, "A orb centre yellow %s" % (c,))
                c = a.at(300, 136)
                check(c[0] > 150 and c[2] > 100 and c[1] < 120, "A orb rim toward magenta %s" % (c,))
                check(a.share(60, 20, 200, 40, lambda r, g, b: not (red(r, g, b) or green(r, g, b) or blue(r, g, b))) > 0.99, "A background above the box")
                # J2D-4: lit shape bright under the lamp, background kept beside it; scissor keeps the clip rect's left half
                c = a.at(225, 160)
                check(sum(c) > 200 and c[2] > c[0] + 20 and max(c) < 255, "A lit shape under the lamp %s" % (c,))
                bg, side = a.at(100, 30), a.at(225, 185)
                check(all(abs(x - y) <= 2 for x, y in zip(bg, side)), "A background beside the lit shape %s vs %s" % (side, bg))
                check(a.share(212, 32, 228, 48, white) > 0.9, "A clip left half drawn: %.3f" % a.share(212, 32, 228, 48, white))
                check(a.share(232, 32, 248, 48, white) < 0.1, "A clip right half cut: %.3f" % a.share(232, 32, 248, 48, white))

        # ---- B: edit (rotation radians, points list, gradient colours), capture, save
        half_pi = math.pi / 2
        code, out, err = batch([
            {"id": 1, "op": "command.apply", "args": {"commands": [
                {"cmd": "setField", "node": TURN, "part": "Transform2D", "field": "rotation", "after": half_pi},
                {"cmd": "setField", "node": LINE, "part": "Polyline", "field": "points", "after": {"list": 2, "values": [40, 260, 200, 260]}},
                {"cmd": "setField", "node": ORB, "part": "Shape", "field": "gradientColors", "after": {"list": 4, "values": [0, 1, 1, 1, 0, 0, 1, 1]}},
                {"cmd": "setField", "node": LAMP, "part": "Light2D", "field": "intensity", "after": 0},
                {"cmd": "setField", "node": CLIP, "part": "Shape", "field": "scissor", "after": [0, 0, 0, 0]},
            ]}},
            {"id": 2, "op": "query.node", "args": {"id": TURN}},
            {"id": 3, "op": "query.node", "args": {"id": LINE}},
            {"id": 4, "op": "op.capture", "args": {"path": "shots/b.png"}},
            {"id": 5, "op": "op.save"},
        ])
        check(code == 0 and len(out) == 5 and all(o["ok"] for o in out), "B batch exit %s lines %d %s" % (code, len(out), out[-1:] if out else err[-600:]))
        b = None
        if len(out) == 5 and all(o["ok"] for o in out):
            rot = field(out[1]["result"], "Transform2D", "rotation")
            check(rot is not None and abs(rot["value"] - half_pi) < 1e-6, "B rotation %s" % rot)
            pts = field(out[2]["result"], "Polyline", "points")
            check(pts is not None and pts["value"] == {"list": 2, "values": [40, 260, 200, 260]}, "B points %s" % pts)
            b = Image(os.path.join(project, "shots", "b.png"))
            if b.w >= 360 and b.h >= 280:
                check(b.share(296, 190, 304, 250, blue) > 0.9, "B bar upright at x 300: %.3f" % b.share(296, 190, 304, 250, blue))
                check(b.share(320, 216, 335, 224, blue) < 0.1, "B no bar right of (325, 220): %.3f" % b.share(320, 216, 335, 224, blue))
                check(b.share(50, 258, 190, 262, green) > 0.9, "B line moved to y 260: %.3f" % b.share(50, 258, 190, 262, green))
                check(b.share(50, 196, 190, 204, green) < 0.1, "B no line at y 200: %.3f" % b.share(50, 196, 190, 204, green))
                c = b.at(300, 100)
                check(c[1] > 200 and c[2] > 200 and c[0] < 80, "B orb centre cyan %s" % (c,))
                check(b.share(80, 80, 160, 120, red) > 0.9, "B red box unchanged")
                c = b.at(225, 160)
                check(sum(c) < 120 and sum(c) > 0, "B lit shape ambient only %s" % (c,))
                check(b.share(232, 32, 248, 48, white) > 0.9, "B clip whole without scissor: %.3f" % b.share(232, 32, 248, 48, white))
        journal = stage_file + ".journal"
        check(os.path.exists(journal) and "points" in open(journal, encoding="utf-8").read(), "B saved journal holds the edits")

        # ---- C: reopen: saved values, same picture
        code, out, err = batch([
            {"id": 1, "op": "query.node", "args": {"id": TURN}},
            {"id": 2, "op": "query.node", "args": {"id": LINE}},
            {"id": 3, "op": "query.node", "args": {"id": ORB}},
            {"id": 4, "op": "op.capture", "args": {"path": "shots/c.png"}},
        ])
        check(code == 0 and len(out) == 4 and all(o["ok"] for o in out), "C batch exit %s lines %d %s" % (code, len(out), out[-1:] if out else err[-600:]))
        if len(out) == 4 and all(o["ok"] for o in out):
            rot = field(out[0]["result"], "Transform2D", "rotation")
            check(rot is not None and abs(rot["value"] - half_pi) < 1e-6, "C rotation reopened %s" % rot)
            pts = field(out[1]["result"], "Polyline", "points")
            check(pts is not None and pts["value"] == {"list": 2, "values": [40, 260, 200, 260]}, "C points reopened %s" % pts)
            cols = field(out[2]["result"], "Shape", "gradientColors")
            check(cols is not None and cols["value"] == {"list": 4, "values": [0, 1, 1, 1, 0, 0, 1, 1]}, "C gradientColors reopened %s" % cols)
            c = Image(os.path.join(project, "shots", "c.png"))
            if b is not None:
                same = c.w == b.w and c.h == b.h and all(abs(x - y) <= 1 for x, y in zip(c.px, b.px))
                check(same, "C capture equals B")
    finally:
        shutil.rmtree(work, ignore_errors=True)

    print("%s: %d checks, %d failed" % ("OK" if not FAILS else "FAIL", CHECKS[0], len(FAILS)))
    return 0 if not FAILS else 1


if __name__ == "__main__":
    sys.exit(main())
