"""Lighting lab smoke and path cycle (spec-27 LL ④d).

Runs the lighting lab app (yerm_lightlab_<backend>.exe, samples/lightlab) hidden on each PC backend:
  smoke   --frames 120: the app ends by itself, exit 0, "[lightlab] frames 120 ... alerts 0" and "exit 0 debug alerts 0".
  cycle   --cycle 8: every selectable path combination is built once (blocked ones are counted, not built), each with the next
          buffer view and motion on; the last line "cycle done: built N views drawn M failed F blocked B alerts A" must have
          N > 0, F = 0 and A = 0, and the app exits 0.
The numbers differ per backend (ray query is vulkan·d3d12 only, so d3d11·gl3 build fewer paths); this script checks only that
nothing failed, not the counts.

  python tests/tool/lightlab.py [--config Debug|Release] [--backends vulkan,d3d11,d3d12,gl3]

Holds the GPU test lock (tools/yr_gpulock, shared: behaviour test) for the whole run: re-runs itself under the lock.
Exit code 0 = all good.
"""

import argparse
import os
import re
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
SMOKE_TIMEOUT = 300
CYCLE_TIMEOUT = 900


def run(exe, args, timeout, env):
    try:
        r = subprocess.run([exe] + args, capture_output=True, timeout=timeout, env=env, cwd=os.path.dirname(exe))
    except subprocess.TimeoutExpired:
        return None, ""
    return r.returncode, (r.stdout + r.stderr).decode("utf-8", "replace")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default="Debug")
    ap.add_argument("--backends", default="vulkan,d3d11,d3d12,gl3")
    ap.add_argument("--inner", action="store_true")
    args = ap.parse_args()
    build = "windows-release" if args.config.lower() == "release" else "windows-debug"
    backends = [b for b in args.backends.split(",") if b]
    exes = {b: os.path.join(ROOT, "build", build, "bin", args.config, "yerm_lightlab_%s.exe" % b) for b in backends}
    missing = [e for e in exes.values() if not os.path.exists(e)]
    if missing:
        print("missing", " ".join(missing))
        return 2
    if not args.inner:
        lock = os.path.join(ROOT, "build", "tools", "yr_gpulock", "bin", "yr_gpulock.exe")
        return subprocess.call([lock, "--lock-shared", "--", sys.executable, os.path.abspath(__file__), "--config", args.config,
                                "--backends", ",".join(backends), "--inner"])

    env = dict(os.environ)
    env["VK_LOADER_LAYERS_DISABLE"] = "~implicit~"
    env["YR_TEST"] = "1"   # 디버그 알림 창 없이 로그만(yr_app_main.cpp)
    fails = 0
    for b in backends:
        rc, out = run(exes[b], ["--hidden", "--frames", "120"], SMOKE_TIMEOUT, env)
        m = re.search(r"\[lightlab\] frames 120 backend \S+ alerts (\d+)", out)
        ok = rc == 0 and m is not None and m.group(1) == "0" and "[lightlab] exit 0 debug alerts 0" in out
        print("%-4s %-7s smoke  exit %s alerts %s" % ("ok" if ok else "FAIL", b, "timeout" if rc is None else rc, m.group(1) if m else "-"))
        fails += 0 if ok else 1
        rc, out = run(exes[b], ["--hidden", "--cycle", "8"], CYCLE_TIMEOUT, env)
        m = re.search(r"cycle done: built (\d+) views drawn (\d+) failed (\d+) blocked (\d+) alerts (\d+)", out)
        ok = rc == 0 and m is not None and int(m.group(1)) > 0 and m.group(3) == "0" and m.group(5) == "0"
        print("%-4s %-7s cycle  exit %s %s" % ("ok" if ok else "FAIL", b, "timeout" if rc is None else rc,
                                              ("built %s views %s failed %s blocked %s alerts %s" % m.groups()) if m else "no cycle line"))
        if not ok:
            for line in out.splitlines():
                if "FAILED" in line or "DEBUG ALERT" in line or "setup failed" in line:
                    print("     ", line.strip()[:300])
        fails += 0 if ok else 1
    print("lightlab: %d backends, %d failed" % (len(backends), fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
