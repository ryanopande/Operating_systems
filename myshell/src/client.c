// client.c: Phase 4 client. shows a ">>> " prompt, sends every command to the server
// and prints the output as it arrives, until the server marks the end of the reply
// with an empty message. "exit" or Ctrl-D ends only this client.

#include <ctype.h>
#include <errno.h>
#include <netdb.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include "errors.h"
#include "lineio.h"
#include "net.h"
#include "shell.h"

// open a TCP connection to host:port. returns the socket file descriptor on success,
// -1 on failure (errno set).
static int connect_to_server(const char *host, const char *port)
{
    struct addrinfo hints, *results, *addr;

    memset(&hints, 0, sizeof hints);
    hints.ai_family   = AF_INET;      // the server listens on an IPv4 socket
    hints.ai_socktype = SOCK_STREAM;  // TCP

    int rc = getaddrinfo(host, port, &hints, &results);
    if (rc != 0) {
        fprintf(stderr, "myshell: cannot resolve %s:%s: %s\n", host, port,
                gai_strerror(rc));
        return -1;
    }

    int fd = -1;
    for (addr = results; addr != NULL; addr = addr->ai_next) {
        fd = socket(addr->ai_family, addr->ai_socktype, addr->ai_protocol);
        if (fd < 0)
            continue;
        if (connect(fd, addr->ai_addr, addr->ai_addrlen) == 0)
            break;

        // remember why the last attmpt failed so the message below is accurate
        int saved = errno;
        close(fd);
        fd    = -1;
        errno = saved;
    }
    freeaddrinfo(results);

    if (fd < 0)
        shell_perror("connect");
    return fd;
}

// true when the line holds nothing but whitespace, so there is no point sending it.
static int is_blank(const char *line)
{
    for (; *line; line++)
        if (!isspace((unsigned char)*line))
            return 0;
    return 1;
}

// true when the first word of the line is "exit"
static int is_exit_line(const char *line)
{
    char word[8];
    return sscanf(line, "%7s", word) == 1 && strcmp(word, "exit") == 0;
}

// what happened while waiting for the reply to one command
enum
{
    REPLY_DONE   = 0,   // the whole reply arrived, show the next prompt
    REPLY_CLOSED = 1,   // the server closed the connection
    REPLY_FAILED = -1   // receive error, errno is set
};

// print one reply piece by piece as it arrives: a program on the server produces a
// line per second and may be paused in between, so nothing is held back here. the
// empty message ends the reply; a blank line then separates it from the next prompt.
static int print_reply(int fd)
{
    size_t total = 0;
    char   last  = '\n';

    for (;;) {
        char  *chunk;
        size_t len;
        int    got = recv_message(fd, &chunk, &len, MAX_MESSAGE);

        if (got == 0)
            return REPLY_CLOSED;
        if (got < 0)
            return REPLY_FAILED;
        if (len == 0) {
            free(chunk);
            break;
        }

        fwrite(chunk, 1, len, stdout);
        fflush(stdout);
        last   = chunk[len - 1];
        total += len;
        free(chunk);
    }

    if (total > 0) {
        if (last != '\n')
            putchar('\n');
        putchar('\n');
    }
    return REPLY_DONE;
}

int main(int argc, char *argv[])
{
    if (argc > 3) {
        fprintf(stderr, "Usage: %s [host] [port]\n", argv[0]);
        return EXIT_FAILURE;
    }

    const char *host = argc >= 2 ? argv[1] : DEFAULT_HOST;
    const char *port = argc == 3 ? argv[2] : DEFAULT_PORT;

    // a send() to a server that already closed would otherwise kill the client with
    // SIGPIPE instead of returning an error we can report.
    signal(SIGPIPE, SIG_IGN);

    int fd = connect_to_server(host, port);
    if (fd < 0)
        return EXIT_FAILURE;

    char line[MAX_LINE];
    int  status = EXIT_SUCCESS;

    puts("Connected to a server");

    for (;;) {
        fputs(CLIENT_PROMPT, stdout);
        fflush(stdout);

        // end of input (Ctrl-D): closing the socket tells the server this client is gone,
        // so it ends only this client's session.
        if (!read_line(line, sizeof line)) {
            putchar('\n');
            puts("Disconnected from server.");
            break;
        }
        if (is_blank(line))
            continue;

        if (send_message(fd, line, strlen(line)) < 0) {
            shell_perror("send");
            status = EXIT_FAILURE;
            break;
        }

        int got = print_reply(fd);

        // the server answers "exit" by closing this client's connection without a reply,
        // so a closed connection right after an exit command is the normal way to finish.
        if (got == REPLY_CLOSED) {
            if (is_exit_line(line)) {
                puts("Disconnected from server.");
            } else {
                shell_error("Server closed the connection.");
                status = EXIT_FAILURE;
            }
            break;
        }
        if (got == REPLY_FAILED) {
            shell_perror("recv");
            status = EXIT_FAILURE;
            break;
        }
    }

    close(fd);
    return status;
}