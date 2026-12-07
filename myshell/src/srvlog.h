// srvlog.h: the server console log, in the format of the Phase 4 screenshots

#ifndef SRVLOG_H
#define SRVLOG_H

#include <stddef.h>

// life-cycle events of a task, each printed with its own color
typedef enum
{
    EV_CREATED,
    EV_STARTED,
    EV_WAITING,
    EV_RUNNING,
    EV_ENDED,
    EV_KILLED
} task_event;

// print the start-up banner and decide whether colors are used
void srvlog_banner(void);

// "[id]<<< text": something the server says about client id
void srvlog_client(int id, const char *text);

// "[id]>>> command": a command received from client id
void srvlog_command(int id, const char *command);

// "[id]<<< N bytes sent": size of the output delivered for one task
void srvlog_bytes(int id, size_t bytes);

// "(id)--- event (remaining)": a task changed state
void srvlog_task(int id, task_event event, int remaining);

// the highlighted execution summary, e.g. "(0)-P1-(3)-P2-(6)"
void srvlog_summary(const char *timeline);

// a server-side failure: "[ERROR] what: detail"
void srvlog_error(const char *what, const char *detail);

// a client's command failed: "[ERROR] [Client #id - ip:port] message"
// the Phase 3 format, kept because the Phase 3 feedback asks for this line
void srvlog_command_error(int id, const char *ip, int port, const char *message);

#endif
