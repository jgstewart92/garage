/* The viewer on Android: dbview.c itself (included), and the glyphs view.c asks for, which DbviewBase.java draws. */
#define main dbview_entry
#include "dbview.c"
#undef main
#include <SDL3/SDL_main.h>
#include <jni.h>

static jclass activity;
static jmethodID font_method, glyph_method;

static JNIEnv *java(void)
{
    JNIEnv *env = SDL_GetAndroidJNIEnv();
    if (!env || activity) return env;
    jobject a = SDL_GetAndroidActivity();
    if (!a) return NULL;
    jclass c = (*env)->GetObjectClass(env, a);
    activity = (*env)->NewGlobalRef(env, c);
    (*env)->DeleteLocalRef(env, c);
    (*env)->DeleteLocalRef(env, a);
    font_method = (*env)->GetStaticMethodID(env, activity, "fontMetrics", "(I)[I");
    glyph_method = (*env)->GetStaticMethodID(env, activity, "glyph", "(IZ)[I");
    if (!font_method || !glyph_method) { (*env)->ExceptionClear(env); return NULL; }
    return env;
}

int view_android_font(int px, int *advance, int *ascent, int *height)
{
    JNIEnv *env = java();
    if (!env || !font_method) return -1;
    jintArray m = (*env)->CallStaticObjectMethod(env, activity, font_method, (jint)px);
    if ((*env)->ExceptionCheck(env) || !m) { (*env)->ExceptionClear(env); return -1; }
    jint v[3] = {0};
    (*env)->GetIntArrayRegion(env, m, 0, 3, v);
    (*env)->DeleteLocalRef(env, m);
    if (v[0] <= 0 || v[2] <= 0) return -1;
    *advance = v[0]; *ascent = v[1]; *height = v[2];
    return 0;
}

unsigned char *view_android_glyph(Uint32 cp, int bold, int *w, int *h, int *bx, int *by)
{
    *w = *h = *bx = *by = 0;
    JNIEnv *env = java();
    if (!env || !glyph_method) return NULL;
    jintArray g = (*env)->CallStaticObjectMethod(env, activity, glyph_method, (jint)cp, (jboolean)(bold != 0));
    if ((*env)->ExceptionCheck(env) || !g) { (*env)->ExceptionClear(env); return NULL; }
    jsize n = (*env)->GetArrayLength(env, g);
    jint *v = (*env)->GetIntArrayElements(env, g, NULL);
    unsigned char *a = NULL;
    if (v && n >= 4 && v[0] >= 0 && v[1] >= 0 && n == 4 + v[0] * v[1]) {
        *w = v[0]; *h = v[1]; *bx = v[2]; *by = v[3];
        if (*w && *h && (a = malloc((size_t)*w * (size_t)*h)))
            for (jsize i = 0; i < *w * *h; i++) a[i] = (unsigned char)v[4 + i];
        if (*w && *h && !a) *w = *h = 0;
    }
    if (v) (*env)->ReleaseIntArrayElements(env, g, v, JNI_ABORT);
    (*env)->DeleteLocalRef(env, g);
    return a;
}


int main(int argc, char **argv)
{
    const char *own = SDL_GetAndroidInternalStoragePath();
    if (own) setenv("HOME", own, 1);   /* ~ in the lists is the app's own folder */
    if (argc > 1 && !strcmp(argv[1], "--rows")) sidebar = false;   /* the folded sidebar starts closed */
    char *alone[] = {argv[0], NULL};
    return dbview_entry(1, alone);
}
