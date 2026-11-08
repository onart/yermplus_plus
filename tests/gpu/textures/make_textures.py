"""ktx2 블록(tests/gpu/block_ktx2.cpp)의 원본 그림을 만듭니다. 만든 PNG 는 저장소에 두므로 빌드에는 이 스크립트가 필요 없습니다.

    python make_textures.py      (이 폴더에 씀)

smooth*: 부드러운 기울기(손실 압축 UASTC·ETC1S 용), hash*: 텍셀마다 다른 값(압축 안 함 판이 정확히 같은지 보는 용).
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


def smooth(seed):
    return lambda x, y: ((x * 4 + seed * 40) & 255, (y * 4 + seed * 70) & 255, ((x + y) * 2 + seed * 25) & 255, 255 - ((x * 3) & 127))


def hashed(seed):
    return lambda x, y: ((x * 7 + y * 13 + seed * 31) & 255, (x ^ (y * 3) ^ seed) & 255, ((x >> 1) * 29 + y * 5 + seed) & 255, (200 + x + seed) & 255)


png("smooth64.png", 64, 64, smooth(0))
png("hash64.png", 64, 64, hashed(0))
for i in range(3):
    png("layer%d.png" % i, 32, 32, smooth(2 + i))
for i in range(6):
    png("face%d.png" % i, 16, 16, hashed(10 + i))
