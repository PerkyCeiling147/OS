#include <ulib.h>
#include <stdio.h>

#define JOBS 3

static void run_batch(int batch, const unsigned int work[JOBS])
{
    int pids[JOBS];
    for (int i = 0; i < JOBS; ++i) {
        unsigned int arrival = gettime_msec();
        pids[i] = fork();
        if (pids[i] < 0) {
            panic("fork failed\n");
        }
        if (pids[i] == 0) {
            // Register the estimate before competing for the CPU burst.
            lab6_setpriority(work[i]);
            yield();
            unsigned int start = gettime_msec();
            volatile unsigned int sum = 0;
            for (unsigned int j = 0; j < work[i] * 100000U; ++j) {
                sum += j ^ (j >> 3);
            }
            unsigned int end = gettime_msec();
            cprintf("batch %d job %d work %d arrival %d start %d end %d response %d turnaround %d\n",
                    batch, i + 1, work[i], arrival, start, end, start - arrival, end - arrival);
            exit(0);
        }
    }
    for (int i = 0; i < JOBS; ++i) {
        int status;
        if (waitpid(pids[i], &status) != 0 || status != 0) {
            panic("job failed\n");
        }
    }
}

int main(void)
{
    const unsigned int mixed[] = {300, 100, 200};
    const unsigned int tied[] = {200, 200, 200};
    run_batch(1, mixed);
    run_batch(2, tied);
    return 0;
}
