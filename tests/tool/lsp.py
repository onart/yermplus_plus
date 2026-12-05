"""Yrs language server test (spec-37 JId).

Drives `yr_scripting --lsp` over stdio (Content-Length framing) on copies of tests/tool/sample_game:
  A  initialize: full text sync, completion on '.' and ':', definition, semantic tokens (legend = the extension's).
  B  first open with no --stub-dir: the server makes <project>/.yrs/stubs (one stub per referenced unit/engine module),
     the clean sample has no diagnostics.
  C  semantic tokens of orbit.yrs: part, fields, parameters, local, Entity method, namespace, C++ type, static method.
  D  completion: `self.` (Entity methods), `yr::` (stub types), `yr::quat::` (static methods, no operators, no duplicates),
     names in scope (fields, parameters, the part).
  E  definition: a field, a parameter-free field use, a local (into orbit.yrs), a C++ type and a static method (into the engine header at its line).
  F  a broken edit publishes diagnostics and the rest still colors (parser recovery); restoring clears them; an unknown method -> -32601.
  J  an engine C++ type from a module the file does not `use` -> the error names the module; with the use a local is fine,
     a field still needs @transient (C++ types are opaque).
  I  a loose .yrs outside any project is read on its own: its error is published and it still colors; the project file is unaffected.
  G  a second server on a fresh copy with --stub-dir = the first cache: no .yrs made there, the engine definition still resolves.
  H  stub freshness: a stub older than its header and a stub that does not read are both made again.
  shutdown + exit -> exit code 0 for every server.

  python tests/tool/lsp.py

Builds build/tools/yr_scripting first (vswhere -> vcvars64 -> cmake --build). No GPU: no lock. Exit code 0 = all good.
"""

import json
import os
import queue
import shutil
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
FAILS = []
CHECKS = [0]
TOKEN_TYPES = ['namespace', 'type', 'class', 'enum', 'struct', 'parameter', 'variable', 'property', 'enumMember', 'function', 'method']
TIMEOUT = 120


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


def build_tool():
    vs = find_vs()
    cm = os.path.join(vs, "Common7", "IDE", "CommonExtensions", "Microsoft", "CMake")
    cmake, ninja = os.path.join(cm, "CMake", "bin", "cmake.exe"), os.path.join(cm, "Ninja", "ninja.exe")
    vcvars = os.path.join(vs, "VC", "Auxiliary", "Build", "vcvars64.bat")
    src, build = os.path.join(ROOT, "tools", "yr_scripting"), os.path.join(ROOT, "build", "tools", "yr_scripting")
    line = '"%s" >nul' % vcvars
    if not os.path.isfile(os.path.join(build, "CMakeCache.txt")):
        line += ' && "%s" -S "%s" -B "%s" -G Ninja "-DCMAKE_MAKE_PROGRAM=%s"' % (cmake, src, build, ninja)
    line += ' && "%s" --build "%s" --target yr_scripting' % (cmake, build)
    r = subprocess.run('cmd /d /s /c "%s"' % line, capture_output=True, timeout=1200, shell=False)
    if r.returncode != 0:
        print(r.stdout.decode("utf-8", "replace")[-3000:])
    return r.returncode == 0


def to_uri(path):
    p = os.path.abspath(path).replace("\\", "/")
    return "file:///" + p[0].lower() + "%3A" + p[2:]


def uri_path(uri):
    p = uri[len("file:///"):].replace("%3A", ":").replace("%3a", ":")
    return os.path.normcase(os.path.abspath(p))


class Server:
    """One `yr_scripting --lsp` process; a reader thread queues every message."""

    def __init__(self, exe, args=()):
        self.p = subprocess.Popen([exe, "--lsp"] + list(args), stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.q = queue.Queue()
        self.next_id = 1
        self.diags = {}   # uri -> last published list
        self.logs = []
        threading.Thread(target=self._read, daemon=True).start()
        threading.Thread(target=self._drain_err, daemon=True).start()

    def _read(self):
        out = self.p.stdout
        while True:
            head = b""
            while not head.endswith(b"\r\n\r\n"):
                c = out.read(1)
                if not c:
                    self.q.put(None)
                    return
                head += c
            n = 0
            for h in head.split(b"\r\n"):
                if h.lower().startswith(b"content-length:"):
                    n = int(h.split(b":")[1])
            self.q.put(json.loads(out.read(n).decode("utf-8")))

    def _drain_err(self):
        for _ in self.p.stderr:
            pass

    def send(self, obj):
        b = json.dumps(obj).encode("utf-8")
        self.p.stdin.write(b"Content-Length: %d\r\n\r\n" % len(b) + b)
        self.p.stdin.flush()

    def notify(self, method, params):
        self.send({"jsonrpc": "2.0", "method": method, "params": params})

    def request(self, method, params):
        rid = self.next_id
        self.next_id += 1
        self.send({"jsonrpc": "2.0", "id": rid, "method": method, "params": params})
        end = time.time() + TIMEOUT
        while True:
            m = self.q.get(timeout=max(1, end - time.time()))
            if m is None:
                raise RuntimeError("server closed stdout during %s" % method)
            if m.get("id") == rid:
                return m
            if m.get("method") == "textDocument/publishDiagnostics":
                self.diags[m["params"]["uri"]] = m["params"]["diagnostics"]
            elif m.get("method") == "window/logMessage":
                self.logs.append(m["params"]["message"])

    def stop(self):
        r = self.request("shutdown", None)
        self.notify("exit", None)
        try:
            return r, self.p.wait(30)
        except subprocess.TimeoutExpired:
            self.p.kill()
            return r, None


class Doc:
    def __init__(self, server, path):
        self.s, self.path, self.uri = server, path, to_uri(path)
        with open(path, encoding="utf-8", newline="") as f:
            self.text = f.read()
        self.version = 1
        server.notify("textDocument/didOpen", {"textDocument": {"uri": self.uri, "languageId": "yrs", "version": 1, "text": self.text}})

    def change(self, text):
        self.text = text
        self.version += 1
        self.s.notify("textDocument/didChange", {"textDocument": {"uri": self.uri, "version": self.version}, "contentChanges": [{"text": text}]})

    def at(self, sub, k=0):
        for i, line in enumerate(self.text.split("\n")):
            j = line.find(sub)
            if j >= 0:
                return i, j + k
        raise RuntimeError("not in %s: %s" % (self.path, sub))

    def tokens(self):
        r = self.s.request("textDocument/semanticTokens/full", {"textDocument": {"uri": self.uri}})
        d = r["result"]["data"]
        lines = self.text.split("\n")
        out, ln, ch = [], 0, 0
        for i in range(0, len(d), 5):
            ln += d[i]
            ch = ch + d[i + 1] if d[i] == 0 else d[i + 1]
            out.append((lines[ln][ch:ch + d[i + 2]], TOKEN_TYPES[d[i + 3]]))
        return out

    def complete(self, pos):
        r = self.s.request("textDocument/completion", {"textDocument": {"uri": self.uri}, "position": {"line": pos[0], "character": pos[1]}})
        return [x["label"] for x in (r.get("result") or [])]

    def define(self, pos):
        r = self.s.request("textDocument/definition", {"textDocument": {"uri": self.uri}, "position": {"line": pos[0], "character": pos[1]}})
        return r.get("result")

    def diagnostics(self):
        self.s.request("textDocument/semanticTokens/full", {"textDocument": {"uri": self.uri}})   # a reply after the publish
        return self.s.diags.get(self.uri)


def line_of(path, line):
    with open(path, encoding="utf-8", errors="replace") as f:
        lines = f.read().split("\n")
    return lines[line] if 0 <= line < len(lines) else ""


def def_in_header(d, name, header, what):
    ok = bool(d) and uri_path(d["uri"]).endswith(os.path.normcase(header))
    check(ok, "%s: definition in %s (%s)" % (what, header, d and d.get("uri")))
    check(bool(d) and "/../" not in d["uri"] and "%5C" not in d["uri"].upper(), "%s: definition uri has no .. or backslash (%s)" % (what, d and d.get("uri")))
    if ok:
        check(name in line_of(uri_path(d["uri"]), d["range"]["start"]["line"]), "%s: header line names %s" % (what, name))


def stubs_in(folder):
    if not os.path.isdir(folder):
        return []
    return sorted(n for n in os.listdir(folder) if n.endswith(".yrstub"))


def main():
    t0 = time.time()
    if not build_tool():
        print("FAIL build yr_scripting")
        return 1
    print("build %.1fs" % (time.time() - t0), flush=True)
    exe = os.path.join(ROOT, "build", "tools", "yr_scripting", "bin", "yr_scripting.exe")
    tmp = tempfile.mkdtemp(prefix="yrs_lsp_")
    try:
        one, two = os.path.join(tmp, "one"), os.path.join(tmp, "two")
        # .yrs: an editor opened on the sample leaves its stub cache there (git-ignored) — the copies start without one
        shutil.copytree(os.path.join(ROOT, "tests", "tool", "sample_game"), one, ignore=shutil.ignore_patterns(".yrs"))
        shutil.copytree(os.path.join(ROOT, "tests", "tool", "sample_game"), two, ignore=shutil.ignore_patterns(".yrs"))
        cache = os.path.join(one, ".yrs", "stubs")

        # ---- A initialize
        s = Server(exe)
        caps = s.request("initialize", {"processId": os.getpid(), "rootUri": None, "capabilities": {}})["result"]["capabilities"]
        sync = caps.get("textDocumentSync")
        check(sync == 1 or (isinstance(sync, dict) and sync.get("change") == 1), "A full text sync")
        trig = (caps.get("completionProvider") or {}).get("triggerCharacters") or []
        check("." in trig and ":" in trig, "A completion triggers . and :")
        check(bool(caps.get("definitionProvider")), "A definition provider")
        sem = caps.get("semanticTokensProvider") or {}
        check((sem.get("legend") or {}).get("tokenTypes") == TOKEN_TYPES, "A semantic token legend = extension legend")
        check(bool(sem.get("full")), "A semantic tokens full")
        s.notify("initialized", {})

        # ---- B first open makes the stub cache
        t1 = time.time()
        orbit = Doc(s, os.path.join(one, "code", "game", "parts", "orbit.yrs"))
        check(orbit.diagnostics() == [], "B clean orbit.yrs has no diagnostics (%s)" % s.diags.get(orbit.uri))
        made = stubs_in(cache)
        print("first open %.1fs, stubs %s" % (time.time() - t1, made), flush=True)
        for n in ("game", "math", "scene"):
            check(n + ".yrstub" in made, "B cache has %s.yrstub" % n)

        # ---- C semantic tokens
        toks = orbit.tokens()
        for pair in [("Orbit", "class"), ("speed", "property"), ("axis", "property"), ("angle", "property"), ("dt", "parameter"),
                     ("self", "parameter"), ("t", "variable"), ("getComponent", "method"), ("yr", "namespace"), ("quat", "type"),
                     ("rotation", "method")]:
            check(pair in toks, "C token %s:%s" % pair)
        check(("yr", "type") not in toks and ("quat", "namespace") not in toks, "C yr/quat not swapped")

        # ---- D completion
        c = orbit.complete(orbit.at("self.getComponent", 5))
        for n in ("getComponent", "addComponent", "removeComponent", "isAlive", "destroy"):
            check(n in c, "D self. has %s" % n)
        c = orbit.complete(orbit.at("yr::quat", 4))
        check("quat" in c and "StageTransform" in c, "D yr:: has quat and StageTransform (%d)" % len(c))
        check(len(c) == len(set(c)), "D yr:: no duplicate labels")
        c = orbit.complete(orbit.at("quat::rotation", 6))
        check("rotation" in c, "D yr::quat:: has rotation")
        check(not any(x.startswith("operator") for x in c), "D yr::quat:: has no operators")
        check(len(c) == len(set(c)), "D yr::quat:: no duplicate labels")
        c = orbit.complete(orbit.at("angle += ", 0))
        for n in ("speed", "axis", "angle", "dt", "self", "Orbit"):
            check(n in c, "D scope has %s" % n)
        check("t" not in c, "D scope before the local has no t")
        last = len(orbit.text.rstrip("\n").split("\n")) - 1
        c = orbit.complete((last, 0))
        check("speed" in c and "dt" not in c and "t" not in c, "D after the method: fields, no parameters or locals")

        # ---- E definition
        decl = orbit.at("speed = 1")[0]
        d = orbit.define(orbit.at("speed * dt", 1))
        check(bool(d) and uri_path(d["uri"]) == os.path.normcase(orbit.path) and d["range"]["start"]["line"] == decl, "E speed -> field line %d (%s)" % (decl, d))
        d = orbit.define(orbit.at("axis, angle", 1))
        check(bool(d) and d["range"]["start"]["line"] == orbit.at("vec3 axis")[0], "E axis -> field (%s)" % d)
        d = orbit.define(orbit.at("t.transform", 0))
        check(bool(d) and d["range"]["start"]["line"] == orbit.at("auto t")[0], "E t -> local (%s)" % d)
        def_in_header(orbit.define(orbit.at("rotation(axis", 2)), "rotation", "yr_math.h", "E rotation")
        def_in_header(orbit.define(orbit.at("StageTransform", 3)), "StageTransform", "yr_stage_scene.h", "E StageTransform")
        d = orbit.define(orbit.at("yr::StageTransform", 1))
        check(d is None, "E namespace segment yr has no definition (%s)" % d)
        def_in_header(orbit.define(orbit.at("quat::rotation", 1)), "quat", "yr_math.h", "E middle segment quat")

        # ---- F broken edit, recovery, restore
        good = orbit.text
        orbit.change(good.replace("angle += speed * dt;", "angle += ;\n        float q = speed.;"))
        bad = orbit.diagnostics()
        check(bool(bad) and len(bad) >= 2, "F broken edit publishes diagnostics (%s)" % bad)
        check(all("range" in x and x.get("message") for x in (bad or [])), "F diagnostics have range and message")
        check(("Orbit", "class") in orbit.tokens(), "F still colors after the error")
        orbit.change(good)
        check(orbit.diagnostics() == [], "F restore clears diagnostics")

        # ---- J an engine C++ type from a module the file does not `use`: the error names the module
        local = good.replace("angle += speed * dt;", "angle += speed * dt;\n        yr::AlphaBlend blend;")
        orbit.change(local)
        jd = orbit.diagnostics() or []
        check(len(jd) == 1 and "use asset;" in jd[0]["message"], "J missing use names the module (%s)" % jd)
        orbit.change(local.replace("use math;", "use math;\nuse asset;"))
        check(orbit.diagnostics() == [], "J with use asset a local of the C++ type is fine")
        orbit.change(local.replace("use math;", "use math;\nuse asset;").replace("    @transient float angle = 0;", "    @transient float angle = 0;\n    yr::AlphaBlend kept;"))
        jd = orbit.diagnostics() or []
        check(len(jd) == 1 and "@transient" in jd[0]["message"], "J a C++ field without @transient is an error (%s)" % jd)
        orbit.change(good)
        check(orbit.diagnostics() == [], "J restore clears diagnostics")
        # ---- I a loose file outside any project: parsed on its own, with recovery
        loose_dir = os.path.join(tmp, "loose")
        os.makedirs(loose_dir)
        loose_path = os.path.join(loose_dir, "loose.yrs")
        with open(loose_path, "w", encoding="utf-8", newline="") as f:
            f.write("part Loose {\n    float v = 1;\n    void update(float dt, Entity self) {\n        v = ;\n    }\n}\n")
        loose = Doc(s, loose_path)
        ld = loose.diagnostics()
        check(bool(ld) and ld[0]["range"]["start"]["line"] == 3, "I loose broken file has a diagnostic on line 4 (%s)" % ld)
        lt = loose.tokens()
        check(("Loose", "class") in lt and ("v", "property") in lt, "I loose file still colors after the error")
        check(orbit.diagnostics() == [], "I orbit.yrs unaffected by the loose file")
        r = s.request("yrs/nothing", {})
        check((r.get("error") or {}).get("code") == -32601, "F unknown method -> -32601")
        r, rc = s.stop()
        check("error" not in r and rc == 0, "A shutdown/exit rc 0 (%s)" % rc)

        # ---- G --stub-dir on a fresh copy
        s = Server(exe, ["--stub-dir", cache])
        s.request("initialize", {"processId": os.getpid(), "rootUri": None, "capabilities": {}})
        s.notify("initialized", {})
        t1 = time.time()
        orbit2 = Doc(s, os.path.join(two, "code", "game", "parts", "orbit.yrs"))
        check(orbit2.diagnostics() == [], "G clean with --stub-dir")
        print("open with --stub-dir %.1fs" % (time.time() - t1), flush=True)
        check(stubs_in(os.path.join(two, ".yrs", "stubs")) == [], "G --stub-dir makes no .yrs cache")
        def_in_header(orbit2.define(orbit2.at("rotation(axis", 2)), "rotation", "yr_math.h", "G rotation")
        _, rc = s.stop()
        check(rc == 0, "G exit rc 0")

        # ---- H freshness: old stub and unreadable stub are made again
        game, math = os.path.join(cache, "game.yrstub"), os.path.join(cache, "math.yrstub")
        os.utime(game, (1000000000, 1000000000))
        with open(math, "w", encoding="utf-8") as f:
            f.write("not a stub")
        s = Server(exe)
        s.request("initialize", {"processId": os.getpid(), "rootUri": None, "capabilities": {}})
        s.notify("initialized", {})
        orbit3 = Doc(s, os.path.join(one, "code", "game", "parts", "orbit.yrs"))
        check(orbit3.diagnostics() == [], "H clean after remaking stubs")
        check(os.path.getmtime(game) > 1000000000 + 1, "H old game.yrstub made again")
        check(os.path.getsize(math) > 1000, "H unreadable math.yrstub made again")
        check("rotation" in orbit3.complete(orbit3.at("quat::rotation", 6)), "H yr::quat:: from the remade stub")
        _, rc = s.stop()
        check(rc == 0, "H exit rc 0")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print("checks %d, fails %d, %.1fs" % (CHECKS[0], len(FAILS), time.time() - t0))
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
