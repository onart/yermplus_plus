# 시험 블록용 손으로 지은 비트맵 글꼴(.yrfont — src/font/yr_font_format.h 의 꼴)을 만듭니다. 이 폴더에서 python make_fonts.py.
# j2d_bitmap_a.yrfont: mask2d 블록(spec-53 J2D-6). 'A' 하나, 16px 굽기, 12x12 꽉 찬 글리프(페이지 16x16 R8 RAW 전부 255).
import struct

FONT_FILE_MAGIC = 0x4E465259
FONT_FILE_VERSION = 1
STRIKE_BITMAP = 0
PAGE_RAW = 1
TEXTURE_FORMAT_R8_UNORM = 5


def bitmap_a():
    glyphs = [(750, 0, 0, 0)] * 2   # 0 번(없는 글리프)과 'A'
    rects = [(0, 2, 2, 12, 12, 0, -12, 0)] * 2
    body = struct.pack('<IfffIIII', STRIKE_BITMAP, 16.0, 0.0, 0.0, 1, 0, 1, 0)
    body += b''.join(struct.pack('<hhhh', *g) for g in glyphs)
    body += b''.join(struct.pack('<HHHHHhhH', *r) for r in rects)
    body += struct.pack('<II', ord('A'), 1)
    head_size = 72
    data_offset = (head_size + len(body) + 28 + 3) & ~3
    body += struct.pack('<IIIIIII', PAGE_RAW, TEXTURE_FORMAT_R8_UNORM, 16, 16, 1, data_offset, 16 * 16)
    body += b'\0' * (data_offset - head_size - len(body))
    body += b'\xff' * (16 * 16)
    size = head_size + len(body)
    head = struct.pack('<IIIIiiiiiiiIIIIIII', FONT_FILE_MAGIC, FONT_FILE_VERSION, size, 0, 1000, 800, -200, 0, 0, 0, 0,
                       2, 1, 1, 0, 0, 1, 0)
    assert len(head) == head_size
    return head + body


open('j2d_bitmap_a.yrfont', 'wb').write(bitmap_a())
