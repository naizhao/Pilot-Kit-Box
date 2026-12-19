import gzip
import sqlite3
import unittest

from build_vector_package import record_fallbacks
from compact_mvt import compact_tile, decode_lines, fields, packed


class PackageTest(unittest.TestCase):
    def test_ancestor_is_an_exact_packaged_tile_in_tms_coordinates(self):
        with sqlite3.connect(":memory:") as db:
            record_fallbacks(db, {(4, 13, 7)}, {(1, 1, 0), (2, 3, 1)})
            self.assertEqual(db.execute("SELECT * FROM pk_coverage_fallback").fetchall(),
                             [(4, 13, 7, 2, 3, 1)])
            with self.assertRaises(ValueError):
                record_fallbacks(db, {(4, 13, 7)}, {(2, 3, 2)})

    def test_compaction_preserves_each_directed_line_and_other_fields(self):
        # Two components in reverse spatial order, with their original direction.
        line = bytes((9, 80, 0, 10, 4, 2, 9, 83, 1, 10, 2, 2))
        feature = b'\x18\x02' + packed(4, line)
        layer = packed(1, b'transportation') + packed(2, feature) + b'\x78\x02'
        water = packed(3, packed(1, b'water') + b'\x78\x02')
        result = gzip.decompress(compact_tile(gzip.compress(packed(3, layer) + water)))
        tile = list(fields(result))
        self.assertEqual(tile[1][2], water)
        source = list(fields(tile[0][1]))
        self.assertEqual((source[0][1], source[2][1]), (b'transportation', 2))
        tags = list(fields(source[1][1]))
        self.assertEqual(tags[0][:2], (3, 2))
        self.assertEqual(decode_lines(tags[1][1]), list(reversed(decode_lines(line))))


if __name__ == "__main__":
    unittest.main()
