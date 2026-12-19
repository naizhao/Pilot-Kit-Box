/*
 * pk_fpl_json.c — 严谨的纯 C11 递归下降 JSON 解析与格式化器（零外部依赖）。
 *
 * 严格区分嵌套对象/数组作用域，安全跳过未知字段，不依赖脆弱的全局 strstr。
 */
#include "pk_fpl_json.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *p;
} jcur_t;

static void jskip_ws(jcur_t *c)
{
    while (*c->p == ' ' || *c->p == '\t' || *c->p == '\r' || *c->p == '\n') {
        ++c->p;
    }
}

static bool jconsume(jcur_t *c, char ch)
{
    jskip_ws(c);
    if (*c->p != ch) return false;
    ++c->p;
    return true;
}

static bool jparse_string(jcur_t *c, char *out, size_t cap)
{
    jskip_ws(c);
    if (*c->p != '"') return false;
    ++c->p;
    size_t n = 0;
    while (*c->p && *c->p != '"') {
        char ch = *c->p++;
        if (ch == '\\') {
            char esc = *c->p++;
            if (!esc) return false;
            switch (esc) {
            case '"':  ch = '"';  break;
            case '\\': ch = '\\'; break;
            case '/':  ch = '/';  break;
            case 'b':  ch = '\b'; break;
            case 'f':  ch = '\f'; break;
            case 'n':  ch = '\n'; break;
            case 'r':  ch = '\r'; break;
            case 't':  ch = '\t'; break;
            case 'u':
                /* Skip 4 hex digits; replace non-ASCII escape with '?' */
                for (int i = 0; i < 4; ++i) {
                    if (!isxdigit((unsigned char)*c->p)) return false;
                    ++c->p;
                }
                ch = '?';
                break;
            default:
                return false;
            }
        }
        if (out && cap > 0 && n + 1 < cap) {
            out[n++] = ch;
        }
    }
    if (*c->p != '"') return false;
    ++c->p;
    if (out && cap > 0) out[n] = '\0';
    return true;
}

static bool jparse_number(jcur_t *c, double *out)
{
    jskip_ws(c);
    if (*c->p != '-' && (*c->p < '0' || *c->p > '9')) return false;
    char *end = NULL;
    double v = strtod(c->p, &end);
    if (end == c->p || !isfinite(v)) return false;
    c->p = end;
    if (out) *out = v;
    return true;
}

static bool jparse_bool(jcur_t *c, bool *out)
{
    jskip_ws(c);
    if (strncmp(c->p, "true", 4) == 0) {
        c->p += 4;
        if (out) *out = true;
        return true;
    }
    if (strncmp(c->p, "false", 5) == 0) {
        c->p += 5;
        if (out) *out = false;
        return true;
    }
    return false;
}

static bool jparse_null(jcur_t *c)
{
    jskip_ws(c);
    if (strncmp(c->p, "null", 4) == 0) {
        c->p += 4;
        return true;
    }
    return false;
}

static bool jskip_value(jcur_t *c, int depth)
{
    if (depth > 16) return false;
    jskip_ws(c);
    char ch = *c->p;
    if (ch == '"') return jparse_string(c, NULL, 0);
    if (ch == '{') {
        ++c->p;
        jskip_ws(c);
        if (*c->p == '}') { ++c->p; return true; }
        for (;;) {
            if (!jparse_string(c, NULL, 0)) return false;
            if (!jconsume(c, ':')) return false;
            if (!jskip_value(c, depth + 1)) return false;
            jskip_ws(c);
            if (*c->p == ',') { ++c->p; continue; }
            if (*c->p == '}') { ++c->p; return true; }
            return false;
        }
    }
    if (ch == '[') {
        ++c->p;
        jskip_ws(c);
        if (*c->p == ']') { ++c->p; return true; }
        for (;;) {
            if (!jskip_value(c, depth + 1)) return false;
            jskip_ws(c);
            if (*c->p == ',') { ++c->p; continue; }
            if (*c->p == ']') { ++c->p; return true; }
            return false;
        }
    }
    if (jparse_bool(c, NULL) || jparse_null(c) || jparse_number(c, NULL)) return true;
    return false;
}

static bool parse_phase_str(const char *s, uint8_t *out)
{
    if (!s || !out) return false;
    if (strcmp(s, "DEP") == 0 || strcmp(s, "dep") == 0)   { *out = PK_FPL_PHASE_DEP; return true; }
    if (strcmp(s, "SID") == 0 || strcmp(s, "sid") == 0)   { *out = PK_FPL_PHASE_SID; return true; }
    if (strcmp(s, "ENR") == 0 || strcmp(s, "enr") == 0 ||
        strcmp(s, "ENROUTE") == 0)                        { *out = PK_FPL_PHASE_ENR; return true; }
    if (strcmp(s, "STAR") == 0 || strcmp(s, "star") == 0) { *out = PK_FPL_PHASE_STAR; return true; }
    if (strcmp(s, "IAP") == 0 || strcmp(s, "iap") == 0 ||
        strcmp(s, "APPR") == 0)                           { *out = PK_FPL_PHASE_IAP; return true; }
    if (strcmp(s, "DEST") == 0 || strcmp(s, "dest") == 0) { *out = PK_FPL_PHASE_DEST; return true; }
    if (strcmp(s, "USER") == 0 || strcmp(s, "user") == 0) { *out = PK_FPL_PHASE_USER; return true; }
    if (strcmp(s, "ALT") == 0 || strcmp(s, "alt") == 0)   { *out = PK_FPL_PHASE_ALT; return true; }
    return false;
}

static bool parse_alt_desc_str(const char *s, uint8_t *out)
{
    if (!s || !out) return false;
    if (strcmp(s, "NONE") == 0 || strcmp(s, "none") == 0)                 { *out = PK_FPL_ALT_DESC_NONE; return true; }
    if (strcmp(s, "AT") == 0 || strcmp(s, "at") == 0)                     { *out = PK_FPL_ALT_DESC_AT; return true; }
    if (strcmp(s, "AT_OR_ABOVE") == 0 || strcmp(s, "at_or_above") == 0)   { *out = PK_FPL_ALT_DESC_AT_OR_ABOVE; return true; }
    if (strcmp(s, "AT_OR_BELOW") == 0 || strcmp(s, "at_or_below") == 0)   { *out = PK_FPL_ALT_DESC_AT_OR_BELOW; return true; }
    if (strcmp(s, "BETWEEN") == 0 || strcmp(s, "between") == 0)           { *out = PK_FPL_ALT_DESC_BETWEEN; return true; }
    return false;
}

static const char *phase_to_str(uint8_t p)
{
    switch (p) {
    case PK_FPL_PHASE_DEP:  return "DEP";
    case PK_FPL_PHASE_SID:  return "SID";
    case PK_FPL_PHASE_ENR:  return "ENR";
    case PK_FPL_PHASE_STAR: return "STAR";
    case PK_FPL_PHASE_IAP:  return "IAP";
    case PK_FPL_PHASE_DEST: return "DEST";
    case PK_FPL_PHASE_USER: return "USER";
    case PK_FPL_PHASE_ALT:  return "ALT";
    default:                return "ENR";
    }
}

static const char *alt_desc_to_str(uint8_t d)
{
    switch (d) {
    case PK_FPL_ALT_DESC_AT:          return "AT";
    case PK_FPL_ALT_DESC_AT_OR_ABOVE: return "AT_OR_ABOVE";
    case PK_FPL_ALT_DESC_AT_OR_BELOW: return "AT_OR_BELOW";
    case PK_FPL_ALT_DESC_BETWEEN:     return "BETWEEN";
    default:                          return "NONE";
    }
}

static bool parse_one_leg(jcur_t *c, pk_fpl_leg_t *leg)
{
    memset(leg, 0, sizeof(*leg));
    leg->leg_phase  = PK_FPL_PHASE_ENR;
    leg->alt_desc   = PK_FPL_ALT_DESC_NONE;
    leg->alt1_100ft = PK_FPL_ALT_NONE;
    leg->alt2_100ft = PK_FPL_ALT_NONE;
    leg->dtk_d10    = PK_FPL_DTK_NONE;

    bool have_lat = false, have_lon = false;
    if (!jconsume(c, '{')) return false;
    jskip_ws(c);
    if (*c->p == '}') return false;

    for (;;) {
        char key[32];
        if (!jparse_string(c, key, sizeof(key))) return false;
        if (!jconsume(c, ':')) return false;
        jskip_ws(c);

        if (strcmp(key, "lat") == 0) {
            double v = 0;
            if (!jparse_number(c, &v) || v < -90.0 || v > 90.0) return false;
            leg->lat_e7 = (int32_t)llround(v * 1e7);
            have_lat = true;
        } else if (strcmp(key, "latE7") == 0 || strcmp(key, "lat_e7") == 0) {
            double v = 0;
            if (!jparse_number(c, &v) || v < -9e8 || v > 9e8) return false;
            leg->lat_e7 = (int32_t)llround(v);
            have_lat = true;
        } else if (strcmp(key, "lon") == 0) {
            double v = 0;
            if (!jparse_number(c, &v) || v < -180.0 || v > 180.0) return false;
            leg->lon_e7 = (int32_t)llround(v * 1e7);
            have_lon = true;
        } else if (strcmp(key, "lonE7") == 0 || strcmp(key, "lon_e7") == 0) {
            double v = 0;
            if (!jparse_number(c, &v) || v < -1.8e9 || v > 1.8e9) return false;
            leg->lon_e7 = (int32_t)llround(v);
            have_lon = true;
        } else if (strcmp(key, "ident") == 0) {
            if (!jparse_string(c, leg->ident, sizeof(leg->ident))) return false;
        } else if (strcmp(key, "via") == 0) {
            if (jparse_null(c)) {
                leg->via[0] = '\0';
            } else if (!jparse_string(c, leg->via, sizeof(leg->via))) {
                return false;
            }
        } else if (strcmp(key, "legPhase") == 0 || strcmp(key, "leg_phase") == 0) {
            if (*c->p == '"') {
                char ps[16];
                if (!jparse_string(c, ps, sizeof(ps)) || !parse_phase_str(ps, &leg->leg_phase))
                    return false;
            } else {
                double v = 0;
                if (!jparse_number(c, &v) || v < 0.0 || v > PK_FPL_PHASE_MAX) return false;
                leg->leg_phase = (uint8_t)lround(v);
            }
        } else if (strcmp(key, "altDesc") == 0 || strcmp(key, "alt_desc") == 0) {
            if (*c->p == '"') {
                char as[16];
                if (!jparse_string(c, as, sizeof(as)) || !parse_alt_desc_str(as, &leg->alt_desc))
                    return false;
            } else if (jparse_null(c)) {
                leg->alt_desc = PK_FPL_ALT_DESC_NONE;
            } else {
                double v = 0;
                if (!jparse_number(c, &v) || v < 0.0 || v > PK_FPL_ALT_DESC_MAX) return false;
                leg->alt_desc = (uint8_t)lround(v);
            }
        } else if (strcmp(key, "flags") == 0) {
            double v = 0;
            if (!jparse_number(c, &v) || v < 0.0 || v > 255.0) return false;
            leg->flags = (uint8_t)lround(v);
        } else if (strcmp(key, "flyOver") == 0 || strcmp(key, "fly_over") == 0) {
            bool b = false;
            if (!jparse_bool(c, &b)) return false;
            if (b) leg->flags |= PK_FPL_LEG_FLAG_FLY_OVER;
            else   leg->flags &= (uint8_t)~PK_FPL_LEG_FLAG_FLY_OVER;
        } else if (strcmp(key, "isUserWaypoint") == 0 || strcmp(key, "is_user_waypoint") == 0) {
            bool b = false;
            if (!jparse_bool(c, &b)) return false;
            if (b) leg->flags |= PK_FPL_LEG_FLAG_USER_WPT;
            else   leg->flags &= (uint8_t)~PK_FPL_LEG_FLAG_USER_WPT;
        } else if (strcmp(key, "speedLimitKt") == 0 || strcmp(key, "spdLimitKt") == 0 ||
                   strcmp(key, "spd_limit_kt") == 0) {
            if (jparse_null(c)) {
                leg->spd_limit_kt_div2 = 0;
            } else {
                double v = 0;
                if (!jparse_number(c, &v) || v < 0.0 || v > 510.0) return false;
                leg->spd_limit_kt_div2 = (uint8_t)lround(v / 2.0);
            }
        } else if (strcmp(key, "spdLimitKtDiv2") == 0 || strcmp(key, "spd_limit_kt_div2") == 0) {
            double v = 0;
            if (!jparse_number(c, &v) || v < 0.0 || v > 255.0) return false;
            leg->spd_limit_kt_div2 = (uint8_t)lround(v);
        } else if (strcmp(key, "alt1Ft") == 0 || strcmp(key, "alt1_ft") == 0) {
            if (jparse_null(c)) {
                leg->alt1_100ft = PK_FPL_ALT_NONE;
            } else {
                double v = 0;
                if (!jparse_number(c, &v)) return false;
                long a = lround(v / 100.0);
                if (a < -32767L || a > 32767L) return false;
                leg->alt1_100ft = (int16_t)a;
            }
        } else if (strcmp(key, "alt1_100ft") == 0 || strcmp(key, "alt1100ft") == 0) {
            if (jparse_null(c)) {
                leg->alt1_100ft = PK_FPL_ALT_NONE;
            } else {
                double v = 0;
                if (!jparse_number(c, &v) || v < -32768.0 || v > 32767.0) return false;
                leg->alt1_100ft = (int16_t)lround(v);
            }
        } else if (strcmp(key, "alt2Ft") == 0 || strcmp(key, "alt2_ft") == 0) {
            if (jparse_null(c)) {
                leg->alt2_100ft = PK_FPL_ALT_NONE;
            } else {
                double v = 0;
                if (!jparse_number(c, &v)) return false;
                long a = lround(v / 100.0);
                if (a < -32767L || a > 32767L) return false;
                leg->alt2_100ft = (int16_t)a;
            }
        } else if (strcmp(key, "alt2_100ft") == 0 || strcmp(key, "alt2100ft") == 0) {
            if (jparse_null(c)) {
                leg->alt2_100ft = PK_FPL_ALT_NONE;
            } else {
                double v = 0;
                if (!jparse_number(c, &v) || v < -32768.0 || v > 32767.0) return false;
                leg->alt2_100ft = (int16_t)lround(v);
            }
        } else if (strcmp(key, "dtkDeg") == 0 || strcmp(key, "dtk_deg") == 0) {
            if (jparse_null(c)) {
                leg->dtk_d10 = PK_FPL_DTK_NONE;
            } else {
                double v = 0;
                if (!jparse_number(c, &v) || v < 0.0 || v > 360.0) return false;
                long q = lround(v * 10.0) % 3600L;
                leg->dtk_d10 = (uint16_t)q;
            }
        } else if (strcmp(key, "dtkD10") == 0 || strcmp(key, "dtk_d10") == 0) {
            double v = 0;
            if (!jparse_number(c, &v) || v < 0.0 || v > 65535.0) return false;
            leg->dtk_d10 = (uint16_t)lround(v);
        } else if (strcmp(key, "distNm") == 0 || strcmp(key, "dist_nm") == 0) {
            if (jparse_null(c)) {
                leg->dist_nm_x10 = 0;
            } else {
                double v = 0;
                if (!jparse_number(c, &v) || v < 0.0 || v > 6553.4) return false;
                leg->dist_nm_x10 = (uint16_t)lround(v * 10.0);
            }
        } else if (strcmp(key, "distNmX10") == 0 || strcmp(key, "dist_nm_x10") == 0) {
            double v = 0;
            if (!jparse_number(c, &v) || v < 0.0 || v > 65535.0) return false;
            leg->dist_nm_x10 = (uint16_t)lround(v);
        } else if (strcmp(key, "eteMin") == 0 || strcmp(key, "ete_min") == 0) {
            if (jparse_null(c)) {
                leg->ete_min = 0;
            } else {
                double v = 0;
                if (!jparse_number(c, &v) || v < 0.0 || v > 65535.0) return false;
                leg->ete_min = (uint16_t)lround(v);
            }
        } else {
            if (!jskip_value(c, 0)) return false;
        }

        jskip_ws(c);
        if (*c->p == ',') { ++c->p; continue; }
        if (*c->p == '}') { ++c->p; break; }
        return false;
    }

    return have_lat && have_lon;
}

static bool parse_one_holding(jcur_t *c, pk_fpl_holding_t *h)
{
    memset(h, 0, sizeof(*h));
    h->alt1_100ft  = PK_FPL_ALT_NONE;
    h->mag_var_x10 = PK_FPL_ALT_NONE;

    bool have_lat = false, have_lon = false;
    if (!jconsume(c, '{')) return false;
    jskip_ws(c);
    if (*c->p == '}') return false;

    for (;;) {
        char key[36];
        if (!jparse_string(c, key, sizeof(key))) return false;
        if (!jconsume(c, ':')) return false;
        jskip_ws(c);

        if (strcmp(key, "lat") == 0 || strcmp(key, "latitude") == 0) {
            double v = 0;
            if (!jparse_number(c, &v) || v < -90.0 || v > 90.0) return false;
            h->lat_e7 = (int32_t)llround(v * 1e7);
            have_lat = true;
        } else if (strcmp(key, "lon") == 0 || strcmp(key, "longitude") == 0) {
            double v = 0;
            if (!jparse_number(c, &v) || v < -180.0 || v > 180.0) return false;
            h->lon_e7 = (int32_t)llround(v * 1e7);
            have_lon = true;
        } else if (strcmp(key, "ident") == 0) {
            if (!jparse_string(c, h->ident, sizeof(h->ident))) return false;
        } else if (strcmp(key, "inbound_course_deg") == 0 || strcmp(key, "inboundCourseDeg") == 0) {
            double v = 0;
            if (!jparse_number(c, &v)) return false;
            long d10 = ((long)lround(v * 10.0) % 3600L + 3600L) % 3600L;
            h->inbound_course_d10 = (uint16_t)d10;
        } else if (strcmp(key, "turn_direction") == 0 || strcmp(key, "turnDirection") == 0) {
            char td[8] = {0};
            if (!jparse_string(c, td, sizeof(td))) return false;
            if (td[0] == 'L' || td[0] == 'l') h->flags |= PK_FPL_HOLD_FLAG_LEFT_TURN;
            else                              h->flags &= (uint8_t)~PK_FPL_HOLD_FLAG_LEFT_TURN;
        } else if (strcmp(key, "source_phase") == 0 || strcmp(key, "sourcePhase") == 0) {
            char sp[16] = {0};
            if (!jparse_string(c, sp, sizeof(sp))) return false;
            h->flags &= (uint8_t)~(3u << 1);
            if (strcmp(sp, "IAP") == 0)         h->flags |= (PK_FPL_HOLD_SRC_IAP << 1);
            else if (strcmp(sp, "MISSED") == 0) h->flags |= (PK_FPL_HOLD_SRC_MISSED << 1);
        } else if (strcmp(key, "leg_distance_nm") == 0 || strcmp(key, "legDistanceNm") == 0) {
            if (jparse_null(c)) {
                h->leg_dist_nm_x10 = 0;
            } else {
                double v = 0;
                if (!jparse_number(c, &v) || v < 0.0 || v > 6553.0) return false;
                h->leg_dist_nm_x10 = (uint16_t)lround(v * 10.0);
            }
        } else if (strcmp(key, "alt1_ft") == 0 || strcmp(key, "alt1Ft") == 0) {
            if (jparse_null(c)) {
                h->alt1_100ft = PK_FPL_ALT_NONE;
            } else {
                double v = 0;
                if (!jparse_number(c, &v)) return false;
                long a = lround(v / 100.0);
                if (a < -32767L || a > 32767L) return false;
                h->alt1_100ft = (int16_t)a;
            }
        } else if (strcmp(key, "speed_limit_kt") == 0 || strcmp(key, "speedLimitKt") == 0) {
            if (jparse_null(c)) {
                h->spd_limit_kt_div2 = 0;
            } else {
                double v = 0;
                if (!jparse_number(c, &v) || v < 0.0 || v > 510.0) return false;
                h->spd_limit_kt_div2 = (uint8_t)lround(v / 2.0);
            }
        } else if (strcmp(key, "magnetic_variation") == 0 || strcmp(key, "magneticVariation") == 0) {
            if (jparse_null(c)) {
                h->mag_var_x10 = PK_FPL_ALT_NONE;
            } else {
                double v = 0;
                if (!jparse_number(c, &v) || v < -180.0 || v > 180.0) return false;
                h->mag_var_x10 = (int16_t)lround(v * 10.0);
            }
        } else {
            if (!jskip_value(c, 0)) return false;
        }

        jskip_ws(c);
        if (*c->p == ',') { ++c->p; continue; }
        if (*c->p == '}') { ++c->p; break; }
        return false;
    }

    return have_lat && have_lon;
}

pk_fpl_result_t pk_fpl_json_parse_plan(const char *json, pk_fpl_plan_t *out)
{
    if (!json || !out) return PK_FPL_RES_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    out->flags    = PK_FPL_FLAG_IS_IFR;
    out->revision = 1u;

    bool have_uuid = false;
    bool have_legs = false;
    bool have_init_leg = false;
    uint16_t init_leg = 0;

    jcur_t cur = { .p = json };
    if (!jconsume(&cur, '{')) return PK_FPL_RES_INVALID_ARG;
    jskip_ws(&cur);
    if (*cur.p == '}') return PK_FPL_RES_INVALID_ARG;

    for (;;) {
        char key[36];
        if (!jparse_string(&cur, key, sizeof(key))) return PK_FPL_RES_INVALID_ARG;
        if (!jconsume(&cur, ':')) return PK_FPL_RES_INVALID_ARG;
        jskip_ws(&cur);

        if (strcmp(key, "planUuid") == 0 || strcmp(key, "plan_uuid") == 0) {
            char ustr[48];
            if (!jparse_string(&cur, ustr, sizeof(ustr)) ||
                !pk_fpl_uuid_from_str(ustr, out->plan_uuid)) {
                return PK_FPL_RES_INVALID_ARG;
            }
            have_uuid = true;
        } else if (strcmp(key, "revision") == 0) {
            double v = 0;
            if (!jparse_number(&cur, &v) || v < 0.0 || v > 4294967295.0)
                return PK_FPL_RES_INVALID_ARG;
            out->revision = (uint32_t)llround(v);
        } else if (strcmp(key, "isIfr") == 0 || strcmp(key, "is_ifr") == 0) {
            bool b = false;
            if (!jparse_bool(&cur, &b)) return PK_FPL_RES_INVALID_ARG;
            if (b) out->flags |= PK_FPL_FLAG_IS_IFR;
            else   out->flags &= (uint8_t)~PK_FPL_FLAG_IS_IFR;
        } else if (strcmp(key, "flags") == 0) {
            double v = 0;
            if (!jparse_number(&cur, &v) || v < 0.0 || v > 255.0)
                return PK_FPL_RES_INVALID_ARG;
            out->flags = (uint8_t)lround(v);
        } else if (strcmp(key, "depIcao") == 0 || strcmp(key, "dep_icao") == 0) {
            if (!jparse_string(&cur, out->dep_icao, sizeof(out->dep_icao)))
                return PK_FPL_RES_INVALID_ARG;
        } else if (strcmp(key, "destIcao") == 0 || strcmp(key, "dest_icao") == 0) {
            if (!jparse_string(&cur, out->dest_icao, sizeof(out->dest_icao)))
                return PK_FPL_RES_INVALID_ARG;
        } else if (strcmp(key, "depRwy") == 0 || strcmp(key, "dep_rwy") == 0) {
            if (jparse_null(&cur)) out->dep_rwy[0] = '\0';
            else if (!jparse_string(&cur, out->dep_rwy, sizeof(out->dep_rwy)))
                return PK_FPL_RES_INVALID_ARG;
        } else if (strcmp(key, "arrRwy") == 0 || strcmp(key, "arr_rwy") == 0) {
            if (jparse_null(&cur)) out->arr_rwy[0] = '\0';
            else if (!jparse_string(&cur, out->arr_rwy, sizeof(out->arr_rwy)))
                return PK_FPL_RES_INVALID_ARG;
        } else if (strcmp(key, "cruiseAltFt") == 0 || strcmp(key, "cruise_alt_ft") == 0) {
            if (jparse_null(&cur)) out->cruise_alt_100ft = 0;
            else {
                double v = 0;
                if (!jparse_number(&cur, &v) || v < 0.0 || v > 6553500.0)
                    return PK_FPL_RES_INVALID_ARG;
                out->cruise_alt_100ft = (uint16_t)llround(v / 100.0);
            }
        } else if (strcmp(key, "cruiseAlt100ft") == 0 || strcmp(key, "cruise_alt_100ft") == 0) {
            double v = 0;
            if (!jparse_number(&cur, &v) || v < 0.0 || v > 65535.0)
                return PK_FPL_RES_INVALID_ARG;
            out->cruise_alt_100ft = (uint16_t)lround(v);
        } else if (strcmp(key, "cruiseTasKt") == 0 || strcmp(key, "cruise_tas_kt") == 0) {
            if (jparse_null(&cur)) out->cruise_tas_kt = 0;
            else {
                double v = 0;
                if (!jparse_number(&cur, &v) || v < 0.0 || v > 65535.0)
                    return PK_FPL_RES_INVALID_ARG;
                out->cruise_tas_kt = (uint16_t)lround(v);
            }
        } else if (strcmp(key, "initialActiveLeg") == 0 || strcmp(key, "initial_active_leg") == 0 ||
                   strcmp(key, "activeLegIndex") == 0 || strcmp(key, "active_leg_index") == 0) {
            double v = 0;
            if (!jparse_number(&cur, &v) || v < 0.0 || v > 65535.0)
                return PK_FPL_RES_INVALID_ARG;
            init_leg = (uint16_t)lround(v);
            have_init_leg = true;
        } else if (strcmp(key, "legs") == 0) {
            if (!jconsume(&cur, '[')) return PK_FPL_RES_INVALID_ARG;
            jskip_ws(&cur);
            if (*cur.p == ']') return PK_FPL_RES_INVALID_ARG; /* 至少 1 腿 */
            uint16_t cnt = 0;
            for (;;) {
                if (cnt >= PK_FPL_MAX_LEGS) return PK_FPL_RES_TOO_LARGE;
                if (!parse_one_leg(&cur, &out->legs[cnt])) return PK_FPL_RES_INVALID_ARG;
                ++cnt;
                jskip_ws(&cur);
                if (*cur.p == ',') { ++cur.p; continue; }
                if (*cur.p == ']') { ++cur.p; break; }
                return PK_FPL_RES_INVALID_ARG;
            }
            out->leg_count = cnt;
            have_legs = true;
        } else if (strcmp(key, "missed_approach_legs") == 0 || strcmp(key, "missedApproachLegs") == 0) {
            if (!jconsume(&cur, '[')) return PK_FPL_RES_INVALID_ARG;
            jskip_ws(&cur);
            if (*cur.p == ']') {
                ++cur.p;
            } else {
                uint8_t mcnt = 0;
                for (;;) {
                    pk_fpl_leg_t tmp;
                    if (!parse_one_leg(&cur, &tmp)) return PK_FPL_RES_INVALID_ARG;
                    if (mcnt < PK_FPL_MAX_MISSED_LEGS) {
                        out->missed_legs[mcnt++] = tmp;
                    }
                    jskip_ws(&cur);
                    if (*cur.p == ',') { ++cur.p; continue; }
                    if (*cur.p == ']') { ++cur.p; break; }
                    return PK_FPL_RES_INVALID_ARG;
                }
                out->missed_count = mcnt;
            }
        } else if (strcmp(key, "holding_patterns") == 0 || strcmp(key, "holdingPatterns") == 0) {
            if (!jconsume(&cur, '[')) return PK_FPL_RES_INVALID_ARG;
            jskip_ws(&cur);
            if (*cur.p == ']') {
                ++cur.p;
            } else {
                uint8_t hcnt = 0;
                for (;;) {
                    pk_fpl_holding_t tmp;
                    if (!parse_one_holding(&cur, &tmp)) return PK_FPL_RES_INVALID_ARG;
                    if (hcnt < PK_FPL_MAX_HOLDINGS) {
                        out->holdings[hcnt++] = tmp;
                    }
                    jskip_ws(&cur);
                    if (*cur.p == ',') { ++cur.p; continue; }
                    if (*cur.p == ']') { ++cur.p; break; }
                    return PK_FPL_RES_INVALID_ARG;
                }
                out->holding_count = hcnt;
            }
        } else {
            if (!jskip_value(&cur, 0)) return PK_FPL_RES_INVALID_ARG;
        }

        jskip_ws(&cur);
        if (*cur.p == ',') { ++cur.p; continue; }
        if (*cur.p == '}') { ++cur.p; break; }
        return PK_FPL_RES_INVALID_ARG;
    }

    jskip_ws(&cur);
    if (*cur.p != '\0') return PK_FPL_RES_INVALID_ARG;
    if (!have_uuid || !have_legs || out->leg_count == 0) return PK_FPL_RES_INVALID_ARG;

    if (have_init_leg) {
        if (init_leg >= out->leg_count) return PK_FPL_RES_INVALID_ARG;
        out->initial_active_leg = init_leg;
    } else {
        out->initial_active_leg = (out->leg_count > 1u) ? 1u : 0u;
    }
    return PK_FPL_RES_OK;
}

bool pk_fpl_json_parse_leg_cmd(const char *json, pk_fpl_leg_cmd_t *out)
{
    if (!json || !out) return false;
    memset(out, 0, sizeof(*out));

    char cmd[24] = {0};
    bool have_cmd = false, have_idx = false, have_lat = false, have_lon = false;
    bool have_flat = false, have_flon = false;

    jcur_t cur = { .p = json };
    if (!jconsume(&cur, '{')) return false;
    jskip_ws(&cur);
    if (*cur.p == '}') return false;

    for (;;) {
        char key[24];
        if (!jparse_string(&cur, key, sizeof(key))) return false;
        if (!jconsume(&cur, ':')) return false;
        jskip_ws(&cur);

        if (strcmp(key, "cmd") == 0) {
            if (!jparse_string(&cur, cmd, sizeof(cmd))) return false;
            have_cmd = true;
        } else if (strcmp(key, "index") == 0) {
            double v = 0;
            if (!jparse_number(&cur, &v) || v < 0.0 || v >= PK_FPL_MAX_LEGS) return false;
            out->index = (uint16_t)lround(v);
            have_idx = true;
        } else if (strcmp(key, "lat") == 0) {
            if (!jparse_number(&cur, &out->lat) || out->lat < -90.0 || out->lat > 90.0)
                return false;
            have_lat = true;
        } else if (strcmp(key, "lon") == 0) {
            if (!jparse_number(&cur, &out->lon) || out->lon < -180.0 || out->lon > 180.0)
                return false;
            have_lon = true;
        } else if (strcmp(key, "fromLat") == 0 || strcmp(key, "from_lat") == 0) {
            if (!jparse_number(&cur, &out->from_lat) ||
                out->from_lat < -90.0 || out->from_lat > 90.0) return false;
            have_flat = true;
        } else if (strcmp(key, "fromLon") == 0 || strcmp(key, "from_lon") == 0) {
            if (!jparse_number(&cur, &out->from_lon) ||
                out->from_lon < -180.0 || out->from_lon > 180.0) return false;
            have_flon = true;
        } else if (strcmp(key, "ident") == 0) {
            if (!jparse_string(&cur, out->ident, sizeof(out->ident))) return false;
        } else {
            if (!jskip_value(&cur, 0)) return false;
        }

        jskip_ws(&cur);
        if (*cur.p == ',') { ++cur.p; continue; }
        if (*cur.p == '}') { ++cur.p; break; }
        return false;
    }

    jskip_ws(&cur);
    if (*cur.p != '\0' || !have_cmd) return false;

    if (strcmp(cmd, "set_leg") == 0) {
        if (!have_idx) return false;
        out->kind = PK_FPL_LEG_CMD_SET_LEG;
        return true;
    }
    if (strcmp(cmd, "next") == 0) {
        out->kind = PK_FPL_LEG_CMD_NEXT;
        return true;
    }
    if (strcmp(cmd, "prev") == 0) {
        out->kind = PK_FPL_LEG_CMD_PREV;
        return true;
    }
    if (strcmp(cmd, "direct_to") == 0) {
        if (!have_lat || !have_lon) return false;
        out->has_from = have_flat && have_flon;
        out->kind = PK_FPL_LEG_CMD_DIRECT_TO;
        return true;
    }
    if (strcmp(cmd, "cancel_direct_to") == 0) {
        out->kind = PK_FPL_LEG_CMD_CANCEL_DIRECT_TO;
        return true;
    }
    return false;
}

size_t pk_fpl_json_format_head(const pk_fpl_summary_t *sum,
                               const pk_fpl_nav_t *nav,
                               bool include_idempotent,
                               bool idempotent,
                               char *out, size_t cap)
{
    if (!sum || !out || cap == 0) return 0;

    char uuid_str[37];
    pk_fpl_uuid_to_str(sum->plan_uuid, uuid_str);

    char dtk_s[16] = "null", brg_s[16] = "null", xtk_s[16] = "null";
    char dis_s[16] = "null", cum_s[16] = "null", ete_s[16] = "null";
    const bool nv = nav && nav->nav_valid;
    if (nv) {
        snprintf(dtk_s, sizeof(dtk_s), "%.1f", (double)nav->dtk_mag_deg);
        snprintf(brg_s, sizeof(brg_s), "%.1f", (double)nav->brg_mag_deg);
        snprintf(xtk_s, sizeof(xtk_s), "%.2f", (double)nav->xtk_nm);
        snprintf(dis_s, sizeof(dis_s), "%.1f", (double)nav->dis_nm);
        snprintf(cum_s, sizeof(cum_s), "%.1f", (double)nav->cum_dis_nm);
        if (nav->ete_sec != PK_FPL_ETE_NONE) {
            snprintf(ete_s, sizeof(ete_s), "%u", (unsigned)nav->ete_sec);
        }
    }

    char dct_s[128];
    if (sum->direct_to.active) {
        snprintf(dct_s, sizeof(dct_s),
                 "{\"active\":true,\"ident\":\"%s\",\"lat\":%.6f,\"lon\":%.6f}",
                 sum->direct_to.ident, sum->direct_to.to_lat, sum->direct_to.to_lon);
    } else {
        snprintf(dct_s, sizeof(dct_s), "null");
    }

    char idem_s[32] = "";
    if (include_idempotent) {
        snprintf(idem_s, sizeof(idem_s), "\"idempotent\":%s,", idempotent ? "true" : "false");
    }

    int n = snprintf(
        out, cap,
        "{\"version\":1,\"active\":true,\"hasPlan\":%s,%s"
        "\"planUuid\":\"%s\",\"revision\":%lu,\"crc32\":%lu,\"payloadCrc32\":%lu,"
        "\"isIfr\":%s,\"depIcao\":\"%s\",\"destIcao\":\"%s\","
        "\"depRwy\":\"%s\",\"arrRwy\":\"%s\","
        "\"cruiseAltFt\":%lu,\"cruiseTasKt\":%u,"
        "\"legCount\":%u,\"activeLegIndex\":%u,\"autoSeqEnabled\":%s,"
        "\"directTo\":%s,\"navValid\":%s,\"activeIdent\":\"%s\","
        "\"dtkDeg\":%s,\"brgDeg\":%s,\"xtkNm\":%s,\"disNm\":%s,\"cumDisNm\":%s,"
        "\"eteSec\":%s,\"cdiFullScaleNm\":%.1f,\"legs\":[",
        sum->has_plan ? "true" : "false",
        idem_s,
        uuid_str,
        (unsigned long)sum->revision,
        (unsigned long)sum->plan_crc32,
        (unsigned long)sum->payload_crc32,
        (sum->flags & PK_FPL_FLAG_IS_IFR) ? "true" : "false",
        sum->dep_icao,
        sum->dest_icao,
        sum->dep_rwy,
        sum->arr_rwy,
        (unsigned long)sum->cruise_alt_100ft * 100ul,
        (unsigned)sum->cruise_tas_kt,
        (unsigned)sum->leg_count,
        (unsigned)sum->active_leg_idx,
        sum->auto_seq_enabled ? "true" : "false",
        dct_s,
        nv ? "true" : "false",
        (nav && nav->active_ident[0]) ? nav->active_ident : "",
        dtk_s, brg_s, xtk_s, dis_s, cum_s, ete_s,
        nav ? (double)nav->cdi_full_scale_nm : (double)PK_FPL_CDI_ENR_FULL_SCALE_NM);

    if (n < 0) return 0;
    return (size_t)n >= cap ? (cap - 1) : (size_t)n;
}

size_t pk_fpl_json_format_leg(const pk_fpl_leg_t *leg, uint16_t index,
                              char *out, size_t cap)
{
    if (!leg || !out || cap == 0) return 0;
    char alt1_s[16] = "null", alt2_s[16] = "null", dtk_s[16] = "null";
    if (leg->alt1_100ft != PK_FPL_ALT_NONE) {
        snprintf(alt1_s, sizeof(alt1_s), "%ld", (long)leg->alt1_100ft * 100L);
    }
    if (leg->alt2_100ft != PK_FPL_ALT_NONE) {
        snprintf(alt2_s, sizeof(alt2_s), "%ld", (long)leg->alt2_100ft * 100L);
    }
    if (leg->dtk_d10 != PK_FPL_DTK_NONE) {
        snprintf(dtk_s, sizeof(dtk_s), "%.1f", (double)leg->dtk_d10 / 10.0);
    }
    int n = snprintf(
        out, cap,
        "{\"index\":%u,\"ident\":\"%s\",\"via\":\"%s\","
        "\"lat\":%.7f,\"lon\":%.7f,\"legPhase\":\"%s\",\"legPhaseCode\":%u,"
        "\"altDesc\":\"%s\",\"alt1Ft\":%s,\"alt2Ft\":%s,"
        "\"speedLimitKt\":%u,\"flyOver\":%s,\"isUserWaypoint\":%s,"
        "\"dtkDeg\":%s,\"distNm\":%.1f,\"eteMin\":%u}",
        (unsigned)index,
        leg->ident,
        leg->via,
        (double)leg->lat_e7 / 1e7,
        (double)leg->lon_e7 / 1e7,
        phase_to_str(leg->leg_phase),
        (unsigned)leg->leg_phase,
        alt_desc_to_str(leg->alt_desc),
        alt1_s,
        alt2_s,
        (unsigned)leg->spd_limit_kt_div2 * 2u,
        (leg->flags & PK_FPL_LEG_FLAG_FLY_OVER) ? "true" : "false",
        (leg->flags & PK_FPL_LEG_FLAG_USER_WPT) ? "true" : "false",
        dtk_s,
        (double)leg->dist_nm_x10 / 10.0,
        (unsigned)leg->ete_min);
    if (n < 0) return 0;
    return (size_t)n >= cap ? (cap - 1) : (size_t)n;
}
