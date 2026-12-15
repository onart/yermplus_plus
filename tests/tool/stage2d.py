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
J2D-5 (2D view, picking, gizmo) on the reopened stage:
  D  op.camera2d on (no Camera2D: origin, 1:1), CPU picks (shape, empty spot, a dot node over a shape, the front of two overlapping shapes —
     the capture agrees), pan/zoom moves the picture and the picks, frame centres the selection, op.drag2d body / X arrow / ring / X
     scale / snapped move / pivot (picture unchanged) — each one undo step that undo takes back; with the 2D view off the 2D nodes are
     not picked and op.drag2d is refused.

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
        # ---- D: 2D view, picks, gizmo drags (stage as C reopened it: bar upright, line at y 260)
        def ref(o):
            n = o.get("result", {}).get("node") if o.get("ok") else "error"
            return n["id"] if isinstance(n, dict) else n

        def value(o, part, name):
            f = field(o["result"], part, name) if o.get("ok") else None
            return f["value"] if f else None

        def near(v, want, e=1e-3):
            return isinstance(v, list) and len(v) == len(want) and all(abs(x - y) <= e for x, y in zip(v, want))

        q = lambda i, n: {"id": i, "op": "query.node", "args": {"id": n}}
        undo = lambda i: {"id": i, "op": "op.undo"}
        lines = [
            {"id": 1, "op": "op.camera2d", "args": {"on": True}},
            {"id": 2, "op": "op.pick", "args": {"x": 120, "y": 100}},
            {"id": 3, "op": "op.pick", "args": {"x": 20, "y": 20}},
            {"id": 4, "op": "op.pick", "args": {"x": 225, "y": 160}},
            {"id": 5, "op": "op.pick", "args": {"x": 240, "y": 170}},
            {"id": 6, "op": "op.camera2d", "args": {"position": [50, 40], "zoom": 2}},
            {"id": 7, "op": "op.capture", "args": {"path": "shots/d1.png"}},
            {"id": 8, "op": "op.pick", "args": {"x": 140, "y": 120}},
            {"id": 9, "op": "op.camera2d", "args": {"frame": True}},
            {"id": 10, "op": "op.camera2d", "args": {"position": [0, 0], "zoom": 1}},
            {"id": 11, "op": "command.apply", "args": {"commands": [
                {"cmd": "setField", "node": ORB, "part": "Transform2D", "field": "position", "after": [150, 110]}]}},
            {"id": 12, "op": "op.pick", "args": {"x": 160, "y": 110}},
            {"id": 13, "op": "op.pick", "args": {"x": 90, "y": 100}},
            {"id": 14, "op": "op.capture", "args": {"path": "shots/d2.png"}},
            undo(15),
            # box selected (13), gizmo at its origin (120, 100), 90 px handles: body, X arrow, ring, X scale end, snapped move, pivot
            {"id": 16, "op": "op.drag2d", "args": {"from": [90, 120], "to": [100, 125]}},
            q(17, BOX), undo(18),
            {"id": 19, "op": "op.drag2d", "args": {"from": [180, 100], "to": [200, 130]}},
            q(20, BOX), undo(21),
            {"id": 22, "op": "op.drag2d", "args": {"from": [210, 100], "to": [120, 190], "mode": "rotate"}},
            q(23, BOX), undo(24),
            {"id": 25, "op": "op.drag2d", "args": {"from": [210, 100], "to": [255, 100], "mode": "scale"}},
            q(26, BOX), undo(27),
            {"id": 28, "op": "op.drag2d", "args": {"from": [180, 100], "to": [193.4, 100], "snap": True, "mode": "move"}},
            q(29, BOX), undo(30),
            # pictures without a selection (the gizmo and the selection outline follow the origin)
            {"id": 31, "op": "op.select", "args": {"nodes": []}},
            {"id": 32, "op": "op.capture", "args": {"path": "shots/d3.png"}},
            {"id": 33, "op": "op.select", "args": {"nodes": [{"id": BOX}]}},
            {"id": 34, "op": "op.drag2d", "args": {"from": [120, 100], "to": [150, 110]}},
            q(35, BOX),
            {"id": 36, "op": "op.select", "args": {"nodes": []}},
            {"id": 37, "op": "op.capture", "args": {"path": "shots/d4.png"}},
            undo(38), q(39, BOX),
            {"id": 40, "op": "op.camera2d", "args": {"on": False}},
            {"id": 41, "op": "op.pick", "args": {"x": 120, "y": 100}},
            {"id": 42, "op": "op.drag2d", "args": {"from": [90, 120], "to": [100, 125]}},
        ]
        code, out, err = batch(lines)
        check(code in (0, 1) and len(out) == len(lines), "D batch exit %s lines %d %s" % (code, len(out), out[-1:] if out else err[-600:]))
        bad = [o for o in out[:-1] if not o.get("ok")]
        check(not bad, "D replies not ok: %s" % bad[:2])
        if len(out) == len(lines) and not bad:
            r = out[0]["result"]
            check(r["on"] is True and r["position"] == [0, 0] and r["zoom"] == 1, "D camera2d on without Camera2D %s" % r)
            check(ref(out[1]) == BOX, "D pick shape %s" % ref(out[1]))
            check(ref(out[2]) is None, "D pick empty spot %s" % ref(out[2]))
            check(ref(out[3]) == LAMP, "D pick dot over a shape %s" % ref(out[3]))
            check(ref(out[4]) == LIT, "D pick shape beside the dot %s" % ref(out[4]))
            r = out[5]["result"]
            check(r["position"] == [50, 40] and r["zoom"] == 2, "D camera2d pan/zoom %s" % r)
            d1 = Image(os.path.join(project, "shots", "d1.png"))
            # box world (70..170, 70..130) -> pixels (40..240, 60..180) at zoom 2 from (50, 40)
            check(d1.share(60, 80, 220, 160, red) > 0.9, "D zoomed box: %.3f" % d1.share(60, 80, 220, 160, red))
            check(d1.share(60, 40, 220, 55, red) < 0.05, "D nothing red above the zoomed box: %.3f" % d1.share(60, 40, 220, 55, red))
            check(ref(out[7]) == BOX, "D pick through the zoomed view %s" % ref(out[7]))
            r = out[8]["result"]
            cx, cy = r["position"][0] + d1.w * 0.5 / r["zoom"], r["position"][1] + d1.h * 0.5 / r["zoom"]
            check(r["framed"] is True and abs(cx - 120) < 1 and abs(cy - 100) < 1 and r["zoom"] > 1, "D frame centres the box %s (%.1f, %.1f)" % (r, cx, cy))
            check(ref(out[11]) == ORB and ref(out[12]) == BOX, "D overlap: front orb %s, box beside it %s" % (ref(out[11]), ref(out[12])))
            d2 = Image(os.path.join(project, "shots", "d2.png"))
            check(not red(*d2.at(160, 110)) and red(*d2.at(90, 100)), "D overlap picture: orb drawn over the box %s %s" % (d2.at(160, 110), d2.at(90, 100)))
            base = out[14]["result"]["position"]
            check(out[10]["result"]["position"] == base + 1, "D history %s -> %s" % (out[10]["result"]["position"], base))
            drags = [(15, "body", "Transform2D", "position", [130, 105]), (18, "x", "Transform2D", "position", [140, 100]),
                     (21, "ring", "Transform2D", "rotation", math.pi / 2), (24, "x", "Transform2D", "scale", [1.5, 1]),
                     (27, "x", "Transform2D", "position", [133, 100])]
            for i, h, part, name, want in drags:
                got = value(out[i + 1], part, name)
                check(out[i]["result"]["handle"] == h, "D drag %d handle %s" % (i + 1, out[i]["result"]))
                ok = near(got, want, 1e-4) if isinstance(want, list) else got is not None and abs(got - want) < 1e-4
                check(ok, "D drag %d %s.%s %s (want %s)" % (i + 1, part, name, got, want))
                check(out[i + 2]["result"]["position"] == base, "D drag %d is one undo step: %s" % (i + 1, out[i + 2]["result"]))
            r = out[33]["result"]["handle"]
            check(r == "pivot", "D pivot handle %s" % r)
            check(near(value(out[34], "Transform2D", "position"), [150, 110]) and near(value(out[34], "Shape", "pivot"), [0.8, 0.6666667], 1e-4),
                  "D pivot drag %s %s" % (value(out[34], "Transform2D", "position"), value(out[34], "Shape", "pivot")))
            d3, d4 = Image(os.path.join(project, "shots", "d3.png")), Image(os.path.join(project, "shots", "d4.png"))
            diff = max(abs(x - y) for x, y in zip(d3.px, d4.px)) if d3.w == d4.w and d3.h == d4.h else 999
            check(diff <= 1, "D pivot drag keeps the picture: max diff %d" % diff)
            check(out[37]["result"]["position"] == base and near(value(out[38], "Transform2D", "position"), [120, 100])
                  and near(value(out[38], "Shape", "pivot"), [0.5, 0.5]), "D pivot undo %s %s" % (out[37]["result"], value(out[38], "Shape", "pivot")))
            check(out[39]["result"]["on"] is False and ref(out[40]) is None, "D 2D off: 2D nodes not picked %s" % ref(out[40]))
            check(not out[41].get("ok"), "D 2D off: drag2d refused %s" % out[41])
    finally:
        shutil.rmtree(work, ignore_errors=True)

    print("%s: %d checks, %d failed" % ("OK" if not FAILS else "FAIL", CHECKS[0], len(FAILS)))
    return 0 if not FAILS else 1


if __name__ == "__main__":
    sys.exit(main())
