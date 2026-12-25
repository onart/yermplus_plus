#!/usr/bin/env python3
"""모듈별 코드 색인(spec-64 IX). 모듈 = STRUCTURE.txt 의 노드.

  python scripts/codeindex.py names [경로...] [--build <폴더>] [--jobs N]

names  이름 규칙 검사. 경로(파일·폴더)를 안 주면 src tool tools samples 모두.
  - 심볼 이름   규칙은 .clang-tidy(정본). 번역 단위마다 clang-tidy 를 한 번 돌림.
  - 멤버 끝 _   비공개·보호 멤버가 한 파일 안에서 두 꼴이면 적은 쪽을 보고(축 2-2).
  - 파일        yr_ 로 시작(samples 뺌), 헤더 가드는 <파일 이름>_H_, 매크로는 YR_·YERM_ 로 시작(MACRO_OK 는 예외).
  도구는 Visual Studio 의 clang 부품(clang-tidy). 없으면 심볼 검사를 건너뛰고 알립니다(YR_LLVM 폴더가 있으면 그쪽 먼저).
  컴파일 정보는 이미 있는 ninja 빌드의 것을 복사해 읽습니다(그 폴더는 건드리지 않음). 기본 build/windows-debug, --build 로 다른 워크트리의 것도 됨
  (소스 경로만 이 저장소로 바꿔 읽고, 만들어진 헤더는 그 빌드의 것을 씀).
  그 빌드가 컴파일하지 않는 코드(android·web·linux 갈래, 따로 짓는 tools)는 볼 수 없어 「안 봄」으로 알립니다.
종료 코드: 어긋남 없음 0, 있음 1, 못 돌림 2. 「안 봄」은 종료 코드를 바꾸지 않습니다.
"""
import argparse
import collections
import concurrent.futures
import json
import os
import re
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import testrec  # noqa: E402

ROOT = testrec.ROOT
CODE_DIRS = ('src', 'tool', 'tools', 'samples')
CODE_EXT = ('.cpp', '.h')
# YR_ 로 시작하지 않아도 되는 매크로: 외부 라이브러리·OS 헤더가 정한 것, 엔진의 로그·플랫폼 갈래(yr_log.h·yr_config.h)
MACRO_OK = re.compile(r'(CGLTF|GLFW|GL|STBI?|VK|VMA)_\w+|NOMINMAX|WIN32_LEAN_AND_MEAN|CREATE_WAITABLE_TIMER_HIGH_RESOLUTION'
                      r'|LOG[A-Z]+|(WINDOWS|LINUX|ANDROID|WEB)_ONLY')
WARN_RE = re.compile(r"^(.+?):(\d+):\d+: warning: invalid case style for (.+?) '(.+)' \[")
ERROR_RE = re.compile(r'^(?:(.+?):\d+:\d+: )?error: (.+)$', re.M)
MEMBER_PROBE = 'zzq'   # 비공개·보호 멤버를 모두 경고로 받으려고 붙이는, 아무도 안 쓰는 접두어
MEMBER_RE = re.compile(r'[a-z][A-Za-z0-9]*_?|[A-Z]|_[1-4][1-4]|_p[1-3]')   # .clang-tidy 의 Member 규칙과 같게


def slash(p):
    return p.replace('\\', '/')


def code_files(paths):
    """경로들 아래의 우리 코드 파일(저장소 기준). 없는 경로는 오류."""
    files = [f for f in testrec.git('ls-files', '-co', '--exclude-standard', '--', *CODE_DIRS).splitlines()
             if f.endswith(CODE_EXT) and os.path.isfile(os.path.join(ROOT, f))]
    if not paths:
        return files
    out = set()
    for p in paths:
        rel = slash(os.path.relpath(os.path.abspath(p), ROOT))
        hit = [f for f in files if f == rel or f.startswith(rel + '/')]
        if not hit:
            raise RuntimeError('검사할 코드가 없는 경로: %s' % p)
        out.update(hit)
    return sorted(out)


def clang_tidy():
    vswhere = os.path.join(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'), 'Microsoft Visual Studio', 'Installer', 'vswhere.exe')
    cands = [os.path.join(testrec.llvm_dir(), 'bin', 'clang-tidy.exe')]
    if os.path.isfile(vswhere):
        vs = subprocess.run([vswhere, '-latest', '-property', 'installationPath'], capture_output=True, text=True).stdout.strip()
        cands.append(os.path.join(vs, 'VC', 'Tools', 'Llvm', 'x64', 'bin', 'clang-tidy.exe'))
    return next((c for c in cands if os.path.isfile(c)), None)


class Build:
    """이미 있는 ninja 빌드의 컴파일 명령과 포함 파일.
    ninja 는 판이 다르면 -n 이어도 .ninja_log 를 지우므로(2026-12-25 겪음) 그 폴더에서는 돌리지 않고,
    읽을 파일만 build/codeindex/ninja 로 복사해 거기서 그 빌드의 ninja 로 읽습니다."""

    def __init__(self, folder):
        cache = os.path.join(folder, 'CMakeCache.txt')
        if not os.path.isfile(cache) or not os.path.isfile(os.path.join(folder, 'build.ninja')):
            raise RuntimeError('ninja 빌드가 없음: %s (먼저 짓거나 --build 로 있는 빌드를 주세요)' % folder)
        self.folder = slash(os.path.abspath(folder))
        text = open(cache, encoding='utf-8', errors='replace').read()
        self.home = re.search(r'^CMAKE_HOME_DIRECTORY:INTERNAL=(.+)$', text, re.M).group(1).strip()
        ninja = re.search(r'^CMAKE_MAKE_PROGRAM:\w+=(.+)$', text, re.M).group(1).strip()
        copy = os.path.join(ROOT, 'build', 'codeindex', 'ninja')
        os.makedirs(os.path.join(copy, 'CMakeFiles'), exist_ok=True)
        for f in ('build.ninja', 'CMakeFiles/rules.ninja', '.ninja_deps'):
            if not os.path.isfile(os.path.join(folder, f)):
                raise RuntimeError('%s 가 없음: %s (한 번 다 지은 빌드여야 함)' % (f, folder))
            shutil.copyfile(os.path.join(folder, f), os.path.join(copy, f))

        def tool(name):
            p = subprocess.run([ninja, '-C', copy, '-n', '-t', name], capture_output=True, text=True, encoding='utf-8', errors='replace')
            if p.returncode != 0:
                raise RuntimeError('ninja -t %s: %s' % (name, p.stderr.strip()))
            return p.stdout
        text = tool('compdb')
        self.units, objs = {}, {}   # 소스 → 명령, 오브젝트 → 소스
        for c in json.loads(text[text.index('['):]):
            m = re.search(r'\S*\\cl\.exe\s.*', c['command'], re.I)   # 앞의 런처(yr_cl_deps)를 뗌
            rel = self.rel(os.path.join(folder, c['file']))
            if not m or not rel or not rel.startswith(tuple(d + '/' for d in CODE_DIRS)):
                continue
            objs[slash(c['output'])] = rel
            self.units.setdefault(rel, self.here(m.group(0).replace(' /showIncludes', '')))
        self.includes = collections.defaultdict(set)   # 소스 → 포함한 우리 헤더
        src = None
        for line in tool('deps').splitlines():
            if not line.startswith(' '):
                src = objs.get(slash(line.split(': #deps', 1)[0])) if ': #deps' in line else None
            elif src:
                rel = self.rel(os.path.join(folder, line.strip()))
                if rel and rel.endswith('.h'):
                    self.includes[src].add(rel)
        ours = set(code_files([]))
        for u in self.units:   # 그 빌드가 아직 짓지 않은 단위는 포함 기록이 없음 → #include 를 직접 따라감
            todo = [] if u in self.includes else [u]
            while todo:
                for t in testrec.include_targets(todo.pop(), ours):
                    if t.endswith('.h') and t not in self.includes[u]:
                        self.includes[u].add(t)
                        todo.append(t)

    def rel(self, path):
        """그 빌드의 소스 경로 → 저장소 기준(소스 밖이면 None)."""
        p, home = slash(os.path.normpath(path)), slash(self.home) + '/'
        return testrec.git_case(p[len(home):]) if p.lower().startswith(home.lower()) else None

    def here(self, cmd):
        """명령 안의 소스 경로를 이 저장소로. 빌드 폴더(만들어진 헤더)는 그대로 둠."""
        def sub(m):
            tail = m.group(0)[len(self.home):]
            in_build = slash(m.group(0)).lower().startswith(self.folder.lower())
            return m.group(0) if in_build else ROOT + tail
        return re.sub(re.escape(self.home).replace('/', r'[\\/]') + r'[\\/][^\s"]*', sub, cmd, flags=re.I)

    def pick(self, files):
        """files 를 모두 보는 데 필요한 번역 단위와, 어느 단위도 보지 않는 파일."""
        todo = [f for f in files if f in self.units]
        seen = set(todo).union(*(self.includes[f] for f in todo))
        for f in files:
            if f not in seen:
                u = min((u for u in self.units if f in self.includes[u]), key=lambda u: len(self.includes[u]), default=None)
                if u:
                    todo.append(u)
                    seen |= {u} | self.includes[u]
        return todo, sorted(set(files) - seen)


def symbol_names(files, build, tidy, jobs):
    """→ (어긋남 [(파일, 줄, 글)], 안 본 파일, 다 읽지 못한 단위 {파일: 까닭})."""
    todo, unseen = build.pick(files)
    db = os.path.join(ROOT, 'build', 'codeindex')
    os.makedirs(db, exist_ok=True)
    with open(os.path.join(db, 'compile_commands.json'), 'w', encoding='utf-8') as f:
        json.dump([{'directory': build.folder, 'command': build.units[u], 'file': slash(os.path.join(ROOT, u))} for u in todo], f)
    config = open(os.path.join(ROOT, '.clang-tidy'), encoding='utf-8').read().rstrip('\n')
    for kind in ('PrivateMember', 'ProtectedMember'):
        config += "\n  readability-identifier-naming.%sPrefix: '%s'" % (kind, MEMBER_PROBE)
    config_file = os.path.join(db, 'names.clang-tidy')
    with open(config_file, 'w', encoding='utf-8') as f:
        f.write(config + '\n')

    def run(u):
        p = subprocess.run([tidy, '-p', db, '--quiet', '--config-file=' + config_file, os.path.join(ROOT, u)], capture_output=True, text=True,
                           encoding='utf-8', errors='replace', creationflags=getattr(subprocess, 'BELOW_NORMAL_PRIORITY_CLASS', 0))
        return u, p.stdout, p.stderr, p.returncode
    want, found, broken = set(files), set(), {}
    with concurrent.futures.ThreadPoolExecutor(jobs) as ex:
        for u, out, err, code in ex.map(run, todo):
            m = ERROR_RE.search(out) or ERROR_RE.search(err)
            if m or code != 0:
                broken[u] = m.group(2) if m else 'clang-tidy 종료 코드 %d' % code
            for line in out.splitlines():
                w = WARN_RE.match(line)
                rel = w and slash(os.path.relpath(os.path.normpath(w.group(1)), ROOT))
                if rel in want:
                    found.add((rel, int(w.group(2)), w.group(3), w.group(4)))
    bad, members = [], collections.defaultdict(lambda: ([], []))   # 파일 → (끝 _ 없음, 있음)
    for f, line, kind, name in sorted(found):
        if kind in ('private member', 'protected member'):
            if not MEMBER_RE.fullmatch(name):
                bad.append((f, line, '%s %s' % (kind, name)))
            elif re.fullmatch(r'[a-z]\w*', name):
                members[f][name.endswith('_')].append((line, name))
        else:
            bad.append((f, line, '%s %s' % (kind, name)))
    for f, (plain, under) in members.items():
        if plain and under:
            few = min(under, plain, key=len)
            bad += [(f, line, '멤버 꼴 섞임(끝 _ 없음 %d · 있음 %d) %s' % (len(plain), len(under), name)) for line, name in few]
    return bad, unseen, broken


def file_names(files):
    """파일 이름·헤더 가드·매크로 접두어."""
    bad = []
    for f in files:
        if '/shim/' in f:   # 외부 라이브러리의 헤더를 흉내 낸 것(이름을 그쪽이 정함)
            continue
        base = os.path.basename(f)
        lines = open(os.path.join(ROOT, f), encoding='utf-8', errors='replace').read().splitlines()
        guard = re.sub(r'\W', '_', base).upper() + '_'
        if not f.startswith('samples/') and not base.startswith('yr_'):
            bad.append((f, 1, '파일 이름이 yr_ 로 시작하지 않음'))
        defines = [(i, m.group(1)) for i, s in enumerate(lines, 1) for m in [re.match(r'\s*#\s*define\s+(\w+)', s)] if m]
        if f.endswith('.h') and (not defines or defines[0][1] != guard):
            bad.append((f, defines[0][0] if defines else 1, '헤더 가드가 %s 가 아님' % guard))
        skip = defines[0] if f.endswith('.h') and defines else None
        for d in defines:
            if d != skip and not re.match(r'_*(YR|YERM)', d[1]) and not MACRO_OK.fullmatch(d[1]):
                bad.append((f, d[0], '매크로 %s 가 YR_ 로 시작하지 않음' % d[1]))
    return bad


def cmd_names(a):
    files = code_files(a.paths)
    bad = file_names(files)
    tidy = clang_tidy()
    if tidy:
        syms, unseen, broken = symbol_names(files, Build(a.build), tidy, a.jobs)
        bad += syms
        if unseen:
            print('== 안 봄(이 빌드가 컴파일하지 않음): %d' % len(unseen))
            for f in unseen:
                print('   ' + f)
        if broken:
            print('== 다 읽지 못한 번역 단위: %d' % len(broken))
            for u, why in sorted(broken.items()):
                print('   %s: %s' % (u, why))
    else:
        print('== clang-tidy 가 없어 심볼 이름은 안 봄 — Visual Studio 설치 관리자에서 「C++ Clang 도구」를 더하세요')
    print('== 어긋남: %d' % len(bad))
    for f, line, what in sorted(set(bad)):
        print('   %s:%d  %s' % (f, line, what))
    return 1 if bad else 0


def main():
    for s in (sys.stdout, sys.stderr):
        s.reconfigure(encoding='utf-8')
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    n = sub.add_parser('names', help='이름 규칙 검사')
    n.add_argument('paths', nargs='*')
    n.add_argument('--build', default=os.path.join(ROOT, 'build', 'windows-debug'))
    n.add_argument('--jobs', type=int, default=max(1, (os.cpu_count() or 4) - 3))
    a = ap.parse_args()
    try:
        return {'names': cmd_names}[a.cmd](a)
    except RuntimeError as e:
        print('오류: %s' % e, file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
