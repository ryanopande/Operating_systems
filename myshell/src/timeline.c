#include <stdio.h>

#include "policy.h"
#include "srvlog.h"
#include "timeline.h"

#define TIMELINE_SIZE 8192 // room for the execution summary

static char timeline[TIMELINE_SIZE]; // the summary line built so far
static size_t timeline_len = 0;      // 0 means no batch is open
static long batch_start = 0;         // when the first turn began (ms)
static int batch_programs = 0;       // programs submitted in this batch
static int batch_turns = 0;          // turns recorded in this batch

void timeline_begin(long now_ms)
{
    if (timeline_len > 0)
        return;

    // elapsed times in the summary are counted from this moment
    batch_start = now_ms;
    batch_turns = 0;
    timeline_len = (size_t)snprintf(timeline, TIMELINE_SIZE, "(0)");
}

void timeline_count_program(void)
{
    batch_programs++;
}

void timeline_add(int id, long now_ms)
{
    size_t room = TIMELINE_SIZE - timeline_len;
    int written;

    written = snprintf(timeline + timeline_len, room, "-P%d-(%ld)", id,
        to_seconds(now_ms - batch_start));

    // a very long batch is cut after the last entry that fitted
    if (written < 0 || (size_t)written >= room)
        timeline[timeline_len] = '\0';
    else
    {
        timeline_len += (size_t)written;
        batch_turns++;
    }
}

void timeline_close(void)
{
    // batches made only of shell commands have no scheduling to summarise
    if (batch_programs > 0 && batch_turns > 0)
        srvlog_summary(timeline);

    timeline_len = 0;
    batch_programs = 0;
    batch_turns = 0;
}
