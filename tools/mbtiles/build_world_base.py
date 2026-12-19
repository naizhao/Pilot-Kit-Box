"""Build size-bounded V5 card shards from a validated global PMTiles MVT archive."""
import argparse
import gzip
import json
import mmap
from pathlib import Path
import shutil
import sqlite3

from pmtiles.reader import Reader
from pmtiles.tile import Compression, TileType, tileid_to_zxy

from build_vector_package import entries
from compact_mvt import compact_tile
from split_card_package import bounds, MAX_FILE_BYTES

# Leave room for a full batch of new rows and its SQLite bookkeeping.
TARGET_BYTES = 1900 * 1024 * 1024
BATCH_BYTES = 8 * 1024 * 1024


def create_shard(path, template):
    if path.exists():
        raise FileExistsError(path)
    db = sqlite3.connect(path, uri=True)
    db.execute("PRAGMA journal_mode=MEMORY")
    db.execute("PRAGMA cache_size=-65536")
    db.execute("ATTACH ? AS template", (template.resolve().as_uri() + "?mode=ro",))
    for table in ("tiles", "metadata"):
        schema, = db.execute("SELECT sql FROM template.sqlite_master WHERE name=?",
                             (table,)).fetchone()
        db.execute(schema)
    db.execute("INSERT INTO main.metadata SELECT * FROM template.metadata")
    return db


def publish(db, partial, zoom, expected):
    result = db.execute("SELECT count(*),min(zoom_level),max(zoom_level) FROM main.tiles").fetchone()
    if result != (expected, zoom, zoom):
        raise ValueError(f"Unexpected shard contents: {result}")
    db.executemany("INSERT OR REPLACE INTO main.metadata VALUES (?,?)",
                   [("bounds", bounds(db)), ("minzoom", str(zoom)), ("maxzoom", str(zoom))])
    db.commit()
    if db.execute("PRAGMA main.integrity_check").fetchone() != ("ok",):
        raise ValueError(f"Corrupt shard: {partial.name}")
    db.close()
    if partial.stat().st_size > MAX_FILE_BYTES:
        raise ValueError(f"Shard exceeds V5 limit: {partial.name}")
    destination = partial.with_suffix(".mbtiles")
    if destination.exists():
        raise FileExistsError(destination)
    partial.rename(destination)
    print(f"Published {destination.name}: {expected} tiles, {destination.stat().st_size} bytes", flush=True)


def build(src, overview, destination):
    destination.mkdir(exist_ok=False, parents=True)
    shutil.copyfile(overview, destination / "pk_map_global.mbtiles")
    with src.open("rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as mm:
        def read(offset, length):
            return mm[offset:offset+length]

        h = Reader(read).header()
        if h["tile_type"] != TileType.MVT or h["tile_compression"] != Compression.GZIP:
            raise ValueError("Expected a gzip MVT source")
        shard = 0
        db = None
        batch = []
        batch_bytes = total_rows = shard_rows = 0
        current_zoom = None
        lower, upper = (4**10 - 1)//3, (4**13 - 1)//3

        def flush():
            nonlocal shard_rows, batch_bytes
            if batch:
                db.executemany("INSERT INTO main.tiles VALUES (?,?,?,?)", batch)
                shard_rows += len(batch)
                batch.clear()
                batch_bytes = 0

        for entry in entries(read, h, h["root_offset"], h["root_length"]):
            start = max(lower, entry.tile_id)
            end = min(upper, entry.tile_id + entry.run_length)
            if entry.tile_id >= upper:
                break
            if start >= end:
                continue
            blob = read(h["tile_data_offset"] + entry.offset, entry.length)
            if len(blob) > 1024**2:
                blob = compact_tile(blob)
            if len(blob) > 1024**2 or len(gzip.decompress(blob)) > 4*1024**2:
                raise ValueError(f"V5 tile size exceeded at tile ID {start}")
            for key in range(start, end):
                z, x, y = tileid_to_zxy(key)
                if db is not None and z != current_zoom:
                    flush()
                    publish(db, partial, current_zoom, shard_rows)
                    db = None
                if db is None:
                    shard += 1
                    current_zoom = z
                    shard_rows = 0
                    partial = destination / f"pk_world_z{z}_{shard:02}.partial"
                    db = create_shard(partial, overview)
                batch.append((z, x, (1 << z)-1-y, blob))
                batch_bytes += len(blob)
                total_rows += 1
                if batch_bytes >= BATCH_BYTES or len(batch) >= 4096:
                    flush()
                    if db.execute("PRAGMA page_count").fetchone()[0] * db.execute("PRAGMA page_size").fetchone()[0] >= TARGET_BYTES:
                        publish(db, partial, current_zoom, shard_rows)
                        db = None
                if total_rows % 100000 == 0:
                    print(f"Stored {total_rows} world detail tiles", flush=True)
        if db is not None:
            flush()
            publish(db, partial, current_zoom, shard_rows)
    print(f"World detail complete: {total_rows} native z10-12 tiles", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("source", "overview", "destination"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    build(args.source, args.overview, args.destination)
