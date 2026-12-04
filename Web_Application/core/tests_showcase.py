from io import StringIO

from django.core.management import call_command
from django.test import TestCase

from orders.models import Customer, Order, OrderItem
from tracking.models import Event, ScannerDevice, Tag, TagAssignment
from tracking.status import item_statuses


class SeedShowcaseTests(TestCase):
    def test_creates_every_state_and_removes_only_its_rows(self):
        other = Order.objects.create(customer=Customer.objects.create(name='Real customer'), due_date='2026-12-24')
        out = StringIO()
        call_command('seed_showcase', stdout=out)
        self.assertNotIn('warnings', out.getvalue())
        self.assertEqual(Order.objects.count(), 41)
        items = list(OrderItem.objects.exclude(order=other))
        codes = {s.code for s in item_statuses(items).values()}
        self.assertTrue({'NOT_STARTED', 'IN_PROGRESS', 'WAITING', 'AT_VENDOR', 'PAUSED', 'COMPLETE', 'SHIPPED'} <= codes, codes)
        self.assertFalse(ScannerDevice.objects.filter(active=True).exists())
        call_command('seed_showcase', '--reset', stdout=StringIO())
        call_command('seed_showcase', '--remove', stdout=StringIO())
        self.assertEqual(list(Order.objects.all()), [other])
        self.assertFalse(Event.objects.exists() or TagAssignment.objects.exists() or Tag.objects.exists() or ScannerDevice.objects.exists())
