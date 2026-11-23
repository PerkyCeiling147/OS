#include <list.h>
#include <sync.h>
#include <proc.h>
#include <sched.h>
#include <assert.h>

void
wakeup_proc(struct proc_struct *proc) {
    assert(proc->state != PROC_ZOMBIE && proc->state != PROC_RUNNABLE);
    proc->state = PROC_RUNNABLE;
}

//LAB4 function3 2413635

// schedule - 从 proc_list 中选一个 PROC_RUNNABLE 线程并切换过去
void
schedule(void) {
    bool intr_flag;
    list_entry_t *le, *last;
    struct proc_struct *next = NULL;

    local_intr_save(intr_flag);
    {
        current->need_resched = 0;

        // 普通进程从自己下一个开始轮转；idleproc 从链表头开始
        last = (current == idleproc) ? &proc_list : &(current->list_link);
        le = last;
        do {
            if ((le = list_next(le)) != &proc_list) {
                next = le2proc(le, list_link);
                // idleproc 也在 proc_list 里，但它只能在没人可跑时兜底。
                // 否则切回 idleproc 后 need_resched 已是 0，cpu_idle 只会空转。
                if (next->state == PROC_RUNNABLE && next != idleproc) {
                    break;
                }
            }
        } while (le != last);

        // 没找到可运行线程时用 idleproc 兜底
        if (next == NULL || next->state != PROC_RUNNABLE) {
            next = idleproc;
        }
        next->runs++;
        if (next != current) {
            proc_run(next);
        }
    }
    local_intr_restore(intr_flag);
}


