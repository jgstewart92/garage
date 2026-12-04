#ifndef SCHEDULE_CAN_FRAME_H
#define SCHEDULE_CAN_FRAME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t id;
    uint8_t data[64], length, dlc, flags;
    bool extended, fd, rtr, error;
    int adapter_ms; /* -1 when the serial record carries no adapter clock. */
} ScCanFrame;

bool sc_slcan_parse(const char *record, size_t length, ScCanFrame *frame);
int sc_can_frame_json(char *out, size_t size, const ScCanFrame *frame,
                      int64_t sec, long nsec, bool kernel_clock);
#ifdef __linux__
bool sc_socketcan_parse(const void *record, size_t length, ScCanFrame *frame);
#endif

#endif
