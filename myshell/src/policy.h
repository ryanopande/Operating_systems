// policy.h: the decisions of the combined RR + SRJF scheduling algorithm
// nothing here blocks, locks or touches a process: it only reads task fields

#ifndef POLICY_H
#define POLICY_H

#include "task.h"

// whole seconds in a duration, rounded to the nearest one
long to_seconds(long ms);

// estimated seconds still needed after run_ms of CPU time, -1 for shell tasks
int remaining_seconds(const task *t, long run_ms);

// choose the next task from a non-empty queue
// last_run had the previous turn, forced preempted it; both may be NULL
task *pick_next(task *head, task *last_run, task *forced);

// true when this arrival must interrupt the task that holds the CPU
int should_preempt(const task *running, const task *newcomer, long run_ms);

// longest this turn may last in ms, 0 when the task has no limit
long turn_limit(const task *t);

#endif
