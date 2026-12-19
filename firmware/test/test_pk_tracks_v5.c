/* V5 轨迹回放纯逻辑 host 单测：session.json 解析、会话分类、航程计算与时间格式化。
 *   cc -std=c11 -Wall -Wextra -Werror -O2 -I firmware/main -DPK_TRACKS_V5_HOST_TEST \
 *      -o /tmp/test_pk_tracks_v5 firmware/test/test_pk_tracks_v5.c firmware/main/pk_tracks_v5.c -lm \
 *      && /tmp/test_pk_tracks_v5
 */
#include "pk_tracks_v5.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int s_fail = 0;

#define CHECK(c, ...) do { \
    if (!(c)) { fprintf(stderr, "FAIL(%d): ", __LINE__); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); s_fail++; } \
} while (0)

static void test_parse_bound_session_json(void)
{
    const char *js =
        "{\n"
        "  \"seq\": 12,\n"
        "  \"fw_version\": \"0.9.0\",\n"
        "  \"device_name\": \"PilotKit-Box\",\n"
        "  \"start_ts_ms\": 4500,\n"
        "  \"wall_ts_ms\": 1796020800000,\n"
        "  \"duration_s\": 1440,\n"
        "  \"start_clock_synced\": true,\n"
        "  \"end_ts_ms\": 1444500,\n"
        "  \"counts\": {\"traffic_pos\": 4820, \"traffic_id\": 95, \"own\": 1440, \"adsb_lines\": 12000, \"own_adsb_lines\": 612},\n"
        "  \"bounds\": {\"minLat\": 23.1000000, \"maxLat\": 23.6000000, \"minLon\": 113.1000000, \"maxLon\": 113.6000000},\n"
        "  \"own_icao\": \"780A12\",\n"
        "  \"complete\": true\n"
        "}\n";

    pk_tracks_sess_meta_t m;
    CHECK(pk_tracks_parse_session_json(js, &m), "parse bound session failed");
    CHECK(m.seq == 12, "seq=%u", (unsigned)m.seq);
    CHECK(m.complete, "complete should be true");
    CHECK(m.wall_ts_ms == 1796020800000LL, "wall_ts_ms mismatch");
    CHECK(m.duration_s == 1440u, "duration_s=%lu", (unsigned long)m.duration_s);
    CHECK(m.own_records == 1440u, "own=%lu", (unsigned long)m.own_records);
    CHECK(m.traffic_pos == 4820u, "traffic_pos=%lu", (unsigned long)m.traffic_pos);
    CHECK(m.has_own_icao, "has_own_icao should be true");
    CHECK(m.own_icao[0] == 0x78 && m.own_icao[1] == 0x0A && m.own_icao[2] == 0x12, "own_icao bytes");
    CHECK(m.has_bounds && fabs(m.min_lat - 23.1) < 1e-6 && fabs(m.max_lon - 113.6) < 1e-6, "bounds");
    CHECK(pk_tracks_classify_session(&m, 18) == PK_TRK_KIND_BOUND, "should classify BOUND");
}

static void test_classify_empty_own_airspace(void)
{
    pk_tracks_sess_meta_t m;
    memset(&m, 0, sizeof(m));
    CHECK(pk_tracks_classify_session(&m, 0) == PK_TRK_KIND_EMPTY, "0/0 should be EMPTY");

    m.traffic_pos = 120;
    CHECK(pk_tracks_classify_session(&m, 6) == PK_TRK_KIND_AIRSPACE, "traffic-only should be AIRSPACE");

    m.own_records = 60;
    CHECK(pk_tracks_classify_session(&m, 6) == PK_TRK_KIND_OWN, "own+traffic without icao should be OWN");

    m.has_own_icao = true;
    m.own_records = 0;
    CHECK(pk_tracks_classify_session(&m, 6) == PK_TRK_KIND_BOUND, "bound icao + traffic should be BOUND");
}

static void test_parse_legacy_null_json(void)
{
    const char *js =
        "{\n"
        "  \"seq\": 3,\n"
        "  \"start_ts_ms\": 1000,\n"
        "  \"end_ts_ms\": -1,\n"
        "  \"counts\": {\"traffic_pos\": 0, \"traffic_id\": 0, \"own\": 0, \"adsb_lines\": 0, \"own_adsb_lines\": 0},\n"
        "  \"bounds\": null,\n"
        "  \"own_icao\": null,\n"
        "  \"complete\": false\n"
        "}\n";
    pk_tracks_sess_meta_t m;
    CHECK(pk_tracks_parse_session_json(js, &m), "parse legacy empty json failed");
    CHECK(m.seq == 3, "seq=3");
    CHECK(!m.has_own_icao, "own_icao null");
    CHECK(!m.has_bounds, "bounds null");
    CHECK(pk_tracks_classify_session(&m, 0) == PK_TRK_KIND_EMPTY, "empty legacy session");
}

static void test_distance_and_formatters(void)
{
    /* 1 degree of latitude ≈ 60.0 NM */
    double nm = pk_tracks_haversine_nm(230000000, 1130000000, 240000000, 1130000000);
    CHECK(fabs(nm - 60.04) < 0.3, "1 deg lat nm=%.3f", nm);

    char b[32];
    pk_tracks_format_duration(0, b, sizeof(b));
    CHECK(strcmp(b, "0s") == 0, "0s -> %s", b);
    pk_tracks_format_duration(125, b, sizeof(b));
    CHECK(strcmp(b, "2m05s") == 0, "2m05s -> %s", b);
    pk_tracks_format_duration(3720, b, sizeof(b));
    CHECK(strcmp(b, "1h02m") == 0, "1h02m -> %s", b);

    pk_tracks_format_wall_utc(0, b, sizeof(b));
    CHECK(b[0] == '\0', "unsynced wall_ms should produce empty string");
    pk_tracks_format_wall_utc(1735689600000LL, b, sizeof(b)); /* 2025-01-01 00:00Z */
    CHECK(strcmp(b, "01-01 00:00Z") == 0, "wall utc -> %s", b);

    pk_tracks_format_mmss(125, b, sizeof(b));
    CHECK(strcmp(b, "02:05") == 0, "mmss -> %s", b);
    pk_tracks_format_mmss(3725, b, sizeof(b));
    CHECK(strcmp(b, "1:02:05") == 0, "hmmss -> %s", b);

    pk_tracks_format_clock_hm(1735689600000LL + 8 * 3600000LL + 15 * 60000LL, b, sizeof(b));
    CHECK(strcmp(b, "08:15Z") == 0, "clock hm -> %s", b);
}

static void test_bearing_and_moments(void)
{
    /* Pure North, East, South, West bearings */
    CHECK(fabsf(pk_tracks_bearing_deg(230000000, 1130000000, 231000000, 1130000000) - 0.0f) < 1.0f, "North");
    CHECK(fabsf(pk_tracks_bearing_deg(230000000, 1130000000, 230000000, 1131000000) - 90.0f) < 1.0f, "East");
    CHECK(fabsf(pk_tracks_bearing_deg(231000000, 1130000000, 230000000, 1130000000) - 180.0f) < 1.0f, "South");
    CHECK(fabsf(pk_tracks_bearing_deg(230000000, 1131000000, 230000000, 1130000000) - 270.0f) < 1.0f, "West");

    /* Flight pattern moments: taxi -> takeoff -> climb -> peak -> descent -> landing */
    pk_tracks_moment_pt_t pts[7] = {
        {   50,    0, 2, 1 }, /* taxi */
        {  120,  600, 3, 0 }, /* takeoff roll (idx 1) */
        { 1800,  700, 4, 0 },
        { 3200,    0, 4, 0 }, /* max alt (idx 3) */
        { 1400, -600, 4, 0 },
        {  100, -400, 5, 0 }, /* landing rollout (idx 5) */
        {   50,    0, 1, 1 },
    };
    pk_tracks_moments_t m;
    pk_tracks_detect_moments(pts, 7, &m);
    CHECK(m.idx_takeoff == 1, "takeoff=%d", m.idx_takeoff);
    CHECK(m.idx_max_alt == 3, "max_alt=%d", m.idx_max_alt);
    CHECK(m.idx_landing == 5, "landing=%d", m.idx_landing);

    /* Fallback ground<->air detection when phase is unknown (ADS-B single aircraft) */
    pk_tracks_moment_pt_t adsb_pts[5] = {
        {   50,    0, 0, 1 },
        {  500,  800, 0, 0 }, /* takeoff idx 1 */
        { 4000,    0, 0, 0 }, /* max alt idx 2 */
        {  600, -700, 0, 0 },
        {   50,    0, 0, 1 }, /* landing idx 4 */
    };
    pk_tracks_detect_moments(adsb_pts, 5, &m);
    CHECK(m.idx_takeoff == 1, "adsb takeoff=%d", m.idx_takeoff);
    CHECK(m.idx_max_alt == 2, "adsb max=%d", m.idx_max_alt);
    CHECK(m.idx_landing == 4, "adsb landing=%d", m.idx_landing);
}

static void test_scan_planner_and_u64_le(void)
{
    /* Little-endian 64-bit timestamp peek */
    const uint8_t raw[8] = { 0x80, 0x9C, 0x05, 0x2F, 0xA2, 0x01, 0x00, 0x00 };
    CHECK(pk_tracks_peek_u64_le(raw) == 1796085226624ULL,
          "u64_le=%llu", (unsigned long long)pk_tracks_peek_u64_le(raw));

    /* Small file (<= 1 MiB) uses single sequential scan */
    pk_tracks_scan_plan_t p;
    pk_tracks_plan_scan(10000u, 32u, 1024u * 1024u, 512u, 64u, &p);
    CHECK(!p.use_windowed, "10k*32B should be sequential");
    CHECK(p.window_count == 1u && p.read_records == 10000u,
          "seq plan wc=%lu read=%lu", (unsigned long)p.window_count, (unsigned long)p.read_records);
    CHECK(pk_tracks_window_start_rec(&p, 123u, 0u) == 123u, "seq start offset");

    /* Huge 6-hour traffic.trk (600,000 recs = 19.2 MB): bounded to <= 1 MiB across 64 windows */
    pk_tracks_plan_scan(600000u, 32u, 1024u * 1024u, 512u, 64u, &p);
    CHECK(p.use_windowed, "19.2MB should use windowed scan");
    CHECK(p.window_count == 64u, "wc=%lu", (unsigned long)p.window_count);
    CHECK(p.window_records == 512u, "wr=%lu", (unsigned long)p.window_records);
    CHECK((uint64_t)p.read_records * 32u <= 1024u * 1024u, "strict 1MiB cap");

    /* Monotonic forward seeks spanning [range_start, range_start + range_records) */
    const uint32_t base = 50000u;
    uint32_t prev = 0;
    for (uint32_t w = 0; w < p.window_count; ++w) {
        uint32_t s = pk_tracks_window_start_rec(&p, base, w);
        if (w == 0) CHECK(s == base, "first window at base");
        else CHECK(s >= prev, "monotonic window %lu: %lu < %lu",
                   (unsigned long)w, (unsigned long)s, (unsigned long)prev);
        prev = s;
    }
    CHECK(prev + p.window_records == base + p.range_records,
          "last window reaches exact end (%lu != %lu)",
          (unsigned long)(prev + p.window_records), (unsigned long)(base + p.range_records));

    /* Huge 6.2-hour own.trk (45,360 recs = 2.18 MB): bounded to 384 x 16 = 294 KiB */
    pk_tracks_plan_scan(45360u, 48u, 384u * 16u * 48u, 16u, 384u, &p);
    CHECK(p.use_windowed && p.window_count == 384u && p.window_records == 16u,
          "own strided plan wc=%lu wr=%lu", (unsigned long)p.window_count, (unsigned long)p.window_records);
    CHECK(pk_tracks_window_start_rec(&p, 0u, 0u) == 0u, "own first stop");
    CHECK(pk_tracks_window_start_rec(&p, 0u, 383u) == 45360u - 16u, "own last stop");

    /* Stride calculation scales with sampled fraction */
    CHECK(pk_tracks_calc_stride(4000u, 500000u, 32768u, 64u) == 5u,
          "windowed stride=%lu", (unsigned long)pk_tracks_calc_stride(4000u, 500000u, 32768u, 64u));
    CHECK(pk_tracks_calc_stride(40u, 500000u, 32768u, 64u) == 1u, "small count stride=1");
    CHECK(pk_tracks_calc_stride(768u, 1000u, 1000u, 384u) == 2u, "seq stride=2");
}

int main(void)
{
    test_parse_bound_session_json();
    test_classify_empty_own_airspace();
    test_parse_legacy_null_json();
    test_distance_and_formatters();
    test_bearing_and_moments();
    test_scan_planner_and_u64_le();
    if (s_fail == 0) {
        printf("test_pk_tracks_v5: ALL PASSED (0 fail)\n");
        return 0;
    }
    fprintf(stderr, "test_pk_tracks_v5: %d FAILED\n", s_fail);
    return 1;
}
