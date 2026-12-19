"""Split a verified Pilot Kit vector master into the three V5 card databases."""
import argparse
from contextlib import closing
import math
from pathlib import Path
import sqlite3
from tempfile import TemporaryDirectory

SHARDS = {
    "global": "zoom_level <= 9",
    "west": "zoom_level > 9 AND tile_column < (1 << (zoom_level - 1))",
    "east": "zoom_level > 9 AND tile_column >= (1 << (zoom_level - 1))",
}
MAX_FILE_BYTES = (1 << 31) - 1
KEY = "zoom_level, tile_column, tile_row"


def bounds(db):
    west, south, east, north = db.execute("""
        SELECT min(tile_column * 1.0 / (1 << zoom_level)),
               min(tile_row * 1.0 / (1 << zoom_level)),
               max((tile_column + 1.0) / (1 << zoom_level)),
               max((tile_row + 1.0) / (1 << zoom_level)) FROM main.tiles
    """).fetchone()

    def latitude(y):
        return math.degrees(math.atan(math.sinh(math.pi * (2 * y - 1))))

    return ",".join(map(str, (west * 360 - 180, latitude(south),
                              east * 360 - 180, latitude(north))))


def build_shard(master, path, predicate):
    with closing(sqlite3.connect(path, uri=True)) as db:
        db.execute("ATTACH DATABASE ? AS src", (master,))
        with db:
            for table in ("metadata", "tiles"):
                schema, = db.execute("SELECT sql FROM src.sqlite_master WHERE name=?",
                                     (table,)).fetchone()
                db.execute(schema)
            db.execute("INSERT INTO main.metadata SELECT * FROM src.metadata")
            db.execute(f"INSERT INTO main.tiles SELECT * FROM src.tiles WHERE {predicate} ORDER BY {KEY}")
            count, lo, hi = db.execute(
                "SELECT count(*), min(zoom_level), max(zoom_level) FROM main.tiles").fetchone()
            if not count:
                raise ValueError(f"Empty shard: {path.name}")
            db.executemany("INSERT OR REPLACE INTO main.metadata VALUES (?, ?)",
                           [("bounds", bounds(db)), ("minzoom", str(lo)), ("maxzoom", str(hi))])
        if db.execute("PRAGMA main.integrity_check").fetchall() != [("ok",)]:
            raise ValueError(f"Corrupt shard: {path.name}")
        bad = db.execute(f"""
            SELECT 1 FROM main.tiles AS t LEFT JOIN src.tiles AS original USING ({KEY})
            WHERE original.tile_data IS NOT t.tile_data LIMIT 1
        """).fetchone()
        if bad or count != db.execute(f"SELECT count(*) FROM src.tiles WHERE {predicate}").fetchone()[0]:
            raise ValueError(f"Tile comparison failed: {path.name}")
    if path.stat().st_size > MAX_FILE_BYTES:
        raise ValueError(f"Shard exceeds firmware limit: {path.name}")
    print(path.name, count, path.stat().st_size, flush=True)


def split(source, destination):
    if destination.exists():
        raise FileExistsError(destination)
    master = source.resolve().as_uri() + "?mode=ro"
    destination.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=destination.parent) as temp:
        stage = Path(temp) / "maps"
        stage.mkdir()
        for name, predicate in SHARDS.items():
            build_shard(master, stage / f"pk_map_{name}.mbtiles", predicate)
        with closing(sqlite3.connect(master, uri=True)) as db:
            for name in SHARDS:
                uri = (stage / f"pk_map_{name}.mbtiles").resolve().as_uri() + "?mode=ro"
                db.execute(f"ATTACH DATABASE ? AS {name}", (uri,))
            native = " UNION ALL ".join(f"SELECT {KEY} FROM {name}.tiles" for name in SHARDS)
            bad = db.execute(f"""
                SELECT 1 FROM main.pk_coverage_fallback AS f
                LEFT JOIN ({native}) AS t ON (t.zoom_level,t.tile_column,t.tile_row)
                   = (f.source_zoom,f.source_column,f.source_row)
                WHERE t.zoom_level IS NULL OR f.source_zoom >= f.zoom_level
                   OR (f.tile_column >> (f.zoom_level-f.source_zoom)) != f.source_column
                   OR (f.tile_row >> (f.zoom_level-f.source_zoom)) != f.source_row LIMIT 1
            """).fetchone()
            if bad:
                raise ValueError("Missing or inconsistent packaged ancestor")
        stage.rename(destination)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path, help="New card maps directory")
    args = parser.parse_args()
    split(args.source, args.destination)
