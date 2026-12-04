#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "capture.h"
#include "frame.h"
#include <errno.h>
#include <inttypes.h>
#include <sqlite3.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "capture_os.h"
#ifdef __linux__
#include <linux/can/error.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <net/if_arp.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#endif

enum { BATCH_RECORDS = 96, RECORD_SPACE = 512, FLUSH_MS = 100 };
typedef struct {
    sqlite3 *db;
    int fd, lock_fd;
    bool serial, restore_term;
#ifdef _WIN32
    COMMTIMEOUTS oldtimeouts;
    DCB oldterm;
#else
    struct termios oldterm;
#endif
    char key[40], initial[40], interface[PATH_MAX], started[40];
    char terminal[24], error[256];
    ScThread thread;
    ScMutex state;
    atomic_bool stop;
    bool active;
    int64_t saved_frames, saved_chunks;
    char batch[BATCH_RECORDS * RECORD_SPACE + 2];
    size_t batch_len;
    unsigned batch_records, batch_frames;
    char line[64];
    size_t line_len;
    bool oversize;
    uint32_t overflow;
} Receiver;

static ScMutex manager = SC_MUTEX_INITIALIZER;
static Receiver *receiver;

static int db_exec(sqlite3 *db, const char *sql)
{
    return sqlite3_exec(db, sql, NULL, NULL, NULL);
}

static int text_statement(sqlite3 *db, const char *sql, unsigned count, const char *const values[])
{
    sqlite3_stmt *st = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &st, NULL);
    for (unsigned i = 0; rc == SQLITE_OK && i < count; i++)
        rc = sqlite3_bind_text(st, (int)i + 1, values[i], -1, SQLITE_STATIC);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_DONE) rc = SQLITE_OK;
    }
    sqlite3_finalize(st);
    return rc;
}

static void quoted(sqlite3_str *s, const char *str)
{
    sqlite3_str_appendchar(s, 1, '"');
    for (const unsigned char *p = (const unsigned char *)str; *p; ++p) {
        if (*p == '"' || *p == '\\') sqlite3_str_appendchar(s, 1, '\\');
        if (*p < 32) sqlite3_str_appendf(s, "\\u%04x", (unsigned)*p);
        else sqlite3_str_appendchar(s, 1, (char)*p);
    }
    sqlite3_str_appendchar(s, 1, '"');
}

static int emit(sqlite3_str *s, char **json)
{
    char *owned = sqlite3_str_finish(s);
    *json = owned ? strdup(owned) : NULL;
    sqlite3_free(owned);
    return *json ? 0 : 500;
}

static int problem(char **json, int status, const char *reason)
{
    sqlite3_str *s = sqlite3_str_new(NULL);
    sqlite3_str_appendall(s, "{\"error\":");
    quoted(s, reason);
    sqlite3_str_appendchar(s, 1, '}');
    return emit(s, json) ? 500 : status;
}

static void new_id(char dst[40], const char *prefix)
{
    unsigned char bytes[16];
    sqlite3_randomness(sizeof(bytes), bytes);
    size_t pos = strlen(prefix);
    memcpy(dst, prefix, pos);
    for (size_t i = 0; i < sizeof(bytes); ++i) {
        static const char hex[] = "0123456789abcdef";
        dst[pos++] = hex[bytes[i] >> 4];
        dst[pos++] = hex[bytes[i] & 15];
    }
    dst[pos] = 0;
}

static int lock_garage(const char *path)
{
    char *name = sqlite3_mprintf("%s.can.lock", path);
    if (!name) { errno = ENOMEM; return -1; }
#ifdef _WIN32
    int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, NULL, 0);
    wchar_t *wide = size > 0 ? malloc((size_t)size * sizeof(*wide)) : NULL;
    if (!wide || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, wide, size)) {
        free(wide); sqlite3_free(name); errno = EINVAL; return -1;
    }
    HANDLE h = CreateFileW(wide, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD e = GetLastError();
    free(wide); sqlite3_free(name);
    if (h == INVALID_HANDLE_VALUE) { errno = e == ERROR_SHARING_VIOLATION ? EBUSY : EACCES; return -1; }
    int fd = _open_osfhandle((intptr_t)h, _O_BINARY);
    if (fd < 0) CloseHandle(h);
    return fd;
#else
    int fd = open(name, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    sqlite3_free(name);
    if (fd < 0) return -1;
    if (flock(fd, LOCK_EX | LOCK_NB) == 0) return fd;
    int e = errno;
    close(fd);
    errno = e == EWOULDBLOCK ? EBUSY : e;
    return -1;
#endif
}

static int open_garage(const char *path, sqlite3 **db)
{
    int rc = sqlite3_open_v2(path, db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX, NULL);
    if (rc != SQLITE_OK) return rc;
    sqlite3_busy_timeout(*db, 3000);
    return db_exec(*db,
        "CREATE TABLE IF NOT EXISTS can_local_active("
        "slot INTEGER PRIMARY KEY CHECK(slot=1),capture TEXT NOT NULL,initial_op TEXT NOT NULL)");
}

static int begin_record(Receiver *r, const char *vehicle, const char *job)
{
    const char *vals[] = {r->initial, r->key, vehicle, job, r->interface, r->started};
    int rc = db_exec(r->db, "BEGIN IMMEDIATE");
    if (rc == SQLITE_OK) rc = text_statement(r->db,
        "INSERT INTO operations(id,type,entity,parent,body) "
        "SELECT ?1,'capture',?2,'',json_object('vehicle',?3,'job',?4,'interface',?5,"
        "'started',?6,'name','CAN '||?6,'status','recording','frames',0,'chunks',0) "
        "WHERE EXISTS(SELECT 1 FROM current_records WHERE type='vehicle' AND entity=?3) AND "
        "(?4='' OR EXISTS(SELECT 1 FROM current_records WHERE type='job' AND entity=?4 AND body->>'$.vehicle'=?3))",
        6, vals);
    if (rc == SQLITE_OK && sqlite3_changes(r->db) != 1) rc = SQLITE_NOTFOUND;
    if (rc == SQLITE_OK) rc = text_statement(r->db, "INSERT INTO can_local_active VALUES(1,?1,?2)", 2,
        (const char *[]){r->key, r->initial});
    if (rc == SQLITE_OK) rc = db_exec(r->db, "COMMIT");
    if (rc != SQLITE_OK) db_exec(r->db, "ROLLBACK");
    return rc;
}

static int write_chunk(sqlite3 *db, const char *capture, int64_t seq, const char *array)
{
    char key[96], number[32];
    snprintf(key, sizeof(key), "%s-%" PRId64, capture, seq);
    snprintf(number, sizeof(number), "%" PRId64, seq);
    return text_statement(db, "INSERT INTO operations(id,type,entity,parent,body) VALUES("
        "?1,'chunk',?1,'',json_object('capture',?2,'seq',CAST(?3 AS INTEGER),'frames',json(?4)))", 4,
        (const char *[]){key, capture, number, array});
}

static int finish_record(sqlite3 *db, const char *capture, const char *parent, const char *status,
                         const char *message, int64_t frames, int64_t chunks)
{
    char op[40], ended[40], nf[32], nc[32];
    new_id(op, "canv-"); iso_now(ended);
    snprintf(nf, sizeof(nf), "%" PRId64, frames);
    snprintf(nc, sizeof(nc), "%" PRId64, chunks);
    int rc = text_statement(db, "INSERT INTO operations(id,type,entity,parent,body) SELECT ?1,'capture',?2,id,"
        "json_set(body,'$.status',?3,'$.ended',?4,'$.error',?5,'$.frames',CAST(?6 AS INTEGER),"
        "'$.chunks',CAST(?7 AS INTEGER)) FROM operations WHERE id=?8 AND entity=?2 AND type='capture'",
        8, (const char *[]){op,capture,status,ended,message,nf,nc,parent});
    if (rc == SQLITE_OK && sqlite3_changes(db) != 1) rc = SQLITE_NOTFOUND;
    if (rc == SQLITE_OK) rc = text_statement(db,
        "DELETE FROM can_local_active WHERE slot=1 AND capture=?1", 1, (const char *[]){capture});
    return rc;
}

static int reconcile(sqlite3 *db)
{
    int rc = db_exec(db, "BEGIN IMMEDIATE");
    sqlite3_stmt *st = NULL;
    if (rc == SQLITE_OK) rc = sqlite3_prepare_v2(db,
        "SELECT capture,initial_op,(SELECT count(*) FROM operations o,json_each(o.body,'$.frames') f "
        "WHERE o.type='chunk' AND o.body->>'$.capture'=capture AND json_type(f.value,'$.id')='integer'),"
        "(SELECT coalesce(max(o.body->>'$.seq')+1,0) FROM operations o WHERE o.type='chunk' "
        "AND o.body->>'$.capture'=capture) FROM can_local_active WHERE slot=1",
        -1, &st, NULL);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(st);
        if (rc == SQLITE_ROW) {
            const char *key = (const char *)sqlite3_column_text(st, 0);
            const char *op = (const char *)sqlite3_column_text(st, 1);
            int64_t count = sqlite3_column_int64(st, 2), seq = sqlite3_column_int64(st, 3);
            struct timespec t = wall();
            char marker[220];
            snprintf(marker, sizeof(marker), "[{\"ts\":\"%" PRId64 ".%09ld\",\"kind\":\"interrupted\","
                "\"message\":\"Receiver stopped before the recording was closed.\"}]", (int64_t)t.tv_sec,t.tv_nsec);
            rc = write_chunk(db, key, seq, marker);
            if (rc == SQLITE_OK) rc = finish_record(db, key, op, "interrupted", "Uncommitted frames are unknown.", count, seq + 1);
        } else if (rc == SQLITE_DONE) rc = SQLITE_OK;
    }
    sqlite3_finalize(st);
    if (rc == SQLITE_OK) rc = db_exec(db, "COMMIT");
    if (rc != SQLITE_OK) db_exec(db, "ROLLBACK");
    return rc;
}

int sc_can_recover(const char *dbpath)
{
    if (!dbpath) return 400;
    int lock = lock_garage(dbpath);
    if (lock < 0) return errno == EBUSY ? 409 : 500;
    sqlite3 *db = NULL;
    int rc = open_garage(dbpath, &db);
    if (rc == SQLITE_OK) rc = reconcile(db);
    sqlite3_close(db);
    sc_close(lock);
    return rc == SQLITE_OK ? 0 : 500;
}

static bool serial_name(const char *name)
{
#ifdef _WIN32
    return !strncmp(name, "COM", 3) && name[3] >= '1' && name[3] <= '9' &&
           strlen(name + 3) <= 5 && strspn(name + 3, "0123456789") == strlen(name + 3);
#else
    const char *suffix;
    if (strncmp(name, "ttyUSB", 6) == 0 || strncmp(name, "ttyACM", 6) == 0) {
        suffix = name + 6;
        return *suffix && strspn(suffix, "0123456789") == strlen(suffix);
    }
#ifdef __APPLE__
    if (!strncmp(name, "cu.usbserial", 12) || !strncmp(name, "cu.usbmodem", 11)) return true;
#endif
    return false;
#endif
}

static int serial_open(const char *path)
{
#ifdef _WIN32
    char target[40];
    if (!serial_name(path)) { errno = EINVAL; return -1; }
    snprintf(target, sizeof(target), "\\\\.\\%s", path);
    HANDLE h = CreateFileA(target, GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) { errno = ENODEV; return -1; }
    int fd = _open_osfhandle((intptr_t)h, _O_RDONLY | _O_BINARY);
    if (fd < 0) CloseHandle(h);
    return fd;
#else
    char resolved[PATH_MAX];
    if (!realpath(path, resolved) || strncmp(resolved, "/dev/", 5) || !serial_name(resolved + 5)) {
        errno = ENODEV;
        return -1;
    }
    return open(resolved, O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC | O_NOFOLLOW);
#endif
}

static int serial_configure(Receiver *r)
{
#ifdef _WIN32
    HANDLE h = (HANDLE)_get_osfhandle(r->fd);
    r->oldterm.DCBlength = sizeof(DCB);
    if (!GetCommState(h, &r->oldterm) || !GetCommTimeouts(h, &r->oldtimeouts)) return -1;
    DCB raw = r->oldterm;
    raw.fBinary = TRUE; raw.fNull = FALSE; raw.fInX = FALSE; raw.fOutX = FALSE; raw.fErrorChar = FALSE;
    COMMTIMEOUTS timeouts = r->oldtimeouts;
    timeouts.ReadIntervalTimeout = MAXDWORD;
    timeouts.ReadTotalTimeoutMultiplier = MAXDWORD;
    timeouts.ReadTotalTimeoutConstant = FLUSH_MS;
    if (!SetCommTimeouts(h, &timeouts)) return -1;
    if (!SetCommState(h, &raw)) { SetCommTimeouts(h, &r->oldtimeouts); return -1; }
#else
    struct stat st;
    if (fstat(r->fd, &st) < 0 || !S_ISCHR(st.st_mode) || tcgetattr(r->fd, &r->oldterm) < 0) return -1;
    struct termios raw = r->oldterm;
    cfmakeraw(&raw);
    raw.c_cflag |= CLOCAL | CREAD;
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(r->fd, TCSANOW, &raw) < 0) return -1;
#endif
    r->restore_term = true;
    return 0;
}

#ifdef __linux__
static bool can_ifindex(int fd, const char *name, unsigned *index)
{
    struct ifreq req = {0};
    if (strlen(name) >= IF_NAMESIZE) return false;
    memcpy(req.ifr_name, name, strlen(name) + 1);
    if (ioctl(fd, SIOCGIFHWADDR, &req) < 0 || req.ifr_hwaddr.sa_family != ARPHRD_CAN) return false;
    *index = if_nametoindex(name);
    return *index != 0;
}

static int socket_open(const char *name)
{
    int fd = socket(PF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW);
    if (fd < 0) return -1;
    unsigned index = 0;
    if (!can_ifindex(fd, name, &index)) { close(fd); errno = ENODEV; return -1; }
    struct ifreq req = {0};
    memcpy(req.ifr_name, name, strlen(name) + 1);
    if (ioctl(fd, SIOCGIFFLAGS, &req) < 0 || !(req.ifr_flags & IFF_UP)) { close(fd); errno = ENETDOWN; return -1; }
    int on = 1;
    can_err_mask_t mask = CAN_ERR_MASK;
    if (setsockopt(fd, SOL_CAN_RAW, CAN_RAW_FD_FRAMES, &on, sizeof(on)) < 0 && errno != ENOPROTOOPT) goto fail;
    if (setsockopt(fd, SOL_CAN_RAW, CAN_RAW_ERR_FILTER, &mask, sizeof(mask)) < 0 ||
        setsockopt(fd, SOL_SOCKET, SO_TIMESTAMPNS, &on, sizeof(on)) < 0 ||
        setsockopt(fd, SOL_SOCKET, SO_RXQ_OVFL, &on, sizeof(on)) < 0) goto fail;
    struct sockaddr_can addr = {.can_family = AF_CAN, .can_ifindex = (int)index};
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) return fd;
fail: {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
}
#endif

static void add_interface(sqlite3_str *s, bool *first, const char *prefix, const char *name, const char *kind)
{
    char id[PATH_MAX + 12];
    if (snprintf(id, sizeof(id), "%s%s", prefix, name) >= (int)sizeof(id)) return;
    if (!*first) sqlite3_str_appendchar(s, 1, ',');
    *first = false;
    sqlite3_str_appendall(s, "{\"id\":");
    quoted(s, id);
    sqlite3_str_appendall(s, ",\"label\":");
    quoted(s, name);
    sqlite3_str_appendall(s, ",\"kind\":");
    quoted(s, kind);
    sqlite3_str_appendchar(s, 1, '}');
}

static void append_interfaces(sqlite3_str *s)
{
    bool first = true;
    sqlite3_str_appendchar(s, 1, '[');
#ifdef __linux__
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    struct if_nameindex *ifs = if_nameindex();
    if (fd >= 0 && ifs) {
        for (struct if_nameindex *i = ifs; i->if_index; ++i) {
            unsigned idx;
            if (can_ifindex(fd, i->if_name, &idx)) add_interface(s, &first, "can:", i->if_name, "SocketCAN");
        }
    }
    if (ifs) if_freenameindex(ifs);
    if (fd >= 0) close(fd);
#endif
#ifdef _WIN32
    DWORD capacity = 65536;
    for (;;) {
        char *names = malloc(capacity);
        if (!names) break;
        if (QueryDosDeviceA(NULL, names, capacity)) {
            for (const char *name = names; *name; name += strlen(name) + 1)
                if (serial_name(name)) add_interface(s, &first, "slcan:", name, "SLCAN");
            free(names); break;
        }
        DWORD e = GetLastError(); free(names);
        if (e != ERROR_INSUFFICIENT_BUFFER || capacity > MAXDWORD/2) break;
        capacity *= 2;
    }
#else
    DIR *dd = opendir("/dev");
    if (dd) {
        struct dirent *de;
        while ((de = readdir(dd))) {
            if (serial_name(de->d_name)) {
                char path[PATH_MAX];
                snprintf(path, sizeof(path), "/dev/%s", de->d_name);
                add_interface(s, &first, "slcan:", path, "SLCAN");
            }
        }
        closedir(dd);
    }
#endif
    sqlite3_str_appendchar(s, 1, ']');
}

int sc_can_interfaces(char **json)
{
    sqlite3_str *s = sqlite3_str_new(NULL);
    sqlite3_str_appendall(s, "{\"interfaces\":");
    append_interfaces(s);
    sqlite3_str_appendchar(s, 1, '}');
    return emit(s, json);
}

static int status_locked(char **json)
{
    Receiver *r = receiver;
    sqlite3_str *s = sqlite3_str_new(NULL);
    if (r) sc_lock(&r->state);
    sqlite3_str_appendf(s, "{\"active\":%s,\"capture\":", r && r->active ? "true" : "false");
    quoted(s, r ? r->key : "");
    sqlite3_str_appendall(s, ",\"interface\":");
    quoted(s, r ? r->interface : "");
    sqlite3_str_appendall(s, ",\"status\":");
    quoted(s, r ? r->terminal : "idle");
    sqlite3_str_appendall(s, ",\"error\":");
    quoted(s, r ? r->error : "");
    sqlite3_str_appendf(s, ",\"frames\":%lld,\"chunks\":%lld,\"interfaces\":",
                       (long long)(r ? r->saved_frames : 0), (long long)(r ? r->saved_chunks : 0));
    if (r) sc_unlock(&r->state);
    append_interfaces(s);
    sqlite3_str_appendchar(s, 1, '}');
    return emit(s, json);
}

int sc_can_status(char **json)
{
    sc_lock(&manager);
    int rc = status_locked(json);
    sc_unlock(&manager);
    return rc;
}

static bool flush_batch(Receiver *r)
{
    if (!r->batch_records) return true;
    r->batch[r->batch_len] = ']';
    r->batch[r->batch_len + 1] = 0;
    int rc = write_chunk(r->db, r->key, r->saved_chunks, r->batch);
    if (rc != SQLITE_OK) return false;
    sc_lock(&r->state);
    r->saved_frames += r->batch_frames;
    ++r->saved_chunks;
    sc_unlock(&r->state);
    r->batch_len = r->batch_records = r->batch_frames = 0;
    return true;
}

static bool append_item(Receiver *r, const char *json, bool frame)
{
    size_t n = strlen(json);
    if (n >= RECORD_SPACE) return false;
    if (r->batch_records == BATCH_RECORDS && !flush_batch(r)) return false;
    r->batch[r->batch_len++] = r->batch_records ? ',' : '[';
    memcpy(r->batch + r->batch_len, json, n);
    r->batch_len += n;
    ++r->batch_records;
    if (frame) ++r->batch_frames;
    return true;
}

static bool add_marker(Receiver *r, const char *kind, const char *message, int64_t count)
{
    struct timespec t = wall();
    char line[RECORD_SPACE], number[48] = "";
    if (count >= 0) snprintf(number, sizeof(number), ",\"count\":%" PRId64, count);
    /* Kind and message are fixed literals from the receiver, never serial data. */
    int n = snprintf(line, sizeof(line), "{\"ts\":\"%" PRId64 ".%09ld\",\"kind\":\"%s\",\"message\":\"%s\"%s}",
                     (int64_t)t.tv_sec, t.tv_nsec, kind, message, number);
    return n >= 0 && n < (int)sizeof(line) && append_item(r, line, false);
}

static bool add_frame(Receiver *r, const ScCanFrame *f, struct timespec ts, bool kernel)
{
    char line[RECORD_SPACE];
    return sc_can_frame_json(line, sizeof(line), f, (int64_t)ts.tv_sec, ts.tv_nsec, kernel) >= 0 && append_item(r, line, true);
}

static bool serial_bytes(Receiver *r, const unsigned char *bytes, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned char c = bytes[i];
        if (c == '\r' || c == '\n' || c == '\a') {
            if (r->line_len || r->oversize) {
                ScCanFrame f;
                if (!r->oversize && sc_slcan_parse(r->line, r->line_len, &f)) {
                    if (!add_frame(r, &f, wall(), false)) return false;
                } else if (!r->oversize && r->line_len == 3 && r->line[0] == 'F' &&
                           memchr("0123456789abcdefABCDEF", r->line[1], 22) &&
                           memchr("0123456789abcdefABCDEF", r->line[2], 22)) {
                    char digits[] = {r->line[1], r->line[2], 0}, text[80];
                    unsigned flags = (unsigned)strtoul(digits, NULL, 16);
                    snprintf(text, sizeof(text), "Adapter status F%02X.", flags);
                    if (!add_marker(r, flags & 8 ? "dropped" : "adapter_status", text, -1)) return false;
                } else if (!add_marker(r, "malformed", "Unrecognized SLCAN record.", 1)) return false;
            }
            if (c == '\a' && !add_marker(r, "adapter_status", "Adapter reported an error.", -1)) return false;
            r->line_len = 0;
            r->oversize = false;
        } else if (r->line_len < sizeof(r->line)) r->line[r->line_len++] = (char)c;
        else r->oversize = true;
    }
    return true;
}

#ifdef __linux__
static int receive_can(Receiver *r)
{
    struct canfd_frame raw;
    struct iovec iov = {&raw, sizeof(raw)};
    union { struct cmsghdr align; unsigned char b[CMSG_SPACE(sizeof(struct timespec)) + CMSG_SPACE(sizeof(uint32_t))]; } ancillary;
    struct msghdr msg = {.msg_iov = &iov, .msg_iovlen = 1, .msg_control = &ancillary, .msg_controllen = sizeof(ancillary)};
    ssize_t n = recvmsg(r->fd, &msg, MSG_DONTWAIT);
    if (n < 0) return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK ? 1 : -1;
    if (n == 0) return -1;
    bool stamped = false;
    struct timespec ts = wall();
    for (struct cmsghdr *c = CMSG_FIRSTHDR(&msg); c; c = CMSG_NXTHDR(&msg, c)) {
        if (c->cmsg_level != SOL_SOCKET) continue;
        if (c->cmsg_type == SO_TIMESTAMPNS && c->cmsg_len >= CMSG_LEN(sizeof(ts))) {
            memcpy(&ts, CMSG_DATA(c), sizeof(ts));
            stamped = true;
        } else if (c->cmsg_type == SO_RXQ_OVFL && c->cmsg_len >= CMSG_LEN(sizeof(uint32_t))) {
            uint32_t total;
            memcpy(&total, CMSG_DATA(c), sizeof(total));
            uint32_t missed = total - r->overflow;
            r->overflow = total;
            if (missed && !add_marker(r, "dropped", "Kernel receive queue overflow.", missed)) return 0;
        }
    }
    ScCanFrame f;
    if ((msg.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) || !sc_socketcan_parse(&raw, (size_t)n, &f))
        return add_marker(r, "malformed", "Truncated or unsupported CAN record.", 1);
    if (!add_frame(r, &f, ts, stamped)) return 0;
    if (f.error && (f.id & CAN_ERR_CRTL) && f.length >= 2 && (f.data[1] & CAN_ERR_CRTL_RX_OVERFLOW))
        return add_marker(r, "dropped", "CAN controller receive buffer overflow.", -1);
    return 1;
}
#endif

static int receive_one(Receiver *r)
{
    if (r->serial) {
        unsigned char buf[4096];
#ifdef _WIN32
        HANDLE h = (HANDLE)_get_osfhandle(r->fd);
        DWORD errors = 0, n = 0;
        COMSTAT stats;
        if (!ClearCommError(h, &errors, &stats)) return -1;
        if ((errors & (CE_RXOVER | CE_OVERRUN)) && !add_marker(r, "dropped", "Serial receiver reported overrun.", -1)) return 0;
        if ((errors & (CE_BREAK | CE_FRAME | CE_RXPARITY)) &&
            !add_marker(r, "read_error", "Serial receiver reported a framing or line error.", -1)) return 0;
        if (!ReadFile(h, buf, sizeof(buf), &n, NULL)) return -1;
        return !n || serial_bytes(r, buf, (size_t)n);
#else
        ssize_t n = read(r->fd, buf, sizeof(buf));
        if (n > 0) return serial_bytes(r, buf, (size_t)n);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return 1;
        return -1;
#endif
    }
#ifdef __linux__
    return receive_can(r);
#else
    return -1;
#endif
}

static void release_handles(Receiver *r)
{
    if (r->restore_term && r->fd >= 0) {
#ifdef _WIN32
        HANDLE h = (HANDLE)_get_osfhandle(r->fd);
        SetCommState(h, &r->oldterm); SetCommTimeouts(h, &r->oldtimeouts);
#else
        tcsetattr(r->fd, TCSANOW, &r->oldterm);
#endif
    }
    if (r->fd >= 0) sc_close(r->fd);
    if (r->db) sqlite3_close(r->db);
    if (r->lock_fd >= 0) sc_close(r->lock_fd);
    r->fd = r->lock_fd = -1;
    r->db = NULL;
}

static void end_recording(Receiver *r, const char *status, const char *message)
{
    char detail[256];
    snprintf(detail, sizeof(detail), "%s", message);
    int rc = db_exec(r->db, "BEGIN IMMEDIATE");
    if (rc == SQLITE_OK) rc = finish_record(r->db, r->key, r->initial, status, detail, r->saved_frames, r->saved_chunks);
    if (rc == SQLITE_OK) rc = db_exec(r->db, "COMMIT");
    if (rc != SQLITE_OK) {
        snprintf(detail, sizeof(detail), "Recording could not be closed: %.190s", sqlite3_errmsg(r->db));
        db_exec(r->db, "ROLLBACK");
        status = "failed";
    }
    release_handles(r);
    sc_lock(&r->state);
    snprintf(r->terminal, sizeof(r->terminal), "%s", status);
    snprintf(r->error, sizeof(r->error), "%s", detail);
    r->active = false;
    sc_unlock(&r->state);
}

#ifdef _WIN32
static DWORD WINAPI run_receiver(void *arg)
#else
static void *run_receiver(void *arg)
#endif
{
    Receiver *r = arg;
    const char *status = "stopped", *message = "";
    int64_t next_flush = monotonic_ms() + FLUSH_MS;
    bool saved = true;
    while (!atomic_load(&r->stop)) {
        int64_t now = monotonic_ms();
        if (now >= next_flush) {
            if (!flush_batch(r)) { saved = false; break; }
            next_flush = now + FLUSH_MS;
        }
#ifndef _WIN32
        struct pollfd p = {.fd = r->fd, .events = POLLIN};
        int n = poll(&p, 1, (int)(next_flush - now));
        if (n < 0 && errno == EINTR) continue;
        if (!n) continue;
        if (n < 0 || (p.revents & POLLNVAL)) {
            status = "failed";
            message = "Receiver could not read the interface.";
            saved = add_marker(r, "read_error", message, -1);
            break;
        }
        if (p.revents & POLLIN)
#endif
        {
            int result = receive_one(r);
            if (result > 0) continue;
            if (!result) { saved = false; break; }
        }
        status = "disconnected";
        message = "Interface disconnected or went down.";
        saved = add_marker(r, "disconnect", message, -1);
        break;
    }
    if (saved && (r->line_len || r->oversize)) saved = add_marker(r, "malformed", "Incomplete final SLCAN record.", 1);
    if (saved) saved = flush_batch(r);
    if (!saved) {
        status = "failed";
        message = "A capture batch could not be saved. Only committed batches are available.";
    }
    end_recording(r, status, message);
    return 0;
}

/* Called only by the control thread with manager held. A joined thread cannot be joined twice. */
static bool joined;
static void join_receiver(void)
{
    if (!joined) { sc_join(receiver->thread); joined = true; }
}

static void free_receiver(void)
{
    join_receiver();
    sc_mutex_destroy(&receiver->state);
    free(receiver);
    receiver = NULL;
}

static int start_locked(const char *path, const char *vehicle, const char *job, const char *interface, int testfd, char **json)
{
    if (!path || !vehicle || !*vehicle || !interface || strlen(interface) >= PATH_MAX ||
        strlen(vehicle) > 1024 || (job && strlen(job) > 1024))
        return problem(json, 400, "Select a vehicle and CAN interface.");
    if (!job) job = "";
    if (receiver) {
        sc_lock(&receiver->state);
        bool active = receiver->active;
        sc_unlock(&receiver->state);
        if (active) return problem(json, 409, "A CAN capture is already recording.");
        free_receiver();
    }
    Receiver *r = calloc(1, sizeof(*r));
    if (!r) return problem(json, 500, "Insufficient memory for capture.");
    r->fd = r->lock_fd = -1;
    int result = 500;
    const char *reason = "Could not open the garage database.";
    r->lock_fd = lock_garage(path);
    if (r->lock_fd < 0) {
        result = errno == EBUSY ? 409 : 500;
        reason = "Cannot obtain the garage receiver lock.";
        goto fail;
    }
    if (open_garage(path, &r->db) != SQLITE_OK || reconcile(r->db) != SQLITE_OK) goto fail;
    if (testfd >= 0 || !strncmp(interface, "slcan:", 6)) {
        r->serial = true;
#ifdef _WIN32
        r->fd = serial_open(interface + 6);
#else
        r->fd = testfd >= 0 ? fcntl(testfd, F_DUPFD_CLOEXEC, 3) : serial_open(interface + 6);
#endif
        if (r->fd < 0 || serial_configure(r) < 0) {
            result = 400; reason = "Cannot open the selected serial CAN adapter for reading.";
            goto fail;
        }
    }
#ifdef __linux__
    else if (!strncmp(interface, "can:", 4)) {
        r->fd = socket_open(interface + 4);
        if (r->fd < 0) {
            result = 400;
            reason = errno == ENETDOWN ? "The selected CAN interface is down." : "Cannot open the selected CAN interface for reading.";
            goto fail;
        }
    }
#endif
    else { result = 400; reason = "Unsupported capture interface."; goto fail; }
    new_id(r->key, "can-"); new_id(r->initial, "canv-");
    iso_now(r->started);
    snprintf(r->interface, sizeof(r->interface), "%s", interface);
    int rc = begin_record(r, vehicle, job);
    if (rc != SQLITE_OK) {
        result = rc == SQLITE_NOTFOUND ? 404 : 500;
        reason = rc == SQLITE_NOTFOUND ? "Vehicle or repair job not found for this capture." : "Could not save the start of this capture.";
        goto fail;
    }
    if (sc_mutex_init(&r->state) != 0) {
        reason = "Could not initialize the receiver.";
        goto fail; /* durable active entry is reconciled on next open */
    }
    r->active = true;
    strcpy(r->terminal, "recording");
    atomic_init(&r->stop, false);
#ifdef _WIN32
    r->thread = CreateThread(NULL, 0, run_receiver, r, 0, NULL);
    if (!r->thread)
#else
    if (pthread_create(&r->thread, NULL, run_receiver, r) != 0)
#endif
    {
        end_recording(r, "failed", "Could not start the receiver thread.");
        sc_mutex_destroy(&r->state);
        reason = "Could not start the receiver thread.";
        goto fail;
    }
    receiver = r;
    joined = false;
    return status_locked(json);
fail:
    release_handles(r);
    free(r);
    return problem(json, result, reason);
}

int sc_can_start(const char *dbpath, const char *vehicle, const char *job, const char *interface, char **json)
{
    sc_lock(&manager);
    int rc = start_locked(dbpath, vehicle, job, interface, -1, json);
    sc_unlock(&manager);
    return rc;
}

#ifdef SCHEDULE_CAN_TEST
int sc_can_test_serial(const char *dbpath, const char *vehicle, int fd, char **json)
{
    sc_lock(&manager);
    int rc = start_locked(dbpath, vehicle, "", "slcan:synthetic-pty", fd, json);
    sc_unlock(&manager);
    return rc;
}
#endif

int sc_can_stop(char **json)
{
    sc_lock(&manager);
    if (receiver) { atomic_store(&receiver->stop, true); join_receiver(); }
    int rc = status_locked(json);
    sc_unlock(&manager);
    return rc;
}

void sc_can_shutdown(void)
{
    sc_lock(&manager);
    if (receiver) { atomic_store(&receiver->stop, true); free_receiver(); }
    sc_unlock(&manager);
}
