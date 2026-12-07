// runner.h: the child process that executes one task, and its job control

#ifndef RUNNER_H
#define RUNNER_H

#include <sys/types.h>

// what the runner process tells the server through its exit status
enum
{
    RUN_OK           = 0,
    RUN_FAILED       = 1,
    RUN_PARSE_ERROR  = 2,
    RUN_START_FAILED = 3,
    RUN_EXIT         = 4,
    RUN_EMPTY        = 5
};

// start `line` in a new process group; *out_fd receives its stdout and stderr
// returns the runner's pid, or -1 with errno set
pid_t runner_start(const char *line, int *out_fd);

// freeze the whole group; returns 1 if the runner turned out to have ended,
// in which case *status holds its wait status
int runner_pause(pid_t pid, int *status);

// let a paused group continue from where it stopped
void runner_resume(pid_t pid);

// returns 1 and fills *status once the runner has ended, otherwise 0
int runner_poll(pid_t pid, int *status);

// kill the whole group and collect the runner
void runner_kill(pid_t pid);

// the RUN_* code carried by a wait status
int runner_code(int status);

#endif
