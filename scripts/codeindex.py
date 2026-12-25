#!/usr/bin/env python3
"""모듈별 코드 색인(spec-64 IX). 모듈 = STRUCTURE.txt 의 노드.

  python scripts/codeindex.py names [경로...|--staged] [--build <폴더>] [--jobs N]
  python scripts/codeindex.py diff [범위] [--build <폴더>] [--jobs N] [--no-names]

names  이름 규칙 검사. 경로(파일·폴더)를 안 주면 src tool tools samples 모두.
  - 심볼 이름   규칙은 .clang-tidy(정본). 번역 단위마다 clang-tidy 를 한 번 돌림.
  - 멤버 끝 _   비공개·보호 멤버가 한 파일 안에서 두 꼴이면 적은 쪽을 보고(축 2-2).
  - 파일        yr_ 로 시작(samples 뺌), 헤더 가드는 <파일 이름>_H_, 매크로는 YR_·YERM_ 로 시작(MACRO_OK 는 예외).
  도구는 Visual Studio 의 clang 부품(clang-tidy). 없으면 심볼 검사를 건너뛰고 알립니다(YR_LLVM 폴더가 있으면 그쪽 먼저).
  컴파일 정보는 이미 있는 ninja 빌드의 것을 복사해 읽습니다(그 폴더는 건드리지 않음). 기본 build/windows-debug, --build 로 다른 워크트리의 것도 됨
  (소스 경로만 이 저장소로 바꿔 읽고, 만들어진 헤더는 그 빌드의 것을 씀).
  그 빌드가 컴파일하지 않는 코드(android·web·linux 갈래, 따로 짓는 tools)는 볼 수 없어 「안 봄」으로 알립니다.
  종료 코드: 어긋남 없음 0, 있음 1, 못 돌림 2. 「안 봄」은 종료 코드를 바꾸지 않습니다.
  --staged  커밋에 올린 줄만(pre-commit 훅, 지금은 경고만이라 훅이 종료 코드를 안 봄). 빌드가 없으면 파일 이름·가드·매크로만 보고,
            STAGED_LIMIT 초를 넘은 번역 단위는 그만두고 알립니다.

diff  커밋 범위에서 바뀐 것을 노드별로 묶은 리뷰 초벌(기계가 만든 것만 — 옳고 그름의 판단은 없음).
  범위는 A..B(커밋 둘), A(그 커밋 → 지금 작업본), 안 주면 main 과 갈라진 곳 → 지금 작업본.
  build/codeindex/diff/ 에 index.md(차례·개수) · NN-<노드>.md · data.json · index.html(같은 자료의 화면, 틀은 codeindex.html)을 쓰고 index 를 찍습니다. 바탕 노드가 앞입니다.
  노드마다: 바뀐 공개 선언(헤더) · 바뀐 심볼 · 이름 어긋남(바뀐 줄만) · 기대는 노드 · 붙은 시험과 마지막 기록 · 조각 원문.
  - 심볼 범위는 clangd 가 옛 판과 새 판을 따로 읽어 정함. 조각은 감싼 심볼의 노드(STRUCTURE.txt sym)로, 없으면 그 파일의 나머지 주인에게 감.
  - 옛 판도 헤더는 지금 작업본의 것으로 읽음. 다른 플랫폼 갈래(#if)로 꺼진 코드의 심볼은 안 보여 「심볼 밖」이 됨.
  - 화면은 조각 안의 필드에 밑줄을 긋고, 선언이 이 저장소에 있는 이름에는 그 선언을 띄움(clangd 가 따라간 것).
  - 옮김은 한 심볼이 한 파일에서 빠지고 다른 파일에 같은 이름으로 더해진 것(내용은 안 견줌).
  - externals·tests/results 는 파일 수만 적음.
  종료 코드: 만들었으면 0, 못 돌림 2.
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
import threading
import time
import urllib.parse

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
STAGED_LIMIT = 30   # names --staged 가 clang 을 기다리는 상한(초)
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


def clang_tool(name):
    """clang 도구의 경로(YR_LLVM 폴더 먼저, 다음은 Visual Studio). 없으면 None."""
    vswhere = os.path.join(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'), 'Microsoft Visual Studio', 'Installer', 'vswhere.exe')
    cands = [os.path.join(testrec.llvm_dir(), 'bin', name + '.exe')]
    if os.path.isfile(vswhere):
        vs = subprocess.run([vswhere, '-latest', '-property', 'installationPath'], capture_output=True, text=True).stdout.strip()
        cands.append(os.path.join(vs, 'VC', 'Tools', 'Llvm', 'x64', 'bin', name + '.exe'))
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

    def write_db(self, folder, units):
        with open(os.path.join(folder, 'compile_commands.json'), 'w', encoding='utf-8') as f:
            json.dump([{'directory': self.folder, 'command': self.units[u], 'file': slash(os.path.join(ROOT, u))} for u in units], f)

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


def symbol_names(files, build, tidy, jobs, limit=None):
    """→ (어긋남 [(파일, 줄, 글)], 안 본 파일, 다 읽지 못한 단위 {파일: 까닭}). limit 초를 넘은 단위는 그만둠."""
    end = time.monotonic() + limit if limit else None

    def left():
        return max(0.1, end - time.monotonic()) if end else None
    todo, unseen = build.pick(files)
    db = os.path.join(ROOT, 'build', 'codeindex')
    os.makedirs(db, exist_ok=True)
    build.write_db(db, todo)
    config = open(os.path.join(ROOT, '.clang-tidy'), encoding='utf-8').read().rstrip('\n')
    for kind in ('PrivateMember', 'ProtectedMember'):
        config += "\n  readability-identifier-naming.%sPrefix: '%s'" % (kind, MEMBER_PROBE)
    config_file = os.path.join(db, 'names.clang-tidy')
    with open(config_file, 'w', encoding='utf-8') as f:
        f.write(config + '\n')

    def run(u):
        try:
            p = subprocess.run([tidy, '-p', db, '--quiet', '--config-file=' + config_file, os.path.join(ROOT, u)], capture_output=True, text=True, timeout=left(),
                               encoding='utf-8', errors='replace', creationflags=getattr(subprocess, 'BELOW_NORMAL_PRIORITY_CLASS', 0))
        except subprocess.TimeoutExpired:
            return u, '', 'error: 시간 상한 %d초를 넘김' % limit, 1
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
    mixed = {f: open(os.path.join(ROOT, f), encoding='utf-8', errors='replace').read() for f, (plain, under) in members.items() if plain and under}
    for f, syms in (Clangd(build, jobs).symbols(mixed, left() or 120) if mixed else {}).items():
        classes = collections.defaultdict(lambda: ([], []))   # 클래스 → (끝 _ 없음, 있음 — 같은 이름의 함수가 있어 뗄 수 없는 것은 뺌)
        funcs = {s.name for s in syms if s.kind in (6, 9, 12)}
        for k, few in enumerate(members[f]):
            for line, name in few:
                own = next((s.name for s in syms if s.kind == 8 and s.line == line and s.name.endswith('::' + name)), name)
                if not k or own[:-1] not in funcs:
                    classes[own.rpartition('::')[0]][k].append((line, name))
        for c, (plain, under) in classes.items():
            if plain and under:
                bad += [(f, line, '멤버 꼴 섞임(%s: 끝 _ 없음 %d · 까닭 없이 있음 %d) %s' % (c, len(plain), len(under), name))
                        for line, name in min(under, plain, key=len)]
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


def staged_lines():
    """커밋에 올린 우리 코드 → ({파일: 더하거나 바꾼 줄들}, 작업본이 올린 것과 달라 못 보는 파일)."""
    names = testrec.git('diff', '--cached', '--name-only', '--diff-filter=ACMR', '--', *CODE_DIRS).splitlines()
    differ = set(testrec.git('diff', '--name-only', '--', *CODE_DIRS).splitlines())
    names = [f for f in names if f.endswith(CODE_EXT)]
    lines = {}
    for f in names:
        if f not in differ:
            block = testrec.git('diff', '--cached', '-U0', '--no-color', '--no-ext-diff', '--', f)
            lines[f] = {x for _, _, news in block_hunks(block) for x in news}
    return lines, [f for f in names if f in differ]


def cmd_names_staged(a):
    lines, differ = staged_lines()
    files, notes = sorted(lines), ['올린 것과 작업본이 달라 안 봄: ' + ' '.join(differ)] if differ else []
    if not files and not notes:
        return 0
    bad = file_names(files)
    tidy = clang_tool('clang-tidy')
    try:
        if not tidy:
            raise RuntimeError('clang-tidy 없음')
        if files:
            syms, unseen, broken = symbol_names(files, Build(a.build), tidy, a.jobs, STAGED_LIMIT)
            bad += syms
            notes += ['그 빌드가 컴파일하지 않아 안 봄: ' + ' '.join(unseen)] if unseen else []
            notes += ['다 읽지 못함: %s — %s' % x for x in sorted(broken.items())]
    except RuntimeError as e:
        notes.append('심볼 이름은 안 봄: %s' % e)
    bad = [x for x in sorted(set(bad)) if x[1] in lines[x[0]]]
    for f, line, what in bad:
        print('[names] 경고: %s:%d  %s' % (f, line, what))
    for x in notes:
        print('[names] ' + x)
    return 1 if bad else 0


def cmd_names(a):
    if a.staged:
        return cmd_names_staged(a)
    files = code_files(a.paths)
    bad = file_names(files)
    tidy = clang_tool('clang-tidy')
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


# ------------------------------------------------------------------ diff
class Symbol:
    """clangd 가 본 심볼 하나. name 은 namespace 를 뺀 꼴(Class::method), start 는 바로 위 주석까지 넣은 첫 줄."""
    KINDS = {5: 'class', 23: 'struct', 10: 'enum', 6: 'method', 9: 'constructor', 12: 'function', 25: 'operator', 8: 'field', 7: 'property',
             13: 'variable', 14: 'constant', 22: 'enum value', 11: 'interface', 26: 'type parameter', 15: 'string'}
    SCOPES = (5, 10, 11, 23)

    def __init__(self, node, parent, lines):
        self.kind, self.detail, self.parent = node['kind'], node.get('detail') or '', parent
        own = re.sub(r'<[^<>]*>', '', node['name']) if not node['name'].startswith('operator') else node['name']
        self.name = parent.name + '::' + own if parent else own
        a, b = node['range']['start'], node['range']['end']
        self.line, self.end = a['line'] + 1, b['line'] + 1
        self.start = self.line
        while self.start > 1 and re.match(r'\s*(//|template\s*<|\[\[)', lines[self.start - 2]):
            self.start -= 1
        text = '\n'.join(lines[a['line']:b['line'] + 1])[a['character']:]
        self.head = declaration(text, self.kind in (6, 9, 12, 25), self.kind in self.SCOPES)
        self.access = 'public'
        if parent and parent.kind in (5, 23):
            inner = [(c['range']['start']['line'] + 1, c['range']['end']['line'] + 1) for c in parent.children if c['kind'] in self.SCOPES]
            self.access = 'private' if re.match(r'class\b', parent.head) else 'public'
            for i in range(parent.line, self.line + 1):
                m = re.match(r'\s*(public|protected|private)\s*:', lines[i - 1])
                if m and not any(x < i <= y for x, y in inner):
                    self.access = m.group(1)
            if parent.access != 'public' and self.access != 'private':
                self.access = parent.access
        self.children = node.get('children') or []

    @property
    def what(self):
        return '%s %s' % ('destructor' if '~' in self.name else self.KINDS.get(self.kind, 'symbol'), self.name)


def declaration(text, function, scope):
    """선언의 글(주석·겹친 빈칸 뺌). 함수는 본문과 생성자 초기화 앞까지, 클래스·enum 은 { 앞까지."""
    text = re.sub(r'//[^\n]*|/\*.*?\*/', ' ', text, flags=re.S)
    if function or scope:
        depth = 0
        for i, c in enumerate(text):
            depth += (c in '([') - (c in ')]')
            if depth == 0 and (c == '{' or (function and c == ':' and text[i - 1:i] != ':' and text[i + 1:i + 2] != ':')):
                text = text[:i]
                break
    return ' '.join(text.split()).rstrip(' ;,')


class Clangd:
    """clangd 에 파일 내용을 주고 심볼을 묻습니다. 같은 파일의 내용을 바꾸면 앞의 물음이 취소되므로 옛 판·새 판에 하나씩 띄웁니다."""

    def __init__(self, build, jobs):
        exe = clang_tool('clangd')
        if not exe:
            raise RuntimeError('clangd 가 없음 — Visual Studio 설치 관리자에서 「C++ Clang 도구」를 더하세요')
        db = os.path.join(ROOT, 'build', 'codeindex', 'clangd')
        os.makedirs(db, exist_ok=True)
        build.write_db(db, build.units)
        self.proc = subprocess.Popen([exe, '--compile-commands-dir=' + db, '--background-index=false', '--log=error', '--limit-results=0', '-j=%d' % jobs],
                                     stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        self.lock = threading.Lock()   # 묻는 쪽(ask)과 선언을 묻는 쪽(read_marks)이 함께 보냄
        self.send(id=0, method='initialize', params={'processId': None, 'rootUri': None, 'capabilities': {
            'textDocument': {'documentSymbol': {'hierarchicalDocumentSymbolSupport': True, 'symbolKind': {'valueSet': list(range(1, 27))}},
                             'semanticTokens': {'requests': {'full': True}, 'tokenTypes': [], 'tokenModifiers': [], 'formats': ['relative']}}}})
        self.legend = self.read()['result']['capabilities']['semanticTokensProvider']['legend']
        self.send(method='initialized', params={})

    def send(self, **o):
        data = json.dumps(dict(jsonrpc='2.0', **o)).encode('utf-8')
        with self.lock:
            self.proc.stdin.write(b'Content-Length: %d\r\n\r\n' % len(data) + data)
            self.proc.stdin.flush()

    def read(self):
        size = 0
        while True:
            line = self.proc.stdout.readline()
            if not line:
                raise RuntimeError('clangd 가 끝남(또는 시간 상한을 넘김)')
            if not line.strip():
                return json.loads(self.proc.stdout.read(size))
            if line.lower().startswith(b'content-length'):
                size = int(line.split(b':')[1])

    def symbols(self, texts, limit=120):
        """{파일: 내용} → {파일: [Symbol]}. limit 초를 넘으면 clangd 를 끄고 오류. 한 번만 부름(끝나면 clangd 를 끔)."""
        timer = threading.Timer(limit, self.proc.kill)
        timer.daemon = True
        timer.start()
        files, out = sorted(texts), {}
        threading.Thread(target=self.ask, args=(files, texts), daemon=True).start()   # 두 파이프가 서로 막히지 않게 따로 보냄
        try:
            while len(out) < len(files):
                m = self.read()
                if m.get('id') and 'method' not in m:
                    f = files[m['id'] - 1]
                    if 'error' in m:
                        raise RuntimeError('clangd: %s — %s' % (f, m['error'].get('message')))
                    out[f] = self.flatten(m['result'] or [], None, texts[f].split('\n'))
        finally:
            timer.cancel()
            self.proc.kill()
        return out

    def marks(self, texts, lines, limit=120):
        """{파일: 내용}, {파일: 볼 줄들} → ({파일: [Symbol]}, {파일: {줄: [(칸, 길이, 필드인가, (선언 파일, 줄)|None)]}}). 한 번만 부름."""
        timer = threading.Timer(limit, self.proc.kill)
        timer.daemon = True
        timer.start()
        files, syms, out, asked = sorted(texts), {}, {f: {} for f in texts}, {}
        threading.Thread(target=self.ask, args=(files, texts, True), daemon=True).start()
        left = 2 * len(files)
        try:
            while left:
                m = self.read()
                if not m.get('id') or 'method' in m:
                    continue
                left -= 1
                if m['id'] in asked:
                    f, line, col, size, field = asked[m['id']]
                    at = next((x for x in m.get('result') or []), None)
                    path = at and self.inside(at['uri'])
                    if field or path:
                        out[f].setdefault(line, []).append((col, size, field, (path, at['range']['start']['line'] + 1) if path else None))
                    continue
                f = files[(m['id'] - 1) % len(files)]
                if 'error' in m:
                    raise RuntimeError('clangd: %s — %s' % (f, m['error'].get('message')))
                if m['id'] <= len(files):
                    syms[f] = self.flatten(m['result'] or [], None, texts[f].split('\n'))
                    continue
                for line, col, size, field in self.tokens(m['result']['data']):
                    if line in lines.get(f, ()):
                        n = 2 * len(files) + len(asked) + 1
                        asked[n] = (f, line, col, size, field)
                        left += 1
                        self.send(id=n, method='textDocument/declaration', params={
                            'textDocument': {'uri': 'file:///' + slash(os.path.join(ROOT, f))}, 'position': {'line': line - 1, 'character': col}})
        finally:
            timer.cancel()
            self.proc.kill()
        return syms, out

    def tokens(self, data):
        """semanticTokens 의 수열 → (줄, 칸, 길이, 필드인가). 지역 이름·인자와 이름이 아닌 것은 뺌."""
        types, mods = self.legend['tokenTypes'], self.legend['tokenModifiers']
        line = col = 0
        for i in range(0, len(data), 5):
            down, right, size, kind, bits = data[i:i + 5]
            line, col = line + down, right if down else col + right
            kind = types[kind]
            local = 'functionScope' in mods and bits >> mods.index('functionScope') & 1
            if not local and kind in ('property', 'method', 'function', 'variable', 'class', 'enum', 'enumMember', 'type', 'macro'):
                yield line + 1, col, size, kind == 'property'

    def inside(self, uri):
        """clangd 가 준 자리 → 저장소 기준 경로(우리 코드가 아니면 None)."""
        p = slash(urllib.parse.unquote(uri)).replace('file:///', '')
        home = slash(ROOT) + '/'
        p = p[len(home):] if p.lower().startswith(home.lower()) else ''
        return p if p.startswith(CODE_DIRS + ('tests',)) else None

    def ask(self, files, texts, marks=False):
        for i, f in enumerate(files, 1):
            uri = 'file:///' + slash(os.path.join(ROOT, f))
            self.send(method='textDocument/didOpen', params={'textDocument': {'uri': uri, 'version': 1, 'languageId': 'cpp', 'text': texts[f]}})
            self.send(id=i, method='textDocument/documentSymbol', params={'textDocument': {'uri': uri}})
            if marks:
                self.send(id=len(files) + i, method='textDocument/semanticTokens/full', params={'textDocument': {'uri': uri}})

    def flatten(self, nodes, parent, lines):
        out = []
        for n in nodes:
            if n['kind'] == 3:   # namespace 는 이름에 넣지 않음(STRUCTURE.txt 의 sym 꼴)
                out += self.flatten(n.get('children') or [], parent, lines)
            else:
                s = Symbol(n, parent, lines)
                out.append(s)
                if n['kind'] in Symbol.SCOPES:
                    out += self.flatten(s.children, s, lines)
        return out


COUNT_ONLY = ['externals', 'tests/results']   # 파일 수만 적는 자리


class Range:
    """범위의 두 끝과 그 사이 파일. new 가 None 이면 지금 작업본."""

    def __init__(self, text):
        old, sep, new = (text or '').partition('..')
        if new.startswith('.'):   # A...B: 갈라진 곳부터
            new = new[1:]
            old = testrec.git('merge-base', old, new or 'HEAD').strip()
        if not text:
            old = testrec.git('merge-base', 'main', 'HEAD').strip()
        self.old = testrec.git('rev-parse', '--verify', '--short=8', old + '^{commit}').strip()
        self.new = testrec.git('rev-parse', '--verify', '--short=8', (new or 'HEAD') + '^{commit}').strip() if sep else None
        self.args = [self.old] + ([self.new] if self.new else [])
        self.title = '%s..%s' % (self.old, self.new or '작업본')
        self.files = self.status(COUNT_ONLY)                                  # (상태 글자, 옛 경로, 새 경로)
        self.shown = self.status(['.'] + [':(exclude)' + p for p in COUNT_ONLY])   # 그중 내용을 보는 것
        self.files += self.shown

    def status(self, paths):
        out, parts = [], testrec.git('diff', '--name-status', '-M', '-z', *self.args, '--', *paths).split('\0')
        while len(parts) > 1:
            st = parts.pop(0)[0]
            a = parts.pop(0)
            out.append((st, a, parts.pop(0) if st in 'RC' else a))
        return out

    def hunks(self):
        """→ {새 경로: [(조각 글, 옛 쪽 바뀐 줄, 새 쪽 바뀐 줄)]}. git 이 두 출력에 같은 차례로 파일을 냄."""
        text = testrec.git('-c', 'core.quotepath=off', 'diff', '-M', '-U3', '--no-color', '--no-ext-diff', *self.args,
                           '--', '.', *[':(exclude)' + p for p in COUNT_ONLY])
        blocks = re.split(r'^diff --git .*\n', text, flags=re.M)[1:]
        if len(blocks) != len(self.shown):
            raise RuntimeError('git diff 의 파일 수가 맞지 않음: %d / %d' % (len(blocks), len(self.shown)))
        return {new: block_hunks(b) for (_, _, new), b in zip(self.shown, blocks)}

    def show(self, side, path):
        rev = self.old if side == 'old' else self.new
        if rev:
            return testrec.git('show', '%s:%s' % (rev, path))
        return open(os.path.join(ROOT, path), encoding='utf-8', errors='replace').read()


HUNK_RE = re.compile(r'^@@ -(\d+)(?:,\d+)? \+(\d+)(?:,\d+)? @@')


def block_hunks(block):
    """파일 하나의 git diff → [(조각 글, 옛 쪽 바뀐 줄, 새 쪽 바뀐 줄)]."""
    out = []
    for raw in block.split('\n')[:-1]:
        m = HUNK_RE.match(raw)
        if m:
            a, b = int(m.group(1)), int(m.group(2))
            out.append(([raw[:m.end()]], [], []))
        elif out:
            text, olds, news = out[-1]
            text.append(raw)
            if raw.startswith('-'):
                olds.append(a)
            elif raw.startswith('+'):
                news.append(b)
            a += raw[:1] in ' -' or not raw
            b += raw[:1] in ' +' or not raw
    return [('\n'.join(t), o, n) for t, o, n in out]


def hunk_rows(text):
    """조각의 줄마다 (옛 판인가, 그 판의 줄 번호). 뺀 줄만 옛 판. 첫 줄(@@)은 None."""
    m = HUNK_RE.match(text)
    a, b, out = int(m.group(1)), int(m.group(2)), [None]
    for row in text.split('\n')[1:]:
        c = row[:1]
        out.append(None if c == '\\' else (True, a) if c == '-' else (False, b))
        a += c in ' -'
        b += c in ' +'
    return out


def innermost(symbols, line):
    """줄을 감싼 심볼들, 안쪽부터."""
    return sorted((s for s in symbols if s.start <= line <= s.end), key=lambda s: s.end - s.start)


class Owners:
    """파일·심볼 → 노드. 지금 STRUCTURE.txt 를 먼저 보고, 거기 없는 파일(지운 것)은 옛 판의 것으로."""

    def __init__(self, rng):
        paths = sorted({p for _, a, b in rng.files for p in (a, b)})
        self.nodes, self.maps = {}, []
        for side in ('new', 'old'):
            nodes = testrec.load_structure(rng.show(side, 'STRUCTURE.txt').splitlines())
            self.maps.append((nodes,) + testrec.file_owners(nodes, paths))
            self.nodes = self.nodes or nodes
        self.own = [testrec.glob_re(p) for p in testrec.TEST_OWN]

    def of(self, path, chain):
        """chain: 그 줄을 감싼 심볼(안쪽부터)."""
        for nodes, whole, partial in self.maps:
            if path in partial:
                owners = [(k, pats) for k in partial[path] for pat, pats in nodes[k].syms if testrec.glob_re(pat).match(path)]
                for s in chain:
                    hit = {k for k, pats in owners if testrec.sym_match(s.name, pats)}
                    if hit:
                        return hit
                return set(whole.get(path, ())) or {k for k, _ in owners}
            if path in whole:
                return set(whole[path])
        return {'(시험 자기 파일)' if any(r.match(path) for r in self.own) else '(노드 없음)'}


def symbol_changes(old, new, olds, news):
    """한 파일의 바뀐 심볼 → [(꼴, Symbol(뺀 것은 옛 것), 옛 Symbol|None)]. 꼴: 더함·뺌·선언 바꿈·바꿈."""
    def key(s):
        return s.name, s.kind, s.head
    was, now = {key(s) for s in old}, {key(s) for s in new}
    gone = [s for s in old if key(s) not in now]
    out = []
    for s in new:
        if key(s) not in was:
            same = [g for g in gone if (g.name, g.kind) == (s.name, s.kind)]
            if same:   # 겹친 이름(오버로드)은 앞에서부터 짝지음
                gone.remove(same[0])
                out.append(('선언 바꿈', s, same[0]))
            else:
                out.append(('더함', s, None))
    out += [('뺌', s, None) for s in gone]
    done = {id(s) for _, s, _ in out}
    twins = {key(s): s for s in new}
    for side, lines in ((new, news), (old, olds)):
        for line in lines:
            for s in innermost(side, line)[:1]:
                t = s if side is new else twins.get(key(s))
                if t and id(t) not in done:
                    done.add(id(t))
                    out.append(('바꿈', t, None))
    fresh = {s.name for k, s, _ in out if k in ('더함', '뺌') and s.kind in Symbol.SCOPES}   # 통째 더하고 뺀 클래스는 멤버를 늘어놓지 않음
    return sorted((c for c in out if not (c[1].parent and c[0] in ('더함', '뺌') and c[1].parent.name in fresh)), key=lambda c: c[1].line)


def last_record(test, rng):
    """시험의 마지막 win 기록 한 줄."""
    rec = testrec.read_tsv(test.record_path('win'))
    if not rec or not rec[2]:
        return '기록 없음'
    bad = [r for r in rec[2] if r.get('result') not in testrec.OK_RESULTS]
    path = slash(os.path.relpath(test.record_path('win'), ROOT))
    return '%s · %s · %s%s' % ('실패 %d/%d' % (len(bad), len(rec[2])) if bad else '통과', rec[0].get('commit', '?')[:8], rec[0].get('date', rec[2][0].get('date', '?'))[:10],
                               ' · 이 범위에서 새로 찍음' if any(path == b for _, _, b in rng.files) else '')


def collect(rng, a):
    """범위 → {노드: {...}}(data.json 의 nodes), 조각이 가리키는 선언 [파일, 줄, 글], 알림 글들."""
    notes, owners = [], Owners(rng)
    build = Build(a.build)
    code = [(st, old, new) for st, old, new in rng.files if new.endswith(CODE_EXT) and new.startswith(CODE_DIRS + ('tests',))]
    texts = {'old': {}, 'new': {}}   # 판 → {파일: 내용}
    for st, old, new in code:
        if st != 'A':
            texts['old'][old] = rng.show('old', old)
        if st != 'D':
            texts['new'][new] = rng.show('new', new)
    all_hunks = rng.hunks()
    lines = {'old': collections.defaultdict(set), 'new': collections.defaultdict(set)}
    for st, old, new in code:
        for text, _, _ in all_hunks[new]:
            for was, line in filter(None, hunk_rows(text)):
                lines['old' if was else 'new'][old if was else new].add(line)
    def look(side):
        return Clangd(build, max(1, a.jobs // 2)).marks(texts[side], lines[side]) if texts[side] else ({}, {})
    with concurrent.futures.ThreadPoolExecutor(2) as ex:
        seen = dict(zip(('old', 'new'), ex.map(look, ('old', 'new'))))
    symbols = {side: x[0] for side, x in seen.items()}
    decls, bodies = {}, {}   # (파일, 줄, 글) → 번호, (판, 파일) → 줄들

    def decl(side, f, to, name):
        """선언의 번호. clangd 는 물은 파일만 준 내용으로, 포함한 헤더는 디스크의 것으로 읽음. 그 줄에 이름이 없으면(auto 등) -1."""
        where = (side, to[0]) if to[0] == f else ('disk', to[0])
        if where not in bodies:
            bodies[where] = (texts[side][f] if to[0] == f else open(os.path.join(ROOT, to[0]), encoding='utf-8', errors='replace').read()).split('\n')
        body = bodies[where]
        text = body[to[1] - 1].strip() if to[1] <= len(body) else ''
        return decls.setdefault((*to, text), len(decls)) if re.search(r'\b%s\b' % re.escape(name.strip('~')), text) else -1

    def marks(text, old, new):
        """조각 → [줄 차례, 칸, 길이, 필드 1|0, 선언 번호|-1]. 선언이 바로 그 줄이면 -1."""
        out = []
        for i, (row, at) in enumerate(zip(text.split('\n'), hunk_rows(text))):
            if at:
                side, f = ('old', old) if at[0] else ('new', new)
                for col, size, field, to in sorted(seen[side][1].get(f, {}).get(at[1], ()), key=lambda x: x[0]):
                    n = decl(side, f, to, row[1:][col:col + size]) if to and to != (f, at[1]) else -1
                    if field or n >= 0:
                        out.append([i, col, size, int(field), n])
        return out

    names = {}   # 파일 → [(줄, 글)]
    mine = [new for st, _, new in code if st != 'D' and new.startswith(CODE_DIRS)]
    if mine and not a.no_names:
        same = rng.new is None or not testrec.git('diff', '--name-only', rng.new, '--', *mine).strip()
        tidy = clang_tool('clang-tidy')
        if not same:
            notes.append('이름 검사 안 함: 범위의 끝이 지금 작업본과 다름')
        elif not tidy:
            notes.append('이름 검사 안 함: clang-tidy 없음')
        else:
            bad, unseen, broken = symbol_names(mine, build, tidy, a.jobs)
            for f, line, what in sorted(set(bad + file_names(mine))):
                names.setdefault(f, []).append((line, what))
            if unseen:
                notes.append('심볼 이름을 안 본 파일(그 빌드가 컴파일하지 않음): ' + ' '.join(unseen))
            notes += ['다 읽지 못한 번역 단위: %s — %s' % x for x in sorted(broken.items())]

    nodes, changes = {}, []

    def node(k):
        return nodes.setdefault(k, {'files': {}, 'public': [], 'symbols': [], 'names': [], 'hunks': []})
    for st, old, new in rng.files:
        if new not in all_hunks:
            k = '(시험 기록)' if new.startswith('tests/results/') else sorted(owners.of(new, []))[0]
            node(k)['files'][new] = st
            continue
        before, after = symbols['old'].get(old, []), symbols['new'].get(new, [])
        hunks = all_hunks[new]
        for k in owners.of(new, []) if not hunks else ():   # 이름만 바뀜·이진 파일
            node(k)['files'][new] = st
        for text, olds, news in hunks:
            where, solid = {}, set()   # 노드 → 심볼 이름(차례대로), 내용이 있는 줄을 가진 노드
            rows = {sign: [x[1:] for x in text.split('\n')[1:] if x[:1] == sign] for sign in '+-'}
            for path, syms, lines, body in ((new, after, news, rows['+']), (old, before, olds, rows['-'])):
                for line, row in zip(lines, body):
                    chain = innermost(syms, line)
                    for k in owners.of(path, chain):
                        at = where.setdefault(k, [])
                        if chain and chain[0].name not in at:
                            at.append(chain[0].name)
                        if chain or not re.match(r'\s*(//|#|$)', row) or not new.endswith(CODE_EXT):
                            solid.add(k)
            if solid:   # 다른 노드의 심볼에 붙은 주석·빈 줄·전처리 줄만으로는 노드를 만들지 않음
                where = {k: at for k, at in where.items() if k in solid}
            found = marks(text, old, new) if new.endswith(CODE_EXT) else []
            for k, at in where.items():
                node(k)['files'][new] = st
                node(k)['hunks'].append({'file': new, 'at': at, 'text': text, 'also': sorted(set(where) - {k}), 'marks': found})
        for kind, s, was in symbol_changes(before, after, [x for h in hunks for x in h[1]], [x for h in hunks for x in h[2]]):
            changes.append((new, before if kind == '뺌' else after, kind, s, was))
        new_lines = {x for h in hunks for x in h[2]}
        for line, what in names.get(new, ()):
            if line in new_lines:
                for k in owners.of(new, innermost(after, line)):
                    node(k)['names'].append([new, line, what])

    # 옮김: 한 파일에서 빠지고 다른 파일에 더해진 같은 이름(이름이 하나씩일 때만)
    added, gone = collections.defaultdict(list), collections.defaultdict(list)
    for c in changes:
        (added if c[2] == '더함' else gone if c[2] == '뺌' else {}).setdefault((c[3].name, c[3].kind), []).append(c)
    moved = {}
    for k in added.keys() & gone.keys():
        if len(added[k]) == len(gone[k]) == 1 and added[k][0][0] != gone[k][0][0]:
            moved[id(added[k][0][3])] = '%s 에서 옮김' % gone[k][0][0]
            moved[id(gone[k][0][3])] = '%s 로 옮김' % added[k][0][0]
    for f, syms, kind, s, was in changes:
        kind = moved.get(id(s), kind)
        for k in owners.of(f, innermost(syms, s.line)):
            node(k)['symbols'].append([kind, s.what, f, s.line])
            if f.endswith('.h') and s.access != 'private' and kind != '바꿈':
                tag = '' if s.access == 'public' else ' [protected]'
                node(k)['public'].append('%s%s  %s' % (kind, tag, '%s  →  %s' % (was.head, s.head) if was else s.head or s.what))
    return nodes, [list(x) for x in decls], notes, owners.nodes


def order(nodes, structure):
    """바탕 노드부터: 기대는 사슬이 짧은 차례, 노드가 아닌 묶음은 뒤."""
    return sorted(nodes, key=lambda k: (k not in structure, len(testrec.closure(structure, k)) if k in structure else 0, k))


def node_info(k, structure, suite, rng):
    """노드의 설명·장부·기대는 노드·시험(노드가 아닌 묶음은 빈 것)."""
    if k not in structure:
        return {}
    s = structure[k]
    return {'what': s.what, 'work': list(s.work), 'users': sorted(x for x, y in structure.items() if k in y.needs),
            'far': sum(1 for x in structure if x != k and k in testrec.closure(structure, x)),
            'tests': [[t, last_record(suite[t], rng) if t in suite else 'suite 에 없음'] for t in s.tests]}


def node_text(k, n, rng):
    out = ['# %s' % k]
    if 'what' in n:
        out += ['', n['what'], '', '- 범위: %s' % rng.title, '- 장부: %s' % ' '.join(n['work']),
                '- 이 노드에 기대는 노드: 바로 %d(%s), 사슬까지 %d' % (len(n['users']), ' '.join(n['users']) or '-', n['far'])]
        out += ['- 시험 %s: %s' % tuple(t) for t in n['tests']] or ['- 시험: 직접 붙은 것 없음']
    out += ['', '## 파일 %d' % len(n['files']), ''] + ['- %s %s' % (st, f) for f, st in sorted(n['files'].items())][:200]
    for title, rows in (('바뀐 공개 선언', n['public']), ('바뀐 심볼', ['%s  %s (%s:%d)' % tuple(x) for x in n['symbols']]),
                        ('이름 어긋남(바뀐 줄)', ['%s:%d  %s' % tuple(x) for x in n['names']])):
        if rows:
            out += ['', '## %s %d' % (title, len(rows)), ''] + ['- ' + x for x in rows]
    if n['hunks']:
        out += ['', '## 조각 %d' % len(n['hunks'])]
        for h in n['hunks']:
            fence = '`' * max(3, 1 + max((len(x) for x in re.findall('`+', h['text'])), default=0))
            out += ['', '### %s — %s' % (h['file'], ', '.join(h['at']) or '심볼 밖')] + (['같은 조각이 든 노드: ' + ' '.join(h['also'])] if h['also'] else [])
            out += ['', fence + 'diff', h['text'], fence]
    return '\n'.join(out) + '\n'


def cmd_diff(a):
    rng = Range(a.range)
    nodes, decls, notes, structure = collect(rng, a)
    if rng.new is None:
        fresh = testrec.git('ls-files', '--others', '--exclude-standard').splitlines()
        if fresh:
            notes.append('추적 안 된 새 파일은 뺌(git add 하면 봄): ' + ' '.join(fresh[:20]))
    suite = {t.key: t for t in testrec.load_suite()}
    out = os.path.join(ROOT, 'build', 'codeindex', 'diff')
    os.makedirs(out, exist_ok=True)
    for f in os.listdir(out):   # 지난 실행이 쓴 것
        if f in ('index.md', 'index.html', 'data.json') or re.fullmatch(r'\d\d+-.+\.md', f):
            os.remove(os.path.join(out, f))
    for k, n in nodes.items():
        n.update(node_info(k, structure, suite, rng))
    commits = testrec.git('rev-list', '--count', '%s..%s' % (rng.old, rng.new or 'HEAD')).strip()
    index = ['# %s' % rng.title, '', '커밋 %s · 파일 %d · 노드 %d' % (commits, len(rng.files), len(nodes)), '',
             '| 묶음 | 파일 | 공개 선언 | 심볼 | 이름 어긋남 | 조각 | 기대는 노드(바로) |', '|---|---:|---:|---:|---:|---:|---:|']
    seq = order(nodes, structure)
    for i, k in enumerate(seq, 1):
        n = nodes[k]
        name = '%02d-%s.md' % (i, k.strip('()').replace(' ', '_'))
        with open(os.path.join(out, name), 'w', encoding='utf-8', newline='\n') as f:
            f.write(node_text(k, n, rng))
        index.append('| [%s](%s) | %d | %d | %d | %d | %d | %s |' % (k, name, len(n['files']), len(n['public']), len(n['symbols']), len(n['names']), len(n['hunks']),
                                                                     len(n['users']) if 'users' in n else '-'))
    index += [''] + ['- ' + x for x in notes] if notes else []
    with open(os.path.join(out, 'index.md'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(index) + '\n')
    data = {'range': rng.title, 'root': slash(ROOT), 'commits': commits, 'files': len(rng.files), 'notes': notes, 'order': seq, 'nodes': nodes, 'decls': decls}
    with open(os.path.join(out, 'data.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump(data, f, ensure_ascii=False, indent=1)
    page = open(os.path.join(ROOT, 'scripts', 'codeindex.html'), encoding='utf-8').read()
    with open(os.path.join(out, 'index.html'), 'w', encoding='utf-8', newline='\n') as f:
        f.write(page.replace('__DATA__', json.dumps(data, ensure_ascii=False, separators=(',', ':')).replace('<', '\\u003c')))
    print('\n'.join(index))
    print('\n%s' % slash(os.path.relpath(out, ROOT)))
    return 0


def main():
    for s in (sys.stdout, sys.stderr):
        s.reconfigure(encoding='utf-8')
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    n = sub.add_parser('names', help='이름 규칙 검사')
    n.add_argument('paths', nargs='*')
    n.add_argument('--staged', action='store_true', help='커밋에 올린 줄만(pre-commit 훅)')
    d = sub.add_parser('diff', help='커밋 범위를 노드별로 묶은 리뷰 초벌')
    d.add_argument('range', nargs='?')
    d.add_argument('--no-names', action='store_true', help='이름 검사를 건너뜀')
    for x in (n, d):
        x.add_argument('--build', default=os.path.join(ROOT, 'build', 'windows-debug'))
        x.add_argument('--jobs', type=int, default=max(1, (os.cpu_count() or 4) - 3))
    a = ap.parse_args()
    try:
        return {'names': cmd_names, 'diff': cmd_diff}[a.cmd](a)
    except RuntimeError as e:
        print('오류: %s' % e, file=sys.stderr)
        return 2


if __name__ == '__main__':
    sys.exit(main())
