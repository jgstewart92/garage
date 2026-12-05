/* recorder 0.1.2: one phone session in one dlog 1.0.0 file (DLOG.md), from any number of sources on one clock.
   Portable C23 + POSIX threads and files; no Android in it. test/test_rec.c shows the use.

   Every time is ns on ONE monotonic clock: the config's, by default CLOCK_BOOTTIME, which is Android's
   elapsedRealtimeNanos. Sensor events, Location.getElapsedRealtimeNanos and AudioTimestamp(TIMEBASE_BOOTTIME) are on it.

   Order of calls: rec_open, rec_channel (each channel), rec_begin, then rec_push / rec_audio from any threads while one
   thread calls rec_poll every REC_POLL_MS, then rec_stop (after the sources have stopped), rec_free.

   A sample reaches the file REC_WINDOW_NS after its own time, so samples up to that late are put in order. One that
   arrives later than that is still written while nothing after it is in the file; otherwise it is counted: in its
   channel's `late`, in the log's own channel `samples_lost []` (the running total, at the row where it was noticed) and in
   NAME.rec.tsv.

   A source (rec_source) that put no sample in the file by rec_stop is said in the head: "# note: NAME: 0 samples ...",
   its channels lose their rate, and the state loses its name and gains "NOT CONNECTED (NAME)". The audio is the source
   "voice". */
#ifndef JSTE_RECORDER_H
#define JSTE_RECORDER_H
#include <stddef.h>
#include <stdint.h>

#define REC_VERSION "0.1.2"
#define REC_MAX_CHANNELS 64
#define REC_WINDOW_NS 1000000000LL /* reorder window, 1 s: covers a slow GPS fix and a 100 ms audio buffer */
#define REC_POLL_MS 100            /* how often rec_poll is meant to be called */
#define REC_AUDIO_HZ 16000         /* mono, 16 bit */
#define REC_AUDIO_TOL_NS 15000000LL /* audio timestamps: a step past this is a gap, less is jitter */

typedef struct rec rec;

typedef enum { REC_OPEN, REC_RUNNING, REC_STOPPED, REC_FAILED } rec_state;

typedef struct {
    const char *dir;     /* existing folder */
    const char *name;    /* file stem, [A-Za-z0-9._-]: NAME.dlog.csv, NAME.wav, NAME.rec.tsv; existing files are refused */
    const char *subject; /* head lines; NULL leaves the line out */
    const char *source;  /* added in brackets after "recorder 0.1.2" */
    const char *state;   /* the log's "# state:" line, such as MEASURED or "SIMULATED (voice), MEASURED (acceleration)", naming
                            sources in brackets; NULL: no line */
    int64_t wall_ms;     /* wall time now, ms since 1970 UTC; 0: no start line */
    int utc_offset_min;  /* of the local zone, for that line */
    int audio;           /* 1: voice_onset [] and NAME.wav */
    int64_t (*clock)(void *); /* NULL: CLOCK_BOOTTIME */
    void *clock_arg;
} rec_config;

typedef struct {
    uint64_t written; /* in the file */
    uint64_t early;   /* from before the start (a sensor's queued events); not part of the session */
    uint64_t late;    /* lost: later than the window, behind a row already written */
    uint64_t bad;     /* lost: an infinite value or a time over 0.1 s in the future */
    uint64_t full;    /* lost: memory held its 65,536 samples, rec_poll was not called */
} rec_counts;

typedef struct {
    rec_state state;
    char reason[256]; /* why it failed */
    double elapsed;   /* s */
    uint64_t rows, lost;
    uint64_t markers;     /* voice onsets found */
    uint64_t audio_gaps;  /* times audio was missing */
    double audio_gap_s, audio_s, audio_muted_s; /* missing; received; received as exact digital zero */
    uint64_t audio_bad;   /* buffers refused: a time in the future, or wholly before the start */
    double level, floor;  /* dBFS: the last heard frame and the tracked background */
} rec_status;

rec *rec_open(const rec_config *c, char *err, size_t nerr);       /* NULL with a reason in err; makes no file */
int rec_source(rec *r, const char *name); /* the channels made after it belong to source NAME ([a-z0-9_]); 0, or -1 */
int rec_channel(rec *r, const char *name, const char *unit, double rate_hz); /* id, -1 refused; rate 0: irregular */
int rec_begin(rec *r);                                             /* time 0 is now; 0, or -1 with status.reason */

/* n channels id .. id+n-1 sampled at one moment: one row. NAN is no sample. 0 taken, -1 not (counted). */
int rec_push(rec *r, int id, int n, int64_t t_ns, const double *v);

/* n samples of 16 kHz mono, the first at t_ns. tol_ns: how far t_ns may jitter, 0 for REC_AUDIO_TOL_NS. The time is the
   caller's for every buffer, never a running count, so audio that went missing shifts nothing after it. */
int rec_audio(rec *r, int64_t t_ns, int64_t tol_ns, const int16_t *pcm, int n);

/* The time of a buffer's first sample. pos: samples read before it; n: samples in it; read_ns: the clock just after the
   read; ts_frame, ts_ns: AudioRecord.getTimestamp's pair, ts_ns 0 when it has none. *tol is what rec_audio should get.
   A pair that puts the buffer's end in the future or over 2 s in the past is not believed: the read's time is used. */
int64_t rec_audio_first_ns(int64_t pos, int n, int64_t read_ns, int64_t ts_frame, int64_t ts_ns, int64_t *tol);

int rec_poll(rec *r); /* writes what is due; 0, or -1 once the recording has failed */
int rec_stop(rec *r); /* writes the rest, `# end`, the WAV's length and NAME.rec.tsv; 0, or -1 when failed */
void rec_free(rec *r);

void rec_get_status(rec *r, rec_status *s);
int rec_get_counts(rec *r, int id, rec_counts *c);
size_t rec_report(rec *r, char *buf, size_t n); /* the text of NAME.rec.tsv as of now */
#endif
