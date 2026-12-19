#!/usr/bin/env python3
"""Prune and simplify V5 MVT MBTiles for fast ESP32-P4 decoding.

Removes layers, feature classes, and tag attributes never referenced by
firmware/main/pk_mvt.c + pk_mvt_paint.inc + pk_mvt_labels.c, drops sub-pixel
micro-polygons, and simplifies redundant sub-pixel vertices while preserving
full MVT v2 spec compliance and visual fidelity.
"""
import argparse
from concurrent.futures import ProcessPoolExecutor
import gzip
import os
from pathlib import Path
import sqlite3
import time
import zlib

# Layers never rendered or labeled by V5 firmware at any zoom
ALWAYS_DROP_LAYERS = frozenset({
    "boundary",
    "housenumber",
    "water_name",
    "mountain_peak",
})

# Allowed tag keys per layer (union of pk_mvt.c and pk_mvt_labels.c)
LABEL_KEYS = frozenset({
    "class", "rank", "name:zh", "name_zh", "name:latin", "name:en",
    "name", "name:nonlatin", "iata", "ref",
})

LAYER_KEEP_KEYS = {
    "landcover": frozenset({"class"}),
    "landuse": frozenset({"class"}),
    "park": frozenset(),
    "water": frozenset({"class"}),
    "waterway": frozenset(),
    "transportation": frozenset({"class", "brunnel"}),
    "building": frozenset(),
    "aeroway": frozenset({"class", "ref"}),
    "place": LABEL_KEYS,
    "transportation_name": LABEL_KEYS,
    "aerodrome_label": LABEL_KEYS,
    "poi": LABEL_KEYS,
}

LANDCOVER_CLASSES = frozenset({"ice", "wood", "grass"})
TRANS_ALL_CLASSES = frozenset({
    "motorway", "trunk", "primary", "secondary", "tertiary",
    "minor", "service", "track", "path", "rail",
})
TRANS_NAME_CLASSES = frozenset({"motorway", "primary", "secondary", "street"})
PLACE_CLASSES = frozenset({"city", "town"})
AEROWAY_CLASSES = frozenset({"apron", "terminal", "hangar", "taxiway", "runway"})


def _varint(data: bytes, pos: int):
    num = 0
    shift = 0
    while True:
        b = data[pos]
        pos += 1
        num |= (b & 127) << shift
        if b < 128:
            return num, pos
        shift += 7


def _encode_varint(val: int) -> bytes:
    if val < 128:
        return bytes((val,))
    out = bytearray()
    while val >= 128:
        out.append((val & 127) | 128)
        val >>= 7
    out.append(val)
    return bytes(out)


def _encode_sint(v: int) -> bytes:
    return _encode_varint((v << 1) ^ (-(v < 0)))


def _packed(field_no: int, payload: bytes) -> bytes:
    return _encode_varint((field_no << 3) | 2) + _encode_varint(len(payload)) + payload


def _iter_fields(data: bytes):
    pos = 0
    n = len(data)
    while pos < n:
        start = pos
        key, pos = _varint(data, pos)
        wire = key & 7
        if wire == 0:
            val, pos = _varint(data, pos)
        elif wire == 2:
            ln, pos = _varint(data, pos)
            val = data[pos:pos + ln]
            pos += ln
        elif wire == 1:
            val = data[pos:pos + 8]
            pos += 8
        elif wire == 5:
            val = data[pos:pos + 4]
            pos += 4
        else:
            raise ValueError(f"Bad wire type {wire}")
        yield key >> 3, wire, val, data[start:pos]


def _decode_string_value(val_bytes: bytes):
    for k, w, v, _ in _iter_fields(val_bytes):
        if k == 1 and w == 2:
            return v.decode("utf-8", "replace")
    return None


def _simplify_geometry(geom: bytes, gtype: int, min_bbox: int, min_step: int):
    """Decode, filter micro-polygons, simplify sub-pixel vertices, re-encode."""
    if gtype not in (2, 3) or (min_bbox <= 0 and min_step <= 0):
        return geom

    pos = 0
    n = len(geom)
    x = 0
    y = 0
    paths = []
    cur = None

    while pos < n:
        cmd, pos = _varint(geom, pos)
        op = cmd & 7
        cnt = cmd >> 3
        if op == 7:
            if cur is not None:
                paths.append(cur)
                cur = None
            continue
        if op == 1:
            if cur is not None:
                paths.append(cur)
            cur = []
        for _ in range(cnt):
            dx, pos = _varint(geom, pos)
            dy, pos = _varint(geom, pos)
            x += (dx >> 1) ^ -(dx & 1)
            y += (dy >> 1) ^ -(dy & 1)
            cur.append((x, y))
    if cur is not None:
        paths.append(cur)

    if not paths:
        return None

    # Compute overall bbox
    if min_bbox > 0 and gtype == 3:
        minx = miny = 10**9
        maxx = maxy = -10**9
        for p in paths:
            for px, py in p:
                if px < minx: minx = px
                if px > maxx: maxx = px
                if py < miny: miny = py
                if py > maxy: maxy = py
        if (maxx - minx) < min_bbox and (maxy - miny) < min_bbox:
            return None

    # Filter & simplify individual rings/lines
    out_paths = []
    for p in paths:
        if gtype == 3:
            if len(p) < 3:
                continue
            if min_bbox > 0:
                rminx = min(pt[0] for pt in p)
                rmaxx = max(pt[0] for pt in p)
                rminy = min(pt[1] for pt in p)
                rmaxy = max(pt[1] for pt in p)
                if (rmaxx - rminx) < min_bbox and (rmaxy - rminy) < min_bbox:
                    continue
            if min_step > 0 and len(p) > 4:
                simp = [p[0]]
                lx, ly = p[0]
                for pt in p[1:]:
                    if abs(pt[0] - lx) + abs(pt[1] - ly) >= min_step:
                        simp.append(pt)
                        lx, ly = pt
                # Remove tail if too close to start
                if len(simp) > 3 and abs(simp[-1][0] - simp[0][0]) + abs(simp[-1][1] - simp[0][1]) < min_step:
                    simp.pop()
                if len(simp) < 3:
                    continue
                out_paths.append(simp)
            else:
                out_paths.append(p)
        else:
            if len(p) < 2:
                continue
            if min_step > 0 and len(p) > 2:
                simp = [p[0]]
                lx, ly = p[0]
                for pt in p[1:-1]:
                    if abs(pt[0] - lx) + abs(pt[1] - ly) >= min_step:
                        simp.append(pt)
                        lx, ly = pt
                if p[-1] != simp[-1]:
                    simp.append(p[-1])
                if len(simp) < 2:
                    continue
                out_paths.append(simp)
            else:
                out_paths.append(p)

    if not out_paths:
        return None

    # Re-encode MVT geometry
    out = bytearray()
    cx = cy = 0
    for p in out_paths:
        # MoveTo(1)
        out.append(9)
        px, py = p[0]
        out.extend(_encode_sint(px - cx))
        out.extend(_encode_sint(py - cy))
        cx, cy = px, py
        # LineTo(len-1)
        out.extend(_encode_varint(((len(p) - 1) << 3) | 2))
        for px, py in p[1:]:
            out.extend(_encode_sint(px - cx))
            out.extend(_encode_sint(py - cy))
            cx, cy = px, py
        if gtype == 3:
            out.append(15)  # ClosePath(1)
    return bytes(out)


def _allowed_trans_classes(z: int, max_native_z: int):
    """Allowed transportation classes at tile zoom z.
    Keep z+1 road classes on z=9 so global-only cards still show primary roads
    when overzoomed to z10, and keep all classes at leaf zooms (z >= max_native_z).
    """
    eff_z = 18 if z >= max_native_z else (z + 1 if z == 9 else z)
    allowed = {"motorway"}
    if eff_z >= 8:
        allowed.add("trunk")
    if eff_z >= 10:
        allowed.add("primary")
    if eff_z >= 12:
        allowed.update(("secondary", "tertiary"))
    if eff_z >= 13:
        allowed.add("rail")
    if eff_z >= 14:
        allowed.update(("minor", "service", "track", "path"))
    return allowed


def prune_mvt_bytes(raw: bytes, z: int, max_native_z: int = 12) -> bytes:
    """Prune & simplify an uncompressed MVT tile for V5 firmware."""
    eff_z = 18 if z >= max_native_z else z
    out = bytearray()

    for tag, wire, layer_bytes, orig_layer in _iter_fields(raw):
        if tag != 3 or wire != 2:
            out.extend(orig_layer)
            continue

        name = ""
        extent = 4096
        version = 2
        keys = []
        raw_vals = []
        str_vals = []
        raw_feats = []

        for k, w, v, _ in _iter_fields(layer_bytes):
            if k == 1 and w == 2:
                name = v.decode("utf-8", "replace")
            elif k == 2 and w == 2:
                raw_feats.append(v)
            elif k == 3 and w == 2:
                keys.append(v.decode("utf-8", "replace"))
            elif k == 4 and w == 2:
                raw_vals.append(v)
                str_vals.append(_decode_string_value(v))
            elif k == 5 and w == 0:
                extent = v
            elif k == 15 and w == 0:
                version = v

        # 1. Layer-level pruning
        if name in ALWAYS_DROP_LAYERS or name not in LAYER_KEEP_KEYS:
            continue
        if name == "transportation_name" and eff_z < 12:
            continue
        if name == "poi" and eff_z < 14:
            continue
        if name == "park" and eff_z < 11:
            continue
        if name == "aeroway" and eff_z < 11:
            continue
        if name == "building" and eff_z < 14:
            continue
        if name == "waterway" and eff_z < 8:
            continue
        if name == "aerodrome_label" and (eff_z < 10 or z >= 14):
            continue
        if name == "landuse" and eff_z < 6:
            continue

        keep_keys = LAYER_KEEP_KEYS[name]
        cls_key_idx = keys.index("class") if "class" in keys else -1
        brunnel_key_idx = keys.index("brunnel") if "brunnel" in keys else -1

        trans_allowed = _allowed_trans_classes(z, max_native_z) if name == "transportation" else None

        # Micro-polygon & simplification thresholds (in MVT extent units, 4096 = 256 px -> 16 units/px)
        scale_ext = extent / 4096.0
        min_bbox = 0
        min_step = 0
        if name in ("landuse", "landcover"):
            if z <= 10:
                min_bbox = int(40 * scale_ext)   # < 2.5 px bbox -> drop
                min_step = int(12 * scale_ext)   # < 0.75 px vertex step -> merge
            elif z <= 12:
                min_bbox = int(24 * scale_ext)   # < 1.5 px bbox
                min_step = int(8 * scale_ext)    # < 0.5 px vertex step
        elif name in ("water", "waterway", "transportation"):
            if z <= 10:
                min_step = int(10 * scale_ext)   # < 0.6 px vertex step
            elif z <= 12:
                min_step = int(6 * scale_ext)

        # Build compact output key/value tables
        new_keys = []
        new_key_map = {}
        new_vals = []
        new_val_map = {}  # old_val_idx -> new_val_idx

        def intern_key(old_idx: int) -> int:
            kname = keys[old_idx]
            idx = new_key_map.get(kname)
            if idx is None:
                idx = len(new_keys)
                new_key_map[kname] = idx
                new_keys.append(kname.encode("utf-8"))
            return idx

        def intern_val(old_idx: int) -> int:
            idx = new_val_map.get(old_idx)
            if idx is None:
                idx = len(new_vals)
                new_val_map[old_idx] = idx
                new_vals.append(raw_vals[old_idx])
            return idx

        kept_feats = []
        for ft in raw_feats:
            gtype = 0
            tags_bytes = b""
            geom_bytes = b""
            for fk, fw, fv, _ in _iter_fields(ft):
                if fk == 2 and fw == 2:
                    tags_bytes = fv
                elif fk == 3 and fw == 0:
                    gtype = fv
                elif fk == 4 and fw == 2:
                    geom_bytes = fv

            if not geom_bytes or gtype not in (1, 2, 3):
                continue

            # Parse tags & check class filter
            tag_pairs = []
            cls_str = None
            pos = 0
            tn = len(tags_bytes)
            while pos < tn:
                tk, pos = _varint(tags_bytes, pos)
                tv, pos = _varint(tags_bytes, pos)
                if tk >= len(keys) or tv >= len(raw_vals):
                    continue
                if tk == cls_key_idx:
                    cls_str = str_vals[tv]
                kname = keys[tk]
                if kname in keep_keys:
                    # For transportation brunnel, only "bridge" is used by pk_mvt.c
                    if name == "transportation" and tk == brunnel_key_idx and str_vals[tv] != "bridge":
                        continue
                    tag_pairs.append((tk, tv))

            # Feature-level class/geometry pruning
            if name == "landcover":
                if gtype != 3 or cls_str not in LANDCOVER_CLASSES:
                    continue
            elif name == "landuse":
                if gtype != 3:
                    continue
                if eff_z < 8 and cls_str in ("residential", "commercial", "industrial"):
                    continue
            elif name == "water":
                if gtype == 1:
                    continue
                if eff_z < 6 and cls_str != "ocean":
                    continue
            elif name == "transportation":
                if gtype < 2 or cls_str not in trans_allowed:
                    continue
            elif name == "transportation_name":
                if gtype != 2 or cls_str not in TRANS_NAME_CLASSES:
                    continue
            elif name == "place":
                if gtype != 1 or cls_str not in PLACE_CLASSES:
                    continue
                if eff_z < 14 and cls_str == "town":
                    continue
            elif name == "poi":
                if gtype != 1:
                    continue
                if z < 14 and cls_str not in ("aerodrome", "airport"):
                    continue
            elif name == "aeroway":
                if gtype < 2 or cls_str not in AEROWAY_CLASSES:
                    continue
            elif name == "park":
                if gtype != 3:
                    continue
            elif name == "building":
                if gtype != 3:
                    continue

            # Geometry simplification & micro-polygon drop
            new_geom = _simplify_geometry(geom_bytes, gtype, min_bbox, min_step)
            if not new_geom:
                continue

            # Rebuild feature bytes
            fb = bytearray()
            if tag_pairs:
                tb = bytearray()
                for tk, tv in tag_pairs:
                    tb.extend(_encode_varint(intern_key(tk)))
                    tb.extend(_encode_varint(intern_val(tv)))
                fb.extend(_packed(2, bytes(tb)))
            fb.append(24)  # tag=3, wire=0 (type)
            fb.append(gtype)
            fb.extend(_packed(4, new_geom))
            kept_feats.append(bytes(fb))

        if not kept_feats:
            continue

        # Rebuild layer bytes
        lb = bytearray()
        lb.extend(_encode_varint((15 << 3) | 0))
        lb.extend(_encode_varint(version))
        lb.extend(_packed(1, name.encode("utf-8")))
        for fb in kept_feats:
            lb.extend(_packed(2, fb))
        for kb in new_keys:
            lb.extend(_packed(3, kb))
        for vb in new_vals:
            lb.extend(_packed(4, vb))
        if extent != 4096:
            lb.extend(_encode_varint((5 << 3) | 0))
            lb.extend(_encode_varint(extent))
        out.extend(_packed(3, bytes(lb)))

    return bytes(out)


def _process_batch(args):
    batch, max_native_z, compress_level = args
    results = []
    in_gz = out_gz = in_raw = out_raw = 0
    for z, x, tms_y, blob in batch:
        in_gz += len(blob)
        raw = gzip.decompress(blob)
        in_raw += len(raw)
        pruned = prune_mvt_bytes(raw, z, max_native_z=max_native_z)
        out_raw += len(pruned)
        c = zlib.compressobj(compress_level, zlib.DEFLATED, 16 + zlib.MAX_WBITS)
        gz = c.compress(pruned) + c.flush()
        out_gz += len(gz)
        results.append((z, x, tms_y, gz))
    return results, in_gz, out_gz, in_raw, out_raw


def optimize_mbtiles(src: Path, dst: Path, max_native_z: int, workers: int, compress_level: int):
    t0 = time.time()
    if dst.exists():
        raise FileExistsError(dst)
    dst.parent.mkdir(parents=True, exist_ok=True)
    partial = dst.with_suffix(".mbtiles.partial")
    if partial.exists():
        partial.unlink()

    src_db = sqlite3.connect(src.resolve().as_uri() + "?mode=ro", uri=True)
    dst_db = sqlite3.connect(partial)
    dst_db.execute("PRAGMA journal_mode=MEMORY")
    dst_db.execute("PRAGMA synchronous=OFF")
    dst_db.execute("PRAGMA cache_size=-131072")

    for table in ("metadata", "tiles"):
        schema, = src_db.execute(
            "SELECT sql FROM sqlite_master WHERE type='table' AND name=?", (table,)
        ).fetchone()
        dst_db.execute(schema)
    meta = src_db.execute("SELECT name, value FROM metadata").fetchall()
    dst_db.executemany("INSERT INTO metadata VALUES (?, ?)", meta)
    dst_db.commit()

    total_rows, = src_db.execute("SELECT count(*) FROM tiles").fetchone()
    print(f"[{src.name}] Optimizing {total_rows} tiles (max_native_z={max_native_z}, workers={workers})...", flush=True)

    cur = src_db.execute("SELECT zoom_level, tile_column, tile_row, tile_data FROM tiles")
    BATCH_SIZE = 1024
    done = 0
    tot_in_gz = tot_out_gz = tot_in_raw = tot_out_raw = 0

    def batch_iter():
        while True:
            rows = cur.fetchmany(BATCH_SIZE)
            if not rows:
                break
            yield (rows, max_native_z, compress_level)

    with ProcessPoolExecutor(max_workers=workers) as pool:
        for res_rows, ig, og, ir, oraw in pool.map(_process_batch, batch_iter(), chunksize=1):
            dst_db.executemany("INSERT INTO tiles VALUES (?, ?, ?, ?)", res_rows)
            done += len(res_rows)
            tot_in_gz += ig
            tot_out_gz += og
            tot_in_raw += ir
            tot_out_raw += oraw
            if done % 20480 == 0 or done == total_rows:
                dst_db.commit()
                dt = time.time() - t0
                print(
                    f"[{src.name}] {done}/{total_rows} ({100*done/total_rows:.1f}%) "
                    f"gz {tot_in_gz/1e6:.1f}M->{tot_out_gz/1e6:.1f}M ({100*tot_out_gz/max(1,tot_in_gz):.0f}%) "
                    f"raw {tot_in_raw/1e6:.1f}M->{tot_out_raw/1e6:.1f}M ({100*tot_out_raw/max(1,tot_in_raw):.0f}%) "
                    f"in {dt:.1f}s",
                    flush=True,
                )

    dst_db.commit()
    ok = dst_db.execute("PRAGMA integrity_check").fetchone()
    if ok != ("ok",):
        raise RuntimeError(f"Integrity check failed for {partial}: {ok}")
    dst_db.close()
    src_db.close()
    partial.rename(dst)
    print(f"[{src.name}] DONE -> {dst} ({dst.stat().st_size/1e6:.1f} MB in {time.time()-t0:.1f}s)", flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--src-dir", type=Path, help="Input directory of .mbtiles")
    ap.add_argument("--dst-dir", type=Path, help="Output directory for optimized .mbtiles")
    ap.add_argument("--max-native-z", type=int, default=12,
                    help="Highest global native zoom (tiles below this drop higher-zoom-only layers)")
    ap.add_argument("--workers", type=int, default=max(1, (os.cpu_count() or 4) - 2))
    ap.add_argument("--compress-level", type=int, default=6)
    ap.add_argument("--test-tile", nargs=4, metavar=("MBTILES", "Z", "X", "Y_XYZ"),
                    help="Dry-run test on a single XYZ tile")
    args = ap.parse_args()

    if args.test_tile:
        path, zs, xs, ys = args.test_tile
        z, x, y = int(zs), int(xs), int(ys)
        tms_y = (1 << z) - 1 - y
        db = sqlite3.connect(path)
        row = db.execute(
            "SELECT tile_data FROM tiles WHERE zoom_level=? AND tile_column=? AND tile_row=?",
            (z, x, tms_y),
        ).fetchone()
        if not row:
            raise SystemExit(f"Tile {(z, x, y)} not found in {path}")
        raw = gzip.decompress(row[0])
        pruned = prune_mvt_bytes(raw, z, max_native_z=args.max_native_z)
        gz_out = gzip.compress(pruned, compresslevel=args.compress_level, mtime=0)
        print(f"Tile z={z} ({x},{y}):")
        print(f"  raw: {len(raw):7d} B -> {len(pruned):7d} B ({100*len(pruned)/len(raw):.1f}%)")
        print(f"  gz:  {len(row[0]):7d} B -> {len(gz_out):7d} B ({100*len(gz_out)/len(row[0]):.1f}%)")
        for tag, wire, lb, orig in _iter_fields(pruned):
            if tag != 3: continue
            nm = ""; nf = 0; ks = []
            for k, w, v, _ in _iter_fields(lb):
                if k == 1: nm = v.decode()
                elif k == 2: nf += 1
                elif k == 3: ks.append(v.decode())
            print(f"  kept layer={nm:20s} bytes={len(orig):6d} feat={nf:4d} keys={ks}")
        return

    if not args.src_dir or not args.dst_dir:
        ap.error("Need --src-dir and --dst-dir (or --test-tile)")

    files = sorted(args.src_dir.glob("*.mbtiles"))
    for f in files:
        # Detail packs (z13-14) use max_native_z=14 so z14 keeps building/aeroway/poi
        db = sqlite3.connect(f.resolve().as_uri() + "?mode=ro", uri=True)
        mz = db.execute("SELECT max(zoom_level) FROM tiles").fetchone()[0]
        db.close()
        eff_max = max(args.max_native_z, mz)
        optimize_mbtiles(f, args.dst_dir / f.name, max_native_z=eff_max,
                         workers=args.workers, compress_level=args.compress_level)


if __name__ == "__main__":
    main()
