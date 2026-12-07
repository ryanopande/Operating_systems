#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "builtins.h"
#include "executor.h"
#include "parser.h"
#include "runner.h"

#define MAX_CLOSE_FD 4096 // highest descriptor the runner bothers to close

// body of the forked runner, it never returns
static void run_in_child(const char *line, int write_fd)
{
    // static: the pipeline is large and the child has only one thread
    static Pipeline pipeline;
    long limit = sysconf(_SC_OPEN_MAX);
    int null_fd;
    int parsed;
    int status;
    int missing;
    int fd;

    // own process group, so one signal reaches the runner and all it starts
    setpgid(0, 0);
    signal(SIGINT, SIG_DFL);
    signal(SIGTERM, SIG_DFL);

    // stdin from /dev/null so a bare "cat" ends instead of reading the terminal
    null_fd = open("/dev/null", O_RDONLY);
    if (null_fd >= 0)
        dup2(null_fd, STDIN_FILENO);
    // both streams share the pipe, so errors reach the client in order
    dup2(write_fd, STDOUT_FILENO);
    dup2(write_fd, STDERR_FILENO);

    // drop the client sockets and other tasks' pipes inherited from the server
    if (limit < 0 || limit > MAX_CLOSE_FD)
        limit = MAX_CLOSE_FD;
    for (fd = STDERR_FILENO + 1; fd < limit; fd++)
        close(fd);

    // parse errors go to stderr, which is now the client's output
    parsed = parse_line(line, &pipeline);
    if (parsed == PARSE_ERROR)
        _exit(RUN_PARSE_ERROR);
    // nothing to run: report it so no failure text is sent
    if (parsed == PARSE_EMPTY)
        _exit(RUN_EMPTY);
    if (is_exit_command(&pipeline))
        _exit(RUN_EXIT);

    // the Phase 1 engine forks and execs every command of the line,
    // all inside this process group, and waits for them
    status = execute_pipeline_checked(&pipeline, &missing);
    if (status < 0)
        _exit(RUN_START_FAILED);

    // a command that was not found fails the line even when the last command of a
    // pipeline succeeded ("echo abc | nosuchcmd | wc -l" ends with status 0)
    _exit((status != 0 || missing > 0) ? RUN_FAILED : RUN_OK);
}

// a pipe (not a file as in Phase 3) lets output be forwarded while it is made
pid_t runner_start(const char *line, int *out_fd)
{
    int fds[2];
    pid_t pid;
    int saved;

    // one pipe per task; it lives as long as the task, across all its turns
    if (pipe(fds) < 0)
        return -1;

    // the child runs the line, the parent keeps the read end
    pid = fork();
    if (pid < 0)
    {
        saved = errno;
        close(fds[0]);
        close(fds[1]);
        errno = saved;
        return -1;
    }
    if (pid == 0)
        run_in_child(line, fds[1]);

    // set the group here too, in case a signal is sent before the child runs
    setpgid(pid, pid);

    // the server only reads, and must never block on an empty pipe
    close(fds[1]);
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    *out_fd = fds[0];
    return pid;
}

int runner_pause(pid_t pid, int *status)
{
    pid_t got;

    // a negative pid addresses the whole group; SIGSTOP cannot be ignored
    kill(-pid, SIGSTOP);

    // wait until the stop has taken effect, or learn that the runner ended
    do
        got = waitpid(pid, status, WUNTRACED);
    while (got < 0 && errno == EINTR);

    // an exit status instead of a stop means it finished just in time
    if (got == pid && !WIFSTOPPED(*status))
        return 1;
    return 0;
}

void runner_resume(pid_t pid)
{
    // every process carries on from the instruction where it stopped
    kill(-pid, SIGCONT);
}

int runner_poll(pid_t pid, int *status)
{
    // WNOHANG: never block the scheduler on a program that is still busy
    return waitpid(pid, status, WNOHANG) == pid;
}

// SIGKILL works on stopped processes too, so no SIGCONT is needed first
void runner_kill(pid_t pid)
{
    int status;

    // reap it as well, or a zombie would stay behind
    kill(-pid, SIGKILL);
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
        ;
}

// a runner killed by a signal never reached _exit()
int runner_code(int status)
{
    // the exit status carries the RUN_* code chosen in run_in_child
    return WIFEXITED(status) ? WEXITSTATUS(status) : RUN_START_FAILED;
}
