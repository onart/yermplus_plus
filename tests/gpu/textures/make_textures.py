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


def ui_atlas(x, y):
    """ui 블록(tests/gpu/block_ui.cpp)의 아틀라스 64×32: panel(0 0 24 24, 9-slice 8) 조각마다 단색, icon(32 0 16 16) 왼쪽 반 자홍·오른쪽 반 청록."""
    if x < 24 and y < 24:
        col, row = x // 8, y // 8
        return [[(230, 40, 40, 255), (150, 150, 150, 255), (40, 200, 60, 255)],
                [(90, 90, 90, 255), (240, 240, 240, 255), (90, 90, 90, 255)],
                [(40, 80, 230, 255), (150, 150, 150, 255), (230, 210, 40, 255)]][row][col]
    if 32 <= x < 48 and y < 16:
        return (220, 40, 200, 255) if x < 40 else (40, 210, 220, 255)
    return (0, 0, 0, 0)


png("ui_atlas.png", 64, 32, ui_atlas)


def spriteanim_a(x, y):
    """spriteanim 블록(tests/gpu/block_spriteanim.cpp)의 시트 A 32×16: 텍셀마다 식으로 정해지는 색(블록이 같은 식으로 기대값을 셈)."""
    return ((x * 8 + 4) & 255, (y * 16 + 8) & 255, ((x * 5 + y * 3) * 9) & 255, 255)


def spriteanim_b(x, y):
    """spriteanim 블록의 시트 B 16×16."""
    return ((255 - x * 16) & 255, (y * 16) & 255, 128, 255)


png("spriteanim_a.png", 32, 16, spriteanim_a)
png("spriteanim_b.png", 16, 16, spriteanim_b)


def tilemap_atlas(x, y):
    """tileasset 블록(tests/gpu/block_tileasset.cpp)의 타일 아틀라스 52×40: 텍셀마다 식으로 정해지는 색(블록이 같은 식으로 기대값을 셈)."""
    return ((x * 13 + 11) & 255, (y * 7 + 29) & 255, ((x * 3 + y * 11) * 7) & 255, 255)


png("tilemap_atlas.png", 52, 40, tilemap_atlas)


# J2D-6(spec-53): 블록 장면을 장 파일로 옮기며 코드가 만들던 텍스처를 애셋으로(블록 코드의 것과 같은 바이트).
# scissor2d: 칸 하나짜리 타일셋의 흰 텍스처(코드판은 텍스처 없는 타일셋 — 기본 흰 텍스처).
png("j2d_white16.png", 16, 16, lambda x, y: (255, 255, 255, 255))
# sprite: 8x8 텍스처(block_sprite.cpp 의 texels).
png("j2d_sprite8.png", 8, 8, lambda x, y: ((x * 32 + 16) & 255, (y * 32 + 16) & 255, ((x * 5 + y * 3) * 9) & 255, 255))
# nineslice: 24x24 텍셀(block_nineslice.cpp 의 texel).
png("j2d_nineslice24.png", 24, 24, lambda x, y: ((x * 10 + 5) & 255, (y * 10 + 5) & 255, ((x * 7 + y * 13) * 5) & 255, 255))
# hl_lit: 알베도 4x4 회색 204, 기운 법선 4x4 (191, 128, 238), 높이 띠 32x4(R = round(255 x / 31)), 타일 아틀라스 32x16(왼 칸 빨강 · 오른 칸 초록).
png("j2d_lit_albedo.png", 4, 4, lambda x, y: (204, 204, 204, 255))
png("j2d_lit_tilt.png", 4, 4, lambda x, y: (191, 128, 238, 255))
png("j2d_lit_ramp.png", 32, 4, lambda x, y: (int(255 * x / 31 + 0.5), 0, 0, 255))
png("j2d_lit_atlas.png", 32, 16, lambda x, y: (200, 60, 60, 255) if x < 16 else (60, 200, 60, 255))
# mask2d: 마스크 32x32 — R = 4 텍셀 바둑판(255/0), A = 왼쪽 절반 255 · 오른쪽 절반 96.
png("j2d_mask32.png", 32, 32, lambda x, y: (255 if ((x >> 2) + (y >> 2)) & 1 else 0, 0, 0, 255 if x < 16 else 96))
