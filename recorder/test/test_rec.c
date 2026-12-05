/* Host tests of the real recorder.c on synthetic signals. `test_rec DIR TEST...`: one PASS or FAIL line a test; exit 1 on
   any FAIL. Every signal here is SYNTHETIC; a fake clock runs the long sessions in a moment. */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "mk_rng.h"
#include "recorder.h"

static const char *dir;
static char why[512];
#define NEED(c, ...) do { if (!(c)) { snprintf(why, sizeof why, __VA_ARGS__); return 0; } } while (0)

/* ---- a strict dlog reader, written apart from the recorder ---- */
typedef struct { int ncol, rows, end; char name[80][80]; double *v; char head[4096]; size_t size; } dlog;

static void *held[64]; /* freed at the end, so the leak check speaks of the recorder only */
static int nheld;
static void *hold(void *p)
{
    if (nheld < 64) held[nheld++] = p;
    return p;
}

static char *slurp(const char *name, const char *ext, size_t *n)
{
    char p[1200];
    snprintf(p, sizeof p, "%s/%s%s", dir, name, ext);
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *n = (size_t)ftell(f);
    rewind(f);
    char *b = hold(malloc(*n + 1));
    if (fread(b, 1, *n, f) != *n) abort();
    b[*n] = 0;
    fclose(f);
    return b;
}

static int read_dlog(const char *name, dlog *d)
{
    size_t n;
    *d = (dlog){};
    char *b = slurp(name, ".dlog.csv", &n);
    NEED(b, "no log file");
    d->size = n;
    NEED(n && b[n - 1] == '\n', "the log ends inside a line");
    NEED(!strncmp(b, "# dlog 1.0.0\n", 13), "no dlog head");
    char *p = b;
    while (*p == '#') {
        char *e = strchr(p, '\n');
        strncat(d->head, p, (size_t)(e - p + 1));
        p = e + 1;
    }
    char *e = strchr(p, '\n');
    NEED(e, "no header row");
    *e = 0;
    for (char *s = p, *c; s; s = c ? c + 1 : NULL) {
        c = strchr(s, ',');
        if (c) *c = 0;
        snprintf(d->name[d->ncol++], 80, "%s", s);
    }
    NEED(!strcmp(d->name[0], "time [s]"), "first column is %s", d->name[0]);
    int cap = 1024;
    d->v = malloc(sizeof *d->v * (size_t)(cap * d->ncol));
    double last = 0;
    for (p = e + 1; *p; p = e + 1) {
        e = strchr(p, '\n');
        *e = 0;
        NEED(!d->end, "lines after # end");
        if (!strcmp(p, "# end")) { d->end = 1; continue; }
        if (d->rows == cap) cap *= 2, d->v = realloc(d->v, sizeof *d->v * (size_t)(cap * d->ncol));
        double *row = d->v + d->rows * d->ncol;
        int k = 0;
        for (char *s = p, *c; s; s = c ? c + 1 : NULL, k++) {
            c = strchr(s, ',');
            if (c) *c = 0;
            NEED(k < d->ncol, "row %d has too many cells", d->rows + 1);
            char *q = s;
            row[k] = *s ? strtod(s, &q) : (double)NAN;
            NEED(!*q && !isinf(row[k]) && strspn(s, "0123456789.e+-") == strlen(s), "row %d cell %d is '%s'", d->rows + 1, k, s);
        }
        NEED(k == d->ncol, "row %d has %d cells of %d", d->rows + 1, k, d->ncol);
        NEED(row[0] >= last, "row %d: time goes back from %.6f to %.6f", d->rows + 1, last, row[0]);
        last = row[0];
        d->rows++;
    }
    hold(d->v);
    return 1;
}
static int col(const dlog *d, const char *n) { for (int i = 0; i < d->ncol; i++) if (!strcmp(d->name[i], n)) return i; return -1; }
static double at(const dlog *d, int row, int c) { return d->v[row * d->ncol + c]; }
static int marks(const dlog *d, double *t, int max)
{
    const int c = col(d, "voice_onset []");
    int n = 0;
    for (int i = 0; c >= 0 && i < d->rows; i++)
        if (!isnan(at(d, i, c))) { if (n < max) t[n] = at(d, i, c) == 1 ? at(d, i, 0) : -1; n++; }
    return n;
}
static int count(const dlog *d, const char *name)
{
    int n = 0, c = col(d, name);
    for (int i = 0; c >= 0 && i < d->rows; i++) n += !isnan(at(d, i, c));
    return n;
}

/* ---- the simulated phone ---- */
static int64_t T0 = 5000000000000LL, now_ns;
static int64_t fake(void *) { return now_ns; }

typedef struct { double t, len, amp; } talk; /* speech from t s */
typedef struct {
    double seconds;
    const talk *say; int nsay;
    double back;         /* background noise, rms of full scale */
    double zero_until;   /* digital silence from the start */
    double drop0, drop1; /* buffers in this stretch never arrive */
    int audio, accel, gps;
    double die;          /* SIGKILL at this time */
} scene;

/* speech-like: a 140 Hz voice with harmonics and breath noise, 5 syllables a second, a 0.3 s pause every 1.5 s */
static double voice(const scene *s, double t, mk_rng *g)
{
    if (t < s->zero_until) return 0;
    double y = s->back * mk_rng_gauss(g);
    for (int i = 0; i < s->nsay; i++) {
        const double u = t - s->say[i].t;
        if (u < 0 || u >= s->say[i].len || fmod(u, 1.5) > 1.2) continue;
        const double ph = fmod(u, 0.2), env = fmin(1, fmin(ph, 0.2 - ph) / 0.02) * (0.4 + 0.6 * (fmod(u, 0.4) < 0.2));
        double h = 0;
        for (int k = 1; k <= 8; k++) h += sin(2 * M_PI * 140 * k * u) / k;
        y += s->say[i].amp * env * (h + 0.3 * mk_rng_gauss(g));
    }
    return y;
}

static rec *begin(const char *name, int audio, int64_t (*clk)(void *))
{
    char e[256];
    rec_config c = {.dir = dir, .name = name, .subject = "synthetic test", .source = "test_rec", .state = "SIMULATED",
                    .wall_ms = 1796223600123, .utc_offset_min = -300, .audio = audio, .clock = clk};
    rec *r = rec_open(&c, e, sizeof e);
    if (!r) fprintf(stderr, "%s\n", e), exit(2);
    return r;
}

static rec *run(const char *name, const scene *s, rec_status *st)
{
    mk_rng g, j;
    mk_rng_seed(&g, 1202, 1), mk_rng_seed(&j, 1202, 2); /* fixed seeds */
    now_ns = T0;
    rec *r = begin(name, s->audio, fake);
    const int acc = s->accel ? rec_channel(r, "acceleration_x", "m/s^2", 200) : -1;
    if (s->accel) rec_channel(r, "acceleration_y", "m/s^2", 200), rec_channel(r, "acceleration_z", "m/s^2", 200);
    const int gps = s->gps ? rec_channel(r, "latitude", "deg", 1) : -1;
    if (s->gps) rec_channel(r, "longitude", "deg", 1), rec_channel(r, "speed", "m/s", 1);
    if (rec_begin(r)) fprintf(stderr, "begin failed\n"), exit(2);
    const double step = 320.0 / 16000 * (1 + 80e-6); /* the crystal is 80 ppm slow */
    int64_t buf = 0, fix = 0, ev = 0;
    for (int64_t ms = 1; ms <= (int64_t)(s->seconds * 1000); ms++) {
        now_ns = T0 + ms * 1000000;
        const double t = (double)ms * 1e-3;
        if (s->accel)
            for (; (double)ev * 0.005 + 0.004 <= t; ev++) {
                const double q = (double)ev * 0.005;
                rec_push(r, acc, 3, T0 + ev * 5000000, (double[]){(float)(3 * sin(q)), (float)(2 * cos(q)), 9.80665f});
            }
        if (s->gps)
            for (; (double)fix + 0.4 <= t; fix++) /* each fix comes 0.4 s after its moment */
                rec_push(r, gps, 3, T0 + fix * 1000000000, (double[]){40 + (double)fix * 1e-4, -80.123456789, 10});
        if (s->audio)
            for (; ((double)buf + 1) * step + 0.06 <= t; buf++) {
                const double b = (double)buf * step;
                int16_t pcm[320];
                for (int i = 0; i < 320; i++) {
                    const double y = 32767 * voice(s, b + i * step / 320, &g);
                    pcm[i] = (int16_t)lrint(fmax(-32767, fmin(32767, y)));
                }
                if (b >= s->drop0 && b < s->drop1) continue;
                rec_audio(r, T0 + llround((b + 1e-3 * (mk_rng_u01(&j) - 0.5)) * 1e9), 0, pcm, 320);
            }
        if (ms % REC_POLL_MS == 0 && rec_poll(r) && st) break;
        if (s->die > 0 && t >= s->die) kill(getpid(), SIGKILL);
    }
    rec_stop(r);
    if (st) rec_get_status(r, st);
    return r;
}

/* ---- tests ---- */
static int t_example(void)
{
    const talk say[] = {{2, 5, 0.1}, {37, 1, 0.1}};
    rec_status st;
    dlog d;
    rec *r = run("example", &(scene){.seconds = 400, .say = say, .nsay = 2, .back = 1e-3, .audio = 1, .accel = 1, .gps = 1}, &st);
    rec_free(r);
    NEED(st.state == REC_STOPPED && st.lost == 0, "state %d lost %llu: %s", st.state, (unsigned long long)st.lost, st.reason);
    if (!read_dlog("example", &d)) return 0;
    double m[8];
    const int n = marks(&d, m, 8);
    NEED(n == 2, "%d markers, not 2", n);
    NEED(fabs(m[0] - 2) < 0.03 && fabs(m[1] - 37) < 0.03, "markers at %.3f and %.3f s, not 2 and 37", m[0], m[1]);
    /* each marker's row lies between the accelerometer rows of that moment */
    const int c = col(&d, "voice_onset []"), a = col(&d, "acceleration_x [m/s^2]");
    for (int i = 1; i < d.rows - 1; i++)
        if (!isnan(at(&d, i, c))) {
            int b = i, e = i;
            while (isnan(at(&d, b, a))) b--;
            while (isnan(at(&d, e, a))) e++;
            NEED(at(&d, e, 0) - at(&d, b, 0) < 0.0051, "marker row %d is not among its own accelerometer rows", i);
        }
    const int na = count(&d, "acceleration_z [m/s^2]"), ng = count(&d, "latitude [deg]");
    NEED(na == 80000 && ng == 400, "%d accelerometer and %d location samples, not 80000 and 400", na, ng);
    NEED(d.end, "no # end");
    NEED(strstr(d.head, "# start: 2026-12-02T10:00:00.123-05:00\n"), "start line: %.300s", d.head);
    NEED(strstr(d.head, "# audio: example.wav\n# audio_start: 0\n"), "audio lines: %.300s", d.head);
    NEED(fabs(at(&d, 0, col(&d, "longitude [deg]")) + 80.123456789) < 1e-9, "longitude lost digits");
    size_t w;
    char *b = slurp("example", ".wav", &w);
    NEED(b && fabs((double)(w - 44) / 32000 - 399.93) < 0.03, "WAV lasts %.3f s", (double)(w - 44) / 32000);
    return 1;
}

static double wav_first_loud(const char *name, double from)
{
    size_t n;
    char *b = slurp(name, ".wav", &n);
    if (!b) return -1;
    size_t i = (size_t)(from * 16000);
    for (int16_t s = 0; i < (n - 44) / 2; i++) {
        memcpy(&s, b + 44 + 2 * i, 2);
        if (abs(s) >= 600) break;
    }
    return (double)i / 16000;
}

static int t_gap(void) /* half a second of audio lost; the marker after it stays put */
{
    const talk say[] = {{2, 1, 0.1}, {15, 1, 0.1}};
    rec_status st;
    dlog d;
    double m[8] = {};
    rec_free(run("gap", &(scene){.seconds = 20, .say = say, .nsay = 2, .back = 1e-3, .audio = 1, .drop0 = 10, .drop1 = 10.5}, &st));
    if (!read_dlog("gap", &d)) return 0;
    const int n = marks(&d, m, 8);
    NEED(n == 2 && fabs(m[0] - 2) < 0.03 && fabs(m[1] - 15) < 0.03, "%d markers, at %.3f and %.3f s, not 2 and 15", n, m[0], m[1]);
    NEED(st.audio_gaps == 1 && fabs(st.audio_gap_s - 0.5) < 0.03, "%llu gaps, %.3f s", (unsigned long long)st.audio_gaps, st.audio_gap_s);
    return 1;
}
static int t_wavgap(void) /* the WAV keeps its place over the same gap */
{
    const talk say[] = {{15, 1, 0.1}};
    rec_status st;
    rec_free(run("wavgap", &(scene){.seconds = 20, .say = say, .nsay = 1, .back = 1e-3, .audio = 1, .drop0 = 10, .drop1 = 10.5}, &st));
    const double t = wav_first_loud("wavgap", 5);
    NEED(fabs(t - 15) < 0.03, "speech of 15 s is at %.3f s in the WAV", t);
    return 1;
}

static int t_gapclick(void) /* 2 s missing, then one 10 ms click: no marker */
{
    now_ns = T0;
    rec *r = begin("gapclick", 1, fake);
    rec_begin(r);
    mk_rng g;
    mk_rng_seed(&g, 7, 1);
    for (int k = 0; k < 500; k++) {
        int16_t p[160];
        if (k >= 100 && k < 300) continue;
        for (int i = 0; i < 160; i++) p[i] = (int16_t)(33 * mk_rng_gauss(&g) + (k == 300 ? 8000 * sin(i * 0.5) : 0));
        now_ns = T0 + (k + 2) * 10000000LL;
        rec_audio(r, T0 + k * 10000000LL, 0, p, 160);
    }
    rec_stop(r);
    rec_status st;
    rec_get_status(r, &st);
    rec_free(r);
    dlog d;
    if (!read_dlog("gapclick", &d)) return 0;
    const int n = marks(&d, NULL, 0);
    NEED(n == 0 && st.markers == 0 && st.audio_gaps == 1, "%d markers for a click, %d gaps", n, (int)st.audio_gaps);
    return 1;
}

static int t_silence(void) /* digital zero for 5 s, then a quiet room, then speech */
{
    const talk say[] = {{12, 1, 0.1}};
    rec_status st;
    dlog d;
    double m[8] = {};
    rec_free(run("silence", &(scene){.seconds = 16, .say = say, .nsay = 1, .back = 1e-3, .audio = 1, .zero_until = 5}, &st));
    if (!read_dlog("silence", &d)) return 0;
    const int n = marks(&d, m, 8);
    NEED(n == 1 && fabs(m[0] - 12) < 0.03, "%d markers, the first at %.3f s, not one at 12", n, m[0]);
    NEED(fabs(st.audio_muted_s - 5) < 0.05, "muted %.2f s, not 5", st.audio_muted_s);
    return 1;
}

static int t_late(void)
{
    now_ns = T0;
    rec *r = begin("late", 0, fake);
    const int a = rec_channel(r, "a", "m", 100), b = rec_channel(r, "b", "m", 0);
    rec_begin(r);
    rec_push(r, a, 1, T0 - 1, &(double){1}); /* before the start */
    for (int k = 0; k < 500; k++) {
        now_ns = T0 + k * 10000000LL;
        rec_push(r, a, 1, now_ns, &(double){k});
        if (k == 300) {
            rec_push(r, b, 1, now_ns - 950000000, &(double){1});  /* inside the window */
            rec_push(r, b, 1, now_ns - 1500000000, &(double){2}); /* beyond it */
            rec_push(r, b, 1, now_ns - 1600000000, &(double){3});
            rec_push(r, b, 1, now_ns, &(double){(double)INFINITY});
            rec_push(r, b, 1, now_ns + 3600000000000LL, &(double){4}); /* some other clock */
        }
        if (k % 10 == 0) rec_poll(r);
    }
    rec_counts c, ca;
    rec_status st;
    const int rc = rec_stop(r);
    rec_get_counts(r, b, &c), rec_get_counts(r, a, &ca), rec_get_status(r, &st);
    rec_free(r);
    dlog d;
    if (!read_dlog("late", &d)) return 0;
    NEED(rc == 0 && c.written == 1 && c.late == 2 && c.bad == 2 && ca.early == 1 && ca.written == 500 && st.lost == 4,
         "written %d late %d bad %d early %d a %d lost %d", (int)c.written, (int)c.late, (int)c.bad, (int)ca.early, (int)ca.written, (int)st.lost);
    const int k = col(&d, "samples_lost []");
    double last = 0;
    for (int i = 0; i < d.rows; i++) if (!isnan(at(&d, i, k))) last = at(&d, i, k);
    NEED(last == 4 && count(&d, "b [m]") == 1, "the log says %g lost", last);
    size_t n;
    char *t = slurp("late", ".rec.tsv", &n);
    NEED(t && strstr(t, "channel\tb\tm\t0\t1\t0\t2\t2\t0\n") && strstr(t, "lost\t4\n"), "the report says otherwise: %.300s", t ? t : "nothing");
    return 1;
}

/* Four sensor threads, an audio thread and the writer on the real clock; stamps up to 0.4 s old, in no order. */
static rec *R;
static int64_t threads_t0;
static atomic_int stop_poll;
static int64_t mono(void *)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000LL + t.tv_nsec;
}
static void nap(int64_t ns) { nanosleep(&(struct timespec){0, ns}, NULL); }
static void *pusher(void *p)
{
    const int id = (int)(intptr_t)p;
    mk_rng g;
    mk_rng_seed(&g, 99, (uint64_t)id);
    for (int k = 0; k < 1000; k++) {
        const int64_t t = mono(NULL) - (int64_t)(mk_rng_u01(&g) * 4e8);
        rec_push(R, id, 1, t < threads_t0 ? threads_t0 : t, &(double){k});
        nap(1500000);
    }
    return NULL;
}
static void *talker(void *)
{
    const int16_t p[320] = {1};
    for (int k = 0; k < 75; k++) { nap(20000000); rec_audio(R, mono(NULL) - 20000000, 100000000, p, 320); }
    return NULL;
}
static void *poller(void *)
{
    while (!atomic_load(&stop_poll)) {
        rec_status st;
        char text[4096];
        rec_poll(R), rec_get_status(R, &st), rec_report(R, text, sizeof text);
        nap(20000000);
    }
    return NULL;
}
static int t_threads(void)
{
    R = begin("threads", 1, mono);
    for (int i = 0; i < 4; i++) rec_channel(R, (char[]){(char)('a' + i), 0}, "", 500);
    rec_begin(R);
    threads_t0 = mono(NULL);
    pthread_t h[6];
    for (int i = 0; i < 4; i++) pthread_create(&h[i], NULL, pusher, (void *)(intptr_t)i);
    pthread_create(&h[4], NULL, talker, NULL);
    pthread_create(&h[5], NULL, poller, NULL);
    for (int i = 0; i < 5; i++) pthread_join(h[i], NULL);
    atomic_store(&stop_poll, 1);
    pthread_join(h[5], NULL);
    const int rc = rec_stop(R);
    rec_status st;
    rec_get_status(R, &st);
    rec_free(R);
    dlog d;
    if (!read_dlog("threads", &d)) return 0;
    int n = 0;
    for (int i = 0; i < 4; i++) n += count(&d, (char[]){(char)('a' + i), ' ', '[', ']', 0});
    NEED(rc == 0 && n == 4000 && st.lost == 0, "%d of 4000 samples, %d lost: %s", n, (int)st.lost, st.reason);
    return 1;
}

static int t_kill(void) /* SIGKILL at 10 s: what is on the disk reads, and ends under 1.2 s before */
{
    const talk say[] = {{2, 1, 0.1}};
    const pid_t p = fork();
    if (!p) {
        run("kill", &(scene){.seconds = 20, .say = say, .nsay = 1, .back = 1e-3, .audio = 1, .accel = 1, .die = 10}, NULL);
        _exit(0);
    }
    int s;
    waitpid(p, &s, 0);
    NEED(WIFSIGNALED(s) && WTERMSIG(s) == SIGKILL, "the recording was not killed");
    dlog d;
    if (!read_dlog("kill", &d)) return 0;
    NEED(d.rows && at(&d, d.rows - 1, 0) > 8.8, "the log ends at %.2f s of 10", d.rows ? at(&d, d.rows - 1, 0) : 0);
    NEED(!d.end, "a killed recording says it ended");
    return 1;
}
static int t_killwav(void)
{
    const pid_t p = fork();
    if (!p) {
        run("killwav", &(scene){.seconds = 20, .back = 1e-3, .audio = 1, .die = 10}, NULL);
        _exit(0);
    }
    waitpid(p, &(int){0}, 0);
    size_t n;
    unsigned char *b = (unsigned char *)slurp("killwav", ".wav", &n);
    NEED(b && n > 44, "no WAV");
    const uint32_t len = b[40] | (uint32_t)b[41] << 8 | (uint32_t)b[42] << 16 | (uint32_t)b[43] << 24;
    NEED(len <= n - 44 && len > 32000 * 8.8, "the WAV's head says %u bytes of %zu", len, n - 44);
    return 1;
}

/* A file that may not grow past `limit`, or with limit 0 a disk that is really full (check.sh mounts a small one). */
static int full(const char *name, int audio, long limit, const char *want)
{
    const talk say[] = {{2, 1, 0.1}};
    int fd[2];
    if (pipe(fd)) abort();
    fflush(stdout);
    const pid_t p = fork();
    if (!p) {
        signal(SIGXFSZ, SIG_IGN);
        if (limit) setrlimit(RLIMIT_FSIZE, &(struct rlimit){(rlim_t)limit, (rlim_t)limit});
        rec_status st;
        rec *r = run(name, &(scene){.seconds = 60, .say = say, .nsay = 1, .back = 1e-3, .audio = audio, .accel = 1}, &st);
        rec_push(r, 0, 1, now_ns, &(double){1}); /* refused, not a crash */
        if (write(fd[1], &st, sizeof st) != sizeof st) abort();
        _exit(0);
    }
    close(fd[1]);
    rec_status st = {};
    const ssize_t k = read(fd[0], &st, sizeof st);
    close(fd[0]);
    int s;
    waitpid(p, &s, 0);
    NEED(k == sizeof st && WIFEXITED(s), "the recorder died");
    NEED(st.state == REC_FAILED && strstr(st.reason, want), "state %d, reason '%s'", st.state, st.reason);
    NEED(st.elapsed < 59, "it went on for %.1f s", st.elapsed);
    dlog d;
    if (!read_dlog(name, &d)) return 0;
    NEED(d.rows > 100 && !d.end, "%d rows, end %d", d.rows, d.end);
    return 1;
}
static int t_fulllog(void) { return full("fulllog", 0, 100003, "log could not be written: File too large"); }
static int t_fullwav(void)
{
    if (!full("fullwav", 1, 300001, "audio file could not be written: File too large")) return 0;
    size_t n;
    unsigned char *b = (unsigned char *)slurp("fullwav", ".wav", &n);
    const uint32_t len = b[40] | (uint32_t)b[41] << 8 | (uint32_t)b[42] << 16;
    NEED(len == n - 44, "the WAV's head says %u of %zu bytes", len, n - 44);
    return 1;
}
static int t_enospc(void) { return full("enospc", 0, 0, "No space left on device"); }

static int t_refuse(void)
{
    char e[256];
    now_ns = T0;
    rec *r = begin("refuse", 0, fake);
    NEED(rec_channel(r, "Bad Name", "m", 1) < 0 && rec_channel(r, "x", "m,s", 1) < 0 && rec_channel(r, "voice_onset", "", 0) < 0 &&
         rec_channel(r, "x", "m", (double)NAN) < 0, "a bad channel taken");
    NEED(rec_channel(r, "x", "m", 1) == 0 && rec_channel(r, "x", "m", 1) < 0, "the same name twice");
    NEED(rec_begin(r) == 0 && rec_push(r, 0, 2, T0, (double[]){1, 2}) < 0, "pushed past its channels");
    rec_stop(r), rec_free(r);
    r = begin("refuse", 0, fake);
    NEED(rec_begin(r) < 0, "wrote over a recording that exists");
    rec_free(r);
    NEED(!rec_open(&(rec_config){.dir = dir, .name = "../x"}, e, sizeof e), "a path taken as a name");
    return 1;
}

static int t_stamp(void) /* AudioRecord's pair into a buffer's own time */
{
    int64_t tol;
    const int64_t now = 100000000000;
    int64_t t = rec_audio_first_ns(16000, 320, now, 16320 + 800, now - 10000000, &tol); /* 800 frames captured past the buffer */
    NEED(t == now - 10000000 - 70000000 && tol == REC_AUDIO_TOL_NS, "from a pair: %lld", (long long)(now - t));
    t = rec_audio_first_ns(16000, 320, now, 0, 0, &tol);
    NEED(t == now - 20000000 && tol == 100000000, "with no pair: %lld", (long long)(now - t));
    t = rec_audio_first_ns(16000, 320, now, 16000, now - 9000000000, &tol); /* stale, or a clock that stops in sleep */
    NEED(t == now - 20000000, "a pair 9 s old believed");
    return 1;
}

/* A source that sends nothing (an accelerometer that took 200 Hz and sent 0 samples, 12-04) must not stand in the head as
   recorded. state: the caller's; acc, rot: whether acceleration, rotation are asked for; rot gets only samples from before
   the start; location always sends 5 fixes; audio is asked for and never comes. */
static rec *quiet(const char *name, const char *state, int acc, int rot)
{
    char e[256];
    now_ns = T0;
    rec *r = rec_open(&(rec_config){.dir = dir, .name = name, .source = "test_rec", .state = state, .audio = 1, .clock = fake}, e, sizeof e);
    if (!r) fprintf(stderr, "%s\n", e), exit(2);
    const char *xyz[] = {"_x", "_y", "_z"};
    for (int k = 0; k < 2; k++) {
        if (!(k ? rot : acc)) continue;
        rec_source(r, k ? "rotation" : "acceleration");
        for (int i = 0; i < 3; i++) {
            char n[32];
            snprintf(n, sizeof n, "%s%s", k ? "rotation" : "acceleration", xyz[i]);
            rec_channel(r, n, k ? "rad/s" : "m/s^2", 200);
        }
    }
    rec_source(r, "location");
    const int lat = rec_channel(r, "latitude", "deg", 1);
    rec_channel(r, "speed", "m/s", 1);
    if (rec_begin(r)) fprintf(stderr, "begin failed\n"), exit(2);
    if (rot) rec_push(r, lat - 3, 3, T0 - 1000000, (double[]){0, 0, 0});
    for (int s = 1; s <= 6; s++) {
        now_ns = T0 + s * 1000000000LL;
        if (s <= 5) rec_push(r, lat, 2, now_ns - 400000000, (double[]){40, 3});
        rec_poll(r);
    }
    rec_stop(r);
    return r;
}

static int t_nosamples(void)
{
    dlog d;
    rec_status st;
    rec *r = quiet("nosamples", "SIMULATED (voice, location), MEASURED (acceleration, rotation)", 1, 1);
    rec_get_status(r, &st);
    char *t = hold(malloc(1 << 15));
    rec_report(r, t, 1 << 15);
    rec_free(r);
    NEED(st.state == REC_STOPPED, "state %d: %s", st.state, st.reason);
    if (!read_dlog("nosamples", &d)) return 0;
    NEED(d.end && count(&d, "latitude [deg]") == 5, "%d fixes, end %d", count(&d, "latitude [deg]"), d.end);
    NEED(strstr(d.head, "# state: SIMULATED (location), NOT CONNECTED (acceleration, rotation, voice)\n"), "state: %.400s", d.head);
    NEED(strstr(d.head, "# note: acceleration: 0 samples (the source sent none)\n") &&
         strstr(d.head, "# note: rotation: 0 samples in the file (3 samples sent, none kept;") &&
         strstr(d.head, "# note: voice: 0 samples (the source sent none)\n"), "notes: %.480s", d.head);
    NEED(strstr(d.head, "# rates: latitude 1 Hz, speed 1 Hz\n"), "rates: %.480s", d.head);
    NEED(strstr(t, "note\tacceleration: 0 samples (the source sent none)\n"), "the report: %.300s", t);
    r = quiet("nosamples2", "MEASURED", 1, 0); /* a state with no lists keeps its word */
    rec_free(r);
    if (!read_dlog("nosamples2", &d)) return 0;
    NEED(strstr(d.head, "# state: MEASURED, NOT CONNECTED (acceleration, voice)\n"), "state: %.400s", d.head);
    r = quiet("nosamples3", "MEASURED", 0, 0);
    rec_free(r);
    if (!read_dlog("nosamples3", &d)) return 0;
    NEED(strstr(d.head, "# state: MEASURED, NOT CONNECTED (voice)\n") && !strstr(d.head, "acceleration"), "state: %.400s", d.head);
    return 1;
}

int main(int argc, char **argv)
{
    static const struct { const char *n; int (*f)(void); } T[] = {
        {"example", t_example}, {"gap", t_gap}, {"wavgap", t_wavgap}, {"gapclick", t_gapclick}, {"silence", t_silence},
        {"late", t_late}, {"threads", t_threads}, {"kill", t_kill}, {"killwav", t_killwav}, {"fulllog", t_fulllog},
        {"fullwav", t_fullwav}, {"enospc", t_enospc}, {"refuse", t_refuse}, {"stamp", t_stamp},
        {"nosamples", t_nosamples}};
    int bad = 0;
    if (argc < 3) return fprintf(stderr, "usage: test_rec DIR TEST...\n"), 2;
    dir = argv[1];
    for (int i = 2; i < argc; i++) {
        int hit = 0;
        for (size_t k = 0; k < sizeof T / sizeof *T; k++)
            if (!strcmp(argv[i], T[k].n)) {
                hit = 1;
                const int ok = T[k].f();
                printf("%s %-9s %s\n", ok ? "PASS" : "FAIL", T[k].n, ok ? "" : why);
                fflush(stdout);
                bad |= !ok;
            }
        if (!hit) return fprintf(stderr, "no test %s\n", argv[i]), 2;
    }
    while (nheld) free(held[--nheld]);
    return bad;
}
