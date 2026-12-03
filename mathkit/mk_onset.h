/* mathkit: speech onsets in a stream of frames. Each frame brings a speech score in [0, 1] (a voice-activity detector's
   probability, such as silero's) and its time in s; the detector reports an onset where speech starts after silence,
   once per stretch of talk: speak 5 s, pause 30 s, speak 1 s, pause 6 min gives two onsets, at the two starts.

   The rule (a Schmitt trigger with two hold times):
     on, off    a frame with score >= on starts speech; speech lasts while scores stay >= off (0 <= off <= on <= 1), so
                scores dithering between them neither start nor end it.
     min_on     speech counts only once it has lasted min_on s; a shorter run (a click, a bump, a breath) is ignored
                entirely: it neither reports nor restarts the silence clock.
     min_off    an onset is reported only after at least min_off s of silence before the speech; a shorter pause is
                part of the same talk. The first speech of a session counts (the silence before it has no start).
   The reported time is that of the first frame of the held speech, not of the frame where min_on completed; the report
   itself comes min_on later (the latency). Durations are counted in frames, each frame lasting the latest step between
   frame times (dt), rounded at half a frame: with dt = 10 ms and min_on = 0.10 s, 10 frames count and 9 do not.

   Defaults (mk_onset_defaults): on 0.5, off 0.35, min_on 0.10 s and min_off 1.0 s, all four chosen for a
   detector's speech probability at 10-32 ms frames, not fitted to recorded speech.

   Scores from frame energy, for a device with no detector (mk_onset_floor): a noise-floor tracker in dB that rises at
   most rise dB/s and falls at most fall dB/s toward each frame's level, so it sits on the quiet between words and
   follows a slowly changing background, while speech lifts it only rise dB a second (1 dB/s: 5 s of talk raise it 5
   dB). The score is (level - floor - lo) / (hi - lo) clamped to [0, 1]: with lo 6 dB and hi 18 dB the default on
   0.5 is 12 dB over the floor and off 0.35 is 10.2 dB. fall (30 dB/s) is finite so that one frame of digital zero
   (a muted microphone, a dropped packet) cannot drag the floor down and make the background read as speech. floor0 is
   the floor before the first frame (-50 dBFS): err high, since a floor above the background falls to it at fall dB/s
   (0.3 s for 10 dB) while one below rises at rise dB/s and reads the background as speech while it is over hi; NaN
   takes the first frame's level, which misses speech in progress at the start. All four values are chosen, not fitted.
   mk_onset_dbfs gives a frame's level: 10 log10 of its mean square, full scale 1 (a full-scale sine is -3.0 dBFS),
   -200 for a mean square under 1e-20.

   Limits. The detector sees only the score: a cough, a laugh, a door or a dog that holds the score for min_on reads
   as speech (an energy score reads any loud sound so); a softer start under on is missed until the score reaches on,
   so the reported time can be late by the rise of the detector's score. Speech that starts within min_off of the end
   of other speech is never an onset, whoever speaks.

   mk_onset_defaults()                 the defaults above.
   mk_onset_init(d, p)                 a detector in silence, before any frame; p NULL takes the defaults.
   mk_onset_push(d, score, t, t_onset) one frame at time t s (each later than the last): 1 for an onset, its time in
                                       *t_onset; 0 for none.
   mk_onset_run(p, score, n, t0, dt, t_out, max_out)  the same over n frames at times t0 + i dt: the count of onsets,
                                       the first max_out of their times in t_out (NULL when max_out is 0). A
                                       refusal part way (a frame time that rounds to the last, or overflows) returns
                                       -1 with t_out holding the onsets before it.
   mk_onset_floor_defaults(), mk_onset_floor_init(f, p), mk_onset_floor_score(f, db, t)  the energy score above, one
                                       frame at a time; f->floor is the current floor in dB.
   A refused call returns -1 (the score call NaN) and leaves its object untouched: a NaN score or level, a time not
   finite or not later than the last frame's, an infinite level while the floor is NaN (floor0 NaN, no level taken
   yet: an infinite floor never recovers), parameters outside their ranges, a negative n or max_out, dt not
   positive and finite. No allocation; O(1) state; header only, C23 (C11 compiles it). Under -ffast-math the NaN
   refusals are not reliable. */
#ifndef MK_ONSET_H
#define MK_ONSET_H
#include <math.h>
#include <stddef.h>

typedef struct {
    double on;      /* score that starts speech, (0, 1] */
    double off;     /* score under which speech ends, [0, on] */
    double min_on;  /* s of speech before it counts, >= 0 */
    double min_off; /* s of silence before speech for an onset, >= 0 */
} mk_onset_params;

typedef struct {
    mk_onset_params p;
    int state;      /* 0 silence, 1 speech not yet held min_on, 2 speech */
    int heard;      /* speech has ended at least once: t_quiet holds */
    int nframe;     /* any frame yet: t_prev and dt hold */
    double t_first; /* first frame of the current speech, s */
    double t_quiet; /* first frame of the current silence, s */
    double t_prev;  /* the last frame's time, s */
    double dt;      /* the last step between frame times, s */
} mk_onset;

static inline mk_onset_params mk_onset_defaults(void)
{
    mk_onset_params p = {0.5, 0.35, 0.10, 1.0};
    return p;
}

static inline int mk_onset_init(mk_onset *d, const mk_onset_params *p)
{
    const mk_onset_params q = p ? *p : mk_onset_defaults();
    if (!d || !(q.on > 0 && q.on <= 1) || !(q.off >= 0 && q.off <= q.on) || !(q.min_on >= 0 && isfinite(q.min_on)) ||
        !(q.min_off >= 0 && isfinite(q.min_off)))
        return -1;
    mk_onset z = {q, 0, 0, 0, 0, 0, 0, 0};
#if defined(MK_MUTATE) && MK_MUTATE == 2865
    z.heard = 1; /* planted fault: a silence before the first frame ended at 0, so the first speech is no onset */
#endif
#if defined(MK_MUTATE) && MK_MUTATE == 2862
    z.p.off = z.p.on; /* planted fault: no hysteresis */
#endif
    *d = z;
    return 0;
}

static inline int mk_onset_push(mk_onset *d, double score, double t, double *t_onset)
{
    if (!d || !t_onset || isnan(score) || !isfinite(t) || (d->nframe && !(t > d->t_prev))) return -1;
    if (d->nframe) d->dt = t - d->t_prev;
    d->nframe = 1, d->t_prev = t;
    const double half = 0.5 * d->dt;
    if (d->state == 2) {
        if (score < d->p.off) d->state = 0, d->t_quiet = t, d->heard = 1;
        return 0;
    }
    if (d->state == 0) {
        if (score < d->p.on) return 0;
        d->state = 1, d->t_first = t;
    } else if (score < d->p.off) { /* speech shorter than min_on: ignored, the silence goes on from where it began */
#if defined(MK_MUTATE) && MK_MUTATE == 2864
        d->t_quiet = t, d->heard = 1; /* planted fault: a short burst restarts the silence clock */
#endif
        d->state = 0;
        return 0;
    }
#if defined(MK_MUTATE) && MK_MUTATE == 2863
    if (1) { /* planted fault: min_on ignored */
#else
    if (t - d->t_first + d->dt >= d->p.min_on - half) {
#endif
        d->state = 2;
#if defined(MK_MUTATE) && MK_MUTATE == 2860
        if (1) { /* planted fault: min_off ignored */
#else
        if (!d->heard || d->t_first - d->t_quiet >= d->p.min_off - half) {
#endif
#if defined(MK_MUTATE) && MK_MUTATE == 2861
            *t_onset = t; /* planted fault: the time min_on completed */
#else
            *t_onset = d->t_first;
#endif
            return 1;
        }
    }
    return 0;
}

static inline long mk_onset_run(const mk_onset_params *p, const double *score, long n, double t0, double dt,
                                double *t_out, long max_out)
{
    mk_onset d;
    if (n < 0 || max_out < 0 || (n && !score) || (max_out && !t_out) || !isfinite(t0) || !(dt > 0 && isfinite(dt)) ||
        mk_onset_init(&d, p))
        return -1;
    long c = 0;
    for (long i = 0; i < n; i++) {
        double to;
        const int r = mk_onset_push(&d, score[i], t0 + (double)i * dt, &to);
        if (r < 0) return -1;
        if (r && c < max_out) t_out[c] = to;
        c += r;
    }
    return c;
}

typedef struct {
    double floor0; /* dB, the floor before the first frame; NaN: the first frame's level */
    double rise;   /* dB/s, the floor's fastest rise, > 0 */
    double fall;   /* dB/s, the floor's fastest fall, > 0 */
    double lo, hi; /* dB over the floor of score 0 and score 1, lo < hi */
} mk_onset_floor_params;

typedef struct {
    mk_onset_floor_params p;
    double floor;  /* dB, the current floor (NaN before the first frame when floor0 is NaN) */
    double t_prev; /* s */
    int nframe;
} mk_onset_floor;

static inline mk_onset_floor_params mk_onset_floor_defaults(void)
{
    mk_onset_floor_params p = {-50.0, 1.0, 30.0, 6.0, 18.0};
    return p;
}

static inline int mk_onset_floor_init(mk_onset_floor *f, const mk_onset_floor_params *p)
{
    const mk_onset_floor_params q = p ? *p : mk_onset_floor_defaults();
    if (!f || isinf(q.floor0) || !(q.rise > 0 && isfinite(q.rise)) || !(q.fall > 0 && isfinite(q.fall)) ||
        !isfinite(q.lo) || !isfinite(q.hi) || !(q.lo < q.hi))
        return -1;
    mk_onset_floor z = {q, q.floor0, 0, 0};
    *f = z;
    return 0;
}

static inline double mk_onset_floor_score(mk_onset_floor *f, double db, double t)
{
    if (!f || isnan(db) || !isfinite(t) || (f->nframe && !(t > f->t_prev))) return (double)NAN;
#if !(defined(MK_MUTATE) && MK_MUTATE == 2888) /* planted fault: an infinite first level taken as the floor */
    if (isnan(f->floor) && isinf(db)) return (double)NAN;
#endif
    const double dt = f->nframe ? t - f->t_prev : 0.0;
    f->nframe = 1, f->t_prev = t;
    if (isnan(f->floor)) f->floor = db;
#if defined(MK_MUTATE) && MK_MUTATE == 2866
    else if (db < f->floor) f->floor = fmax(db, f->floor - f->p.fall * dt); /* planted fault: the floor never rises */
#elif defined(MK_MUTATE) && MK_MUTATE == 2867
    else f->floor = fmin(db, f->floor + f->p.rise * dt); /* planted fault: the floor falls at once */
#else
    else if (db > f->floor) f->floor = fmin(db, f->floor + f->p.rise * dt);
    else f->floor = fmax(db, f->floor - f->p.fall * dt);
#endif
    const double s = (db - f->floor - f->p.lo) / (f->p.hi - f->p.lo);
    return s < 0 ? 0.0 : s > 1 ? 1.0 : s;
}

static inline double mk_onset_dbfs(const double *x, long n)
{
    if (n <= 0 || !x) return (double)NAN;
    double s = 0;
    for (long i = 0; i < n; i++) s += x[i] * x[i];
    s /= (double)n;
    return s < 1e-20 ? -200.0 : 10.0 * log10(s);
}

#endif
