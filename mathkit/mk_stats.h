/* mathkit: summary statistics. Median by selection (the mean of the two middle values for an even count); quantiles by
   linear interpolation between order statistics (Hyndman and Fan 1996 type 7, R's and numpy's default); Welford's
   running mean, variance (divisor n - 1) and range on data shifted by the first value, with a pairwise merge. The array
   selection and quantile functions reorder their input and return NaN for an empty one; NaNs are not allowed there.
   MAD keeps its input, and permutation tests shuffle labels within strata with an explicit seed.
   Header only, C23. */
#ifndef MK_STATS_H
#define MK_STATS_H
#include "mk_vec.h"
#include "mk_rng.h"
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <stdint.h>

/* the k-th smallest (0-based) of a[n], in O(n) on average; a is partly reordered (Hoare's selection) */
static inline double mk_select(double *a, long n, long k)
{
    if (n <= 0 || k < 0 || k >= n) return (double)NAN;
    long lo = 0, hi = n - 1;
    while (lo < hi) {
        double piv = a[lo + (hi - lo) / 2];
        long i = lo, j = hi;
        while (i <= j) {
            while (a[i] < piv) i++;
            while (a[j] > piv) j--;
            if (i <= j) { double t = a[i]; a[i] = a[j], a[j] = t; i++, j--; }
        }
        if (k <= j) hi = j;
        else if (k >= i) lo = i;
        else break;
    }
    return a[k];
}
static inline double mk_median(double *a, long n)
{
    if (n <= 0) return (double)NAN;
    double hi = mk_select(a, n, n / 2);
#if defined(MK_MUTATE) && MK_MUTATE == 61
    return hi; /* planted fault: the upper middle value for an even count */
#endif
    if (n % 2) return hi;
    double lo = a[0]; /* the largest of the lower half, which selection left below n/2 */
    for (long i = 1; i < n / 2; i++) if (a[i] > lo) lo = a[i];
    const double m = 0.5 * (lo + hi);
    return isfinite(m) ? m : 0.5 * lo + 0.5 * hi; /* halves first where the sum overflows */
}

/* Unscaled median absolute deviation about the median. x is unchanged; work holds n doubles and must not overlap
   x. NaN for null pointers, n < 1, x == work or a non-finite input. Deviations beyond double's range give infinity.
   Multiply by 1.4826 in the caller when a normal-distribution scale estimate is wanted. */
static inline double mk_mad(const double *x, long n, double *work)
{
    if (!x || !work || n < 1 || x == work) return (double)NAN;
    for (long i = 0; i < n; i++) {
        if (!isfinite(x[i])) {
#if defined(MK_MUTATE) && MK_MUTATE == 1111
            return 0; /* planted fault: a non-finite sample accepted */
#else
            return (double)NAN;
#endif
        }
        work[i] = x[i];
    }
    double center = mk_median(work, n);
#if defined(MK_MUTATE) && MK_MUTATE == 1108
    center = 0; /* planted fault: deviations about zero */
#endif
    for (long i = 0; i < n; i++) {
#if defined(MK_MUTATE) && MK_MUTATE == 1109
        work[i] = x[i] - center; /* planted fault: signed deviations */
#else
        work[i] = fabs(x[i] - center);
#endif
    }
#if defined(MK_MUTATE) && MK_MUTATE == 1110
    double s = 0; /* planted fault: mean instead of median of absolute deviations */
    for (long i = 0; i < n; i++) s += work[i];
    return s / n;
#else
    return mk_median(work, n);
#endif
}

/* Each observation has a group (0 or 1) and an arbitrary int stratum label. A callback sees the original observation
   order, unchanged values and strata, and the observed or shuffled labels. It must return a finite statistic and
   must not change its inputs; ctx is the caller's state. */
typedef double (*mk_perm_stat_fn)(const double *x, const int *group, const int *stratum, long n, void *ctx);
typedef struct { double statistic, p; long extreme; } mk_perm_out;
typedef struct { int stratum; long index; } mk_perm_slot_;
static inline int mk_perm_slot_cmp_(const void *a, const void *b)
{
    const mk_perm_slot_ *x = a, *y = b;
    if (x->stratum != y->stratum) return (x->stratum > y->stratum) - (x->stratum < y->stratum);
    return (x->index > y->index) - (x->index < y->index);
}

/* B random label shuffles, preserving each stratum's two group counts. Serial Fisher-Yates with mk_rng seed,
   stream 0: thread count cannot change the draws. p = (1 + extreme)/(1 + B), counting |T*| >= |T|, so finite Monte
   Carlo sampling never reports a zero probability. Allocates n slots and n int labels, frees them on every return.
   Returns 0 on success; -1 for null required pointers, n < 2, B < 1, size/allocation failure, non-finite x, labels
   outside 0/1, either group absent from any observed stratum, or a non-finite callback result. out is unchanged on
   refusal. Callback calls: once for the observed labels, then B times, unless a callback fails. */
static inline int mk_perm_test(const double *x, const int *group, const int *stratum, long n,
                              mk_perm_stat_fn statistic, void *ctx, long B, uint64_t seed, mk_perm_out *out)
{
    if (!x || !group || !stratum || !statistic || !out || n < 2 || B < 1 ||
        (uintmax_t)n > SIZE_MAX / sizeof(mk_perm_slot_) || (uintmax_t)n > SIZE_MAX / sizeof(int)) return -1;
    for (long i = 0; i < n; i++) if (!isfinite(x[i]) || (group[i] != 0 && group[i] != 1)) return -1;
    mk_perm_slot_ *slot = malloc((size_t)n * sizeof *slot);
    int *labels = malloc((size_t)n * sizeof *labels);
    if (!slot || !labels) { free(slot); free(labels); return -1; }
    for (long i = 0; i < n; i++) slot[i] = (mk_perm_slot_){stratum[i], i};
    qsort(slot, (size_t)n, sizeof *slot, mk_perm_slot_cmp_);
    for (long lo = 0; lo < n;) {
        long hi = lo + 1, count = group[slot[lo].index];
        while (hi < n && slot[hi].stratum == slot[lo].stratum) count += group[slot[hi++].index];
        if (count == 0 || count == hi - lo) { free(slot); free(labels); return -1; }
        lo = hi;
    }
    const double observed = statistic(x, group, stratum, n, ctx);
    if (!isfinite(observed)) { free(slot); free(labels); return -1; }
    mk_rng rng;
    mk_rng_seed(&rng, seed, 0);
    long extreme = 0;
    for (long b = 0; b < B; b++) {
        for (long i = 0; i < n; i++) labels[i] = group[i];
        for (long lo = 0; lo < n;) {
            long hi = lo + 1;
            while (hi < n && slot[hi].stratum == slot[lo].stratum) hi++;
#if defined(MK_MUTATE) && MK_MUTATE == 1112
            hi = n; /* planted fault: shuffle across stratum boundaries */
#endif
            for (long i = hi - 1; i > lo; i--) {
                long j = lo + (long)mk_rng_below(&rng, (uint64_t)(i - lo + 1));
#if defined(MK_MUTATE) && MK_MUTATE == 1113
                j = i; /* planted fault: no label changes */
#endif
                const int t = labels[slot[i].index];
                labels[slot[i].index] = labels[slot[j].index], labels[slot[j].index] = t;
            }
            lo = hi;
        }
        double t = statistic(x, labels, stratum, n, ctx);
#if defined(MK_MUTATE) && MK_MUTATE == 1117
        if (!isfinite(t)) t = 0; /* planted fault: a failed callback accepted */
#else
        if (!isfinite(t)) { free(slot); free(labels); return -1; }
#endif
#if defined(MK_MUTATE) && MK_MUTATE == 1114
        if (fabs(t) > fabs(observed)) extreme++; /* planted fault: exclude ties */
#elif defined(MK_MUTATE) && MK_MUTATE == 1115
        if (t >= observed) extreme++; /* planted fault: a one-sided comparison */
#else
        if (fabs(t) >= fabs(observed)) extreme++;
#endif
    }
    free(slot), free(labels);
#if defined(MK_MUTATE) && MK_MUTATE == 1116
    *out = (mk_perm_out){observed, (double)extreme / (double)B, extreme}; /* planted fault: omit +1 */
#else
    *out = (mk_perm_out){observed, (1.0 + (double)extreme) / (1.0 + (double)B), extreme};
#endif
    return 0;
}

/* Is this the first occurrence of a stratum? The fast adjacent case avoids scanning repeated runs of a label. */
static inline int mk_perm_first_(const int *stratum, long i)
{
    if (i && stratum[i] == stratum[i - 1]) return 0;
    for (long j = 0; j < i; j++) if (stratum[j] == stratum[i]) return 0;
    return 1;
}

/* |x - mean| from each original group within each stratum, for a frozen-residual spread test. This is mean absolute
   deviation, not mk_mad's median absolute deviation. dev holds n doubles, disjoint from all inputs; no allocation.
   Returns -1 for null pointers, n < 2, x == dev, bad group labels, non-finite input, a missing group in a stratum or
   non-finite sums/deviations. dev may be partly written on refusal. Otherwise returns 0. */
static inline int mk_perm_absdev(const double *x, const int *group, const int *stratum, long n, double *dev)
{
    if (!x || !group || !stratum || !dev || n < 2 || x == dev) return -1;
    for (long i = 0; i < n; i++) if (!isfinite(x[i]) || (group[i] != 0 && group[i] != 1)) return -1;
    for (long i = 0; i < n; i++) if (mk_perm_first_(stratum, i)) {
        double sum[2] = {0, 0};
        long count[2] = {0, 0};
        for (long j = 0; j < n; j++) if (stratum[j] == stratum[i]) sum[group[j]] += x[j], count[group[j]]++;
        if (!count[0] || !count[1] || !isfinite(sum[0]) || !isfinite(sum[1])) return -1;
        double mean[2] = {sum[0] / count[0], sum[1] / count[1]};
#if defined(MK_MUTATE) && MK_MUTATE == 1118
        mean[0] = mean[1] = (sum[0] + sum[1]) / (count[0] + count[1]); /* planted fault: pooled center */
#endif
        for (long j = 0; j < n; j++) if (stratum[j] == stratum[i]) {
            dev[j] = fabs(x[j] - mean[group[j]]);
            if (!isfinite(dev[j])) return -1;
        }
    }
    return 0;
}

/* Ready callback: sum over strata of mean(group 0) - mean(group 1). ctx is unused. Passing the frozen output of
   mk_perm_absdev to mk_perm_test with this callback tests mean absolute spread without re-centering each shuffle.
   No allocation. NaN for null input, n < 2, bad labels, missing groups or non-finite input/sums/statistic. Both this
   and mk_perm_absdev use O(n^2) time in the worst case (many distinct or interleaved strata), O(1) extra storage. */
static inline double mk_perm_mean_diff(const double *x, const int *group, const int *stratum, long n, void *ctx)
{
    (void)ctx;
    if (!x || !group || !stratum || n < 2) return (double)NAN;
    for (long i = 0; i < n; i++) if (!isfinite(x[i]) || (group[i] != 0 && group[i] != 1)) return (double)NAN;
    double total = 0;
    for (long i = 0; i < n; i++) if (mk_perm_first_(stratum, i)) {
        double sum[2] = {0, 0};
        long count[2] = {0, 0};
        for (long j = 0; j < n; j++) if (stratum[j] == stratum[i]) sum[group[j]] += x[j], count[group[j]]++;
        if (!count[0] || !count[1] || !isfinite(sum[0]) || !isfinite(sum[1])) return (double)NAN;
#if defined(MK_MUTATE) && MK_MUTATE == 1119
        total += sum[1] / count[1] - sum[0] / count[0]; /* planted fault: reverse the contrast */
#else
        total += sum[0] / count[0] - sum[1] / count[1];
#endif
    }
    return isfinite(total) ? total : (double)NAN;
}

static inline int mk_cmp_double(const void *x, const void *y)
{
    double a = *(const double *)x, b = *(const double *)y;
    return (a > b) - (a < b);
}
/* the q-quantile of sorted s[n], type 7; NaN for n < 1 or q outside [0, 1] */
static inline double mk_quantile_sorted(const double *s, long n, double q)
{
    if (n <= 0 || !(q >= 0 && q <= 1)) return (double)NAN;
#if defined(MK_MUTATE) && MK_MUTATE == 62
    double h = n * q; /* planted fault: n q for (n - 1) q */
#else
    double h = (n - 1) * q;
#endif
    long i = (long)floor(h);
    if (i >= n - 1) return s[n - 1];
    double f = h - i;
    /* an order statistic, or equal neighbours: exact, infinities included */
    if (f == 0 || s[i] == s[i + 1]) return s[i];
    /* one infinite neighbour (isinf may return -1) */
    if (!isinf(s[i]) != !isinf(s[i + 1])) return isinf(s[i]) ? s[i] : s[i + 1];
    return mk_lerp(s[i], s[i + 1], f); /* no overflow where s[i + 1] - s[i] would */
}
/* sorts a in place, then mk_quantile_sorted */
static inline double mk_quantile(double *a, long n, double q)
{
    if (n <= 0) return (double)NAN;
    qsort(a, (size_t)n, sizeof *a, mk_cmp_double);
    return mk_quantile_sorted(a, n, q);
}

/* Welford's running mean and variance (Welford 1962), on data shifted by the first value (Chan, Golub and LeVeque
   1983): the running mean of x - x0 stays near the spread, not near the mean, so a large mean costs no precision. mean
   is the true mean. An infinite value makes the mean NaN from the next value on (at once if it comes first; a plain
   mean reads inf), and the variance NaN. */
typedef struct { long n; double mean, m2, min, max, shift, smean; } mk_welford;
static inline void mk_welford_init(mk_welford *w) { *w = (mk_welford){0, 0, 0, (double)INFINITY, (double)-INFINITY, 0, 0}; }
static inline void mk_welford_add(mk_welford *w, double x)
{
#if !(defined(MK_MUTATE) && MK_MUTATE == 64) /* planted fault 64: no shift */
    if (w->n == 0) w->shift = x;
#endif
    w->n++;
    double y = x - w->shift, d = y - w->smean;
#if defined(MK_MUTATE) && MK_MUTATE == 1095
    if (0) { /* planted fault 1095: a difference past the range kept */
#else
    if (isfinite(x) && isfinite(w->mean) && (!isfinite(y) || !isfinite(d))) {
#endif
        w->mean = (1 - 1.0 / w->n) * w->mean + x / w->n;
        w->shift = 0, w->smean = w->mean, w->m2 = (double)INFINITY;
    } else {
        w->smean += d / w->n;
        w->m2 += d * (y - w->smean);
        w->mean = w->shift + w->smean;
    }
    if (x < w->min) w->min = x;
    if (x > w->max) w->max = x;
}
/* a gets the statistics of a and b together (Chan, Golub and LeVeque's pairwise update) */
static inline void mk_welford_merge(mk_welford *a, const mk_welford *b)
{
    if (b->n == 0) return;
    if (a->n == 0) { *a = *b; return; }
    double n = (double)a->n + (double)b->n, d = ((b->shift - a->shift) + b->smean) - a->smean;
    if (!isfinite(d) && isfinite(a->mean) && isfinite(b->mean)) {
        a->mean = a->mean * ((double)a->n / n) + b->mean * ((double)b->n / n);
        a->shift = 0, a->smean = a->mean, a->m2 = (double)INFINITY;
        a->n += b->n;
        a->min = fmin(a->min, b->min), a->max = fmax(a->max, b->max);
        return;
    }
    a->smean += d * ((double)b->n / n);
#if defined(MK_MUTATE) && MK_MUTATE == 65
    a->m2 += b->m2; /* planted fault: the term for the difference of means left out */
#else
    a->m2 += b->m2 + d * d * ((double)a->n * (double)b->n / n);
#endif
    a->n += b->n;
    a->mean = a->shift + a->smean;
    a->min = fmin(a->min, b->min), a->max = fmax(a->max, b->max);
}
static inline double mk_welford_var(const mk_welford *w)
{
#if defined(MK_MUTATE) && MK_MUTATE == 63
    return w->n > 0 ? w->m2 / w->n : (double)NAN; /* planted fault: divisor n */
#else
    return w->n > 1 ? w->m2 / (w->n - 1) : (double)NAN;
#endif
}
static inline double mk_welford_sd(const mk_welford *w) { return sqrt(mk_welford_var(w)); }

enum { MK_ALLAN_CLASSIC, MK_ALLAN_OVERLAP, MK_ALLAN_MODIFIED };
enum { MK_ALLAN_UNKNOWN, MK_ALLAN_WHITE_FM, MK_ALLAN_FLICKER_FM, MK_ALLAN_WALK_FM,
       MK_ALLAN_PM, MK_ALLAN_WHITE_PM, MK_ALLAN_FLICKER_PM };

/* Scale the two halves of the binary64 exponent range toward one. Even a sum of
   n*m terms fits in either bin, and a tiny residual survives cancellation in the
   other. Adding each operand also preserves changes on a large constant carrier. */
static inline void mk_allan_add_(mk_sum bins[2], double x)
{
    int high = fabs(x) > 1;
    mk_sum_add(bins + high, scalbn(x, high ? -DBL_MAX_EXP / 2 : DBL_MAX_EXP / 2));
}

/* Move the sum of m lag-m differences from start j to j+1. */
static inline void mk_allan_slide_(mk_sum bins[2], const double *y, long j, long m)
{
    mk_allan_add_(bins, y[j]);
    mk_allan_add_(bins, -y[j + m]);
    mk_allan_add_(bins, y[j + 2 * m]);
    mk_allan_add_(bins, -y[j + m]);
}

/* Allan deviation at tau = m times the sample interval. y[n] is consecutive,
   equally spaced fractional frequency (or another uniformly sampled quantity in
   its own units), with no gaps. Classic uses adjacent disjoint groups and drops a
   partial last group. Overlap uses every start. Modified averages m successive
   overlapping differences before squaring. O(n) time, constant storage.
   On success stores the deviation and optionally the number of terms averaged.
   Returns -1 for null y/dev, invalid sizes/kind, insufficient data, a nonfinite
   sample or a result outside double range. Both disjoint outputs stay untouched. */
static inline int mk_allan_dev(const double *y, long n, long m, int kind, double *dev, long *terms)
{
    if (!y || !dev || n < 2 || (uintmax_t)n > PTRDIFF_MAX / sizeof *y || m < 1 || m > n / 2 ||
        kind < MK_ALLAN_CLASSIC || kind > MK_ALLAN_MODIFIED) return -1;
    long used = kind == MK_ALLAN_CLASSIC ? n - n % m : n;
    long starts = used - 2 * m + 1, width = kind == MK_ALLAN_MODIFIED ? m : 1;
    if (width > starts) return -1;
    long stride = kind == MK_ALLAN_CLASSIC ? m : 1;
#if defined(MK_MUTATE) && MK_MUTATE == 3831
    stride = 1; /* planted fault: count every start in the classic estimate */
#endif
#if defined(MK_MUTATE) && MK_MUTATE == 3832
    if (kind == MK_ALLAN_OVERLAP && starts > 1) --starts; /* planted fault: omit the final pair */
#endif
#if defined(MK_MUTATE) && MK_MUTATE == 3833
    width = 1; /* planted fault: square before taking the modified average */
#endif
    long count = (starts - width) / stride + 1;
    for (long i = 0; i < n; i++) {
        if (!isfinite(y[i])) {
#if defined(MK_MUTATE) && MK_MUTATE == 3836
            *dev = 0; /* planted fault: overwrite the last good reading on refusal */
#endif
            return -1;
        }
    }
    mk_sum front[2] = {{0,0}, {0,0}}, average[2] = {{0,0}, {0,0}};
    for (long j = 0; j < m; j++) {
        mk_allan_add_(front, y[j + m]);
        mk_allan_add_(front, -y[j]);
    }
    mk_sum back[2] = {front[0], front[1]};
    long double norm = 0, divisor = (long double)m * (long double)width * sqrtl(2.0L * (long double)count);
    for (long i = 0; i < starts; i++) {
        if (width > 1) {
            for (int b = 0; b < 2; b++) {
                if (i >= width) {
                    mk_sum_add(average + b, -back[b].s);
                    mk_sum_add(average + b, -back[b].c);
                }
                mk_sum_add(average + b, front[b].s);
                mk_sum_add(average + b, front[b].c);
            }
            if (i >= width) mk_allan_slide_(back, y, i - width, m);
        }
        if (i >= width - 1 && i % stride == 0) {
            const mk_sum *bins = width > 1 ? average : front;
            long double lo = (long double)bins[0].s + (long double)bins[0].c;
            long double hi = (long double)bins[1].s + (long double)bins[1].c;
            lo = scalbnl(lo, -DBL_MAX_EXP / 2);
            long double d = fabsl(hi) <= scalbnl(LDBL_MAX, -DBL_MAX_EXP / 2)
                          ? (scalbnl(hi, DBL_MAX_EXP / 2) + lo) / divisor
                          : scalbnl(hi / divisor, DBL_MAX_EXP / 2) + lo / divisor;
            norm = hypotl(norm, d);
        }
        if (i + 1 < starts) mk_allan_slide_(front, y, i, m);
    }
    if (!(norm <= (long double)DBL_MAX)) return -1;
    double value = (double)norm;
#if defined(MK_MUTATE) && MK_MUTATE == 3834
    value *= sqrt(2.0); /* planted fault: omit the two-sample variance's factor of one half */
#endif
#if defined(MK_MUTATE) && MK_MUTATE == 3835
    value = sqrt(value * value); /* planted fault: square the dimensional result before the root */
#endif
    if (!isfinite(value)) return -1;
    *dev = value;
    if (terms) *terms = count;
    return 0;
}

static inline double mk_allan_logratio_(double a, double b)
{
    return 0.5 * a <= b && 0.5 * b <= a ? log1p((b - a) / a) : log(b) - log(a);
}

/* Slope of log(deviation) vs log(tau) on the caller's two scales. Assign a noise
   type only if exactly one theoretical slope is within the caller's absolute
   tolerance tol. Ordinary Allan slopes combine white and flicker phase noise (PM).
   Modified Allan separates them. This is a local power-law estimate. Mixed noise,
   drift, short records and measurement bandwidth can all affect the measured slope.
   Returns 0, including a valid MK_ALLAN_UNKNOWN, or -1 for invalid kind, inputs or
   null outputs. Both outputs stay untouched on refusal. */
static inline int mk_allan_noise(int kind, double tau1, double d1, double tau2, double d2,
                                 double tol, double *slope, int *noise)
{
    if (kind < MK_ALLAN_CLASSIC || kind > MK_ALLAN_MODIFIED || !slope || !noise ||
        !(tau1 > 0 && tau2 > tau1 && d1 > 0 && d2 > 0 && tol >= 0) ||
        !isfinite(tau2) || !isfinite(d1) || !isfinite(d2) || !isfinite(tol)) return -1;
    double s = mk_allan_logratio_(d1, d2) / mk_allan_logratio_(tau1, tau2);
#if defined(MK_MUTATE) && MK_MUTATE == 3837
    s = -2 * s - 1; /* planted fault: compare the spectral exponent to deviation slopes */
#endif
    int pm = kind == MK_ALLAN_MODIFIED ? MK_ALLAN_FLICKER_PM : MK_ALLAN_PM;
#if defined(MK_MUTATE) && MK_MUTATE == 3838
    pm = MK_ALLAN_FLICKER_PM; /* planted fault: distinguish phase noises in ordinary Allan deviation */
#endif
    const int label[] = {MK_ALLAN_WALK_FM, MK_ALLAN_FLICKER_FM, MK_ALLAN_WHITE_FM, pm, MK_ALLAN_WHITE_PM};
    int found = MK_ALLAN_UNKNOWN, matches = 0;
    for (int i = 0; i < (kind == MK_ALLAN_MODIFIED ? 5 : 4); i++) {
        if (fabs(s - (0.5 - 0.5 * i)) <= tol) {
            found = label[i];
            ++matches;
        }
    }
    *slope = s;
    *noise = matches == 1 ? found : MK_ALLAN_UNKNOWN;
#if defined(MK_MUTATE) && MK_MUTATE == 3839
    *noise = found; /* planted fault: break an ambiguous match by enumeration order */
#endif
    return 0;
}
#endif
