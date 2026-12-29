"""견본 이펙트(spec-68 FX)의 그림을 만듭니다. 만든 PNG 는 저장소에 두므로 빌드에는 이 스크립트가 필요 없습니다.

    python make_textures.py      (이 폴더에 씀)
"""
import os, struct, zlib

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
