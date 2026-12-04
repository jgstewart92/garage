#include "frame.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#ifdef __linux__
#include <linux/can.h>
#endif

static bool hex_number(const char *s, size_t n, uint32_t *result)
{
    uint32_t v = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c >= '0' && c <= '9') v = v * 16 + c - '0';
        else if (c >= 'A' && c <= 'F') v = v * 16 + c - 'A' + 10;
        else if (c >= 'a' && c <= 'f') v = v * 16 + c - 'a' + 10;
        else return false;
    }
    *result = v;
    return true;
}

bool sc_slcan_parse(const char *record, size_t available, ScCanFrame *frame)
{
    if (!record || !frame || !available || !strchr("tTrR", record[0]) || record[0] == 0) return false;
    ScCanFrame f = {.extended = record[0] == 'T' || record[0] == 'R',
                    .rtr = record[0] == 'r' || record[0] == 'R', .adapter_ms = -1};
    size_t digits = f.extended ? 8 : 3;
    size_t header = 2 + digits;
    if (available < header || !hex_number(record + 1, digits, &f.id) ||
        f.id > (f.extended ? 0x1fffffffu : 0x7ffu)) return false;
    char d = record[header - 1];
    if (d < '0' || d > '8') return false;
    f.dlc = (uint8_t)(d - '0');
    f.length = f.rtr ? 0 : f.dlc;
    size_t end = header + 2 * (size_t)f.length;
    if (available != end && available != end + 4) return false;
    for (unsigned i = 0; i < f.length; i++) {
        uint32_t v;
        if (!hex_number(record + header + 2 * i, 2, &v)) return false;
        f.data[i] = (uint8_t)v;
    }
    if (available != end) {
        uint32_t ms;
        if (!hex_number(record + end, 4, &ms)) return false;
        f.adapter_ms = (int)ms;
    }
    *frame = f;
    return true;
}

#ifdef __linux__
bool sc_socketcan_parse(const void *record, size_t length, ScCanFrame *frame)
{
    if (!record || !frame || (length != CAN_MTU && length != CANFD_MTU)) return false;
    struct canfd_frame raw = {0};
    memcpy(&raw, record, length);
    ScCanFrame f = {.extended = !!(raw.can_id & CAN_EFF_FLAG), .fd = length == CANFD_MTU,
                    .rtr = !!(raw.can_id & CAN_RTR_FLAG), .error = !!(raw.can_id & CAN_ERR_FLAG),
                    .adapter_ms = -1};
    if (raw.len > (f.fd ? 64 : 8) || (f.fd && f.rtr)) return false;
    f.id = raw.can_id & (f.extended || f.error ? CAN_EFF_MASK : CAN_SFF_MASK);
    f.length = f.rtr ? 0 : raw.len;
    memcpy(f.data, raw.data, f.length);
    if (f.fd) {
        static const uint8_t lengths[16] = {0,1,2,3,4,5,6,7,8,12,16,20,24,32,48,64};
        f.flags = raw.flags;
        while (lengths[f.dlc] < f.length) f.dlc++;
    } else {
        struct can_frame classic;
        memcpy(&classic, record, sizeof(classic));
        f.dlc = classic.len == 8 && classic.len8_dlc > 8 && classic.len8_dlc <= 15
            ? classic.len8_dlc : classic.len;
    }
    *frame = f;
    return true;
}
#endif

int sc_can_frame_json(char *out, size_t size, const ScCanFrame *f,
                      int64_t sec, long nsec, bool kernel_clock)
{
    static const char hex[] = "0123456789ABCDEF";
    char bytes[129], adapter[40] = "";
    if (nsec < 0 || nsec >= 1000000000L || f->length > 64) return -1;
    for (unsigned i = 0; i < f->length; i++) {
        bytes[2 * i] = hex[f->data[i] >> 4];
        bytes[2 * i + 1] = hex[f->data[i] & 15];
    }
    bytes[2 * f->length] = 0;
    if (f->adapter_ms >= 0) snprintf(adapter, sizeof(adapter), ",\"adapterMs\":%d", f->adapter_ms);
    int n = snprintf(out, size, "{\"ts\":\"%" PRId64 ".%09ld\",\"clock\":\"%s\",\"id\":%" PRIu32
        ",\"ext\":%s,\"fd\":%s,\"rtr\":%s,\"err\":%s,\"flags\":%u,\"dlc\":%u,\"len\":%u,\"data\":\"%s\"%s}",
        sec, nsec, kernel_clock ? "kernel" : "host", f->id, f->extended ? "true" : "false",
        f->fd ? "true" : "false", f->rtr ? "true" : "false", f->error ? "true" : "false",
        f->flags, f->dlc, f->length, bytes, adapter);
    return n < 0 || (size_t)n >= size ? -1 : n;
}
