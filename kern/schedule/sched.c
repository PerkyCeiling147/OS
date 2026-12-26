#include <list.h>
#include <sync.h>
#include <proc.h>
#include <sched.h>
#include <stdio.h>
#include <assert.h>
#include <default_sched.h>

// the list of timer
static list_entry_t timer_list;

static struct sched_class *sched_class;

static struct run_queue *rq;

static inline void
sched_class_enqueue(struct proc_struct *proc)
{
    if (proc != idleproc)
    {
        sched_class->enqueue(rq, proc);
    }
}

static inline void
sched_class_dequeue(struct proc_struct *proc)
{
    sched_class->dequeue(rq, proc);
}

static inline struct proc_struct *
sched_class_pick_next(void)
{
    return sched_class->pick_next(rq);
}

void sched_class_proc_tick(struct proc_struct *proc)
{
    if (proc != idleproc)
    {
        sched_class->proc_tick(rq, proc);
    }
    else
    {
        proc->need_resched = 1;
    }
}

static struct run_queue __rq;

void sched_init(void)
{
    list_init(&timer_list);

    /* 当前调度类切换为 Stride（RR 的 default_sched_class 仍保留，随时可切回） */
    sched_class = &stride_sched_class;

    rq = &__rq;
    rq->max_time_slice = MAX_TIME_SLICE;
    sched_class->init(rq);

    cprintf("sched class: %s\n", sched_class->name);
}

void wakeup_proc(struct proc_struct *proc)
{
    assert(proc->state != PROC_ZOMBIE);
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        if (proc->state != PROC_RUNNABLE)
        {
            proc->state = PROC_RUNNABLE;
            proc->wait_state = 0;
            if (proc != current)
            {
                sched_class_enqueue(proc);
            }
        }
        else
        {
            warn("wakeup runnable process.\n");
        }
    }
    local_intr_restore(intr_flag);
}

//lab4 2411559
/* schedule - 从当前调度类里选下一个进程。
 *
 * 与 lab5 的区别（关键）：
 *   lab5 的 schedule() 自己扫描 proc_list（那就是 FIFO 实现）；
 *   lab6 必须走调度类接口：enqueue(current) -> pick_next() -> dequeue(next) -> proc_run()，
 *   这样换成 RR / Stride 时不需要再改 schedule()。
 *
 * 注意：idleproc 永远不入队（sched_class_enqueue 里已经跳过它），
 *       选不出来时兜底切它，否则系统会空转无路可走。 */
void
schedule(void)
{
    bool intr_flag;
    struct proc_struct *next = NULL;

    local_intr_save(intr_flag);
    {
        current->need_resched = 0;

        /* 当前进程若仍可运行，交还给当前调度类排队 */
        if (current->state == PROC_RUNNABLE)
        {
            sched_class_enqueue(current);
        }

        /* 由调度类选下一个；选中后把它从运行队列摘掉（它即将运行） */
        if ((next = sched_class_pick_next()) != NULL)
        {
            sched_class_dequeue(next);
        }

        /* 兜底：没有可运行进程就切到 idleproc */
        if (next == NULL)
        {
            next = idleproc;
        }

        next->runs++;

        if (next != current)
        {
            proc_run(next);
        }
    }
    local_intr_restore(intr_flag);
}
