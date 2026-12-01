import io
import struct
import tempfile
from datetime import date

from django.core.cache import cache
from django.core.files.uploadedfile import SimpleUploadedFile
from django.test import override_settings
from PIL import Image

from core.testing import TestCase
from orders.drawing_screen import RAW, RLE, rle_rows
from orders.models import Customer, Order, OrderItem

from .models import ScannerDevice, Tag, TagAssignment
from .tests_drawing_api import pdf_with_a_thick_line, png


def decode(data):
    """Same steps as the scanner firmware (server_client.cpp decode_drawing): -> (w, h, version, rows of 0/1)."""
    magic, fmt, enc, w, h, version = struct.unpack_from('<2sBBHHI', data)
    assert (magic, fmt) == (b'DW', 1)
    body = data[12:]
    if enc == RAW:
        stride = (w + 7) // 8
        rows = [[(body[y * stride + x // 8] >> (7 - x % 8)) & 1 for x in range(w)] for y in range(h)]
        return w, h, version, rows
    assert enc == RLE
    rows, p = [], 0
    for _ in range(h):
        row, black = [], 0
        while len(row) < w:
            run = 0
            while True:
                b = body[p]
                p += 1
                run += b
                if b != 255:
                    break
            row += [black] * run
            black ^= 1
        assert len(row) == w
        rows.append(row)
    assert p == len(body)
    return w, h, version, rows


class RleTests(TestCase):
    def test_rows_start_white_and_long_runs_continue(self):
        img = Image.new('L', (600, 2), 0)  # row 0 all white; row 1 black from x=0 to 254, then white
        img.paste(255, (0, 1, 255, 2))
        self.assertEqual(rle_rows(img), bytes([255, 255, 90]) + bytes([0, 255, 0, 255, 90]))


@override_settings(MEDIA_ROOT=tempfile.mkdtemp())
class DrawingPreviewApiTests(TestCase):
    def setUp(self):
        cache.clear()
        self.device = ScannerDevice.objects.create(name='Scanner')
        order = Order.objects.create(customer=Customer.objects.create(name='C'), due_date=date(2026, 12, 1))
        self.item = OrderItem.objects.create(order=order, part_name='Shaft', quantity=1)
        TagAssignment.objects.create(tag=Tag.objects.create(uid='AB12'), item=self.item)
        self.key = {'HTTP_X_API_KEY': self.device.api_key}

    def get(self, query='tag_uid=ab12&w=312&h=228', **headers):
        return self.client.get(f'/api/drawing-preview/?{query}', **(headers or self.key))

    def attach(self, name, data):
        self.item.drawing_file.save(name, SimpleUploadedFile(name, data))

    def test_needs_an_active_key(self):
        self.assertEqual(self.get(HTTP_X_API_KEY='nope').status_code, 401)

    def test_bad_requests_are_400(self):
        for query in ('w=312&h=228', 'tag_uid=AB12&w=0', 'tag_uid=AB12&h=abc'):
            r = self.get(query)
            self.assertEqual((r.status_code, r.json()['error']), (400, 'invalid'), query)

    def test_unknown_tag_and_no_drawing_are_404(self):
        self.assertEqual(self.get('tag_uid=FFFF').json()['error'], 'unassigned_tag')
        r = self.get()
        self.assertEqual((r.status_code, r.json()['error']), (404, 'no_drawing'))

    def test_pdf_line_comes_out_black_on_white_and_small(self):
        self.attach('a.pdf', pdf_with_a_thick_line())  # 400x200 page: fits 312x228 as 312x156
        r = self.get()
        self.assertEqual((r.status_code, r['Content-Type']), (200, 'application/octet-stream'))
        self.assertEqual(r['Content-Length'], str(len(r.content)))
        self.assertLess(len(r.content), 500)  # a line drawing is mostly white: RLE is tiny
        w, h, _, rows = decode(r.content)
        self.assertEqual((w, h), (312, 156))
        self.assertEqual((rows[5][156], rows[78][156]), (0, 1))  # white at the top, the line in the middle

    def test_noisy_image_falls_back_to_raw(self):
        noise = Image.new('RGB', (40, 20), 'white')
        noise.putdata([(0, 0, 0) if (x + y) % 2 else (255, 255, 255) for y in range(20) for x in range(40)])
        img_bytes = io.BytesIO()
        noise.save(img_bytes, 'PNG')
        self.attach('n.png', img_bytes.getvalue())
        data = self.get('tag_uid=AB12&w=40&h=20').content
        self.assertEqual(data[3], RAW)
        self.assertEqual(len(data), 12 + 5 * 20)
        self.assertEqual(decode(data)[3][0][:4], [0, 1, 0, 1])

    def test_same_version_is_304_and_a_new_file_is_not(self):
        self.attach('a.png', png((40, 10), 'black'))
        version = decode(self.get().content)[2]
        self.assertEqual(self.get(f'tag_uid=AB12&w=312&h=228&have={version:08x}').status_code, 304)
        self.assertEqual(self.get('tag_uid=AB12&w=312&h=228&have=00000000').status_code, 200)
        self.attach('b.png', png((40, 20), 'black'))
        r = self.get(f'tag_uid=AB12&w=312&h=228&have={version:08x}')
        self.assertEqual(r.status_code, 200)
        self.assertNotEqual(decode(r.content)[2], version)

    def test_broken_file_is_422(self):
        self.attach('a.png', b'not a png')
        r = self.get()
        self.assertEqual((r.status_code, r.json()['error']), (422, 'unreadable'))

    def test_only_get(self):
        self.assertEqual(self.client.post('/api/drawing-preview/?tag_uid=AB12', **self.key).status_code, 405)


@override_settings(MEDIA_ROOT=tempfile.mkdtemp())
class ItemDrawingBitmapApiTests(TestCase):
    def setUp(self):
        cache.clear()
        self.device = ScannerDevice.objects.create(name='Setter')
        order = Order.objects.create(customer=Customer.objects.create(name='C'), due_date=date(2026, 12, 1))
        self.item = OrderItem.objects.create(order=order, part_name='Shaft', quantity=1)  # no tag: the setter still needs it
        self.key = {'HTTP_X_API_KEY': self.device.api_key}

    def get(self, pk=None, query='w=166&h=236', **headers):
        return self.client.get(f'/api/items/{pk or self.item.pk}/drawing-bitmap/?{query}', **(headers or self.key))

    def test_key_size_item_and_file_are_checked(self):
        self.assertEqual(self.get(HTTP_X_API_KEY='nope').status_code, 401)
        self.assertEqual(self.get(query='w=0').json()['error'], 'invalid')
        self.assertEqual(self.get(pk=99999).json()['error'], 'no_item')
        self.assertEqual(self.get().json()['error'], 'no_drawing')

    def test_untagged_item_gets_its_drawing_and_304(self):
        self.item.drawing_file.save('a.pdf', SimpleUploadedFile('a.pdf', pdf_with_a_thick_line()))
        r = self.get()
        self.assertEqual(r.status_code, 200)
        w, h, version, rows = decode(r.content)
        self.assertEqual((w, h), (166, 83))  # 400x200 page fitted into 166x236
        self.assertEqual(rows[41][83], 1)
        self.assertEqual(self.get(query=f'w=166&h=236&have={version:08x}').status_code, 304)
