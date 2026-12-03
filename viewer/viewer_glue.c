/* The viewer's native side: android_glue.c, and two calls for ViewerActivity: check (does SQLite read all of this file?) and show (turn to it). */
#include "android_glue.c"

static bool readable(sqlite3 *db, char *why, size_t size)
{
    sqlite3_stmt *s = NULL;
    int rc = sqlite3_prepare_v2(db, "PRAGMA quick_check(1)", -1, &s, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_step(s);
    const char *said = rc == SQLITE_ROW ? (const char *)sqlite3_column_text(s, 0) : NULL;
    bool ok = said && !strcmp(said, "ok");
    if (rc != SQLITE_ROW) snprintf(why, size, "%s", sqlite3_errmsg(db));
    else if (!ok) snprintf(why, size, "the database is damaged (%.200s)", said ? said : "no answer");
    for (char *p = why; *p; p++) if (*p == '\n') *p = ' ';
    sqlite3_finalize(s);
    return ok;
}

JNIEXPORT jstring JNICALL Java_org_jste_garage_ViewerActivity_check(JNIEnv *env, jclass c, jstring path)
{
    (void)c;
    const char *p = (*env)->GetStringUTFChars(env, path, NULL);
    if (!p) return NULL;
    char head[16] = {0}, why[300] = "";
    FILE *f = fopen(p, "rb");
    size_t n = f ? fread(head, 1, sizeof head, f) : 0;
    if (f) fclose(f);
    sqlite3 *db = NULL;
    bool ok = false;
    if (n != sizeof head || memcmp(head, "SQLite format 3", 16)) snprintf(why, sizeof why, "it is not an SQLite database");
    else if (sqlite3_open_v2(p, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) snprintf(why, sizeof why, "%s", sqlite3_errmsg(db));
    else ok = readable(db, why, sizeof why);
    sqlite3_close(db);
    (*env)->ReleaseStringUTFChars(env, path, p);
    return ok ? NULL : (*env)->NewStringUTF(env, why);
}

static void SDLCALL turn_to(void *path)   /* on dbview's own thread */
{
    load_config();
    for (int i = 0; i < db_count; i++) if (!strcmp(dbs[i].path, path)) { open_database(i); break; }
    if (narrow()) sidebar = false;   /* the rows, not the list over them */
    free(path);
    dirty = 1;
}

JNIEXPORT void JNICALL Java_org_jste_garage_ViewerActivity_show(JNIEnv *env, jclass c, jstring path)
{
    (void)c;
    const char *p = (*env)->GetStringUTFChars(env, path, NULL);
    char *own = p ? strdup(p) : NULL;
    if (p) (*env)->ReleaseStringUTFChars(env, path, p);
    if (own && !SDL_RunOnMainThread(turn_to, own, false)) free(own);
}
