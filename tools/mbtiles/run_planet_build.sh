#!/bin/bash
set -euo pipefail

work="$1"
planet="$2"
download_pid="$3"
shape_pid="$4"
tilemaker_source="$5"
project_config="$6"
tilemaker="$7"
osmium="$8"
output="$9"
shift 9
coverage=("$@")

wait_for() {
    local job_pid="$1"
    while kill -0 "$job_pid" 2>/dev/null; do sleep 30; done
}

printf '%s Waiting for verified OSM planet and reference polygons\n' "$(date -u +%FT%TZ)"
wait_for "$download_pid"
wait_for "$shape_pid"
test -s "$planet"
test -x "$tilemaker"
for required in     coastline/water_polygons.shp     landcover/ne_10m_urban_areas/ne_10m_urban_areas.shp     landcover/ne_10m_antarctic_ice_shelves_polys/ne_10m_antarctic_ice_shelves_polys.shp     landcover/ne_10m_glaciated_areas/ne_10m_glaciated_areas.shp; do
    test -s "$tilemaker_source/$required"
done
optimized="$work/planet-optimized.osm.pbf"
if [ ! -s "$optimized" ]; then
    printf '%s Optimizing the planet input\n' "$(date -u +%FT%TZ)"
    "$osmium" cat -f pbf "$planet" -o "$work/planet-optimizing.osm.pbf" --overwrite
    mv "$work/planet-optimizing.osm.pbf" "$optimized"
fi
vector="$work/planet.pmtiles"
if [ ! -s "$vector" ]; then
    printf '%s Building Pilot Kit MVT\n' "$(date -u +%FT%TZ)"
    (
        cd "$tilemaker_source"
        "$tilemaker" --input "$optimized" --config "$project_config" \
            --process process.lua --output "$work/planet-building.pmtiles"
    )
    mv "$work/planet-building.pmtiles" "$vector"
fi
printf '%s Packaging and checking the tile index\n' "$(date -u +%FT%TZ)"
python3 tools/mbtiles/build_vector_package.py --coverage "${coverage[@]}" \
    --source "$vector" --output "$output"
