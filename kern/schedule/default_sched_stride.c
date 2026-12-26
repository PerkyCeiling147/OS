#include <defs.h>
#include <list.h>
#include <proc.h>
#include <assert.h>
#include <default_sched.h>
#include <stdio.h>

//lab6 function3 2413635
/* Stride Scheduling
 *
 * 每个进程维护两个量：
 *   lab6_stride   —— 已经累计的"虚拟运行量"，越小越该被调度；
 *   pass = BIG_STRIDE / lab6_priority —— 每获得一次调度就给 stride 加上的步长。
 * 每次 pick_next 选 stride 最小的进程，并立刻给它加 pass。
 * 优先级越高 pass 越小 → stride 涨得越慢 → 被选中的次数越多，
 * 长期看各进程获得的 CPU 时间片数与优先级成正比。
 *
 * 运行队列用斜堆（优先队列）组织：
 *   rq->lab6_run_pool  是堆顶指针（空队列为 NULL）；
 *   proc->lab6_run_pool 是进程在堆里的节点，按 stride 做最小堆。
 * 时间片仍由 time_slice 控制：一次连续运行最多 rq->max_time_slice 个 tick。
 *
 * 无符号溢出：lab6_stride 是 uint32_t，不断累加会回绕。
 * 比较两个 stride 时用有符号差值 (int32_t)(a->stride - b->stride)，
 * 只要任意两个进程的 stride 之差不超过 BIG_STRIDE <= 2^31-1，差值的符号就
 * 与理论大小关系一致。取 BIG_STRIDE = 0x7fffffff，最大步长
 * （priority = 1 时）恰为 0x7fffffff，满足约束。
 *
 * 注意 comp 必须归一化成 -1/0/1：skew_heap_merge 只把 == -1 当作"a 更小"。 */
#define BIG_STRIDE ((uint32_t)0x7fffffff)

static int
proc_stride_comp_f(void *a, void *b)
{
    struct proc_struct *p = le2proc(a, lab6_run_pool);
    struct proc_struct *q = le2proc(b, lab6_run_pool);
    int32_t c = (int32_t)(p->lab6_stride - q->lab6_stride);
    if (c > 0)
    {
        return 1;
    }
    if (c < 0)
    {
        return -1;
    }
    return 0;
}

static void
stride_init(struct run_queue *rq)
{
    list_init(&rq->run_list);
    rq->lab6_run_pool = NULL;
    rq->proc_num = 0;
    rq->max_time_slice = MAX_TIME_SLICE;
}

static void
stride_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    /* skew_heap_insert 内部会 skew_heap_init 节点，这里负责把进程挂进斜堆。
     * lab6_stride 不在这里清零：它是跨调度累计量，每次入队重置会破坏比例。 */
    rq->lab6_run_pool = skew_heap_insert(rq->lab6_run_pool, &(proc->lab6_run_pool), proc_stride_comp_f);

    if (proc->time_slice <= 0 || proc->time_slice > rq->max_time_slice)
    {
        proc->time_slice = rq->max_time_slice;
    }

    proc->rq = rq;
    rq->proc_num++;
}

static void
stride_dequeue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == rq && rq->proc_num > 0);
    rq->lab6_run_pool = skew_heap_remove(rq->lab6_run_pool, &(proc->lab6_run_pool), proc_stride_comp_f);
    proc->rq = NULL;
    rq->proc_num--;
}

static struct proc_struct *
stride_pick_next(struct run_queue *rq)
{
    if (rq->lab6_run_pool == NULL)
    {
        return NULL;
    }
    struct proc_struct *p = le2proc(rq->lab6_run_pool, lab6_run_pool);
    /* 优先级为 0 视为 1，避免除零 */
    uint32_t priority = p->lab6_priority == 0 ? 1 : p->lab6_priority;
    p->lab6_stride += BIG_STRIDE / priority;
    return p;
}

static void
stride_proc_tick(struct run_queue *rq, struct proc_struct *proc)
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

struct sched_class stride_sched_class = {
    .name = "stride_scheduler",
    .init = stride_init,
    .enqueue = stride_enqueue,
    .dequeue = stride_dequeue,
    .pick_next = stride_pick_next,
    .proc_tick = stride_proc_tick,
};
