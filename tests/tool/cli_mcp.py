"""Tool CLI / pipe / MCP integration test (spec-17 T7).

Drives the sample game tool (ouroboros_sample_<backend>.exe) on a copy of tests/tool/sample_game:
  A  --batch: requests one per line (status, tree, command, node, capture, save) -> JSON lines on stdout, exit 0,
     logs on stderr, the saved stage file holds the change, the capture is a PNG in the project.
  B  --batch stops at the first failure (exit 1); --keep-going runs every line (exit 1).
  C  command line errors: --attach with no tool open (exit 3), --batch without a project or with a missing file (exit 2).
  D  a hidden normal tool (--hidden, serves the project pipe):
       --attach command + query (history source "cli", status counts the client),
       a separate headless --batch saves -> tells the open tool -> the open tool reloads that node (boundary in history),
       --mcp bridges stdio to the open tool: initialize (version negotiation), tools/list, tools/call (query, capture image),
       the stateless 2026-07-28 form; then the tool is stopped and the pipe is gone (--attach exit 3).
  E  --mcp with no tool open serves by itself (hidden window): status says headless, op.open, capture, stdin close -> exit 0.
Every tool process this script starts is stopped at the end.

  python tests/tool/cli_mcp.py [--config Debug|Release] [--backend vulkan|d3d11|d3d12]

Holds the GPU test lock (tools/yr_gpulock, shared: behaviour test) for the whole run: re-runs itself under the lock. Exit code 0 = all good.
"""

import argparse
import base64
import json
import os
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
    work = tempfile.mkdtemp(prefix="t7cli_")
    project = os.path.join(work, "sample_game")
    shutil.copytree(os.path.join(ROOT, "tests", "tool", "sample_game"), project)
    settings = os.path.join(work, "settings.json")
    stage_file = os.path.join(project, "assets", "stages", "demo.yrstage")
    procs = []

    def batch(lines, extra=(), stage=True, timeout=180):
        path = os.path.join(work, "req.jsonl")
        with open(path, "w", encoding="utf-8") as f:
            f.write("\n".join(json.dumps(l) if not isinstance(l, str) else l for l in lines) + "\n")
        cmd = [exe, "--project", project, "--settings", settings, "--batch", path] + list(extra)
        if stage:
            cmd += ["--stage", "stages/demo.yrstage"]
        r = subprocess.run(cmd, capture_output=True, timeout=timeout, env=env)
        out = [json.loads(l) for l in r.stdout.decode("utf-8", "replace").splitlines() if l.strip()]
        return r.returncode, out, r.stderr.decode("utf-8", "replace")

    def attach(lines, timeout=60):
        path = os.path.join(work, "att.jsonl")
        with open(path, "w", encoding="utf-8") as f:
            f.write("\n".join(json.dumps(l) for l in lines) + "\n")
        r = subprocess.run([exe, "--project", project, "--attach", "--batch", path], capture_output=True, timeout=timeout, env=env)
        out = [json.loads(l) for l in r.stdout.decode("utf-8", "replace").splitlines() if l.strip()]
        return r.returncode, out, r.stderr.decode("utf-8", "replace")

    class Mcp:
        def __init__(self):
            self.p = subprocess.Popen([exe, "--mcp", "--project", project, "--settings", settings], stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env)
            procs.append(self.p)
            self.n = 0

        def call(self, method, params=None, notify=False):
            msg = {"jsonrpc": "2.0", "method": method}
            if params is not None:
                msg["params"] = params
            if not notify:
                self.n += 1
                msg["id"] = self.n
            self.p.stdin.write((json.dumps(msg) + "\n").encode("utf-8"))
            self.p.stdin.flush()
            if notify:
                return None
            line = self.p.stdout.readline()
            return json.loads(line) if line else None

        def close(self, timeout=60):
            self.p.stdin.close()
            try:
                code = self.p.wait(timeout=timeout)
            except subprocess.TimeoutExpired:
                self.p.kill()
                code = None
            err = self.p.stderr.read().decode("utf-8", "replace")
            return code, err

    try:
        sp = "0000000000000a03"   # spinner (Spin)
        sat = "0000000000000a04"  # satellite (Bob)
        sun = "0000000000000a02"  # sun (Light)
        # ---- A: batch
        code, out, err = batch([
            {"id": 1, "op": "query.status"},
            {"id": 2, "op": "query.tree"},
            {"id": 3, "op": "command.apply", "args": {"commands": [{"cmd": "setField", "node": sp, "part": "Spin", "field": "speed", "after": 4.25}]}},
            {"id": 4, "op": "query.node", "args": {"id": sp}},
            {"id": 5, "op": "op.capture", "args": {"path": "shots/batch.png"}},
            {"id": 6, "op": "op.save"},
        ])
        check(code == 0 and len(out) == 6 and all(o["ok"] for o in out), "A batch exit %s lines %d %s" % (code, len(out), out[-1:] if out else err[-400:]))
        if len(out) == 6:
            check(out[0]["id"] == 1 and out[0]["result"]["headless"] is True and out[0]["result"]["stage"] == "stages/demo.yrstage", "A status")
            check(any(n["key"] == "spinner" and n["id"] == sp for n in out[1]["result"]["nodes"]), "A tree")
            spin = [p for p in out[3]["result"]["parts"] if p["type"] == "Spin"]
            check(spin and [f for f in spin[0]["fields"] if f["name"] == "speed"][0]["value"] == 4.25, "A node value")
            png = os.path.join(project, "shots", "batch.png")
            check(os.path.exists(png) and open(png, "rb").read(4) == b"\x89PNG" and out[4]["result"]["width"] > 0, "A capture file")
        check("4.25" in open(stage_file, encoding="utf-8").read(), "A saved file has the value")
        check("[tool]" in err and "[tool]" not in "".join(json.dumps(o) for o in out), "A logs on stderr only")

        # ---- B: stop at first failure / keep going
        lines = [{"id": 1, "op": "query.status"}, {"id": 2, "op": "bogus.op"}, {"id": 3, "op": "query.status"}]
        code, out, _ = batch(lines)
        check(code == 1 and len(out) == 2 and out[1]["error"]["code"] == "unknown_op", "B stop: exit %s lines %d" % (code, len(out)))
        code, out, _ = batch(lines, ["--keep-going"])
        check(code == 1 and len(out) == 3 and out[2]["ok"], "B keep going: exit %s lines %d" % (code, len(out)))
        code, out, _ = batch(["not json", {"id": 9, "op": "query.status"}], ["--keep-going"])
        check(code == 1 and out[0]["error"]["code"] == "bad_request" and out[1]["ok"], "B bad line")

        # ---- C: command line errors
        code, _, err = attach([{"id": 1, "op": "query.status"}])
        check(code == 3, "C attach without a tool -> 3 (got %s)" % code)
        r = subprocess.run([exe, "--batch", os.path.join(work, "req.jsonl")], capture_output=True, timeout=60, env=env)
        check(r.returncode == 2, "C batch without project -> 2 (got %s)" % r.returncode)
        r = subprocess.run([exe, "--project", project, "--settings", settings, "--batch", os.path.join(work, "missing.jsonl")], capture_output=True, timeout=120, env=env)
        check(r.returncode == 2, "C missing batch file -> 2 (got %s)" % r.returncode)
        r = subprocess.run([exe, "--project", project, "--mcp", "--batch", "x"], capture_output=True, timeout=60, env=env)
        check(r.returncode == 2, "C mcp with batch -> 2 (got %s)" % r.returncode)

        # ---- D: hidden normal tool serving the pipe
        gui = subprocess.Popen([exe, project, "--settings", settings, "--stage", "stages/demo.yrstage", "--hidden"], stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL, env=env)
        procs.append(gui)
        up = False
        deadline = time.time() + 90
        while time.time() < deadline and gui.poll() is None:
            code, out, _ = attach([{"id": 1, "op": "query.status"}])
            if code == 0 and out and out[0]["result"]["stage"] == "stages/demo.yrstage":
                up = True
                break
            time.sleep(0.5)
        check(up, "D tool came up with its pipe and the stage")
        if up:
            check(out[0]["result"]["headless"] is False and out[0]["result"]["clients"]["cli"] >= 1, "D status counts the attached client")
            code, out, _ = attach([
                {"id": "a", "op": "command.apply", "args": {"commands": [{"cmd": "setField", "node": sat, "part": "Bob", "field": "height", "after": 0.55}]}},
                {"id": "b", "op": "query.node", "args": {"id": sat}},
                {"id": "c", "op": "query.history"},
                {"id": "d", "op": "op.select", "args": {"nodes": [{"path": "spinner"}]}},
                {"id": "e", "op": "query.selection"},
            ])
            check(code == 0 and len(out) == 5, "D attach batch exit %s" % code)
            if len(out) == 5:
                bob = [p for p in out[1]["result"]["parts"] if p["type"] == "Bob"][0]
                check(abs([f for f in bob["fields"] if f["name"] == "height"][0]["value"] - 0.55) < 1e-6, "D attach value live in the open tool")
                check(out[2]["result"]["entries"][-1]["source"] == "cli" and out[2]["result"]["dirty"] is True, "D history source cli")
                check(out[4]["result"]["nodes"][-1]["path"] == "spinner", "D outside selection")
            # a separate headless CLI saves -> the open tool reloads that node
            # (the sun: not under the satellite the open tool changed without saving)
            code, out, err = batch([{"id": 1, "op": "command.apply", "args": {"commands": [{"cmd": "setField", "node": sun, "part": "Light", "field": "intensity", "after": 3.75}]}},
                                    {"id": 2, "op": "op.save"}])
            check(code == 0 and "told the open tool" in err, "D headless save told the tool (exit %s)" % code)
            time.sleep(0.5)
            code, out, _ = attach([{"id": 1, "op": "query.node", "args": {"id": sun}}, {"id": 2, "op": "query.history"}])
            if code == 0 and len(out) == 2:
                light = [p for p in out[0]["result"]["parts"] if p["type"] == "Light"][0]
                check([f for f in light["fields"] if f["name"] == "intensity"][0]["value"] == 3.75, "D open tool reloaded the node")
                check(len(out[1]["result"]["boundaries"]) >= 1, "D boundary in history")
            else:
                check(False, "D query after reload exit %s" % code)
            # MCP bridges to the open tool
            m = Mcp()
            r = m.call("initialize", {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "t7", "version": "1"}})
            check(r and r["result"]["protocolVersion"] == "2025-06-18" and r["result"]["serverInfo"]["name"] == "ouroboros", "D mcp initialize")
            m.call("notifications/initialized", notify=True)
            r = m.call("tools/list")
            check(r and [t["name"] for t in r["result"]["tools"]] == ["stage_query", "stage_command", "stage_operate", "viewport_capture"], "D mcp tools/list")
            r = m.call("tools/call", {"name": "stage_query", "arguments": {"op": "query.status"}})
            check(r and r["result"]["isError"] is False and json.loads(r["result"]["content"][0]["text"])["headless"] is False, "D mcp query reaches the open tool")
            r = m.call("tools/call", {"name": "stage_command", "arguments": {"commands": [{"cmd": "setKey", "node": sat, "after": "moon"}]}})
            check(r and r["result"]["isError"] is False, "D mcp command")
            r = m.call("tools/call", {"name": "viewport_capture", "arguments": {}})
            img = r["result"]["content"][0] if r else {}
            check(img.get("type") == "image" and img.get("mimeType") == "image/png" and base64.b64decode(img.get("data", ""))[:4] == b"\x89PNG", "D mcp capture image")
            r = m.call("tools/list", {"_meta": {"io.modelcontextprotocol/protocolVersion": "2026-07-28"}})
            check(r and r["result"]["resultType"] == "complete" and r["result"]["cacheScope"] == "private", "D mcp stateless form")
            code, err = m.close()
            check(code == 0 and "bridging" in err, "D mcp bridge exit %s" % code)
            code, out, _ = attach([{"id": 1, "op": "query.history"}])
            check(code == 0 and out[0]["result"]["entries"][-1]["source"] == "mcp", "D history source mcp")
        gui.terminate()
        try:
            gui.wait(timeout=30)
        except subprocess.TimeoutExpired:
            gui.kill()
        code, _, _ = attach([{"id": 1, "op": "query.status"}])
        check(code == 3, "D pipe gone after the tool stopped (got %s)" % code)

        # ---- E: MCP with no tool open
        m = Mcp()
        r = m.call("initialize", {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t7", "version": "1"}})
        check(r and r["result"]["protocolVersion"] == "2025-11-25", "E mcp initialize")
        r = m.call("tools/call", {"name": "stage_query", "arguments": {"op": "query.status"}})
        check(r and json.loads(r["result"]["content"][0]["text"])["headless"] is True, "E mcp serves by itself (headless)")
        r = m.call("tools/call", {"name": "stage_operate", "arguments": {"op": "op.open", "args": {"path": "stages/demo.yrstage"}}})
        check(r and r["result"]["isError"] is False, "E mcp op.open")
        r = m.call("tools/call", {"name": "viewport_capture", "arguments": {}})
        img = r["result"]["content"][0] if r else {}
        check(img.get("type") == "image" and base64.b64decode(img.get("data", ""))[:4] == b"\x89PNG", "E mcp capture image")
        r = m.call("tools/call", {"name": "stage_operate", "arguments": {"op": "op.capture", "args": {"path": "../outside.png"}}})
        check(r and r["result"]["isError"] is True and "outside_project" in r["result"]["content"][0]["text"], "E path outside the project refused")
        code, err = m.close()
        check(code == 0, "E mcp exit on stdin close (got %s)" % code)
    finally:
        for p in procs:
            if p.poll() is None:
                p.kill()
                p.wait(timeout=30)
        shutil.rmtree(work, ignore_errors=True)
    print("cli_mcp: %d checks, %d failed" % (CHECKS[0], len(FAILS)), flush=True)
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
