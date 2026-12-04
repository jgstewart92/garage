#ifndef SCHEDULE_STORE_H
#define SCHEDULE_STORE_H
#include <sqlite3.h>
#include <stdint.h>
/* Responses use sqlite3_free. The immutable operation journal is shared by every native host. */
int garage_open(const char *path, sqlite3 **db);
int garage_call(sqlite3 *db, const char *method, const char *path, const char *data, char **out);
char *garage_scalar(sqlite3 *db, const char *sql);
int garage_backup(sqlite3 *source, const char *dest);
int garage_read_backup(const char *file,char **out);
#endif
