"""An item's drawing as pixels for the ESP32 screens: RGB565 for the setter, a 1-bit run-length bitmap for the scanner."""
import struct
import zlib
from itertools import groupby

from PIL import Image, ImageChops, ImageOps

MAX_SIDE = 800  # bigger than any setter screen; keeps one reply under 1.3 MB
MAX_SOURCE_PIXELS = 50_000_000  # guards against decompression bombs (same limit as defect photos)


class DrawingUnreadable(Exception):
    """The drawing file could not be opened or rendered."""


def rgb565(img):
    """RGB image -> 2 bytes per pixel, high byte first, row by row (the byte order the ST7796 panel wants)."""
    r, g, b = img.split()
    # RRRRRGGG GGGBBBBB: the bits of each pair never overlap, so add() works as a bitwise OR
    hi = ImageChops.add(r.point(lambda v: v & 0xF8), g.point(lambda v: v >> 5))
    lo = ImageChops.add(g.point(lambda v: (v << 3) & 0xE0), b.point(lambda v: v >> 3))
    return Image.merge('LA', (hi, lo)).tobytes()


def _flat_rgb(img):
    """Any Pillow image -> RGB, transparent areas white."""
    if img.mode in ('RGBA', 'LA', 'P'):
        img = img.convert('RGBA')
        flat = Image.new('RGB', img.size, 'white')
        flat.paste(img, mask=img.getchannel('A'))
        return flat
    return img.convert('RGB')


def _image(f):
    with Image.open(f) as img:
        if img.width * img.height > MAX_SOURCE_PIXELS:
            raise DrawingUnreadable('image too large')
        return _flat_rgb(ImageOps.exif_transpose(img))


def _pdf(f, width, height):
    """First page, rendered at the scale that fits width x height (pdfium draws the vectors sharp at that size)."""
    try:
        import pypdfium2 as pdfium
    except ImportError:
        raise DrawingUnreadable('pypdfium2 is not installed on the server')
    pdf = pdfium.PdfDocument(f.read())
    try:
        page = pdf[0]
        page_w, page_h = page.get_size()
        return page.render(scale=min(width / page_w, height / page_h)).to_pil().convert('RGB')
    finally:
        pdf.close()


def _fitted(item, width, height):
    """The item's drawing scaled to fit inside width x height (aspect kept, not padded)."""
    try:
        with item.drawing_file.open('rb') as f:
            img = _image(f) if item.drawing_is_image else _pdf(f, width, height)
    except DrawingUnreadable:
        raise
    except Exception as e:  # Pillow, pypdfium2.PdfiumError or a missing file: a broken drawing must not give a 500
        raise DrawingUnreadable(f'{type(e).__name__}: {e}')
    return ImageOps.contain(img, (width, height), Image.LANCZOS)


def drawing_rgb565(item, width, height):
    """The item's drawing fitted inside width x height (aspect kept, centred on white) as RGB565 bytes."""
    img = _fitted(item, width, height)
    screen = Image.new('RGB', (width, height), 'white')
    screen.paste(img, ((width - img.width) // 2, (height - img.height) // 2))
    return rgb565(screen)


# ---- 1-bit run-length bitmap for the scanner (format in docs/scanner-api.md)

INK = 192  # grey darker than this is ink; thin PDF lines turn grey when shrunk, so this is lenient
BITMAP_FORMAT = 1
RAW, RLE = 0, 1


def drawing_version(item, width, height):
    """Changes whenever the bitmap would: another file, size or format. The scanner sends it back as ?have=."""
    try:
        size = item.drawing_file.size
    except Exception:  # missing file: rendering will report it
        size = 0
    key = f'{item.pk}|{item.drawing_file.name}|{size}|{width}x{height}|{INK}|{BITMAP_FORMAT}'
    return zlib.crc32(key.encode())


def rle_rows(ink):
    """Each row as alternating white/black run lengths, white first (may be 0); a 255 byte means 'add 255, go on'."""
    width, data, out = ink.width, ink.tobytes(), bytearray()
    for y in range(ink.height):
        row = data[y * width:(y + 1) * width]
        runs = [len(list(g)) for _, g in groupby(row)]
        if row[0]:  # rows start with a white run
            runs.insert(0, 0)
        for run in runs:
            while run >= 255:
                out.append(255)
                run -= 255
            out.append(run)
    return bytes(out)


def drawing_bitmap(item, width, height, version):
    """12-byte header ('DW', format, encoding, u16 w, u16 h, u32 version) + pixels, 1 = black, RLE unless raw is smaller."""
    gray = _fitted(item, width, height).convert('L')
    ink = gray.point(lambda v: 255 if v < INK else 0)  # 255 = black pixel
    raw = ink.convert('1', dither=Image.Dither.NONE).tobytes()  # rows MSB-first, padded to whole bytes
    rle = rle_rows(ink)
    encoding, body = (RLE, rle) if len(rle) < len(raw) else (RAW, raw)
    return struct.pack('<2sBBHHI', b'DW', BITMAP_FORMAT, encoding, ink.width, ink.height, version) + body
