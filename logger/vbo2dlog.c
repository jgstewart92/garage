/* vbo2dlog 1.0.0: `vbo2dlog IN [OUT.dlog.csv]` turns a GPS/data-logger file into one dlog 1.0.0 file (DLOG.md).
 * Reads VBO (Racelogic), RaceChrono CSV v3, RaceBox CSV and GPX; refuses KML. Two passes over IN: the first checks every
 * row (nothing is written for a refused file) and collects the notes, the second writes. */
#include "vbo2dlog.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Planted faults for test.sh (each must make one check fail); 0 in every real build. */
#ifndef V2D_FAULT
#define V2D_FAULT 0
#endif

#define V2D_G0 9.80665         /* standard gravity, the g unit's definition */
#define V2D_R_EARTH 6371008.8  /* m, WGS84 mean radius R1 = (2a+b)/3 */
#define V2D_DEG (3.14159265358979323846 / 180.0)
#define DAY_MS 86400000LL

const char *v2d_fmt_name(v2d_fmt f)
{
    switch (f) {
    case V2D_VBO: return "VBO";
    case V2D_RACECHRONO: return "RaceChrono CSV v3";
    case V2D_RACEBOX: return "RaceBox CSV";
    case V2D_GPX: return "GPX";
    case V2D_KML: return "KML";
    default: return "unknown";
    }
}

static int fail(v2d_reader *r, long line, const char *fmt, ...)
{
    char m[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m, sizeof m, fmt, ap);
    va_end(ap);
    if (line > 0)
        snprintf(r->err, sizeof r->err, "line %ld: %s", line, m);
    else
        snprintf(r->err, sizeof r->err, "%s", m);
    return -1;
}

static void note(v2d_reader *r, const char *fmt, ...)
{
    if (r->pass != 0 || r->nnote >= V2D_MAXNOTE)
        return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->note[r->nnote], sizeof r->note[0], fmt, ap);
    va_end(ap);
    for (int i = 0; i < r->nnote; i++)
        if (!strcmp(r->note[i], r->note[r->nnote]))
            return;
    r->nnote++;
}

/* One line into r->buf without its line end. 1 = line, 0 = EOF, -1 = too long. */
static int getline_buf(v2d_reader *r)
{
    int c;
    size_t n = 0;
    r->had_nl = 0;
    while ((c = getc(r->f)) != EOF) {
        if (c == '\n') {
            r->had_nl = 1;
            break;
        }
        if (n + 1 >= sizeof r->buf)
            return -1;
        r->buf[n++] = (char)c;
    }
    if (c == EOF && n == 0)
        return 0;
#if V2D_FAULT != 6
    if (n > 0 && r->buf[n - 1] == '\r')
        n--;
#endif
    r->buf[n] = 0;
    r->line++;
    if (r->line == 1 && (unsigned char)r->buf[0] == 0xEF && (unsigned char)r->buf[1] == 0xBB &&
        (unsigned char)r->buf[2] == 0xBF)
        memmove(r->buf, r->buf + 3, n - 2);
    return 1;
}

#if V2D_FAULT == 6
#define isspace(c) ((c) == ' ' || (c) == '\t')
#endif
static char *trim(char *s)
{
    while (isspace((unsigned char)*s))
        s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1]))
        s[--n] = 0;
    return s;
}

static int lowereq(const char *a, const char *b) { return strcasecmp(a, b) == 0; }

/* A whole token as a finite number. 1 = number, 0 = empty, -1 = bad. */
static int num(const char *s, double *v)
{
    while (isspace((unsigned char)*s))
        s++;
    if (!*s)
        return 0;
    char *e;
    errno = 0;
    *v = strtod(s, &e);
#if V2D_FAULT != 10
    while (isspace((unsigned char)*e))
        e++;
    if (*e || errno == ERANGE || !isfinite(*v))
        return -1;
#else
    if (e == s)
        return -1;
#endif
    return 1;
}

int v2d_unit(const char *u0, char si[16], double *scale, double *offset)
{
    static const struct { const char *u, *si; double k, off; } T[] = {
        {"", "", 1, 0},          {"m/s", "m/s", 1, 0},       {"km/h", "m/s", 1 / 3.6, 0},
        {"kmh", "m/s", 1 / 3.6, 0}, {"kph", "m/s", 1 / 3.6, 0}, {"mph", "m/s", 0.44704, 0},
        {"knots", "m/s", 1852.0 / 3600.0, 0}, {"kn", "m/s", 1852.0 / 3600.0, 0},
        {"g", "m/s^2", V2D_G0, 0}, {"m/s^2", "m/s^2", 1, 0}, {"m/s2", "m/s^2", 1, 0},
        {"m", "m", 1, 0},        {"km", "m", 1000, 0},       {"ft", "m", 0.3048, 0}, {"feet", "m", 0.3048, 0},
        {"s", "s", 1, 0},        {"ms", "s", 1e-3, 0},       {"hz", "Hz", 1, 0},
        {"deg", "rad", V2D_DEG, 0}, {"degrees", "rad", V2D_DEG, 0}, {"\xc2\xb0", "rad", V2D_DEG, 0},
        {"rad", "rad", 1, 0},    {"deg/s", "rad/s", V2D_DEG, 0}, {"degrees/s", "rad/s", V2D_DEG, 0},
        {"dps", "rad/s", V2D_DEG, 0}, {"rad/s", "rad/s", 1, 0},
        {"rpm", "rad/s", 2 * 3.14159265358979323846 / 60.0, 0},
        {"degc", "K", 1, 273.15}, {"\xc2\xb0" "c", "K", 1, 273.15}, {"c", "K", 1, 273.15},
        {"degf", "K", 5.0 / 9.0, 273.15 - 32 * 5.0 / 9.0}, {"k", "K", 1, 0},
        {"bar", "Pa", 1e5, 0},   {"kpa", "Pa", 1e3, 0},      {"pa", "Pa", 1, 0}, {"psi", "Pa", 6894.757293168, 0},
        {"v", "V", 1, 0},        {"a", "A", 1, 0},           {"%", "%", 1, 0},
        {"sats", "", 1, 0},      {"gear", "", 1, 0},         {"l", "m^3", 1e-3, 0},
    };
    char u[32];
    size_t n = 0;
    for (const char *p = u0; *p && n + 1 < sizeof u; p++)
        if (!isspace((unsigned char)*p))
            u[n++] = (char)tolower((unsigned char)*p);
    u[n] = 0;
    for (size_t i = 0; i < sizeof T / sizeof T[0]; i++)
        if (!strcmp(u, T[i].u)) {
            snprintf(si, 16, "%s", T[i].si);
            *scale = T[i].k;
            *offset = T[i].off;
#if V2D_FAULT == 2
            if (!strcmp(T[i].u, "km/h")) *scale = 1;
#endif
#if V2D_FAULT == 7
            if (!strcmp(T[i].u, "g")) *scale = 1;
#endif
            return 1;
        }
    si[0] = 0;
    *scale = 1;
    *offset = 0;
    return 0;
}

/* dlog name: lowercase words joined by _. */
static void dname(char out[64], const char *in)
{
    size_t n = 0;
    int us = 0;
#if V2D_FAULT == 17
    int unused_v2d;
#endif
    for (const char *p = in; *p && n + 1 < 64; p++) {
        unsigned char c = (unsigned char)*p;
        if (isalnum(c)) {
            if (us && n)
                out[n++] = '_';
            if (n + 1 < 64)
                out[n++] = (char)tolower(c);
            us = 0;
        } else
            us = 1;
    }
    out[n] = 0;
    if (!n)
        snprintf(out, 64, "channel");
}

/* Set column i from a source name and unit. */
static void setcol(v2d_reader *r, int i, const char *outname, const char *unit, int note_unmapped)
{
    v2d_chan *c = &r->col[i];
    dname(c->name, outname);
    c->role = V2D_CH;
    if (!v2d_unit(unit, c->unit, &c->scale, &c->offset) && note_unmapped) {
#if V2D_FAULT != 4
        note(r, "unmapped: %s (source unit '%s') kept as read, unit []", c->name, unit);
#endif
    }
}

static void dedupe(v2d_reader *r)
{
    for (int i = 0; i < r->ncol; i++) {
        if (r->col[i].role != V2D_CH)
            continue;
        int k = 1;
        for (int j = 0; j < i; j++)
            if (!strcmp(r->col[j].name, r->col[i].name))
                k++;
        if (k > 1) {
            char b[64];
            snprintf(b, sizeof b, "%.58s_%u", r->col[i].name, (unsigned)k & 0x3ffu);
            memcpy(r->col[i].name, b, sizeof b);
        }
    }
}

/* Days since 1970-01-01 of a civil date (H. Hinnant's algorithm). */
static long long days_civil(long long y, int m, int d)
{
    y -= m <= 2;
    long long era = (y >= 0 ? y : y - 399) / 400;
    long long yoe = y - era * 400;
    long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void civil(long long z, int *y, int *m, int *d)
{
    z += 719468;
    long long era = (z >= 0 ? z : z - 146096) / 146097;
    long long doe = z - era * 146097;
    long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    long long mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yoe + era * 400 + (*m <= 2));
}

/* ISO 8601 "YYYY-MM-DDTHH:MM:SS[.fff][Z|+HH:MM]" to ms since 1970 UTC. */
static int iso_ms(const char *s, long long *ms)
{
    int Y, M, D, h, mi, n = 0;
    double sec;
    while (isspace((unsigned char)*s))
        s++;
    if (sscanf(s, "%4d-%2d-%2d%*1[T ]%2d:%2d:%n", &Y, &M, &D, &h, &mi, &n) != 5 || !n)
        return -1;
    const char *p = s + n;
    char *e;
    sec = strtod(p, &e);
    if (e == p || M < 1 || M > 12 || D < 1 || D > 31 || h > 23 || mi > 59 || sec < 0 || sec >= 61)
        return -1;
#if V2D_FAULT == 8
    sec = floor(sec);
#endif
    long long off = 0;
    if (*e == 'Z')
        e++;
    else if (*e == '+' || *e == '-') {
        int oh, om;
        if (sscanf(e + 1, "%2d:%2d", &oh, &om) != 2)
            return -1;
        off = (oh * 60LL + om) * 60000LL * (*e == '-' ? -1 : 1);
        e += 6;
    }
    if (*trim(e))
        return -1;
    *ms = days_civil(Y, M, D) * DAY_MS + ((h * 60LL + mi) * 60000LL) + llround(sec * 1000) - off;
    return 0;
}

/* ---- VBO ---- */

static const struct { const char *h, *name, *unit; int role; } VBO_STD[] = {
    {"satellites", "satellites", "", V2D_CH}, {"time", "time", "", V2D_TIME},
    {"latitude", "latitude", "", V2D_LAT}, {"longitude", "longitude", "", V2D_LON},
    {"velocity kmh", "speed", "km/h", V2D_CH}, {"velocity mph", "speed", "mph", V2D_CH},
    {"velocity knots", "speed", "knots", V2D_CH}, {"velocity m/s", "speed", "m/s", V2D_CH},
    {"velocity quality", "speed_quality", "km/h", V2D_CH}, {"velocity quality mph", "speed_quality", "mph", V2D_CH},
    {"velocity quality knots", "speed_quality", "knots", V2D_CH}, {"velocity quality m/s", "speed_quality", "m/s", V2D_CH},
    {"heading", "heading", "deg", V2D_CH}, {"height", "height", "m", V2D_CH},
    {"vertical velocity kmh", "vertical_speed", "km/h", V2D_CH}, {"vertical velocity mph", "vertical_speed", "mph", V2D_CH},
    {"vertical velocity knots", "vertical_speed", "knots", V2D_CH}, {"vertical velocity m/s", "vertical_speed", "m/s", V2D_CH},
    {"event 1 time", "event_1_time", "", V2D_CH}, {"gps_sats", "gps_sats", "", V2D_CH},
    {"glonass_sats", "glonass_sats", "", V2D_CH}, {"dgps status", "dgps_status", "", V2D_CH},
    {"solution type", "solution_type", "", V2D_CH}, {"avifileindex", "avifileindex", "", V2D_CH},
    {"avisynctime", "avisynctime", "?", V2D_CH},
    {"lat accel g", "lateral_accel", "g", V2D_CH}, {"gps_latacc", "lateral_accel", "g", V2D_CH},
    {"long accel g", "longitudinal_accel", "g", V2D_CH}, {"gps_longacc", "longitudinal_accel", "g", V2D_CH},
    {"yaw rate", "yaw_rate", "deg/s", V2D_CH}, {"yaw_rate", "yaw_rate", "deg/s", V2D_CH},
    {"yaw rate deg/s", "yaw_rate", "deg/s", V2D_CH}, {"yaw rate 2", "yaw_rate_2", "deg/s", V2D_CH},
    {"yaw_rate2", "yaw_rate_2", "deg/s", V2D_CH}, {"latacc", "lateral_accel_yaw_sensor", "g", V2D_CH},
    {"lateral accel (yaw sensor)", "lateral_accel_yaw_sensor", "g", V2D_CH},
    {"latacc 2", "lateral_accel_yaw_sensor_2", "g", V2D_CH}, {"latacc_2", "lateral_accel_yaw_sensor_2", "g", V2D_CH},
    {"radius of turn", "radius_of_turn", "m", V2D_CH}, {"distance m", "distance_logger", "m", V2D_CH},
    {"distance feet", "distance_logger", "ft", V2D_CH}, {"incremental time in seconds", "incremental_time", "s", V2D_CH},
    {"long acc calc", "longitudinal_accel_calc", "g", V2D_CH}, {"lat acc calc", "lateral_accel_calc", "g", V2D_CH},
    {"x position in metres", "x_position", "m", V2D_CH}, {"y position in metres", "y_position", "m", V2D_CH},
    {"x position in feet", "x_position", "ft", V2D_CH}, {"y position in feet", "y_position", "ft", V2D_CH},
    {"relative height", "relative_height", "m", V2D_CH}, {"centre line deviation", "centre_line_deviation", "m", V2D_CH},
    {"absolute heading", "absolute_heading", "deg", V2D_CH},
};

static int vbo_std(const char *h)
{
    for (size_t i = 0; i < sizeof VBO_STD / sizeof VBO_STD[0]; i++)
        if (lowereq(h, VBO_STD[i].h))
            return (int)i;
    return -1;
}

static int open_vbo(v2d_reader *r)
{
    enum { NONE, HEADER, UNITS, DATA, OTHER } sec = NONE;
    char units[V2D_MAXCH][32];
    int nunits = 0, nblank_tail = 0, g;
    while ((g = getline_buf(r)) > 0) {
        char *s = trim(r->buf);
        if (*s == '[') {
            if (sec == UNITS)
                nunits -= nblank_tail;
            nblank_tail = 0;
            if (lowereq(s, "[header]"))
                sec = HEADER;
            else if (lowereq(s, "[channel units]"))
                sec = UNITS;
            else if (lowereq(s, "[data]")) {
                sec = DATA;
                break;
            } else
                sec = OTHER;
            continue;
        }
        if (sec == NONE) {
            int d, m, y;
            if (sscanf(s, "File created on %d/%d/%d", &d, &m, &y) == 3 && m >= 1 && m <= 12 && d >= 1 && d <= 31) {
                r->date_ms = days_civil(y, m, d) * DAY_MS; /* DD/MM/YYYY: Racelogic's own example (07/12/2014 = 2014-12-07) */
                r->have_date = 1;
            }
        } else if (sec == HEADER && *s) {
            if (r->ncol >= V2D_MAXCH)
                return fail(r, r->line, "more than %d channels", V2D_MAXCH);
            snprintf(r->col[r->ncol].name, sizeof r->col[0].name, "%s", s); /* raw until its unit is known */
            r->ncol++;
        } else if (sec == UNITS) {
            if (nunits == 0 && !*s)
                continue; /* blank line straight after the section name */
            if (nunits < V2D_MAXCH)
                snprintf(units[nunits++], 32, "%s", s);
            nblank_tail = *s ? 0 : nblank_tail + 1;
        }
    }
    if (g < 0)
        return fail(r, r->line + 1, "line longer than %d bytes", V2D_LINE);
    if (sec != DATA)
        return fail(r, r->line, "no [data] section: no data");
    if (r->ncol == 0)
        return fail(r, r->line, "no channels in [header]");
    int nstd = 0, ncan = 0;
    for (int i = 0; i < r->ncol; i++)
        vbo_std(r->col[i].name) >= 0 ? nstd++ : ncan++;
    int units_ok = nunits == ncan;
    if (ncan && !units_ok)
        note(r, "VBO [channel units] has %d lines for %d non-standard channels: their units are not trusted", nunits, ncan);
    int k = 0, have_time = 0;
    for (int i = 0; i < r->ncol; i++) {
        char raw[64];
        memcpy(raw, r->col[i].name, sizeof raw);
        int s = vbo_std(raw);
        if (s >= 0) {
            setcol(r, i, VBO_STD[s].name, VBO_STD[s].unit, 1);
            r->col[i].role = VBO_STD[s].role;
            static const char *const gps[] = {"speed", "speed_quality", "heading", "height", "vertical_speed"};
            for (size_t k2 = 0; k2 < sizeof gps / sizeof gps[0]; k2++)
                if (!strcmp(r->col[i].name, gps[k2]))
                    r->col[i].gps = 1;
            if (VBO_STD[s].role == V2D_LAT) {
                r->ilat = i;
                r->col[i].scale = 1.0 / 60.0; /* minutes to degrees */
                snprintf(r->col[i].unit, sizeof r->col[i].unit, "deg");
            } else if (VBO_STD[s].role == V2D_LON) {
                r->ilon = i;
                r->col[i].scale = 1.0 / 60.0;
                snprintf(r->col[i].unit, sizeof r->col[i].unit, "deg");
#if V2D_FAULT != 1
                r->lonsign = -1; /* VBO longitude is positive WEST */
#endif
            } else if (VBO_STD[s].role == V2D_TIME)
                have_time = 1;
        } else {
            const char *u = units_ok ? units[k] : "?";
            setcol(r, i, raw, u, 1);
            k++;
        }
    }
    if (!have_time)
        return fail(r, r->line, "no time channel in [header]");
    return 0;
}

/* hhmmss.sss to ms of day. */
static int vbo_time(const char *tok, long long *ms)
{
    double v;
    if (num(tok, &v) != 1 || v < 0 || v >= 240000)
        return -1;
    long long t = llround(v * 1000);
    long long hh = t / 10000000, mm = t / 100000 % 100, ssms = t % 100000;
    if (hh > 23 || mm > 59 || ssms >= 60000)
        return -1;
    *ms = (hh * 60 + mm) * 60000 + ssms;
    return 0;
}

/* ---- CSV (RaceChrono v3, RaceBox) ---- */

/* Split r->buf on sep in place; fields into f[]. */
static int split(char *s, char sep, char **f, int max)
{
    int n = 0;
    if (sep == ' ') {
        while (*s) {
            while (*s == ' ' || *s == '\t')
                s++;
            if (!*s)
                break;
            if (n == max)
                return max + 1;
            f[n++] = s;
            while (*s && *s != ' ' && *s != '\t')
                s++;
            if (*s)
                *s++ = 0;
        }
        return n;
    }
    for (;;) {
        if (n == max)
            return max + 1;
        f[n++] = s;
        char *c = strchr(s, sep);
        if (!c)
            break;
        *c = 0;
        s = c + 1;
    }
    for (int i = 0; i < n; i++) {
        f[i] = trim(f[i]);
        size_t l = strlen(f[i]);
        if (l >= 2 && f[i][0] == '"' && f[i][l - 1] == '"') {
            f[i][l - 1] = 0;
            f[i]++;
        }
    }
    return n;
}

static int open_racechrono(v2d_reader *r)
{
    char *f[V2D_MAXCH + 1];
    int g, fmtv = -1;
    while ((g = getline_buf(r)) > 0) {
        if (!strncmp(r->buf, "Format,", 7))
            fmtv = atoi(r->buf + 7);
        if (!strncasecmp(r->buf, "timestamp,", 10))
            break;
    }
    if (g <= 0)
        return fail(r, r->line, "RaceChrono: no 'timestamp' header row: no data");
    if (fmtv != -1 && fmtv != 3)
        return fail(r, r->line, "RaceChrono CSV format %d: only format 3 is read", fmtv);
    int n = split(r->buf, ',', f, V2D_MAXCH);
    if (n > V2D_MAXCH)
        return fail(r, r->line, "more than %d columns", V2D_MAXCH);
    r->ncol = n;
    for (int i = 0; i < n; i++)
        snprintf(r->col[i].name, sizeof r->col[0].name, "%s", f[i]);
    if (getline_buf(r) <= 0)
        return fail(r, r->line, "RaceChrono: no units row");
    int nu = split(r->buf, ',', f, V2D_MAXCH);
    if (nu != n)
        return fail(r, r->line, "RaceChrono units row has %d cells for %d columns", nu, n);
    for (int i = 0; i < n; i++) {
        char raw[64];
        memcpy(raw, r->col[i].name, sizeof raw);
        if (i == 0) {
            if (!lowereq(f[0], "unix time"))
                return fail(r, r->line, "RaceChrono: timestamp unit '%s', expected 'unix time'", f[0]);
            r->col[0].role = V2D_TIME;
            snprintf(r->col[0].name, sizeof r->col[0].name, "timestamp");
            continue;
        }
        if (lowereq(raw, "latitude") || lowereq(raw, "longitude")) {
            int lat = lowereq(raw, "latitude");
            if (!lowereq(f[i], "deg"))
                return fail(r, r->line, "RaceChrono: %s unit '%s', expected 'deg'", raw, f[i]);
            dname(r->col[i].name, raw);
            snprintf(r->col[i].unit, sizeof r->col[i].unit, "deg");
            r->col[i].scale = 1;
            r->col[i].offset = 0;
            r->col[i].role = lat ? V2D_LAT : V2D_LON;
            if (lat && r->ilat < 0)
                r->ilat = i;
            else if (!lat && r->ilon < 0)
                r->ilon = i;
            else
                r->col[i].role = V2D_CH;
            continue;
        }
        setcol(r, i, raw, f[i], 1);
    }
    if (getline_buf(r) <= 0) /* the source row ("100: gps" ...) */
        return fail(r, r->line, "RaceChrono: no source row");
    return 0;
}

static const struct { const char *h, *name, *unit; } RB_DEF[] = {
    /* Assumed for RaceBox columns without a unit in parentheses: there is no public description of that CSV to cite. */
    {"altitude", "height", "m"}, {"speed", "speed", "km/h"}, {"heading", "heading", "deg"},
    {"gforcex", "accel_x", "g"}, {"gforcey", "accel_y", "g"}, {"gforcez", "accel_z", "g"},
    {"gyrox", "gyro_x", "deg/s"}, {"gyroy", "gyro_y", "deg/s"}, {"gyroz", "gyro_z", "deg/s"},
    {"satellites", "satellites", ""}, {"record", "record", ""}, {"lap", "lap", ""},
};

static int open_racebox(v2d_reader *r)
{
    char *f[V2D_MAXCH + 1];
    int g;
    while ((g = getline_buf(r)) > 0)
        if (!strncasecmp(r->buf, "Record,", 7))
            break;
    if (g <= 0)
        return fail(r, r->line, "RaceBox: no 'Record' header row: no data");
    int n = split(r->buf, ',', f, V2D_MAXCH);
    if (n > V2D_MAXCH)
        return fail(r, r->line, "more than %d columns", V2D_MAXCH);
    r->ncol = n;
    int have_time = 0;
    for (int i = 0; i < n; i++) {
        char h[64], u[32] = "";
        snprintf(h, sizeof h, "%s", f[i]);
        char *p = strchr(h, '(');
        int have_unit = 0;
        if (p) {
            char *q = strchr(p, ')');
            if (q) {
                *q = 0;
                snprintf(u, sizeof u, "%s", p + 1);
                have_unit = 1;
            }
            *p = 0;
        }
        char *hn = trim(h);
        if (lowereq(hn, "time")) {
            r->col[i].role = V2D_TIME;
            snprintf(r->col[i].name, sizeof r->col[i].name, "time");
            have_time = 1;
            continue;
        }
        if (lowereq(hn, "latitude") || lowereq(hn, "longitude")) {
            int lat = lowereq(hn, "latitude");
            dname(r->col[i].name, hn);
            snprintf(r->col[i].unit, sizeof r->col[i].unit, "deg");
            r->col[i].scale = 1;
            r->col[i].role = lat ? V2D_LAT : V2D_LON;
            if (lat)
                r->ilat = i;
            else
                r->ilon = i;
            continue;
        }
        const char *name = hn;
        if (!have_unit)
            for (size_t k = 0; k < sizeof RB_DEF / sizeof RB_DEF[0]; k++)
                if (lowereq(hn, RB_DEF[k].h)) {
                    name = RB_DEF[k].name;
                    snprintf(u, sizeof u, "%s", RB_DEF[k].unit);
                    have_unit = 1;
                    break;
                }
        setcol(r, i, name, have_unit ? u : "?", 1);
    }
    if (!have_time)
        return fail(r, r->line, "RaceBox: no Time column");
    return 0;
}

/* ---- GPX: a character scanner, no line structure assumed ---- */

static int gpx_tag(v2d_reader *r, char *tag, size_t cap, char *text, size_t tcap)
{
    int c;
    while ((c = getc(r->f)) != EOF && c != '<')
        if (c == '\n')
            r->line++;
    if (c == EOF)
        return 0;
    size_t n = 0;
    while ((c = getc(r->f)) != EOF && c != '>') {
        if (c == '\n') {
            r->line++;
            c = ' ';
        }
        if (n + 1 < cap)
            tag[n++] = (char)c;
    }
    tag[n] = 0;
    if (c == EOF)
        return 0;
    n = 0;
    while ((c = getc(r->f)) != EOF && c != '<') {
        if (c == '\n')
            r->line++;
        if (n + 1 < tcap)
            text[n++] = (char)c;
    }
    text[n] = 0;
    if (c == '<')
        ungetc(c, r->f);
    return 1;
}

static int gpx_attr(const char *tag, const char *key, double *v)
{
    char pat[16];
    snprintf(pat, sizeof pat, " %s=", key);
    const char *p = strstr(tag, pat);
    if (!p)
        return -1;
    p += strlen(pat);
    char q = *p++;
    if (q != '"' && q != '\'')
        return -1;
    char b[64];
    size_t n = 0;
    while (*p && *p != q && n + 1 < sizeof b)
        b[n++] = *p++;
    b[n] = 0;
    return num(b, v) == 1 ? 0 : -1;
}

static int open_gpx(v2d_reader *r)
{
    r->ncol = 3;
    r->ilat = 0;
    r->ilon = 1;
    snprintf(r->col[0].name, 64, "latitude");
    snprintf(r->col[1].name, 64, "longitude");
    for (int i = 0; i < 2; i++) {
        snprintf(r->col[i].unit, 16, "deg");
        r->col[i].scale = 1;
        r->col[i].role = i ? V2D_LON : V2D_LAT;
    }
    setcol(r, 2, "height", "m", 0);
    note(r, "GPX carries no g data and is usually about 1 Hz: too coarse for a run report (AUTOCROSS.md section 4)");
    return 0;
}

/* ---- open, next ---- */

static v2d_fmt detect(v2d_reader *r)
{
    char head[4096];
    size_t n = fread(head, 1, sizeof head - 1, r->f);
    head[n] = 0;
    rewind(r->f);
    for (size_t i = 0; i < n; i++)
        if (!head[i])
            head[i] = ' ';
    if (strstr(head, "<gpx"))
        return V2D_GPX;
    if (strstr(head, "<kml"))
        return V2D_KML;
    v2d_fmt f = V2D_UNKNOWN;
    for (int i = 0; i < 64 && f == V2D_UNKNOWN; i++) {
        int g = getline_buf(r);
        if (g <= 0)
            break;
        char *s = trim(r->buf);
        if (!strncmp(s, "File created on", 15) || lowereq(s, "[header]") || lowereq(s, "[data]"))
            f = V2D_VBO;
        else if (strstr(s, "created using RaceChrono") || !strcmp(s, "Format,3") ||
                 !strncasecmp(s, "timestamp,", 10))
            f = V2D_RACECHRONO;
        else if (!strncasecmp(s, "Record,", 7) && strcasestr(s, "Latitude"))
            f = V2D_RACEBOX;
    }
    rewind(r->f);
    r->line = 0;
    return f;
}

int v2d_open(v2d_reader *r, const char *path)
{
    memset(r, 0, sizeof *r);
    r->ilat = r->ilon = -1;
    r->latsign = r->lonsign = 1;
    r->f = fopen(path, "rb");
    if (!r->f)
        return fail(r, 0, "cannot open: %s", strerror(errno));
    if (fseek(r->f, 0, SEEK_SET))
        return fail(r, 0, "not a seekable file (the reader makes two passes): %s", strerror(errno));
    r->fmt = detect(r);
    int rc;
    switch (r->fmt) {
    case V2D_VBO: rc = open_vbo(r); break;
    case V2D_RACECHRONO: rc = open_racechrono(r); break;
    case V2D_RACEBOX: rc = open_racebox(r); break;
    case V2D_GPX: rc = open_gpx(r); break;
    case V2D_KML:
#if V2D_FAULT == 15
        return fail(r, 0, "unknown format");
#endif
        return fail(r, 0, "KML is not read: no g data and too coarse for a run report (AUTOCROSS.md section 4); "
                          "ask for the logger's VBO or CSV");
    default:
#if V2D_FAULT == 19
        r->fmt = V2D_RACEBOX;
        return open_racebox(r);
#endif
        return fail(r, 0, "unknown format (not VBO, RaceChrono CSV v3, RaceBox CSV or GPX): no data");
    }
    if (rc)
        return rc;
#if V2D_FAULT != 16
    dedupe(r);
#endif
    r->data_pos = ftell(r->f);
    r->data_line = r->line;
    v2d_rewind(r);
    return 0;
}

int v2d_rewind(v2d_reader *r)
{
    if (fseek(r->f, r->data_pos, SEEK_SET))
        return fail(r, 0, "cannot seek: %s", strerror(errno));
    r->line = r->data_line;
    r->nrows = 0;
    r->day_ms = 0;
    r->dist = 0;
    r->have_fix = 0;
    return 0;
}

void v2d_close(v2d_reader *r)
{
    if (r->f)
        fclose(r->f);
    r->f = nullptr;
}

static double haversine(double la1, double lo1, double la2, double lo2)
{
    double p1 = la1 * V2D_DEG, p2 = la2 * V2D_DEG;
    double dp = p2 - p1, dl = (lo2 - lo1) * V2D_DEG;
    double a = sin(dp / 2) * sin(dp / 2) + cos(p1) * cos(p2) * sin(dl / 2) * sin(dl / 2);
#if V2D_FAULT == 11
    return 2 * 6378137.0 * asin(sqrt(a < 1 ? a : 1));
#endif
    return 2 * V2D_R_EARTH * asin(sqrt(a < 1 ? a : 1));
}

/* Time of this row as ms (absolute for CSV/GPX, ms of day for VBO before rollover). */
static int row_time(v2d_reader *r, long long ms)
{
    if (r->fmt == V2D_VBO) {
        if (r->nrows > 0) {
            long long abs_ms = ms + r->day_ms;
#if V2D_FAULT != 3
            if (abs_ms < r->prev_ms && r->prev_ms - abs_ms > DAY_MS / 2) {
                r->day_ms += DAY_MS;
                abs_ms += DAY_MS;
                note(r, "time passes midnight UTC at line %ld: one day added", r->line);
            }
#endif
            ms = abs_ms;
        }
    }
#if V2D_FAULT != 9
    if (r->nrows > 0 && ms < r->prev_ms)
        return fail(r, r->line, "time goes backwards (%.3f s after %.3f s)", (ms - r->ms0) / 1000.0,
                    (r->prev_ms - r->ms0) / 1000.0);
#endif
    if (r->nrows == 0) {
        r->ms0 = ms;
        if (r->fmt == V2D_VBO) {
            r->have_start = r->have_date;
            r->start_ms = r->date_ms + ms;
        } else {
            r->have_start = 1;
            r->start_ms = ms;
        }
    }
    r->prev_ms = ms;
    r->t = (ms - r->ms0) / 1000.0;
    return 0;
}

static void finish_row(v2d_reader *r)
{
    double la = r->ilat >= 0 ? r->val[r->ilat] : NAN, lo = r->ilon >= 0 ? r->val[r->ilon] : NAN;
    if (isnan(la) || isnan(lo) || (la == 0 && lo == 0) || fabs(la) > 90 || fabs(lo) > 180) {
        if (r->ilat >= 0)
            r->val[r->ilat] = NAN;
        if (r->ilon >= 0)
            r->val[r->ilon] = NAN;
        for (int i = 0; i < r->ncol; i++)
            if (r->col[i].gps)
                r->val[i] = NAN;
        r->distance = NAN;
    } else {
        if (r->have_fix)
            r->dist += haversine(r->plat, r->plon, la, lo);
        r->plat = la;
        r->plon = lo;
        r->have_fix = 1;
        r->distance = r->dist;
    }
    r->nrows++;
}

static int next_gpx(v2d_reader *r)
{
    char tag[1024], text[256];
    int in = 0, have_t = 0;
    long long ms = 0;
    long start_line = r->line;
    while (gpx_tag(r, tag, sizeof tag, text, sizeof text)) {
        if (!strncmp(tag, "trkpt", 5) && (tag[5] == ' ' || tag[5] == '/' || !tag[5])) {
            in = 1;
            have_t = 0;
            start_line = r->line + 1;
            r->val[2] = NAN;
            if (gpx_attr(tag, "lat", &r->val[0]) || gpx_attr(tag, "lon", &r->val[1]))
                return fail(r, start_line, "GPX trkpt without a numeric lat and lon");
        } else if (in && !strcmp(tag, "ele")) {
            if (num(text, &r->val[2]) < 0)
                return fail(r, r->line + 1, "bad number in <ele>: '%s'", trim(text));
        } else if (in && !strcmp(tag, "time")) {
            if (iso_ms(text, &ms))
                return fail(r, r->line + 1, "bad time in <time>: '%s'", trim(text));
            have_t = 1;
        } else if (in && !strcmp(tag, "/trkpt")) {
            if (!have_t)
                return fail(r, start_line, "GPX trkpt without <time>");
            long keep = r->line;
            r->line = start_line;
            if (row_time(r, ms))
                return -1;
            r->line = keep;
            finish_row(r);
            return 1;
        }
    }
    if (in)
        return fail(r, start_line, "GPX ends inside a trkpt (truncated)");
    return 0;
}

int v2d_next(v2d_reader *r)
{
    if (r->fmt == V2D_GPX)
        return next_gpx(r);
    char *f[V2D_MAXCH + 1];
    char sep = r->fmt == V2D_VBO ? ' ' : ',';
    for (;;) {
        int g = getline_buf(r);
        if (g < 0)
            return fail(r, r->line + 1, "line longer than %d bytes", V2D_LINE);
        if (g == 0)
            return 0;
        char *s = trim(r->buf);
        if (!*s)
            continue;
        if (r->fmt == V2D_VBO && *s == '[')
            return 0; /* a section after [data] */
        int n = split(s, sep, f, r->ncol);
#if V2D_FAULT == 18
        volatile int over = V2D_MAXCH + 1;
        f[over] = s; /* one past the end of f[]: only the sanitizer build notices */
#endif
#if V2D_FAULT == 14
        for (; n < r->ncol; n++)
            f[n] = (char *)"0";
#endif
        if (n != r->ncol) {
            if (!r->had_nl) {
                int c = getc(r->f);
                if (c == EOF) {
#if V2D_FAULT != 5
                    note(r, "last line %ld is cut short (%d of %d columns): dropped", r->line, n, r->ncol);
                    return 0;
#endif
                }
                if (c != EOF)
                    ungetc(c, r->f);
            }
            return fail(r, r->line, "%d columns, expected %d", n, r->ncol);
        }
        long long ms = 0;
        for (int i = 0; i < r->ncol; i++) {
            v2d_chan *c = &r->col[i];
            if (c->role == V2D_TIME) {
                double v;
                int bad;
                if (r->fmt == V2D_VBO)
                    bad = vbo_time(f[i], &ms);
                else if (r->fmt == V2D_RACECHRONO)
                    bad = num(f[i], &v) != 1 || (ms = llround(v * 1000), 0);
                else
                    bad = iso_ms(f[i], &ms);
                if (bad)
                    return fail(r, r->line, "bad time '%s'", f[i]);
                r->val[i] = NAN;
                continue;
            }
            double v;
            int k = num(f[i], &v);
            if (k < 0)
                return fail(r, r->line, "bad number '%s' in column %d (%s)", f[i], i + 1, c->name);
            if (k == 0 && r->fmt == V2D_VBO)
                return fail(r, r->line, "empty cell in column %d", i + 1);
            double sign = c->role == V2D_LAT ? r->latsign : c->role == V2D_LON ? r->lonsign : 1;
            r->val[i] = k ? sign * (v * c->scale + c->offset) : NAN;
        }
        if (row_time(r, ms))
            return -1;
        finish_row(r);
        return 1;
    }
}

/* ---- the tool ---- */

static void put(FILE *o, double v)
{
    if (!isnan(v))
        fprintf(o, "%.12g", v);
}

static int run(const char *in, const char *outp)
{
    static v2d_reader R;
    v2d_reader *r = &R;
    if (v2d_open(r, in)) {
        fprintf(stderr, "vbo2dlog: %s: %s\n", in, r->err);
        return 1;
    }
    /* pass 1: check every row, collect notes and the GPS rate */
    int rc, nfix = 0;
    long rows = 0;
    double tf0 = 0, tf1 = 0;
    while ((rc = v2d_next(r)) == 1) {
        rows++;
        if (!isnan(r->distance)) {
            if (!nfix)
                tf0 = r->t;
            tf1 = r->t;
            nfix++;
        }
    }
    if (rc < 0) {
        fprintf(stderr, "vbo2dlog: %s: %s\n", in, r->err);
        v2d_close(r);
        return 1;
    }
    if (rows == 0 && V2D_FAULT != 13) {
        fprintf(stderr, "vbo2dlog: %s: line %ld: no data rows\n", in, r->line);
        v2d_close(r);
        return 1;
    }
    if (nfix == 0)
        note(r, "no GPS fix in any row: distance is empty throughout");
    else if (nfix >= 2) {
        double hz = (nfix - 1) / (tf1 - tf0 > 0 ? tf1 - tf0 : 1e-9);
#if V2D_FAULT != 12
        if (hz < 2)
            note(r, "GPS rate %.2g Hz: too coarse for a run report (AUTOCROSS.md section 4)", hz);
#endif
    }
    if (r->fmt == V2D_VBO && !r->have_date)
        note(r, "VBO has no 'File created on' date: no start key");
    if (r->fmt == V2D_VBO && r->have_date)
        note(r, "start date from 'File created on' read as DD/MM/YYYY; that line is the logger's clock, the times are UTC");
    r->pass = 1;
    if (v2d_rewind(r)) {
        fprintf(stderr, "vbo2dlog: %s: %s\n", in, r->err);
        return 1;
    }
    FILE *o = stdout;
    if (outp && !(o = fopen(outp, "w"))) {
        fprintf(stderr, "vbo2dlog: %s: %s\n", outp, strerror(errno));
        v2d_close(r);
        return 1;
    }
    const char *base = strrchr(in, '/');
    base = base ? base + 1 : in;
    fprintf(o, "# dlog 1.0.0\n# source: vbo2dlog %s (%s)\n# subject: %s\n# state: MEASURED\n", V2D_VERSION,
            v2d_fmt_name(r->fmt), base);
    if (r->have_start) {
        int y, m, d;
        long long s = r->start_ms;
        long long days = (s >= 0 ? s : s - DAY_MS + 1) / DAY_MS, msd = s - days * DAY_MS;
        civil(days, &y, &m, &d);
        fprintf(o, "# start: %04d-%02d-%02dT%02lld:%02lld:%02lld.%03lld+00:00\n", y, m, d, msd / 3600000,
                msd / 60000 % 60, msd / 1000 % 60, msd % 1000);
    }
    fprintf(o, "# note: distance is the sum of haversine steps between fixes on a sphere of radius %.1f m "
               "(WGS84 mean radius); angles in rad except latitude and longitude in deg\n", V2D_R_EARTH);
    for (int i = 0; i < r->nnote; i++)
        fprintf(o, "# note: %s\n", r->note[i]);
    fprintf(o, "time [s],distance [m]");
    for (int i = 0; i < r->ncol; i++)
        if (r->col[i].role != V2D_TIME)
            fprintf(o, ",%s [%s]", r->col[i].name, r->col[i].unit);
    fputc('\n', o);
    while ((rc = v2d_next(r)) == 1) {
        put(o, r->t);
        fputc(',', o);
        put(o, r->distance);
        for (int i = 0; i < r->ncol; i++)
            if (r->col[i].role != V2D_TIME) {
                fputc(',', o);
                put(o, r->val[i]);
            }
        fputc('\n', o);
    }
    fprintf(o, "# end\n");
    v2d_close(r);
    int werr = ferror(o);
    if (outp)
        werr |= fclose(o);
    else
        werr |= fflush(o);
    if (rc < 0 || werr) {
        fprintf(stderr, "vbo2dlog: %s\n", rc < 0 ? r->err : "write failed");
        return 1;
    }
    return 0;
}

#ifndef V2D_NO_MAIN
int main(int argc, char **argv)
{
    if (argc < 2 || argc > 3 || argv[1][0] == '-') {
        fprintf(stderr, "usage: vbo2dlog IN [OUT.dlog.csv]   (VBO, RaceChrono CSV v3, RaceBox CSV, GPX; stdout without OUT)\n");
        return 2;
    }
    return run(argv[1], argc == 3 ? argv[2] : nullptr);
}
#endif
