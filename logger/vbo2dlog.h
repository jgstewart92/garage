/* vbo2dlog 1.0.0: one reader for GPS/data-logger files (VBO, RaceChrono CSV v3, RaceBox CSV, GPX) into dlog 1.0.0.
 * Format is detected from content, never from the file name. Values come out in SI (latitude and longitude in deg).
 * libc only; the reader holds one row buffer and allocates nothing per sample. */
#ifndef VBO2DLOG_H
#define VBO2DLOG_H

#include <stdio.h>

#define V2D_VERSION "1.0.0"
#define V2D_MAXCH 256   /* input columns */
#define V2D_LINE 65536  /* longest line, bytes */
#define V2D_MAXNOTE 64

typedef enum { V2D_UNKNOWN, V2D_VBO, V2D_RACECHRONO, V2D_RACEBOX, V2D_GPX, V2D_KML } v2d_fmt;

/* Role of an input column. */
enum { V2D_CH, V2D_TIME, V2D_LAT, V2D_LON };

typedef struct {
    char name[64];   /* dlog name: lowercase words joined by _ */
    char unit[16];   /* SI unit, "" for none */
    double scale, offset; /* si = raw * scale + offset */
    int role;
    int gps;         /* a GPS solution value: empty on a row without a fix (VBO writes zeros there) */
} v2d_chan;

typedef struct {
    FILE *f;
    v2d_fmt fmt;
    long line;            /* line number of the row just read (1-based) */
    int ncol;
    v2d_chan col[V2D_MAXCH];
    int ilat, ilon;       /* column of latitude/longitude, -1 if none */
    double latsign, lonsign;
    long long start_ms;   /* wall time of time 0, ms since 1970 UTC */
    int have_start;
    long long date_ms;    /* VBO: midnight UTC of the file date */
    int have_date;
    /* iteration state */
    long data_pos, data_line;
    long long ms0, prev_ms, day_ms;
    int nrows;
    double plat, plon, dist;
    int have_fix;
    /* the current sample */
    double t, distance;   /* s from time 0; m along the track, NAN without a fix */
    double val[V2D_MAXCH];/* SI value per input column, NAN = no sample */
    int had_nl;
    int pass;             /* notes are collected on pass 0 only */
    char buf[V2D_LINE];
    char err[320];
    int nnote;
    char note[V2D_MAXNOTE][200];
} v2d_reader;

const char *v2d_fmt_name(v2d_fmt f);
/* 0 on success; -1 with r->err set ("LINE: message" when a line is at fault). */
int v2d_open(v2d_reader *r, const char *path);
/* 1 = a sample in r->t, r->distance, r->val; 0 = end; -1 = refused, r->err set. */
int v2d_next(v2d_reader *r);
/* Back to the first sample, for a second pass. */
int v2d_rewind(v2d_reader *r);
void v2d_close(v2d_reader *r);
/* Map a source unit to SI. Returns 1 when known. */
int v2d_unit(const char *u, char si[16], double *scale, double *offset);

#endif
