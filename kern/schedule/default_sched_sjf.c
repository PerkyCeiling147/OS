#include <defs.h>
#include <list.h>
#include <proc.h>
#include <assert.h>
#include <default_sched.h>

/*
 * SJF needs an estimated service time. ucore's base PCB has no field for that,
 * so this challenge reuses lab6_priority as the estimated CPU work; a smaller
 * value means a shorter job. This interpretation applies only to sjf_sched_class.
 */
static uint32_t
sjf_service_estimate(struct proc_struct *proc)
{
    return proc->lab6_priority == 0 ? 1 : proc->lab6_priority;
}

static void
sjf_init(struct run_queue *rq)
{
    list_init(&rq->run_list);
    rq->proc_num = 0;
    rq->max_time_slice = MAX_TIME_SLICE;
    rq->lab6_run_pool = NULL;
}

static void
sjf_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == NULL);
    proc->rq = rq;
    proc->time_slice = rq->max_time_slice;

    uint32_t estimate = sjf_service_estimate(proc);
    list_entry_t *le = &rq->run_list;
    while ((le = list_next(le)) != &rq->run_list)
    {
        struct proc_struct *queued = le2proc(le, run_link);
        if (sjf_service_estimate(queued) > estimate)
        {
            break;
        }
    }
    list_add_before(le, &proc->run_link);
    rq->proc_num++;
}

static void
sjf_dequeue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == rq);
    proc->rq = NULL;
    list_del_init(&proc->run_link);
    rq->proc_num--;
}

static struct proc_struct *
sjf_pick_next(struct run_queue *rq)
{
    if (list_empty(&rq->run_list))
    {
        return NULL;
    }
    return le2proc(list_next(&rq->run_list), run_link);
}

static void
sjf_proc_tick(struct run_queue *rq, struct proc_struct *proc)
{
    (void)rq;
    (void)proc;
}

struct sched_class sjf_sched_class = {
    .name = "sjf_scheduler",
    .init = sjf_init,
    .enqueue = sjf_enqueue,
    .dequeue = sjf_dequeue,
    .pick_next = sjf_pick_next,
    .proc_tick = sjf_proc_tick,
};
