"""견본 이펙트(spec-68 FX)의 그림을 만듭니다. 만든 PNG 는 저장소에 두므로 빌드에는 이 스크립트가 필요 없습니다.

    python make_textures.py      (이 폴더에 씀)
"""
import math, os, struct, zlib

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


def soft(size):
    """가운데가 1 이고 가장자리에서 기울기까지 0 인 둥근 점(흰색, 알파만)."""
    def at(x, y):
        dx, dy = (x + 0.5) / (size * 0.5) - 1.0, (y + 0.5) / (size * 0.5) - 1.0
        k = max(1.0 - dx * dx - dy * dy, 0.0)
        return 255, 255, 255, int(k * k * 255.0 + 0.5)
    return at


png("basic.png", 64, 64, soft(64))


def noise(x, y, seed=0):
    """값 잡음(세 겹, 0~1)."""
    def corner(i, j, k):
        h = (i * 374761393 + j * 668265263 + (seed * 8 + k) * 2147483647) & 0xffffffff
        h = ((h ^ (h >> 13)) * 1274126177) & 0xffffffff
        return ((h ^ (h >> 16)) & 0xffff) / 65535.0
    total = 0.0
    for k in range(3):
        fx, fy = x * 2 ** k, y * 2 ** k
        i, j = math.floor(fx), math.floor(fy)
        fx, fy = fx - i, fy - j
        fx, fy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
        a = corner(i, j, k) * (1 - fx) + corner(i + 1, j, k) * fx
        b = corner(i, j + 1, k) * (1 - fx) + corner(i + 1, j + 1, k) * fx
        total += (a * (1 - fy) + b * fy) * (4, 2, 1)[k] / 7.0
    return total


def clamp(v):
    return min(max(v, 0.0), 1.0)


def byte(v):
    return int(clamp(v) * 255.0 + 0.5)


def direction(v):
    """-1~1 -> 바이트(128 이 0)."""
    return min(max(int(math.floor(v * 127.0 + 128.5)), 1), 255)


# 연기 플립북: 4x4 컷, 컷마다 64 텍셀. 컷 k 의 연기는 같은 무늬가 반지름 PUFF[k] 로 퍼지고 조금씩 돈 것이라, 다음 컷까지의 움직임을
# 식으로 압니다(puff_motion, 세기 PUFF_STRENGTH).
CELL, CUTS, PUFF_STRENGTH = 64, 16, 0.12
PUFF = [0.15 + 0.29 * (1.0 - (1.0 - k / 15.0) ** 2) for k in range(CUTS)] + [0.44]
TURN = 0.05


def puff_place(x, y):
    k = (y // CELL) * 4 + x // CELL
    return k, (x % CELL + 0.5) / CELL - 0.5, (y % CELL + 0.5) / CELL - 0.5


def puff(x, y):
    k, px, py = puff_place(x, y)
    c, s = math.cos(-TURN * k), math.sin(-TURN * k)
    qx, qy = (c * px - s * py) / PUFF[k], (s * px + c * py) / PUFF[k]
    r = math.hypot(qx, qy)
    n = noise(qx * 1.6 + 20, qy * 1.6 + 20)
    density = clamp((1.15 - r) * 2.2 + (n - 0.55) * 3.0) * clamp((0.5 - max(abs(px), abs(py))) * 12)
    light = clamp(0.45 + 0.5 * noise(qx * 2.4 + 50, qy * 2.4 + 50, 1) - 0.28 * qy)
    return byte(light), byte(light), byte(light), byte(density * (1.0 - (k / 16.0) ** 3))


def puff_motion(x, y):
    k, px, py = puff_place(x, y)
    m = PUFF[k + 1] / PUFF[k]
    c, s = math.cos(TURN) * m, math.sin(TURN) * m
    dx, dy = c * px - s * py - px, s * px + c * py - py
    return direction(dx / PUFF_STRENGTH), direction(dy / PUFF_STRENGTH), 0, 255


def aura(x, y):
    """고리 모양 기운: 안팎이 옅고, 각도 쪽으로 늘어난 무늬."""
    px, py = (x + 0.5) / 64 - 1.0, (y + 0.5) / 64 - 1.0
    r = math.hypot(px, py)
    n = noise(px * 4 + 30, py * 4 + 30, 2)
    band = clamp(1.0 - abs(r - 0.68) / 0.24)
    line = clamp(1.0 - abs(r - 0.68) / 0.035)
    a = clamp(band * band * clamp((n - 0.35) * 3.0) + 0.5 * line)
    return 255, 255, 255, byte(a)


def swirl(x, y):
    """시계 방향으로 도는 흐름(가운데는 느림)."""
    px, py = (x + 0.5) / 32 - 1.0, (y + 0.5) / 32 - 1.0
    r = max(math.hypot(px, py), 1.0)
    return direction(-py / r), direction(px / r), 0, 255


def card(x, y):
    """녹여 볼 둥근 네모 카드."""
    px, py = abs((x + 0.5) / 32 - 1.0), abs((y + 0.5) / 32 - 1.0)
    d = math.hypot(max(px - 0.4, 0), max(py - 0.62, 0)) - 0.25
    gem = abs(px) / 0.32 + abs(py) / 0.45
    rgb = (0.95, 0.85, 0.5) if gem < 1 else (0.75, 0.68, 0.55) if d > -0.08 else (0.16, 0.24, 0.42)
    return byte(rgb[0]), byte(rgb[1]), byte(rgb[2]), byte(0.5 - d * 32)


png("puff.png", 256, 256, puff)
png("puff_motion.png", 256, 256, puff_motion)
png("aura.png", 128, 128, aura)
png("swirl.png", 64, 64, swirl)
png("card.png", 64, 64, card)


def star(x, y):
    """왼쪽 64: 맞은 자리의 네 갈래 별. 오른쪽 64: 가로로 긴 불똥(머리가 오른쪽)."""
    px, py = (x % 64 + 0.5) / 32 - 1.0, (y + 0.5) / 32 - 1.0
    if x < 64:
        r = math.hypot(px, py)
        spike = 0.055 / (abs(px) * abs(py) * 8 + 0.05) * clamp(1.0 - r) ** 1.2
        return 255, 255, 255, byte(spike + clamp(1.0 - r * 2.2) ** 2)
    along = (px + 1.0) / 2
    width = 0.32 * math.sqrt(clamp(along)) * math.sqrt(clamp((1.0 - along) * 5))
    return 255, 255, 255, byte(clamp((width - abs(py)) * 10) * along)


def capsule(px, py, ax, ay, bx, by, r):
    dx, dy = bx - ax, by - ay
    t = clamp(((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy))
    return math.hypot(px - ax - t * dx, py - ay - t * dy) - r


def runner(x, y):
    """오른쪽으로 달리는 사람 여섯 컷(48x64)."""
    k, px, py = x // 48, x % 48 + 0.5, y + 0.5
    phase = k / 6.0 * 2 * math.pi
    hx, hy = 22.0, 38.0 - 2.0 * abs(math.sin(phase))

    def limb(ox, oy, a, bend, l1, l2):
        mx, my = ox + math.sin(a) * l1, oy + math.cos(a) * l1
        return (ox, oy, mx, my), (mx, my, mx + math.sin(a + bend) * l2, my + math.cos(a + bend) * l2)

    out = [0.0, 0.0, 0.0, 0.0]

    def paint(d, rgb):
        a = clamp(0.5 - d)
        for i in range(3):
            out[i] = out[i] * (1 - a) + rgb[i] * a
        out[3] = out[3] * (1 - a) + a

    for back in (1, 0):
        p = phase + math.pi * back
        dark = 0.62 if back else 1.0
        for a, b, c, d in limb(hx, hy, 0.85 * math.sin(p), -0.5 - 0.6 * (1 + math.cos(p)) / 2 * 1.6, 11, 11):
            paint(capsule(px, py, a, b, c, d, 3.2), (0.25 * dark, 0.3 * dark, 0.55 * dark))
        if not back:
            paint(capsule(px, py, hx, hy, hx + 4, hy - 15, 5.2), (0.9, 0.35, 0.3))
        for a, b, c, d in limb(hx + 4, hy - 16, -0.95 * math.sin(p), 1.3, 8, 8):
            paint(capsule(px, py, a, b, c, d, 2.5), (0.95 * dark, 0.72 * dark, 0.55 * dark))
    paint(math.hypot(px - hx - 7, py - hy + 25) - 6.5, (0.98, 0.78, 0.6))
    paint(max(math.hypot(px - hx - 6, py - hy + 26) - 7.4, py - hy + 26), (0.35, 0.2, 0.15))
    a = max(out[3], 1e-6)
    return byte(out[0] / a), byte(out[1] / a), byte(out[2] / a), byte(out[3])


png("star.png", 128, 64, star)
png("runner.png", 288, 64, runner)


def strip(x, y):
    """띠 두 컷(128x64, 왼쪽이 꼬리). 위: 가운데가 밝은 빛줄기. 아래: 위 끝(칼끝)이 날카롭고 아래로 결이 풀리는 칼자국."""
    u = (x + 0.5) / 128
    if y < 64:
        d = abs((y + 0.5) / 32 - 1.0)
        d = min(d / math.sqrt(clamp((1.0 - u) * 5) + 1e-4), 9.0)   # 머리 쪽을 둥글게
        core = math.exp(-(d * 5) ** 2)
        glow = clamp(1.0 - d) ** 2 * (0.35 + 0.3 * noise(u * 5, d * 4, 3))
        return 255, 255, 255, byte((core + glow) * u ** 0.6)
    v = (y - 64 + 0.5) / 64
    edge = clamp(v / 0.05) * math.exp(-(max(v - 0.06, 0.0) * 9) ** 1.2)
    streaks = clamp(1.0 - v) ** 1.6 * (0.2 + 0.75 * noise(u * 3, v * 14, 5))
    return 255, 255, 255, byte((edge + streaks * clamp(v / 0.05)) * clamp(u * 1.6) ** 1.3)


png("strip.png", 128, 128, strip)


def tiled(x, y, w, h, seed):
    """0~1 에서 이음매 없이 되풀이되는 값 잡음(칸 w x h 에서 시작해 세 겹)."""
    def corner(i, j, k):
        v = ((i % (w << k)) * 374761393 + (j % (h << k)) * 668265263 + (seed * 8 + k) * 2147483647) & 0xffffffff
        v = ((v ^ (v >> 13)) * 1274126177) & 0xffffffff
        return ((v ^ (v >> 16)) & 0xffff) / 65535.0
    total = 0.0
    for k in range(3):
        fx, fy = x * (w << k), y * (h << k)
        i, j = math.floor(fx), math.floor(fy)
        fx, fy = fx - i, fy - j
        fx, fy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
        a = corner(i, j, k) * (1 - fx) + corner(i + 1, j, k) * fx
        b = corner(i, j + 1, k) * (1 - fx) + corner(i + 1, j + 1, k) * fx
        total += (a * (1 - fy) + b * fy) * (4, 2, 1)[k] / 7.0
    return total


def energy(x, y):
    """가로로 긴 결. 밝기만 쓰고 알파는 1."""
    n = tiled((x + 0.5) / 128, (y + 0.5) / 128, 2, 7, 11)
    v = byte(0.12 + 1.5 * clamp((n - 0.3) * 1.9) ** 1.5)
    return v, v, v, 255


def wave(x, y):
    """왼쪽 128: 오른쪽이 볼록한 초승달(앞날이 가장 진함). 오른쪽 128: 뒤따르는 기운(머리가 오른쪽)."""
    v = (y + 0.5) / 96 - 1.0
    if x < 128:
        u = (x + 0.5) / 64 - 1.0
        front = 0.92 - 2.3 * (1.0 - math.sqrt(max(1.0 - v * v * 0.92, 0.0)))   # 앞날의 u
        thick = 0.8 * clamp(1.0 - v * v) ** 0.7 + 1e-3
        d = (front - u) / thick
        return 255, 255, 255, byte(clamp((front - u) * 24) * clamp(1.0 - d) ** 1.3 * clamp((1.0 - abs(v)) * 8))
    u = (x - 128 + 0.5) / 128
    return 255, 255, 255, byte(clamp(1.0 - v * v) ** 1.5 * u ** 1.5 * clamp((1.0 - u) * 9 - v * v * 1.6))


png("energy.png", 128, 128, energy)
png("wave.png", 256, 192, wave)


def beam(x, y):
    """빔: 가운데 줄이 밝고 두 끝이 옅어짐."""
    u, v = (x + 0.5) / 128, (y + 0.5) / 16 - 1.0
    ends = clamp(min(u, 1.0 - u) * 24)
    return 255, 255, 255, byte((0.75 * math.exp(-(v * 3.2) ** 2) + 0.5 * clamp(1.0 - v * v) ** 2) * ends)


png("beam.png", 128, 32, beam)
