// task.h: what the server keeps about a connected client and about one request

#ifndef TASK_H
#define TASK_H

#include <stddef.h>
#include <sys/types.h>

// how much of a task's output is kept to explain a failure in the server log
#define ERROR_HEAD_SIZE 256

// how a received line is treated
typedef enum
{
    LINE_EXIT,    // end this client's session
    LINE_SHELL,   // shell command: priority, never preempted
    LINE_PROGRAM  // program: scheduled with quanta, can be paused
} line_kind;

// one connected client, shared by its own thread and by its queued tasks
typedef struct session
{
    int fd;    // socket of this client
    int id;    // client number shown in the log
    int refs;  // owners left; the socket is closed when it reaches 0
    char ip[16];  // peer address as text, "255.255.255.255" at most
    int port;
} session;

// one request waiting for, or using, the simulated CPU
typedef struct task
{
    session *owner;      // client that sent it
    char *line;          // the command line, owned by the task
    line_kind kind;
    int burst;           // estimated run time in seconds, -1 for shell tasks
    long run_ms;         // CPU time received so far
    int turns;           // execution turns already finished
    pid_t pid;           // runner process (also its process group), 0 if none
    int out_fd;          // read end of the runner's output pipe, -1 if none
    size_t bytes_sent;   // output delivered to the client so far
    char head[ERROR_HEAD_SIZE]; // first bytes of the output, for error logging
    size_t head_len;
    int cancelled;       // set when the client is gone
    int preempt;         // set when the running turn must stop early
    long slice_start;    // when the current turn began (ms)
    struct task *next;   // next task in arrival order
} task;

// create a session with one reference, or NULL when memory runs out
session *session_new(int fd, int id, const char *ip, int port);

// add an owner to the session
void session_retain(session *s);

// drop an owner; the last one closes the socket and frees the session
void session_release(session *s);

// decide what a line is and, for a program, estimate its burst in seconds
line_kind classify_line(const char *line, int *burst);

// create a task for `line`, taking a reference on its owner
task *task_new(session *owner, const char *line, line_kind kind, int burst);

// free a task and drop its reference on the owner
void task_free(task *t);

#endif
