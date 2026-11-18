"""Stage journal integration test (spec-17 T6).

Drives the sample game tool (ouroboros_sample_<backend>.exe) headless (--batch) and hidden (--hidden + --attach) on copies of
tests/tool/sample_game:
  A  every command kind (setField number and node reference, setKey, insert, replace, move, group, remove) over two saves:
     the base stage file stays as it was, the journal has a header and one line per undo step with "from";
     reopening replays it (status counts the lines); op.consolidate on it == the same edits consolidated in one run (bytes),
     then the journal is gone.
  B  undo after save -> reverse line (remove undone -> insert with the outside reference back), undo then a new command
     (the dropped saved step is reversed first): consolidated == the plain result (bytes).
  C  broken tail: dropped with a notice, the next save cuts it; base changed outside: journal ignored with a notice and
     kept as it was; a failing line: replay stops there with a notice, the journal is kept, saves write the base;
     bad header: notice; consolidate with no journal.
  D  hidden tool with the stage open: a headless save or consolidate of that stage is refused (stage_open, use --attach) and the
     journal is untouched; --attach edits and saves through the open tool (lines appended, source cli); a line added behind its
     back makes its save fail ("changed by another process"); reopen + op.consolidate over the pipe.
Every tool process this script starts is stopped at the end.

  python tests/tool/journal.py [--config Debug|Release] [--backend vulkan|d3d11|d3d12]

Holds the GPU test lock (tools/yr_gpulock, shared: behaviour test) for the whole run: re-runs itself under the lock. Exit code 0 = all good.
"""

import argparse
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
    env["YR_TEST"] = "1"
    work = tempfile.mkdtemp(prefix="t6journal_")
    settings = os.path.join(work, "settings.json")
    procs = []

    def project(name):
        p = os.path.join(work, name)
        shutil.copytree(os.path.join(ROOT, "tests", "tool", "sample_game"), p)
        return p

    def base(p):
        return os.path.join(p, "assets", "stages", "demo.yrstage")

    def journal(p):
        return base(p) + ".journal"

    def read(path):
        with open(path, "rb") as f:
            return f.read()

    def batch(p, lines, timeout=180):
        path = os.path.join(work, "req.jsonl")
        with open(path, "w", encoding="utf-8") as f:
            f.write("\n".join(json.dumps(l) for l in lines) + "\n")
        r = subprocess.run([exe, "--project", p, "--settings", settings, "--batch", path, "--stage", "stages/demo.yrstage"],
                           capture_output=True, timeout=timeout, env=env)
        out = [json.loads(l) for l in r.stdout.decode("utf-8", "replace").splitlines() if l.strip()]
        return r.returncode, out, r.stderr.decode("utf-8", "replace")

    def attach(p, lines, timeout=60):
        path = os.path.join(work, "att.jsonl")
        with open(path, "w", encoding="utf-8") as f:
            f.write("\n".join(json.dumps(l) for l in lines) + "\n")
        r = subprocess.run([exe, "--project", p, "--attach", "--batch", path], capture_output=True, timeout=timeout, env=env)
        out = [json.loads(l) for l in r.stdout.decode("utf-8", "replace").splitlines() if l.strip()]
        return r.returncode, out

    def apply(*commands):
        return {"id": "c", "op": "command.apply", "args": {"commands": list(commands)}}

    def field(out, part, name):
        for p in out["result"]["parts"]:
            if p["type"] == part:
                for f in p["fields"]:
                    if f["name"] == name:
                        return f["value"]
        return None

    spinner, satellite, sun, ground, watcher = "0000000000000a03", "0000000000000a04", "0000000000000a02", "0000000000000a01", "0000000000000a07"
    extra = "00000000000e0001"
    fragment = {"stage": 1, "nodes": [{"key": "extra", "id": extra, "parts": [{"type": "Transform", "position": [1, 2, 3]}]}]}
    fragment2 = {"stage": 1, "nodes": [{"key": "extra", "id": extra, "parts": [{"type": "Transform", "position": [1, 2, 3]}, {"type": "Spin", "speed": 0.75}]}]}
    first = [
        apply({"cmd": "setField", "node": spinner, "part": "Spin", "field": "speed", "after": 4.25}),
        apply({"cmd": "setField", "node": watcher, "part": "Follow", "field": "target", "after": satellite}),
        apply({"cmd": "setKey", "node": sun, "after": "sunlight"}),
        apply({"cmd": "insert", "node": extra, "parent": "", "position": 1, "fragment": fragment}),
    ]
    second = [
        apply({"cmd": "replace", "node": extra, "what": "addPart Spin", "after": fragment2}),
        apply({"cmd": "move", "node": extra, "toParent": spinner, "toPosition": 0}),
        apply({"cmd": "setField", "node": sun, "part": "Light", "field": "intensity", "after": 3.5},
              {"cmd": "setField", "node": satellite, "part": "Bob", "field": "height", "after": 0.6}),
        apply({"cmd": "remove", "node": ground}),
    ]
    try:
        # ---- A: every kind over two saves, reopen, consolidate == one-run consolidate
        a = project("a")
        original = read(base(a))
        code, out, err = batch(a, first + [{"id": "s", "op": "op.save"}])
        check(code == 0 and all(o["ok"] for o in out), "A first batch exit %s %s" % (code, out[-1:] if out else err[-600:]))
        code, out, err = batch(a, second + [{"id": "s", "op": "op.save"}])
        check(code == 0 and all(o["ok"] for o in out), "A second batch exit %s %s" % (code, out[-1:] if out else err[-600:]))
        check(read(base(a)) == original, "A base untouched by saves")
        lines = read(journal(a)).decode("utf-8").splitlines() if os.path.exists(journal(a)) else []
        check(len(lines) == 1 + len(first) + len(second), "A journal has header + one line per step (%d)" % len(lines))
        if lines:
            head = json.loads(lines[0])
            check(head.get("journal") == 1 and len(head.get("base", "")) == 16, "A header %s" % lines[0])
            body = [json.loads(l) for l in lines[1:]]
            check(all(b.get("from") == "cli" for b in body), "A lines say from cli")
            check([b["cmd"] for b in body] == ["setField", "setField", "setKey", "insert", "replace", "move", "group", "remove"], "A kinds %s" % [b["cmd"] for b in body])
        code, out, _ = batch(a, [{"id": 1, "op": "query.status"}, {"id": 2, "op": "query.node", "args": {"id": spinner}}, {"id": 3, "op": "query.history"}])
        check(code == 0 and out[0]["result"]["journal"]["lines"] == 8 and out[0]["result"]["journal"]["usable"] is True, "A reopen counts journal lines %s" % (out[0]["result"].get("journal") if out else None))
        if code == 0:
            check(field(out[1], "Spin", "speed") == 4.25, "A reopen replays the journal")
            check(len(out[2]["result"]["entries"]) == 8 and out[2]["result"]["dirty"] is False, "A replayed lines are undo steps, not dirty")
        b = project("b")
        code, out, err = batch(b, first + second + [{"id": "k", "op": "op.consolidate"}])
        check(code == 0 and all(o["ok"] for o in out), "A one-run consolidate exit %s %s" % (code, err[-400:]))
        code, out, err = batch(a, [{"id": "k", "op": "op.consolidate"}])
        check(code == 0 and out and out[0]["ok"], "A consolidate exit %s %s" % (code, err[-400:]))
        check(not os.path.exists(journal(a)) and not os.path.exists(journal(b)), "A consolidate removes the journal")
        check(read(base(a)) == read(base(b)) and read(base(a)) != original, "A base + journal == the same edits (bytes)")

        # ---- B: reverse lines
        c = project("c")
        code, out, _ = batch(c, [{"id": "k", "op": "op.consolidate"}])
        plain = read(base(c))
        d = project("d")
        code, out, err = batch(d, [apply({"cmd": "remove", "node": spinner}), {"id": "s", "op": "op.save"}])
        check(code == 0, "B remove + save %s" % err[-300:])
        code, out, err = batch(d, [{"id": "u", "op": "op.undo"}, {"id": "s", "op": "op.save"}])
        check(code == 0 and all(o["ok"] for o in out), "B undo after reopen + save %s" % (out or err[-300:]))
        body = [json.loads(l) for l in read(journal(d)).decode("utf-8").splitlines()[1:]]
        check([x["cmd"] for x in body] == ["remove", "insert"] and body[1].get("links"), "B reverse line is an insert with links %s" % [x["cmd"] for x in body])
        code, out, _ = batch(d, [{"id": "k", "op": "op.consolidate"}])
        check(code == 0 and read(base(d)) == plain, "B remove + undo consolidates to the plain stage (outside reference back)")
        e = project("e")
        batch(e, [apply({"cmd": "setKey", "node": sun, "after": "x1"}), {"id": "s", "op": "op.save"}])
        code, out, err = batch(e, [{"id": "u", "op": "op.undo"}, apply({"cmd": "setKey", "node": sun, "after": "y2"}), {"id": "s", "op": "op.save"}])
        check(code == 0, "B undo + new command + save %s" % err[-300:])
        body = [json.loads(l) for l in read(journal(e)).decode("utf-8").splitlines()[1:]]
        check([(x["cmd"], x.get("after")) for x in body] == [("setKey", "x1"), ("setKey", "sun"), ("setKey", "y2")], "B dropped step reversed first %s" % body)
        f = project("f")
        batch(f, [apply({"cmd": "setKey", "node": sun, "after": "y2"}), {"id": "k", "op": "op.consolidate"}])
        batch(e, [{"id": "k", "op": "op.consolidate"}])
        check(read(base(e)) == read(base(f)), "B branch consolidates to the plain result")

        # ---- C: broken tail, base changed, failing line, bad header
        g = project("g")
        batch(g, [apply({"cmd": "setKey", "node": sun, "after": "t1"}), {"id": "s", "op": "op.save"}])
        good = read(journal(g))
        with open(journal(g), "ab") as fh:
            fh.write(b'{"cmd":"setKey","no')
        code, out, err = batch(g, [{"id": 1, "op": "query.status"}, apply({"cmd": "setKey", "node": sun, "after": "t2"}), {"id": "s", "op": "op.save"}])
        check(code == 0 and "dropped a broken last line" in err, "C broken tail noticed")
        data = read(journal(g))
        check(data.startswith(good) and data.count(b'"no') == data.count(b'"node') and data.endswith(b"\n") and len(data.splitlines()) == 3, "C next save cut the tail")
        h = project("h")
        batch(h, [apply({"cmd": "setKey", "node": sun, "after": "t1"}), {"id": "s", "op": "op.save"}])
        kept = read(journal(h))
        with open(base(h), "ab") as fh:
            fh.write(b"\n")
        code, out, err = batch(h, [{"id": 1, "op": "query.status"}, {"id": 2, "op": "query.tree"}])
        check(code == 0 and "Journal ignored: the stage file changed outside the tool" in err, "C base changed: journal ignored")
        check(code == 0 and out[0]["result"]["journal"]["usable"] is False and not any(n.get("key") == "t1" for n in out[1]["result"]["nodes"]), "C base only")
        check(read(journal(h)) == kept, "C journal kept as it was")
        i = project("i")
        batch(i, [apply({"cmd": "setKey", "node": sun, "after": "t1"}), apply({"cmd": "setKey", "node": spinner, "after": "t2"}), {"id": "s", "op": "op.save"}])
        lines = read(journal(i)).decode("utf-8").splitlines()
        lines.insert(2, json.dumps({"cmd": "setKey", "node": "00000000deadbeef", "before": "a", "after": "b", "from": "human"}))
        bad = ("\n".join(lines) + "\n").encode("utf-8")
        with open(journal(i), "wb") as fh:
            fh.write(bad)
        code, out, err = batch(i, [{"id": 1, "op": "query.tree"}, apply({"cmd": "setKey", "node": watcher, "after": "w"}), {"id": "s", "op": "op.save"}])
        check(code == 0 and "Journal stopped at line 3" in err, "C failing line stops replay with a notice")
        if code == 0:
            keys = [n.get("key") for n in out[0]["result"]["nodes"]]
            check("t1" in keys and "t2" not in keys, "C lines before the failing one were done %s" % keys)
        check(read(journal(i)) == bad and b'"w"' in read(base(i)), "C journal kept, save wrote the base")
        k = project("k")
        with open(journal(k), "wb") as fh:
            fh.write(b'{"journal":9,"base":"0000000000000000"}\n')
        code, out, err = batch(k, [{"id": 1, "op": "query.status"}])
        check(code == 0 and "Journal stopped at line 1: bad header" in err, "C bad header noticed")
        m = project("m")
        code, out, _ = batch(m, [{"id": "k", "op": "op.consolidate"}])
        check(code == 0 and out[0]["ok"] and not os.path.exists(journal(m)), "C consolidate with no journal")

        # ---- D: hidden tool + headless save through the journal
        n = project("n")
        batch(n, [apply({"cmd": "setKey", "node": watcher, "after": "w0"}), {"id": "s", "op": "op.save"}])
        gui = subprocess.Popen([exe, n, "--settings", settings, "--stage", "stages/demo.yrstage", "--hidden"], stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL, env=env)
        procs.append(gui)
        up = False
        deadline = time.time() + 90
        while time.time() < deadline and gui.poll() is None:
            code, out = attach(n, [{"id": 1, "op": "query.status"}])
            if code == 0 and out and out[0]["result"]["stage"] == "stages/demo.yrstage":
                up = True
                break
            time.sleep(0.5)
        check(up, "D tool came up")
        if up:
            check(out[0]["result"]["journal"]["lines"] == 1, "D the open tool replayed the journal")
            # 열린 툴이 같은 장을 연 동안 헤드리스 저장·정리는 거절(--attach 로 — 사용자 2026-11-18)
            before = read(journal(n))
            code, out, err = batch(n, [apply({"cmd": "setField", "node": sun, "part": "Light", "field": "intensity", "after": 3.75}), {"id": "s", "op": "op.save"}])
            check(code == 1 and not out[-1]["ok"] and out[-1]["error"]["code"] == "stage_open" and "use --attach" in out[-1]["error"]["message"],
                  "D headless save refused while the tool has the stage %s" % out[-1:])
            code, out, err = batch(n, [{"id": "k", "op": "op.consolidate"}])
            check(code == 1 and out and out[0]["error"]["code"] == "stage_open", "D headless consolidate refused")
            check(read(journal(n)) == before, "D journal untouched by the refused saves")
            code, out = attach(n, [apply({"cmd": "setField", "node": sun, "part": "Light", "field": "intensity", "after": 3.75}),
                                   apply({"cmd": "setField", "node": spinner, "part": "Spin", "field": "speed", "after": 2.0}), {"id": "s", "op": "op.save"}])
            check(code == 0 and out[-1]["ok"], "D --attach edits and saves through the open tool")
            code, out = attach(n, [{"id": 1, "op": "query.status"}, {"id": 2, "op": "query.history"}])
            check(code == 0 and out[0]["result"]["journal"]["lines"] == 3 and out[1]["result"]["entries"][-1]["source"] == "cli", "D journal lines 3, source cli")
            check(len(read(journal(n)).splitlines()) == 4, "D journal has the three lines")
            with open(journal(n), "ab") as fh:
                fh.write((json.dumps({"cmd": "setKey", "node": sun, "before": "sun", "after": "z", "from": "cli"}) + "\n").encode("utf-8"))
            code, out = attach(n, [apply({"cmd": "setField", "node": spinner, "part": "Spin", "field": "speed", "after": 2.5}), {"id": "s", "op": "op.save"}])
            check(code != 0 and not out[-1]["ok"] and "changed by another process" in out[-1]["error"]["message"], "D save refused after a line behind its back %s" % out[-1:])
            code, out = attach(n, [{"id": "o", "op": "op.open", "args": {"path": "stages/demo.yrstage", "discard": True}}, {"id": "k", "op": "op.consolidate"}])
            check(code == 0 and out[-1]["ok"] and not os.path.exists(journal(n)) and b'"z"' in read(base(n)), "D reopen + consolidate over the pipe")
        gui.terminate()
        try:
            gui.wait(timeout=30)
        except subprocess.TimeoutExpired:
            gui.kill()
    finally:
        for p in procs:
            if p.poll() is None:
                p.kill()
                p.wait(timeout=30)
        shutil.rmtree(work, ignore_errors=True)
    print("journal: %d checks, %d failed" % (CHECKS[0], len(FAILS)), flush=True)
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
