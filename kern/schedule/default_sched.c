#include <defs.h>
#include <list.h>
#include <proc.h>
#include <assert.h>
#include <default_sched.h>

//lab6 function2 2411559
/* Round Robin（时间片轮转）
 *
 * 数据结构：只用 rq->run_list 这个链表 —— RR 不需要斜堆，
 *           lab6_run_pool 保持 NULL。
 * 状态约定：run_link 在队列里时非空、入队前必须为空；rq->proc_num 与链表长度一致。
 * 时间片：入队时若 time_slice 无效（<=0 或超过 max）就重置为 max_time_slice，
 *         时钟中断一次减 1，减到 0 时置 need_resched 触发重新调度。 */

static void
RR_init(struct run_queue *rq)
{
    list_init(&rq->run_list);
    rq->proc_num = 0;
    rq->max_time_slice = MAX_TIME_SLICE;
    rq->lab6_run_pool = NULL;
}

static void
RR_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    /* 重复入队是 bug：run_link 已经在链上了 */
    assert(proc->rq == NULL && list_empty(&proc->run_link));

    /* 插到表头之前 = 挂到表尾（list_next 方向是队头） */
    list_add_before(&rq->run_list, &proc->run_link);

    if (proc->time_slice <= 0 || proc->time_slice > rq->max_time_slice)
    {
        proc->time_slice = rq->max_time_slice;
    }

    proc->rq = rq;
    rq->proc_num++;
}

static void
RR_dequeue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == rq && !list_empty(&proc->run_link));
    proc->rq = NULL;
    list_del_init(&proc->run_link);
    rq->proc_num--;
}

static struct proc_struct *
RR_pick_next(struct run_queue *rq)
{
    if (list_empty(&rq->run_list))
    {
        return NULL;
    }
    /* 队首 = list_next(&rq->run_list) */
    return le2proc(list_next(&rq->run_list), run_link);
}

static void
RR_proc_tick(struct run_queue *rq, struct proc_struct *proc)
{
    (void)rq;
    if (proc->time_slice > 0)
    {
        proc->time_slice--;
    }
    if (proc->time_slice == 0)
    {
        /* 时间片用完：让 trap() 在返回用户态前调用 schedule() */
        proc->need_resched = 1;
    }
}

struct sched_class default_sched_class = {
    .name = "RR_scheduler",
    .init = RR_init,
    .enqueue = RR_enqueue,
    .dequeue = RR_dequeue,
    .pick_next = RR_pick_next,
    .proc_tick = RR_proc_tick,
};
