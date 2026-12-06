#!/usr/bin/env python3
"""웹 GPU 시험 서버(spec-04n G8d). scripts/gputest_web.bat·.sh 가 실행마다 한 번 띄웁니다.

    python gputest_server.py --root <빌드 bin 폴더> --page yerm_gputest_webgl.html --args "--block shadow --frames 6" --out <폴더>
                             [--port 8792] [--timeout 180] [--open]

- root 의 파일을 내줍니다(캐시 끔 — 다시 빌드한 js·wasm 이 옛것과 섞이지 않게).
- 틀이 보내는 POST /gputest/file/<이름> 을 out 에 쓰고, POST /gputest/exit?code=N(본문 = 요약 줄)을 받으면 끝냅니다.
- 시험 페이지 주소를 찍고, --open 이면 기본 브라우저로 엽니다. 탭이 가려지면 브라우저가 rAF 를 멈추므로 시험 동안 앞에 두십시오.
- 종료 코드: 틀이 보낸 N(0 성공·1 틀 실패·2 블록 검사 실패), 시간 넘김·서버 오류는 1.
"""
import argparse
import http.server
import os
import sys
import threading
import urllib.parse
import webbrowser


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--root', required=True)
    ap.add_argument('--page', required=True)
    ap.add_argument('--args', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--port', type=int, default=8792)
    ap.add_argument('--timeout', type=float, default=180.0)
    ap.add_argument('--open', action='store_true')
    a = ap.parse_args()

    root = os.path.abspath(a.root)
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    if not os.path.isfile(os.path.join(root, a.page)):
        print(f'[gputest_server] no page: {os.path.join(root, a.page)}')
        return 1
    state = {'code': None, 'files': 0}
    done = threading.Event()

    class Handler(http.server.SimpleHTTPRequestHandler):
        # 모듈 꼴(spec-46 WS)의 .mjs 는 JS MIME 이어야 브라우저가 모듈로 올립니다. Windows 는 레지스트리 값이 mimetypes 를 덮어
        # .mjs·.js 가 text/plain 으로 나갈 수 있어 못 박습니다.
        extensions_map = dict(http.server.SimpleHTTPRequestHandler.extensions_map,
                              **{'.mjs': 'text/javascript', '.js': 'text/javascript', '.wasm': 'application/wasm'})

        def __init__(self, *args, **kw):
            super().__init__(*args, directory=root, **kw)

        def end_headers(self):
            self.send_header('Cache-Control', 'no-store')
            super().end_headers()

        def log_message(self, fmt, *args):
            pass   # 요청마다 찍지 않음

        def do_POST(self):
            u = urllib.parse.urlparse(self.path)
            n = int(self.headers.get('Content-Length', '0'))
            body = self.rfile.read(n) if n > 0 else b''
            if u.path.startswith('/gputest/file/'):
                name = urllib.parse.unquote(u.path[len('/gputest/file/'):])
                if not name or name != os.path.basename(name) or name.startswith('.'):
                    self.send_response(400); self.end_headers(); return
                with open(os.path.join(out, name), 'wb') as f:
                    f.write(body)
                state['files'] += 1
                self.send_response(200); self.end_headers(); return
            if u.path == '/gputest/exit':
                q = urllib.parse.parse_qs(u.query)
                try:
                    state['code'] = int(q.get('code', ['1'])[0])
                except ValueError:
                    state['code'] = 1
                summary = body.decode('utf-8', 'replace').strip()
                if summary:
                    print(summary)
                self.send_response(200); self.end_headers()
                done.set()
                return
            self.send_response(404); self.end_headers()

    class Server(http.server.ThreadingHTTPServer):
        def handle_error(self, request, client_address):
            # 브라우저가 페이지를 떠나며 끊은 연결(내려받던 js·wasm)은 시험과 상관없으므로 조용히 넘깁니다.
            if isinstance(sys.exc_info()[1], (ConnectionAbortedError, ConnectionResetError, BrokenPipeError)):
                return
            super().handle_error(request, client_address)

    try:
        srv = Server(('127.0.0.1', a.port), Handler)
    except OSError as e:
        print(f'[gputest_server] cannot listen on 127.0.0.1:{a.port}: {e}')
        return 1
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    url = f'http://localhost:{a.port}/{a.page}?yr_args=' + urllib.parse.quote(a.args)
    print(f'[gputest_server] {url}')
    sys.stdout.flush()
    if a.open:
        webbrowser.open(url)
    ok = done.wait(a.timeout)
    srv.shutdown()
    if not ok:
        print(f'[gputest_server] timeout after {a.timeout:.0f}s ({state["files"]} files) - is the tab in front?')
        return 1
    return state['code']


if __name__ == '__main__':
    sys.exit(main())
