#include <ulib.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define JOBS 3

static int pids[JOBS];
static int estimates[JOBS] = {300, 100, 200};
static unsigned int starts[JOBS];
static unsigned int finishes[JOBS];
static int statuses[JOBS];

static void
run_job(unsigned int work)
{
    volatile unsigned int sink = 0;
    for (unsigned int i = 0; i < work * 4000U; i++)
    {
        sink += i ^ (i >> 3);
    }
    (void)sink;
}

static void
run_child(int index)
{
    /*
     * For the challenge SJF class, lab6_priority is the estimated service
     * time. Yield once so the new estimate can be seen by the run queue.
     */
    lab6_setpriority(estimates[index]);
    yield();

    starts[index] = gettime_msec();
    run_job(estimates[index]);
    finishes[index] = gettime_msec();
    exit(estimates[index]);
}

int
main(void)
{
    unsigned int origin = gettime_msec();
    memset(pids, 0, sizeof(pids));
    memset(statuses, 0, sizeof(statuses));

    for (int i = 0; i < JOBS; i++)
    {
        pids[i] = fork();
        if (pids[i] == 0)
        {
            run_child(i);
        }
        if (pids[i] < 0)
        {
            panic("fork failed\n");
        }
    }

    for (int i = 0; i < JOBS; i++)
    {
        waitpid(pids[i], &statuses[i]);
    }

    cprintf("job estimate begin end turnaround response\n");
    for (int i = 0; i < JOBS; i++)
    {
        cprintf("%d %d %d %d %d %d\n",
                i + 1,
                estimates[i],
                starts[i] - origin,
                finishes[i] - origin,
                finishes[i] - starts[i],
                starts[i] - origin);
    }
    return 0;
}
