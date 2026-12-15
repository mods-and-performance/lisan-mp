import json
from pathlib import Path
import tempfile
import unittest

from tools.props_merge import CATALOGUE, merge


class MergeTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.catalogue = self.root / 'furniture.json'
        self.original = CATALOGUE.read_bytes()
        self.catalogue.write_bytes(self.original)
        self.labels = self.root / 'props-labels.csv'
        self.header = 'model,category,name,use,width,depth,height\n'
        (self.root / 'props-harvest.csv').write_text(
            'model,count,width,depth,height,interior_name\n'
            '0xf123456789abcdef,2,1,2,3,"Shop, west"\n'
            'F123456789ABCDEF,3,0,0,0,\n'
            'ABCDEFABCDEFABCD,1,2,2,2,\n')

    def test_match_and_add(self):
        self.labels.write_text(self.header +
            'F123456789ABCDEF,decor,Wrong,,0,0,0\n'
            'F123456789ABCDEF,decor,Chair 01A,eat,0,0,0\n'
            '1111111111111111,plants,"Fern, tall",,1,1,2\n')
        result = merge(self.root, self.catalogue, True)
        self.assertEqual(self.catalogue.read_bytes(), self.original)
        self.assertEqual(result, dict(sightings=6, models=2, labels=2, unlocked=1,
                                      added=1, verified=3, total=102))
        merge(self.root, self.catalogue)
        items = json.loads(self.catalogue.read_text())
        self.assertEqual(items[0], dict(id='chair_01a', label='Chair 01A', category='seating',
                                        price=110, model='F123456789ABCDEF', use='eat',
                                        size=[1, 2, 3], verified=True))
        self.assertEqual(items[-1]['label'], 'Fern, tall')
        self.assertEqual(items[-1]['price'], 45)
        self.assertEqual(items[-1]['size'], [1, 1, 2])
        before = self.catalogue.read_bytes()
        merge(self.root, self.catalogue)
        self.assertEqual(self.catalogue.read_bytes(), before)

    def test_invalid_input_is_atomic(self):
        for row in ('12345678,decor,a,,0,0,0', '0000000000000000,decor,a,,0,0,0',
                    '1111111111111111,wrong,a,,0,0,0', '1111111111111111,decor,a',
                    '1111111111111111,decor,Chair 01A,,0,0,0'):
            self.labels.write_text(self.header + '2222222222222222,seating,chair_01a,,0,0,0\n' + row)
            with self.assertRaises(ValueError):
                merge(self.root, self.catalogue)
            self.assertEqual(self.catalogue.read_bytes(), self.original)

    def test_unlabelled_stays_locked(self):
        self.labels.write_text(self.header)
        self.assertEqual(merge(self.root, self.catalogue)['verified'], 1)
        self.assertEqual(self.catalogue.read_bytes(), self.original)
