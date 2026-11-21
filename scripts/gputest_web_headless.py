#!/usr/bin/env python3
"""웹 GPU 시험 한 번을 헤드리스 Edge 로(spec-23 TR). gputest_server.py 를 띄우고, 찍힌 주소를 헤드리스 Edge 로 엽니다.

    python gputest_web_headless.py --root <빌드 bin 폴더> --page yerm_gputest_webgl.html --args "--block shadow --frames 10" --out <폴더>
                                   [--port 8792] [--timeout 180] [--profile <폴더>] [--edge <msedge.exe>]

- 내장 브라우저·기본 브라우저 탭은 가려지거나 잠기면 rAF 가 멈춰 시험이 서지 않습니다. 헤드리스는 화면과 상관없이 돕니다.
- 프로필 폴더는 하나를 다시 씁니다(기본 build/testrec/edge_prof). 실행마다 새로 만들면 프로필이 쌓여 디스크가 찹니다.
- 끝나면 이 프로필로 띄운 msedge 만 죽입니다(사용자 Edge 는 건드리지 않음).
- 종료 코드: gputest_server.py 의 것(0 성공·1 틀 실패·2 블록 검사 실패, 시간 넘김·서버 오류 1).
"""
import argparse
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
EDGE = [r'C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe', r'C:\Program Files\Microsoft\Edge\Application\msedge.exe']


def kill_profile(profile, proc):
    if proc is not None and proc.poll() is None:
        subprocess.run(['taskkill', '/T', '/F', '/PID', str(proc.pid)], capture_output=True)
    # Edge 가 넘겨 띄운 자식이 남았으면: 명령줄에 이 프로필 폴더가 든 msedge 만
    name = os.path.basename(profile.rstrip('\\/'))
    ps = ("Get-CimInstance Win32_Process -Filter \"Name='msedge.exe'\" | Where-Object { $_.CommandLine -like '*%s*' } | "
          "ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }" % name)
    subprocess.run(['powershell', '-NoProfile', '-Command', ps], capture_output=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--root', required=True)
    ap.add_argument('--page', required=True)
    ap.add_argument('--args', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--port', type=int, default=8792)
    ap.add_argument('--timeout', type=float, default=180.0)
    ap.add_argument('--profile', default=os.path.join(ROOT, 'build', 'testrec', 'edge_prof'))
    ap.add_argument('--edge')
    a = ap.parse_args()
    edge = a.edge or next((e for e in EDGE if os.path.isfile(e)), None)
    if not edge:
        print('[gputest_web_headless] msedge.exe 를 찾지 못함(--edge)')
        return 1
    os.makedirs(a.profile, exist_ok=True)
    srv = subprocess.Popen([sys.executable, '-u', os.path.join(HERE, 'gputest_server.py'), '--root', a.root, '--page', a.page,
                            '--args', a.args, '--out', a.out, '--port', str(a.port), '--timeout', str(a.timeout)],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, encoding='utf-8', errors='replace')
    browser = None
    try:
        for line in srv.stdout:
            sys.stdout.write(line)
            sys.stdout.flush()
            if browser is None and line.startswith('[gputest_server] http'):
                url = line.split(' ', 1)[1].strip()
                # --disable-gpu-shader-disk-cache: 캐시를 읽는 실행에서만 webgl 그림이 1 ULP 달라짐(lighting_tm·lighting_cluster,
                # 드라이버 32.0.16.1088 부터, 웹 몰아 확인 2026-11-21) — 두 번 돌려 해시를 견주는 결정성 검사가 흔들리지 않게 끔
                browser = subprocess.Popen([edge, '--headless=new', '--enable-unsafe-webgpu', '--disable-gpu-shader-disk-cache',
                                            '--disable-background-timer-throttling',
                                            '--disable-renderer-backgrounding', '--disable-backgrounding-occluded-windows',
                                            '--no-first-run', '--no-default-browser-check', '--user-data-dir=' + a.profile, url],
                                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        return srv.wait()
    finally:
        if srv.poll() is None:
            srv.kill()
        kill_profile(a.profile, browser)


if __name__ == '__main__':
    sys.exit(main())
