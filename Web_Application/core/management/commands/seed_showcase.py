import random
from datetime import time, timedelta

from django.core.management.base import BaseCommand, CommandError
from django.db import transaction
from django.db.models import F, Max, Q
from django.utils import timezone

from orders.models import Customer, Order, OrderChange, OrderItem, PrintJob, Process, RouteStep, Vendor
from tracking.models import Event, ScannerDevice, Tag, TagAssignment
from tracking.services import record_event
from tracking.status import item_statuses

from .seed_demo import DEFAULT_VENDOR, LEAD_DAYS, read_csv

MARK = 'SHOWCASE'  # Tag.note and ScannerDevice.location of the rows this command owns
SEED = 1201
DEVICES = ('加工場スキャナー（デモ履歴）', '受入・外注スキャナー（デモ履歴）')
CUSTOMERS = ('株式会社浪速精機', '京阪工業株式会社', '有限会社山城製作所', '東和メカトロ株式会社', '株式会社丹波機工', '近江精密株式会社')
ROUTES = {
    'A': ['Material', 'Milling', 'Inspection'],
    'B': ['Material', 'Lathe', 'Milling', 'Inspection'],
    'C': ['Material', 'Machining centre', 'Deburring', 'Plating', 'Inspection'],
    'D': ['Material', 'Lathe', 'Heat treatment', 'Grinding', 'Inspection'],
    'E': ['Material', 'Laser cutting', 'Welding', 'Milling', 'Coating', 'Assembly', 'Inspection'],
    'F': ['Material', 'Machining centre', 'Deburring', 'Inspection'],
    'G': ['Material', 'Lathe', 'Deburring', 'Plating', 'Inspection'],
}
PARTS = {  # key: part name, part number, drawing number, revision, material
    'base': ('ベースプレート', 'BP-2210', 'D-22104', 'B', 'SS400'),
    'flange': ('フランジ', 'FL-1350', 'D-13502', 'A', 'S45C'),
    'frame': ('架台フレーム', 'FR-4410', 'D-44101', 'C', 'SS400'),
    'sensor': ('センサーブラケット', 'SB-0815', 'D-08153', 'A', 'SUS304'),
    'bush': ('ブッシュ', 'BS-0632', 'D-06321', 'A', 'C3604'),
    'jig': ('治具プレート', 'JP-3007', 'D-30071', 'B', 'A5052'),
    'stopper': ('ストッパー', 'ST-0219', 'D-02195', 'A', 'S45C'),
    'pin': ('位置決めピン', 'PN-0108', 'D-01082', 'D', 'SUS304'),
    'collar': ('カラー', 'CL-0441', 'D-04410', 'A', 'S45C'),
    'panel': ('制御盤ベース', 'CB-5120', 'D-51203', 'A', 'SPCC'),
    'bracket': ('モーター取付ブラケット', 'MB-2031', 'D-20318', 'C', 'SS400'),
    'shaft': ('駆動シャフト', 'SF-1702', 'D-17025', 'B', 'SCM440'),
    'housing': ('ハウジング', 'HS-3305', 'D-33052', 'A', 'A5052'),
    'roller': ('ローラー軸', 'RS-1120', 'D-11207', 'A', 'S45C'),
    'cover': ('ギアカバー', 'GC-2604', 'D-26040', 'B', 'A5052'),
    'cam': ('カム', 'CM-0907', 'D-09071', 'A', 'SCM440'),
    'pulley': ('プーリー', 'PL-1418', 'D-14186', 'A', 'A5052'),
    'nozzle': ('ノズル', 'NZ-0350', 'D-03504', 'C', 'SUS304'),
    'arm': ('アーム', 'AR-2802', 'D-28029', 'B', 'A5052'),
    'bearing': ('ベアリングケース', 'BC-1909', 'D-19093', 'A', 'S45C'),
    'endplate': ('エンドプレート', 'EP-0726', 'D-07264', 'A', 'A5052'),
    'block': ('ガイドブロック', 'GB-1033', 'D-10335', 'B', 'SKD11'),
    'handle': ('ハンドル', 'HD-0511', 'D-05117', 'A', 'A5052'),
    'joint': ('継手', 'JT-0624', 'D-06248', 'A', 'SUS304'),
    'holder': ('ホルダー', 'HL-1515', 'D-15151', 'A', 'A5052'),
    'lever': ('レバー', 'LV-0712', 'D-07120', 'A', 'SS400'),
    'rail': ('ガイドレール', 'GR-3610', 'D-36109', 'A', 'S45C'),
    'nut': ('ナット', 'NT-0012', 'D-00124', 'A', 'SUS304'),
    'spacer': ('スペーサー', 'SP-0230', 'D-02301', 'A', 'SUS304'),
}
# Box states (h = working hours ago, Mon-Fri 8:30-17:30 JST): 'new' = no tag yet (for the Setter), 'tag' = tagged, not scanned,
# ('run', k, h) = step k started or sent out, ('wait', k, h) = waiting at step k, ('pause', k, h, reason), ('done', h), ('ship', h_done, h_shipped)
ORDERS = (  # customer, customer order number, due (days from today), items: (part, quantity, route, boxes)
    # Not started
    (0, 'NS-26-0418', 21, [('base', 20, 'A', ['new'])]),
    (1, 'KH2611-052', 18, [('flange', 30, 'B', ['new'])]),
    (2, 'YM-1204', 25, [('frame', 4, 'E', ['new'])]),
    (3, 'TW-PO-55231', 14, [('sensor', 50, 'F', ['tag'])]),
    (4, 'TB-26121', 12, [('bush', 100, 'G', ['tag'])]),
    (5, 'OM-A0952', 28, [('jig', 6, 'A', ['new', 'new'])]),
    (0, 'NS-26-0411', 3, [('stopper', 40, 'B', ['tag'])]),
    (1, 'KH2611-049', 16, [('pin', 200, 'G', ['tag']), ('collar', 200, 'G', ['new'])]),
    (3, 'TW-PO-55240', 35, [('panel', 2, 'E', ['new'])]),
    # In progress
    (0, 'NS-26-0377', 6, [('bracket', 30, 'A', [('run', 1, 2)])]),
    (1, 'KH2610-118', -2, [('shaft', 25, 'D', [('wait', 3, 6)])]),
    (2, 'YM-1171', 4, [('housing', 12, 'C', [('run', 3, 30)])]),
    (3, 'TW-PO-54980', -4, [('roller', 16, 'D', [('run', 2, 80)])]),
    (4, 'TB-26102', 9, [('cover', 20, 'F', [('run', 1, 4)])]),
    (5, 'OM-A0917', 2, [('cam', 30, 'D', [('run', 3, 3)])]),
    (0, 'NS-26-0390', 10, [('frame', 3, 'E', [('wait', 3, 12)])]),
    (1, 'KH2611-021', 7, [('pulley', 40, 'B', [('pause', 1, 5, '刃具の入荷待ち')])]),
    (2, 'YM-1166', -1, [('nozzle', 60, 'G', [('run', 4, 2)])]),
    (3, 'TW-PO-55102', 5, [('arm', 24, 'C', [('wait', 2, 20)])]),
    (4, 'TB-26109', 11, [('bearing', 18, 'B', [('wait', 1, 5)])]),
    (5, 'OM-A0930', 8, [('endplate', 50, 'F', [('done', 8), ('run', 2, 1)])]),
    (0, 'NS-26-0402', 13, [('panel', 2, 'E', [('run', 4, 40)])]),
    (1, 'KH2610-097', -6, [('block', 10, 'D', [('wait', 2, 30)])]),
    (2, 'YM-1190', 15, [('handle', 80, 'A', [('wait', 1, 3)])]),
    (3, 'TW-PO-55167', 3, [('joint', 120, 'G', [('run', 3, 12)])]),
    (4, 'TB-26115', 6, [('holder', 30, 'F', [('run', 3, 1)]), ('lever', 30, 'A', [('done', 15)])]),
    (5, 'OM-A0941', 19, [('rail', 8, 'D', [('run', 1, 5)])]),
    (0, 'NS-26-0365', -3, [('sensor', 40, 'C', [('run', 4, 6)])]),
    # Complete, not shipped yet
    (1, 'KH2611-008', 2, [('nut', 300, 'G', [('done', 3)])]),
    (2, 'YM-1158', -1, [('spacer', 100, 'F', [('done', 10)])]),
    (3, 'TW-PO-55011', 4, [('bracket', 30, 'A', [('done', 20)])]),
    (4, 'TB-26098', 0, [('flange', 20, 'B', [('done', 5)])]),
    (5, 'OM-A0909', 1, [('shaft', 40, 'B', [('done', 30), ('done', 12)])]),
    # Shipped
    (0, 'NS-26-0331', -5, [('housing', 10, 'C', [('ship', 80, 60)])]),
    (1, 'KH2610-071', -9, [('pin', 150, 'G', [('ship', 120, 110)])]),
    (2, 'YM-1139', -2, [('base', 15, 'A', [('ship', 30, 18)])]),
    (3, 'TW-PO-54870', -12, [('cam', 20, 'D', [('ship', 160, 140)])]),
    (4, 'TB-26077', -17, [('cover', 25, 'F', [('ship', 110, 100)])]),
    (5, 'OM-A0888', -7, [('roller', 12, 'D', [('ship', 45, 30)])]),
    (0, 'NS-26-0302', -20, [('pulley', 30, 'B', [('ship', 200, 185)])]),
)
RUN_HOURS = {'Milling': 3, 'Lathe': 2.5, 'Machining centre': 4, 'Deburring': 1.5, 'Grinding': 3, 'Inspection': 1, 'Assembly': 3}
PLAN_DAYS = {'Material': 2, 'Milling': 2, 'Lathe': 2, 'Machining centre': 3, 'Deburring': 1, 'Grinding': 2, 'Inspection': 1, 'Assembly': 2}
DAY_START, DAY_END = time(8, 30), time(17, 30)


def to_work(t):
    """The latest working moment at or before t (local time)."""
    t = timezone.localtime(t)
    while True:
        if t.weekday() >= 5:
            t = (t - timedelta(days=t.weekday() - 4)).replace(hour=17, minute=30, second=0, microsecond=0)
        elif t.time() > DAY_END:
            t = t.replace(hour=17, minute=30, second=0, microsecond=0)
        elif t.time() <= DAY_START:
            t = (t - timedelta(days=1)).replace(hour=17, minute=30, second=0, microsecond=0)
        else:
            return t


def back(t, hours):
    """t moved back by this many working hours."""
    t, left = to_work(t), timedelta(hours=hours)
    while True:
        start = t.replace(hour=8, minute=30, second=0, microsecond=0)
        if t - start >= left:
            return (t - left).replace(second=0, microsecond=0)
        left -= t - start
        t = to_work(start - timedelta(minutes=1))


def lead_days(proc):
    vendor = proc.default_vendor
    return (vendor and vendor.lead_days) or LEAD_DAYS.get(DEFAULT_VENDOR[proc.name]) or 5


class Command(BaseCommand):
    help = 'Create about 40 realistic orders for showing the dashboard and scanners (works with DEBUG off). --remove deletes only these rows.'

    def add_arguments(self, parser):
        parser.add_argument('--reset', action='store_true', help='Remove the showcase data first, then create it again.')
        parser.add_argument('--remove', action='store_true', help='Only remove the showcase data.')

    def handle(self, *args, reset=False, remove=False, **options):
        with transaction.atomic():  # all or nothing
            if reset or remove:
                self.stdout.write(self.remove())
            if remove:
                return
            if self.showcase_orders().exists():
                raise CommandError('Showcase data already exists; use --reset to re-create it or --remove to delete it.')
            self.seed()

    @staticmethod
    def showcase_orders():
        q = Q()
        for c, number, _due, _items in ORDERS:
            q |= Q(customer__name=CUSTOMERS[c], customer_order_number=number)
        return Order.objects.filter(q)

    def remove(self):
        """Delete the showcase orders and what hangs off them, including live scans made on them; processes and codes stay."""
        orders = self.showcase_orders()
        items = OrderItem.objects.filter(order__in=orders)
        assignments = TagAssignment.objects.filter(item__in=items).select_related('tag')
        q = Q(item__in=items) | Q(device__location=MARK)
        for a in assignments:
            q |= Q(tag_uid=a.tag.uid, occurred_at__gte=a.start_at) & (Q(occurred_at__lt=a.end_at) if a.end_at else Q())
        ev = Event.objects.filter(q)
        ev = Event.objects.filter(Q(pk__in=ev.values('pk')) | Q(corrects__in=ev))
        counts = (orders.count(), ev.count())
        ev.filter(corrects__isnull=False).delete()  # QuerySet.delete() bypasses the append-only Model.delete
        ev.delete()
        PrintJob.objects.filter(item__in=items).delete()
        OrderChange.objects.filter(order__in=orders).delete()
        assignments.filter(replaces__isnull=False).delete()
        assignments.delete()
        orders.delete()
        Tag.objects.filter(note=MARK, tagassignment__isnull=True).delete()
        ScannerDevice.objects.filter(location=MARK, event__isnull=True).delete()
        Customer.objects.filter(name__in=CUSTOMERS, order__isnull=True).delete()
        return f'Removed {counts[0]} showcase orders and {counts[1]} events.'

    def seed(self):
        rng, now = random.Random(SEED), timezone.now()
        procs = self.processes()
        machine, desk = (ScannerDevice.objects.get_or_create(name=n, defaults={'location': MARK})[0] for n in DEVICES)
        customers = [Customer.objects.get_or_create(name=n)[0] for n in CUSTOMERS]
        plans = sorted((self.plan(rng, now, o, procs) for o in ORDERS), key=lambda p: p['created'])
        for p in plans:  # oldest first, so job numbers follow the order dates
            prefix = p['created'].strftime('%y%m')
            last = Order.objects.filter(job_number__startswith=prefix + '-').aggregate(m=Max('job_number'))['m']
            order = Order.objects.create(job_number=f'{prefix}-{int(last.split("-")[1]) + 1 if last else 1:03d}',
                                         customer=customers[p['customer']], customer_order_number=p['number'], due_date=p['due'])
            Order.objects.filter(pk=order.pk).update(created_at=p['created'])
            for it in p['items']:
                self.make_item(rng, now, order, it, procs, machine, desk, p['created'])
        # history events were "received" when they happened; the history scanners then retire so they never show as silent
        Event.objects.filter(device__in=(machine, desk), received_at__gt=F('occurred_at')).update(received_at=F('occurred_at'))
        ScannerDevice.objects.filter(pk__in=(machine.pk, desk.pk)).update(active=False)
        self.report()

    @staticmethod
    def processes():
        """The route processes by name; missing ones and their default codes come from docs/demo-data."""
        codes, procs = {r['code']: r for r in read_csv('codes.csv')}, {}
        for r in read_csv('processes.csv'):
            code = DEFAULT_VENDOR[r['name']]
            v = codes[code]
            vendor = Vendor.objects.get_or_create(code=code, defaults={
                'name': v['name'], 'name_ja': v['name_ja'], 'kind': v['kind'], 'lead_days': LEAD_DAYS.get(code), 'notes': v['notes']})[0]
            proc = Process.objects.get_or_create(name=r['name'], defaults={'name_ja': r['name_ja'], 'kind': r['kind'], 'default_vendor': vendor})[0]
            procs[r['name']] = proc  # an existing process keeps its kind; the events follow it
        return procs

    def plan(self, rng, now, order, procs):
        """Event times of every box, worked backwards from now; the order was entered a few days before its first event."""
        c, number, due, items = order
        planned, first = [], now - timedelta(hours=rng.uniform(4, 60))
        for key, qty, route, boxes in items:
            steps, out = ROUTES[route], []
            for box in boxes:
                events, end = self.box_events(rng, now, [procs[s] for s in steps], qty, box)
                out.append((box, events, end))
                first = min([first] + [t for t, _i, _e in events])
            planned.append((key, qty, steps, out))
        created = timezone.localtime(first - timedelta(days=rng.uniform(1, 4) if first < now - timedelta(days=3) else 0, hours=rng.uniform(0, 3)))
        return {'customer': c, 'number': number, 'due': timezone.localdate(now) + timedelta(days=due), 'items': planned, 'created': created}

    @staticmethod
    def box_events(rng, now, steps, qty, box):
        """(events as (time, step index, type), time the tag was released or None) for one box."""
        kind = box if isinstance(box, str) else box[0]
        if kind in ('new', 'tag'):
            return [], None
        events, end = [], None
        if kind == 'ship':
            end = back(now, box[2])  # shipping frees the tag
            events.append((end, None, 'SHIPPED'))
            t, k = back(now, box[1]), len(steps)
        elif kind == 'done':
            t, k = back(now, box[1]), len(steps)
        else:
            t, k = back(now, box[2]), box[1]
            if kind == 'pause':
                events.append((back(now, box[2] * 0.4), k, 'PAUSED'))
            if kind in ('run', 'pause'):
                events.append((t, k, 'SENT_OUT' if steps[k].kind == Process.Kind.OUTSOURCED else 'STARTED'))
                t = back(t, rng.uniform(0.5, 6))
        for i in range(k - 1, -1, -1):
            proc = steps[i]
            if proc.kind == Process.Kind.MATERIAL:
                events.append((t, i, 'ARRIVED'))
            elif proc.kind == Process.Kind.OUTSOURCED:
                events.append((t, i, 'RETURNED'))
                t = back(t, lead_days(proc) * 9 * rng.uniform(0.7, 1.1))
                events.append((t, i, 'SENT_OUT'))
            else:
                events.append((t, i, 'FINISHED'))
                t = back(t, min(RUN_HOURS.get(proc.name, 3) * rng.uniform(0.8, 1.4) * (1 + qty / 150), 14))
                events.append((t, i, 'STARTED'))
            t = back(t, rng.uniform(0.5, 6))
        return sorted(events, key=lambda e: e[0]), end

    def make_item(self, rng, now, order, it, procs, machine, desk, created):
        key, qty, steps, boxes = it
        name, part_no, drawing, rev, material = PARTS[key]
        item = OrderItem.objects.create(order=order, part_name=name, part_number=part_no, drawing_number=drawing, revision=rev,
                                        quantity=qty, material=material, box_count=len(boxes))
        # planned step dates spread from the order date to the day before the due date, by planned days
        days = [PLAN_DAYS.get(s) or lead_days(procs[s]) for s in steps]
        span, total, route = max((order.due_date - timedelta(days=1) - created.date()).days, 0), 0, []
        for i, s in enumerate(steps):
            total += days[i]
            route.append(RouteStep.objects.create(item=item, sequence=i + 1, process=procs[s], vendor=procs[s].default_vendor,
                                                  due_date=created.date() + timedelta(days=round(span * total / sum(days)))))
        for box, events, end in boxes:
            if box == 'new':
                continue
            uid = self.new_uid(rng)
            start = events[0][0] - timedelta(minutes=rng.randint(20, 90)) if events else back(now, rng.uniform(1, 6))
            TagAssignment.objects.create(tag=Tag.objects.create(uid=uid, note=MARK), item=item, start_at=start, end_at=end)
            for when, i, etype in events:
                if etype == 'SHIPPED':
                    self.save_event(Event(device=desk, event_type=etype, occurred_at=when, item=item))
                elif etype == 'PAUSED':
                    self.save_event(Event(device=machine, tag_uid=uid, process=procs[steps[i]], event_type=etype,
                                          occurred_at=when, reason=box[3], is_manual=True))
                else:
                    record_event(machine if procs[steps[i]].kind == Process.Kind.MACHINING else desk, uid, procs[steps[i]], etype, occurred_at=when)
                    if etype == 'SENT_OUT':
                        RouteStep.objects.filter(pk=route[i].pk).update(slip_number=f'SL-{rng.randint(1000, 9999)}')

    @staticmethod
    def new_uid(rng):
        while True:
            uid = f'{rng.getrandbits(32):08X}'
            if not Tag.objects.filter(uid=uid).exists():
                return uid

    @staticmethod
    def save_event(event):
        event.full_clean()
        event.save()

    def report(self):
        items = list(OrderItem.objects.filter(order__in=self.showcase_orders()))
        statuses = item_statuses(items)
        counts, warned = {}, 0
        for i in items:
            st = statuses[i.pk]
            counts[st.code] = counts.get(st.code, 0) + 1
            warned += any(b.warnings for b in st.boxes)
        self.stdout.write(self.style.SUCCESS(
            f'Created {self.showcase_orders().count()} showcase orders, {len(items)} items: '
            + ', '.join(f'{k} {v}' for k, v in sorted(counts.items())) + (f'; {warned} items have status warnings' if warned else '')))
