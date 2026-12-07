#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define SLICE_MS 50      // longest single sleep
#define MAX_CREDIT_MS 100 // most one sleep may count toward the current second
#define MAX_SECONDS 86400 // largest N accepted

// return the monotonic clock in milliseconds
long clock_ms(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1000L + now.tv_nsec / 1000000L;
}

// do one second of simulated work as many short sleeps
// a plain sleep(1) keeps counting while the process is stopped by SIGSTOP, so
// a paused program would get free progress; capping what each short sleep may
// count means a pause adds at most MAX_CREDIT_MS to the work already done
void work_one_second(long *carry_ms)
{
    struct timespec slice = { 0, SLICE_MS * 1000000L };
    long before;
    long passed;

    while (*carry_ms < 1000)
    {
        before = clock_ms();
        nanosleep(&slice, NULL);
        passed = clock_ms() - before;
        if (passed > MAX_CREDIT_MS)
            passed = MAX_CREDIT_MS;
        *carry_ms += passed;
    }

    // keep the overshoot for the next second so the total does not drift
    *carry_ms -= 1000;
}

// demo N: print "Demo i/N" for i = 0..N, one line per second
int main(int argc, char *argv[])
{
    char *end;
    long total;
    long carry_ms = 0;
    long i;

    // N must be given, and must be a whole number in range
    if (argc != 2)
    {
        printf("Usage: demo N\n");
        return 1;
    }
    total = strtol(argv[1], &end, 10);
    if (*argv[1] == '\0' || *end != '\0' || total < 1 || total > MAX_SECONDS)
    {
        printf("ERROR: N must be a number from 1 to %d\n", MAX_SECONDS);
        return 1;
    }

    // flush after every line: stdout is a pipe on the server, which would
    // otherwise hold the whole output back until the program ends
    for (i = 0; i <= total; i++)
    {
        if (i > 0)
            work_one_second(&carry_ms);
        printf("Demo %ld/%ld\n", i, total);
        fflush(stdout);
    }

    return 0;
}
