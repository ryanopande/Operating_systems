#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>

#include "shell.h"
#include "task.h"

#define SPACES " \t\r\n\v\f"
#define MAX_BURST 86400 // matches the largest N the demo program accepts

// guards the reference counts, which several threads change
static pthread_mutex_t refs_lock = PTHREAD_MUTEX_INITIALIZER;

session *session_new(int fd, int id, const char *ip, int port)
{
    // the caller (the client thread) holds the first reference
    session *s = malloc(sizeof *s);

    if (s == NULL)
        return NULL;
    s->fd = fd;
    s->id = id;
    s->refs = 1;
    s->port = port;
    snprintf(s->ip, sizeof s->ip, "%s", ip);
    return s;
}

// called for every task created, so a queued task keeps the session valid
void session_retain(session *s)
{
    pthread_mutex_lock(&refs_lock);
    s->refs++;
    pthread_mutex_unlock(&refs_lock);
}

// the socket stays open while any task still points at the session, so its
// descriptor number cannot be reused for a new client behind the task's back
void session_release(session *s)
{
    int left;

    // decide under the lock, but close and free outside it
    pthread_mutex_lock(&refs_lock);
    left = --s->refs;
    pthread_mutex_unlock(&refs_lock);

    if (left == 0)
    {
        close(s->fd);
        free(s);
    }
}

// copy the next word into `word` with its quotes removed, as the parser would
// returns 0 when the line has no more words
static int next_word(const char **cursor, char *word)
{
    const char *read = *cursor + strspn(*cursor, SPACES);
    char quote = '\0';
    size_t len = 0;

    // only blanks were left
    if (*read == '\0')
        return 0;
    // a space ends the word only outside quotes; the quote characters
    // themselves are dropped, so "./demo" and ./demo are the same word
    while (*read != '\0' && (quote != '\0' || strchr(SPACES, *read) == NULL))
    {
        if (quote == '\0' && (*read == '"' || *read == '\''))
            quote = *read;
        else if (*read == quote)
            quote = '\0';
        else if (len < MAX_LINE - 1)
            word[len++] = *read;
        read++;
    }
    word[len] = '\0';
    *cursor = read;
    return 1;
}

// true when a pipe or redirection appears outside quotes
static int has_operator(const char *line)
{
    char quote = '\0';

    // remember which quote is open and ignore everything inside it
    for (; *line != '\0'; line++)
    {
        if (quote != '\0')
        {
            if (*line == quote)
                quote = '\0';
        }
        else if (*line == '"' || *line == '\'')
            quote = *line;
        else if (strchr("|<>", *line) != NULL)
            return 1;
    }
    return 0;
}

// N of "demo N", or DEFAULT_BURST when the line does not say how long it runs
static int estimate_burst(const char *program, const char *args)
{
    char word[MAX_LINE];
    char extra[MAX_LINE];
    const char *name = strrchr(program, '/');
    char *end;
    long n;

    // compare the file name only, so "./demo" and "/tmp/x/demo" both count
    if (strcmp(name + 1, "demo") != 0)
        return DEFAULT_BURST;

    // N must be the single argument and a positive number
    if (!next_word(&args, word) || next_word(&args, extra))
        return DEFAULT_BURST;
    n = strtol(word, &end, 10);
    if (end == word || *end != '\0' || n < 1 || n > MAX_BURST)
        return DEFAULT_BURST;
    return (int)n;
}

// system tools given by full path ("/bin/ls") are still shell commands
static int is_system_path(const char *path)
{
    return strncmp(path, "/bin/", 5) == 0 || strncmp(path, "/usr/", 5) == 0 ||
        strncmp(path, "/sbin/", 6) == 0;
}

// only a quick look at the line: the full parse (and its error messages) happens
// in the runner process, where the messages reach the client
line_kind classify_line(const char *line, int *burst)
{
    char first[MAX_LINE];
    const char *rest = line;
    int composed = has_operator(line);

    // -1 is what the log shows for anything without an estimate
    *burst = -1;
    // a blank line is left to the parser, which treats it as empty
    if (!next_word(&rest, first))
        return LINE_SHELL;
    // "exit" never enters the queue, unless it is part of a pipeline
    if (strcmp(first, "exit") == 0 && !composed)
        return LINE_EXIT;

    // pipes and redirections make it a composed shell command; a program is
    // named by a path ("./demo"), a bare name ("ls") is a command
    if (composed || strchr(first, '/') == NULL || is_system_path(first))
        return LINE_SHELL;

    *burst = estimate_burst(first, rest);
    return LINE_PROGRAM;
}

task *task_new(session *owner, const char *line, line_kind kind, int burst)
{
    // calloc leaves every counter and flag at zero
    task *t = calloc(1, sizeof *t);

    if (t == NULL)
        return NULL;
    // the received buffer is freed by the client thread, so keep a copy
    t->line = strdup(line);
    if (t->line == NULL)
    {
        free(t);
        return NULL;
    }
    // no process and no pipe until the first turn
    t->owner = owner;
    t->kind = kind;
    t->burst = burst;
    t->out_fd = -1;
    session_retain(owner);
    return t;
}

// the last task of a departed client also closes its socket here
void task_free(task *t)
{
    session_release(t->owner);
    free(t->line);
    free(t);
}
