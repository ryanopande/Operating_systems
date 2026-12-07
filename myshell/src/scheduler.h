// scheduler.h: the single simulated CPU and its waiting queue

#ifndef SCHEDULER_H
#define SCHEDULER_H

#include "task.h"

// start the scheduler thread; returns 0 on success, -1 on failure
int scheduler_start(void);

// add a request to the waiting queue, preempting the running program if the
// rules ask for it; returns 0 on success, -1 when memory runs out
int scheduler_submit(session *owner, const char *line, line_kind kind,
    int burst);

// remove every task of a client that left, killing what it was running
void scheduler_cancel_client(session *owner);

// kill every process still held by a task, used when the server stops
void scheduler_shutdown(void);

#endif
