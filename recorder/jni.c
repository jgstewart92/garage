/* org.jste.recorder.Recorder's native half: recorder.h, one call to one call. */
#include <jni.h>
#include <stdlib.h>
#include <string.h>
#include "recorder.h"

#define FN(ret, name) JNIEXPORT ret JNICALL Java_org_jste_recorder_Recorder_##name
#define R(h) ((rec *)(intptr_t)(h))

static const char *str(JNIEnv *e, jstring s) { return s ? (*e)->GetStringUTFChars(e, s, NULL) : NULL; }
static void done(JNIEnv *e, jstring s, const char *c) { if (c) (*e)->ReleaseStringUTFChars(e, s, c); }

FN(jlong, open)(JNIEnv *e, jclass, jstring dir, jstring name, jstring subject, jstring source, jstring state, jlong wall_ms,
                jint off, jboolean audio, jobjectArray err)
{
    char why[256] = "";
    rec_config c = {.dir = str(e, dir), .name = str(e, name), .subject = str(e, subject), .source = str(e, source),
                    .state = str(e, state), .wall_ms = wall_ms, .utc_offset_min = off, .audio = audio};
    rec *r = rec_open(&c, why, sizeof why);
    done(e, dir, c.dir), done(e, name, c.name), done(e, subject, c.subject), done(e, source, c.source), done(e, state, c.state);
    if (!r) (*e)->SetObjectArrayElement(e, err, 0, (*e)->NewStringUTF(e, why));
    return (jlong)(intptr_t)r;
}

FN(jint, source)(JNIEnv *e, jclass, jlong h, jstring name)
{
    const char *n = str(e, name);
    const int rc = rec_source(R(h), n);
    done(e, name, n);
    return rc;
}

FN(jint, channel)(JNIEnv *e, jclass, jlong h, jstring name, jstring unit, jdouble rate)
{
    const char *n = str(e, name), *u = str(e, unit);
    const int id = rec_channel(R(h), n, u, rate);
    done(e, name, n), done(e, unit, u);
    return id;
}

FN(jint, begin)(JNIEnv *, jclass, jlong h) { return rec_begin(R(h)); }

FN(jint, push)(JNIEnv *e, jclass, jlong h, jint id, jlong t, jdoubleArray v)
{
    double x[REC_MAX_CHANNELS];
    const jsize n = (*e)->GetArrayLength(e, v);
    if (n > REC_MAX_CHANNELS) return -1;
    (*e)->GetDoubleArrayRegion(e, v, 0, n, x);
    return rec_push(R(h), id, n, t, x);
}

/* tsNs 0: the buffer's time is worked out from readNs alone */
FN(jint, audio)(JNIEnv *e, jclass, jlong h, jlong pos, jlong read_ns, jlong ts_frame, jlong ts_ns, jshortArray pcm, jint n)
{
    int16_t s[4096];
    int64_t tol;
    if (n <= 0 || n > 4096 || n > (*e)->GetArrayLength(e, pcm)) return -1;
    (*e)->GetShortArrayRegion(e, pcm, 0, n, s);
    const int64_t t = rec_audio_first_ns(pos, n, read_ns, ts_frame, ts_ns, &tol);
    return rec_audio(R(h), t, tol, s, n);
}

FN(jint, poll)(JNIEnv *, jclass, jlong h) { return rec_poll(R(h)); }
FN(jint, stop)(JNIEnv *, jclass, jlong h) { return rec_stop(R(h)); }
FN(void, free)(JNIEnv *, jclass, jlong h) { rec_free(R(h)); }

FN(jstring, report)(JNIEnv *e, jclass, jlong h)
{
    char *b = malloc(1 << 15);
    if (!b) return NULL;
    rec_report(R(h), b, 1 << 15);
    jstring s = (*e)->NewStringUTF(e, b);
    free(b);
    return s;
}
