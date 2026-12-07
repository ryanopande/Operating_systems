#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "net.h"
#include "policy.h"
#include "runner.h"
#include "scheduler.h"
#include "srvlog.h"
#include "timeline.h"

#define TICK_MS 50      // longest the scheduler sleeps between checks
#define CHUNK_SIZE 4096 // output bytes forwarded in one message

// why a turn ended
typedef enum
{
    TURN_FINISHED,  // the process exited
    TURN_EXPIRED,   // the quantum was used up
    TURN_PREEMPTED, // a higher priority arrival took the CPU
    TURN_CANCELLED  // the client disconnected
} turn_result;

// the queue and the task pointers are shared by all threads: touch them, the
// cancelled/preempt flags and the timeline only while holding queue_lock
static pthread_mutex_t queue_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t queue_filled = PTHREAD_COND_INITIALIZER;
static task *queue_head = NULL;  // all unfinished tasks, in arrival order
static task *current = NULL;     // task holding the CPU
static task *last_run = NULL;    // task that had the previous turn
static task *next_forced = NULL; // newcomer that preempted, to run next

// a byte written here interrupts the scheduler's poll()
static int wake_fds[2];

// ---- small helpers ----

// monotonic clock in ms: unaffected by changes to the wall clock
static long now_ms(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1000L + now.tv_nsec / 1000000L;
}

// make a running turn look at its flags now instead of at the next tick
static void wake_scheduler(void)
{
    // a full pipe already holds a wake-up, so a failed write loses nothing
    if (write(wake_fds[1], "w", 1) < 0)
        return;
}

// empty the wake pipe; one look at the flags covers every pending byte
static void drain_wake_pipe(void)
{
    char buf[64];

    while (read(wake_fds[0], buf, sizeof buf) > 0)
        ;
}

// close the output pipe if it is still open, then free the task
static void discard_task(task *t)
{
    if (t->out_fd >= 0)
        close(t->out_fd);
    task_free(t);
}

// ---- the queue (queue_lock held) ----

// append at the tail, which keeps the list in arrival order
static void queue_append(task *t)
{
    task **link = &queue_head;

    while (*link != NULL)
        link = &(*link)->next;
    *link = t;
}

// unlink a task and forget every pointer to it
static void queue_remove(task *t)
{
    task **link = &queue_head;

    while (*link != NULL && *link != t)
        link = &(*link)->next;
    if (*link == t)
        *link = t->next;

    // none of these may keep pointing at memory about to be freed
    if (current == t)
        current = NULL;
    if (last_run == t)
        last_run = NULL;
    if (next_forced == t)
        next_forced = NULL;
}

// remove a task for good; an empty queue ends the batch and prints it
static void retire(task *t)
{
    queue_remove(t);
    if (queue_head == NULL)
        timeline_close();
}

// ---- output forwarding (scheduler thread) ----

// has the client of this task gone away?
static int is_cancelled(task *t)
{
    int cancelled;

    pthread_mutex_lock(&queue_lock);
    cancelled = t->cancelled;
    pthread_mutex_unlock(&queue_lock);
    return cancelled;
}

// send one piece of output; a client that cannot take it is cancelled
static void forward(task *t, const char *data, size_t len)
{
    // fails when the client left, or stopped reading past the send timeout
    if (send_message(t->owner->fd, data, len) < 0)
    {
        pthread_mutex_lock(&queue_lock);
        t->cancelled = 1;
        pthread_mutex_unlock(&queue_lock);
        return;
    }
    // keep the start of the output: if the command failed, it is the error message
    if (t->head_len < ERROR_HEAD_SIZE - 1)
    {
        size_t room = ERROR_HEAD_SIZE - 1 - t->head_len;
        size_t keep = len < room ? len : room;

        memcpy(t->head + t->head_len, data, keep);
        t->head_len += keep;
        t->head[t->head_len] = '\0';
    }
    t->bytes_sent += len;
}

// forward at most one chunk; returns 1 when something was read
static int forward_chunk(task *t)
{
    char buf[CHUNK_SIZE];
    ssize_t n;

    if (t->out_fd < 0)
        return 0;

    // the pipe is non-blocking: nothing to read just returns -1 (EAGAIN)
    n = read(t->out_fd, buf, sizeof buf);
    if (n > 0)
    {
        forward(t, buf, (size_t)n);
        return 1;
    }

    // end of file: stop polling it, or poll() would return at once forever
    if (n == 0)
    {
        close(t->out_fd);
        t->out_fd = -1;
    }
    return 0;
}

// forward everything that is already sitting in the pipe
static void drain_output(task *t)
{
    while (!is_cancelled(t) && forward_chunk(t))
        ;
}

// ---- one execution turn (scheduler thread) ----

// wait until there is output, a wake-up, or the timeout passes
static void wait_for_events(task *t, long timeout_ms)
{
    struct pollfd fds[2];

    // slot 0 is the program's output (poll() ignores a negative descriptor)
    fds[0].fd = t->out_fd;
    fds[0].events = POLLIN;
    fds[0].revents = 0;

    // slot 1 is written to when something arrives or a client leaves
    fds[1].fd = wake_fds[0];
    fds[1].events = POLLIN;
    fds[1].revents = 0;

    if (poll(fds, 2, (int)timeout_ms) <= 0)
        return;
    if (fds[1].revents & POLLIN)
        drain_wake_pipe();
    if (fds[0].revents & (POLLIN | POLLHUP))
        forward_chunk(t);
}

// read the flags other threads set on the running task
static void read_flags(task *t, int *cancelled, int *preempt)
{
    pthread_mutex_lock(&queue_lock);
    *cancelled = t->cancelled;
    *preempt = t->preempt;
    pthread_mutex_unlock(&queue_lock);
}

// supervise the running task until something ends its turn
static turn_result watch_task(task *t, int *status)
{
    long limit = turn_limit(t);
    long left;
    int cancelled;
    int preempt;

    for (;;)
    {
        // a client that left outranks everything else
        read_flags(t, &cancelled, &preempt);
        if (cancelled)
            return TURN_CANCELLED;

        // finishing wins over preemption and expiry
        if (runner_poll(t->pid, status))
            return TURN_FINISHED;
        if (preempt)
            return TURN_PREEMPTED;

        // sleep until the quantum ends, but never longer than one tick
        left = limit == 0 ? TICK_MS : t->slice_start + limit - now_ms();
        if (left <= 0)
            return TURN_EXPIRED;
        wait_for_events(t, left < TICK_MS ? left : TICK_MS);
    }
}

// start the process on the first turn, continue it on later ones
static int dispatch(task *t)
{
    int left = remaining_seconds(t, t->run_ms);
    pid_t pid;

    // it already exists, stopped where its last turn ended
    if (t->pid > 0)
    {
        srvlog_task(t->owner->id, EV_RUNNING, left);
        runner_resume(t->pid);
        return 0;
    }

    srvlog_task(t->owner->id, EV_STARTED, left);
    pid = runner_start(t->line, &t->out_fd);
    if (pid < 0)
    {
        srvlog_error("cannot run command", strerror(errno));
        return -1;
    }

    // other threads read pid to kill it, so publish it under the lock
    pthread_mutex_lock(&queue_lock);
    t->pid = pid;
    pthread_mutex_unlock(&queue_lock);
    return 0;
}

// ---- how a turn ends (scheduler thread) ----

// send the message that replaces missing output when a command failed
// returns 1 when the line turned out to be "exit"
static int send_failure_text(task *t, int code, int started)
{
    static const char no_start[] = "Server error: cannot run command.\n";
    static const char no_text[] = "Command execution failed.\n";

    if (!started)
        forward(t, no_start, sizeof no_start - 1);
    else if ((code == RUN_PARSE_ERROR || code == RUN_START_FAILED) &&
        t->bytes_sent == 0)
        forward(t, no_text, sizeof no_text - 1);
    return started && code == RUN_EXIT;
}

// log the first line of the output as an [ERROR] when the command failed
// it counts as failed when the line could not be parsed or started, or when it
// exited with an error status and printed something (that text is the message);
// a silent failure such as "grep nomatch file" is not an error to report
static void log_failure(const task *t, int code)
{
    char message[ERROR_HEAD_SIZE];
    size_t len;

    if (code != RUN_PARSE_ERROR && code != RUN_START_FAILED &&
        !(code == RUN_FAILED && t->bytes_sent > 0))
        return;

    // one log line: the first line of the output only
    len = strcspn(t->head, "\n");
    memcpy(message, t->head, len);
    message[len] = '\0';
    srvlog_command_error(t->owner->id, t->owner->ip, t->owner->port, message);
}

// the task is over: log it, take it off the queue and close the reply
static void finish_task(task *t, int code, int started)
{
    session *owner = t->owner;
    int quit = send_failure_text(t, code, started);

    // keep the session alive until the end-of-reply message has been sent
    session_retain(owner);

    // leave the queue before the client learns it is done, so that its next
    // command cannot arrive while this one still looks unfinished
    pthread_mutex_lock(&queue_lock);
    if (started)
        log_failure(t, code);
    srvlog_bytes(owner->id, t->bytes_sent);
    srvlog_task(owner->id, EV_ENDED, t->kind == LINE_SHELL ? -1 : 0);
    timeline_add(owner->id, now_ms());

    // it ended before it could be preempted, so nobody is owed the CPU
    if (t->kind == LINE_PROGRAM)
        next_forced = NULL;
    retire(t);
    pthread_mutex_unlock(&queue_lock);

    // an empty message ends the reply; a quoted "exit", which only the
    // parser recognises, hangs up instead
    if (quit)
        shutdown(owner->fd, SHUT_RDWR);
    else
        send_message(owner->fd, "", 0);

    discard_task(t);
    session_release(owner);
}

// the client left while its task had the CPU
static void kill_current(task *t)
{
    if (t->pid > 0)
        runner_kill(t->pid);

    pthread_mutex_lock(&queue_lock);
    srvlog_task(t->owner->id, EV_KILLED, remaining_seconds(t, t->run_ms));
    timeline_add(t->owner->id, now_ms());
    retire(t);
    pthread_mutex_unlock(&queue_lock);

    discard_task(t);
}

// quantum used up or preempted: the task goes back to the waiting queue
static void suspend_task(task *t)
{
    pthread_mutex_lock(&queue_lock);

    // the client may have left after the last check: do not requeue it
    if (t->cancelled)
    {
        pthread_mutex_unlock(&queue_lock);
        kill_current(t);
        return;
    }

    // even a preempted first turn counts, so the next one is the long one
    t->turns++;
    t->preempt = 0;
    srvlog_task(t->owner->id, EV_WAITING, remaining_seconds(t, t->run_ms));
    timeline_add(t->owner->id, now_ms());
    current = NULL;
    pthread_mutex_unlock(&queue_lock);
}

// add the time of the turn that just ended to the task's total
static void charge_time(task *t)
{
    long now;

    pthread_mutex_lock(&queue_lock);
    now = now_ms();
    t->run_ms += now - t->slice_start;
    t->slice_start = now;
    pthread_mutex_unlock(&queue_lock);
}

// give the picked task one turn on the CPU
static void run_turn(task *t)
{
    turn_result result;
    int status = 0;

    if (dispatch(t) < 0)
    {
        finish_task(t, RUN_START_FAILED, 0);
        return;
    }
    result = watch_task(t, &status);

    // freeze it first, then account the time it really had; it may turn out
    // to have exited while we were stopping it
    if (result == TURN_EXPIRED || result == TURN_PREEMPTED)
        if (runner_pause(t->pid, &status))
            result = TURN_FINISHED;
    charge_time(t);

    // deliver what it printed before stopping or exiting
    if (result != TURN_CANCELLED)
        drain_output(t);

    if (result == TURN_CANCELLED || is_cancelled(t))
    {
        // a finished runner is already collected and must not be signalled
        if (result == TURN_FINISHED)
            t->pid = 0;
        kill_current(t);
    }
    else if (result == TURN_FINISHED)
        finish_task(t, runner_code(status), 1);
    else
        suspend_task(t);
}

// ---- the scheduler thread ----

// wait for work, then take the task the algorithm chooses off the "ready" set
static task *take_next_task(void)
{
    task *t;

    pthread_mutex_lock(&queue_lock);

    // an idle CPU sleeps here until a client thread submits something
    while (queue_head == NULL)
        pthread_cond_wait(&queue_filled, &queue_lock);

    t = pick_next(queue_head, last_run, next_forced);
    if (t == next_forced)
        next_forced = NULL;

    // from now on arrivals are compared against this task
    current = t;
    last_run = t;
    t->preempt = 0;
    t->slice_start = now_ms();
    timeline_begin(t->slice_start);

    pthread_mutex_unlock(&queue_lock);
    return t;
}

// the only place where tasks get to run: one turn after another, forever
static void *scheduler_main(void *arg)
{
    (void)arg;
    for (;;)
        run_turn(take_next_task());
    return NULL;
}

// ---- interface used by the other threads ----

int scheduler_start(void)
{
    pthread_t thread;
    int i;

    // non-blocking, so neither side of the wake pipe can ever stall
    if (pipe(wake_fds) < 0)
        return -1;
    for (i = 0; i < 2; i++)
        fcntl(wake_fds[i], F_SETFL, O_NONBLOCK);

    if (pthread_create(&thread, NULL, scheduler_main, NULL) != 0)
        return -1;
    pthread_detach(thread);
    return 0;
}

// flag the running task when the new arrival has the right to interrupt it
static void check_preemption(task *newcomer)
{
    long run_ms;

    if (current == NULL)
        return;

    // time used so far includes the turn that is still going on
    run_ms = current->run_ms + (now_ms() - current->slice_start);
    if (!should_preempt(current, newcomer, run_ms))
        return;
    current->preempt = 1;

    // of several shorter programs, the shortest is owed the CPU
    if (newcomer->kind == LINE_PROGRAM &&
        (next_forced == NULL || newcomer->burst < next_forced->burst))
        next_forced = newcomer;
}

int scheduler_submit(session *owner, const char *line, line_kind kind,
    int burst)
{
    task *t = task_new(owner, line, kind, burst);

    if (t == NULL)
        return -1;

    // "created" is logged under the lock, so it always precedes "started"
    pthread_mutex_lock(&queue_lock);
    queue_append(t);
    if (kind == LINE_PROGRAM)
        timeline_count_program();
    srvlog_task(owner->id, EV_CREATED, remaining_seconds(t, 0));
    check_preemption(t);
    pthread_cond_signal(&queue_filled);
    pthread_mutex_unlock(&queue_lock);

    wake_scheduler();
    return 0;
}

// waiting tasks are removed here; the running one is only flagged, because the
// scheduler thread is the one using it
void scheduler_cancel_client(session *owner)
{
    task *t;
    task *next;

    pthread_mutex_lock(&queue_lock);
    for (t = queue_head; t != NULL; t = next)
    {
        // read the link first, t may be freed below
        next = t->next;
        if (t->owner != owner)
            continue;
        if (t == current)
        {
            t->cancelled = 1;
            continue;
        }

        // a suspended program still has a stopped process to get rid of
        if (t->pid > 0)
            runner_kill(t->pid);
        srvlog_task(owner->id, EV_KILLED, remaining_seconds(t, t->run_ms));
        retire(t);
        discard_task(t);
    }
    pthread_mutex_unlock(&queue_lock);

    wake_scheduler();
}

// the process exits right after this, so the lock is deliberately kept
void scheduler_shutdown(void)
{
    task *t;

    pthread_mutex_lock(&queue_lock);
    for (t = queue_head; t != NULL; t = t->next)
        if (t->pid > 0)
            kill(-t->pid, SIGKILL);
}
