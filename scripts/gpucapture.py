#!/usr/bin/env python3
"""프레임 캡처(spec-65 FC)를 봅니다.

  python scripts/gpucapture.py <캡처>.json [-o <파일>.html] [--open]
  python scripts/gpucapture.py <캡처>.json --extract <폴더>
  python scripts/gpucapture.py <캡처 A>.json --compare <캡처 B>.json [-o <파일>.html] [--open]

기본      <캡처>.html 을 씁니다. 목록과 내용이 다 든 한 장이라 그 파일만 옮겨도 열립니다(서버·인터넷 없음, 틀은 gpucapture.html).
          노드 → 명령·내용, 그림은 채널·범위·픽셀 값, 버퍼는 형과 줄 너비를 골라 봅니다.
--extract 내용을 파일로 뽑습니다. 8 비트 그림은 PNG, 나머지는 원시 바이트(이름에 포맷·크기).
--compare 두 캡처의 다른 곳을 글로 요약하고 <A>-vs-<B>.html 을 A 옆에 씁니다. 노드는 종류·이름, 명령은 차례, 자원은 이름(없으면 종류·크기)으로 짝지으므로
          번호가 밀려도 같은 것은 같게 봅니다. 대신 이름 없는 자원은 처음 짝지은 상대가 뒤에서 바뀌면 다르다고 합니다. "unstable" 칸은 보지 않습니다.
종료 코드: 0 만듦(--compare 는 두 캡처가 같음), 1 --compare 에서 다른 곳이 있음, 2 읽지 못함.
"""
import argparse
import base64
import difflib
import json
import math
import os
import re
import struct
import sys
import webbrowser
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
FORMATS = (1, 2)   # 읽을 줄 아는 캡처 꼴(yr_gpucapture.cpp 의 FORMAT)
PNG_CHANNELS = {'RGBA8_UNORM': 4, 'RGBA8_SRGB': 4, 'BGRA8_UNORM': 4, 'BGRA8_SRGB': 4, 'R8_UNORM': 1, 'RG8_UNORM': 2}

# 포맷 → (채널 수, struct 글자)
PIXELS = {'RGBA8_UNORM': (4, 'B'), 'RGBA8_SRGB': (4, 'B'), 'BGRA8_UNORM': (4, 'B'), 'BGRA8_SRGB': (4, 'B'), 'R8_UNORM': (1, 'B'), 'RG8_UNORM': (2, 'B'),
          'RGBA16_FLOAT': (4, 'e'), 'RG16_FLOAT': (2, 'e'), 'R32_FLOAT': (1, 'f'), 'D32_FLOAT': (1, 'f'), 'R32_UINT': (1, 'I'), 'R32_SINT': (1, 'i'), 'RG32_UINT': (2, 'I'), 'RGBA32_UINT': (4, 'I')}
# 값이 자원 번호인 인자(백엔드의 resourceArg·resourcesArg 이름). 화면 틀도 이 표를 받음
REFS = ['accelerationStructures', 'args', 'buffer', 'colors', 'computeShader', 'count', 'depth', 'dynamicStorageBuffers', 'dynamicUniformBuffers', 'fragmentShader',
        'inputChain', 'instances', 'mesh', 'pass', 'pipeline', 'resource', 'samplers', 'set', 'shader', 'source', 'storageBuffers', 'storageTextures', 'structure',
        'table', 'target', 'texture', 'textures', 'uniformBuffers', 'vertexShader']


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


def is_reference(op, k):
    """같은 이름이 수로도 쓰이는 것: 세트 만들기의 set(번호), 그리기의 count, 텍스처 만들기의 depth."""
    return op != 'create' if k == 'set' else 'ndirect' in op if k == 'count' else op == 'targets' if k == 'depth' else k in REFS


def pairs_of(a, b):
    """두 줄의 짝: (자리, 자리) 또는 한쪽이 None. 같은 것끼리 먼저, 그 사이의 다른 것은 넣고 빠진 것."""
    head = 0
    while head < len(a) and head < len(b) and a[head] == b[head]:
        head += 1
    tail = 0
    while tail < len(a) - head and tail < len(b) - head and a[-1 - tail] == b[-1 - tail]:
        tail += 1
    out = [(i, i) for i in range(head)]
    x, y = a[head:len(a) - tail], b[head:len(b) - tail]
    for tag, i1, i2, j1, j2 in difflib.SequenceMatcher(None, x, y, autojunk=len(y) > 4000).get_opcodes():
        if tag == 'equal':
            out += [(head + i1 + k, head + j1 + k) for k in range(i2 - i1)]
        else:
            out += [(head + i, None) for i in range(i1, i2)] + [(None, head + j) for j in range(j1, j2)]
    return out + [(len(a) - tail + k, len(b) - tail + k) for k in range(tail)]


def pairs_twice(a, b, loose_a, loose_b):
    """a·b 로 짝짓고, 짝 없는 것이 이어진 구간만 느슨한 열쇠로 다시(값만 바뀐 것을 넣고 빠진 것으로 보지 않게)."""
    whole, out, k = pairs_of(a, b), [], 0
    while k < len(whole):
        if None not in whole[k]:
            out.append(whole[k])
            k += 1
            continue
        end = k
        while end < len(whole) and None in whole[end]:
            end += 1
        i = [p for p, _ in whole[k:end] if p is not None]
        j = [q for _, q in whole[k:end] if q is not None]
        out += [(None if p is None else i[p], None if q is None else j[q]) for p, q in pairs_of([loose_a[n] for n in i], [loose_b[n] for n in j])]
        k = end
    return out


def number(v):
    return f'{v:.7g}' if isinstance(v, float) else str(v)


def bytes_difference(a, b):
    """다른 4 바이트 칸 수와 처음 다른 칸의 자리."""
    if len(a) != len(b):
        return f'크기 {len(a)} → {len(b)}'
    count, first = 0, None
    for page_at in range(0, len(a), 4096):
        x, y = a[page_at:page_at + 4096], b[page_at:page_at + 4096]
        if x == y:
            continue
        for i in range(0, len(x), 4):
            if x[i:i + 4] != y[i:i + 4]:
                count += 1
                first = page_at + i if first is None else first
    x, y = a[first:first + 4], b[first:first + 4]
    text = f'다른 칸 {count}, 처음 +{first}: {x.hex()} → {y.hex()}'
    if len(x) == 4:
        text += f' (float {number(struct.unpack("<f", x)[0])} → {number(struct.unpack("<f", y)[0])})'
    return text


def image_difference(c, a, b):
    """다른 픽셀 수·가장 큰 차이·처음 다른 자리."""
    channels, letter = PIXELS[c['format']]
    size = struct.calcsize(letter) * channels
    width, stride = c['width'], c['width'] * size
    unpack = struct.Struct('<' + letter * channels).unpack
    count, most, first, broken = 0, 0, None, 0
    for y in range(c['height']):
        p, q = a[y * stride:(y + 1) * stride], b[y * stride:(y + 1) * stride]
        if p == q:
            continue
        for x in range(width):
            u, v = p[x * size:(x + 1) * size], q[x * size:(x + 1) * size]
            if u == v:
                continue
            count += 1
            first = first or (x, y)
            for m, n in zip(unpack(u), unpack(v)):
                if m == n:
                    continue
                if math.isfinite(m) and math.isfinite(n):
                    most = max(most, abs(m - n))
                else:
                    broken += 1
    text = f'다른 픽셀 {count}/{width * c["height"]}, 가장 큰 차이 {number(most)}' + ('/255' if letter == 'B' else '')
    return text + (f', 유한하지 않은 값이 다른 칸 {broken}' if broken else '') + f', 처음 {first}'


class Comparison:
    """두 캡처를 짝지어, 화면 틀이 읽는 한 캡처로 합침: 노드·명령·내용마다 "~"(same·changed·added·removed)."""

    def __init__(self, a, a_data, b, b_data):
        self.a, self.b, self.a_data, self.b_data = a, b, a_data, b_data
        self.lines, self.differences = {}, 0   # 같은 줄(여러 그리기가 묶은 같은 칸)은 한 번, 되풀이 수와 함께
        self.forward, self.backward = {}, {}   # 이름 없는 자원도 끝까지 같은 상대인지
        self.shift = len(a['resources'])

    def key(self, capture, i):
        if i is None or not 0 <= i < len(capture['resources']):
            return None
        s = capture['resources'][i]
        return (s['type'], s['name']) if s.get('name') else (s['type'],) + tuple(sorted((k, v) for k, v in s.items() if k not in ('id', 'type', 'name')))

    def value(self, capture, op, k, v):
        if not is_reference(op, k):
            return json.dumps(v)
        return tuple(self.key(capture, x) for x in v) if isinstance(v, list) else self.key(capture, v)

    def signature(self, capture, c):
        return tuple((k, self.value(capture, c['op'], k, v)) for k, v in sorted(c.items()))

    def same_partner(self, i, j):
        if i is None or j is None:
            return i is j
        if self.key(self.a, i) != self.key(self.b, j):
            return False
        return self.forward.setdefault(i, j) == j and self.backward.setdefault(j, i) == i

    def label(self, capture, i):
        if i is None:
            return '-'
        s = capture['resources'][i]
        return f'{s.get("name") or s["type"]}#{i}'

    def text(self, capture, op, k, v):
        if is_reference(op, k):
            return '[' + ', '.join(self.label(capture, x) for x in v) + ']' if isinstance(v, list) else self.label(capture, v)
        return '없음' if v is None else number(v) if isinstance(v, float) else str(v)

    def note(self, where, what):
        self.differences += 1
        line = f'{where}: {what}'
        self.lines[line] = self.lines.get(line, 0) + 1

    def moved(self, op, k, v):   # B 의 자원 번호를 합친 표의 것으로
        if not is_reference(op, k):
            return v
        return [None if x is None else x + self.shift for x in v] if isinstance(v, list) else None if v is None else v + self.shift

    def commands(self, where, x, y):
        first, second = x['commands'], y['commands']
        matched = pairs_twice([self.signature(self.a, c) for c in first], [self.signature(self.b, c) for c in second],
                              [c['op'] for c in first], [c['op'] for c in second])
        out, places = [], {}
        for i, j in matched:
            if j is None:
                out.append({**first[i], '~': 'removed'})
                self.note(where, f'명령 A{i} {first[i]["op"]} 가 B 에 없음')
                continue
            places[j] = len(out)
            c = second[j]
            if i is None:
                out.append({**{k: self.moved(c['op'], k, v) for k, v in c.items()}, '~': 'added'})
                self.note(where, f'명령 B{j} {c["op"]} 가 A 에 없음')
                continue
            changed = []
            for k in {**first[i], **c}:
                u, v = first[i].get(k), c.get(k)
                if is_reference(c['op'], k):
                    if isinstance(u, list) and isinstance(v, list):
                        same = len(u) == len(v) and all([self.same_partner(p, q) for p, q in zip(u, v)])
                    else:
                        same = not isinstance(u, list) and not isinstance(v, list) and (k in first[i]) == (k in c) and self.same_partner(u, v)
                else:
                    same = u == v
                if not same:
                    changed.append(k)
            if not changed:
                out.append({**first[i], '~': 'same'})
                continue
            out.append({**first[i], '~': 'changed', '~b': {k: self.moved(c['op'], k, c.get(k)) for k in changed}})
            for k in changed:
                u, v = first[i].get(k), c.get(k)
                if c['op'] == 'push' and isinstance(u, str) and isinstance(v, str) and k != 'op':
                    try:
                        what = bytes_difference(bytes.fromhex(u), bytes.fromhex(v))
                    except ValueError:
                        what = f'{u} → {v}'
                else:
                    what = f'{self.text(self.a, c["op"], k, u)} → {self.text(self.b, c["op"], k, v)}'
                self.note(where, f'명령 A{i}/B{j} {c["op"]} 의 {k} {what}')
        return out, {i: n for n, (i, _) in enumerate(matched) if i is not None}, places

    def content_name(self, capture, c):
        parts = [c['kind']] + [f'{k} {c[k]}' for k in ('slot', 'element', 'layer', 'mip') if c.get(k)]
        if 'resource' in c:
            parts.append(self.label(capture, c['resource']))
        return ' '.join(parts + ([c['name']] if c.get('name') else []))

    def contents(self, where, x, y, places_a, places_b):
        def keys(capture, node, places):
            out = []
            for c in node.get('contents', []):
                out.append((c['kind'], places.get(c.get('command')), c.get('slot'), c.get('element'), c.get('mip'), c.get('layer'), c.get('name'),
                            self.key(capture, c.get('resource'))))
            return out
        first, second = x.get('contents', []), y.get('contents', [])
        out = []
        for i, j in pairs_of(keys(self.a, x, places_a), keys(self.b, y, places_b)):
            if j is None or i is None:
                side, places, tag = (first[i], places_a, 'removed') if j is None else (second[j], places_b, 'added')
                c = {**side, '~': tag}
                self.note(where, f'내용 {self.content_name(self.a if j is None else self.b, side)} 가 {"B" if j is None else "A"} 에 없음')
                if i is None:
                    c['resource'] = c['resource'] + self.shift if 'resource' in c else None
                    if 'at' in c:
                        c['side'] = 1
                    if c['resource'] is None:
                        del c['resource']
                if 'command' in c:
                    c['command'] = places[c['command']]
                out.append(c)
                continue
            u, v = first[i], second[j]
            c = {**u, '~': 'same'}
            if 'command' in c:
                c['command'] = places_a[c['command']]
            what = None
            shape = [k for k in ('format', 'width', 'height', 'size', 'offset', 'missing') if u.get(k) != v.get(k)]
            if 'missing' in shape:
                what = f'{"못 담음(" + u["missing"] + ")" if "missing" in u else "담음"} → {"못 담음(" + v["missing"] + ")" if "missing" in v else "담음"}'
            elif shape:
                what = ', '.join(f'{k} {u.get(k, "없음")} → {v.get(k, "없음")}' for k in shape)
            elif 'at' in u:
                p, q = self.a_data[u['at']:u['at'] + u['size']], self.b_data[v['at']:v['at'] + v['size']]
                if p != q:
                    what = image_difference(u, p, q) if 'width' in u and u.get('format') in PIXELS else bytes_difference(p, q)
            if what:
                c['~'], c['~text'] = 'changed', what
                if 'at' in v:
                    c['~b'] = {k: v[k] for k in ('at', 'size', 'format', 'width', 'height') if k in v}
                self.note(where, f'내용 {self.content_name(self.a, u)}: {what}')
            out.append(c)
        return out

    def run(self):
        def exact(capture, n):   # 이름 없는 노드가 많으므로 타깃의 모양과 명령의 종류까지
            first = n['commands'][0] if n['commands'] else {}
            targets = tuple(self.value(capture, 'targets', k, first.get(k)) for k in ('colors', 'depth') if k in first) if first.get('op') == 'targets' else ()
            return n['kind'], n.get('name'), targets, tuple(c['op'] for c in n['commands']) if not n.get('name') else ()
        loose = [[(n['kind'], n.get('name'), len(n['commands']) and n['commands'][0]['op']) for n in x['nodes']] for x in (self.a, self.b)]
        nodes = []
        for i, j in pairs_twice([exact(self.a, n) for n in self.a['nodes']], [exact(self.b, n) for n in self.b['nodes']], *loose):
            x = self.a['nodes'][i] if i is not None else None
            y = self.b['nodes'][j] if j is not None else None
            one = x or y
            where = f'노드 {"A" + str(i) if x else ""}{"/" if x and y else ""}{"B" + str(j) if y else ""} {one.get("name") or one["kind"]}'
            node = {k: v for k, v in one.items() if k not in ('commands', 'contents')}
            if not x or not y:
                tag = 'removed' if x else 'added'
                self.note(where, f'{"B" if x else "A"} 에 없음(명령 {len(one["commands"])})')
                node['commands'] = [{**(c if x else {k: self.moved(c['op'], k, v) for k, v in c.items()}), '~': tag} for c in one['commands']]
                node['contents'] = [{**c, '~': tag, **({} if x else {'side': 1}), **({'resource': c['resource'] + (0 if x else self.shift)} if 'resource' in c else {})}
                                    for c in one.get('contents', [])]
                node['~'], node['~n'] = tag, len(node['commands'])
            else:
                before = self.differences
                for k in ('inFrame', 'sink', 'lowLevel', 'run'):
                    if x.get(k) != y.get(k):
                        self.note(where, f'{k} {x.get(k)} → {y.get(k)}')
                node['commands'], places_a, places_b = self.commands(where, x, y)
                node['contents'] = self.contents(where, x, y, places_a, places_b)
                node['~n'] = self.differences - before
                node['~'] = 'changed' if node['~n'] else 'same'
            if not node['contents']:
                del node['contents']
            nodes.append(node)
        merged = dict(self.a)
        merged['nodes'] = nodes
        merged['resources'] = self.a['resources'] + self.b['resources']
        merged['compare'] = {'backend': self.b['backend'], 'split': self.shift, 'differences': self.differences}
        return merged


def page(capture, data, out, other=b''):
    # 같은 자리를 가리키는 내용(같은 유니폼 칸)은 한 번만. 견주기면 B 의 것(side 1·"~b")은 other 에서
    blobs = {}
    for _, _, c in contents(capture):
        for one, side in ((c, c.get('side', 0)), (c.get('~b', {}), 1)):
            if 'at' in one:
                one['blob'] = blobs.setdefault((side, one['at'], one['size']), len(blobs))
    capture['refs'] = REFS
    with open(os.path.join(HERE, 'gpucapture.html'), encoding='utf-8') as f:
        template = f.read()
    head, rest = template.split('__DATA__')
    middle, tail = rest.split('__BLOBS__')
    with open(out, 'w', encoding='utf-8', newline='\n') as f:
        f.write(head + json.dumps(capture, ensure_ascii=False, separators=(',', ':')).replace('<', '\\u003c') + middle)
        for (side, at, size), n in blobs.items():
            f.write(f'<script type="text/plain" id="b{n}">' + base64.b64encode(zlib.compress((other if side else data)[at:at + size], 6)).decode() + '</script>\n')
        f.write(tail)
    print(f'{out}: 노드 {len(capture["nodes"])}, 내용 {sum(1 for _ in contents(capture))}, {os.path.getsize(out) / 1048576:.1f} MiB')


def main():
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding='utf-8')
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('capture')
    p.add_argument('-o', '--out')
    p.add_argument('--extract', metavar='FOLDER')
    p.add_argument('--compare', metavar='CAPTURE')
    p.add_argument('--open', action='store_true')
    a = p.parse_args()
    capture, data = load(a.capture)
    if a.extract:
        extract(capture, data, a.extract)
        return
    if a.compare:
        b, b_data = load(a.compare)
        name_a, name_b = (os.path.splitext(os.path.basename(x))[0] for x in (a.capture, a.compare))
        c = Comparison(capture, data, b, b_data)
        merged = c.run()
        limit = 60
        lines = [line + (f' (×{n})' if n > 1 else '') for line, n in c.lines.items()]
        print('\n'.join(lines[:limit]) + (f'\n… 외 {len(lines) - limit}줄' if len(lines) > limit else '') if lines else '같음')
        out = a.out or os.path.join(os.path.dirname(a.capture), f'{name_a}-vs-{name_b}.html')
        merged['title'] = f'{name_a} ↔ {name_b}'
        page(merged, data, out, b_data)
        print(f'다른 곳 {c.differences}')
        if a.open:
            webbrowser.open('file:///' + os.path.abspath(out).replace('\\', '/'))
        sys.exit(1 if c.differences else 0)
    out = a.out or os.path.splitext(a.capture)[0] + '.html'
    capture['title'] = os.path.basename(a.capture)
    page(capture, data, out)
    if a.open:
        webbrowser.open('file:///' + os.path.abspath(out).replace('\\', '/'))


if __name__ == '__main__':
    main()
