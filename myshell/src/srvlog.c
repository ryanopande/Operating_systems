#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>

#include "srvlog.h"

#define COLOR_RESET "\033[0m"
#define COLOR_SUMMARY "\033[30;46m" // black on cyan

// held for the whole of one line so threads never mix their output
static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;

// colors are only wanted on a terminal, not when the log goes to a file
static int use_color = 0;

// name and color of every task event, indexed by task_event
static const char *event_names[] =
{
    "created", "started", "waiting", "running", "ended", "killed"
};

static const char *event_colors[] =
{
    "\033[34m", // created: blue
    "\033[32m", // started: green
    "\033[33m", // waiting: yellow
    "\033[32m", // running: green
    "\033[31m", // ended: red
    "\033[31m"  // killed: red
};

// every line is flushed at once so the log stays live even when piped
static void finish_line(void)
{
    putchar('\n');
    fflush(stdout);
    pthread_mutex_unlock(&log_lock);
}

void srvlog_banner(void)
{
    use_color = isatty(STDOUT_FILENO);

    pthread_mutex_lock(&log_lock);
    printf("-------------------------\n");
    printf("| Hello, Server Started |\n");
    printf("-------------------------");
    finish_line();
}

void srvlog_client(int id, const char *text)
{
    pthread_mutex_lock(&log_lock);
    // "<<<" and ">>>" mirror the direction shown in the screenshots
    printf("[%d]<<< %s", id, text);
    finish_line();
}

void srvlog_command(int id, const char *command)
{
    pthread_mutex_lock(&log_lock);
    printf("[%d]>>> %s", id, command);
    finish_line();
}

void srvlog_bytes(int id, size_t bytes)
{
    pthread_mutex_lock(&log_lock);
    printf("[%d]<<< %zu bytes sent", id, bytes);
    finish_line();
}

void srvlog_task(int id, task_event event, int remaining)
{
    // empty strings when not on a terminal keep log files readable
    const char *color = use_color ? event_colors[event] : "";
    const char *reset = use_color ? COLOR_RESET : "";

    // only the event word is colored, as in the screenshots
    pthread_mutex_lock(&log_lock);
    printf("(%d)--- %s%s%s (%d)", id, color, event_names[event], reset,
        remaining);
    finish_line();
}

void srvlog_summary(const char *timeline)
{
    pthread_mutex_lock(&log_lock);
    printf("%s%s%s", use_color ? COLOR_SUMMARY : "", timeline,
        use_color ? COLOR_RESET : "");
    finish_line();
}

// "[ERROR]" in red on a terminal
static void print_error_tag(void)
{
    if (use_color)
        printf("\033[31m[ERROR]%s", COLOR_RESET);
    else
        printf("[ERROR]");
}

void srvlog_error(const char *what, const char *detail)
{
    pthread_mutex_lock(&log_lock);
    print_error_tag();
    printf(" %s: %s", what, detail);
    finish_line();
}

void srvlog_command_error(int id, const char *ip, int port, const char *message)
{
    static const char prefix[] = "Command not found: ";

    pthread_mutex_lock(&log_lock);
    print_error_tag();
    printf(" [Client #%d - %s:%d] ", id, ip, port);

    // the missing program is quoted, as in the Phase 3 figure; any other
    // message (including "Command not found in pipe sequence.") is shown as is
    if (strncmp(message, prefix, sizeof prefix - 1) == 0)
        printf("Command not found: \"%s\"", message + sizeof prefix - 1);
    else
        printf("%s", message);
    finish_line();
}
