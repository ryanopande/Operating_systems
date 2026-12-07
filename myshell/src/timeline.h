// timeline.h: records who had the CPU and prints the execution summary
// a "batch" runs from the first turn on an idle server until the queue is empty
// the caller serialises all calls (the scheduler holds its queue lock)

#ifndef TIMELINE_H
#define TIMELINE_H

// a turn is about to start; opens a new batch if none is open
void timeline_begin(long now_ms);

// a program joined the current batch, so its summary is worth printing
void timeline_count_program(void);

// client id had the CPU until now
void timeline_add(int id, long now_ms);

// the queue is empty: print the summary if any, then forget the batch
void timeline_close(void);

#endif
