"""mesh 블록(tests/gpu/block_mesh.cpp)의 glTF 표본을 만듭니다. 만든 파일은 저장소에 두므로 빌드에는 이 스크립트가 필요 없습니다.

    python make_mesh_sample.py      (이 폴더에 mesh_sample.gltf·quadrant.png·gradient.png·bumps.png 를 씀)

glTF 좌표(오른손, Y 위, 앞 = +Z)로 짓습니다. 앞에서(+Z 쪽에서 −Z 로) 보면:
  board     2×2 판(z 0, 앞 +Z), 기본색 텍스처 quadrant.png — 왼쪽 위 빨강·오른쪽 위 초록·왼쪽 아래 파랑·오른쪽 아래 흰색(uv (0,0) = 그림 왼쪽 위)
  plate     3.2×3.2 판(z −0.5, 앞 −Z — 앞에서 보면 뒷면이라 버려짐), 노랑 방출. 감김이 뒤집히면 board 대신 이것이 보임
  markers   부모 노드: Z 축 +90° 회전·배율 2. 자식 markerX(지역 (0.8,0,0), 빨강 방출 상자)·markerY(지역 (0,0.8,0), 초록 방출 상자)
            → 월드 빨강 (0, 1.6, 0)(위), 초록 (−1.6, 0, 0)(왼쪽). (1.6, 0, 0)(오른쪽)에는 아무것도 없음
  twosided  0.6×0.6 판((0, −1.6, 0), 앞 −Z), 자홍 방출, doubleSided — 양면이 아니면 버려짐
  sphere    반지름 0.5 구((−1.6, −1.6, 0), Y 축 90° 회전), 기본색 gradient.png + 법선 bumps.png(접선 없음 → 도구가 MikkTSpace)
그림·자료는 모두 이 스크립트가 지은 것입니다.
"""
import base64, json, math, os, struct, zlib

HERE = os.path.dirname(os.path.abspath(__file__))


def png(name, w, h, fn):
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        for x in range(w):
            raw += bytes(fn(x, y))

    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)

    data = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b""))
    open(os.path.join(HERE, name), "wb").write(data)


def quadrant(x, y):
    if y < 32:
        return (220, 40, 40, 255) if x < 32 else (40, 200, 60, 255)
    return (50, 70, 220, 255) if x < 32 else (230, 230, 230, 255)


def gradient(x, y):
    return (60 + x * 3, 90 + y * 2, 200 - x - y, 255)


def bumps(x, y):
    # 높이 h = sin·sin 의 기울기 → 접선 공간 법선(glTF: +Y 가 그림 위쪽 = v 감소 방향)
    k = 2 * math.pi * 4 / 64
    dx = 0.6 * math.cos(k * x) * math.sin(k * y)
    dy = 0.6 * math.sin(k * x) * math.cos(k * y)
    n = (-dx, dy, 1.0)
    l = math.sqrt(sum(c * c for c in n))
    return tuple(int(round((c / l * 0.5 + 0.5) * 255)) for c in n) + (255,)


png("quadrant.png", 64, 64, quadrant)
png("gradient.png", 64, 64, gradient)
png("bumps.png", 64, 64, bumps)


def sub(a, b): return [a[i] - b[i] for i in range(3)]
def add(a, b): return [a[i] + b[i] for i in range(3)]
def cross(a, b): return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
def dot(a, b): return sum(a[i] * b[i] for i in range(3))


def quads(faces):
    """faces: (중심, u, v) 목록. 법선 = u × v(오른손), 그 쪽에서 보아 반시계(glTF 앞면)."""
    pos, nrm, uv, idx = [], [], [], []
    for c, u, v in faces:
        n = cross(u, v)
        l = math.sqrt(dot(n, n))
        n = [x / l for x in n]
        b = len(pos)
        corners = [sub(sub(c, u), v), sub(add(c, u), v), add(add(c, u), v), add(sub(c, u), v)]
        uvs = [(0, 1), (1, 1), (1, 0), (0, 0)]
        for k in range(4):
            pos.append(corners[k]); nrm.append(n); uv.append(uvs[k])
        idx += [b, b + 1, b + 2, b, b + 2, b + 3]
    return pos, nrm, uv, idx


def cube(h):
    X, Y, Z = [h, 0, 0], [0, h, 0], [0, 0, h]
    neg = lambda a: [-x for x in a]
    return quads([(X, Y, Z), (neg(X), Z, Y), (Y, Z, X), (neg(Y), X, Z), (Z, X, Y), (neg(Z), Y, X)])


def sphere(r, rows, cols):
    pos, nrm, uv, idx = [], [], [], []
    for i in range(rows + 1):
        t = math.pi * i / rows
        for j in range(cols + 1):
            p = 2 * math.pi * j / cols
            n = [math.sin(t) * math.cos(p), math.cos(t), -math.sin(t) * math.sin(p)]
            pos.append([r * c for c in n]); nrm.append(n); uv.append((j / cols, i / rows))
    for i in range(rows):
        for j in range(cols):
            a, b = i * (cols + 1) + j, i * (cols + 1) + j + 1
            c, d = a + cols + 1, b + cols + 1
            for tri in ((a, c, b), (b, c, d)):
                p0, p1, p2 = pos[tri[0]], pos[tri[1]], pos[tri[2]]
                g = cross(sub(p1, p0), sub(p2, p0))
                if dot(g, g) < 1e-12:
                    continue   # 극의 겹친 삼각형
                ctr = [(p0[k] + p1[k] + p2[k]) / 3 for k in range(3)]
                idx += list(tri) if dot(g, ctr) > 0 else [tri[0], tri[2], tri[1]]
    return pos, nrm, uv, idx


meshes_src = [
    ("board", quads([([0, 0, 0], [1, 0, 0], [0, 1, 0])]), 0),
    ("plate", quads([([0, 0, -0.5], [-1.6, 0, 0], [0, 1.6, 0])]), 1),
    ("red_cube", cube(0.075), 2),
    ("green_cube", cube(0.075), 3),
    ("twosided", quads([([0, 0, 0], [-0.3, 0, 0], [0, 0.3, 0])]), 4),
    ("sphere", sphere(0.5, 16, 24), 5),
]

blob = bytearray()
views, accessors, meshes = [], [], []


def put(data, target, comp, count, typ, mn=None, mx=None):
    while len(blob) % 4:
        blob.append(0)
    views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": len(data), "target": target})
    blob.extend(data)
    a = {"bufferView": len(views) - 1, "componentType": comp, "count": count, "type": typ}
    if mn is not None:
        a["min"], a["max"] = mn, mx
    accessors.append(a)
    return len(accessors) - 1


for name, (pos, nrm, uv, idx), mat in meshes_src:
    mn = [min(p[k] for p in pos) for k in range(3)]
    mx = [max(p[k] for p in pos) for k in range(3)]
    ap = put(b"".join(struct.pack("<3f", *p) for p in pos), 34962, 5126, len(pos), "VEC3", mn, mx)
    an = put(b"".join(struct.pack("<3f", *n) for n in nrm), 34962, 5126, len(nrm), "VEC3")
    au = put(b"".join(struct.pack("<2f", *t) for t in uv), 34962, 5126, len(uv), "VEC2")
    ai = put(b"".join(struct.pack("<H", i) for i in idx), 34963, 5123, len(idx), "SCALAR")
    meshes.append({"name": name, "primitives": [{"attributes": {"POSITION": ap, "NORMAL": an, "TEXCOORD_0": au}, "indices": ai, "material": mat}]})


def emissive(name, rgb, two=False):
    m = {"name": name, "pbrMetallicRoughness": {"baseColorFactor": [0.02, 0.02, 0.02, 1], "metallicFactor": 0, "roughnessFactor": 1},
         "emissiveFactor": rgb}
    if two:
        m["doubleSided"] = True
    return m


s45 = math.sqrt(0.5)
gltf = {
    "asset": {"version": "2.0", "generator": "yermplus tests/gpu/models/make_mesh_sample.py"},
    "scene": 0,
    "scenes": [{"nodes": [0]}],
    "nodes": [
        {"name": "root", "children": [1, 2, 3, 4, 5]},
        {"name": "board", "mesh": 0},
        {"name": "plate", "mesh": 1},
        {"name": "markers", "rotation": [0, 0, s45, s45], "scale": [2, 2, 2], "children": [6, 7]},
        {"name": "twosided", "mesh": 4, "translation": [0, -1.6, 0]},
        {"name": "sphere", "mesh": 5, "translation": [-1.6, -1.6, 0], "rotation": [0, s45, 0, s45]},
        {"name": "markerX", "mesh": 2, "translation": [0.8, 0, 0]},
        {"name": "markerY", "mesh": 3, "translation": [0, 0.8, 0]},
    ],
    "meshes": meshes,
    "materials": [
        {"name": "quadrants", "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}, "metallicFactor": 0, "roughnessFactor": 0.9}},
        emissive("plate", [1, 1, 0]),
        emissive("red", [1, 0.05, 0.05]),
        emissive("green", [0.05, 1, 0.05]),
        emissive("magenta", [1, 0.05, 1], True),
        {"name": "bumpy", "pbrMetallicRoughness": {"baseColorTexture": {"index": 1}, "metallicFactor": 0.2, "roughnessFactor": 0.5},
         "normalTexture": {"index": 2, "scale": 1.0}},
    ],
    "textures": [{"source": 0, "sampler": 0}, {"source": 1, "sampler": 0}, {"source": 2, "sampler": 0}],
    "images": [{"uri": "quadrant.png"}, {"uri": "gradient.png"}, {"uri": "bumps.png"}],
    "samplers": [{"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 10497}],
    "accessors": accessors,
    "bufferViews": views,
    "buffers": [{"byteLength": len(blob), "uri": "data:application/octet-stream;base64," + base64.b64encode(bytes(blob)).decode()}],
}
with open(os.path.join(HERE, "mesh_sample.gltf"), "w", encoding="utf-8", newline="\n") as f:
    json.dump(gltf, f, indent=1)
    f.write("\n")
