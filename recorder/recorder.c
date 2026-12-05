/* recorder 0.1.2, see recorder.h. REC_FAULT (a number) plants one fault for check.sh; the app builds without it. */
#include "recorder.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "mk_onset.h"

#ifndef REC_FAULT
#define REC_FAULT 0
#endif

#define MAX_PENDING 65536          /* samples held: 80 s of 800 a second */
#define FUTURE_NS 100000000LL      /* a sample this far ahead of the clock is on some other clock */
#define FRAME 160                  /* 10 ms of audio per level */
#define FRAME_NS 10000000LL
#define QUIET_GAP_NS 50000000LL    /* missing audio longer than this is silence to the onset rule */
#define SPLICE 320                 /* samples (20 ms) the WAV may drift from the log's clock before it is put right */
#define SYNC_NS 1000000000LL       /* fdatasync once a second */
#define WAV_HEAD 44
#define WAV_MAX 4294960000ULL      /* bytes of samples a WAV header can state: 37 h */
#define NS_PER_SAMPLE (1e9 / REC_AUDIO_HZ)

typedef struct {
    int64_t t; /* ns from the start */
    uint64_t seq;
    double v;
    int id;
} sample;

typedef struct {
    char name[48], unit[24];
    char src[48]; /* the source it belongs to (rec_source); its own name when none was named */
    double rate;
    rec_counts c;
} channel;

struct rec {
    /* Lock order: io, audio, m. m is held only for memory work, so a slow disk never holds a sensor thread. */
    pthread_mutex_t m, io, audio;
    rec_state state;
    char reason[256];
    char log_path[1024], wav_path[1024], rep_path[1024], name[128];
    char subject[256], source[256], state_text[256], cur_src[48];
    int64_t wall_ms;
    int utc_offset_min, has_audio;
    int64_t (*clock)(void *);
    void *clock_arg;
    int64_t t0, t_stop;
    channel ch[REC_MAX_CHANNELS];
    int nch, id_onset, id_lost;
    sample *pend, *due;
    size_t npend;
    uint64_t seq, lost, lost_shown, rows;
    int64_t last_row; /* ns from the start of the newest row in the file or on its way there; -1 none */
    /* io */
    int fd, wfd;
    int log_dead, wav_dead;
    uint64_t log_bytes;
    int64_t last_sync;
    size_t head_bytes; /* the head and the header row, as rec_begin wrote them */
    char *out;
    size_t nout, cap_out;
    /* audio */
    double a_next; /* ns from the start of the next sample expected */
    int a_have, nf;
    double fbuf[FRAME];
    double f_t, last_ft; /* ns: start of the frame being filled, of the last one scored */
    int have_ft;
    uint64_t wav_samples, heard, muted, received;
    uint64_t gaps, abad, markers;
    double gap_ns, level;
    mk_onset det;
    mk_onset_floor flo;
};

static int64_t boottime(void *)
{
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

[[gnu::format(printf, 2, 3)]] static void fail(rec *r, const char *fmt, ...)
{
    char text[sizeof r->reason];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    pthread_mutex_lock(&r->m);
    if (r->state != REC_FAILED) {
        r->state = REC_FAILED;
        memcpy(r->reason, text, sizeof text);
        r->t_stop = r->clock(r->clock_arg);
    }
    pthread_mutex_unlock(&r->m);
}

/* All n bytes or -1 with errno; *done counts what got there. */
static int write_all(int fd, const void *p, size_t n, size_t *done)
{
    *done = 0;
    while (*done < n) {
        const ssize_t k = write(fd, (const char *)p + *done, n - *done);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) {
            if (!k) errno = EIO;
            return -1;
        }
        *done += (size_t)k;
    }
    return 0;
}

/* Whole lines to the log. On a failed write the file is cut back to its last whole line. */
static void log_write(rec *r, const char *p, size_t n)
{
    size_t done;
    if (r->log_dead || !n) return;
    if (write_all(r->fd, p, n, &done)) {
#if REC_FAULT == 4
        return; /* planted: a write error ignored */
#endif
        const int e = errno;
        size_t whole = done;
        while (whole && p[whole - 1] != '\n') whole--;
#if REC_FAULT == 9
        whole = done; /* planted: the cut row stays */
#endif
        r->log_bytes += whole;
        r->log_dead = 1;
        const int cut = ftruncate(r->fd, (off_t)r->log_bytes);
        fail(r, "The log could not be written: %s.%s", strerror(e), cut ? " Its last line may be cut short." : "");
        return;
    }
    r->log_bytes += n;
}

static void put16(unsigned char *p, unsigned v) { p[0] = (unsigned char)v, p[1] = (unsigned char)(v >> 8); }
static void put32(unsigned char *p, uint32_t v) { put16(p, v & 0xffff), put16(p + 2, v >> 16); }

static int wav_head(rec *r)
{
    unsigned char h[WAV_HEAD] = "RIFF....WAVEfmt ";
    const uint32_t bytes = (uint32_t)(r->wav_samples * 2);
    put32(h + 4, 36 + bytes), put32(h + 16, 16), put16(h + 20, 1), put16(h + 22, 1);
    put32(h + 24, REC_AUDIO_HZ), put32(h + 28, REC_AUDIO_HZ * 2), put16(h + 32, 2), put16(h + 34, 16);
    memcpy(h + 36, "data", 4), put32(h + 40, bytes);
    const ssize_t k = pwrite(r->wfd, h, sizeof h, 0);
    if (k == sizeof h) return 0;
    if (k >= 0) errno = EIO;
    return -1;
}

static int wav_put(rec *r, const int16_t *s, size_t n)
{
    size_t done;
    if (r->wav_dead) return -1;
    if ((r->wav_samples + n) * 2 > WAV_MAX) {
        r->wav_dead = 1;
        fail(r, "The audio file is full (37 hours).");
        return -1;
    }
    if (!write_all(r->wfd, s, n * 2, &done)) {
        r->wav_samples += n;
        return 0;
    }
    const int e = errno;
    r->wav_samples += done / 2;
    r->wav_dead = 1;
    (void)!ftruncate(r->wfd, (off_t)(WAV_HEAD + r->wav_samples * 2));
    (void)wav_head(r); /* the header already exists, so this needs no new space */
    fail(r, "The audio file could not be written: %s.", strerror(e));
    return -1;
}

static int wav_zeros(rec *r, uint64_t n)
{
    static const int16_t z[4096];
    while (n) {
        const size_t k = n < 4096 ? (size_t)n : 4096;
        if (wav_put(r, z, k)) return -1;
        n -= k;
    }
    return 0;
}

/* ---- setting up ---- */

static void one_line(char *d, size_t n, const char *s)
{
    snprintf(d, n, "%s", s ? s : "");
    for (; *d; d++)
        if ((unsigned char)*d < 32) *d = ' ';
}

rec *rec_open(const rec_config *c, char *err, size_t nerr)
{
    const char *ok = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-";
    if (!c || !c->dir || !c->name || !*c->name || *c->name == '.' || c->name[strspn(c->name, ok)] ||
        strlen(c->name) >= sizeof((rec *)0)->name || strlen(c->dir) > 800) {
        snprintf(err, nerr, "The recording's folder or name is not usable.");
        return NULL;
    }
    rec *r = calloc(1, sizeof *r);
    if (r) {
        r->pend = malloc(MAX_PENDING * sizeof *r->pend);
        r->due = malloc(MAX_PENDING * sizeof *r->due);
        r->cap_out = 1 << 16;
        r->out = malloc(r->cap_out);
    }
    if (!r || !r->pend || !r->due || !r->out) {
        if (r) free(r->pend), free(r->due), free(r->out), free(r);
        snprintf(err, nerr, "Out of memory.");
        return NULL;
    }
    pthread_mutex_init(&r->m, NULL), pthread_mutex_init(&r->io, NULL), pthread_mutex_init(&r->audio, NULL);
    snprintf(r->name, sizeof r->name, "%s", c->name);
    snprintf(r->log_path, sizeof r->log_path, "%s/%s.dlog.csv", c->dir, c->name);
    snprintf(r->wav_path, sizeof r->wav_path, "%s/%s.wav", c->dir, c->name);
    snprintf(r->rep_path, sizeof r->rep_path, "%s/%s.rec.tsv", c->dir, c->name);
    one_line(r->subject, sizeof r->subject, c->subject);
    one_line(r->source, sizeof r->source, c->source);
    one_line(r->state_text, sizeof r->state_text, c->state);
    r->wall_ms = c->wall_ms, r->utc_offset_min = c->utc_offset_min, r->has_audio = c->audio;
    r->clock = c->clock ? c->clock : boottime, r->clock_arg = c->clock_arg;
    r->fd = r->wfd = r->id_onset = r->id_lost = -1;
    r->last_row = -1;
    r->level = (double)NAN;
    mk_onset_init(&r->det, NULL), mk_onset_floor_init(&r->flo, NULL);
    return r;
}

static int good_name(const char *name, size_t max)
{
    return name && *name && !name[strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789_")] && strlen(name) < max;
}

int rec_source(rec *r, const char *name)
{
    if (!r || r->state != REC_OPEN || !good_name(name, sizeof r->cur_src)) return -1;
    snprintf(r->cur_src, sizeof r->cur_src, "%s", name);
    return 0;
}

int rec_channel(rec *r, const char *name, const char *unit, double rate)
{
    if (!r || r->state != REC_OPEN || r->nch >= REC_MAX_CHANNELS - 2 || !unit || !good_name(name, sizeof r->ch[0].name) ||
        strlen(unit) >= sizeof r->ch[0].unit || strpbrk(unit, ",[]\"\r\n\t") || !(rate >= 0 && isfinite(rate)) ||
        !strcmp(name, "time") || !strcmp(name, "voice_onset") || !strcmp(name, "samples_lost"))
        return -1;
    for (int i = 0; i < r->nch; i++)
        if (!strcmp(r->ch[i].name, name)) return -1;
    channel *c = &r->ch[r->nch];
    snprintf(c->name, sizeof c->name, "%s", name);
    snprintf(c->unit, sizeof c->unit, "%s", unit);
    snprintf(c->src, sizeof c->src, "%s", *r->cur_src ? r->cur_src : name);
    c->rate = rate;
    return r->nch++;
}

[[gnu::format(printf, 2, 3)]] static void out(rec *r, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    const int k = vsnprintf(r->out + r->nout, r->cap_out - r->nout, fmt, ap);
    va_end(ap);
    if (k > 0) r->nout += (size_t)k;
}

/* The sources that put no sample in the file, as rec_stop finds them: each one's note, and the state without them. */
typedef struct {
    int n;
    char name[REC_MAX_CHANNELS][48], note[REC_MAX_CHANNELS][320];
    char state[512];
} empties;

static int is_empty(const empties *e, const char *src)
{
    for (int i = 0; i < e->n; i++)
        if (!strcmp(e->name[i], src)) return 1;
    return 0;
}

/* The state with each empty source taken out of its list, and NOT CONNECTED (those) added. "A (x, y), B (z)": lists in
   brackets; a word with no list ("MEASURED") stays unless no source gave anything. */
static void restate(empties *e, const char *state, int all_empty)
{
    char *o = e->state;
    size_t n = 0;
    const size_t cap = sizeof e->state;
#define PUT(...) do { const int k = snprintf(o + n, cap - n, __VA_ARGS__); if (k > 0) n += (size_t)k < cap - n ? (size_t)k : cap - n - 1; } while (0)
    for (const char *p = state; *p;) {
        while (*p == ' ' || *p == ',') p++;
        if (!*p) break;
        const char *q = p;
        while (*q && *q != ',' && *q != '(') q++;
        const char *word_end = q;
        while (word_end > p && word_end[-1] == ' ') word_end--;
        if (*q == '(') {
            const char *close = strchr(q, ')');
            if (!close) close = q + strlen(q);
            int kept = 0;
            for (const char *a = q + 1; a < close;) {
                while (a < close && (*a == ' ' || *a == ',')) a++;
                const char *b = a;
                while (b < close && *b != ',') b++;
                const char *be = b;
                while (be > a && be[-1] == ' ') be--;
                char nm[48];
                snprintf(nm, sizeof nm, "%.*s", (int)(be - a), a);
                if (be > a && !is_empty(e, nm)) {
                    if (!kept++) PUT("%s%.*s (", n ? ", " : "", (int)(word_end - p), p);
                    else PUT(", ");
                    PUT("%s", nm);
                }
                a = b;
            }
            if (kept) PUT(")");
            p = *close ? close + 1 : close;
        } else {
            if (!all_empty) PUT("%s%.*s", n ? ", " : "", (int)(word_end - p), p);
            p = q;
        }
    }
    PUT("%sNOT CONNECTED (", n ? ", " : "");
    for (int i = 0; i < e->n; i++) PUT("%s%s", i ? ", " : "", e->name[i]);
    PUT(")");
#undef PUT
}

/* r->m not held */
static void find_empties(rec *r, empties *e)
{
    e->n = 0;
    int sources = 0;
    pthread_mutex_lock(&r->audio);
    const uint64_t heard = r->received, refused = r->abad;
    pthread_mutex_unlock(&r->audio);
    pthread_mutex_lock(&r->m);
    for (int i = 0; i < r->nch; i++) {
        if (i == r->id_lost) continue;
        int seen = 0;
        for (int k = 0; k < i; k++)
            if (k != r->id_lost && !strcmp(r->ch[k].src, r->ch[i].src)) seen = 1;
        if (seen) continue;
        sources++;
        const int voice = r->has_audio && !strcmp(r->ch[i].src, "voice");
        uint64_t kept = voice ? heard : 0, sent = voice ? refused : 0;
        for (int k = i; k < r->nch; k++)
            if (k != r->id_lost && !strcmp(r->ch[k].src, r->ch[i].src)) {
                const rec_counts *c = &r->ch[k].c;
                kept += c->written, sent += c->early + c->late + c->bad + c->full;
            }
#if REC_FAULT == 12 /* planted: a source that sent nothing goes unsaid */
        kept = 1;
#endif
        if (kept || e->n >= REC_MAX_CHANNELS) continue;
        snprintf(e->name[e->n], sizeof e->name[0], "%s", r->ch[i].src);
        if (!sent) snprintf(e->note[e->n], sizeof e->note[0], "%s: 0 samples (the source sent none)", r->ch[i].src);
        else snprintf(e->note[e->n], sizeof e->note[0], "%s: 0 samples in the file (%" PRIu64 " %s sent, none kept; see %s.rec.tsv)",
                      r->ch[i].src, sent, voice ? "samples or buffers" : "samples", r->name);
        e->n++;
    }
    pthread_mutex_unlock(&r->m);
    if (e->n) restate(e, r->state_text, e->n == sources);
}

/* The head and the header row into r->out. e: what rec_stop found; NULL at the start. */
static void head(rec *r, const empties *e)
{
    out(r, "# dlog 1.0.0\n# source: recorder %s%s%s%s\n", REC_VERSION, *r->source ? " (" : "", r->source, *r->source ? ")" : "");
    if (*r->subject) out(r, "# subject: %s\n", r->subject);
    if (*r->state_text) out(r, "# state: %s\n", e && e->n ? e->state : r->state_text);
    for (int i = 0; e && i < e->n; i++) out(r, "# note: %s\n", e->note[i]);
    if (r->wall_ms) {
        const int off = r->utc_offset_min, a = abs(off);
        const int64_t ms = r->wall_ms + (int64_t)off * 60000;
        const time_t s = (time_t)(ms / 1000);
        struct tm tm;
        char day[32];
        gmtime_r(&s, &tm);
        strftime(day, sizeof day, "%Y-%m-%dT%H:%M:%S", &tm);
        out(r, "# start: %s.%03d%c%02d:%02d\n", day, (int)(ms % 1000), off < 0 ? '-' : '+', a / 60, a % 60);
    }
    /* The WAV holds zeros for the time before its first sample, so its time 0 is the log's. */
    if (r->has_audio) out(r, "# audio: %s.wav\n# audio_start: 0\n", r->name);
    int any = 0;
    for (int i = 0; i < r->nch; i++)
        if (r->ch[i].rate > 0 && !(e && is_empty(e, r->ch[i].src))) out(r, "%s %s %.9g Hz", any++ ? "," : "# rates:", r->ch[i].name, r->ch[i].rate);
    out(r, "%stime [s]", any ? "\n" : "");
    for (int i = 0; i < r->nch; i++) out(r, ",%s [%s]", r->ch[i].name, r->ch[i].unit);
    out(r, "\n");
}

int rec_begin(rec *r)
{
    if (!r || r->state != REC_OPEN) return -1;
    if (r->has_audio) {
        r->id_onset = r->nch++;
        snprintf(r->ch[r->id_onset].name, sizeof r->ch[0].name, "voice_onset");
        snprintf(r->ch[r->id_onset].src, sizeof r->ch[0].src, "voice");
    }
    r->id_lost = r->nch++;
    snprintf(r->ch[r->id_lost].name, sizeof r->ch[0].name, "samples_lost");
    r->fd = open(r->log_path, O_WRONLY | O_CREAT | O_EXCL | O_APPEND | O_CLOEXEC, 0600);
    if (r->fd < 0) {
        fail(r, "The log could not be made: %s.", strerror(errno));
        return -1;
    }
    if (r->has_audio) {
        r->wfd = open(r->wav_path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (r->wfd < 0 || wav_head(r) || lseek(r->wfd, WAV_HEAD, SEEK_SET) < 0) {
            fail(r, "The audio file could not be made: %s.", strerror(errno));
            unlink(r->log_path); /* this call made it, and it is empty */
            return -1;
        }
    }
    r->t0 = r->last_sync = r->clock(r->clock_arg);
    head(r, NULL);
    r->head_bytes = r->nout;
    r->state = REC_RUNNING;
    log_write(r, r->out, r->nout);
    r->nout = 0;
    return r->state == REC_RUNNING ? 0 : -1;
}

/* ---- samples in ---- */

/* m held; t from the start */
static int push1(rec *r, int id, int64_t t, int64_t now, double v)
{
    rec_counts *c = &r->ch[id].c;
    if (t < 0) {
        c->early++;
        return -1;
    }
    if (isinf(v) || t > now - r->t0 + FUTURE_NS) {
        c->bad++, r->lost++;
        return -1;
    }
    if (t < r->last_row) {
#if REC_FAULT != 5 /* planted: a late sample dropped without a count */
        c->late++, r->lost++;
#endif
        return -1;
    }
    if (r->npend >= MAX_PENDING) {
        c->full++, r->lost++;
        return -1;
    }
    r->pend[r->npend++] = (sample){t, r->seq++, v, id};
    return 0;
}

int rec_push(rec *r, int id, int n, int64_t t_ns, const double *v)
{
    int rc = 0;
    const int user = r ? r->nch - 1 - r->has_audio : 0;
    if (!r || id < 0 || n < 1 || !v) return -1;
    pthread_mutex_lock(&r->m);
    if (r->state != REC_RUNNING || id > user - n) rc = -1;
    else {
        const int64_t now = r->clock(r->clock_arg);
        for (int i = 0; i < n; i++)
            if (!isnan(v[i]) && push1(r, id + i, t_ns - r->t0, now, v[i])) rc = -1;
    }
    pthread_mutex_unlock(&r->m);
    return rc;
}

/* ---- audio in ---- */

static void onset_push(rec *r, double score, double t_ns)
{
    double at;
    if (mk_onset_push(&r->det, score, t_ns * 1e-9, &at) != 1) return;
#if REC_FAULT == 1
    at = t_ns * 1e-9; /* planted: the moment it was noticed, not the onset */
#endif
    const int64_t t = llround(at * 1e9);
    r->markers++;
    pthread_mutex_lock(&r->m);
    push1(r, r->id_onset, t, r->clock(r->clock_arg), 1.0);
    pthread_mutex_unlock(&r->m);
}

static void frame(rec *r)
{
    int zero = 1;
    double s = 0;
    for (int i = 0; i < FRAME && zero; i++) zero = r->fbuf[i] == 0;
#if REC_FAULT == 6
    zero = 0; /* planted: digital silence taken for a quiet room */
#endif
    if (zero) r->muted++; /* no microphone behind it: the floor waits, and nothing is speech */
    else {
        /* the floor's clock counts only what was heard, so it does not creep up over a gap */
        r->heard++;
        r->level = mk_onset_dbfs(r->fbuf, FRAME);
        s = mk_onset_floor_score(&r->flo, r->level, (double)r->heard * 0.01);
    }
    onset_push(r, s, r->f_t);
    r->last_ft = r->f_t, r->have_ft = 1;
}

int rec_audio(rec *r, int64_t t_ns, int64_t tol, const int16_t *pcm, int n)
{
    if (!r || !r->has_audio || !pcm || n <= 0) return -1;
    if (tol <= 0) tol = REC_AUDIO_TOL_NS;
    pthread_mutex_lock(&r->audio);
    pthread_mutex_lock(&r->m);
    const int running = r->state == REC_RUNNING;
    const int64_t now = r->clock(r->clock_arg) - r->t0;
    pthread_mutex_unlock(&r->m);
    int rc = -1;
    if (!running) goto done;
    double t = (double)(t_ns - r->t0);
    if (t < 0) { /* it began before the recording */
        const double cut = ceil(-t / NS_PER_SAMPLE);
        if (cut >= n) {
            r->abad++;
            goto done;
        }
        pcm += (int)cut, n -= (int)cut, t += cut * NS_PER_SAMPLE;
    }
    if (t + n * NS_PER_SAMPLE > (double)(now + FUTURE_NS)) {
        r->abad++;
        goto done;
    }
    int gap = 0;
    if (r->a_have) {
        const double e = t - r->a_next;
#if REC_FAULT == 2
        (void)tol, (void)e; /* planted: the samples are the clock */
#else
        if (e > (double)tol) { /* samples went missing: start again at this buffer's own time */
            gap = 1;
            r->gaps++, r->gap_ns += e;
            r->a_next = t, r->nf = 0;
#if REC_FAULT != 10 /* planted: the onset rule not told of the gap */
            if (r->have_ft && e > QUIET_GAP_NS) {
                onset_push(r, 0, r->last_ft + FRAME_NS);
                onset_push(r, 0, t - FRAME_NS);
            }
#endif
        } else { /* jitter and the sampling crystal's error: follow slowly, at most 1 ms a buffer */
            r->a_next += fmax(-1e6, fmin(1e6, 0.1 * e));
        }
#endif
    } else r->a_next = t, r->a_have = 1;

    const double start = r->a_next;
    for (int i = 0; i < n; i++) {
        if (!r->nf) r->f_t = start + i * NS_PER_SAMPLE;
        r->fbuf[r->nf++] = pcm[i] / 32768.0;
        if (r->nf == FRAME) frame(r), r->nf = 0;
    }
    r->a_next = start + n * NS_PER_SAMPLE;
    r->received += (uint64_t)n;

    const int64_t off = llround(start / NS_PER_SAMPLE) - (int64_t)r->wav_samples;
#if REC_FAULT != 7 /* planted: the WAV closes up over a gap */
    if (off > 0 && (gap || off > SPLICE || !r->wav_samples)) {
        if (wav_zeros(r, (uint64_t)off)) goto done;
    } else if (off < -SPLICE) {
        const int skip = -off < n ? (int)-off : n;
        pcm += skip, n -= skip;
    }
#else
    (void)off, (void)gap;
#endif
    rc = wav_put(r, pcm, (size_t)n);
done:
    pthread_mutex_unlock(&r->audio);
    return rc;
}

int64_t rec_audio_first_ns(int64_t pos, int n, int64_t read_ns, int64_t ts_frame, int64_t ts_ns, int64_t *tol)
{
    if (ts_ns > 0) {
        const int64_t first = ts_ns + llround((double)(pos - ts_frame) * NS_PER_SAMPLE);
        const int64_t age = read_ns - (first + llround(n * NS_PER_SAMPLE));
        if (age > -20000000 && age < 2000000000) {
            *tol = REC_AUDIO_TOL_NS;
            return first;
        }
    }
    *tol = 100000000; /* a read's return is late by how the thread was scheduled */
    return read_ns - llround(n * NS_PER_SAMPLE);
}

/* ---- rows out ---- */

static int by_time(const void *a, const void *b)
{
    const sample *x = a, *y = b;
    if (x->t != y->t) return x->t < y->t ? -1 : 1;
    return x->seq < y->seq ? -1 : x->seq > y->seq;
}

static void row(rec *r, int64_t t, const double *cell)
{
    if (r->cap_out - r->nout < 64 + REC_MAX_CHANNELS * 32) log_write(r, r->out, r->nout), r->nout = 0;
    /* microseconds, cut and not rounded, so order is kept */
    out(r, "%" PRId64 ".%06" PRId64, t / 1000000000, t % 1000000000 / 1000);
    for (int i = 0; i < r->nch; i++) {
        if (isnan(cell[i])) out(r, ",");
        else out(r, (double)(float)cell[i] == cell[i] ? ",%.9g" : ",%.12g", cell[i]);
    }
    out(r, "\n");
}

/* io held */
static int flush_rows(rec *r, int all)
{
    double cell[REC_MAX_CHANNELS];
    size_t n = 0, keep = 0;
    uint64_t lost = 0, rows = 0;
    pthread_mutex_lock(&r->m);
    const int64_t now = r->clock(r->clock_arg), horizon = all ? INT64_MAX : now - r->t0 - REC_WINDOW_NS;
    for (size_t i = 0; i < r->npend; i++) {
#if REC_FAULT == 3
        r->due[n++] = r->pend[i]; /* planted: rows written as they come */
#else
        if (r->pend[i].t <= horizon) {
            r->due[n++] = r->pend[i];
            if (r->pend[i].t > r->last_row) r->last_row = r->pend[i].t;
        } else r->pend[keep++] = r->pend[i];
#endif
    }
    r->npend = keep;
    if (r->lost != r->lost_shown) lost = r->lost_shown = r->lost;
    const int64_t last = r->last_row < 0 ? 0 : r->last_row;
    pthread_mutex_unlock(&r->m);
#if REC_FAULT != 3
    qsort(r->due, n, sizeof *r->due, by_time);
#endif
    uint64_t wrote[REC_MAX_CHANNELS] = {};
    for (size_t i = 0; i < n;) {
        const int64_t t = r->due[i].t;
        for (int k = 0; k < r->nch; k++) cell[k] = (double)NAN;
        /* one row per moment; a channel sampled twice at the same ns gets a second row */
        for (; i < n && r->due[i].t == t && isnan(cell[r->due[i].id]); i++) {
            cell[r->due[i].id] = r->due[i].v;
            wrote[r->due[i].id]++;
        }
        row(r, t, cell), rows++;
    }
    if (lost) {
        for (int k = 0; k < r->nch; k++) cell[k] = (double)NAN;
        cell[r->id_lost] = (double)lost;
        wrote[r->id_lost]++;
        row(r, last, cell), rows++;
    }
#if REC_FAULT == 8
    if (!all && r->nout < r->cap_out / 2) return 0; /* planted: rows kept in memory until there are many */
#endif
    log_write(r, r->out, r->nout);
    r->nout = 0;
    pthread_mutex_lock(&r->m);
    if (!r->log_dead) {
        r->rows += rows;
        for (int k = 0; k < r->nch; k++) r->ch[k].c.written += wrote[k];
    }
    const int bad = r->state == REC_FAILED;
    pthread_mutex_unlock(&r->m);
    if (!bad && now - r->last_sync >= SYNC_NS) {
        r->last_sync = now;
        if (fdatasync(r->fd)) {
            fail(r, "The log could not be saved: %s.", strerror(errno));
            return -1;
        }
    }
    return bad ? -1 : 0;
}

static void wav_update(rec *r)
{
    pthread_mutex_lock(&r->audio);
#if REC_FAULT != 11 /* planted: the WAV's length written only at the end */
    if (!r->wav_dead && wav_head(r)) {
        r->wav_dead = 1;
        fail(r, "The audio file could not be written: %s.", strerror(errno));
    }
#endif
    pthread_mutex_unlock(&r->audio);
}

int rec_poll(rec *r)
{
    if (!r) return -1;
    pthread_mutex_lock(&r->io);
    int rc = -1;
    pthread_mutex_lock(&r->m);
    const int running = r->state == REC_RUNNING;
    pthread_mutex_unlock(&r->m);
    if (running) {
        if (r->wfd >= 0) wav_update(r);
        rc = flush_rows(r, 0);
    }
    pthread_mutex_unlock(&r->io);
    return rc;
}

static void close_file(rec *r, int *fd, int dead, const char *what)
{
    if (*fd < 0) return;
    if (fsync(*fd) && !dead) fail(r, "The %s could not be saved: %s.", what, strerror(errno));
    if (close(*fd) && !dead) fail(r, "The %s could not be closed: %s.", what, strerror(errno));
    *fd = -1;
}

/* io held, the log closed. A source that put nothing in the file must not stand in the head as recorded: the head is
   written again with a note for each such source, the state without it and no rate for its channels, and the rows copied
   behind it; the new file takes the old one's place in one rename. A recording killed before this keeps its first head. */
static void restate_log(rec *r)
{
    empties *e = malloc(sizeof *e);
    char *buf = malloc(1 << 16), tmp[sizeof r->log_path + 8];
    if (!e || !buf) {
        free(e), free(buf);
        fail(r, "Out of memory for the log's head.");
        return;
    }
    find_empties(r, e);
    int in = -1, o = -1, ok = 0;
    snprintf(tmp, sizeof tmp, "%s.new", r->log_path);
    if (!e->n) {
        ok = 1;
        goto done;
    }
    r->nout = 0;
    head(r, e);
    size_t done;
    in = open(r->log_path, O_RDONLY | O_CLOEXEC);
    o = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (in < 0 || o < 0 || lseek(in, (off_t)r->head_bytes, SEEK_SET) < 0 || write_all(o, r->out, r->nout, &done)) goto done;
    for (;;) {
        const ssize_t k = read(in, buf, 1 << 16);
        if (k < 0 && errno == EINTR) continue;
        if (k < 0) goto done;
        if (!k) break;
        if (write_all(o, buf, (size_t)k, &done)) goto done;
    }
    if (fsync(o)) goto done;
    const int c = close(o);
    o = -1;
    if (c || rename(tmp, r->log_path)) goto done;
    ok = 1;
done:;
    const int err = errno;
    r->nout = 0;
    if (in >= 0) close(in);
    if (o >= 0) close(o);
    if (!ok) {
        unlink(tmp);
        fail(r, "The log's head could not be written again to say which sources sent nothing: %s.", strerror(err));
    }
    free(e), free(buf);
}

int rec_stop(rec *r)
{
    if (!r) return -1;
    pthread_mutex_lock(&r->io);
    if (r->fd >= 0) {
        pthread_mutex_lock(&r->m);
        const int was = r->state;
        if (was == REC_RUNNING) r->state = REC_STOPPED, r->t_stop = r->clock(r->clock_arg);
        pthread_mutex_unlock(&r->m);
        pthread_mutex_lock(&r->audio); /* a rec_audio in progress ends first */
        if (r->wfd >= 0 && !r->wav_dead && wav_head(r)) {
            r->wav_dead = 1;
            fail(r, "The audio file could not be written: %s.", strerror(errno));
        }
        close_file(r, &r->wfd, r->wav_dead, "audio file");
        pthread_mutex_unlock(&r->audio);
        flush_rows(r, 1);
        pthread_mutex_lock(&r->m);
        const int good = r->state == REC_STOPPED;
        pthread_mutex_unlock(&r->m);
        if (good) log_write(r, "# end\n", 6); /* only a recording that ended as asked says so */
        close_file(r, &r->fd, r->log_dead, "log");
        if (!r->log_dead) restate_log(r);
        char *text = malloc(1 << 15);
        if (text) {
            const size_t n = rec_report(r, text, 1 << 15);
            size_t done;
            const int fd = open(r->rep_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
            if (fd < 0 || write_all(fd, text, n, &done)) fail(r, "The report could not be written: %s.", strerror(errno));
            if (fd >= 0 && close(fd)) fail(r, "The report could not be closed: %s.", strerror(errno));
            free(text);
        }
    }
    const int rc = r->state == REC_STOPPED ? 0 : -1;
    pthread_mutex_unlock(&r->io);
    return rc;
}

void rec_free(rec *r)
{
    if (!r) return;
    if (r->fd >= 0) close(r->fd);
    if (r->wfd >= 0) close(r->wfd);
    pthread_mutex_destroy(&r->m), pthread_mutex_destroy(&r->io), pthread_mutex_destroy(&r->audio);
    free(r->pend), free(r->due), free(r->out), free(r);
}

/* ---- what it says ---- */

void rec_get_status(rec *r, rec_status *s)
{
    *s = (rec_status){};
    pthread_mutex_lock(&r->audio);
    s->markers = r->markers, s->audio_gaps = r->gaps, s->audio_bad = r->abad;
    s->audio_gap_s = r->gap_ns * 1e-9, s->audio_s = (double)r->received / REC_AUDIO_HZ;
    s->audio_muted_s = (double)r->muted * 0.01;
    s->level = r->level, s->floor = r->flo.floor;
    pthread_mutex_lock(&r->m);
    s->state = r->state;
    memcpy(s->reason, r->reason, sizeof s->reason);
    const int64_t end = r->t_stop ? r->t_stop : r->clock(r->clock_arg);
    s->elapsed = r->t0 ? (double)(end - r->t0) * 1e-9 : 0;
    s->rows = r->rows, s->lost = r->lost;
    pthread_mutex_unlock(&r->m);
    pthread_mutex_unlock(&r->audio);
}

int rec_get_counts(rec *r, int id, rec_counts *c)
{
    if (!r || id < 0 || id >= r->nch) return -1;
    pthread_mutex_lock(&r->m);
    *c = r->ch[id].c;
    pthread_mutex_unlock(&r->m);
    return 0;
}

size_t rec_report(rec *r, char *buf, size_t size)
{
    static const char *const names[] = {"ready", "recording", "stopped", "failed"};
    rec_status s;
    rec_get_status(r, &s);
    size_t n = 0;
#define ADD(...) do { const int k = snprintf(buf + n, size - n, __VA_ARGS__); \
                      if (k > 0) n += (size_t)k < size - n ? (size_t)k : size - n - 1; } while (0)
    ADD("state\t%s\n", names[s.state]);
    if (*s.reason) ADD("reason\t%s\n", s.reason);
    ADD("elapsed_s\t%.3f\nrows\t%" PRIu64 "\nlost\t%" PRIu64 "\n", s.elapsed, s.rows, s.lost);
    if (r->has_audio) {
        ADD("markers\t%" PRIu64 "\naudio_s\t%.3f\naudio_gaps\t%" PRIu64 "\naudio_gap_s\t%.3f\naudio_muted_s\t%.2f\n"
            "audio_bad_buffers\t%" PRIu64 "\n", s.markers, s.audio_s, s.audio_gaps, s.audio_gap_s, s.audio_muted_s, s.audio_bad);
        if (isfinite(s.level)) ADD("level_dbfs\t%.1f\nfloor_dbfs\t%.1f\n", s.level, s.floor);
    }
    if (s.state == REC_STOPPED || s.state == REC_FAILED) {
        empties *e = malloc(sizeof *e);
        if (e) {
            find_empties(r, e);
            for (int i = 0; i < e->n; i++) ADD("note\t%s\n", e->note[i]);
            free(e);
        }
    }
    ADD("channel\tname\tunit\trate_hz\twritten\tearly\tlate\tbad\tfull\n");
    for (int i = 0; i < r->nch; i++) {
        rec_counts c;
        rec_get_counts(r, i, &c);
        ADD("channel\t%s\t%s\t%.9g\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\n", r->ch[i].name,
            r->ch[i].unit, r->ch[i].rate, c.written, c.early, c.late, c.bad, c.full);
    }
#undef ADD
    return n;
}
