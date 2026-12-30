"""App repository form test (spec-50 SM, app request E27).

An app repository takes the engine as a submodule (add_subdirectory) and makes its apps with yr_add_app (cmake/YrApp.cmake): the engine
sources are compiled in the app's own directory, not under src/. This writes the smallest such repository in build/app_repo/src (the
engine is this checkout) and, for the module options (OPTIONS below) all ON and all OFF:
  1. configures (no engine targets: YERM_ENGINE_TARGETS is OFF in this form) and builds hello_<backend> - compile and link
  2. the app source sees the module definitions (YR_<MODULE> of each YERM_<MODULE>) exactly when the options are ON
     (#error otherwise); the link fails when a module's empty script API table meets the real one
  3. runs it with a hidden window for three frames -> "[hello] ok", exit 0
  4. YERM_MODULES (spec-61 Z2), configure only, one build folder in turn: presets, module names, ',' and ';', an unknown name (fails),
     an empty list (back to the options); the app side sees the same YERM_<MODULE> values
The two forms build at the same time, each with half of the cores, in build/app_repo/<on|off>-<backend>-<config> (kept: later runs
build only what changed, about ten seconds; the first run compiles the engine twice - three to six minutes, by the load of the machine).

  python tests/tool/app_repo.py [--config Debug|Release] [--backend vulkan|d3d11|d3d12|gl3] [--modules on|off|both|list]

Needs Visual Studio and the host tools in the global folder (scripts/tools.bat). Only running the app holds the GPU test lock
(tools/yr_gpulock, shared: behaviour test). Exit code 0 = all good.
"""

import argparse
import os
import subprocess
import sys
import threading
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT = os.path.join(ROOT, "build", "app_repo")
OPTIONS = ["YERM_GLTF_IMPORT", "YERM_PHYSICS2D", "YERM_PHYSICS3D", "YERM_TEXTURE_TRANSCODE", "YERM_AUDIO", "YERM_LIGHT2D", "YERM_LIGHT3D_ADVANCED",
           "YERM_SCRIPT_RUNTIME", "YERM_EFFECT", "YERM_VOICE", "YERM_HAIR"]
FAILS = []
CHECKS = [0]
GUARD = threading.Lock()

TOP = """cmake_minimum_required(VERSION 3.21)
project(yerm_app_repo C CXX)
add_subdirectory("%s" engine)
add_subdirectory(apps/hello)
set(_seen "")
foreach(m GLTF_IMPORT PHYSICS2D PHYSICS3D TEXTURE_TRANSCODE AUDIO LIGHT2D LIGHT3D_ADVANCED SCRIPT_RUNTIME EFFECT VOICE HAIR)
    if(YERM_${m})
        list(APPEND _seen ${m})
    endif()
endforeach()
message(STATUS "app sees: ${_seen}")
"""

ALL = "GLTF_IMPORT;PHYSICS2D;PHYSICS3D;TEXTURE_TRANSCODE;AUDIO;LIGHT2D;LIGHT3D_ADVANCED;SCRIPT_RUNTIME;EFFECT;VOICE;HAIR"
LISTS = [("MIN2D", ""), ("BASE3D;PHYSICS3D", "PHYSICS3D;TEXTURE_TRANSCODE;AUDIO"), ("LIGHT2D,AUDIO", "AUDIO;LIGHT2D"), ("BASE3D,LIGHT3D_ADVANCED", "TEXTURE_TRANSCODE;AUDIO;LIGHT3D_ADVANCED"), ("ALL", ALL),
         ("MIN3D", None), ("", ALL)]   # (YERM_MODULES, modules on - None: the configure fails)


APP = "yr_add_app(hello SOURCES hello.cpp BACKENDS %s)\ntarget_compile_definitions(hello_%s PRIVATE EXPECT_MODULES=${EXPECT_MODULES})\n"

HELLO = """#include "core/yr_app_entry.h"
#include "core/yr_app.h"
#include "core/yr_log.h"
#include "core/yr_update.h"
#include "platform/yr_gui.h"
#include <cstdio>

#if EXPECT_MODULES
#if !defined(YR_GLTF_IMPORT) || !defined(YR_PHYSICS2D) || !defined(YR_PHYSICS3D) || !defined(YR_TEXTURE_TRANSCODE) || !defined(YR_AUDIO) || \
    !defined(YR_LIGHT2D) || !defined(YR_LIGHT3D_ADVANCED) || !defined(YR_SCRIPT_RUNTIME) || !defined(YR_EFFECT) || !defined(YR_VOICE) || \\
    !defined(YR_HAIR)
#error "a module option is ON but its definition does not reach the app"
#endif
#elif defined(YR_GLTF_IMPORT) || defined(YR_PHYSICS2D) || defined(YR_PHYSICS3D) || defined(YR_TEXTURE_TRANSCODE) || defined(YR_AUDIO) || \
    defined(YR_LIGHT2D) || defined(YR_LIGHT3D_ADVANCED) || defined(YR_SCRIPT_RUNTIME) || defined(YR_EFFECT) || defined(YR_VOICE) || defined(YR_HAIR)
#error "a module option is OFF but its definition reaches the app"
#endif

namespace {
    class Hello final : public yr::Updatee {
        int frames = 0;
        void update(yr::Duration) override {
            if (++frames == 3) {
                YR_LOG("[hello] ok\\n");
                yr::Window::getMainWindow().close();
            }
        }
    };
}

namespace yr::app {
    WindowCreationOptions windowOptions(int, char**) {
        WindowCreationOptions o{};
        o.hidden = true;
        std::snprintf(o.titleu8, sizeof(o.titleu8), "%s", "hello");
        return o;
    }

    void start(int, char**) {
        Hello* a = new Hello();
        Context::callOnTerminate([a] { delete a; });
    }

    int exitCode() { return 0; }
}
"""


def check(ok, what):
    with GUARD:
        CHECKS[0] += 1
        if not ok:
            FAILS.append(what)
            print("FAIL", what, flush=True)


def write(path, text):
    """Leaves an unchanged file alone (its time drives the rebuild)."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if os.path.isfile(path) and open(path, encoding="utf-8", newline="").read() == text:
        return
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(text)


def find_vs():
    vswhere = os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"), "Microsoft Visual Studio", "Installer", "vswhere.exe")
    r = subprocess.run([vswhere, "-latest", "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                        "-property", "installationPath", "-utf8"], capture_output=True, timeout=60)
    return r.stdout.decode("utf-8").strip().splitlines()[0]


def step(vs, line, timeout):
    vcvars = os.path.join(vs, "VC", "Auxiliary", "Build", "vcvars64.bat")
    env = dict(os.environ)
    env["VSLANG"] = "1033"
    p = subprocess.Popen('cmd /d /s /c "chcp 65001 >nul && "%s" >nul && %s"' % (vcvars, line), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)
    try:
        out = p.communicate(timeout=timeout)[0]
    except subprocess.TimeoutExpired:
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(p.pid)], capture_output=True)   # this step's own children (ninja, cl)
        out = p.communicate()[0]
        return False, "timed out after %d s\n" % timeout + out.decode("utf-8", "replace")
    return p.returncode == 0, out.decode("utf-8", "replace")


def tail(text):
    lines = [l for l in text.splitlines() if "error" in l.lower() and not l.startswith("[")] or text.splitlines()
    return "\n".join(l[:300] for l in lines[-12:])


def form(vs, on, args, jobs):
    name = "on" if on else "off"
    t0 = time.time()
    cm = os.path.join(vs, "Common7", "IDE", "CommonExtensions", "Microsoft", "CMake")
    cmake, ninja = os.path.join(cm, "CMake", "bin", "cmake.exe"), os.path.join(cm, "Ninja", "ninja.exe")
    build = os.path.join(OUT, "%s-%s-%s" % (name, args.backend, args.config.lower()))
    options = " ".join("-D%s=%s" % (o, "ON" if on else "OFF") for o in OPTIONS)
    ok, out = step(vs, '"%s" -S "%s" -B "%s" -G Ninja "-DCMAKE_MAKE_PROGRAM=%s" -DCMAKE_BUILD_TYPE=%s -DEXPECT_MODULES=%d %s'
                   % (cmake, os.path.join(OUT, "src"), build, ninja, args.config, on, options), 300)
    check(ok, "%s configure\n%s" % (name, tail(out) if not ok else ""))
    if not ok:
        return
    ok, out = step(vs, '"%s" --build "%s" --target hello_%s -j %d' % (cmake, build, args.backend, jobs), 1200)
    check(ok, "%s build\n%s" % (name, tail(out) if not ok else ""))
    if not ok:
        return
    exe = os.path.join(build, "bin", args.config, "hello_%s.exe" % args.backend)
    check(os.path.isfile(exe), "%s exe %s" % (name, exe))
    if not os.path.isfile(exe):
        return
    env = dict(os.environ)
    env["VK_LOADER_LAYERS_DISABLE"] = "~implicit~"
    env["YR_TEST"] = "1"   # debug alerts: log and go on (no dialog)
    lock = os.path.join(ROOT, "build", "tools", "yr_gpulock", "bin", "yr_gpulock.exe")
    try:
        r = subprocess.run([lock, "--lock-shared", "--", exe], capture_output=True, timeout=600, env=env, cwd=os.path.dirname(exe))
        out = (r.stdout + r.stderr).decode("utf-8", "replace")
        check(r.returncode == 0 and "[hello] ok" in out, "%s run: exit %s\n%s" % (name, r.returncode, out[-1500:]))
    except subprocess.TimeoutExpired:
        check(False, "%s run: timed out" % name)
    print("%s: %.0f s" % (name, time.time() - t0), flush=True)


def lists(vs, args):
    t0 = time.time()
    cm = os.path.join(vs, "Common7", "IDE", "CommonExtensions", "Microsoft", "CMake")
    cmake, ninja = os.path.join(cm, "CMake", "bin", "cmake.exe"), os.path.join(cm, "Ninja", "ninja.exe")
    build = os.path.join(OUT, "list-%s-%s" % (args.backend, args.config.lower()))
    for value, want in LISTS:
        ok, out = step(vs, '"%s" -S "%s" -B "%s" -G Ninja "-DCMAKE_MAKE_PROGRAM=%s" -DCMAKE_BUILD_TYPE=%s -DEXPECT_MODULES=0 "-DYERM_MODULES=%s"'
                       % (cmake, os.path.join(OUT, "src"), build, ninja, args.config, value), 300)
        got = [l.split(":", 1)[1].strip() for l in out.splitlines() if l.startswith(("-- yerm modules:", "-- app sees:"))]
        if want is None:
            check(not ok and "unknown name '%s'" % value in out, "list %s is refused\n%s" % (value, tail(out)))
        else:
            check(ok and got == [want, want], "list '%s': %s, want %s\n%s" % (value, got, want, "" if ok else tail(out)))
    print("list: %.0f s" % (time.time() - t0), flush=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default="Debug", choices=["Debug", "Release"])
    ap.add_argument("--backend", default="d3d11", choices=["vulkan", "d3d11", "d3d12", "gl3"])
    ap.add_argument("--modules", default="both", choices=["on", "off", "both", "list"])
    args = ap.parse_args()
    src = os.path.join(OUT, "src")
    write(os.path.join(src, "CMakeLists.txt"), TOP % ROOT.replace("\\", "/"))
    write(os.path.join(src, "apps", "hello", "CMakeLists.txt"), APP % (args.backend, args.backend))
    write(os.path.join(src, "apps", "hello", "hello.cpp"), HELLO)
    vs = find_vs()
    forms = {"on": [True], "off": [False], "both": [True, False], "list": []}[args.modules]
    jobs = max(1, (os.cpu_count() or 2) // max(1, len(forms)))
    threads = [threading.Thread(target=form, args=(vs, on, args, jobs)) for on in forms]
    listing = args.modules in ("both", "list")
    if listing:
        threads.append(threading.Thread(target=lists, args=(vs, args)))
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    want = 4 * len(forms) + (len(LISTS) if listing else 0)
    if not FAILS and CHECKS[0] != want:   # a form that died early is not a pass
        FAILS.append("checks")
        print("FAIL only %d of %d checks ran" % (CHECKS[0], want), flush=True)
    print("app_repo: %d checks, %d failed" % (CHECKS[0], len(FAILS)), flush=True)
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
