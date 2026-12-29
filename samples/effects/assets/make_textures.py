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
