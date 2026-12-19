"""Stream source-native features into regional V5 airport-detail MBTiles."""
import argparse
import gzip
import json
import mmap
import sqlite3
from pathlib import Path
from functools import lru_cache

from pmtiles.reader import Reader
from pmtiles.tile import Compression, TileType, deserialize_directory, tileid_to_zxy

from build_world_base import BATCH_BYTES, TARGET_BYTES, publish
from compact_mvt import compact_tile

REGION_ZOOM = 3
LOCAL_ORDER = [tileid_to_zxy((4**4 - 1)//3 + i)[1:] for i in range(256)]


def directory_entries(read, header, lo, hi):
    def descend(offset, length):
        directory = deserialize_directory(read(offset,length))
        for i,e in enumerate(directory):
            if e.tile_id >= hi:
                break
            if e.run_length:
                if e.tile_id + e.run_length > lo:
                    yield e
            else:
                if i+1 < len(directory) and directory[i+1].tile_id <= lo:
                    continue
                yield from descend(header['leaf_directory_offset']+e.offset,e.length)
    yield from descend(header['root_offset'],header['root_length'])


def selected_coordinates(mask, zoom):
    stride = (1<<zoom)//8
    first = (4**zoom - 1)//3

    @lru_cache(maxsize=2)
    def block(start):
        _,x0,y0=tileid_to_zxy(first+start)
        _,x1,y1=tileid_to_zxy(first+start+255)
        xmin,ymin=x0 & ~15,y0 & ~15
        bits=[int.from_bytes(mask[(ymin+i)*stride+xmin//8:(ymin+i)*stride+xmin//8+2],"little") for i in range(16)]
        if not any(bits):
            return ()
        if x0!=x1:
            dx,dy = (x1-x0)//15, 1 if y0==ymin else -1
            cells = ((x0+dx*u,y0+dy*v) for u,v in LOCAL_ORDER)
        else:
            dx,dy = 1 if x0==xmin else -1,(y1-y0)//15
            cells = ((x0+dx*v,y0+dy*u) for u,v in LOCAL_ORDER)
        return [(x,y) if bits[y-ymin] & (1<<(x-xmin)) else None for x,y in cells]

    def select(start,end):
        offset=start-first
        stop=end-first
        while offset<stop:
            base=offset & ~255
            cells=block(base)
            until=min(stop,base+256)
            if cells:
                yield from filter(None,cells[offset-base:until-base])
            offset=until
    return select


def create(path,template):
    if path.exists():
        raise FileExistsError(path)
    db=sqlite3.connect(path,uri=True)
    db.execute("PRAGMA journal_mode=MEMORY")
    db.execute("PRAGMA cache_size=-65536")
    db.execute("ATTACH DATABASE ? AS src",(template.resolve().as_uri()+"?mode=ro",))
    db.execute(db.execute("SELECT sql FROM src.sqlite_master WHERE name='metadata'").fetchone()[0])
    db.execute("INSERT INTO main.metadata SELECT * FROM src.metadata")
    db.execute("CREATE TABLE images(id INTEGER PRIMARY KEY,tile_data BLOB NOT NULL)")
    db.execute("""CREATE TABLE map(zoom_level INTEGER,tile_column INTEGER,tile_row INTEGER,id INTEGER NOT NULL,
                 PRIMARY KEY(zoom_level,tile_column,tile_row)) WITHOUT ROWID""")
    db.execute("""CREATE VIEW tiles AS SELECT m.zoom_level,m.tile_column,m.tile_row,i.tile_data
                  FROM map m JOIN images i ON m.id=i.id""")
    db.commit()
    return db


def build(src,template,coverage,destination,region_only=None,zooms=(13,14),region_zoom=REGION_ZOOM):
    destination.mkdir(parents=True,exist_ok=True)
    with src.open('rb') as f,mmap.mmap(f.fileno(),0,access=mmap.ACCESS_READ) as mm:
        def read(offset,length):
            return mm[offset:offset+length]
        h=Reader(read).header()
        if h['tile_type']!=TileType.MVT or h['tile_compression']!=Compression.GZIP:
            raise ValueError("Expected gzipped MVT source")
        for zoom in zooms:
            mask=(coverage/f"runways-z{zoom}.bits").read_bytes()
            if len(mask)!=4**zoom//8:
                raise ValueError("Wrong mask size")
            select=selected_coordinates(mask,zoom)
            region_len=4**(zoom-region_zoom)
            base=(4**zoom-1)//3
            for region in range(4**region_zoom):
                if region_only is not None and region!=region_only:
                    continue
                _,rx,ry=tileid_to_zxy((4**region_zoom-1)//3+region)
                prefix=f"pk_air_z{zoom}_r{rx}_{ry}"
                receipt=destination/(prefix+'.json')
                if receipt.exists():
                    continue
                lo=base+region_len*region
                hi=lo+region_len
                shard=rows=total=0
                batch=[]
                images={}
                pending_bytes=0
                db=None
                output=[]
                def finish():
                    nonlocal db
                    if db is None:
                        return
                    publish(db,path,zoom,rows)
                    final=path.with_suffix('.mbtiles')
                    output.append(dict(file=final.name,tiles=rows,bytes=final.stat().st_size))
                    db=None
                def flush():
                    nonlocal pending_bytes,rows
                    db.executemany('INSERT OR IGNORE INTO images VALUES (?,?)',images.items())
                    db.executemany('INSERT INTO map VALUES (?,?,?,?)',batch)
                    rows+=len(batch)
                    images.clear()
                    batch.clear()
                    pending_bytes=0
                    if db.execute('PRAGMA page_count').fetchone()[0]*db.execute('PRAGMA page_size').fetchone()[0]>=TARGET_BYTES:
                        finish()

                for e in directory_entries(read,h,lo,hi):
                    blob=None
                    for x,y in select(max(lo,e.tile_id),min(hi,e.tile_id+e.run_length)):
                        if db is None:
                            rows=0
                            shard+=1
                            path=destination/f"{prefix}_{shard:02}.partial"
                            db=create(path,template)
                        if blob is None:
                            blob=read(h['tile_data_offset']+e.offset,e.length)
                            if len(blob)>1024**2:
                                blob=compact_tile(blob)
                            if len(blob)>1024**2 or len(gzip.decompress(blob))>4*1024**2:
                                raise ValueError(f"Oversize airport tile: {zoom}/{x}/{y}")
                        if e.offset not in images:
                            images[e.offset]=blob
                            pending_bytes+=len(blob)
                        batch.append((zoom,x,(1<<zoom)-1-y,e.offset))
                        total+=1
                        if len(batch)>=4096 or pending_bytes>=BATCH_BYTES:
                            flush()
                        if total%250000==0:
                            print(f"{prefix}: {total} native tiles",flush=True)
                if batch:
                    flush()
                finish()
                temporary=receipt.with_suffix('.json.partial')
                temporary.write_text(json.dumps(dict(zoom=zoom,region=[rx,ry],native=total,files=output)))
                temporary.replace(receipt)
                print(f"Region {prefix}: {total} native tiles",flush=True)


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    for name in ("source","template","coverage","destination"):
        parser.add_argument(name,type=Path)
    parser.add_argument("--region",type=int)
    args=parser.parse_args()
    build(args.source,args.template,args.coverage,args.destination,args.region)
