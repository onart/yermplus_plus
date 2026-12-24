"""Tool CLI / pipe / MCP integration test (spec-17 T7).

Drives the sample game tool (ouroboros_sample_<backend>.exe) on a copy of tests/tool/sample_game:
  A  --batch: requests one per line (status, tree, command, node, capture, save) -> JSON lines on stdout, exit 0,
     logs on stderr, the saved stage file holds the change, the capture is a PNG in the project.
  B  --batch stops at the first failure (exit 1); --keep-going runs every line (exit 1).
  C  command line errors: --attach with no tool open (exit 3), --batch without a project or with a missing file (exit 2).
  D  a hidden normal tool (--hidden, serves the project pipe):
       --attach command + query (history source "cli", status counts the client),
       a separate headless --batch may not save the stage the open tool has (stage_open, T6), a change signal for another stage is ignored,
       --mcp bridges stdio to the open tool: initialize (version negotiation), tools/list, tools/call (query, capture image),
       the stateless 2026-07-28 form; then the tool is stopped and the pipe is gone (--attach exit 3).
  E  --mcp with no tool open serves by itself (hidden window): status says headless, op.open, capture, stdin close -> exit 0.
  F  (same MCP) easy inserts (app requests E18·E19): the stage_command description shows the fragment form, a failed command says why
     (fields under 'fields' -> BAD_VALUE and the right form; missing node), addNode with a child, addPart (value, child kept, twice refused, undo).
  G  (app requests E23-E26): a child added without an id keeps its id and its later edits after save and reopen (addNode, replace); unknown
     fields, unknown parts and values of the wrong kind are refused with the reason and leave the stage alone, a missing asset is a warning;
     the addNode example of the description works as written; setField failures name the wanted form and the node's parts.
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
        # 저장은 저널에 이어 붙임(spec-17 T6): 값은 바탕 옆 저널에
        check(os.path.exists(stage_file + ".journal") and "4.25" in open(stage_file + ".journal", encoding="utf-8").read(), "A saved journal has the value")
        check("[tool]" in err and "[tool]" not in "".join(json.dumps(o) for o in out), "A logs on stderr only")

        # ---- A2: 굽는 스크립트 부품(spec-37 — 굽기 단위 game 의 code/game/parts/glow.yrs, 생성된 registerHardParts). 툴 인스펙터와 같은 칸 기술을 node 질의로 봄:
        #      펼친 struct 칸(range.lo·range.hi)·옛 이름(span.lo 로 넣음)·enum·색·노드 참조, 칸 아님(phase)은 없음, setField 가 반영되고 저장됨
        glow = "00000000000e0007"
        frag = {"stage": 1, "nodes": [{"key": "glowing", "id": glow, "parts": [
            {"type": "Glow", "strength": 2.5, "mode": "FLICKER", "span.lo": 0.125, "range.hi": 0.75, "color": [0.5, 0.25, 1, 1], "source": "@sun"}]}]}
        code, out, err = batch([
            {"id": 1, "op": "command.apply", "args": {"commands": [{"cmd": "insert", "node": glow, "parent": "", "position": 1, "fragment": frag}]}},
            {"id": 2, "op": "query.node", "args": {"id": glow}},
            {"id": 3, "op": "command.apply", "args": {"commands": [{"cmd": "setField", "node": glow, "part": "Glow", "field": "range.lo", "after": 0.375}]}},
            {"id": 4, "op": "query.node", "args": {"id": glow}},
            {"id": 5, "op": "op.save"},
        ])
        check(code == 0 and len(out) == 5 and all(o["ok"] for o in out), "A2 batch exit %s lines %d %s" % (code, len(out), out[-1:] if out else err[-400:]))
        if len(out) == 5:
            parts = [p for p in out[1]["result"]["parts"] if p["type"] == "Glow"]
            check(len(parts) == 1, "A2 Glow part on the node")
            if parts:
                names = [f["name"] for f in parts[0]["fields"]]
                check(names == ["strength", "color", "mode", "range.lo", "range.hi", "source", "halo"], "A2 field names %s" % names)   # curve·phase 는 칸 아님
                vals = {f["name"]: f["value"] for f in parts[0]["fields"]}
                check(abs(vals.get("strength", 0) - 2.5) < 1e-6 and vals.get("mode") == "FLICKER", "A2 values %s" % vals)
                check(abs(vals.get("range.lo", 0) - 0.125) < 1e-6 and abs(vals.get("range.hi", 0) - 0.75) < 1e-6, "A2 nested struct field + old name %s" % vals)
            after = [p for p in out[3]["result"]["parts"] if p["type"] == "Glow"]
            check(after and abs([f for f in after[0]["fields"] if f["name"] == "range.lo"][0]["value"] - 0.375) < 1e-6, "A2 setField on a nested field")
        journal_text = open(stage_file + ".journal", encoding="utf-8").read() if os.path.exists(stage_file + ".journal") else ""
        check("Glow" in journal_text and "range.lo" in journal_text and "phase" not in journal_text, "A2 saved journal has the script part")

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
            # a separate headless CLI may not save the stage the open tool has (spec-17 T6: it would bypass the tool's unsaved edits)
            code, out, err = batch([{"id": 1, "op": "command.apply", "args": {"commands": [{"cmd": "setField", "node": sun, "part": "Light", "field": "intensity", "after": 3.75}]}},
                                    {"id": 2, "op": "op.save"}])
            check(code == 1 and len(out) == 2 and out[1]["error"]["code"] == "stage_open", "D headless save refused while the tool has the stage (exit %s)" % code)
            # the outside-change signal still reaches the open tool (here: a stage it does not have, so it is ignored)
            code, out, _ = attach([{"id": 1, "op": "notify.changed", "args": {"stage": "stages/other.yrstage", "nodes": [sun]}}])
            check(code == 0 and out[0]["result"].get("ignored") is True, "D change signal for another stage ignored")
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

        # ---- F: MCP 로 넣기 쉽게(앱 요청 E18·E19). stage_command 설명에 조각 꼴 예, 실패 결과에 까닭과 바른 꼴, 얕은 addNode·addPart
        r = m.call("tools/list")
        desc = [t["description"] for t in r["result"]["tools"] if t["name"] == "stage_command"][0] if r else ""
        check("no 'fields' object" in desc and "id may be left out" in desc and "addNode" in desc and "addPart" in desc, "F stage_command description shows the fragment form")

        def command(cmds):
            res = m.call("tools/call", {"name": "stage_command", "arguments": {"commands": cmds}})
            return res["result"]["isError"], res["result"]["content"][0]["text"]

        bad = {"stage": 1, "nodes": [{"key": "e18", "parts": [{"type": "Transform", "fields": {"position": [1, 2, 3]}}]}]}
        err_, text = command([{"cmd": "insert", "parent": "", "fragment": bad}])
        check(err_ and "command 0 (insert) failed" in text and "BAD_VALUE" in text and "no 'fields' object" in text, "F E18 failure says why: %s" % text[:300])
        err_, text = command([{"cmd": "setKey", "node": "00000000000fffff", "after": "x"}])
        check(err_ and "node not found" in text, "F E18 missing node says why: %s" % text[:300])
        err_, text = command([{"cmd": "addNode", "parent": "", "key": "e19box", "parts": [{"type": "Transform", "position": [1, 2, 3]}],
                               "children": [{"key": "kid", "parts": [{"type": "Transform", "position": [0, 1, 0]}]}]}])
        check(not err_, "F E19 addNode with a child: %s" % text[:300])
        r = m.call("tools/call", {"name": "stage_query", "arguments": {"op": "query.tree"}})
        nodes = json.loads(r["result"]["content"][0]["text"])["nodes"] if r else []
        box = [i for i, n in enumerate(nodes) if n["key"] == "e19box"]
        kid = [n for n in nodes if n["key"] == "kid"]
        check(box and kid and kid[0]["parent"] == box[0] and nodes[box[0]]["id"], "F E19 addNode placed the node and its child")
        if box:
            bid = nodes[box[0]]["id"]
            err_, text = command([{"cmd": "addPart", "node": bid, "part": {"type": "Spin", "speed": 3}}])
            check(not err_, "F E19 addPart: %s" % text[:300])
            r = m.call("tools/call", {"name": "stage_query", "arguments": {"op": "query.node", "args": {"id": bid}}})
            parts = json.loads(r["result"]["content"][0]["text"])["parts"] if r else []
            spin = [p for p in parts if p["type"] == "Spin"]
            tr = [p for p in parts if p["type"] == "Transform"]
            check(spin and [f for f in spin[0]["fields"] if f["name"] == "speed"][0]["value"] == 3, "F E19 addPart field value")
            check(tr and [f for f in tr[0]["fields"] if f["name"] == "position"][0]["value"] == [1, 2, 3], "F E19 addNode field value kept")
            r = m.call("tools/call", {"name": "stage_query", "arguments": {"op": "query.tree"}})
            nodes2 = json.loads(r["result"]["content"][0]["text"])["nodes"] if r else []
            check([n["key"] for n in nodes2 if n["key"] == "kid"] == ["kid"], "F E19 addPart kept the child")
            err_, text = command([{"cmd": "addPart", "node": bid, "part": {"type": "Spin", "speed": 4}}])
            check(err_ and "already has Spin" in text, "F E19 addPart twice says why: %s" % text[:300])
            r = m.call("tools/call", {"name": "stage_operate", "arguments": {"op": "op.undo"}})
            r = m.call("tools/call", {"name": "stage_query", "arguments": {"op": "query.node", "args": {"id": bid}}})
            parts = json.loads(r["result"]["content"][0]["text"])["parts"] if r else []
            check(not [p for p in parts if p["type"] == "Spin"], "F E19 undo removes the added part")
        code, err = m.close()
        check(code == 0, "E mcp exit on stdin close (got %s)" % code)

        # ---- G: 자식 번호의 저널·거절·까닭(앱 요청 E23~E26)
        def tool(name, arguments):
            res = m.call("tools/call", {"name": name, "arguments": arguments})["result"]
            text = res["content"][0]["text"]
            return res["isError"], (text if res["isError"] else json.loads(text)), text

        def start():
            mcp = Mcp()
            mcp.call("initialize", {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "t7", "version": "1"}})
            return mcp

        def tree():
            return tool("stage_query", {"op": "query.tree"})[1]["nodes"]

        def ids(key):
            return [n["id"] for n in tree() if n["key"] == key]

        def value(node, part, field):
            err_, r, _ = tool("stage_query", {"op": "query.node", "args": {"id": node}})
            for p in [] if err_ else r["parts"]:
                for f in p["fields"]:
                    if p["type"] == part and f["name"] == field:
                        return f["value"]
            return None

        def dot(x):
            return {"key": "g_dot", "parts": [{"type": "Transform2D", "position": [x, 0]}]}

        m = start()
        err_, _, text = tool("stage_operate", {"op": "op.open", "args": {"path": "stages/demo.yrstage"}})
        check(not err_, "G open: %s" % text[:300])
        # E23: 번호 없이 넣은 자식을 고치고 저장
        err_, _, text = tool("stage_command", {"commands": [{"cmd": "addNode", "key": "g_group", "parts": [{"type": "Transform2D"}], "children": [dot(1)]}]})
        check(not err_, "G E23 addNode: %s" % text[:300])
        first = ids("g_dot")
        err_, _, text = tool("stage_command", {"commands": [{"cmd": "setField", "node": first[0], "part": "Transform2D", "field": "position", "after": [7, 8]}]})
        check(not err_, "G E23 setField on the child: %s" % text[:300])
        # 외부 replace 도 같음(다른 갈래)
        tool("stage_command", {"commands": [{"cmd": "addNode", "key": "g_rep", "parts": [{"type": "Transform2D"}]}]})
        rep = ids("g_rep")[0]
        after = {"stage": 1, "nodes": [{"key": "g_rep", "parts": [{"type": "Transform2D"}], "children": [{"key": "g_leaf", "parts": [{"type": "Transform2D"}]}]}]}
        err_, _, text = tool("stage_command", {"commands": [{"cmd": "replace", "node": rep, "after": after}]})
        check(not err_, "G E23 replace: %s" % text[:300])
        leaf = ids("g_leaf")
        check(ids("g_rep") == [rep], "G E23 replace keeps the node id")
        err_, _, text = tool("stage_command", {"commands": [{"cmd": "setField", "node": leaf[0], "part": "Transform2D", "field": "position", "after": [3, 4]}]})
        check(not err_, "G E23 setField on the replaced child: %s" % text[:300])
        err_, _, text = tool("stage_operate", {"op": "op.save"})
        check(not err_, "G E23 save: %s" % text[:300])
        code, err = m.close()
        check(code == 0, "G exit after save (got %s)" % code)

        m = start()
        err_, _, text = tool("stage_operate", {"op": "op.open", "args": {"path": "stages/demo.yrstage"}})
        check(not err_, "G E23 reopen: %s" % text[:300])
        check(ids("g_dot") == first and value(first[0], "Transform2D", "position") == [7, 8], "G E23 addNode child keeps id and edit after reopen: %s -> %s" % (first, ids("g_dot")))
        check(ids("g_leaf") == leaf and value(leaf[0], "Transform2D", "position") == [3, 4], "G E23 replace child keeps id and edit after reopen: %s -> %s" % (leaf, ids("g_leaf")))

        # E24: 모르는 칸·부품, 안 맞는 값은 거절하고 장은 그대로
        before = tree()
        shape = {"type": "Shape", "shape": "ELLIPSE", "size": [30, 40]}
        for what, part, words in [("unknown field", dict(shape, nope=3), ["no field Shape.nope", "size"]),
                                  ("string size", dict(shape, size="big"), ["Shape.size needs an array of 2 numbers", "'big'"]),
                                  ("three numbers", {"type": "Transform2D", "position": [1, 2, 3]}, ["Transform2D.position needs an array of 2 numbers", "3 numbers"]),
                                  ("unknown enum", dict(shape, shape="CIRCLE"), ["Shape.shape needs one of", "'ELLIPSE'"]),
                                  ("unknown part", {"type": "Nope"}, ["no part type 'Nope'"])]:
            frag = {"stage": 1, "nodes": [{"key": "g_bad", "parts": [part]}]}
            for cmd in [{"cmd": "addNode", "key": "g_bad", "parts": [part]}, {"cmd": "insert", "fragment": frag},
                        {"cmd": "addNode", "key": "g_bad", "parts": [], "children": [{"parts": [part]}]}, {"cmd": "replace", "node": rep, "after": frag}]:
                err_, _, text = tool("stage_command", {"commands": [cmd]})
                check(err_ and all(w in text for w in words) and "nothing was applied" in text, "G E24 %s by %s: %s" % (what, cmd["cmd"], text[:300]))
        err_, _, text = tool("stage_command", {"commands": [{"cmd": "addPart", "node": rep, "part": dict(shape, nope=3)}]})
        check(err_ and "no field Shape.nope" in text, "G E24 addPart: %s" % text[:300])
        check(tree() == before, "G E24 refused commands leave the stage alone")
        err_, r, text = tool("stage_command", {"commands": [{"cmd": "addNode", "key": "g_warn", "parts": [{"type": "Transform2D"}, dict(shape, material="nope/none.yrmat")]}]})
        check(not err_ and "ASSET_FAILED" in "".join(r.get("warnings", [])), "G E24 missing asset is a warning: %s" % text[:300])

        # E25: 설명의 addNode 예를 그대로
        r = m.call("tools/list")
        desc = [t["description"] for t in r["result"]["tools"] if t["name"] == "stage_command"][0]
        check("parts:[{type:'Transform2D', position:[10,20]}, {type:'Shape', shape:'ELLIPSE', size:[30,40]}]" in desc, "G E25 description has the real example")
        err_, r, text = tool("stage_command", {"commands": [{"cmd": "addNode", "key": "g_ex", "parts": [{"type": "Transform2D", "position": [10, 20]}, shape]}]})
        check(not err_ and "warnings" not in r, "G E25 the example works: %s" % text[:300])
        ex = ids("g_ex")
        check(ex and value(ex[0], "Shape", "size") == [30, 40] and value(ex[0], "Shape", "shape") == "ELLIPSE", "G E25 example values")

        # E26: setField 실패 답
        for part, field, after, words in [("Shape", "color", "red", ["Shape.color needs an array of 4 numbers", "'red'"]),
                                          ("Shape", "color", [1, 0, 0], ["Shape.color needs an array of 4 numbers", "3 numbers"]),
                                          ("Shape", "colour", [1, 0, 0, 1], ["no field Shape.colour", "strokeColor", "parts of this node: Transform2D, Shape"]),
                                          ("Circle", "color", [1, 0, 0, 1], ["parts of this node: Transform2D, Shape"]),
                                          ("Spin", "speed", 1, ["parts of this node: Transform2D, Shape"])]:
            err_, _, text = tool("stage_command", {"commands": [{"cmd": "setField", "node": ex[0], "part": part, "field": field, "after": after}]})
            check(err_ and all(w in text for w in words), "G E26 %s.%s: %s" % (part, field, text[:400]))
        code, err = m.close()
        check(code == 0, "G mcp exit (got %s)" % code)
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
