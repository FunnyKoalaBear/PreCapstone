"""Make the Scanner's order-screen font (ui18.bin): Latin and Japanese in one 18 px font from Noto Sans JP.

18 px is the old 16 px text made 15% bigger. Run again only when the size or character set changes (needs Pillow):
    Web_Application/.venv/Scripts/python Electronics/Scanner/tools/make_ui_font.py
    Web_Application/.venv/Scripts/python Electronics/Scanner/tools/make_ui_font.py --preview preview.png

File format (little-endian), read by components/scanner_ui/tft_gfx.cpp:
    uint32 count, uint32 size, uint16 codepoints[count] (sorted), uint8 advance widths[count],
    then count bitmaps of size rows x ceil(size / 8) bytes, most significant bit = leftmost pixel.
"""
import argparse
import re
import struct
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

HERE = Path(__file__).resolve().parent
SCANNER = HERE.parent
REPO = SCANNER.parent.parent
FONT = REPO / 'Web_Application' / 'static' / 'fonts' / 'NotoSansJP.ttf'
OUT = SCANNER / 'components' / 'scanner_ui' / 'fonts'
SIZE = 18
WEIGHT = 'Bold'   # thin strokes vanish at 1 bit per pixel
BASELINE = round(SIZE * 0.88)


def charset():
    """Printable ASCII, every JIS X 0208 character, half-width katakana, and the UI's own strings."""
    chars = {chr(c) for c in range(0x20, 0x7F)}
    for hi in range(0xA1, 0xFF):
        for lo in range(0xA1, 0xFF):
            try:
                chars.add(bytes([hi, lo]).decode('euc_jp'))
            except UnicodeDecodeError:
                pass
    chars.update(chr(c) for c in range(0xFF61, 0xFFA0))
    for src in (SCANNER / 'components' / 'scanner_ui').glob('*.cpp'):
        chars.update(re.findall(r'[^\x00-\x7f]', src.read_text(encoding='utf-8')))
    return sorted(c for c in chars if ord(c) <= 0xFFFF)


def advance(ch, font):
    return SIZE if ord(ch) >= 0x80 else max(1, min(SIZE, round(font.getlength(ch))))


def render(ch, font):
    img = Image.new('1', (SIZE, SIZE), 0)
    if ord(ch) >= 0x80:
        ImageDraw.Draw(img).text((SIZE / 2, BASELINE), ch, fill=1, font=font, anchor='ms')
    else:
        ImageDraw.Draw(img).text((0, BASELINE), ch, fill=1, font=font, anchor='ls')
    return img


def pack(img):
    row_bytes = (SIZE + 7) // 8
    out = bytearray()
    for y in range(SIZE):
        for b in range(row_bytes):
            byte = 0
            for bit in range(8):
                x = b * 8 + bit
                if x < SIZE and img.getpixel((x, y)):
                    byte |= 0x80 >> bit
            out.append(byte)
    return bytes(out)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--font', default=str(FONT), help='path to NotoSansJP.ttf')
    parser.add_argument('--preview', help='also save a PNG of some sample text')
    args = parser.parse_args()

    font = ImageFont.truetype(args.font, SIZE)
    font.set_variation_by_name(WEIGHT)
    chars = charset()
    data = bytearray(struct.pack('<II', len(chars), SIZE))
    data += b''.join(struct.pack('<H', ord(c)) for c in chars)
    data += bytes(advance(c, font) for c in chars)
    data += b''.join(pack(render(c, font)) for c in chars)
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / f'ui{SIZE}.bin').write_bytes(bytes(data))
    print(f'ui{SIZE}.bin: {len(chars)} characters, {len(data) // 1024} KB')

    if args.preview:
        lines = ['品目: 2611-031-01  進捗 3/6', '品名 フランジ軸受  材質: SUS304', '得意先: 山田製作所  12/01 納期']
        sheet = Image.new('1', (SIZE * 30, (SIZE + 4) * len(lines)), 0)
        for row, text in enumerate(lines):
            x = 0
            for c in text:
                glyph = render(c, font)
                sheet.paste(glyph, (x, row * (SIZE + 4)), glyph)
                x += advance(c, font)
        sheet.resize((sheet.width * 3, sheet.height * 3), Image.NEAREST).save(args.preview)
        print('preview saved to', args.preview)


if __name__ == '__main__':
    main()
