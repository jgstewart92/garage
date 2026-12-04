#ifndef SCHEDULE_CAN_CAPTURE_H
#define SCHEDULE_CAN_CAPTURE_H

/* All result strings use malloc/free. Start and stop each operate one receiver. */
int sc_can_recover(const char *dbpath);
int sc_can_start(const char *dbpath, const char *vehicle, const char *job,
                 const char *interface, char **json);
int sc_can_stop(char **json);
int sc_can_status(char **json);
int sc_can_interfaces(char **json);
void sc_can_shutdown(void);

#ifdef SCHEDULE_CAN_TEST
int sc_can_test_serial(const char *dbpath, const char *vehicle, int fd, char **json);
#endif

#endif
