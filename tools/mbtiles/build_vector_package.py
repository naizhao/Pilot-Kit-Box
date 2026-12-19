"""Repackage same-source MVT using the union of existing PMTiles tile keys."""
import argparse
from collections import Counter
import gzip
import hashlib
import itertools
import json
import mmap
from pathlib import Path
import sqlite3

from compact_mvt import compact_tile
from pmtiles.reader import Reader
from pmtiles.tile import Compression, TileType, deserialize_directory, tileid_to_zxy


def entries(read, header, offset, length):
    for entry in deserialize_directory(read(offset, length)):
        if entry.run_length:
            yield entry
        else:
            yield from entries(
                read, header, header["leaf_directory_offset"] + entry.offset, entry.length
            )


def archive_keys(path):
    with path.open("rb") as file:
        def read(offset, length):
            file.seek(offset)
            return file.read(length)

        header = Reader(read).header()
        keys = {
            tile_id
            for entry in entries(read, header, header["root_offset"], header["root_length"])
            for tile_id in range(entry.tile_id, entry.tile_id + entry.run_length)
        }
        if len(keys) != header["addressed_tiles_count"]:
            raise ValueError("Coverage archive key count disagrees with its header")
        bounds = tuple(header[key] / 10**7 for key in (
            "min_lon_e7", "min_lat_e7", "max_lon_e7", "max_lat_e7"
        ))
        return keys, bounds


def coordinates(tile_id):
    z, x, y = tileid_to_zxy(tile_id)
    return z, x, (1 << z) - 1 - y


def selected_tiles(read, header, keys):
    requested = iter(sorted(keys))
    current = next(requested, None)
    for entry in entries(read, header, header["root_offset"], header["root_length"]):
        while current is not None and current < entry.tile_id:
            yield current, None, 0
            current = next(requested, None)
        end = entry.tile_id + entry.run_length
        if current is None:
            break
        if current >= end:
            continue
        tile = read(header["tile_data_offset"] + entry.offset, entry.length)
        if header["tile_compression"] == Compression.NONE:
            pbf_size = len(tile)
            tile = gzip.compress(tile, mtime=0)
        else:
            pbf_size = len(gzip.decompress(tile))
        while current is not None and current < end:
            yield current, tile, pbf_size
            current = next(requested, None)
    if current is not None:
        for missing in itertools.chain((current,), requested):
            yield missing, None, 0


def prepare(db, identity):
    with db:
        db.execute("CREATE TABLE IF NOT EXISTS build_state (identity TEXT NOT NULL)")
        row = db.execute("SELECT identity FROM build_state").fetchone()
        if row is None:
            db.execute("INSERT INTO build_state VALUES (?)", (identity,))
        elif row[0] != identity:
            raise ValueError("Partial output belongs to different input archives")
        db.execute("CREATE TABLE IF NOT EXISTS metadata (name TEXT PRIMARY KEY, value TEXT)")
        db.execute("""
            CREATE TABLE IF NOT EXISTS tiles (
                zoom_level INTEGER, tile_column INTEGER, tile_row INTEGER, tile_data BLOB,
                PRIMARY KEY (zoom_level, tile_column, tile_row)
            ) WITHOUT ROWID
        """)


# The V5 ESP32-P4 reader uses signed 32-bit file offsets (pk_mbtiles.h).
V5_MAX_FILE_BYTES = (1 << 31) - 1
V5_MAX_TILE_BYTES = 1024 * 1024
V5_MAX_PBF_BYTES = 4 * 1024 * 1024


def v5_tile_size_issues(compressed_size, pbf_size):
    if compressed_size > V5_MAX_TILE_BYTES:
        yield "compressed_over_limit"
    if pbf_size > V5_MAX_PBF_BYTES:
        yield "decompressed_over_limit"


def v5_file_size_status(size):
    if size > V5_MAX_FILE_BYTES:
        return f"V5 SD card: cannot use this file directly (limit {V5_MAX_FILE_BYTES} bytes)"
    return f"V5 SD card: file size within limit ({V5_MAX_FILE_BYTES} bytes)"


def verify_tiles(db):
    sql = "SELECT zoom_level, tile_column, tile_row, tile_data FROM tiles"
    repaired = []
    for count, (z, x, tms_y, blob) in enumerate(db.execute(sql), 1):
        raw_size = len(gzip.decompress(blob))
        if len(blob) > V5_MAX_TILE_BYTES:
            compact = compact_tile(blob)
            if tuple(v5_tile_size_issues(len(compact), len(gzip.decompress(compact)))):
                raise ValueError(f"Cannot losslessly fit tile {(z, x, tms_y)}")
            repaired.append((compact, z, x, tms_y))
            print(f"Repacked XYZ {(z, x, (1 << z) - 1 - tms_y)}: {len(blob)} -> {len(compact)}", flush=True)
        elif raw_size > V5_MAX_PBF_BYTES:
            raise ValueError(f"Uncompressed tile exceeds firmware limit: {(z, x, tms_y)}")
        if count % 100000 == 0:
            print(f"Checked gzip integrity and size of {count} tiles", flush=True)
    with db:
        db.executemany("UPDATE tiles SET tile_data=? WHERE zoom_level=? AND tile_column=? AND tile_row=?", repaired)


def record_fallbacks(db, missing, actual):
    rows = []
    depths = Counter()
    for z, x, tms_y in sorted(missing):
        for depth in range(1, z + 1):
            parent = (z - depth, x >> depth, tms_y >> depth)
            if parent in actual:
                rows.append((z, x, tms_y, *parent))
                depths[depth] += 1
                break
        else:
            raise ValueError(f"No packaged ancestor for TMS {(z, x, tms_y)}")
    with db:
        db.execute("""CREATE TABLE IF NOT EXISTS pk_coverage_fallback (
            zoom_level INTEGER, tile_column INTEGER, tile_row INTEGER,
            source_zoom INTEGER, source_column INTEGER, source_row INTEGER,
            PRIMARY KEY (zoom_level, tile_column, tile_row)
        ) WITHOUT ROWID""")
        db.execute("DELETE FROM pk_coverage_fallback")
        db.executemany("INSERT INTO pk_coverage_fallback VALUES (?,?,?,?,?,?)", rows)
    print(f"Coverage: {len(actual)} native tiles, {len(rows)} reachable via packaged ancestors; "
          f"depths={dict(sorted(depths.items()))}", flush=True)


def build(source, output, keys, bounds, ancestor_coverage=False):
    partial = output.with_suffix(output.suffix + ".partial")
    if output.exists():
        raise FileExistsError("Final output already exists")
    expected = set(map(coordinates, keys))
    zooms = Counter(key[0] for key in expected)
    key_hash = hashlib.sha256()
    for key in sorted(keys):
        key_hash.update(key.to_bytes(8, "little"))
    stat = source.stat()
    identity = json.dumps((stat.st_dev, stat.st_ino, stat.st_size, stat.st_mtime_ns, key_hash.hexdigest(), bounds))
    with source.open("rb") as file, mmap.mmap(file.fileno(), 0, access=mmap.ACCESS_READ) as mapped:
        def read(offset, length):
            return mapped[offset:offset + length]

        reader = Reader(read)
        header = reader.header()
        if header["tile_type"] != TileType.MVT or header["tile_compression"] not in (
            Compression.NONE, Compression.GZIP
        ):
            raise ValueError("Expected a gzip or uncompressed PMTiles MVT source")
        metadata = reader.metadata()
        layers = metadata.get("vector_layers")
        if not layers and "json" in metadata:
            layers = json.loads(metadata["json"]).get("vector_layers")
        if not metadata.get("name") or not isinstance(layers, list) or not layers:
            raise ValueError("Vector source is missing required tileset/schema metadata")
        for layer in layers:
            if not isinstance(layer.get("id"), str) or not isinstance(layer.get("fields"), dict):
                raise ValueError("Source has invalid vector layer metadata")
            layer.pop("minzoom", None)
            layer.pop("maxzoom", None)
        with sqlite3.connect(partial) as db:
            prepare(db, identity)
            existing = set(db.execute("SELECT zoom_level, tile_column, tile_row FROM tiles"))
            if existing - expected:
                raise ValueError("Partial output has tiles outside the coverage contract")
            db.execute("CREATE TABLE IF NOT EXISTS v5_tile_size_check (report TEXT NOT NULL)")
            saved = db.execute("SELECT report FROM v5_tile_size_check").fetchone()
            report = json.loads(saved[0]) if saved else {
                "compressed_over_limit": {"count": 0, "examples": []},
                "decompressed_over_limit": {"count": 0, "examples": []},
                "unique_tiles_over_limit": 0,
            }
            # An older partial database has tiles but no saved audit. Re-read its
            # source once so those tiles are included in the totals.
            remaining = {key for key in keys if coordinates(key) not in existing}
            if saved is None:
                remaining = keys
            missing = set()
            missing_examples = {}
            stream = selected_tiles(read, header, remaining)
            completed = len(existing)
            for batch in iter(lambda: list(itertools.islice(stream, 4096)), []):
                rows = []
                for key, tile, pbf_size in batch:
                    zxy = coordinates(key)
                    if tile is None:
                        missing.add(zxy)
                        missing_examples.setdefault(zxy[0], tileid_to_zxy(key))
                    else:
                        if zxy not in existing:
                            rows.append((*zxy, tile))
                        issues = tuple(v5_tile_size_issues(len(tile), pbf_size))
                        if issues:
                            report["unique_tiles_over_limit"] += 1
                        for issue in issues:
                            result = report[issue]
                            result["count"] += 1
                            if len(result["examples"]) < 5:
                                result["examples"].append({
                                    "xyz": tileid_to_zxy(key),
                                    "compressed_bytes": len(tile),
                                    "decompressed_bytes": pbf_size,
                                })
                with db:
                    db.executemany("INSERT INTO tiles VALUES (?,?,?,?)", rows)
                    if saved is not None or not existing:
                        db.execute("DELETE FROM v5_tile_size_check")
                        db.execute("INSERT INTO v5_tile_size_check VALUES (?)", (json.dumps(report),))
                completed += len(rows)
                print(f"Stored {completed}/{len(keys)} tiles", flush=True)
            if saved is None and existing:
                with db:
                    db.execute("INSERT INTO v5_tile_size_check VALUES (?)", (json.dumps(report),))
            print(f"V5 tile size report: {json.dumps(report, sort_keys=True)}", flush=True)
            if missing and not ancestor_coverage:
                raise ValueError(
                    f"Source missing {len(missing)} required tiles by zoom: {dict(Counter(z for z, _, _ in missing))}; "
                    f"example XYZ per zoom: {missing_examples}"
                )
            actual = set(db.execute("SELECT zoom_level, tile_column, tile_row FROM tiles"))
            if actual != expected - missing or db.execute("PRAGMA integrity_check").fetchone() != ("ok",):
                raise ValueError("MBTiles integrity or coverage validation failed")
            verify_tiles(db)
            if ancestor_coverage:
                record_fallbacks(db, missing, actual)
            rows = {
                "name": metadata["name"], "format": "pbf", "type": "baselayer",
                "minzoom": str(min(zooms)), "maxzoom": str(max(zooms)),
                "bounds": ",".join(map(str, bounds)), "json": json.dumps({"vector_layers": layers}),
            }
            for key in ("attribution", "description", "version"):
                if key in metadata:
                    rows[key] = str(metadata[key])
            with db:
                db.executemany("INSERT OR REPLACE INTO metadata VALUES (?,?)", rows.items())
                db.execute("UPDATE v5_tile_size_check SET report=?", (json.dumps({
                    "compressed_over_limit": {"count": 0, "examples": []},
                    "decompressed_over_limit": {"count": 0, "examples": []},
                    "unique_tiles_over_limit": 0}),))
    partial.rename(output)
    size = output.stat().st_size
    print(
        f"Standard MBTiles published locally: {len(actual)} native rows; {len(keys)} requested coordinates across "
        f"{dict(sorted(zooms.items()))}; {size} bytes", flush=True
    )
    print(v5_file_size_status(size), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--coverage", type=Path, required=True, nargs="+")
    parser.add_argument("--source", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--ancestor-coverage", action="store_true",
                        help="Verify source-sparse coordinates resolve to an exact tile in this package")
    args = parser.parse_args()
    if bool(args.source) != bool(args.output):
        parser.error("--source and --output are required together")
    keys = set()
    boxes = []
    for path in args.coverage:
        archive, bounds = archive_keys(path)
        keys.update(archive)
        boxes.append(bounds)
        print(f"{path.name}: {len(archive)} tile keys", flush=True)
    counts = Counter(tileid_to_zxy(key)[0] for key in keys)
    print(f"Union: {len(keys)} tile keys, {dict(sorted(counts.items()))}", flush=True)
    if args.source:
        bounds = (
            min(box[0] for box in boxes), min(box[1] for box in boxes),
            max(box[2] for box in boxes), max(box[3] for box in boxes),
        )
        build(args.source, args.output, keys, bounds, args.ancestor_coverage)


if __name__ == "__main__":
    main()
