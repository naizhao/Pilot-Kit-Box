import math
import tempfile
import unittest
from pathlib import Path

from pmtiles.tile import tileid_to_zxy

from airport_coverage import cover
from build_airport_detail import selected_coordinates


class AirportCoverageTest(unittest.TestCase):
    def test_open_heliport_and_runway_across_dateline(self):
        with tempfile.TemporaryDirectory() as directory:
            airports = Path(directory, "airports.csv")
            runways = Path(directory, "runways.csv")
            airports.write_text(
                "id,type,latitude_deg,longitude_deg\n"
                "1,small_airport,0,180\n2,heliport,70,45\n3,closed,0,45\n")
            runways.write_text(
                "airport_ref,closed,le_latitude_deg,le_longitude_deg,he_latitude_deg,he_longitude_deg\n"
                "1,0,0,179.98,0,-179.98\n2,0,,,,\n")
            rows, stats = cover(airports, runways, 150, 9)

        def selected(lon, lat):
            x = int((lon + 180) / 360 * 512)
            y = int((1-math.asinh(math.tan(math.radians(lat)))/math.pi)*256)
            return bool(rows[y] & (1 << x))

        self.assertEqual(stats["airports"], 2)
        self.assertEqual(stats["airports_center_fallback"], 1)
        self.assertTrue(selected(179, 0))
        self.assertTrue(selected(-179, 0))
        self.assertFalse(selected(0, 0))
        self.assertTrue(selected(47, 70))
        self.assertFalse(selected(45, 0))

    def test_hilbert_region_selector_preserves_coordinate_identity(self):
        z = 6
        bits = bytes((i * 47 + 19) & 255 for i in range(4**z//8))
        select = selected_coordinates(bits, z)
        first = (4**z-1)//3
        points = [tileid_to_zxy(k)[1:] for k in range(first, first+4**z)]
        expected = [(x,y) for x,y in points if bits[y*8+x//8] & (1<<(x%8))]
        self.assertEqual(list(select(first, first+4**z)), expected)


if __name__ == "__main__":
    unittest.main()
