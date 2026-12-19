"""Select Web Mercator tiles intersecting geodesic runway buffers."""
import csv
import math
from collections import Counter
from pathlib import Path

EARTH_KM = 6371.0088
MAX_LAT = math.atan(math.sinh(math.pi))
OPEN_AIRPORT_TYPES = {"small_airport", "medium_airport", "large_airport", "heliport", "seaplane_base", "balloonport"}


def point(row, prefix):
    lat, lon = row[prefix + "latitude_deg"], row[prefix + "longitude_deg"]
    if not lat or not lon:
        return None
    lat, lon = float(lat), float(lon)
    if not (-90 <= lat <= 90 and -180 <= lon <= 180):
        raise ValueError(f"Invalid geographic point: {lat}, {lon}")
    return math.radians(lat), math.radians(lon)


def centers(a, b, radius):
    """A tight conservative cover of the spherical capsule (at most 0.84 m excess at 150 km)."""
    def vector(p):
        lat, lon = p
        return math.cos(lat)*math.cos(lon), math.cos(lat)*math.sin(lon), math.sin(lat)

    u, v = vector(a), vector(b)
    angle = math.acos(max(-1, min(1, sum(i*j for i, j in zip(u, v)))))
    if angle < 1e-9:
        yield *a, radius
        return
    steps = max(1, math.ceil(angle*EARTH_KM))
    # The right spherical triangle to the nearest sample has legs <=radius and <=half-step.
    enlarged = math.acos(math.cos(radius)*math.cos(angle/(2*steps)))
    for k in range(steps+1):
        t = k/steps
        left = math.sin(angle*(1-t))/math.sin(angle)
        right = math.sin(angle*t)/math.sin(angle)
        x,y,z = (left*i+right*j for i,j in zip(u,v))
        yield math.atan2(z,math.hypot(x,y)), math.atan2(y,x), enlarged


def cover(airports_path, runways_path, radius_km, z):
    n = 1 << z
    rows = [0]*n
    edges = [math.atan(math.sinh(math.pi*(1-2*y/n))) for y in range(n+1)]
    radius = radius_km/EARTH_KM
    if not 0 < radius < math.pi/2:
        raise ValueError("Runway radius must be positive and below a quarter circumference")

    def row(lat):
        clip = min(MAX_LAT, max(-MAX_LAT, lat))
        return max(0,min(n-1,math.floor(n*(1-math.asinh(math.tan(clip))/math.pi)/2)))

    def add(lat, lon, r):
        c, s, cr = math.cos(lat), math.sin(lat), math.cos(r)
        peak = math.asin(max(-1,min(1,s/cr)))
        for y in range(row(lat+r), row(lat-r)+1):
            if edges[y] < lat-r or edges[y+1] > lat+r:
                continue
            at = max(edges[y+1], min(peak,edges[y]))
            k = (cr-s*math.sin(at))/max(1e-15,c*math.cos(at))
            width = math.acos(max(-1,min(1,k)))
            x0 = math.floor((math.pi+lon-width)*n/math.tau)
            x1 = math.floor((math.pi+lon+width)*n/math.tau)
            length = min(n,x1-x0+1)
            start = x0 % n
            first = min(length,n-start)
            rows[y] |= ((1<<first)-1)<<start
            rows[y] |= (1<<(length-first))-1

    with Path(airports_path).open() as f:
        airports = {r['id']: point(r,'') for r in csv.DictReader(f) if r['type'] in OPEN_AIRPORT_TYPES}
    used, fallback = set(),set()
    stats = Counter()
    with Path(runways_path).open() as f:
        for r in csv.DictReader(f):
            aid = r['airport_ref']
            if aid not in airports or r['closed'] != '0':
                continue
            used.add(aid)
            a,b = point(r,'le_'),point(r,'he_')
            if a is None or b is None:
                fallback.add(aid)
                stats['runways_missing_endpoint'] += 1
                continue
            for lat,lon,rad in centers(a,b,radius):
                add(lat,lon,rad)
            stats['runways_with_endpoints'] += 1
    # Open airports without runway records get the requested center fallback, too.
    fallback.update(airports.keys()-used)
    for aid in fallback:
        if airports[aid] is None:
            raise ValueError(f"No reference point for airport ID {aid}")
        add(*airports[aid],radius)
    stats.update(airports=len(airports), airports_center_fallback=len(fallback),
                 selected_tiles=sum(r.bit_count() for r in rows))
    return rows,dict(stats)


if __name__ == "__main__":
    import argparse
    import json
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("airports",type=Path)
    parser.add_argument("runways",type=Path)
    parser.add_argument("destination",type=Path)
    parser.add_argument("--radius-km",required=True,type=float)
    args=parser.parse_args()
    args.destination.mkdir(exist_ok=True,parents=True)
    for zoom in (13,14):
        rows,stats=cover(args.airports,args.runways,args.radius_km,zoom)
        target=args.destination/f"runways-z{zoom}.bits"
        with target.with_suffix(".partial").open("wb") as f:
            for row in rows:
                f.write(row.to_bytes((1<<zoom)//8,"little"))
        target.with_suffix(".partial").replace(target)
        print(json.dumps(dict(zoom=zoom,radius_km=args.radius_km,**stats)),flush=True)
