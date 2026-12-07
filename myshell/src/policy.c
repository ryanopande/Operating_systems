#include <stdio.h>

#include "policy.h"
#include "shell.h"

#define GRACE_MS 500 // extra time for a task due to finish in this turn

// round to nearest, so a few ms of process overhead never change a number
long to_seconds(long ms)
{
    return (ms + 500) / 1000;
}

int remaining_seconds(const task *t, long run_ms)
{
    long left;

    // shell tasks have no burst estimate, the log shows them as -1
    if (t->kind == LINE_SHELL)
        return -1;

    // an unfinished program that outlived its estimate still needs something,
    // so it is never reported (or ranked) below one second
    left = t->burst - to_seconds(run_ms);
    return left < 1 ? 1 : (int)left;
}

// rule 1: the oldest waiting shell command, if there is one
// the queue is kept in arrival order, so the first match is the oldest
static task *oldest_shell(task *head)
{
    task *t;

    for (t = head; t != NULL; t = t->next)
        if (t->kind == LINE_SHELL)
            return t;
    return NULL;
}

// rule 3: shortest remaining time among programs, skipping the previous one
static task *shortest_program(task *head, task *skip)
{
    task *t;
    task *best = NULL;
    int best_left = 0;
    int left;

    for (t = head; t != NULL; t = t->next)
    {
        if (t == skip)
            continue;

        // strict "<" keeps the earliest arrival when two times are equal
        left = remaining_seconds(t, t->run_ms);
        if (best == NULL || left < best_left)
        {
            best = t;
            best_left = left;
        }
    }
    return best;
}

task *pick_next(task *head, task *last_run, task *forced)
{
    task *chosen;

    // shell commands always go before programs
    chosen = oldest_shell(head);
    if (chosen != NULL)
        return chosen;

    // rule 2: a program that preempted another one is owed the CPU
    if (forced != NULL)
        return forced;

    // no program runs two turns in a row while another one is ready; if the
    // previous program is the only one left, it may continue
    chosen = shortest_program(head, last_run);
    return chosen != NULL ? chosen : last_run;
}

int should_preempt(const task *running, const task *newcomer, long run_ms)
{
    // a shell command, once started, always runs to completion
    if (running->kind == LINE_SHELL)
        return 0;

    // any shell command interrupts a running program
    if (newcomer->kind == LINE_SHELL)
        return 1;

    // a program interrupts only with a strictly smaller estimate than what the
    // running one still needs; equal or larger estimates wait their turn
    return newcomer->burst < remaining_seconds(running, run_ms);
}

long turn_limit(const task *t)
{
    long quantum;

    if (t->kind == LINE_SHELL)
        return 0;

    // short first turn, longer ones afterwards
    quantum = (t->turns == 0 ? QUANTUM_FIRST : QUANTUM_NEXT) * 1000L;

    // a task due to finish right at the boundary gets a moment to exit, so
    // fork and exec overhead cannot cost it one more turn
    if (t->burst * 1000L - t->run_ms <= quantum)
        quantum += GRACE_MS;
    return quantum;
}
