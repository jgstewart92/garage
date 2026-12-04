#ifndef SCHEDULE_CAN_CAPTURE_OS_H
#define SCHEDULE_CAN_CAPTURE_OS_H
#include <errno.h>
#include <stdint.h>
#include <time.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#ifndef PATH_MAX
#define PATH_MAX 1024
#endif
typedef SRWLOCK ScMutex;
typedef HANDLE ScThread;
#define SC_MUTEX_INITIALIZER SRWLOCK_INIT
static inline int sc_mutex_init(ScMutex *m) { InitializeSRWLock(m); return 0; }
static inline void sc_mutex_destroy(ScMutex *m) { (void)m; }
static inline void sc_lock(ScMutex *m) { AcquireSRWLockExclusive(m); }
static inline void sc_unlock(ScMutex *m) { ReleaseSRWLockExclusive(m); }
static inline void sc_close(int fd) { _close(fd); }
static inline void sc_join(ScThread thread) { WaitForSingleObject(thread, INFINITE); CloseHandle(thread); }
static inline struct timespec wall(void)
{
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    uint64_t ticks = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    ticks -= UINT64_C(116444736000000000);
    struct timespec t = {(time_t)(ticks / 10000000), (long)((ticks % 10000000) * 100)};
    return t;
}
static inline int64_t monotonic_ms(void) { return (int64_t)GetTickCount64(); }
static inline void iso_now(char dst[40])
{
    SYSTEMTIME t; GetSystemTime(&t);
    snprintf(dst, 40, "%04u-%02u-%02uT%02u:%02u:%02uZ", t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond);
}
#else
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
typedef pthread_mutex_t ScMutex;
typedef pthread_t ScThread;
#define SC_MUTEX_INITIALIZER PTHREAD_MUTEX_INITIALIZER
static inline int sc_mutex_init(ScMutex *m) { return pthread_mutex_init(m, NULL); }
static inline void sc_mutex_destroy(ScMutex *m) { pthread_mutex_destroy(m); }
static inline void sc_lock(ScMutex *m) { pthread_mutex_lock(m); }
static inline void sc_unlock(ScMutex *m) { pthread_mutex_unlock(m); }
static inline void sc_close(int fd) { close(fd); }
static inline void sc_join(ScThread thread) { pthread_join(thread, NULL); }
static inline struct timespec wall(void)
{
    struct timespec ts = {0};
    clock_gettime(CLOCK_REALTIME, &ts);
    return ts;
}
static inline int64_t monotonic_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static inline void iso_now(char dst[40])
{
    time_t now = time(NULL);
    struct tm utc;
    gmtime_r(&now, &utc);
    strftime(dst, 40, "%Y-%m-%dT%H:%M:%SZ", &utc);
}
#endif
#endif
