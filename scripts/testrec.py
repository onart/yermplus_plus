#!/usr/bin/env python3
"""시험 결과를 커밋에 묶는 실행기(spec-23 TR). 묶음 정의는 tests/suite.tsv, 기록은 tests/results/.

    python scripts/testrec.py run [이름...] [--kind gpu|unit] [--select] [--all] [--no-cov] [--backends vulkan,d3d11,...]
    python scripts/testrec.py select [--kind gpu|unit] [--platform web] [-v]
    python scripts/testrec.py status [--kind gpu|unit]
    python scripts/testrec.py plan [이름...] [--platform win,web,android,avd] [--full]   시험 전 보고(사용자 2026-11-18 규칙, 짓거나 돌리지 않음):
                                                   ① 근거(구조·커버리지 A·바탕·지난 기록) ② 빌드 범위(대상·백엔드·플랫폼) ③ 동작(블록이 검사하는 것·판정),
                                                   이름이 없으면 select 가 고른 것, 많으면 까닭별로 묶어 짧게. 종료 코드 돌릴 것 없음 0·있음 3
    python scripts/testrec.py run --platform web [--select] [이름...]   gpu 시험을 webgl·webgpu 로(scripts/gputest_web_headless.py, build/web-debug, EMSDK)
                                                   → tests/results/gpu/<이름>.web.tsv, vs_ref 는 같은 실행에서 찍은 win vulkan 그림 대비
    python scripts/testrec.py run --platform avd [--select] [이름...]       기기가 없을 때 AVD(에뮬레이터, 없으면 창 없이 띄우고 끝에 끔, YR_AVD·YR_AVD_GPU 기본 host, suite 의 skip=avd 는 뺌)
                                                   → <이름>.avd.tsv, 허용 차는 suite 의 tol·allow(android_tol 은 S23 것)
    python scripts/testrec.py run --platform android [--select] [이름...]   USB 기기(adb)의 vulkan·gles3 gputest 앱으로(APK 는 gradle -Pyrgputest)
                                                   → <이름>.android.tsv, 허용 차는 flags 의 android_tol·android_allow 가 있으면 그것
    python scripts/testrec.py mut <시험> <표>      돌연변이 결과(실행기는 저장소 밖)를 tests/results/mut/<이름>.win.tsv 로 — 줄마다 file·line·op·result·
                                                   killed_by·그 파일 blob(지금 blob 과 다르면 낡음), 시험 기록 머리 mut=잡음/전체
    python scripts/testrec.py run --audit          감사: 구조가 믿던 시험까지 돌려 놓침(믿었는데 바뀜)과 넣을 needs 제안을 보고
    python scripts/testrec.py why <시험> [--bisect] [--keep]   원인 좁히기: 마지막 통과 기록 대비 그 시험의 needs 사슬에서 바뀐 노드(가까운 것부터),
                                                   --bisect 면 그 사이 커밋을 그 시험 하나로 이분(build/testrec-bisect 워크트리)
run 은 끝에 tests/results/trust.win.tsv(돌림/믿음 표, 덮어씀)를 씁니다: 시험마다 ran(이 트리에서 돎)·audit(믿던 것을 감사로 돎)·
trusted(구조상 안 바뀌어 믿음)·stale(돌아야 하는데 안 돎)·excluded(perf·manual).

원칙(spec-23 §1-2): 시험은 프로그램 구조를 압니다. 시험마다 "덮는 위치"(A)를 커버리지·컴파일 의존으로 뽑아 blob 해시와 함께 적고,
다음에는 그 위치가 바뀐 시험만 다시 돌립니다(의도로 상정한 구조를 믿는 예측). 예측이 틀렸을 때의 최댓값은 전부 다시 돌리기입니다.

기록(시험마다 파일, 다시 돌릴 때 덮어씀 — 지난 값은 git 히스토리):
  tests/results/gpu/<블록>.win.tsv     백엔드 × 찍은 그림마다 한 줄: 통과·종료 코드·시간·alerts·결정성·그림 해시·vulkan 대비(최대 차·넘은 수)·
                                       지난 기록 대비(same/changed/worse/new)·돌린 트리·커밋·날짜
  tests/results/gpu/<블록>.win.gpu.tsv perf 시험만(spec-29 GT ④b — GPU 측정을 켜고 돎): 백엔드 × 판 × 노드마다 한 줄: 평균·마지막 ms·
                                       표본 수·통계 까닭·통계 다섯·측정 까닭·타일(시험 틀의 [gpu] 줄), 머리는 그림 기록과 같음
  tests/results/unit/<이름>.win.tsv    한 줄: 통과·종료 코드·시간(빌드+실행)
  tests/results/cov/gpu/<블록>.<백엔드>.tsv   A: 파일 · blob · 실행된 함수 줄 범위 · 알려진 함수 줄 범위(code), 또는 blob 만(whole)
  tests/results/cov/unit/<이름>.tsv            A: 컴파일 의존(cl /sourceDependencies)과 시험 폴더·paths 의 blob
머리 줄(# 로 시작)에 기기·드라이버·빌드 시간·suite 줄 해시를 적습니다.

다시 돌릴지(select)는 시험마다:
  - 기록이 없거나 통과하지 않았거나 suite 줄이 바뀌었으면 돌림.
  - A 의 whole 항목: 지금 blob 이 다르면 돌림. code 항목: 다르면 옛 blob 과 git diff -U0 해서, 바뀐 조각이 실행된 함수와 겹치거나
    어느 함수에도 들지 않으면(구조체·상수·전역 등) 돌림. 실행되지 않은 함수 안만 바뀌었으면 믿음. 옛 blob 이 없으면 돌림.
  - A 에 없는 바뀐 파일(기록의 커밋 대비): 코드(.cpp·.h …)는 실행도 포함도 안 된 것이라 믿음, 셰이더는 그 시험에 닿지 않은 것이라 믿음,
    상관없는 자리(문서·review·android·tool·tests/tool·scripts …)는 믿음, 그 밖(데이터·모르는 파일)은 돌림.
  - bases(B): 바탕이 돌게 되면 이 시험도 돎(전이).
번짐 멈춤(spec-23 §2-7, 사용자 2026-11-18): STRUCTURE.txt 에 contract 줄을 둔 노드(바탕)가 바뀌었을 때, 바뀐 것이 cpp 뿐이거나
  헤더의 공개 선언(clang AST — private 아닌 선언의 이름·꼴·템플릿 인자·기본 인자·constexpr 값, 함수 본문은 안 봄)이 그대로면 자동(auto),
  아니면 --keep-contract <노드>[,…] 로 사람이 표시(kept)해야 그 위로 번지지 않음. 어느 쪽이든 그 노드의 contract 시험이 이 트리에서 통과할 때만
  — run 은 contract 시험을 먼저 돌리고, 실패하면 멈춤을 풀어 위로 번진 시험까지 돌림. 멈춰 안 돌린 시험 기록 머리에 stop=<노드>:auto|kept.
  놓침은 run --audit.
빌드 노드 유예(spec-23 §2-8, 사용자 2026-11-19): 닿는 바뀐 노드가 BUILD·BUILD_SCRIPTS 뿐인 시험은 돌리지 않고 유예(trust 표 deferred,
  유예를 만든 커밋 deferred_commit) — 대신 대표 빌드 하나만(tool/ouroboros 의 cmake 면 ouroboros_vulkan, 그 밖은 yerm_gputest_vulkan, MSVC Debug).
  뒤 변경이 그 시험을 고르면 풀림, run --deferred 로 몰아 돌림, run --audit 는 유예도 돌림. 플래그·정의를 바꾸는 BUILD 변경의 위험은 사용자가 받아들임.
입력 지문(spec-23 §2-9, 사용자 2026-11-20): 기록 머리 own= 은 시험 자기 파일(시험 코드·셰이더·자료)의 경로:blob 목록 해시.
  select 는 own 이 다르면 돌림(자기 파일 바뀜), 같으면 자기 파일 diff 는 보지 않고 기대는 노드만 봄. 노드 비교 기준은 기록의 tree
  (찍은 작업본 그대로 — 커밋 전에 찍어도 그 내용과 비교), tree 객체가 없으면 기록의 commit. 커버리지 A 의 cmake 줄은 BUILD 로 봄(§2-8).
  규칙(사용자): suite 줄을 넣거나 시험 자기 파일을 바꾸는 세션이 같은 커밋 묶음에 기록까지 냄 — pre-commit 훅이 빠지면 경고(막지 않음).
결과 수치는 MSVC Debug 빌드(build/testrec-msvc)에서, A 는 LLVM 계측 빌드(build/testrec-cov)에서 같은 블록을 한 번 더 돌려 얻습니다.

환경 변수:
  YR_LLVM       LLVM 폴더(bin/clang-cl.exe·lld-link.exe·llvm-profdata.exe·llvm-cov.exe, lib/clang/<v>/lib/windows/clang_rt.profile-x86_64.lib).
                기본 build/llvm(공식 llvm/llvm-project 릴리스의 최소 묶음을 풀어 둔 곳, 저장소에는 넣지 않음).
  YR_KTX_TOOL   KTX2 도구(tools/ktx 는 KTX-Software 를 내려받아 짓기 때문에 다른 빌드의 것을 쓸 때).
  YR_GPUTEST_LOCK_ARGS  시험 앱에 넘길 잠금 인자(--lock-timeout N 등). 상한은 android 기기 잠금에도 씀.
GPU 시험 잠금(spec-23 TR, tests/gpu/yr_gputest_lock.h): perf 가 없는 시험은 공유(--lock-shared — 동작끼리 함께, 성능만 막음),
  perf 는 배타. android 는 시험 하나마다 기기 잠금 yerm_gpu_android_<시리얼>(배타)을 잡고, AVD 는 PC GPU 를 쓰므로 PC 공유 잠금도 함께.
android·web 결과는 같은 시험의 <이름>.android.tsv·.web.tsv 로 따로 붙습니다(이 실행기는 아직 win 만 돌림, status 가 「남은 것」으로 보임).
종료 코드: run 은 모두 통과 0·실패가 있음 1, select 는 다시 돌릴 것이 없음 0·있음 3, 오류 2.
"""
import argparse
import ctypes
import datetime
import fnmatch
import glob
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SUITE = os.path.join(ROOT, 'tests', 'suite.tsv')
RESULTS = os.path.join(ROOT, 'tests', 'results')
BACKENDS = ['vulkan', 'd3d11', 'd3d12', 'gl3']
BACKEND_DIRS = {'vulkan': 'vulkan', 'd3d11': 'd3d11', 'd3d12': 'd3d12', 'gl3': 'gl'}   # src/gfx/<폴더>
BACKEND_FILE = {'vulkan': 'vulkan', 'd3d11': 'd3d11', 'd3d12': 'd3d12', 'gl3': 'opengl3'}   # 그림 파일 이름에 쓰는 backendName()
PLATFORM = 'win'
CONFIG = 'Debug'
MSVC_DIR = os.path.join(ROOT, 'build', 'windows-debug')   # 프리셋·gputest.bat·툴 시험 스크립트와 같은 자리
COV_DIR = os.path.join(ROOT, 'build', 'testrec-cov')
HOST_TOOLS = ['yr_shaderc', 'yr_fontbake', 'yr_pack', 'yr_gltf', 'yr_imgcmp', 'yr_gpulock']   # yr_gpulock: 툴 시험 스크립트가 잠금에 씀
TOOL_VARS = {'yr_shaderc': 'YR_SHADER_TOOL', 'yr_fontbake': 'YR_FONT_TOOL', 'yr_pack': 'YR_PACK_TOOL', 'yr_gltf': 'YR_GLTF_TOOL'}

CODE_EXT = ('.cpp', '.cc', '.c', '.h', '.hpp', '.inl')
SHADER_EXT = ('.vert', '.frag', '.comp', '.glsl', '.geom', '.tesc', '.tese', '.rgen', '.rchit', '.rmiss')
SHADER_ROOTS = ['src/shaders', 'tests/gpu/shaders']
SHADER_INCLUDES = ['src/shaders/include', 'src/shaders/gfx']
# gpu 시험 모두가 기대는 것(커버리지가 보지 못함): 이 파일·폴더가 바뀌면 전부 돎.
GPU_GLOBAL_FILES = ['CMakeLists.txt', 'CMakePresets.json', 'src/**/CMakeLists.txt', 'src/**/*.cmake', 'tests/**/*.cmake']
GPU_GLOBAL_DIRS = ['cmake', 'externals', 'tools']
# 결과에 닿지 않는 자리(gpu·unit 공통).
IGNORE = ['*.md', 'LICENSE', 'review/*', '.claude/*', '.gitignore', '.gitattributes', 'android/*', 'tool/*', 'tests/tool/*',
          'tests/results/*', 'scripts/*', 'assets/*']
GPU_IGNORE = IGNORE + ['tests/unit/*']


def log(*a):
    print(*a, flush=True)


# ------------------------------------------------------------------ git
def git(*args, env=None, inp=None, check=True):
    p = subprocess.run(['git', '-C', ROOT] + list(args), input=inp, capture_output=True, text=True, encoding='utf-8', env=env)
    if check and p.returncode != 0:
        raise RuntimeError('git %s: %s' % (' '.join(args), p.stderr.strip()))
    return p.stdout


_case = None


def git_case(rel):
    """대소문자를 무시한 경로를 git 이 아는 꼴로(MSVC 의존 정보는 소문자)."""
    global _case
    if _case is None:
        _case = {}
        for f in git('ls-files', '-co', '--exclude-standard').splitlines():
            _case[f.lower()] = f
    return _case.get(rel.lower(), rel)


def blobs(paths, write=False):
    """지금 작업본 파일들의 blob 해시. write 면 객체도 써 둠(나중에 diff 할 옛 내용)."""
    paths = [p for p in paths if os.path.isfile(os.path.join(ROOT, p))]
    if not paths:
        return {}
    args = ['hash-object'] + (['-w'] if write else []) + ['--stdin-paths']
    out = git(*args, inp='\n'.join(paths) + '\n').split()
    return dict(zip(paths, out))


_OWN_FILES = None


def own_files(test):
    """시험 자기 파일(STRUCTURE.txt 머리 규칙 — 블록 cpp·셰이더·자료, tests/unit/<이름>/·tests/tool 의 그 시험 것)."""
    global _OWN_FILES
    if _OWN_FILES is None:
        idx = StructureIndex(SourceMaps())
        _OWN_FILES = {}
        for f, ts in idx.test_files.items():
            for k in ts:
                _OWN_FILES.setdefault(k, set()).add(f)
    return sorted(_OWN_FILES.get(test.key, ()))


def own_print(test, staged=False):
    """입력 지문 own=: 자기 파일 경로:blob 목록의 해시(12). staged 면 색인의 blob(pre-commit 훅)."""
    files = own_files(test)
    if not files:
        return '-'
    if staged:
        m = {}
        for ln in git('ls-files', '-s', '--', *files).splitlines():
            meta, path = ln.split('\t', 1)
            m[path] = meta.split()[1]
    else:
        m = blobs(files)
    text = ''.join('%s:%s\n' % (f, m.get(f, '-')) for f in files)
    return hashlib.sha1(text.encode('utf-8')).hexdigest()[:12]


def tree_exists(t):
    return bool(t) and subprocess.run(['git', '-C', ROOT, 'cat-file', '-e', t + '^{tree}'], capture_output=True).returncode == 0


class Snapshot:
    """지금 작업본(추적 + 추적 안 된 파일, tests/results 뺌)을 임시 색인에 올린 트리. 출처 칸과 폴더 해시에 씀."""

    def __init__(self):
        fd, self.index = tempfile.mkstemp(prefix='testrec_index_')
        os.close(fd)
        os.remove(self.index)
        env = dict(os.environ, GIT_INDEX_FILE=self.index)
        self.env = env
        git('read-tree', 'HEAD', env=env)
        git('add', '-A', '--', '.', ':(exclude)tests/results', env=env)
        self.tree = git('write-tree', env=env).strip()
        self.commit = git('rev-parse', 'HEAD').strip()
        # 기록 파일을 뺀 작업본이 HEAD 와 다른가(커밋 칸에 + 를 붙임)
        self.dirty = git('status', '--porcelain', '--', '.', ':(exclude)tests/results').strip() != ''

    def dir_hash(self, prefix):
        p = subprocess.run(['git', '-C', ROOT, 'write-tree', '--prefix=%s/' % prefix], env=self.env, capture_output=True, text=True)
        return p.stdout.strip() if p.returncode == 0 else 'missing'

    def close(self):
        if os.path.exists(self.index):
            os.remove(self.index)


def changed_since(commit, now_tree=None):
    """기록의 커밋(또는 tree) 대비 바뀐 파일(작업본 포함)과 추적 안 된 새 파일. now_tree 가 있으면 두 tree 의 차이(내용 그대로)."""
    if now_tree:
        return {f for f in git('diff', '--name-only', commit, now_tree, check=False).splitlines() if not f.startswith('tests/results/')}
    out = set(git('diff', '--name-only', commit, check=False).splitlines())
    out |= set(git('ls-files', '--others', '--exclude-standard').splitlines())
    return {f for f in out if not f.startswith('tests/results/')}


def hunks(old_blob, path):
    """옛 blob 대비 지금 파일의 바뀐 조각(옛 쪽 줄 범위). 옛 blob 이 없으면 None."""
    if subprocess.run(['git', '-C', ROOT, 'cat-file', '-e', old_blob]).returncode != 0:
        return None
    new_blob = blobs([path], write=True).get(path)
    if new_blob is None:
        return None
    out = git('diff', '-U0', '--no-color', old_blob, new_blob)
    res = []
    for m in re.finditer(r'^@@ -(\d+)(?:,(\d+))? \+', out, re.M):
        a = int(m.group(1))
        n = 1 if m.group(2) is None else int(m.group(2))
        res.append((a, a + n - 1) if n > 0 else (a, a + 1))   # 넣기만 한 조각은 그 앞뒤 줄
    return res


def overlaps(r, ranges):
    return any(r[0] <= b and a <= r[1] for a, b in ranges)


def inside(r, ranges):
    return any(a <= r[0] and r[1] <= b for a, b in ranges)


def parse_ranges(s):
    if s in ('', '-'):
        return []
    return [tuple(int(x) for x in t.split('-')) for t in s.split(',')]


def fmt_ranges(rs):
    rs = sorted(set(rs))
    merged = []
    for a, b in rs:
        if merged and a <= merged[-1][1] + 1:
            merged[-1][1] = max(merged[-1][1], b)
        else:
            merged.append([a, b])
    return ','.join('%d-%d' % (a, b) for a, b in merged) or '-'


def match_any(path, pats):
    return any(fnmatch.fnmatchcase(path, p) for p in pats)


def expand(patterns):
    """glob 목록(파일 또는 폴더) → 저장소 파일들."""
    files = []
    for pat in patterns:
        full = os.path.join(ROOT, pat)
        if os.path.isdir(full):
            files += [os.path.relpath(f, ROOT).replace('\\', '/') for f in glob.glob(os.path.join(full, '**', '*'), recursive=True)
                      if os.path.isfile(f)]
        else:
            files += [os.path.relpath(f, ROOT).replace('\\', '/') for f in glob.glob(full, recursive=True) if os.path.isfile(f)]
    return sorted(set(files))


# ------------------------------------------------------------------ suite
class Test:
    def __init__(self, cols, line):
        (self.kind, self.name, self.size, self.frames, self.tol, self.dtol, self.allow, bases, paths, flags, self.note) = cols
        self.size = '640x360' if self.size == '-' else self.size
        self.frames = '10' if self.frames == '-' else self.frames
        self.bases = [] if bases == '-' else bases.split(',')
        self.paths = [] if paths == '-' else paths.split(',')
        self.flags = set() if flags == '-' else set(flags.split(','))
        # block=<블록>: 다른 이름의 판(같은 블록을 env 로 다르게), env=<K>=<V>[+<K>=<V>]: 블록 앞에 둘 환경 변수(--env)
        self.block = next((f[6:] for f in self.flags if f.startswith('block=')), self.name)
        self.env = [e for f in self.flags if f.startswith('env=') for e in f[4:].split('+')]
        # skip= 는 그 플랫폼에서 돌지 않는다는 표시일 뿐 다른 플랫폼의 결과에 닿지 않으므로 줄 해시에서 뺌(넣어도 기록이 낡지 않게).
        # android_tol:·android_allow: 도 android 판정에만 쓰는 값이라 뺌(사용자 2026-11-21) — 그림은 그대로이고 쓴 값은 기록 머리 tol·allow 에 남음
        hl = '	'.join(c if i != 9 else (','.join(f for f in c.split(',') if not f.startswith(('skip=', 'android_tol:', 'android_allow:'))) or '-')
                        for i, c in enumerate(line.split('	')))
        self.line_hash = hashlib.sha256(hl.encode('utf-8')).hexdigest()[:12]
        self.line = line.rstrip('\r\n')   # pre-commit 기록 검사(§2-9)가 HEAD 의 줄과 견줌
        self.skip = {p for f in self.flags if f.startswith('skip=') for p in f[5:].split('+')}

    def notimpl(self, backend):
        """notimpl=<백엔드>+<백엔드>: 그 백엔드에는 이 시험이 보는 것을 우리가 아직 만들지 않음 — 돌리지 않고 not tested 로 적음(spec-23 TR)."""
        return any(f.startswith('notimpl=') and backend in f[8:].split('+') for f in self.flags)

    def noref(self, backend):
        """vulkan 그림과 대조하지 않는 백엔드: noref(전부) 또는 noref=<백엔드>+<백엔드>(그 백엔드만 — 블록이 일부러 안 그리는 거절 길 등)."""
        return 'noref' in self.flags or any(f.startswith('noref=') and backend in f[6:].split('+') for f in self.flags)

    @property
    def key(self):
        return '%s/%s' % (self.kind, self.name)

    def base_names(self):
        return [b.lstrip('=') for b in self.bases]

    def record_path(self, platform=PLATFORM):
        return os.path.join(RESULTS, self.kind, '%s.%s.tsv' % (self.name, platform))

    def cov_paths(self):
        if self.kind == 'tool':
            return []
        if self.kind == 'gpu':
            return [os.path.join(RESULTS, 'cov', 'gpu', '%s.%s.tsv' % (self.name, b)) for b in BACKENDS]
        return [os.path.join(RESULTS, 'cov', 'unit', '%s.tsv' % self.name)]


def load_suite():
    tests = []
    for line in open(SUITE, encoding='utf-8'):
        line = line.rstrip('\r\n')
        if not line or line.startswith('#'):
            continue
        cols = line.split('\t')
        if len(cols) != 11:
            raise RuntimeError('suite.tsv: 칸이 11 개가 아님: %s' % line)
        tests.append(Test(cols, line))
    return tests


# ------------------------------------------------------------------ 기록 읽고 쓰기
def read_tsv(path):
    """(머리 dict, 칸 이름, 줄 dict 목록). 없으면 None."""
    if not os.path.isfile(path):
        return None
    return parse_tsv(open(path, encoding='utf-8').read())


def parse_tsv(text):
    head, cols, rows = {}, None, []
    for line in text.splitlines():
        line = line.rstrip('\r\n')
        if line.startswith('#'):
            for kv in line[1:].strip().split('\t'):
                if '=' in kv:
                    k, v = kv.split('=', 1)
                    head[k.strip()] = v
        elif cols is None:
            cols = line.split('\t')
        elif line:
            rows.append(dict(zip(cols, line.split('\t'))))
    return head, cols, rows


def write_tsv(path, head, cols, rows):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        items = list(head.items())
        for i in range(0, len(items), 4):
            f.write('# ' + '\t'.join('%s=%s' % kv for kv in items[i:i + 4]) + '\n')
        f.write('\t'.join(cols) + '\n')
        for r in rows:
            f.write('\t'.join(str(r.get(c, '-')) for c in cols) + '\n')


# ------------------------------------------------------------------ 빌드
_vcenv = None


def vcenv():
    global _vcenv
    if _vcenv is None:
        vswhere = os.path.join(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'), 'Microsoft Visual Studio', 'Installer', 'vswhere.exe')
        vs = subprocess.run([vswhere, '-latest', '-property', 'installationPath'], capture_output=True, text=True).stdout.strip()
        bat = os.path.join(vs, 'VC', 'Auxiliary', 'Build', 'vcvars64.bat')
        out = subprocess.run('"%s" >nul 2>&1 && set' % bat, shell=True, capture_output=True, text=True, encoding='mbcs').stdout
        _vcenv = dict(os.environ)
        for line in out.splitlines():
            if '=' in line:
                k, v = line.split('=', 1)
                _vcenv[k] = v
        _vcenv['VK_LOADER_LAYERS_DISABLE'] = '~implicit~'   # 이 PC 의 암묵 레이어(OBS·Steam 등)가 검증 오류를 냄
        # 컴파일러 메시지를 영어로(scripts/_env.bat 과 같음): 영어 접두어는 ASCII 라 코드 페이지와 무관. VS 영어 언어 팩이 없으면
        # 듣지 않으므로 main() 이 콘솔 코드 페이지도 65001 로 고정함. 근본 수리는 cmake/YrMsvcDeps.cmake(configure 가 65001 바이트로 적고
        # 런처 yr_cl_deps 가 빌드 때 cl 출력 접두어를 그 바이트로 바꿈)와 빌드 전 check_deps().
        _vcenv['VSLANG'] = '1033'
    return _vcenv


def sh(cmd, log_path=None, env=None, cwd=None):
    t0 = time.time()
    with open(log_path, 'w', encoding='utf-8', errors='replace') if log_path else open(os.devnull, 'w') as lf:
        p = subprocess.run(cmd, stdout=lf, stderr=subprocess.STDOUT, env=env or vcenv(), cwd=cwd)
    return p.returncode, time.time() - t0


_deps_ok = set()


def check_deps(bd):
    """빌드 전 헤더 의존 접두어 검사(백로그 ND, cmake/YrMsvcDeps.cmake -P — scripts/build.bat 과 같음). rules.ninja 의 /showIncludes
    접두어 바이트가 지금 콘솔에서 cl 이 찍는 것과 다르면 ninja 가 헤더 의존을 0 개로 적어 낡은 obj 로 지으므로 멈춤. 다시 configure 하지 않음."""
    if bd in _deps_ok:
        return
    p = subprocess.run(['cmake', '-DYR_DIR=' + bd, '-P', os.path.join(ROOT, 'cmake', 'YrMsvcDeps.cmake')],
                       capture_output=True, env=vcenv())
    if p.returncode:
        raise RuntimeError('헤더 의존 접두어 검사 실패: %s\n%s' % (bd, (p.stdout + p.stderr).decode('utf-8', 'replace').strip()))
    _deps_ok.add(bd)


def logdir():
    d = os.path.join(ROOT, 'build', 'testrec', 'logs')
    os.makedirs(d, exist_ok=True)
    return d


def ensure_tools():
    """호스트 도구를 시험하는 트리에서 짓습니다(셰이더·팩을 굽는 도구도 시험 대상). ktx 는 YR_KTX_TOOL 이 있으면 그것."""
    paths = {}
    for t in HOST_TOOLS:
        bd = os.path.join(ROOT, 'build', 'tools', t)
        if not os.path.isfile(os.path.join(bd, 'CMakeCache.txt')):
            rc, _ = sh(['cmake', '-S', os.path.join(ROOT, 'tools', t), '-B', bd, '-G', 'Ninja'], os.path.join(logdir(), 'tool_%s_cfg.log' % t))
            if rc:
                raise RuntimeError('도구 구성 실패: %s' % t)
        check_deps(bd)
        rc, _ = sh(['cmake', '--build', bd, '--config', 'Release'], os.path.join(logdir(), 'tool_%s.log' % t))
        if rc:
            raise RuntimeError('도구 빌드 실패: %s (build/testrec/logs/tool_%s.log)' % (t, t))
        paths[t] = os.path.join(bd, 'bin', t + '.exe').replace('\\', '/')
    ktx = os.environ.get('YR_KTX_TOOL') or os.path.join(ROOT, 'build', 'tools', 'ktx', 'bin', 'ktx.exe')
    paths['ktx'] = ktx.replace('\\', '/')
    return paths


def tool_defs(tools):
    d = ['-D%s=%s' % (TOOL_VARS[t], tools[t]) for t in TOOL_VARS]
    return d + ['-DYR_KTX_TOOL=%s' % tools['ktx']]


def llvm_dir():
    return os.environ.get('YR_LLVM') or os.path.join(ROOT, 'build', 'llvm')


def configure(cov, tools):
    bd = COV_DIR if cov else MSVC_DIR
    if os.path.isfile(os.path.join(bd, 'CMakeCache.txt')):
        return bd
    args = ['cmake', '-S', ROOT, '-B', bd, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=' + CONFIG] + tool_defs(tools)
    if cov:
        L = llvm_dir()
        prof = glob.glob(os.path.join(L, 'lib', 'clang', '*', 'lib', 'windows', 'clang_rt.profile-x86_64.lib'))
        if not prof or not os.path.isfile(os.path.join(L, 'bin', 'clang-cl.exe')):
            raise RuntimeError('LLVM 이 없습니다: %s (YR_LLVM)' % L)
        f = '-fprofile-instr-generate -fcoverage-mapping'
        args += ['-DCMAKE_C_COMPILER=' + os.path.join(L, 'bin', 'clang-cl.exe'), '-DCMAKE_CXX_COMPILER=' + os.path.join(L, 'bin', 'clang-cl.exe'),
                 '-DCMAKE_LINKER=' + os.path.join(L, 'bin', 'lld-link.exe'), '-DCMAKE_C_FLAGS=' + f, '-DCMAKE_CXX_FLAGS=' + f,
                 '-DCMAKE_EXE_LINKER_FLAGS=' + prof[0].replace('\\', '/')]
    rc, _ = sh(args, os.path.join(logdir(), 'configure_%s.log' % ('cov' if cov else 'msvc')))
    if rc:
        raise RuntimeError('구성 실패: %s' % bd)
    return bd


def build_target(bd, target):
    check_deps(bd)
    rc, sec = sh(['cmake', '--build', bd, '--target', target], os.path.join(logdir(), 'build_%s_%s.log' % (os.path.basename(bd), target)))
    if rc:
        raise RuntimeError('빌드 실패: %s %s (build/testrec/logs)' % (os.path.basename(bd), target))
    return sec


STAGE_DIR = 'tests/gpu/stages'
STAGE_PACK = os.path.join(ROOT, 'build', 'testrec', 'stages.yrpack')


def bake_stage_pack(tools):
    """tests/gpu/stages 를 CMake 가 만든 목록(yr_gputest_stages.yrpack.list)으로 그 자리에서 구움 — 시험 앱에 --stage-pack 으로 넘김(spec-23 TR)."""
    lst = os.path.join(MSVC_DIR, 'yr_gputest_stages', 'yr_gputest_stages.yrpack.list')
    if not os.path.isfile(lst):
        raise RuntimeError('장 팩 목록이 없음(먼저 구성): %s' % lst)
    os.makedirs(os.path.dirname(STAGE_PACK), exist_ok=True)
    rc, _ = sh([tools['yr_pack'], lst, '-o', STAGE_PACK, '--root', os.path.join(ROOT, STAGE_DIR)], os.path.join(logdir(), 'stage_pack.log'))
    if rc:
        raise RuntimeError('장 팩 굽기 실패(build/testrec/logs/stage_pack.log)')
    return STAGE_PACK


def build_gputest(bd, target, snap):
    """시험 앱 빌드. 지난 빌드의 트리 대비 바뀐 것이 장 파일(tests/gpu/stages)뿐이면 건너뜀 — 장은 --stage-pack 으로 읽음(spec-23 TR)."""
    stamp = os.path.join(ROOT, 'build', 'testrec', 'stamp', '%s.%s' % (os.path.basename(bd), target))
    if os.path.isfile(stamp) and os.path.isfile(exe_path(bd, target[len('yerm_gputest_'):])):
        old = open(stamp, encoding='utf-8').read().strip()
        changed = [f for f in git('diff', '--name-only', old, snap.tree, check=False).splitlines() if f]
        if old == snap.tree or (changed and all(f.startswith(STAGE_DIR + '/') for f in changed)):
            log('build skip %s %s(%s)' % (os.path.basename(bd), target, '같은 트리' if old == snap.tree else '장 파일만 바뀜 %d' % len(changed)))
            return 0.0
    sec = build_target(bd, target)
    os.makedirs(os.path.dirname(stamp), exist_ok=True)
    with open(stamp, 'w', encoding='utf-8') as f:
        f.write(snap.tree + '\n')
    return sec


def lock_args(test):
    """시험 앱 잠금 인자: perf 는 배타(앱 기본), 나머지는 공유. YR_GPUTEST_LOCK_ARGS 를 덧붙임."""
    return ([] if 'perf' in test.flags else ['--lock-shared']) + os.environ.get('YR_GPUTEST_LOCK_ARGS', '').split()


def exe_path(bd, backend):
    return os.path.join(bd, 'bin', CONFIG, 'yerm_gputest_%s.exe' % backend)


def device():
    p = subprocess.run(['powershell', '-NoProfile', '-Command',
                        'Get-CimInstance Win32_VideoController | ForEach-Object { $_.Name + "|" + $_.DriverVersion }'],
                       capture_output=True, text=True)
    lines = [l.strip() for l in p.stdout.splitlines() if l.strip()]
    pick = [l for l in lines if 'Microsoft' not in l] or lines or ['unknown|unknown']
    name, _, drv = pick[0].partition('|')
    return name, drv


# ------------------------------------------------------------------ 구조 자료(A)
class SourceMaps:
    """셰이더 → 그것을 쓰는 코드 파일, 컴파일 의존(소스 → 헤더). A 의 whole 항목을 만들 때 씀."""

    def __init__(self):
        self.files = git('ls-files', '-co', '--exclude-standard').splitlines()
        self.shader_files = [f for f in self.files if f.endswith(SHADER_EXT) and any(f.startswith(r + '/') for r in SHADER_ROOTS)]
        inc = {}
        for f in self.shader_files:
            d = os.path.dirname(f)
            deps = []
            for m in re.finditer(r'^\s*#\s*include\s+"([^"]+)"', open(os.path.join(ROOT, f), encoding='utf-8', errors='replace').read(), re.M):
                for base in [d] + SHADER_INCLUDES:
                    cand = os.path.normpath(os.path.join(base, m.group(1))).replace('\\', '/')
                    if cand in inc or os.path.isfile(os.path.join(ROOT, cand)):
                        deps.append(cand)
                        break
            inc[f] = deps
        self.shader_inc = inc
        self._yrsh = {}
        self._deps = None

    def shaders_of(self, code_file):
        """코드 파일이 #include 하는 <a/b>_<ext>_yrsh.h 의 원본 셰이더와 그 include 들."""
        if code_file not in self._yrsh:
            found = set()
            try:
                text = open(os.path.join(ROOT, code_file), encoding='utf-8', errors='replace').read()
            except OSError:
                text = ''
            for m in re.finditer(r'"([\w/]+)_(\w+)_yrsh\.h"', text):
                rel = '%s.%s' % (m.group(1), m.group(2))
                for r in SHADER_ROOTS:
                    cand = '%s/%s' % (r, rel)
                    if cand in self.shader_inc:
                        stack = [cand]
                        while stack:
                            s = stack.pop()
                            if s not in found:
                                found.add(s)
                                stack += self.shader_inc.get(s, [])
            self._yrsh[code_file] = found
        return self._yrsh[code_file]

    def header_deps(self):
        """MSVC 빌드의 ninja 의존 정보: 소스(저장소 경로) → 헤더 집합."""
        if self._deps is None:
            self._deps = {}
            env = vcenv()
            comp = subprocess.run(['ninja', '-C', MSVC_DIR, '-t', 'compdb'], capture_output=True, text=True, env=env, encoding='utf-8', errors='replace').stdout
            obj2src = {}
            for e in json.loads(comp or '[]'):
                src = os.path.normcase(os.path.abspath(os.path.join(e['directory'], e['file'])))
                obj2src[os.path.normcase(os.path.abspath(os.path.join(e['directory'], e['output'])))] = src
            out = subprocess.run(['ninja', '-C', MSVC_DIR, '-t', 'deps'], capture_output=True, text=True, env=env, encoding='utf-8', errors='replace').stdout
            cur = None
            for line in out.splitlines():
                if line and not line.startswith(' '):
                    obj = os.path.normcase(os.path.abspath(os.path.join(MSVC_DIR, line.split(':')[0])))
                    src = obj2src.get(obj)
                    cur = self._deps.setdefault(rel_repo(src), set()) if src and rel_repo(src) else None
                elif cur is not None and line.strip():
                    h = rel_repo(os.path.abspath(os.path.join(MSVC_DIR, line.strip())))
                    if h:
                        cur.add(h)
        return self._deps


def rel_repo(p):
    """저장소 안 경로면 git 꼴 상대 경로, 아니면(externals·build·밖) None."""
    if not p:
        return None
    p = os.path.normcase(os.path.abspath(p))
    root = os.path.normcase(ROOT)
    if not p.startswith(root + os.sep):
        return None
    rel = os.path.relpath(p, root).replace('\\', '/')
    if rel.startswith(('externals/', 'build/', '.claude/')):
        return None
    return git_case(rel)


DATA_TEXT_EXT = ('.yrstage', '.txt', '.gltf', '.json', '.yrpipe')


def data_refs(files, maps):
    """코드 파일들이 이름으로 부르는 시험 자료(tests/gpu 의 models·stages·textures·sprites·tilemaps·fonts)와, 그 자료(장 파일 등)가 다시 부르는 것.
    이름은 파일 이름, tests/gpu 기준 경로, 확장자 뺀 경로(장의 "stages/mats/floor" → stages/mats/floor.txt) 중 하나."""
    data = [f for f in maps.files if f.startswith(('tests/gpu/models/', 'tests/gpu/stages/', 'tests/gpu/scripts/', 'tests/gpu/textures/', 'tests/gpu/sprites/', 'tests/gpu/tilemaps/', 'tests/gpu/fonts/'))]
    names = {}
    for d in data:
        rel = d[len('tests/gpu/'):]
        names[d] = [os.path.basename(d), rel, os.path.splitext(rel)[0] + '"']
    found = set()
    todo = list(files)
    seen = set()
    while todo:
        cf = todo.pop()
        if cf in seen:
            continue
        seen.add(cf)
        try:
            text = open(os.path.join(ROOT, cf), encoding='utf-8', errors='replace').read()
        except OSError:
            continue
        for d in data:
            if d not in found and any(n in text for n in names[d]):
                found.add(d)
                if d.endswith(DATA_TEXT_EXT):
                    todo.append(d)
    return found


def coverage_entries(test, backend, exe, maps, snap):
    """계측 앱으로 블록을 한 번 돌려 A 를 만듭니다. (항목 목록, 실행/전체 함수 수, 종료 코드)."""
    L = llvm_dir()
    work = os.path.join(ROOT, 'build', 'testrec', 'cov', '%s_%s' % (test.name, backend))
    if os.path.isdir(work):
        shutil.rmtree(work)
    os.makedirs(os.path.join(work, 'out'))
    env = dict(vcenv(), LLVM_PROFILE_FILE=os.path.join(work, 'run.profraw'))
    cmd = [exe, '--block', test.block, '--size', test.size, '--frames', test.frames, '--out', os.path.join(work, 'out'), '--stage-pack', STAGE_PACK] + \
        [x for e in test.env for x in ('--env', e)] + lock_args(test)
    rc, _ = sh(cmd, os.path.join(work, 'run.log'), env=env)
    prof = os.path.join(work, 'run.profdata')
    if subprocess.run([os.path.join(L, 'bin', 'llvm-profdata.exe'), 'merge', '-sparse', os.path.join(work, 'run.profraw'), '-o', prof]).returncode:
        raise RuntimeError('llvm-profdata 실패: %s %s' % (test.name, backend))
    js = os.path.join(work, 'export.json')
    with open(js, 'w', encoding='utf-8') as f:
        if subprocess.run([os.path.join(L, 'bin', 'llvm-cov.exe'), 'export', '-format=text', '-skip-expansions', '-instr-profile=' + prof, exe],
                          stdout=f).returncode:
            raise RuntimeError('llvm-cov 실패: %s %s' % (test.name, backend))
    data = json.load(open(js, encoding='utf-8'))
    hit, funcs = {}, {}
    nall = nhit = 0
    for d in data['data']:
        for fn in d['functions']:
            nall += 1
            ex = fn['count'] > 0
            nhit += ex
            span = {}
            for r in fn['regions']:
                a, b = span.get(r[5], (r[0], r[2]))
                span[r[5]] = (min(a, r[0]), max(b, r[2]))
            for fid, ab in span.items():
                rel = rel_repo(fn['filenames'][fid])
                if not rel:
                    continue
                funcs.setdefault(rel, []).append(ab)
                if ex:
                    hit.setdefault(rel, []).append(ab)
    shutil.rmtree(work, ignore_errors=True)   # profraw·json 은 크므로(수십 MB) 남기지 않음
    code = set(hit)
    deps = maps.header_deps()
    headers = set()
    for f in code:
        headers |= deps.get(f, set())
    whole = (headers - code)
    for f in code | headers:
        whole |= maps.shaders_of(f)
    whole |= data_refs(code | headers, maps)
    whole |= set(expand(test.paths))
    whole |= set(expand(GPU_GLOBAL_FILES))
    allf = sorted(code | whole)
    bl = blobs(allf, write=True)
    rows = []
    for f in allf:
        if f not in bl:
            continue
        if f in code:
            rows.append({'path': f, 'kind': 'code', 'blob': bl[f], 'hit': fmt_ranges(hit[f]), 'funcs': fmt_ranges(funcs.get(f, hit[f]))})
        else:
            rows.append({'path': f, 'kind': 'whole', 'blob': bl[f], 'hit': '-', 'funcs': '-'})
    for d in GPU_GLOBAL_DIRS:
        rows.append({'path': d + '/', 'kind': 'dir', 'blob': snap.dir_hash(d), 'hit': '-', 'funcs': '-'})
    return rows, '%d/%d' % (nhit, nall), rc


COV_COLS = ['path', 'kind', 'blob', 'hit', 'funcs']


# ------------------------------------------------------------------ select
def judge_entries(rows, snap):
    """A 항목 대비 지금: (바뀜 여부, 까닭)."""
    files = [r['path'] for r in rows if r['kind'] != 'dir']
    now = blobs(files)
    for r in rows:
        p = r['path']
        if p.endswith('CMakeLists.txt') or p.endswith('.cmake'):
            continue   # cmake 줄은 BUILD 로 봄 — 구조 쪽 §2-8 유예가 맡음(§2-9)
        if r['kind'] == 'dir':
            if snap.dir_hash(p.rstrip('/')) != r['blob']:
                return True, '%s 바뀜(전부)' % p
            continue
        cur = now.get(p)
        if cur == r['blob']:
            continue
        if cur is None:
            return True, '%s 없어짐' % p
        if r['kind'] == 'whole':
            return True, '%s 바뀜' % p
        hs = hunks(r['blob'], p)
        if hs is None:
            return True, '%s 옛 blob 없음' % p
        hit, fn = parse_ranges(r['hit']), parse_ranges(r['funcs'])
        for h in hs:
            if overlaps(h, hit):
                return True, '%s:%d-%d 실행된 함수' % (p, h[0], h[1])
            if not inside(h, fn):
                return True, '%s:%d-%d 함수 밖' % (p, h[0], h[1])
    return False, ''


def judge_unknown(test, rows_list, commit):
    """A 에 없는 바뀐 파일."""
    known = set()
    for rows in rows_list:
        known |= {r['path'] for r in rows}
    ign = GPU_IGNORE if test.kind == 'gpu' else IGNORE
    try:
        changed = changed_since(commit)
    except RuntimeError:
        return True, '기록 커밋 %s 을 모름' % commit[:10]
    for f in sorted(changed):
        if f in known or match_any(f, ign):
            continue
        if test.kind == 'unit':
            if f.startswith('tests/unit/%s/' % test.name):
                return True, '%s 새 파일' % f
            continue
        if f.endswith(CODE_EXT) or f.endswith(SHADER_EXT):
            continue
        if any(f.startswith(d + '/') for d in GPU_GLOBAL_DIRS):
            continue   # dir 항목이 봄
        if f.startswith('tests/gpu/') or f.startswith('src/'):
            return True, '%s 모르는 자료' % f
    return False, ''


def select(tests, snap, verbose=False):
    """{key: (돌림 여부, 까닭)}"""
    verdict = {}
    for t in tests:
        rec = read_tsv(t.record_path())
        if rec is None:
            verdict[t.key] = (True, '기록 없음')
            continue
        head, _, rows = rec
        if head.get('suite') != t.line_hash:
            verdict[t.key] = (True, 'suite 줄 바뀜')
            continue
        if any(r.get('result') not in OK_RESULTS for r in rows):
            verdict[t.key] = (True, '지난 기록이 통과 아님')
            continue
        if t.kind == 'tool':
            verdict[t.key] = (False, '')   # 툴 시험은 계측 빌드가 없어 A 가 없음 — 구조만으로 판정
            continue
        covs = [read_tsv(p) for p in t.cov_paths()]
        if any(c is None for c in covs):
            verdict[t.key] = (True, 'A 없음')
            continue
        res = (False, '')
        for c in covs:
            res = judge_entries(c[2], snap)
            if res[0]:
                if t.kind == 'gpu':
                    res = (True, '%s: %s' % (c[0].get('backend', '?'), res[1]))
                break
        if not res[0]:
            res = judge_unknown(t, [c[2] for c in covs], head.get('commit', 'HEAD'))
        verdict[t.key] = res
    # 바탕(B) 전이
    by_name = {(t.kind, t.name): t for t in tests}
    changed = True
    while changed:
        changed = False
        for t in tests:
            if verdict[t.key][0]:
                continue
            for b in t.base_names():
                bt = by_name.get((t.kind, b))
                if bt and verdict[bt.key][0]:
                    verdict[t.key] = (True, '바탕 %s 이 돎' % b)
                    changed = True
                    break
    return verdict


# ------------------------------------------------------------------ run
OK_RESULTS = ('pass', 'nottested')   # nottested: 우리가 아직 만들지 않은 것(notimpl) — 실패도 통과도 아님, 따로 셈
SUMMARY = re.compile(r'\[gputest\] block=\S+ backend=\S+ size=\S+ frames=\d+ images=(\d+) exit=(-?\d+) time_ms=(\d+) alerts=(\d+)')
CMP = re.compile(r'^(same|within|allowed|DIFF|MISMATCH)\b', re.M)
CMP_NUM = re.compile(r'differ (\d+), over [^:]+: (\d+) \(allow -?\d+\), max ([0-9.eE+-]+|nan|inf|-?nan\S*|-?inf)')


def sha(path):
    """그림 해시: yrimg 머리(96 바이트) 중 크기·성분 수·형(앞 24 바이트)과 픽셀만. 꼬리표(블록·백엔드 이름)·엔진 포맷은 뺌 —
    그래야 백엔드·블록이 달라도 픽셀이 같으면 해시가 같음(mesh_flat = mesh)."""
    b = open(path, 'rb').read()
    return hashlib.sha256(b[:24] + b[96:]).hexdigest()[:16]


SUMMARY_LINE = re.compile(r'\[gputest\] block=\S+ backend=\S+ size=\S+ frames=\d+ images=[^\n]*')


def run_marks(text):
    """요약 줄 끝의 skip=<기능>[,…]·notimpl=<무엇>[,…](yr_gputest.h 「그리지 않은 부분」)."""
    m = SUMMARY_LINE.search(text or '')
    line = m.group() if m else ''
    sk, ni = re.search(r' skip=(\S+)', line), re.search(r' notimpl=(\S+)', line)
    return {'skip': sk.group(1) if sk else '', 'notimpl': ni.group(1) if ni else ''}


def apply_marks(rows, runs, backends):
    """블록이 알린 그리지 않은 부분(spec-23 TR, 사용자 2026-11-18): skip(장치·API 에 없음) → 픽셀 비교 없이 종료 코드·결정성으로만,
    notimpl(우리가 아직 안 만듦) → not tested. 나머지 물체는 그것을 그리는 다른 시험을 믿음."""
    for r in rows:
        if r.get('backend') not in backends or r['backend'] not in runs:
            continue
        i1, i2 = runs[r['backend']]['run1'], runs[r['backend']]['run2']
        sk = i1.get('skip') or i2.get('skip')
        ni = i1.get('notimpl') or i2.get('notimpl')
        if not sk and not ni:
            continue
        ok = r['exit'] == '0,0' and (r['det'] == 'same' or r['image'] == '-')
        if ni:
            r['result'] = 'nottested' if ok else 'FAIL'
            r['vs_ref'] = 'nottested:' + ni + ((',skip:' + sk) if sk else '')
        else:
            r['result'] = 'pass' if ok else 'FAIL'
            r['vs_ref'] = 'skip:' + sk


def notimpl_rows(test, backends):
    """suite 의 notimpl=<백엔드>: 돌리지 않은 백엔드 줄(not tested)."""
    return [{'backend': b, 'image': '-', 'result': 'nottested', 'exit': '-', 'time_ms': '-', 'alerts': '-', 'det': '-', 'hash': '-',
             'vs_ref': 'notimpl', 'max': '-', 'over': '-', 'baseline': '-'} for b in backends if test.notimpl(b)]


# ---- GPU 측정 칸(spec-29 GT ④b): perf 시험은 측정을 켜고(--env YR_GPU_PROFILE=1) 시험 틀의 [gpu] 줄을 <시험>.<플랫폼>.gpu.tsv 로 ----
GPU_LINE = re.compile(r'^\[gpu\] (.+)$', re.M)
GPU_COLS = ['backend', 'run', 'node', 'avg_ms', 'last_ms', 'samples', 'stats_reason', 'vs', 'fs', 'cs', 'clip_in', 'clip_out', 'reason', 'tiled']


def perf_env(test):
    """perf 시험은 GPU 측정을 켜고 돎(시험 틀이 끝에 [gpu] 줄을 냄). 나머지는 그대로."""
    return ['YR_GPU_PROFILE=1'] if 'perf' in test.flags else []


def gpu_lines(text):
    """시험 틀의 [gpu] 줄: 머리 "reason N tiled T" 와 노드 줄(탭 10 칸). 없으면 None(측정이 꺼졌거나 옛 틀)."""
    head, nodes = None, []
    for m in GPU_LINE.finditer(text):
        body = m.group(1).rstrip('\r')
        h = re.match(r'reason (\d+) tiled (\d)$', body)
        if h:
            head, nodes = (h.group(1), h.group(2)), []
            continue
        f = body.split('\t')
        if head is not None and len(f) == 10:
            nodes.append(f)
    return None if head is None else {'reason': head[0], 'tiled': head[1], 'nodes': nodes}


def write_gpu_record(test, head, runs, backends):
    """perf 시험의 GPU 칸 기록. 줄 = 백엔드·판·노드(측정 없음이면 노드 '-' 한 줄에 까닭). 그림 기록 머리를 그대로 씀."""
    rows = []
    for b in backends:
        for r in ('run1', 'run2'):
            g = runs[b].get('gpu', {}).get(r)
            if g is None:
                rows.append({'backend': b, 'run': r, 'node': '-', 'reason': 'none', 'tiled': '-'})
                continue
            if not g['nodes']:
                rows.append({'backend': b, 'run': r, 'node': '-', 'reason': g['reason'], 'tiled': g['tiled']})
            for f in g['nodes']:
                rows.append({'backend': b, 'run': r, 'node': f[0], 'avg_ms': f[1], 'last_ms': f[2], 'samples': f[3], 'stats_reason': f[4],
                             'vs': f[5], 'fs': f[6], 'cs': f[7], 'clip_in': f[8], 'clip_out': f[9], 'reason': g['reason'], 'tiled': g['tiled']})
    path = test.record_path()[:-len('.tsv')] + '.gpu.tsv'
    write_tsv(path, dict(head, testrec_gpu='1'), GPU_COLS, rows)


def run_gpu(test, tools, maps, snap, dev, cov, build_times, backends):
    out = os.path.join(ROOT, 'build', 'testrec', 'gpu', test.name)
    if os.path.isdir(out):
        shutil.rmtree(out)
    lock = lock_args(test)
    skipped_b = [b for b in backends if test.notimpl(b)]
    backends = [b for b in backends if not test.notimpl(b)]
    runs = {}
    for b in backends:
        info = {}
        for r in ('run1', 'run2'):
            d = os.path.join(out, r)
            os.makedirs(d, exist_ok=True)
            cmd = [exe_path(MSVC_DIR, b), '--block', test.block, '--size', test.size, '--frames', test.frames, '--out', d, '--stage-pack', STAGE_PACK] + lock + \
                [x for e in test.env + perf_env(test) for x in ('--env', e)]
            lp = os.path.join(d, b + '.log')
            rc, _ = sh(cmd, lp)
            text = open(lp, encoding='utf-8', errors='replace').read()
            info.setdefault('gpu', {})[r] = gpu_lines(text)
            m = SUMMARY.search(text)
            imgs = sorted(os.path.basename(p)[:-6] for p in glob.glob(os.path.join(d, '%s_%s_*.yrimg' % (test.block, BACKEND_FILE[b]))))
            info[r] = {'rc': rc, 'time': m.group(3) if m else '-', 'alerts': m.group(4) if m else '-',
                       'hash': {i: sha(os.path.join(d, i + '.yrimg')) for i in imgs}, **run_marks(text)}
        runs[b] = info
    prev = read_tsv(test.record_path())
    prev_rows = {(r['backend'], r['image']): r for r in (prev[2] if prev else [])}
    base_hash = {}
    for bname in test.bases:
        if bname.startswith('='):
            br = read_tsv(os.path.join(RESULTS, test.kind, '%s.%s.tsv' % (bname[1:], PLATFORM)))
            for r in (br[2] if br else []):
                base_hash[(r['backend'], r['image'].replace(bname[1:] + '_', '', 1))] = (bname[1:], r['hash'])
    cmp_exe = tools['yr_imgcmp']
    rows = []
    ref_dir = os.path.join(out, 'run1')
    for b in backends:
        i1, i2 = runs[b]['run1'], runs[b]['run2']
        names = sorted(set(i1['hash']) | set(i2['hash'])) or ['-']
        for img in names:
            ok = i1['rc'] == 0 and i2['rc'] == 0 and img != '-'
            det = 'same' if img != '-' and i1['hash'].get(img) == i2['hash'].get(img) else 'DIFF'
            ok = ok and det == 'same'
            vs, mx, over = '-', '-', '-'
            if b == 'vulkan' or img == '-':
                vs = 'ref' if img != '-' else '-'
            else:
                refimg = img.replace('_%s_' % BACKEND_FILE[b], '_vulkan_', 1)
                tol = test.dtol if img.endswith('_depth') else test.tol
                pa, pb = os.path.join(ref_dir, refimg + '.yrimg'), os.path.join(ref_dir, img + '.yrimg')
                if os.path.isfile(pa) and os.path.isfile(pb):
                    p = subprocess.run([cmp_exe, pa, pb, '--tol', tol, '--allow', test.allow, '--show', '0'], capture_output=True, text=True)
                    m = CMP.search(p.stdout)
                    vs = m.group(1) if m else 'error'
                    n = CMP_NUM.search(p.stdout)
                    if n:
                        mx, over = n.group(3), n.group(2)
                    refset = [f[4:].split('+') for f in test.flags if f.startswith('ref=')]
                    if test.noref(b) or (refset and b not in refset[0]):
                        vs = 'noref:' + vs   # 백엔드마다 그림이 다른 것이 정상(블록 자기 검사가 판정), 수치만 적음
                    else:
                        ok = ok and p.returncode == 0
                else:
                    vs = 'missing'
                    ok = False
            h = i1['hash'].get(img, '-')
            key = img.replace(test.block + '_', '', 1)
            eq = base_hash.get((b, key))
            if eq is not None and eq[1] != h:
                ok = False
                vs = vs + ',!=' + eq[0]
            old = prev_rows.get((b, img))
            if old is None:
                base = 'new'
            elif old.get('hash') == h:
                base = 'same'
            else:
                base = 'changed'
                try:
                    if over != '-' and old.get('over', '-') != '-' and (int(over) > int(old['over']) or float(mx) > float(old['max'])):
                        base = 'worse'
                except ValueError:
                    pass
            rows.append({'backend': b, 'image': img, 'result': 'pass' if ok else 'FAIL', 'exit': '%d,%d' % (i1['rc'], i2['rc']),
                         'time_ms': '%s,%s' % (i1['time'], i2['time']), 'alerts': i1['alerts'], 'det': det, 'hash': h,
                         'vs_ref': vs, 'max': mx, 'over': over, 'baseline': base})
    apply_marks(rows, runs, backends)
    rows += notimpl_rows(test, skipped_b)
    # 이번에 돌리지 않은 백엔드 줄은 그대로 둠
    for (b, img), r in prev_rows.items():
        if b not in backends and b not in skipped_b:
            rows.append(r)
    for r in rows:
        r.setdefault('tree', snap.tree[:12])
        r.setdefault('commit', snap.commit[:12] + ('+' if snap.dirty else ''))
        r.setdefault('date', datetime.date.today().isoformat())
    rows.sort(key=lambda r: (BACKENDS.index(r['backend']) if r['backend'] in BACKENDS else 9, r['image']))
    head = {'testrec': '1', 'test': test.key, 'platform': PLATFORM, 'config': CONFIG, 'size': test.size, 'frames': test.frames,
            'tol': test.tol, 'depth_tol': test.dtol, 'allow': test.allow, 'suite': test.line_hash, 'own': own_print(test), 'tree': snap.tree,
            'commit': snap.commit, 'dirty': int(snap.dirty), 'device': dev[0], 'driver': dev[1], 'date': datetime.datetime.now().isoformat(timespec='seconds'),
            'build_s': ','.join('%s:%.0f' % kv for kv in build_times.items()) or '-'}
    cols = ['backend', 'image', 'result', 'exit', 'time_ms', 'alerts', 'det', 'hash', 'vs_ref', 'max', 'over', 'baseline', 'tree', 'commit', 'date']
    head['mut'] = mut_summary(test)
    write_tsv(test.record_path(), head, cols, rows)
    if 'perf' in test.flags:
        write_gpu_record(test, head, runs, backends)
    if cov:
        for b in backends:
            entries, nf, rc = coverage_entries(test, b, exe_path(COV_DIR, b), maps, snap)
            ch = {'testrec_cov': '1', 'test': test.key, 'backend': b, 'tree': snap.tree, 'commit': snap.commit, 'functions': nf, 'exit': rc}
            write_tsv(os.path.join(RESULTS, 'cov', 'gpu', '%s.%s.tsv' % (test.name, b)), ch, COV_COLS, entries)
    ok = all(r['result'] in OK_RESULTS for r in rows)
    if ok:
        shutil.rmtree(out, ignore_errors=True)   # 실패면 남김(build/testrec/<플랫폼>/<시험>: 그림·로그) — 다음 실행이 지움
    else:
        log('출력 남김: %s' % os.path.relpath(out, ROOT))
    return ok


def run_unit(test, tools, snap, dev):
    deps_dir = os.path.join(ROOT, 'build', 'testrec', 'unitdeps', test.name)
    if os.path.isdir(deps_dir):
        shutil.rmtree(deps_dir)
    os.makedirs(deps_dir)
    env = dict(vcenv(), CL='/sourceDependencies "%s"' % deps_dir, YR_SHADERC=tools['yr_shaderc'].replace('/', '\\'))
    lp = os.path.join(logdir(), 'unit_%s.log' % test.name)
    rc, sec = sh(['cmd', '/c', os.path.join(ROOT, 'tests', 'unit', test.name, 'build.bat')], lp, env=env,
                 cwd=os.path.join(ROOT, 'tests', 'unit', test.name))
    files = set()
    for jf in glob.glob(os.path.join(deps_dir, '**', '*.json'), recursive=True):
        try:
            d = json.load(open(jf, encoding='utf-8'))['Data']
        except (ValueError, KeyError):
            continue
        for p in [d.get('Source')] + d.get('Includes', []):
            r = rel_repo(p)
            if r:
                files.add(r)
    shutil.rmtree(deps_dir, ignore_errors=True)
    files |= set(expand(['tests/unit/%s' % test.name] + test.paths))
    bl = blobs(sorted(files), write=True)
    entries = [{'path': f, 'kind': 'whole', 'blob': bl[f], 'hit': '-', 'funcs': '-'} for f in sorted(bl)]
    ch = {'testrec_cov': '1', 'test': test.key, 'tree': snap.tree, 'commit': snap.commit, 'files': len(entries)}
    write_tsv(os.path.join(RESULTS, 'cov', 'unit', '%s.tsv' % test.name), ch, COV_COLS, entries)
    head = {'testrec': '1', 'test': test.key, 'platform': PLATFORM, 'suite': test.line_hash, 'own': own_print(test), 'tree': snap.tree, 'commit': snap.commit,
            'dirty': int(snap.dirty), 'device': dev[0], 'date': datetime.datetime.now().isoformat(timespec='seconds')}
    row = {'result': 'pass' if rc == 0 else 'FAIL', 'exit': rc, 'time_ms': int(sec * 1000), 'tree': snap.tree[:12],
           'commit': snap.commit[:12] + ('+' if snap.dirty else ''), 'date': datetime.date.today().isoformat()}
    head['mut'] = mut_summary(test)
    write_tsv(test.record_path(), head, ['result', 'exit', 'time_ms', 'tree', 'commit', 'date'], [row])
    return rc == 0


# ------------------------------------------------------------------ 명령
# 툴 시험(tests/tool): 돌리는 명령과 먼저 지을 대상. 스크립트는 build/windows-debug 의 실행 파일을 씀.
TOOL_BACKENDS = ['vulkan', 'd3d11', 'd3d12']
TOOL_TESTS = {
    'capture': (['cmd', '/c', os.path.join(ROOT, 'tests', 'tool', 'capture.bat')], ['ouroboros_%s', 'ouroboros_sample_%s'], TOOL_BACKENDS),
    'hot_reload': ([sys.executable, os.path.join(ROOT, 'tests', 'tool', 'hot_reload.py'), '--all'], ['ouroboros_%s'], TOOL_BACKENDS),
    'cli_mcp': ([sys.executable, os.path.join(ROOT, 'tests', 'tool', 'cli_mcp.py')], ['ouroboros_sample_%s'], ['vulkan']),
    'journal': ([sys.executable, os.path.join(ROOT, 'tests', 'tool', 'journal.py')], ['ouroboros_sample_%s'], ['vulkan']),
    'stage2d': ([sys.executable, os.path.join(ROOT, 'tests', 'tool', 'stage2d.py')], ['ouroboros_sample_%s'], ['vulkan']),   # spec-53 J2D-3
    'export': ([sys.executable, os.path.join(ROOT, 'tests', 'tool', 'export.py')], ['ouroboros_sample_%s'], ['vulkan']),
    'dynamic': ([sys.executable, os.path.join(ROOT, 'tests', 'tool', 'dynamic.py')], ['ouroboros_sample_%s'], ['vulkan']),
    'lsp': ([sys.executable, os.path.join(ROOT, 'tests', 'tool', 'lsp.py')], [], ['-']),   # 스크립트가 build/tools/yr_scripting 을 지음(따로 구성)
    'app_repo': ([sys.executable, os.path.join(ROOT, 'tests', 'tool', 'app_repo.py')], [], ['-']),   # 스크립트가 앱 리포 꼴을 build/app_repo 에 따로 구성해 지음(d3d11)
    'lightlab': ([sys.executable, os.path.join(ROOT, 'tests', 'tool', 'lightlab.py')], ['yerm_lightlab_%s'], ['vulkan', 'd3d11', 'd3d12', 'gl3']),
    'workmap': ([sys.executable, os.path.join(ROOT, 'tests', 'tool', 'workmap.py')], [], []),   # 작업 지도 생성기(spec-44 WM) — 지을 것 없음
}


def run_tool(test, snap, dev):
    cmd, targets, bks = TOOL_TESTS[test.name]
    for tg in targets:
        for b in bks:
            build_target(MSVC_DIR, tg % b)
    lp = os.path.join(logdir(), 'tool_%s.log' % test.name)
    rc, sec = sh(cmd, lp, cwd=ROOT)
    head = {'testrec': '1', 'test': test.key, 'platform': PLATFORM, 'suite': test.line_hash, 'own': own_print(test), 'tree': snap.tree, 'commit': snap.commit,
            'dirty': int(snap.dirty), 'device': dev[0], 'driver': dev[1], 'date': datetime.datetime.now().isoformat(timespec='seconds')}
    row = {'result': 'pass' if rc == 0 else 'FAIL', 'exit': rc, 'time_ms': int(sec * 1000), 'tree': snap.tree[:12],
           'commit': snap.commit[:12] + ('+' if snap.dirty else ''), 'date': datetime.date.today().isoformat()}
    head['mut'] = mut_summary(test)
    write_tsv(test.record_path(), head, ['result', 'exit', 'time_ms', 'tree', 'commit', 'date'], [row])
    return rc == 0


def pick(tests, a):
    out = [t for t in tests if (not a.kind or t.kind == a.kind)]
    plat = getattr(a, 'platform', None)
    if plat and ',' not in plat:
        out = [t for t in out if plat not in t.skip]   # skip=<플랫폼>: 그 플랫폼에서 돌릴 수 없는 시험(까닭은 note)
    if getattr(a, 'names', None):
        out = [t for t in out if t.name in a.names or t.key in a.names]   # 이름 또는 kind/이름(unit/journal·tool/journal, §2-9)
    elif not getattr(a, 'all', False):
        out = [t for t in out if not (t.flags & {'perf', 'manual'})]
    return out


def cmd_select(a):
    tests = pick(load_suite(), a)
    snap = Snapshot()
    try:
        if a.platform in ('web', 'android', 'avd'):
            tests = [t for t in tests if t.kind == 'gpu']
            v = select_structure(tests, snap, StructureIndex(SourceMaps()), a.platform)
        else:
            v = select(tests, snap) if a.coverage_only else select_both(tests, snap)
    finally:
        snap.close()
    n = 0
    for t in tests:
        run, why = v[t.key][0], v[t.key][1]
        bk = v[t.key][2] if len(v[t.key]) > 2 else None
        n += run
        if run or a.verbose or why.startswith('감사 참고'):
            log('%-5s %-22s %s%s' % ('RUN' if run else 'trust', t.key, why or '닿는 노드 안 바뀜', (' [백엔드 %s]' % ','.join(bk)) if bk else ''))
    log('다시 돌림 %d / %d' % (n, len(tests)))
    return 3 if n else 0


def cmd_run(a):
    snap = Snapshot()
    try:
        if a.platform == 'web':
            return cmd_web(a, snap)
        if a.platform in ('android', 'avd'):
            return cmd_android(a, snap)
        audited = set()
        rc = run_tests(a, snap, audited)
        if not a.no_trust:
            write_trust(snap, audited)
        return rc
    finally:
        snap.close()


def run_tests(a, snap, audited):
    tests = pick(load_suite(), a)
    audit = {}   # 감사: 구조가 믿던 시험 → 기록 커밋(돌기 전)
    if a.audit:
        v = select_both(tests, snap)
        for t in tests:
            rec = read_tsv(t.record_path())
            if not v[t.key][0] and rec:
                audit[t.key] = rec[0].get('commit', 'HEAD')
        audited |= set(audit)
        log('감사: %d 시험 전부 돌림(구조가 믿던 것 %d)' % (len(tests), len(audit)))
        a.select = False
    all_tests = tests
    first = set()   # 멈춘 노드의 contract 시험(먼저 돎)
    if a.select:
        v = select_both(tests, snap)
        tests = [t for t in tests if v[t.key][0]]
        for t in tests:
            log('select: %s — %s' % (t.key, v[t.key][1]))
        for key in sorted(STOPS):
            log('select: %s — %s' % (key, v[key][1]))
        first = {c for ss in STOPS.values() for _, _, cs in ss for c in cs}
        tests = [t for t in tests if t.key in first] + [t for t in tests if t.key not in first]
        if DEFERS:
            log('유예 %d — BUILD 만 바뀜, 빌드 확인 %s' % (len(DEFERS), ' '.join(sorted(BUILD_CHECK))))
    if getattr(a, 'deferred', False):
        prev = read_tsv(TRUST)
        dk = {r['test'] for r in (prev[2] if prev else []) if r.get('state') == 'deferred'}
        have = {t.key for t in tests}
        more = [t for t in all_tests if t.key in dk and t.key not in have]
        for t in more:
            log('deferred: %s' % t.key)
        tests += more
    check = sorted(BUILD_CHECK) if a.select else []
    if check:
        tools = ensure_tools()
        configure(False, tools)
        for tg in check:
            log('빌드 확인 %s %.0fs' % (tg, build_target(MSVC_DIR, tg)))
    if not tests and not STOPS:
        log('돌릴 시험 없음')
        return 0
    if not tests:
        mark_stops(snap, 'win')
        return 0
    backends = a.backends.split(',') if a.backends else BACKENDS
    t0 = time.time()
    tools = ensure_tools()
    dev = device()
    maps = SourceMaps()
    build_times = {}
    if any(t.kind == 'gpu' for t in tests):
        configure(False, tools)
        for b in backends:
            build_times['msvc_' + b] = build_gputest(MSVC_DIR, 'yerm_gputest_' + b, snap)
            log('build msvc %s %.0fs' % (b, build_times['msvc_' + b]))
        if not a.no_cov:
            configure(True, tools)
            for b in backends:
                build_times['cov_' + b] = build_gputest(COV_DIR, 'yerm_gputest_' + b, snap)
                log('build cov %s %.0fs' % (b, build_times['cov_' + b]))
        bake_stage_pack(tools)
    fails, misses = [], []
    checked = not STOPS
    i = 0
    while True:
        if not checked and (i >= len(tests) or tests[i].key not in first):
            checked = True   # contract 시험이 다 돎 → 통과하지 못한 노드의 멈춤을 풂
            unstop(tests, all_tests, snap, 'win')
            continue
        if i >= len(tests):
            break
        t = tests[i]
        i += 1
        s0 = time.time()
        tb = backends
        if a.select and len(v[t.key]) > 2 and v[t.key][2]:
            tb = [b for b in backends if b in v[t.key][2]]   # 백엔드 노드만 바뀜 → 그 칸만(나머지 줄은 기록 그대로)
        if t.kind == 'gpu':
            ok = run_gpu(t, tools, maps, snap, dev, not a.no_cov, build_times, tb)
        elif t.kind == 'tool':
            ok = run_tool(t, snap, dev)
        else:
            ok = run_unit(t, tools, snap, dev)
        miss = t.key in audit and audit_missed(t, ok)
        log('%-5s %-22s %.0fs%s' % ('ok' if ok else 'FAIL', t.key, time.time() - s0, '  ← 감사: 구조가 믿었는데 바뀜' if miss else ''))
        if not ok:
            fails.append(t.key)
        if miss:
            misses.append(t)
    mark_stops(snap, 'win')
    log('끝: %d 시험, 실패 %d %s, %.0f 초' % (len(tests), len(fails), ' '.join(fails), time.time() - t0))
    if a.audit:
        audit_report(misses, audit)
    return 1 if fails or misses else 0


# ------------------------------------------------------------------ 프로그램 의존 구조(STRUCTURE.txt, spec-23 §2-4)
STRUCTURE = os.path.join(ROOT, 'STRUCTURE.txt')
# 시험 자신의 파일(노드가 아니라 그 시험 것, STRUCTURE.txt 머리 규칙)
TEST_OWN = ['tests/gpu/block_*.cpp', 'tests/gpu/shaders/*', 'tests/gpu/models/*', 'tests/gpu/stages/**', 'tests/gpu/scripts/**', 'tests/gpu/textures/*', 'tests/gpu/sprites/*', 'tests/gpu/tilemaps/*', 'tests/gpu/fonts/*',
            'tests/unit/**', 'tests/tool/**']
NOT_CODE = ['tests/results/**']


def glob_re(pat):
    """'**' 는 '/' 를 넘고 '*' 는 넘지 않는 glob → 정규식."""
    out, i = '', 0
    while i < len(pat):
        if pat.startswith('**', i):
            out += '.*'
            i += 2
        elif pat[i] == '*':
            out += '[^/]*'
            i += 1
        elif pat[i] == '?':
            out += '[^/]'
            i += 1
        else:
            out += re.escape(pat[i])
            i += 1
    return re.compile(out + '$')


class Node:
    def __init__(self, name, line):
        self.name, self.line = name, line
        self.what, self.backend = '', None
        self.needs, self.files, self.syms, self.tests = [], [], [], []   # syms: (경로 glob, [심볼])
        self.contract = []   # 번짐 멈춤을 허용하는 바탕 노드의 자기 시험(spec-23 §2-7)
        self.work = []       # 장부 항목 코드(review/queue.md 의 #, spec-44 WM) — 고르기에는 안 쓰고 작업 지도(scripts/workmap.py)가 읽음


def load_structure(lines=None):
    """STRUCTURE.txt → {이름: Node}. lines: 다른 판의 줄들(작업 지도가 브랜치 판을 읽을 때, 없으면 저장소의 파일)."""
    nodes, cur = {}, None
    for no, raw in enumerate(open(STRUCTURE, encoding='utf-8') if lines is None else lines, 1):
        line = raw.rstrip('\r\n')
        body = line.split(' #', 1)[0] if not line.lstrip().startswith('#') else ''
        if not body.strip():
            continue
        if not body.startswith(' '):
            kw, _, rest = body.partition(' ')
            if kw != 'node' or not rest.strip():
                raise RuntimeError('STRUCTURE.txt:%d: node 줄이어야 함: %s' % (no, line))
            cur = Node(rest.strip(), no)
            if cur.name in nodes:
                raise RuntimeError('STRUCTURE.txt:%d: 노드 %s 가 두 번' % (no, cur.name))
            nodes[cur.name] = cur
            continue
        if cur is None:
            raise RuntimeError('STRUCTURE.txt:%d: node 밖의 줄' % no)
        parts = body.split()
        kw, vals = parts[0], parts[1:]
        if kw == 'what':
            cur.what = ' '.join(vals)
        elif kw == 'backend':
            cur.backend = vals[0]
        elif kw == 'needs':
            cur.needs += vals
        elif kw == 'file':
            cur.files += vals
        elif kw == 'sym':
            cur.syms.append((vals[0], vals[1:]))
        elif kw == 'test':
            cur.tests += vals
        elif kw == 'contract':
            cur.contract += vals
        elif kw == 'work':
            cur.work += vals
        else:
            raise RuntimeError('STRUCTURE.txt:%d: 모르는 칸 %s' % (no, kw))
    return nodes


def file_owners(nodes, files):
    """파일 → 통째 주인 노드들, 섞인 파일 → 심볼 주인 노드들."""
    whole, partial = {}, {}
    for n in nodes.values():
        for pat in n.files:
            rx = glob_re(pat)
            for f in files:
                if rx.match(f):
                    whole.setdefault(f, []).append(n.name)
        for pat, syms in n.syms:
            rx = glob_re(pat)
            for f in files:
                if rx.match(f):
                    (whole if syms == ['*'] else partial).setdefault(f, []).append(n.name)
    return whole, partial


def closure(nodes, start):
    seen, todo = set(), [start]
    while todo:
        x = todo.pop()
        if x in seen or x not in nodes:
            continue
        seen.add(x)
        todo += nodes[x].needs + (['BUILD'] if x != 'BUILD' else [])
    return seen


INCLUDE_RE = re.compile(r'^\s*#\s*include\s+[<"]([^>"]+)[>"]', re.M)


def include_targets(f, fileset):
    """파일의 #include 를 저장소 파일로 풂(같은 폴더, src/, externals/ 기준)."""
    try:
        text = open(os.path.join(ROOT, f), encoding='utf-8', errors='replace').read()
    except OSError:
        return []
    out = []
    for m in INCLUDE_RE.finditer(text):
        inc = m.group(1)
        for base in (os.path.dirname(f), 'src', 'externals', 'externals/glfw/include'):
            c = os.path.normpath(os.path.join(base, inc)).replace('\\', '/')
            if c in fileset:
                out.append(c)
                break
    return out


def cmd_structure_staged():
    """pre-commit 훅용(scripts/hooks/pre-commit): 커밋에 올라간 파일만 봄. 막음 = 구조 파일이 깨짐·정의 안 된 needs·노드 없는 새 파일,
    경고 = 올라간 코드 파일의 include 가 needs 사슬에 없음(사용자 2026-11-15)."""
    try:
        nodes = load_structure()
    except RuntimeError as e:
        log('[structure] 막음: %s' % e)
        return 1
    block, warn = [], []
    block += ['needs 에 정의 안 된 노드: %s → %s' % (n.name, d) for n in nodes.values() for d in n.needs if d not in nodes]
    # staged_all = 지우지 않은 올라간 경로 전부(기록 검사는 tests/results/** 를 봐야 함), staged = 그중 코드 쪽(NOT_CODE 뺌)
    staged_all = []
    for line in git('diff', '--cached', '--name-status', '-M').splitlines():
        parts = line.split('\t')
        st, path = parts[0], parts[-1]
        if st[0] != 'D':
            staged_all.append((st[0], path))
    staged = [(s, p) for s, p in staged_all if not match_any(p, NOT_CODE)]
    new = [p for s, p in staged if s in 'ARC']
    whole, partial = file_owners(nodes, new)
    own_rx = [glob_re(p) for p in TEST_OWN]
    for f in new:
        if f not in whole and f not in partial and not any(r.match(f) for r in own_rx):
            block.append('노드 없는 새 파일: %s — STRUCTURE.txt 의 알맞은 노드에 file/sym 으로 더하거나 새 노드를 만드십시오' % f)
    code = [p for s, p in staged if p.endswith(CODE_EXT) and not p.startswith('externals/')]
    if code:
        files = [f for f in git('ls-files', '-co', '--exclude-standard').splitlines() if not match_any(f, NOT_CODE)]
        fileset = set(files)
        whole_all, _ = file_owners(nodes, files)
        for f in code:
            for x in sorted(set(whole_all.get(f, []))):
                cx = closure(nodes, x)
                for t in include_targets(f, fileset):
                    for y in sorted(set(whole_all.get(t, []))):
                        if y != x and y not in cx:
                            warn.append('%s → %s  (%s includes %s)' % (x, y, f, t))
    # 기록 빠짐(§2-9 4(다), 사용자 2026-11-20 — 경고만): suite 줄을 넣거나 바꾸거나 시험 자기 파일을 바꾸면 같은 커밋에 그 시험 기록(win)이 있어야 함
    rec_warn = []
    try:
        paths = {p for _, p in staged_all}
        old_lines = set(git('show', 'HEAD:tests/suite.tsv', check=False).splitlines()) if 'tests/suite.tsv' in paths else None
        for t in load_suite():
            why = []
            if old_lines is not None and t.line not in old_lines:
                why.append('suite 줄')
            why += [f for f in own_files(t) if f in paths][:2]
            if not why:
                continue
            rel = os.path.relpath(t.record_path('win'), ROOT).replace(os.sep, '/')
            if rel not in paths:
                rec_warn.append('%s — %s 를 바꿨는데 기록 %s 이 이 커밋에 없음' % (t.key, ', '.join(why), rel))
                continue
            rec = parse_tsv(git('show', ':' + rel, check=False))
            if rec[0].get('suite') != t.line_hash or rec[0].get('own', '-') != own_print(t, staged=True):
                rec_warn.append('%s — 올라간 기록의 지문(suite·own)이 올라간 내용과 다름(바꾼 뒤 다시 기록)' % t.key)
    except RuntimeError as e:
        rec_warn.append('기록 검사를 못 함: %s' % e)
    for w in rec_warn:
        log('[record] 경고(커밋은 됨): %s' % w)
    if rec_warn:
        log('[record] 규칙: suite 줄·시험 자기 파일을 바꾸는 커밋에 그 시험 기록까지(python scripts/testrec.py run <이름>)')
    for w in warn:
        log('[structure] 경고(어긋남, 커밋은 됨): %s' % w)
    for b in block:
        log('[structure] 막음: %s' % b)
    if block:
        log('[structure] 커밋을 멈춤 — 고친 뒤 다시 커밋하십시오(검사: python scripts/testrec.py structure)')
    return 1 if block else 0


def cmd_structure(a):
    if getattr(a, 'staged', False):
        return cmd_structure_staged()
    nodes = load_structure()
    files = [f for f in git('ls-files', '-co', '--exclude-standard').splitlines() if not match_any(f, NOT_CODE)]
    fileset = set(files)
    own_rx = [glob_re(p) for p in TEST_OWN]
    whole, partial = file_owners(nodes, files)
    problems = 0

    def report(title, items, limit=40):
        nonlocal problems
        if not items:
            return
        problems += len(items)
        log('== %s: %d' % (title, len(items)))
        for x in items[:limit]:
            log('   ' + x)
        if len(items) > limit:
            log('   … %d 더' % (len(items) - limit))

    # 1. 정의 안 된 노드 이름(needs)
    report('needs 에 정의 안 된 노드', sorted({'%s → %s' % (n.name, d) for n in nodes.values() for d in n.needs if d not in nodes}))
    # 2. 노드 없는 파일 / 통째 주인이 둘 이상
    fake = [n for n in nodes.values() if n.name == 'FAKE_GFX']
    def test_own(f):
        return any(r.match(f) for r in own_rx) and not (fake and f in whole and 'FAKE_GFX' in whole[f])
    report('노드 없는 파일', sorted(f for f in files if f not in whole and f not in partial and not test_own(f)))
    for f in whole:
        whole[f] = sorted(set(whole[f]))
    multi = {f: o for f, o in whole.items() if len(o) > 1}
    # 셰이더는 판 조합(예: deferred_lighting_raymask_cluster = DEFERRED+RAY_SHADOW_MASK+LIGHT_CLUSTERS)이라 주인이 여럿일 수 있음(바뀌면 그 노드들 모두)
    report('통째 주인이 둘 이상(셰이더 뺌)', sorted('%s ← %s' % (f, ','.join(o)) for f, o in multi.items() if not f.endswith(SHADER_EXT)))
    log('== 주인이 여럿인 셰이더(판 조합, 정보): %d' % sum(1 for f in multi if f.endswith(SHADER_EXT)))
    report('glob 이 아무것도 못 잡음', sorted('%s: %s' % (n.name, p) for n in nodes.values() for p in n.files + [s[0] for s in n.syms]
                                             if not any(glob_re(p).match(f) for f in files)))
    # 3. 이어짐: 꼭대기(ENTRY 등, 아무도 기대지 않는 노드)에서 닿지 않는 노드
    needed = {d for n in nodes.values() for d in n.needs}
    roots = sorted(n for n in nodes if n not in needed)
    reach = set()
    for r in roots:
        reach |= closure(nodes, r)
    report('어디서도 닿지 않는 노드', sorted(set(nodes) - reach))
    log('== 꼭대기(아무도 기대지 않는 노드): %s' % ' '.join(roots))
    # 4. 시험: 구조에 붙지 않은 suite 시험 / suite 에 없는 구조 시험 / 시험 없는 노드(빈틈, 정보)
    suite = {t.key for t in load_suite()}
    attached = {t for n in nodes.values() for t in n.tests}
    report('노드에 안 붙은 suite 시험', sorted(suite - attached))
    report('suite 에 없는 구조 시험', sorted(attached - suite))
    externals = {n.name for n in nodes.values() if all(p.startswith('externals/') for p in n.files + [s[0] for s in n.syms])}
    gaps = sorted(n.name for n in nodes.values() if not n.tests and n.name not in externals)
    log('== 시험이 직접 붙지 않은 노드(정보, 외부 뺌): %d — %s' % (len(gaps), ' '.join(gaps)))
    # 장부 항목(work)이 없는 노드 — 작업 지도(spec-44 WM)에 소속 없이 나옴
    report('장부 항목(work) 없는 노드', sorted(n.name for n in nodes.values() if not n.work))
    # 5. 어긋남: 통째 주인 X 의 파일이 통째 주인 Y 의 파일을 include 하는데 X 가 (사슬로) Y 에 기대지 않음
    mism = set()
    for f in files:
        if f not in whole or not f.endswith(CODE_EXT) or f.startswith('externals/'):
            continue
        for x in whole[f]:
            cx = closure(nodes, x)
            for t in include_targets(f, fileset):
                for y in whole.get(t, []):
                    if y != x and y not in cx:
                        mism.add('%s → %s  (%s includes %s)' % (x, y, f, t))
    report('어긋남: include 가 needs 사슬에 없음', sorted(mism), limit=60)
    log('노드 %d, 파일 %d(통째 %d, 섞임 %d), 문제 %d' % (len(nodes), len(files), len(whole), len(partial), problems))
    return 1 if problems else 0


DEF_RE = re.compile(r'(?:^|[\s*&])((?:~?[A-Za-z_]\w*(?:<[^<>()]*>)?::)*~?[A-Za-z_]\w*|operator\s*\S+)\s*\([^;{}]*\)[^;{}]*$', re.S)
SCOPE_RE = re.compile(r'\b(class|struct|union|namespace|enum(?:\s+class)?)\s+([A-Za-z_]\w*)?[^;{}()]*$', re.S)


DIGIT_SEP_RE = re.compile(r"(?<![\w.])\d[\w.']*$")   # 바로 앞이 숫자면 ' 는 문자 따옴표가 아니라 자리 구분(5'000)


def sym_ranges(text):
    """C++ 원문 → [(시작 줄, 끝 줄, 이름)]. 중괄호를 세어 함수 정의·클래스 범위를 찾습니다(문자열·주석 건너뜀).
    이름은 감싼 class/struct 이름을 붙인 꼴(Class::method), namespace 이름은 붙이지 않음."""
    out, stack = [], []   # stack: (kind, name, 시작 줄)
    i, n, line, head_start, head = 0, len(text), 1, 1, []
    while i < n:
        c = text[i]
        if text.startswith('//', i):
            j = text.find('\n', i)
            i = n if j < 0 else j
            continue
        if text.startswith('/*', i):
            j = text.find('*/', i + 2)
            j = n if j < 0 else j + 2
            line += text.count('\n', i, j)
            i = j
            continue
        if c in '"\'' and not (c == "'" and DIGIT_SEP_RE.search(text[max(0, i - 40):i])):
            if c == '"' and i > 0 and text[i - 1] == 'R':   # 원시 문자열 R"x(...)x"
                k = text.find('(', i)
                delim = ')' + text[i + 1:k] + '"'
                j = text.find(delim, k)
                j = n if j < 0 else j + len(delim)
            else:
                j = i + 1
                while j < n and text[j] != c:
                    j += 2 if text[j] == '\\' else 1
                j += 1
            line += text.count('\n', i, j)
            i = j
            continue
        if c == '#' and (i == 0 or text[i - 1] == '\n' or text[:i].rstrip(' \t').endswith('\n')):
            j = text.find('\n', i)   # 전처리 줄(이어지는 \ 줄까지)
            while j > 0 and text[j - 1] == '\\':
                j = text.find('\n', j + 1)
            j = n if j < 0 else j
            line += text.count('\n', i, j)
            i = j
            head = []
            continue
        if c == '\n':
            line += 1
        if c in ';':
            head, head_start = [], line
        elif c == '{':
            h = ''.join(head)
            m = SCOPE_RE.search(h)
            d = DEF_RE.search(h)
            cls = [s[1] for s in stack if s[0] in ('class', 'struct', 'union') and s[1]]
            if m and not (d and d.end() > m.end()):
                stack.append((m.group(1).split()[0], m.group(2) or '', head_start))
            elif d and not re.search(r'\b(if|for|while|switch|catch|return)\s*\($', h[:d.start(1) + len(d.group(1)) + 1].rstrip()):
                name = re.sub(r'<[^<>]*>', '', d.group(1)).replace(' ', '')
                if '::' not in name and cls:
                    name = '::'.join(cls) + '::' + name
                stack.append(('func', name, head_start))
            else:
                stack.append(('block', '', line))
            head, head_start = [], line
        elif c == '}':
            if stack:
                kind, name, start = stack.pop()
                if kind in ('func', 'class', 'struct', 'union') and name:
                    out.append((start, line, name))
            head, head_start = [], line
        else:
            if not head and not c.isspace():
                head_start = line
            head.append(c)
        i += 1
    return out


def sym_match(name, pats):
    """심볼 이름이 sym 꼴 중 하나에 맞는가. 'Class' 는 그 클래스와 안쪽(Class::*)까지."""
    for p in pats:
        if fnmatch.fnmatchcase(name, p) or fnmatch.fnmatchcase(name, p + '::*') or fnmatch.fnmatchcase(name.split('::')[-1], p):
            return True
    return False


class StructureIndex:
    """구조 + 파일 주인 + 시험 자신의 파일 + 어긋난 include(안전 쪽으로 의존에 보탬)."""

    def __init__(self, maps):
        self.nodes = load_structure()
        self.files = [f for f in git('ls-files', '-co', '--exclude-standard').splitlines() if not match_any(f, NOT_CODE)]
        self.fileset = set(self.files)
        self.whole, self.partial = file_owners(self.nodes, self.files)
        for d in (self.whole, self.partial):
            for f in d:
                d[f] = sorted(set(d[f]))
        self.own_rx = [glob_re(p) for p in TEST_OWN]
        # 시험 자신의 파일 → 시험
        self.test_files = {}
        blocks = open(os.path.join(ROOT, 'tests', 'gpu', 'yr_gputest_blocks.cpp'), encoding='utf-8').read()
        fn2test = {}
        for m in re.finditer(r'\{\s*"(\w+)",\s*"(?:[^"\\]|\\.)*",\s*(\w+)\s*\}', blocks):
            fn2test.setdefault(m.group(2), []).append('gpu/' + m.group(1))
        alias = {}
        for t in load_suite():
            if t.kind == 'gpu' and t.block != t.name:
                alias.setdefault('gpu/' + t.block, []).append(t.key)
        for fn in fn2test:
            fn2test[fn] = fn2test[fn] + [x for k in fn2test[fn] for x in alias.get(k, [])]
        for f in self.files:
            if f.startswith('tests/tool/'):
                rest = f[len('tests/tool/'):]
                stem = os.path.splitext(rest)[0]
                if '/' not in rest and stem in TOOL_TESTS:
                    self.test_files.setdefault(f, set()).add('tool/' + stem)
                elif rest.startswith('layouts/'):
                    self.test_files.setdefault(f, set()).add('tool/capture')
                else:   # sample_game 등 공용 자료
                    self.test_files.setdefault(f, set()).update('tool/' + k for k in TOOL_TESTS)
            if f.startswith('tests/gpu/block_') and f.endswith('.cpp'):
                text = open(os.path.join(ROOT, f), encoding='utf-8', errors='replace').read()
                ts = sorted({t for fn, tl in fn2test.items() if re.search(r'GpuTestBlock\*\s*' + fn + r'\s*\(', text) for t in tl})
                for x in [f] + sorted(maps.shaders_of(f)) + sorted(data_refs({f}, maps)):
                    self.test_files.setdefault(x, set()).update(ts)
            m = re.match(r'tests/unit/([^/]+)/', f)
            if m and 'FAKE_GFX' not in self.whole.get(f, []):
                self.test_files.setdefault(f, set()).add('unit/' + m.group(1))
        # 노드별 needs + 규칙: BUILD, 굽는 도구, 어긋난 include
        self.deps = {k: set(n.needs) | ({'BUILD'} if k != 'BUILD' else set()) for k, n in self.nodes.items()}
        for k, n in self.nodes.items():
            if any(p.endswith(SHADER_EXT) or p.endswith('*') and 'shaders' in p for p in n.files):
                self.deps[k].add('SHADERC')
        self.extra = set()
        for f in self.files:
            if f not in self.whole or not f.endswith(CODE_EXT) or f.startswith('externals/'):
                continue
            for t in include_targets(f, self.fileset):
                for x in self.whole[f]:
                    for y in self.whole.get(t, []):
                        if y != x:
                            self.deps[x].add(y)   # 의도에 없던 include 도 의존으로(안전 쪽, 사용자 2026-11-15)
        self._clo = {}

    def closure(self, start):
        if start not in self._clo:
            seen, todo = set(), [start]
            while todo:
                x = todo.pop()
                if x in seen:
                    continue
                seen.add(x)
                todo += [d for d in self.deps.get(x, ()) if d in self.nodes]
            self._clo[start] = seen
        return self._clo[start]

    def test_nodes(self, key):
        return [k for k, n in self.nodes.items() if key in n.tests]

    def touched(self, commit, now_tree=None):
        """기록 커밋(또는 tree) 대비 바뀐 파일 → (바뀐 노드 {노드: 까닭}, 직접 바뀐 시험 {시험: 까닭}, 모르는 파일 목록)."""
        nodes, tests, unknown = {}, {}, []
        try:
            changed = changed_since(commit, now_tree)
        except RuntimeError:
            return None, None, ['기록 커밋 %s 을 모름' % commit[:10]]
        for f in sorted(changed):
            if f in self.test_files and f not in self.whole:
                for t in self.test_files[f]:
                    tests.setdefault(t, f)
                if f.startswith('tests/'):
                    continue
            if f in self.partial or f in self.whole:
                for k in (self.partial_owner(f, commit) if f in self.partial else self.whole[f]):
                    nodes.setdefault(k, f)
                    nodes.setdefault(k + '#files', []).append(f)   # 백엔드 칸 좁히기용(이 노드를 건드린 파일들)
                continue
            if any(r.match(f) for r in self.own_rx):
                continue   # 시험 것인데 어느 시험도 부르지 않는 파일
            if match_any(f, IGNORE) and not f.startswith('scripts/testrec'):
                continue
            unknown.append(f)
        return nodes, tests, unknown

    def partial_owner(self, f, commit):
        """섞인 파일의 바뀐 조각 → 그 조각을 감싼 심볼의 노드(없으면 파일의 나머지 주인, 그것도 없으면 심볼 주인 모두)."""
        rest = self.whole.get(f, [])
        owners = [(k, pats) for k in self.partial[f] for pat, pats in self.nodes[k].syms if glob_re(pat).match(f)]
        old = subprocess.run(['git', '-C', ROOT, 'show', '%s:%s' % (commit, f)], capture_output=True, text=True, encoding='utf-8', errors='replace')
        if old.returncode != 0:
            return sorted(set(rest + [k for k, _ in owners]))
        ranges = sym_ranges(old.stdout)
        out = set()
        diff = git('diff', '-U0', '--no-color', commit, '--', f, check=False)
        for m in re.finditer(r'^@@ -(\d+)(?:,(\d+))? \+', diff, re.M):
            a = int(m.group(1))
            b = a + max(int(m.group(2) or 1), 1) - 1
            inner = [r for r in ranges if r[0] <= a and b <= r[1]]
            hit = set()
            for s, e, name in sorted(inner, key=lambda r: r[1] - r[0]):
                hit = {k for k, pats in owners if sym_match(name, pats)}
                if hit:
                    break
            out |= hit or set(rest) or {k for k, _ in owners}
        return sorted(out)


KEEP_CONTRACT = set()   # --keep-contract: 사람이 "계약 유지" 표시한 노드
BUILD_ONLY = ('BUILD', 'BUILD_SCRIPTS')   # 이것만 바뀌면 빌드 확인 + 유예(spec-23 §2-8)
DEFERS = {}             # select_structure 가 채움: 시험 → 바뀐 BUILD 파일 목록
BUILD_CHECK = set()     # 유예 대신 지을 대표 대상
STOPS = {}              # select_structure 가 채움: 시험 → [(노드, auto|kept, [contract 시험])]
_DECLS = {}
DECL_DROP = {'id', 'loc', 'range', 'isUsed', 'isReferenced', 'previousDecl', 'parentDeclContextId', 'referencedMemberDecl',
             'definitionData', 'isThisDeclarationADefinition', 'completeDefinition', 'canPassInRegisters', 'mangledName'}
DECL_SKIP = {'CompoundStmt', 'CXXCtorInitializer', 'FullComment', 'TextComment', 'ParagraphComment'}


def public_decls(f, text):
    """헤더 f(내용 text)의 공개 선언 목록(clang AST json, 함수 본문·private·암묵 선언 뺌). clang 이 실패하면 None."""
    key = (f, hashlib.sha1(text.encode('utf-8')).hexdigest())
    if key in _DECLS:
        return _DECLS[key]
    cl = os.path.join(llvm_dir(), 'bin', 'clang-cl.exe')
    if not os.path.isfile(cl):   # LLVM 이 없는 트리(워크트리마다 build/llvm) — 실패와 같게 토큰 비교로 물러남
        _DECLS[key] = None
        return None
    work = tempfile.mkdtemp(prefix='yr_decl_')
    try:
        base = os.path.basename(f)
        open(os.path.join(work, base), 'w', encoding='utf-8', newline='\n').write(text)
        tu = os.path.join(work, 'tu.cpp')
        open(tu, 'w', encoding='utf-8').write('#include "%s"\n' % base)
        p = subprocess.run([cl, '/nologo', '/std:c++17', '/TP', '/EHs-c-', '/D_HAS_EXCEPTIONS=0', '-fsyntax-only', '-Wno-everything',
                            '-Xclang', '-ast-dump=json', '/I', work, '/I', os.path.join(ROOT, os.path.dirname(f)), '/I', os.path.join(ROOT, 'src'), tu],
                           capture_output=True, env=vcenv())
        if p.returncode != 0:
            _DECLS[key] = None
            return None
        ast = json.loads(p.stdout.decode('utf-8', errors='replace'))
    finally:
        shutil.rmtree(work, ignore_errors=True)
    here = [None]   # clang json 은 파일이 바뀔 때만 file 을 적음 — 앞에서부터 따라감
    target = base.lower()

    def seen_file(n):
        for loc in (n.get('loc') or {}, (n.get('range') or {}).get('begin') or {}, (n.get('range') or {}).get('end') or {}):
            for l in (loc, loc.get('spellingLoc') or {}, loc.get('expansionLoc') or {}):
                if 'file' in l:
                    here[0] = os.path.basename(l['file']).lower()

    def scrub(v):   # 안쪽 dict(referencedDecl·decl 등)의 id·위치도 뺌
        if isinstance(v, dict):
            return {k: scrub(x) for k, x in v.items() if k not in DECL_DROP and not k.endswith('Id')}   # typeAliasDeclId 등 주소
        if isinstance(v, list):
            return [scrub(x) for x in v]
        return v

    def clean(n):
        seen_file(n)
        if n.get('isImplicit') or n.get('access') == 'private' or n.get('kind') in DECL_SKIP:
            return None
        out = {k: scrub(v) for k, v in n.items() if k not in DECL_DROP and k != 'inner' and not k.endswith('Id')}
        inner = [c for c in (clean(x) for x in n.get('inner', ())) if c is not None]
        if inner:
            out['inner'] = inner
        return out

    decls = []
    for n in ast.get('inner', ()):
        seen_file(n)
        mine = here[0] == target
        c = clean(n)
        if mine and c is not None:
            decls.append(json.dumps(c, sort_keys=True, ensure_ascii=False))
    _DECLS[key] = decls
    return decls


def header_tokens(text):
    """물러날 때(clang 실패): 주석·공백을 뺀 토큰."""
    text = re.sub(r'//[^\n]*|/\*.*?\*/', ' ', text, flags=re.S)
    return re.findall(r'"(?:[^"\\]|\\.)*"|\w+|\S', text)


def stop_kind(node, commit, files):
    """contract 노드가 바뀐 꼴: 'auto'(cpp 만·공개 선언 그대로) · 'kept'(사람 표시) · None(멈추지 않음)."""
    same = True
    for f in files:
        if f.endswith(('.cpp', '.c')):
            continue
        if not f.endswith(('.h', '.hpp')):
            same = False
            break
        old = subprocess.run(['git', '-C', ROOT, 'show', '%s:%s' % (commit, f)], capture_output=True, text=True, encoding='utf-8', errors='replace')
        path = os.path.join(ROOT, f)
        if old.returncode != 0 or not os.path.isfile(path):
            same = False
            break
        new = open(path, encoding='utf-8', errors='replace').read()
        a, b = public_decls(f, old.stdout), public_decls(f, new)
        if a is None or b is None:
            a, b = header_tokens(old.stdout), header_tokens(new)
        if a != b:
            same = False
            break
    if same:
        return 'auto'
    return 'kept' if node in KEEP_CONTRACT else None


def contract_ok(keys, snap):
    """contract 시험들이 이 트리에서 통과한 기록이 있는가(win)."""
    suite = {t.key: t for t in load_suite()}
    for k in keys:
        t = suite.get(k)
        rec = read_tsv(t.record_path('win')) if t else None
        if not rec or rec[0].get('tree') != snap.tree or any(r.get('result') not in OK_RESULTS for r in rec[2]) or not rec[2]:
            return False
    return True


def stop_text(stops):
    return ', '.join('%s(%s) — 자기 시험 %s' % (k, kind, ' '.join(cs)) for k, kind, cs in stops)


def unstop(tests, all_tests, snap, platform):
    """멈춘 시험 중 contract 시험이 이 트리에서 통과하지 못한 것은 멈춤을 풀어 돌릴 목록에 보탬."""
    by_key = {t.key: t for t in all_tests}
    have = {t.key for t in tests}
    for key, stops in sorted(STOPS.items()):
        bad = [k for k, _, cs in stops if not contract_ok(cs, snap)]
        if bad and key in by_key:
            del STOPS[key]
            if key not in have:
                tests.append(by_key[key])
                log('멈춤 풀림(%s): %s — 자기 시험이 이 트리에서 통과하지 않음' % (platform, key) + ' ' + ','.join(bad))


def mark_stops(snap, platform):
    """멈춰 안 돌린 시험 기록 머리에 stop=<노드>:auto|kept."""
    suite = {t.key: t for t in load_suite()}
    for key, stops in sorted(STOPS.items()):
        t = suite.get(key)
        rec = read_tsv(t.record_path(platform)) if t else None
        if not rec:
            continue
        head, cols, rows = rec
        head['stop'] = ','.join('%s:%s' % (k, kind) for k, kind, _ in stops)
        head['stop_tree'] = snap.tree[:12]
        write_tsv(t.record_path(platform), head, cols, rows)
        log('멈춤 %s — %s' % (key, stop_text(stops)))


_LINE_COMMIT = {}


def suite_line_commit(t):
    """suite.tsv 에 그 시험 줄을 처음 넣은 커밋(짧은 해시, 아직 커밋 안 됐으면 '작업본')."""
    if t.key not in _LINE_COMMIT:
        pat = '^%s\t%s\t' % (t.kind, re.escape(t.name))
        out = git('log', '--format=%h', '--reverse', '-G', pat, '--', 'tests/suite.tsv', check=False).split()
        _LINE_COMMIT[t.key] = out[0] if out else '작업본'
    return _LINE_COMMIT[t.key]


def select_structure(tests, snap, idx, platform=PLATFORM):
    """구조로 고르기: 기록 커밋 대비 바뀐 노드에 (사슬로) 기대는 노드에 붙은 시험 + 직접 바뀐 시험. {key: (돌림, 까닭, 백엔드 목록|None)}"""
    STOPS.clear()
    DEFERS.clear()
    BUILD_CHECK.clear()
    out = {}
    cache = {}
    pbk = {'web': WEB_BACKENDS, 'android': ANDROID_BACKENDS, 'avd': ANDROID_BACKENDS}.get(platform, BACKENDS)
    pdirs = {'web': {b: b for b in WEB_BACKENDS}, 'android': {'vulkan': 'vulkan', 'gles3': 'gles'},
             'avd': {'vulkan': 'vulkan', 'gles3': 'gles'}}.get(platform, BACKEND_DIRS)
    for t in tests:
        rec = read_tsv(t.record_path(platform))
        if rec is None:
            out[t.key] = (True, '기록 없음(줄 넣은 커밋 %s)' % suite_line_commit(t), None)
            continue
        head, _, rows = rec
        if head.get('suite') != t.line_hash:
            out[t.key] = (True, 'suite 줄 바뀜', None)
            continue
        if any(r.get('result') not in OK_RESULTS for r in rows):
            out[t.key] = (True, '지난 기록이 통과 아님', None)
            continue
        rec_tree = head.get('tree')
        use_tree = tree_exists(rec_tree)
        commit = rec_tree if use_tree else head.get('commit', 'HEAD')   # 찍은 작업본 그대로와 비교(§2-9), 없으면 커밋
        if commit not in cache:
            cache[commit] = idx.touched(commit, snap.tree if use_tree else None)
        tnodes, ttests, unknown = cache[commit]
        if tnodes is None:
            out[t.key] = (True, unknown[0], None)
            continue
        own = head.get('own')
        if own and own != '-' or own == '-' and own_files(t):
            if own != own_print(t):
                out[t.key] = (True, '자기 파일 바뀜(지문 다름)' + ((' — %s' % ttests[t.key]) if t.key in ttests else ''), None)
                continue
        elif t.key in ttests:
            out[t.key] = (True, '시험 자신의 파일 %s' % ttests[t.key], None)
            continue
        if unknown:
            out[t.key] = (True, '노드 없는 파일 %s(전부)' % unknown[0], None)
            continue
        attached = idx.test_nodes(t.key)
        if not attached:
            out[t.key] = (True, '구조에 안 붙은 시험', None)
            continue
        clo = set()
        roots = list(attached)
        if t.kind == 'gpu':
            # gpu 시험은 백엔드마다 그 백엔드의 핵심 위에서 돎(백엔드가 앞면 API 를 구현하는 방향이라 needs 로는 안 이어짐)
            # 그 플랫폼 시험 앱에 들어가는 백엔드 노드만(STRUCTURE.txt 의 backend 규칙)
            roots += (['GPU_TEST_FRAME'] if 'GPU_TEST_FRAME' in idx.nodes else []) + [k for k, n in idx.nodes.items() if n.backend in pbk]
        for k in roots:
            clo |= idx.closure(k)
        hit = sorted(k for k in tnodes if '#' not in k and k in clo)
        if not hit:
            out[t.key] = (False, '', None)
            continue
        if all(k in BUILD_ONLY for k in hit):
            files = sorted({f for k in hit for f in tnodes.get(k + '#files', [])})
            targets = sorted(({'ouroboros_vulkan'} if any(f.startswith('tool/ouroboros/') for f in files) else set())
                             | ({'yerm_gputest_vulkan'} if any(not f.startswith('tool/ouroboros/') for f in files) else set()))
            DEFERS[t.key] = files
            BUILD_CHECK.update(targets)
            out[t.key] = (False, '유예 — %s 만 바뀜(빌드 확인 %s)' % ('·'.join(hit), ' '.join(targets)), None)
            continue
        stops, rest = [], []
        for k in hit:
            n = idx.nodes[k]
            kind = stop_kind(k, commit, tnodes.get(k + '#files', [])) if n.contract and t.key not in n.contract else None
            if kind:
                stops.append((k, kind, list(n.contract)))
            else:
                rest.append(k)
        if stops and not rest:
            STOPS[t.key] = stops
            out[t.key] = (False, '멈춤 ' + stop_text(stops), None)
            continue
        bks = set()
        for k in hit:
            fb = [b for b in pdirs if all(f.startswith('src/gfx/%s/' % pdirs[b]) for f in tnodes[k + '#files'])] if k + '#files' in tnodes else []
            bks.add(idx.nodes[k].backend or (fb[0] if len(fb) == 1 else None))
        backends = None if None in bks else sorted(b for b in bks if b in pbk)
        if backends == []:
            out[t.key] = (False, '', None)   # 바뀐 것이 다른 플랫폼 백엔드의 코드뿐(이 플랫폼 시험 앱에 안 들어감)
            continue
        lead = sorted(hit, key=lambda k: k in BUILD_ONLY)[0]   # BUILD 만으로는 돌지 않으므로 돌게 만든 노드를 앞에(§2-9)
        out[t.key] = (True, '노드 %s ← %s' % (lead, tnodes[lead]) + (' 외 %d' % (len(hit) - 1) if len(hit) > 1 else ''), backends)
    # 바탕(B) 전이
    by_name = {(t.kind, t.name): t for t in tests}
    changed = True
    while changed:
        changed = False
        for t in tests:
            if out[t.key][0]:
                continue
            for b in t.base_names():
                bt = by_name.get((t.kind, b))
                if bt and out[bt.key][0]:
                    out[t.key] = (True, '바탕 %s 이 돎' % b, None)
                    changed = True
                    break
    return out


def select_both(tests, snap):
    """정본은 구조, 커버리지는 감사(사용자 2026-11-15): 구조가 믿는데 커버리지가 닿는다고 하면 돌리고 '감사' 로 적음."""
    idx = StructureIndex(SourceMaps())
    st = select_structure(tests, snap, idx)
    cv = select(tests, snap)
    out = {}
    for t in tests:
        s, c = st[t.key], cv[t.key]
        if t.kind == 'tool':
            out[t.key] = s
            continue
        if not s[0] and c[0] and t.key in DEFERS:
            out[t.key] = s
        elif not s[0] and c[0] and t.key in STOPS:
            out[t.key] = (False, '%s (커버리지는 닿음 — 멈춤이 이김, 놓침은 run --audit)' % s[1], None)
        elif not s[0] and c[0]:
            m = re.search(r'(\S+?)(?::\d+-\d+)? (?:바뀜|실행된 함수|함수 밖|없어짐|옛 blob 없음)', c[1])
            if m and m.group(1).endswith(SHADER_EXT):
                # 셰이더: A 의 셰이더 항목은 '실행 중 쓴 것'이 아니라 '판을 고르는 코드가 include 하는 모든 판'이라 넓음 → 구조를 믿고 보고만(사용자 2026-11-15)
                out[t.key] = (False, '감사 참고(셰이더, 구조를 믿음): %s' % c[1], None)
            else:
                out[t.key] = (True, '감사: 구조는 믿음, 커버리지는 닿음 — %s' % c[1], None)
        else:
            out[t.key] = s
    return out


# ------------------------------------------------------------------ 예측 실패 잡기(spec-23 §1-2 의 남은 절반)
def test_roots(idx, t):
    """시험이 기대는 뿌리 노드(붙은 노드 + gpu 는 GPU_TEST_FRAME·백엔드 핵심)."""
    roots = list(idx.test_nodes(t.key))
    if t.kind == 'gpu':
        roots += (['GPU_TEST_FRAME'] if 'GPU_TEST_FRAME' in idx.nodes else []) + [k for k, n in idx.nodes.items() if n.backend in BACKENDS]
    return roots


def chain_dist(idx, roots):
    """뿌리에서 needs 를 타고 내려간 거리 {노드: 거리}(뿌리 0)."""
    dist = {r: 0 for r in roots if r in idx.nodes}
    todo = list(dist)
    while todo:
        nxt = []
        for x in todo:
            for d in idx.deps.get(x, ()):
                if d in idx.nodes and d not in dist:
                    dist[d] = dist[x] + 1
                    nxt.append(d)
        todo = nxt
    return dist


def audit_missed(t, ok):
    """감사: 구조가 믿던 시험이 돈 뒤 통과가 아니거나 그림이 바뀌었나(changed·worse)."""
    if not ok:
        return True
    rec = read_tsv(t.record_path())
    return bool(rec) and any(r.get('baseline') in ('changed', 'worse') for r in rec[2])


def audit_report(misses, audit):
    """놓침 보고 + 넣을 needs 제안(STRUCTURE.txt 는 손으로 고침, 사용자 2026-11-15)."""
    if not misses:
        log('감사: 놓침 없음 — 구조가 믿은 %d 시험이 모두 그대로' % len(audit))
        return
    idx = StructureIndex(SourceMaps())
    log('감사: 놓침 %d — 구조가 믿었는데 바뀐 시험' % len(misses))
    for t in misses:
        nodes, tests, unknown = idx.touched(audit[t.key])
        dist = chain_dist(idx, test_roots(idx, t))
        out = sorted(k for k in (nodes or {}) if '#' not in k and k not in dist)
        attached = idx.test_nodes(t.key) or ['(붙은 노드 없음)']
        log('  %s (기록 커밋 %s 대비)' % (t.key, audit[t.key][:10]))
        if not out:
            log('    사슬 밖에서 바뀐 노드 없음 — 바뀐 것이 구조 밖(노드 없는 파일 %d·시험 자신의 파일)이거나 결정성 문제' % len(unknown or []))
        for k in out:
            log('    제안: node %s 의 needs 에 %s  (← %s)' % (attached[0], k, ', '.join(nodes[k + '#files'][:3])))


TRUST = os.path.join(RESULTS, 'trust.%s.tsv' % PLATFORM)


def write_trust(snap, audited):
    """돌림/믿음 표(덮어씀, 사용자 2026-11-15): 시험마다 지금 트리에서 돎(ran·audit)·구조상 믿음(trusted)·돌아야 하는데 안 돎(stale)·기본 제외(excluded)
    ·BUILD 만 바뀌어 유예(deferred, spec-23 §2-8 — 실패 아님)."""
    tests = load_suite()
    v = select_both(tests, snap)
    prev = read_tsv(TRUST)
    prev_rows = {r['test']: r for r in (prev[2] if prev else [])}
    rows = []
    for t in tests:
        rec = read_tsv(t.record_path())
        h = rec[0] if rec else {}
        row = {'test': t.key, 'ran_tree': h.get('tree', '-')[:12], 'ran_commit': h.get('commit', '-')[:12] + ('+' if h.get('dirty') == '1' else ''),
               'ran_date': h.get('date', '-')[:10]}
        if rec and h.get('tree') == snap.tree:
            old = prev_rows.get(t.key, {})
            if t.key in audited or (old.get('state') == 'audit' and old.get('ran_tree') == row['ran_tree']):
                row.update(state='audit', reason='구조가 믿던 것을 감사로 돌림')
            else:
                row.update(state='ran', reason='이 트리에서 돎')
        elif t.key in DEFERS:
            old = prev_rows.get(t.key, {})
            dc = old.get('deferred_commit') if old.get('state') == 'deferred' and old.get('deferred_commit') not in (None, '-') else \
                snap.commit[:12] + ('+' if snap.dirty else '')
            row.update(state='deferred', deferred_commit=dc, reason='BUILD 변경 ← %s (유예 커밋 %s)' % (' '.join(DEFERS[t.key][:3]), dc))
        elif not v[t.key][0]:
            row.update(state='trusted', reason=v[t.key][1] or '닿는 노드 안 바뀜')
        elif t.flags & {'perf', 'manual'}:
            row.update(state='excluded', reason='기본 제외(' + ','.join(sorted(t.flags & {'perf', 'manual'})) + ')')
        else:
            row.update(state='stale', reason=v[t.key][1])
        rows.append(row)
    head = {'testrec_trust': '1', 'platform': PLATFORM, 'tree': snap.tree, 'commit': snap.commit, 'dirty': int(snap.dirty),
            'date': datetime.datetime.now().isoformat(timespec='seconds')}
    write_tsv(TRUST, head, ['test', 'state', 'ran_tree', 'ran_commit', 'ran_date', 'deferred_commit', 'reason'], rows)
    n = {}
    for r in rows:
        n[r['state']] = n.get(r['state'], 0) + 1
    log('돌림/믿음 표 %s: %s' % (os.path.relpath(TRUST, ROOT).replace('\\', '/'), ' '.join('%s %d' % kv for kv in sorted(n.items()))))


def find_test(name):
    for t in load_suite():
        if name in (t.key, t.name):
            return t
    raise RuntimeError('시험 %s 이 suite.tsv 에 없음' % name)


def record_versions(t):
    """기록 파일의 판들: 작업본(있으면) 다음 커밋된 판, 새것부터. [(출처, 머리, 줄)]"""
    rel = os.path.relpath(t.record_path(), ROOT).replace('\\', '/')
    out = []
    cur = read_tsv(t.record_path())
    if cur:
        out.append(('작업본', cur[0], cur[2]))
    for c in git('log', '--format=%H', '--', rel).split():
        p = subprocess.run(['git', '-C', ROOT, 'show', '%s:%s' % (c, rel)], capture_output=True, text=True, encoding='utf-8')
        if p.returncode == 0:
            h, _, rows = parse_tsv(p.stdout)
            out.append((c[:10], h, rows))
    return out


def bad_rows(t, rows, good_rows):
    """통과 아님, 또는 좋은 판과 그림 해시가 다른 줄."""
    good = {(r.get('backend'), r.get('image')): r.get('hash') for r in good_rows}
    return [r for r in rows if r.get('result') not in OK_RESULTS or (t.kind == 'gpu' and good.get((r['backend'], r['image'])) not in (None, r.get('hash')))]


def cmd_why(a):
    """실패·changed 가 난 시험 하나의 원인 좁히기: 마지막 좋은 기록 대비 바뀐 노드 중 그 시험의 needs 사슬에 있는 것, 가까운 것부터."""
    t = find_test(a.test)
    vers = record_versions(t)
    if not vers:
        raise RuntimeError('%s 기록 없음' % t.key)
    if len(vers) > 1 and vers[1][1].get('date') == vers[0][1].get('date'):
        del vers[1]   # 작업본 = 커밋된 판
    bad = vers[0]
    good = next((v for v in vers[1:] if all(r.get('result') in OK_RESULTS for r in v[2])), None)
    if good is None:
        raise RuntimeError('%s 의 앞선 통과 기록이 없음' % t.key)
    br = bad_rows(t, bad[2], good[2])
    gc = good[1].get('commit', 'HEAD')
    log('%s: 나쁜 기록 %s(%s) · 좋은 기록 %s(%s, 커밋 %s)' % (t.key, bad[1].get('date', '?')[:16], bad[0], good[1].get('date', '?')[:16], good[0], gc[:10]))
    if br:
        log('  나쁜 줄 %d: %s' % (len(br), ', '.join('%s/%s %s' % (r.get('backend', '-'), r.get('image', '-'), r.get('result')) for r in br[:6])))
    else:
        log('  나쁜 줄 없음(좋은 기록과 해시·통과가 같음)')
    idx = StructureIndex(SourceMaps())
    nodes, tests, unknown = idx.touched(gc)
    if nodes is None:
        raise RuntimeError(unknown[0])
    dist = chain_dist(idx, test_roots(idx, t))
    if t.key in tests:
        log('  시험 자신의 파일이 바뀜: %s' % tests[t.key])
    hit = sorted((k for k in nodes if '#' not in k and k in dist), key=lambda k: (dist[k], k))
    log('  사슬 안에서 바뀐 노드 %d(가까운 것부터):' % len(hit))
    for k in hit[:a.limit]:
        fs = nodes[k + '#files']
        cs = git('log', '--format=%h %s', '%s..HEAD' % gc, '--', *fs, check=False).splitlines()
        log('    %d %-24s %s%s' % (dist[k], k, ', '.join(fs[:3]), (' 외 %d' % (len(fs) - 3)) if len(fs) > 3 else ''))
        for c in cs[:4]:
            log('        %s' % c[:100])
        if len(cs) > 4:
            log('        … 커밋 %d 더' % (len(cs) - 4))
    if len(hit) > a.limit:
        log('    … 노드 %d 더(--limit)' % (len(hit) - a.limit))
    out = sorted(k for k in nodes if '#' not in k and k not in dist)
    if out:
        log('  사슬 밖에서 바뀐 노드 %d(구조상 무관 — 원인이면 구조가 놓친 자리): %s' % (len(out), ' '.join(out[:12])))
    if unknown:
        log('  노드 없는 파일 %d: %s' % (len(unknown), ' '.join(unknown[:6])))
    if a.bisect:
        bisect(t, gc, good[2], br, a.keep)
    return 0


BISECT_WT = os.path.join(ROOT, 'build', 'testrec-bisect')


def bisect(t, good_commit, good_rows, br, keep):
    """좋은 기록 커밋..HEAD 를 그 시험 하나로 이분(따로 워크트리, 빌드는 그 안에서 이어서). 지금 testrec.py 를 덮어써 씀."""
    commits = git('rev-list', '--reverse', '%s..HEAD' % good_commit).split()
    if not commits:
        log('이분: 좋은 기록 커밋과 HEAD 사이 커밋 없음 — 원인은 작업본 변경')
        return
    bks = sorted({r['backend'] for r in br if r.get('backend') in BACKENDS}) if t.kind == 'gpu' else []
    log('이분: 커밋 %d, 시험 %s%s — 걸음마다 그 커밋을 짓고 돌림' % (len(commits), t.key, (' [백엔드 %s]' % ','.join(bks)) if bks else ''))
    if not os.path.isdir(BISECT_WT):
        git('worktree', 'add', '--detach', BISECT_WT, commits[0])
    me = os.path.abspath(__file__)

    def is_bad(c):
        git('-C', BISECT_WT, 'checkout', '--detach', '-f', c)
        shutil.copy(me, os.path.join(BISECT_WT, 'scripts', 'testrec.py'))
        cmd = [sys.executable, os.path.join(BISECT_WT, 'scripts', 'testrec.py'), 'run', t.name, '--kind', t.kind, '--no-cov', '--no-trust']
        if bks:
            cmd += ['--backends', ','.join(bks)]
        p = subprocess.run(cmd, capture_output=True, text=True, encoding='utf-8', errors='replace')
        rec = read_tsv(os.path.join(BISECT_WT, os.path.relpath(t.record_path(), ROOT)))
        rows = rec[2] if rec else []
        if bks:
            rows = [r for r in rows if r.get('backend') in bks]
        b = p.returncode == 2 or not rows or bool(bad_rows(t, rows, good_rows))
        log('  %s %s  %s' % ('나쁨' if b else '좋음', c[:10], git('log', '-1', '--format=%s', c).strip()[:80]))
        return b

    lo, hi = -1, len(commits) - 1   # commits[lo] 좋음(-1 = 좋은 기록 커밋), commits[hi] 나쁨으로 둠(HEAD)
    try:
        if not is_bad(commits[hi]):
            log('이분: HEAD 가 좋음 — 원인은 작업본 변경(커밋 안 된 것)')
            return
        while hi - lo > 1:
            mid = (lo + hi) // 2
            if is_bad(commits[mid]):
                hi = mid
            else:
                lo = mid
        log('이분: 처음 나쁜 커밋 %s' % git('log', '-1', '--format=%h %s', commits[hi]).strip())
    finally:
        git('-C', BISECT_WT, 'checkout', '-f', 'HEAD', '--', '.', check=False)
        if not keep:
            git('worktree', 'remove', '--force', BISECT_WT, check=False)
            log('이분 워크트리 지움(--keep 이면 남김: %s)' % os.path.relpath(BISECT_WT, ROOT))


# ------------------------------------------------------------------ web(헤드리스 Edge, spec-23 TR 4)
WEB_DIR = os.path.join(ROOT, 'build', 'web-debug')
WEB_BACKENDS = ['webgl', 'webgpu']
WEB_DEPTH_TOL = 0.000001   # WebGL 은 깊이를 z_ndc = 2d - 1 로 담아 D24 값이 한 칸 움직임(gputest_web.bat 과 같음)


def vs_ninja():
    vs = subprocess.run([os.path.join(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'), 'Microsoft Visual Studio', 'Installer', 'vswhere.exe'),
                         '-latest', '-property', 'installationPath'], capture_output=True, text=True).stdout.strip()
    p = os.path.join(vs, 'Common7', 'IDE', 'CommonExtensions', 'Microsoft', 'CMake', 'Ninja', 'ninja.exe')
    return p if os.path.isfile(p) else 'ninja'


def configure_web(tools):
    if os.path.isfile(os.path.join(WEB_DIR, 'CMakeCache.txt')):
        return
    if not os.environ.get('EMSDK'):
        raise RuntimeError('EMSDK 환경 변수가 없음(emsdk 루트)')
    args = ['cmake', '--preset', 'web-debug', '-DCMAKE_MAKE_PROGRAM=' + vs_ninja().replace('\\', '/')] + tool_defs(tools)
    rc, _ = sh(args, os.path.join(logdir(), 'configure_web.log'), cwd=ROOT)
    if rc:
        raise RuntimeError('웹 구성 실패(build/testrec/logs/configure_web.log)')


def run_web(test, tools, snap, dev, build_times, backends=WEB_BACKENDS):
    """웹 한 시험: win vulkan 으로 기준 그림을 한 번 찍고(사용자 2026-11-15), webgl·webgpu 를 두 번씩 헤드리스 Edge 로 돌려 비교."""
    out = os.path.join(ROOT, 'build', 'testrec', 'web', test.name)
    if os.path.isdir(out):
        shutil.rmtree(out)
    ref = os.path.join(out, 'ref')
    os.makedirs(ref)
    lock = lock_args(test)
    envargs = [x for e in test.env for x in ('--env', e)]
    sh([exe_path(MSVC_DIR, 'vulkan'), '--block', test.block, '--size', test.size, '--frames', test.frames, '--out', ref] + lock + envargs,
       os.path.join(ref, 'vulkan.log'))
    runs = {}
    bin_dir = os.path.join(WEB_DIR, 'bin', CONFIG)
    skipped_b = [b for b in backends if test.notimpl(b)]
    backends = [b for b in backends if not test.notimpl(b)]
    yr_args = ' '.join(['--block', test.block, '--size', test.size, '--frames', test.frames] + envargs)
    for b in backends:
        info = {}
        for r in ('run1', 'run2'):
            d = os.path.join(out, b, r)
            os.makedirs(d)
            lp = os.path.join(d, 'web.log')
            # 웹은 시험 앱 잠금이 없으므로 yr_gpulock 아래에서 돌림(gputest_web.bat 과 같음, 같은 lock_args 로 공유/배타)
            cmd = [tools['yr_gpulock']] + lock + ['--', sys.executable, os.path.join(ROOT, 'scripts', 'gputest_web_headless.py'),
                                                  '--root', bin_dir, '--page', 'yerm_gputest_%s.html' % b, '--args', yr_args, '--out', d]
            rc, _ = sh(cmd, lp)
            text = open(lp, encoding='utf-8', errors='replace').read()
            m = SUMMARY.search(text)
            imgs = sorted(os.path.basename(p)[:-6] for p in glob.glob(os.path.join(d, '%s_%s_*.yrimg' % (test.block, b))))
            info[r] = {'rc': rc, 'time': m.group(3) if m else '-', 'alerts': m.group(4) if m else '-',
                       'hash': {i: sha(os.path.join(d, i + '.yrimg')) for i in imgs}, **run_marks(text)}
        runs[b] = info
    prev = read_tsv(test.record_path('web'))
    prev_rows = {(r['backend'], r['image']): r for r in (prev[2] if prev else [])}
    refset = [f[4:].split('+') for f in test.flags if f.startswith('ref=')]
    rows = [r for (b, _), r in prev_rows.items() if b not in backends and b not in skipped_b]   # 이번에 돌리지 않은 백엔드 줄은 그대로
    rows += [dict(r, tree=snap.tree[:12], commit=snap.commit[:12] + ('+' if snap.dirty else ''), date=datetime.date.today().isoformat())
             for r in notimpl_rows(test, skipped_b)]
    for b in backends:
        i1, i2 = runs[b]['run1'], runs[b]['run2']
        for img in sorted(set(i1['hash']) | set(i2['hash'])) or ['-']:
            ok = i1['rc'] == 0 and i2['rc'] == 0 and img != '-'
            det = 'same' if img != '-' and i1['hash'].get(img) == i2['hash'].get(img) else 'DIFF'
            ok = ok and det == 'same'
            vs, mx, over = '-', '-', '-'
            if img != '-':
                pa = os.path.join(ref, img.replace('_%s_' % b, '_vulkan_', 1) + '.yrimg')
                pb = os.path.join(out, b, 'run1', img + '.yrimg')
                if os.path.isfile(pa):
                    tol = str(max(float(test.dtol), WEB_DEPTH_TOL)) if img.endswith('_depth') else test.tol
                    p = subprocess.run([tools['yr_imgcmp'], pa, pb, '--tol', tol, '--allow', test.allow, '--show', '0'], capture_output=True, text=True)
                    mm = CMP.search(p.stdout)
                    vs = 'vulkan:' + (mm.group(1) if mm else 'error')
                    n = CMP_NUM.search(p.stdout)
                    if n:
                        mx, over = n.group(3), n.group(2)
                    if test.noref(b) or refset:
                        vs = 'noref:' + vs   # 백엔드마다 그림이 다른 것이 정상인 시험(win 과 같은 규칙)
                    else:
                        ok = ok and p.returncode == 0
                else:
                    vs = 'missing'
                    ok = False
            h = i1['hash'].get(img, '-')
            old = prev_rows.get((b, img))
            base = 'new' if old is None else 'same' if old.get('hash') == h else 'changed'
            if base == 'changed':
                try:
                    if over != '-' and old.get('over', '-') != '-' and (int(over) > int(old['over']) or float(mx) > float(old['max'])):
                        base = 'worse'
                except ValueError:
                    pass
            rows.append({'backend': b, 'image': img, 'result': 'pass' if ok else 'FAIL', 'exit': '%d,%d' % (i1['rc'], i2['rc']),
                         'time_ms': '%s,%s' % (i1['time'], i2['time']), 'alerts': i1['alerts'], 'det': det, 'hash': h,
                         'vs_ref': vs, 'max': mx, 'over': over, 'baseline': base, 'tree': snap.tree[:12],
                         'commit': snap.commit[:12] + ('+' if snap.dirty else ''), 'date': datetime.date.today().isoformat()})
    apply_marks(rows, runs, backends)
    rows.sort(key=lambda r: (WEB_BACKENDS.index(r['backend']) if r['backend'] in WEB_BACKENDS else 9, r['image']))
    head = {'testrec': '1', 'test': test.key, 'platform': 'web', 'config': CONFIG, 'size': test.size, 'frames': test.frames,
            'tol': test.tol, 'depth_tol': max(float(test.dtol), WEB_DEPTH_TOL), 'allow': test.allow, 'suite': test.line_hash, 'own': own_print(test), 'tree': snap.tree,
            'commit': snap.commit, 'dirty': int(snap.dirty), 'device': dev[0], 'driver': dev[1], 'browser': 'msedge --headless=new --disable-gpu-shader-disk-cache',
            'date': datetime.datetime.now().isoformat(timespec='seconds'),
            'build_s': ','.join('%s:%.0f' % kv for kv in build_times.items()) or '-'}
    cols = ['backend', 'image', 'result', 'exit', 'time_ms', 'alerts', 'det', 'hash', 'vs_ref', 'max', 'over', 'baseline', 'tree', 'commit', 'date']
    head['mut'] = mut_summary(test, 'web')
    write_tsv(test.record_path('web'), head, cols, rows)
    ok = all(r['result'] in OK_RESULTS for r in rows)
    if ok:
        shutil.rmtree(out, ignore_errors=True)   # 실패면 남김(build/testrec/<플랫폼>/<시험>: 그림·로그) — 다음 실행이 지움
    else:
        log('출력 남김: %s' % os.path.relpath(out, ROOT))
    return ok


def cmd_web(a, snap):
    """--platform web: gpu 시험을 웹으로. 구조 select 는 아직 win 기록만 봄 — 웹은 이름을 주거나 전부."""
    tests = [t for t in pick(load_suite(), a) if t.kind == 'gpu']
    v = {}
    all_tests = tests
    if a.select:
        v = select_structure(tests, snap, StructureIndex(SourceMaps()), 'web')   # 커버리지 A 는 win 계측 빌드 것이라 웹은 구조만
        tests = [t for t in tests if v[t.key][0]]
        for t in tests:
            log('select(web): %s — %s%s' % (t.key, v[t.key][1], (' [백엔드 %s]' % ','.join(v[t.key][2])) if v[t.key][2] else ''))
        unstop(tests, all_tests, snap, 'web')   # 멈춤은 contract 시험(win)이 이 트리에서 통과했을 때만
    if not tests:
        mark_stops(snap, 'web')
        log('돌릴 웹 시험 없음')
        return 0
    t0 = time.time()
    tools = ensure_tools()
    dev = device()
    configure(False, tools)
    build_times = {'msvc_vulkan': build_target(MSVC_DIR, 'yerm_gputest_vulkan')}
    configure_web(tools)
    for b in WEB_BACKENDS:
        build_times['web_' + b] = build_target(WEB_DIR, 'yerm_gputest_' + b)
        log('build web %s %.0fs' % (b, build_times['web_' + b]))
    fails = []
    for t in tests:
        s0 = time.time()
        ok = run_web(t, tools, snap, dev, build_times, v[t.key][2] if t.key in v and v[t.key][2] else WEB_BACKENDS)
        log('%-5s %-22s %.0fs' % ('ok' if ok else 'FAIL', t.key + '.web', time.time() - s0))
        if not ok:
            fails.append(t.key)
    mark_stops(snap, 'web')
    log('끝(web): %d 시험, 실패 %d %s, %.0f 초' % (len(tests), len(fails), ' '.join(fails), time.time() - t0))
    shutil.rmtree(os.path.join(ROOT, 'build', 'testrec', 'edge_prof'), ignore_errors=True)   # 웹 시험을 마치면 프로필을 지움
    return 1 if fails else 0


# ------------------------------------------------------------------ android(USB 기기, spec-23 TR)
ANDROID_BACKENDS = ['vulkan', 'gles3']
ANDROID_FILE = {'vulkan': 'vulkan', 'gles3': 'opengles3'}   # 그림 파일 이름의 backendName()
ANDROID_PKG = 'onart.yermplus.gputest'
ANDROID_DEV = '/sdcard/Android/data/%s/files/gputest' % ANDROID_PKG
ANDROID_TIMEOUT = 180


def adb_exe():
    for p in (os.environ.get('ADB'), shutil.which('adb'),
              os.path.join(os.environ.get('LOCALAPPDATA', ''), 'Android', 'Sdk', 'platform-tools', 'adb.exe')):
        if p and os.path.isfile(p):
            return p
    raise RuntimeError('adb 를 찾지 못함(ADB 환경 변수 또는 PATH)')


def adb(*args, check=False, timeout=120):
    """adb 한 번. 시간을 넘기면(기기가 죽거나 멈춤) 종료 코드 124 의 빈 결과 — 시험 하나가 묶음 전체를 끊지 않게."""
    try:
        p = subprocess.run([adb_exe()] + list(args), capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=timeout)
    except subprocess.TimeoutExpired:
        p = subprocess.CompletedProcess([adb_exe()] + list(args), 124, '', 'timeout after %ds' % timeout)
    if check and p.returncode != 0:
        raise RuntimeError('adb %s: %s' % (' '.join(args), (p.stderr or p.stdout).strip()))
    return p


AVD_STARTED = []


class GpuLock:
    """GPU 시험 잠금(tests/gpu/yr_gputest_lock.h 와 같은 규약: 임시 폴더의 <이름>.lock 0 바이트째 1 바이트, 문 <이름>_gate.lock).
    Windows LockFileEx·linux flock. 프로세스가 죽으면 OS 가 풉니다. with 로 씀 — 못 잡으면 RuntimeError."""
    POLL = 0.02

    def __init__(self, name, exclusive, timeout=None, tag='testrec'):
        self.name, self.exclusive, self.tag = name, exclusive, tag
        if timeout is None:
            a = os.environ.get('YR_GPUTEST_LOCK_ARGS', '').split()
            timeout = int(a[a.index('--lock-timeout') + 1]) if '--lock-timeout' in a[:-1] else 600
        self.timeout = timeout
        self.main = None

    if os.name == 'nt':
        from ctypes import wintypes
        _k = ctypes.WinDLL('kernel32', use_last_error=True)

        class _OV(ctypes.Structure):
            _fields_ = [('Internal', ctypes.c_void_p), ('InternalHigh', ctypes.c_void_p), ('Offset', ctypes.c_ulong),
                        ('OffsetHigh', ctypes.c_ulong), ('hEvent', ctypes.c_void_p)]
        _k.CreateFileW.restype = ctypes.c_void_p
        _k.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p]
        _k.LockFileEx.argtypes = [ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p]
        _k.UnlockFileEx.argtypes = [ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p]
        _k.CloseHandle.argtypes = [ctypes.c_void_p]

        @classmethod
        def _path(cls, name):
            buf = ctypes.create_unicode_buffer(261)
            n = cls._k.GetTempPathW(261, buf)
            return (buf.value if n else '.\\') + name + '.lock'

        @classmethod
        def _open(cls, path):
            h = cls._k.CreateFileW(path, 0xC0000000, 7, None, 4, 0x80, None)   # 읽기·쓰기, 나눔 읽기·쓰기·지우기, OPEN_ALWAYS
            if h is None or h == ctypes.c_void_p(-1).value:
                raise RuntimeError('잠금 파일 열기 실패 %s (error %d)' % (path, ctypes.get_last_error()))
            return h

        @classmethod
        def _try(cls, h, exclusive):
            ov = cls._OV()
            if cls._k.LockFileEx(h, (2 if exclusive else 0) | 1, 0, 1, 0, ctypes.byref(ov)):
                return True
            e = ctypes.get_last_error()
            if e in (33, 997):   # ERROR_LOCK_VIOLATION · ERROR_IO_PENDING
                return False
            raise RuntimeError('LockFileEx 실패 (error %d)' % e)

        @classmethod
        def _unlock(cls, h):
            cls._k.UnlockFileEx(h, 0, 1, 0, ctypes.byref(cls._OV()))

        @classmethod
        def _close(cls, h):
            cls._k.CloseHandle(h)
    else:
        import fcntl as _f

        @staticmethod
        def _path(name):
            return os.path.join(os.environ.get('XDG_RUNTIME_DIR') or '/tmp', name + '.lock')

        @staticmethod
        def _open(path):
            return os.open(path, os.O_RDWR | os.O_CREAT | getattr(os, 'O_CLOEXEC', 0), 0o600)

        @classmethod
        def _try(cls, fd, exclusive):
            try:
                cls._f.flock(fd, (cls._f.LOCK_EX if exclusive else cls._f.LOCK_SH) | cls._f.LOCK_NB)
                return True
            except BlockingIOError:
                return False

        @classmethod
        def _unlock(cls, fd):
            cls._f.flock(fd, cls._f.LOCK_UN)

        @staticmethod
        def _close(fd):
            os.close(fd)

    def __enter__(self):
        path = self._path(self.name)
        main = self._open(path)
        gate = self._open(self._path(self.name + '_gate'))
        t0, told, gate_held = time.time(), False, False
        try:
            while True:
                got = False
                if self.exclusive:
                    gate_held = gate_held or self._try(gate, True)
                    got = gate_held and self._try(main, True)
                elif self._try(gate, True):
                    got = self._try(main, False)
                    self._unlock(gate)
                if got:
                    break
                if time.time() - t0 >= self.timeout:
                    self._close(main)
                    raise RuntimeError('GPU 시험 잠금 %s 를 %d 초 동안 못 잡음(%s)' % (path, self.timeout, 'exclusive' if self.exclusive else 'shared'))
                if not told:
                    log('[%s] 다른 GPU 시험이 %s 를 쥠, 최대 %d 초 기다림(%s)' % (self.tag, path, self.timeout, 'exclusive' if self.exclusive else 'shared'))
                    told = True
                time.sleep(self.POLL)
        finally:
            if gate_held:
                self._unlock(gate)
            self._close(gate)
        self.main = main
        waited = time.time() - t0
        if waited >= 1:
            log('[%s] 잠금 %s 잡음(%.0f 초 기다림)' % (self.tag, self.name, waited))
        return self

    def __exit__(self, *exc):
        if self.main is not None:
            self._unlock(self.main)
            self._close(self.main)
            self.main = None
        return False


def device_lock_name():
    """기기 잠금 이름 yerm_gpu_android_<시리얼>(파일 이름에 못 쓰는 글자는 _ — gputest_android 와 같게 ":" 가 "_")."""
    return 'yerm_gpu_android_' + re.sub(r'[^A-Za-z0-9._-]', '_', os.environ.get('ANDROID_SERIAL', ''))


class AndroidTestLock:
    """android 시험 하나의 잠금: 기기(배타) + AVD 면 PC GPU(공유, -gpu host 가 PC GPU 를 씀)."""

    def __enter__(self):
        self.locks = [GpuLock(device_lock_name(), True)]
        if os.environ.get('ANDROID_SERIAL', '').startswith('emulator-'):
            self.locks.append(GpuLock('yerm_gpu_test', False))
        done = []
        try:
            for lk in self.locks:
                lk.__enter__()
                done.append(lk)
        except RuntimeError:
            for lk in reversed(done):
                lk.__exit__()
            raise
        return self

    def __exit__(self, *exc):
        for lk in reversed(self.locks):
            lk.__exit__()
        return False


APK_MARK = '/data/local/tmp/yerm_apk_%s.sha'   # 기기에 깐 gputest APK 의 sha(두 APK 가 같은 패키지라 하나를 깔면 다른 표지는 지움)


def android_install(b):
    """기기 잠금 안에서: 깔린 APK 가 b 의 이번 빌드가 아니면(다른 세션이 다른 것을 깔았을 수 있음) 깔고 표지를 씀."""
    want = sha(apk_path(b))
    have = adb('shell', 'cat', APK_MARK % b).stdout.strip()
    if have == want:
        return True
    ok = adb('install', '-r', apk_path(b), timeout=300).returncode == 0
    for o in ANDROID_BACKENDS:
        adb('shell', 'rm', '-f', APK_MARK % o)
    if ok:
        adb('shell', 'echo %s > %s' % (want, APK_MARK % b))
    return ok


# AVD 의 GPU: 기본 host(AVD 설정 auto 가 이 PC 에서 고르는 것). host 에서는 에뮬레이터(gfxstream 35.2.10)가 기기에 없는 ASTC 를 있다고
# 알리고 쓸 때 호스트 GPU 로 풀어 흉내 내다 VK_ERROR_DEVICE_LOST → FATAL 로 죽음(UASTC→ASTC 를 고르는 블록, 2026-11-18 덤프로 확인,
# -feature 로도 안 꺼짐) → 그 블록은 suite 의 skip=avd. swiftshader_indirect 는 안 죽지만 그림이 틀림(gles3 거의 전부 블록 검사 실패,
# 2026-11-18) — 시험 기준으로 못 씀.
AVD_GPU = os.environ.get('YR_AVD_GPU', 'host')


def start_avd():
    """에뮬레이터가 없으면 AVD 를 창 없이 띄우고 부팅을 기다림(YR_AVD 또는 -list-avds 의 첫째). 띄운 것은 끝에 끔."""
    emu = os.path.join(os.environ.get('LOCALAPPDATA', ''), 'Android', 'Sdk', 'emulator', 'emulator.exe')
    names = subprocess.run([emu, '-list-avds'], capture_output=True, text=True, encoding='utf-8', errors='replace').stdout.split()
    name = os.environ.get('YR_AVD') or (names[0] if names else None)
    if not name:
        raise RuntimeError('AVD 가 없음(emulator -list-avds)')
    log('AVD %s 띄움(창 없이, -gpu %s)' % (name, AVD_GPU))
    p = subprocess.Popen([emu, '-avd', name, '-no-window', '-no-audio', '-no-boot-anim', '-gpu', AVD_GPU, '-no-snapshot-save'],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    AVD_STARTED.append(p)
    t0 = time.time()
    while time.time() - t0 < 300:
        for ln in adb('devices').stdout.splitlines()[1:]:
            c = ln.split()
            if len(c) > 1 and c[0].startswith('emulator-') and c[1] == 'device':
                if adb('-s', c[0], 'shell', 'getprop', 'sys.boot_completed').stdout.strip() == '1':
                    return c[0]
        time.sleep(3)
    raise RuntimeError('AVD 부팅 시간 넘김(300 초)')


def stop_avd():
    for p in AVD_STARTED:
        serial = os.environ.get('ANDROID_SERIAL')
        if serial:
            adb('emu', 'kill')
        try:
            p.wait(30)
        except subprocess.TimeoutExpired:
            p.kill()
    AVD_STARTED.clear()


def android_device(platform='android'):
    """platform android = 실기기(USB), avd = 에뮬레이터(없으면 띄움). 고른 기기를 ANDROID_SERIAL 로 둠(adb 가 그것만 봄)."""
    lines = [ln.split() for ln in adb('devices', '-l').stdout.splitlines()[1:] if ln.strip()]
    ok = [ln for ln in lines if len(ln) > 1 and ln[1] == 'device' and ln[0].startswith('emulator-') == (platform == 'avd')]
    if not ok and platform == 'avd':
        serial = start_avd()
        ok = [[serial, 'device']]
    if not ok:
        raise RuntimeError('USB 로 붙은 android 기기가 없음(adb devices) — 없으면 --platform avd')
    os.environ['ANDROID_SERIAL'] = ok[0][0]
    model = next((x[6:] for x in ok[0] if x.startswith('model:')), None) or adb('shell', 'getprop', 'ro.product.model').stdout.strip() or ok[0][0]
    gpu = adb('shell', 'getprop', 'ro.hardware.egl').stdout.strip()
    return model, gpu or '-'


def apk_path(b):
    return os.path.join(ROOT, 'android', 'app', 'build-gputest', 'outputs', 'apk', b, 'debug', 'app-%s-debug.apk' % b)


def build_apks():
    """gputest APK 둘(-Pyrgputest, android/app/build-gputest). JDK 는 _env.bat 의 YR_JDK."""
    bat = os.path.join(ROOT, 'build', 'testrec', 'apk.bat')
    os.makedirs(os.path.dirname(bat), exist_ok=True)
    with open(bat, 'w', encoding='ascii', newline='\r\n') as f:
        f.write('@echo off\ncall "%s\\scripts\\_env.bat"\nset "JAVA_HOME=%%YR_JDK%%"\n' % ROOT.replace('/', '\\'))
        f.write('call "%s\\android\\gradlew.bat" -p "%s\\android" assembleVulkanDebug assembleGles3Debug -Pyrgputest --console=plain\n'
                % (ROOT.replace('/', '\\'), ROOT.replace('/', '\\')))
    rc, sec = sh(['cmd', '/c', bat], os.path.join(logdir(), 'apk.log'), env=dict(os.environ))
    if rc or not all(os.path.isfile(apk_path(b)) for b in ANDROID_BACKENDS):
        raise RuntimeError('APK 빌드 실패(build/testrec/logs/apk.log)')
    return sec


def android_once(b, args, out):
    """앱 한 번: 옛 결과 지우기 → am start → gputest_exit.txt 기다림 → pull → force-stop. (종료 코드, 요약 줄)"""
    adb('shell', 'rm -rf %s' % ANDROID_DEV)
    adb('logcat', '-c')
    adb('shell', "am start -S -W -n %s/onart.yermplus.MainActivity --es yr_args '%s'" % (ANDROID_PKG, args))
    code, summary = None, ''
    t0 = time.time()
    while time.time() - t0 < ANDROID_TIMEOUT:
        txt = adb('shell', 'cat %s/gputest_exit.txt 2>/dev/null' % ANDROID_DEV).stdout.strip().splitlines()
        if txt:
            code, summary = int(txt[0]) if txt[0].strip().lstrip('-').isdigit() else 1, (txt[1] if len(txt) > 1 else '')
            break
        time.sleep(1)
    os.makedirs(out, exist_ok=True)
    if code is not None:
        adb('pull', ANDROID_DEV + '/.', out, timeout=300)
    with open(os.path.join(out, 'logcat_%s.txt' % b), 'w', encoding='utf-8') as f:
        f.write(adb('logcat', '-d', '-s', 'yerm').stdout)
    adb('shell', 'am force-stop %s' % ANDROID_PKG)
    return (1 if code is None else code), summary


def android_tol(test):
    tol, allow = test.tol, test.allow
    for f in test.flags:
        if f.startswith('android_tol:'):
            tol = f[len('android_tol:'):]
        elif f.startswith('android_allow:'):
            allow = f[len('android_allow:'):]
    return tol, allow


def android_out(test):
    return os.path.join(ROOT, 'build', 'testrec', 'android', test.name)


def android_ref(test):
    """기준 그림: 같은 블록을 win vulkan 으로 한 번."""
    out = android_out(test)
    if os.path.isdir(out):
        shutil.rmtree(out)
    ref = os.path.join(out, 'ref')
    os.makedirs(ref)
    envargs = [x for e in test.env for x in ('--env', e)]
    sh([exe_path(MSVC_DIR, 'vulkan'), '--block', test.block, '--size', test.size, '--frames', test.frames, '--out', ref] + envargs + lock_args(test),
       os.path.join(ref, 'vulkan.log'))


def android_state():
    serial = os.environ.get('ANDROID_SERIAL', '')
    return next((ln.split()[1] for ln in adb('devices').stdout.splitlines()[1:] if ln.split()[:1] == [serial] and len(ln.split()) > 1), None)


AVD_OFFLINE_WAIT = 120


def android_alive():
    """기기가 device 상태인가. offline(에뮬레이터가 바쁨·멈춤)이면 AVD_OFFLINE_WAIT 초까지 기다림 — 곧바로 끄고 다시 띄우면 일부러 죽이는 셈."""
    st = android_state()
    t0 = time.time()
    while st == 'offline' and time.time() - t0 < AVD_OFFLINE_WAIT:
        time.sleep(3)
        st = android_state()
    if st == 'offline':
        log('기기 %s 가 %d 초 넘게 offline' % (os.environ.get('ANDROID_SERIAL', ''), AVD_OFFLINE_WAIT))
    return st == 'device'


def android_revive(b):
    """기기가 사라졌으면: AVD 는 다시 띄우고 b 의 APK 를 다시 깖(에뮬레이터가 시험 중 죽는 일이 있음), 실기기는 실패."""
    if android_alive():
        return True
    serial = os.environ.get('ANDROID_SERIAL', '')
    if not serial.startswith('emulator-'):
        log('기기 %s 가 사라짐' % serial)
        return False
    log('AVD 가 죽음 — 다시 띄움')
    for p in AVD_STARTED:
        if p.poll() is None:
            p.kill()
    AVD_STARTED.clear()
    os.environ.pop('ANDROID_SERIAL', None)
    os.environ['ANDROID_SERIAL'] = start_avd()
    for o in ANDROID_BACKENDS:
        adb('shell', 'rm', '-f', APK_MARK % o)   # 새로 뜬 기기의 표지는 믿지 않음
    return android_install(b)


def android_collect(test, b):
    """설치된 앱(b)으로 두 번 돌려 그림 해시를 모음. 부르는 쪽이 AndroidTestLock 을 쥐고 android_install(b) 를 먼저 함.
    기기가 죽어 있으면(AVD) 다시 띄우고 깐 뒤 돌림 — 죽은 동안의 실행은 실패(종료 코드 1)로 남음."""
    envargs = [x for e in test.env for x in ('--env', e)]
    args = ' '.join(['--block', test.block, '--size', test.size, '--frames', test.frames] + envargs)
    info = {}
    for r in ('run1', 'run2'):
        d = os.path.join(android_out(test), b, r)
        rc, summary = android_once(b, args, d) if android_revive(b) else (1, '')
        m = SUMMARY.search(summary)
        imgs = sorted(os.path.basename(p)[:-6] for p in glob.glob(os.path.join(d, '%s_%s_*.yrimg' % (test.block, ANDROID_FILE[b]))))
        info[r] = {'rc': rc, 'time': m.group(3) if m else '-', 'alerts': m.group(4) if m else '-',
                   'hash': {i: sha(os.path.join(d, i + '.yrimg')) for i in imgs}, **run_marks(summary)}
    return info


def run_android(test, tools, snap, dev, build_times, runs, platform='android'):
    """android 한 시험의 기록: win vulkan 기준 그림과 vulkan·gles3 두 번씩(runs = {백엔드: android_collect})을 비교(웹과 같은 꼴)."""
    out = android_out(test)
    ref = os.path.join(out, 'ref')
    backends = [b for b in ANDROID_BACKENDS if b in runs]
    prev = read_tsv(test.record_path(platform))
    prev_rows = {(r['backend'], r['image']): r for r in (prev[2] if prev else [])}
    refset = [f[4:].split('+') for f in test.flags if f.startswith('ref=')]
    tol, allow = android_tol(test) if platform == 'android' else (test.tol, test.allow)   # android_tol 은 S23 이 잰 것
    skipped_b = [b for b in ANDROID_BACKENDS if test.notimpl(b)]
    rows = [r for (b, _), r in prev_rows.items() if b not in backends and b not in skipped_b]
    rows += [dict(r, tree=snap.tree[:12], commit=snap.commit[:12] + ('+' if snap.dirty else ''), date=datetime.date.today().isoformat())
             for r in notimpl_rows(test, skipped_b)]
    for b in backends:
        i1, i2 = runs[b]['run1'], runs[b]['run2']
        for img in sorted(set(i1['hash']) | set(i2['hash'])) or ['-']:
            ok = i1['rc'] == 0 and i2['rc'] == 0 and img != '-'
            det = 'same' if img != '-' and i1['hash'].get(img) == i2['hash'].get(img) else 'DIFF'
            ok = ok and det == 'same'
            vs, mx, over = '-', '-', '-'
            if img != '-':
                pa = os.path.join(ref, img.replace('_%s_' % ANDROID_FILE[b], '_vulkan_', 1) + '.yrimg')
                pb = os.path.join(out, b, 'run1', img + '.yrimg')
                if os.path.isfile(pa):
                    t = str(max(float(test.dtol), WEB_DEPTH_TOL)) if img.endswith('_depth') else tol
                    p = subprocess.run([tools['yr_imgcmp'], pa, pb, '--tol', t, '--allow', allow, '--show', '0'], capture_output=True, text=True)
                    mm = CMP.search(p.stdout)
                    vs = 'vulkan:' + (mm.group(1) if mm else 'error')
                    n = CMP_NUM.search(p.stdout)
                    if n:
                        mx, over = n.group(3), n.group(2)
                    if test.noref(b) or refset:
                        vs = 'noref:' + vs
                    else:
                        ok = ok and p.returncode == 0
                else:
                    vs = 'missing'
                    ok = False
            h = i1['hash'].get(img, '-')
            old = prev_rows.get((b, img))
            base = 'new' if old is None else 'same' if old.get('hash') == h else 'changed'
            if base == 'changed':
                try:
                    if over != '-' and old.get('over', '-') != '-' and (int(over) > int(old['over']) or float(mx) > float(old['max'])):
                        base = 'worse'
                except ValueError:
                    pass
            rows.append({'backend': b, 'image': img, 'result': 'pass' if ok else 'FAIL', 'exit': '%d,%d' % (i1['rc'], i2['rc']),
                         'time_ms': '%s,%s' % (i1['time'], i2['time']), 'alerts': i1['alerts'], 'det': det, 'hash': h,
                         'vs_ref': vs, 'max': mx, 'over': over, 'baseline': base, 'tree': snap.tree[:12],
                         'commit': snap.commit[:12] + ('+' if snap.dirty else ''), 'date': datetime.date.today().isoformat()})
    apply_marks(rows, runs, backends)
    rows.sort(key=lambda r: (ANDROID_BACKENDS.index(r['backend']) if r['backend'] in ANDROID_BACKENDS else 9, r['image']))
    head = {'testrec': '1', 'test': test.key, 'platform': platform, 'config': CONFIG, 'size': test.size, 'frames': test.frames,
            'tol': tol, 'depth_tol': max(float(test.dtol), WEB_DEPTH_TOL), 'allow': allow, 'suite': test.line_hash, 'own': own_print(test), 'tree': snap.tree,
            'commit': snap.commit, 'dirty': int(snap.dirty), 'device': dev[0], 'driver': dev[1], 'ref_device': dev[3],
            'date': datetime.datetime.now().isoformat(timespec='seconds'),
            'build_s': ','.join('%s:%.0f' % kv for kv in build_times.items()) or '-'}
    cols = ['backend', 'image', 'result', 'exit', 'time_ms', 'alerts', 'det', 'hash', 'vs_ref', 'max', 'over', 'baseline', 'tree', 'commit', 'date']
    head['mut'] = mut_summary(test, platform)
    write_tsv(test.record_path(platform), head, cols, rows)
    ok = all(r['result'] in OK_RESULTS for r in rows)
    if ok:
        shutil.rmtree(out, ignore_errors=True)   # 실패면 남김(build/testrec/<플랫폼>/<시험>: 그림·로그) — 다음 실행이 지움
    else:
        log('출력 남김: %s' % os.path.relpath(out, ROOT))
    return ok


def cmd_android(a, snap):
    """--platform android·avd: gpu 시험을 기기의 vulkan·gles3 앱으로. 시험 하나(백엔드 하나, 두 번 실행)마다 AndroidTestLock 을 잡고 놓음
    — 설치 확인(android_install)도 그 안에서."""
    tests = [t for t in pick(load_suite(), a) if t.kind == 'gpu']
    all_tests = tests
    v = {}
    if a.select:
        v = select_structure(tests, snap, StructureIndex(SourceMaps()), a.platform)
        tests = [t for t in tests if v[t.key][0]]
        for t in tests:
            log('select(android): %s — %s%s' % (t.key, v[t.key][1], (' [백엔드 %s]' % ','.join(v[t.key][2])) if v[t.key][2] else ''))
        unstop(tests, all_tests, snap, a.platform)   # 멈춤은 contract 시험(win)이 이 트리에서 통과했을 때만
    if not tests:
        mark_stops(snap, a.platform)
        log('돌릴 android 시험 없음')
        return 0
    t0 = time.time()
    tools = ensure_tools()
    model, gpu = android_device(a.platform)
    pc = device()
    dev = (model, gpu, '-', pc[0])   # (기기, GPU, -, 기준 그림을 찍은 PC GPU)
    configure(False, tools)
    build_times = {'msvc_vulkan': build_target(MSVC_DIR, 'yerm_gputest_vulkan'), 'apk': build_apks()}
    log('build apk %.0fs' % build_times['apk'])
    for t in tests:
        android_ref(t)
    runs = {t.key: {} for t in tests}
    for b in ANDROID_BACKENDS:
        mine = [t for t in tests if b in ((v[t.key][2] if t.key in v and v[t.key][2] else None) or ANDROID_BACKENDS) and not t.notimpl(b)]
        if not mine:
            continue
        for t in mine:
            s0 = time.time()
            with AndroidTestLock():
                if not android_install(b):
                    raise RuntimeError('%s APK 설치 실패' % b)
                runs[t.key][b] = android_collect(t, b)
            log('ran   %-22s %s %.0fs' % (t.key + '.android', b, time.time() - s0))
    fails = []
    for t in tests:
        ok = run_android(t, tools, snap, dev, build_times, runs[t.key], a.platform)
        log('%-5s %s' % ('ok' if ok else 'FAIL', t.key + '.android'))
        if not ok:
            fails.append(t.key)
    mark_stops(snap, a.platform)
    log('끝(%s %s): %d 시험, 실패 %d %s, %.0f 초' % (a.platform, model, len(tests), len(fails), ' '.join(fails), time.time() - t0))
    if AVD_STARTED:
        with GpuLock(device_lock_name(), True):   # 다른 세션이 시험 중이면 끝날 때까지 기다렸다 끔
            stop_avd()
    return 1 if fails else 0


# ------------------------------------------------------------------ 돌연변이 결과(spec-23 TR, 사용자 2026-11-15 "제안대로")
# 실행기는 저장소에 넣지 않습니다(사용자 결정). 실행기가 낸 표를 `testrec.py mut <시험> <표>` 로 받아 시험마다 덮어씁니다.
#   들어오는 표(탭, 머리 줄): file  line  op  result  [killed_by]
#     result = killed · survived · timeout · build_fail
#   tests/results/mut/<이름>.<플랫폼>.tsv: 위 칸 + 넣을 때의 그 파일 blob · tree · commit · date, 머리에 total·killed·survived·timeout·build_fail·score
# 그 파일의 지금 blob 이 다르면 그 줄은 낡음(status 가 보임). select 는 돌연변이를 다시 돌리지 않습니다. 시험 기록 머리의 mut= 는 요약.
MUT_RESULTS = ('killed', 'survived', 'timeout', 'build_fail')
MUT_COLS = ['file', 'line', 'op', 'result', 'killed_by', 'blob', 'tree', 'commit', 'date']


def mut_path(test, platform=PLATFORM):
    return os.path.join(RESULTS, 'mut', '%s.%s.tsv' % (test.name, platform))


def mut_summary(test, platform=PLATFORM):
    """기록 머리의 mut= 칸: '잡음/전체' 와 낡은 줄 수. 표가 없으면 '-'."""
    rec = read_tsv(mut_path(test, platform))
    if not rec:
        return '-'
    rows = rec[2]
    cur = blobs(sorted({r['file'] for r in rows}))
    stale = sum(1 for r in rows if cur.get(r['file']) != r.get('blob'))
    killed = sum(1 for r in rows if r.get('result') == 'killed')
    return '%d/%d%s' % (killed, len(rows), (',stale %d' % stale) if stale else '')


def cmd_mut(a):
    t = find_test(a.test)
    text = open(a.table, encoding='utf-8').read()
    head_in, cols, rows = parse_tsv(text)
    need = ['file', 'line', 'op', 'result']
    if not cols or any(c not in cols for c in need):
        raise RuntimeError('표 머리에 %s 가 있어야 함' % ', '.join(need))
    bad = [r for r in rows if r.get('result') not in MUT_RESULTS]
    if bad:
        raise RuntimeError('result 는 %s 중 하나: %s' % ('·'.join(MUT_RESULTS), bad[0]))
    snap = Snapshot()
    try:
        bl = blobs(sorted({r['file'] for r in rows}), write=True)
        missing = sorted({r['file'] for r in rows} - set(bl))
        if missing:
            raise RuntimeError('저장소에 없는 파일: %s' % ', '.join(missing[:3]))
        out = []
        for r in rows:
            out.append({'file': r['file'], 'line': r['line'], 'op': r['op'], 'result': r['result'], 'killed_by': r.get('killed_by') or '-',
                        'blob': bl[r['file']], 'tree': snap.tree[:12], 'commit': snap.commit[:12] + ('+' if snap.dirty else ''),
                        'date': datetime.date.today().isoformat()})
        n = {k: sum(1 for r in out if r['result'] == k) for k in MUT_RESULTS}
        head = {'testrec_mut': '1', 'test': t.key, 'platform': a.platform, 'total': len(out), 'killed': n['killed'], 'survived': n['survived'],
                'timeout': n['timeout'], 'build_fail': n['build_fail'],
                'score': '%.2f' % (n['killed'] / max(1, len(out) - n['build_fail'])), 'tree': snap.tree, 'commit': snap.commit,
                'date': datetime.datetime.now().isoformat(timespec='seconds')}
        write_tsv(mut_path(t, a.platform), head, MUT_COLS, out)
    finally:
        snap.close()
    rec_path = t.record_path(a.platform)
    rec = read_tsv(rec_path)
    if rec:   # 시험 기록 머리의 요약만 고침(줄은 그대로)
        rec[0]['mut'] = mut_summary(t, a.platform)
        write_tsv(rec_path, rec[0], rec[1], rec[2])
    log('%s: 돌연변이 %d — 잡음 %d · 살아남음 %d · 시간 넘김 %d · 빌드 실패 %d → %s' % (t.key, len(out), n['killed'], n['survived'], n['timeout'],
                                                                     n['build_fail'], os.path.relpath(mut_path(t, a.platform), ROOT).replace('\\', '/')))
    for r in out:
        if r['result'] == 'survived':
            log('  살아남음 %s:%s %s' % (r['file'], r['line'], r['op']))
    return 0


def block_descs():
    """tests/gpu/yr_gputest_blocks.cpp 의 { "이름", "설명", 함수 } — 블록이 무엇을 검사하는지."""
    text = open(os.path.join(ROOT, 'tests', 'gpu', 'yr_gputest_blocks.cpp'), encoding='utf-8').read()
    return {m.group(1): m.group(2).replace('\\"', '"') for m in re.finditer(r'\{\s*"(\w+)",\s*"((?:[^"\\]|\\.)*)",\s*\w+\s*\}', text)}


def plan_record(t, platform):
    """지난 기록 한 줄: 커밋·날짜·결과(백엔드별 통과 줄 수)."""
    rec = read_tsv(t.record_path(platform))
    if not rec:
        return '지난 기록 없음'
    head, _, rows = rec
    per = {}
    for r in rows:
        b = r.get('backend', '-')
        ok, n = per.get(b, (0, 0))
        per[b] = (ok + (r.get('result') == 'pass'), n + 1)
    res = ' '.join('%s %d/%d' % (b, ok, n) if b != '-' else '%d/%d' % (ok, n) for b, (ok, n) in per.items())
    return '지난 기록 %s %s — %s' % (head.get('commit', '?')[:10], head.get('date', '?')[:10], res or '줄 없음')


def plan_compare(t, platform, backends):
    """그림을 무엇과 어떻게 대조하는지(run_gpu·run_web·run_android 와 같은 규칙)."""
    if platform == 'android':
        tol, allow = android_tol(t)
    else:
        tol, allow = t.tol, t.allow
    dtol = t.dtol if platform == 'win' else str(max(float(t.dtol), WEB_DEPTH_TOL))
    ref = 'vulkan' if platform == 'win' else 'win vulkan(같은 실행에서 찍음)'
    refset = [b for f in t.flags if f.startswith('ref=') for b in f[4:].split('+')]
    cmpd = [b for b in backends if not (platform == 'win' and b == 'vulkan') and not t.noref(b) and (not refset or b in refset)]
    nor = [b for b in backends if b not in cmpd and not (platform == 'win' and b == 'vulkan')]
    out = '두 번씩 돌려 그림 해시가 같은지(결정성)'
    if cmpd:
        out += ' + %s 를 %s 대비 yr_imgcmp(색 %s·깊이 %s·넘어도 되는 픽셀 %s)' % ('·'.join(cmpd), ref, tol, dtol, allow)
    if nor:
        out += ' + %s 는 대조 안 함(noref, 블록 자기 검사와 종료 코드)' % '·'.join(nor)
    bases = [b for b in t.bases if b.startswith('=')]
    if bases:
        out += ' + 그림이 바탕 %s 의 기록과 바이트로 같아야 함' % ','.join(b[1:] for b in bases)
    return out


def cmd_plan(a):
    """시험 계획 보고(사용자 2026-11-18 규칙: 시험 전에 ① 근거 ② 빌드 범위 ③ 동작을 보고하고 승인). 아무것도 짓거나 돌리지 않음."""
    plats = a.platform.split(',')
    for p in plats:
        if p not in ('win', 'web', 'android', 'avd'):
            raise RuntimeError('플랫폼은 win·web·android·avd: %s' % p)
    suite = pick(load_suite(), a)
    snap = Snapshot()
    try:
        idx = StructureIndex(SourceMaps())
        verdicts = {}
        for p in plats:
            tests = [t for t in (suite if p == 'win' else [t for t in suite if t.kind == 'gpu']) if p not in t.skip]
            if p == 'win':
                st = select_structure(tests, snap, idx)
                cv = select(tests, snap)
            else:
                st, cv = select_structure(tests, snap, idx, p), {}
            verdicts[p] = (tests, st, cv)
    finally:
        snap.close()
    descs = block_descs()
    log('testrec plan — 트리 %s, HEAD %s%s' % (snap.tree[:10], snap.commit[:10], ' (작업본 바뀜)' if snap.dirty else ''))
    chosen = {}
    for p in plats:
        tests, st, cv = verdicts[p]
        if a.names:
            pick_t = tests
        else:
            pick_t = [t for t in tests if st[t.key][0] or (p == 'win' and t.kind != 'tool' and t.key not in STOPS and t.key not in DEFERS and cv.get(t.key, (False,))[0])]
        chosen[p] = pick_t
        log('')
        log('[%s] 돌릴 시험 %d / %d%s' % (p, len(pick_t), len(tests), ' (이름으로 고름)' if a.names else ''))
        full = a.names or a.full or len(pick_t) <= 8   # 많으면 까닭별로 묶어 짧게(사용자는 원격 — 보고는 짧게)
        log('① 근거')
        groups = {}
        for t in ([] if full else pick_t):
            s, c = st[t.key], cv.get(t.key)
            why = ('구조: ' + re.sub(r' ← .*', '', s[1])) if s[0] else ('구조는 믿음, 커버리지 A: ' + re.sub(r':\d+-\d+.*', '', c[1]))
            ex = re.findall(r'[\w.-]+/\S+', why)
            g = groups.setdefault(re.sub(r'[\w.-]+/\S+', '…', why), [[], []])
            g[0].append(t.name if t.kind == 'gpu' else t.key)   # unit/journal·tool/journal 처럼 kind 로 가름(§2-9)
            g[1] += [e for e in ex if e not in g[1]]
        for why, (names, ex) in sorted(groups.items(), key=lambda x: -len(x[1][0])):
            log('  %s — %d: %s%s' % (why, len(names), ' '.join(names),
                                    ('  (파일: %s%s)' % (' '.join(ex[:3]), ' 외 %d' % (len(ex) - 3) if len(ex) > 3 else '')) if ex else ''))
        for t in (pick_t if full else []):
            s, c = st[t.key], cv.get(t.key)
            log('  %s' % t.key)
            log('    구조(STRUCTURE.txt): %s' % ((s[1] or '?') if s[0] else '믿음 — 닿는 노드 안 바뀜'))
            if c is not None and t.kind != 'tool':
                log('    커버리지 A(clang): %s' % ((c[1] or '?') if c[0] else '안 닿음'))
            nodes = idx.test_nodes(t.key)
            log('    붙은 노드: %s' % (' '.join(nodes) if nodes else '없음'))
            if t.bases:
                log('    바탕 시험: %s' % ', '.join('%s(%s)' % (b.lstrip('='), '돎' if any(x.name == b.lstrip('=') and x in pick_t for x in tests) else '믿음')
                                                for b in t.bases))
            log('    %s' % plan_record(t, p))
        stopped = [t.key for t in tests if t not in pick_t and t.key in STOPS]
        if stopped and not a.names:
            groups = {}
            for k in stopped:
                groups.setdefault(stop_text(STOPS[k]), []).append(k.split('/', 1)[1])
            for why, names in sorted(groups.items()):
                log('  멈춤 %d: %s — %s(자기 시험이 이 트리에서 통과할 때만, 아니면 돌림)' % (len(names), ' '.join(names), why))
        deferred = [t.key for t in tests if t not in pick_t and t.key in DEFERS]
        if deferred and not a.names:
            log('  유예 %d: %s — BUILD 만 바뀜(%s), 빌드 확인 %s(실패 아님, run --deferred 로 몰아 돌림)'
                % (len(deferred), ' '.join(k.split('/', 1)[1] for k in deferred),
                   ' '.join(sorted({f for k in deferred for f in DEFERS[k]})[:3]), ' '.join(sorted(BUILD_CHECK))))
        trusted = [t.key for t in tests if t not in pick_t and t.key not in STOPS and t.key not in DEFERS]
        if trusted and not a.names:
            log('  믿고 안 돌림 %d: %s' % (len(trusted), ' '.join(k.split('/', 1)[1] for k in trusted)))
        if not pick_t:
            if p == 'win' and BUILD_CHECK and not a.names:
                log('② 빌드 범위')
                log('  빌드 확인(유예 대신, build/windows-debug MSVC %s): %s' % (CONFIG, ' '.join(sorted(BUILD_CHECK))))
            continue
        bks = {'web': WEB_BACKENDS, 'android': ANDROID_BACKENDS, 'avd': ANDROID_BACKENDS}.get(p, BACKENDS)
        if p == 'win' and a.backends:
            bks = a.backends.split(',')
        log('② 빌드 범위')
        log('  호스트 도구(build/tools, Release): %s' % ' '.join(HOST_TOOLS))
        if p == 'win' and BUILD_CHECK:
            log('  빌드 확인(유예 대신, build/windows-debug MSVC %s): %s' % (CONFIG, ' '.join(sorted(BUILD_CHECK))))
        gpu = [t for t in pick_t if t.kind == 'gpu']
        if p == 'win':
            if gpu:
                narrow = sorted({b for t in gpu for b in (st[t.key][2] or bks)} & set(bks))
                log('  build/windows-debug(MSVC %s): %s' % (CONFIG, ' '.join('yerm_gputest_' + b for b in narrow)))
                if not a.no_cov:
                    log('  build/testrec-cov(clang 계측, 커버리지 A 새로): 같은 %d 대상' % len(narrow))
                log('  장 팩: tests/gpu/stages → build/testrec/stages.yrpack(yr_pack)')
            units = [t.name for t in pick_t if t.kind == 'unit']
            if units:
                log('  unit %d(tests/unit/<이름>/build.bat): %s' % (len(units), ' '.join(units)))
            for t in pick_t:
                if t.kind == 'tool':
                    _, tg, tb = TOOL_TESTS[t.name]
                    log('  tool %s: %s' % (t.name, ' '.join(x % b for x in tg for b in tb)))
        elif p == 'web':
            log('  build/web-debug(emscripten %s): %s + 기준용 build/windows-debug yerm_gputest_vulkan' % (CONFIG, ' '.join('yerm_gputest_' + b for b in bks)))
        else:
            log('  APK 둘(gradle -Pyrgputest, android/app/build-gputest): %s + 기준용 build/windows-debug yerm_gputest_vulkan' % ' '.join(bks))
            log('  기기: %s' % ('USB 실기기' if p == 'android' else 'AVD(없으면 창 없이 띄움, -gpu %s)' % AVD_GPU))
        log('③ 동작%s' % ('' if full else ' (블록 설명은 --full 또는 이름으로)'))
        cg = {}
        for t in ([] if full else pick_t):
            k = (plan_compare(t, p, st[t.key][2] or bks).replace('두 번씩 돌려 그림 해시가 같은지(결정성) + ', '')
                 if t.kind == 'gpu' else '%s: 짓고 돌려 종료 코드 0' % t.kind)
            cg.setdefault(k, []).append(t.name)
        for k, names in sorted(cg.items(), key=lambda x: -len(x[1])):
            log('  %s — %d: %s' % (k, len(names), ' '.join(names)))
        if not full and any(t.kind == 'gpu' for t in pick_t):
            log('  (gpu 모두: 두 번씩 돌려 그림 해시가 같은지 + 종료 코드 0 = 블록 자기 검사)')
        for t in (pick_t if full else []):
            if t.kind == 'gpu':
                tb = st[t.key][2] or bks
                log('  %s: 블록 %s %s %s 프레임%s, 백엔드 %s' % (t.key, t.block, t.size, t.frames,
                                                         (' env ' + ' '.join(t.env)) if t.env else '', '·'.join(tb)))
                if t.block in descs:
                    log('    블록이 검사하는 것: %s' % descs[t.block])
                log('    판정: 종료 코드 0(블록 자기 검사) + %s' % plan_compare(t, p, tb))
            elif t.kind == 'unit':
                log('  %s: tests/unit/%s 을 짓고 돌려 종료 코드 0' % (t.key, t.name))
            else:
                log('  %s: %s → 종료 코드 0' % (t.key, ' '.join(os.path.relpath(x, ROOT) if os.path.isabs(x) else x for x in TOOL_TESTS[t.name][0][1:])))
            if t.note and t.note != '-':
                log('    허용 차·플래그 까닭: %s' % t.note)
    return 3 if any(chosen.values()) else 0


def cmd_status(a):
    tests = [t for t in load_suite() if (not a.kind or t.kind == a.kind)]
    snap = Snapshot()
    try:
        v = select_both(tests, snap)
    finally:
        snap.close()
    for t in tests:
        rec = read_tsv(t.record_path())
        other = [p for p in ('android', 'web') if os.path.isfile(t.record_path(p))]
        if rec is None:
            state = '기록 없음'
        else:
            res = 'pass' if all(r.get('result') in OK_RESULTS for r in rec[2]) else 'FAIL'
            chg = sorted({r['baseline'] for r in rec[2] if r.get('baseline') not in (None, 'same', '-')})
            state = '%s %s %s%s' % (res, rec[0].get('date', '?')[:10], rec[0].get('commit', '?')[:10], (' ' + ','.join(chg)) if chg else '')
        run = v[t.key]
        ms = mut_summary(t)
        if ms != '-':
            state += ' mut ' + ms
        flags = ','.join(sorted(t.flags))
        log('%-22s %-40s %-6s %-14s %s' % (t.key, state, 'RUN' if run[0] else ('defer' if t.key in DEFERS else 'trust'),
                                           '남은 것:' + ','.join(sorted({'android', 'web'} - set(other))) if t.kind == 'gpu' else '', flags))
    if DEFERS:
        log('유예 %d — BUILD 만 바뀜(실패 아님, run --deferred 로 몰아 돌림), 빌드 확인 %s' % (len(DEFERS), ' '.join(sorted(BUILD_CHECK))))
    return 0


def main():
    if hasattr(sys.stdout, 'reconfigure'):
        sys.stdout.reconfigure(encoding='utf-8')   # 한국어 출력이 콘솔 코드 페이지에 깨지지 않게
    if os.name == 'nt':
        # 자식(cmake·ninja·cl)의 콘솔 출력을 UTF-8 로 — scripts/build.bat 의 chcp 65001 과 같게. 한국어 cl 의 /showIncludes 접두어는
        # 콘솔 코드 페이지마다 바이트가 달라, configure 와 build 의 코드 페이지가 어긋나면 ninja 가 헤더 의존을 하나도 못 잡음
        # (VSLANG=1033 은 VS 영어 언어 팩이 있을 때만 들음). 끝나면 원래 코드 페이지로 되돌림.
        import atexit
        import ctypes
        k32 = ctypes.windll.kernel32
        old_cp = k32.GetConsoleOutputCP()
        if old_cp and old_cp != 65001:
            k32.SetConsoleOutputCP(65001)
            atexit.register(k32.SetConsoleOutputCP, old_cp)
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest='cmd', required=True)
    r = sub.add_parser('run')
    r.add_argument('names', nargs='*')
    r.add_argument('--kind', choices=['gpu', 'unit', 'tool'])
    r.add_argument('--select', action='store_true', help='select 가 고른 것만')
    r.add_argument('--all', action='store_true', help='perf·manual 도')
    r.add_argument('--no-cov', action='store_true', help='A 를 새로 뽑지 않음(select 가 믿을 근거가 낡음)')
    r.add_argument('--backends')
    r.add_argument('--audit', action='store_true', help='감사: 구조가 믿던 시험까지 전부 돌려, 믿었는데 바뀐 것(놓침)과 넣을 needs 를 보고')
    r.add_argument('--platform', choices=['win', 'web', 'android', 'avd'], default='win',
                   help='web: gpu 시험을 webgl·webgpu 로(헤드리스 Edge), android: USB 기기의 vulkan·gles3 앱으로 — 둘 다 win vulkan 그림과 비교')
    r.add_argument('--no-trust', action='store_true', help='돌림/믿음 표를 쓰지 않음(이분 워크트리 안)')
    r.add_argument('--keep-contract', metavar='NODE[,NODE]', help='번짐 멈춤: 헤더 공개 선언이 바뀐 contract 노드를 사람이 "계약 유지"로 표시(spec-23 §2-7)')
    r.add_argument('--deferred', action='store_true', help='돌림/믿음 표에서 유예(deferred)인 시험을 돌림(--select 와 합침, spec-23 §2-8)')
    w = sub.add_parser('why', help='실패·changed 시험 하나의 원인 좁히기')
    w.add_argument('test')
    w.add_argument('--bisect', action='store_true', help='좋은 기록 커밋..HEAD 를 그 시험 하나로 이분(따로 워크트리)')
    w.add_argument('--limit', type=int, default=15, help='보일 노드 수(가까운 것부터)')
    w.add_argument('--keep', action='store_true', help='이분 워크트리를 남김(다음 이분의 빌드를 이어서)')
    s = sub.add_parser('select')
    s.add_argument('--kind', choices=['gpu', 'unit', 'tool'])
    s.add_argument('-v', '--verbose', action='store_true')
    s.add_argument('--platform', choices=['win', 'web', 'android', 'avd'], default='win')
    s.add_argument('--keep-contract', metavar='NODE[,NODE]', help='번짐 멈춤: 헤더 공개 선언이 바뀐 contract 노드를 사람이 "계약 유지"로 표시(spec-23 §2-7)')
    s.add_argument('--coverage-only', action='store_true', help='구조 없이 커버리지 A 만으로(감사 길만)')
    sg = sub.add_parser('structure', help='STRUCTURE.txt 의 빈틈·어긋남 보고')
    sg.add_argument('--staged', action='store_true', help='커밋에 올라간 파일만(pre-commit 훅)')
    mu = sub.add_parser('mut', help='돌연변이 실행기가 낸 표를 받아 tests/results/mut/<이름>.<플랫폼>.tsv 로(덮어씀)')
    mu.add_argument('test')
    mu.add_argument('table', help='탭 표: file line op result [killed_by], result = killed·survived·timeout·build_fail')
    mu.add_argument('--platform', choices=['win', 'web', 'android', 'avd'], default='win')
    pl = sub.add_parser('plan', help='시험 계획 보고: ① 근거(구조·커버리지 A·바탕·지난 기록) ② 빌드 범위 ③ 동작 — 짓거나 돌리지 않음')
    pl.add_argument('names', nargs='*', help='이 시험들만(없으면 select 가 고른 것)')
    pl.add_argument('--kind', choices=['gpu', 'unit', 'tool'])
    pl.add_argument('--all', action='store_true', help='perf·manual 도')
    pl.add_argument('--platform', default='win', help='쉼표 목록: win,web,android,avd')
    pl.add_argument('--backends', help='win 백엔드 좁히기')
    pl.add_argument('--no-cov', action='store_true', help='커버리지 빌드를 빼는 실행의 계획')
    pl.add_argument('--full', action='store_true', help='시험이 많아도 시험마다 자세히(블록 설명·붙은 노드·지난 기록)')
    pl.add_argument('--keep-contract', metavar='NODE[,NODE]', help='번짐 멈춤: 헤더 공개 선언이 바뀐 contract 노드를 사람이 "계약 유지"로 표시(spec-23 §2-7)')
    st = sub.add_parser('status')
    st.add_argument('--kind', choices=['gpu', 'unit', 'tool'])
    a = ap.parse_args()
    KEEP_CONTRACT.update(x for x in (getattr(a, 'keep_contract', None) or '').split(',') if x)
    try:
        return {'run': cmd_run, 'select': cmd_select, 'status': cmd_status, 'why': cmd_why, 'mut': cmd_mut, 'structure': cmd_structure, 'plan': cmd_plan}[a.cmd](a)
    except RuntimeError as e:
        log('[testrec] %s' % e)
        return 2


if __name__ == '__main__':
    sys.exit(main())
