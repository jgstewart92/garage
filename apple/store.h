/* The garage's file: an SQLite database with one row for each saved change. The page (../web/store.js) asks for the rows after the
   last one it knows, and hands over new ones; there is no other way in. The same requests as GarageActivity.java answers. */
#ifndef GARAGE_STORE_H
#define GARAGE_STORE_H
#include <sqlite3.h>

/* Opens or makes the file. SQLITE_OK, or why not; SQLITE_MISMATCH: made by a newer app, SQLITE_NOTADB: not a garage. The caller
   closes *db either way. */
int garage_open(const char *path, sqlite3 **db);

/* One request. GET /api/info, GET /api/changes?after=N, POST /api/changes {"garage":ID,"ops":[...]}: all of them are saved, or none.
   Returns an HTTP-like status; *out is a JSON text for sqlite3_free, {"error":"..."} when it is not 200 (NULL: out of memory). */
int garage_call(sqlite3 *db, const char *method, const char *path, const char *data, char **out);
#endif
