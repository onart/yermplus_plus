#!/usr/bin/env python3
"""프레임 캡처(spec-65 FC)를 봅니다.

  python scripts/gpucapture.py <캡처>.json [-o <파일>.html] [--open]
  python scripts/gpucapture.py <캡처>.json --extract <폴더>

기본      <캡처>.html 을 씁니다. 목록과 내용이 다 든 한 장이라 그 파일만 옮겨도 열립니다(서버·인터넷 없음, 틀은 gpucapture.html).
          노드 → 명령·내용, 그림은 채널·범위·픽셀 값, 버퍼는 형과 줄 너비를 골라 봅니다.
--extract 내용을 파일로 뽑습니다. 8 비트 그림은 PNG, 나머지는 원시 바이트(이름에 포맷·크기).
종료 코드: 0 만듦, 2 읽지 못함.
"""
import argparse
import base64
import json
import os
import re
import struct
import sys
import webbrowser
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
FORMATS = (1, 2)   # 읽을 줄 아는 캡처 꼴(yr_gpucapture.cpp 의 FORMAT)
PNG_CHANNELS = {'RGBA8_UNORM': 4, 'RGBA8_SRGB': 4, 'BGRA8_UNORM': 4, 'BGRA8_SRGB': 4, 'R8_UNORM': 1, 'RG8_UNORM': 2}


def fail(text):
    print('gpucapture: ' + text, file=sys.stderr)
    sys.exit(2)


def load(path):
    try:
        with open(path, encoding='utf-8') as f:
            capture = json.load(f)
    except (OSError, ValueError) as e:
        fail(f'{path}: {e}')
    if not isinstance(capture, dict) or capture.get('format') not in FORMATS:
        fail(f'{path}: 모르는 꼴입니다(format {capture.get("format") if isinstance(capture, dict) else "없음"})')
    data = b''
    info = capture.get('data', {})
    if info.get('file'):
        name = os.path.join(os.path.dirname(os.path.abspath(path)), os.path.basename(info['file']))
        try:
            with open(name, 'rb') as f:
                data = f.read()
        except OSError as e:
            fail(f'{name}: {e}')
        if len(data) != info['bytes']:
            fail(f'{name}: 크기가 다릅니다({len(data)}, 목록은 {info["bytes"]}) - 다른 캡처의 것이거나 덜 써진 것')
    return capture, data


def contents(capture):
    for i, node in enumerate(capture['nodes']):
        for c in node.get('contents', []):
            yield i, node, c


def png(width, height, channels, rows):
    def chunk(kind, body):
        return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body))
    color = {1: 0, 3: 2, 4: 6}[channels]
    stride = width * channels
    raw = b''.join(b'\0' + rows[y * stride:(y + 1) * stride] for y in range(height))
    return b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, color, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw)) + chunk(b'IEND', b'')


def extract(capture, data, folder):
    os.makedirs(folder, exist_ok=True)
    resources = capture['resources']
    count = missing = 0
    for number, (i, node, c) in enumerate(contents(capture)):
        if 'at' not in c:
            missing += 1
            continue
        body = data[c['at']:c['at'] + c['size']]
        parts = [f'{number:04}', f'n{i:03}', node.get('name') or node['kind'], c['kind']]
        if 'resource' in c:
            parts.append(resources[c['resource']].get('name') or f'r{c["resource"]}')
        parts += [c['name']] if c.get('name') else []
        parts += [f'{k}{c[k]}' for k in ('slot', 'element', 'layer', 'mip') if c.get(k)]
        extension = 'bin'
        if 'width' in c:
            parts += [c['format'], f'{c["width"]}x{c["height"]}']
            channels = PNG_CHANNELS.get(c['format'])
            if channels:
                extension = 'png'
                if c['format'].startswith('BGRA'):
                    swapped = bytearray(body)
                    swapped[0::4], swapped[2::4] = body[2::4], body[0::4]
                    body = bytes(swapped)
                elif channels == 2:   # RG → RGB(파랑 0)
                    wide = bytearray(len(body) // 2 * 3)
                    wide[0::3], wide[1::3] = body[0::2], body[1::2]
                    body, channels = bytes(wide), 3
                body = png(c['width'], c['height'], channels, body)
        name = re.sub(r'[<>:"/\\|?*\x00-\x1f\s]+', '_', '-'.join(parts))[:180] + '.' + extension
        with open(os.path.join(folder, name), 'wb') as f:
            f.write(body)
        count += 1
    print(f'{folder}: 파일 {count}' + (f', 내용 없는 것 {missing}' if missing else ''))


def page(capture, data, out):
    # 같은 자리를 가리키는 내용(같은 유니폼 칸)은 한 번만
    blobs = {}
    for _, _, c in contents(capture):
        if 'at' in c:
            c['blob'] = blobs.setdefault((c['at'], c['size']), len(blobs))
    with open(os.path.join(HERE, 'gpucapture.html'), encoding='utf-8') as f:
        template = f.read()
    head, rest = template.split('__DATA__')
    middle, tail = rest.split('__BLOBS__')
    with open(out, 'w', encoding='utf-8', newline='\n') as f:
        f.write(head + json.dumps(capture, ensure_ascii=False, separators=(',', ':')).replace('<', '\\u003c') + middle)
        for (at, size), n in blobs.items():
            f.write(f'<script type="text/plain" id="b{n}">' + base64.b64encode(zlib.compress(data[at:at + size], 6)).decode() + '</script>\n')
        f.write(tail)
    print(f'{out}: 노드 {len(capture["nodes"])}, 내용 {sum(1 for _ in contents(capture))}, {os.path.getsize(out) / 1048576:.1f} MiB')


def main():
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding='utf-8')
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('capture')
    p.add_argument('-o', '--out')
    p.add_argument('--extract', metavar='FOLDER')
    p.add_argument('--open', action='store_true')
    a = p.parse_args()
    capture, data = load(a.capture)
    if a.extract:
        extract(capture, data, a.extract)
        return
    out = a.out or os.path.splitext(a.capture)[0] + '.html'
    capture['title'] = os.path.basename(a.capture)
    page(capture, data, out)
    if a.open:
        webbrowser.open('file:///' + os.path.abspath(out).replace('\\', '/'))


if __name__ == '__main__':
    main()
