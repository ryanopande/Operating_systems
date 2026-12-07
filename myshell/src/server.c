#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include "errors.h"
#include "net.h"
#include "scheduler.h"
#include "shell.h"
#include "srvlog.h"
#include "task.h"

#define SEND_TIMEOUT_S 5  // a client that stops reading is dropped after this

// a signal handler may only do very little: it writes one byte for main
static int stop_fds[2];

static void on_stop_signal(int signo)
{
    int saved = errno; // a handler must not change errno for the code it hit
    ssize_t sent;

    (void)signo;
    sent = write(stop_fds[1], "s", 1);
    (void)sent;
    errno = saved;
}

// receive requests from one client until it disconnects or asks to exit
static void serve_client(session *s)
{
    char *command;
    size_t len;
    line_kind kind;
    int burst;
    int status;

    for (;;)
    {
        // commands are bounded by the shell's own line limit
        // the thread sleeps here, even while its task runs: that is how a
        // disconnect is noticed immediately
        status = recv_message(s->fd, &command, &len, MAX_LINE - 1);
        if (status == 0)
            return;
        if (status < 0)
        {
            // a reset is just an abrupt disconnect, not worth reporting
            if (errno != ECONNRESET)
                srvlog_error("cannot receive command", strerror(errno));
            return;
        }

        // exit is answered here at once, it never waits in the queue
        srvlog_command(s->id, command);
        kind = classify_line(command, &burst);
        if (kind == LINE_EXIT)
        {
            free(command);
            return;
        }

        // everything else waits for the scheduler to give it the CPU
        if (scheduler_submit(s, command, kind, burst) < 0)
        {
            srvlog_error("cannot queue command", "out of memory");
            free(command);
            return;
        }
        free(command);
    }
}

// body of every client thread; it is detached, so nobody joins it
static void *client_thread(void *arg)
{
    // owns the first reference to the session until this thread ends
    session *s = arg;

    serve_client(s);

    // whatever the client still had queued or running is now pointless
    srvlog_client(s->id, "client disconnected");
    shutdown(s->fd, SHUT_RDWR);
    scheduler_cancel_client(s);
    session_release(s);
    return NULL;
}

// turn the port text into a number, rejecting anything that is not 1-65535
static int parse_port(const char *text)
{
    // strtol reports where it stopped, which exposes trailing garbage
    char *end;
    long port = strtol(text, &end, 10);

    if (*text == '\0' || *end != '\0' || port < 1 || port > 65535)
        return -1;
    return (int)port;
}

// create a TCP socket listening on `port` on all interfaces, or return -1
static int create_listener(int port)
{
    struct sockaddr_in addr;
    int yes = 1;
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    if (fd < 0)
    {
        shell_perror("socket");
        return -1;
    }

    // SO_REUSEADDR allows an immediate restart despite TIME_WAIT
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes) < 0)
    {
        shell_perror("setsockopt");
        close(fd);
        return -1;
    }

    // listen on every local interface at the requested port
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&addr, sizeof addr) < 0)
    {
        shell_perror("bind");
        close(fd);
        return -1;
    }

    // several clients may connect at once, so use the longest backlog
    if (listen(fd, SOMAXCONN) < 0)
    {
        shell_perror("listen");
        close(fd);
        return -1;
    }
    return fd;
}

// accept one connection and hand it to its own thread
static void accept_client(int listen_fd, int *next_id)
{
    struct timeval timeout = { SEND_TIMEOUT_S, 0 };
    struct sockaddr_in peer;
    socklen_t peer_len = sizeof peer;
    char ip[INET_ADDRSTRLEN] = "?";
    pthread_t thread;
    session *s;
    int fd = accept(listen_fd, (struct sockaddr *)&peer, &peer_len);

    if (fd < 0)
    {
        srvlog_error("accept failed", strerror(errno));
        return;
    }

    // never let one stuck client block the scheduler forever
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);

    // client numbers start at 1 and are never reused; this number is
    // also the task id shown in the log and in the summary
    inet_ntop(AF_INET, &peer.sin_addr, ip, sizeof ip);
    s = session_new(fd, *next_id + 1, ip, ntohs(peer.sin_port));
    if (s == NULL)
    {
        srvlog_error("connection dropped", "out of memory");
        close(fd);
        return;
    }
    (*next_id)++;

    // a detached thread per client; nobody ever joins it
    srvlog_client(s->id, "client connected");
    if (pthread_create(&thread, NULL, client_thread, s) != 0)
    {
        srvlog_error("connection dropped", "cannot create a thread");
        session_release(s);
        return;
    }
    pthread_detach(thread);
}

// Ctrl-C and kill must also end the programs the scheduler is holding
static int catch_stop_signals(void)
{
    struct sigaction action;

    // the "self-pipe trick": the handler only writes, main does the work
    if (pipe(stop_fds) < 0)
        return -1;

    // SA_RESTART keeps other blocked calls from failing with EINTR
    memset(&action, 0, sizeof action);
    action.sa_handler = on_stop_signal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGHUP, &action, NULL);
    return 0;
}

// main thread: accept clients until a stop signal arrives
static void accept_loop(int listen_fd)
{
    struct pollfd fds[2];
    int next_id = 0;

    // watch the listening socket and the stop pipe at the same time
    fds[0].fd = listen_fd;
    fds[0].events = POLLIN;
    fds[1].fd = stop_fds[0];
    fds[1].events = POLLIN;

    for (;;)
    {
        fds[0].revents = 0;
        fds[1].revents = 0;
        if (poll(fds, 2, -1) < 0)
        {
            if (errno == EINTR)
                continue;
            srvlog_error("poll failed", strerror(errno));
            return;
        }
        // a stop signal wins over a pending connection
        if (fds[1].revents != 0)
            return;
        if (fds[0].revents != 0)
            accept_client(listen_fd, &next_id);
    }
}

int main(int argc, char *argv[])
{
    int listen_fd;
    int port;

    if (argc > 2)
    {
        fprintf(stderr, "Usage: %s [port]\n", argv[0]);
        return EXIT_FAILURE;
    }
    // optional port argument, 8080 by default
    port = parse_port(argc == 2 ? argv[1] : DEFAULT_PORT);
    if (port < 0)
    {
        shell_error("Invalid port number (use 1-65535).");
        return EXIT_FAILURE;
    }

    // writing to a client that left must be an error, not a fatal SIGPIPE
    signal(SIGPIPE, SIG_IGN);

    // fail early if the port is taken, before any thread exists
    listen_fd = create_listener(port);
    if (listen_fd < 0)
        return EXIT_FAILURE;
    if (catch_stop_signals() < 0 || scheduler_start() < 0)
    {
        shell_perror("start-up");
        close(listen_fd);
        return EXIT_FAILURE;
    }

    // from here on the main thread only accepts connections
    srvlog_banner();
    accept_loop(listen_fd);

    // no program may outlive the server
    scheduler_shutdown();
    close(listen_fd);
    return EXIT_SUCCESS;
}
