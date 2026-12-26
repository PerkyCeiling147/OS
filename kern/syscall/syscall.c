#include <unistd.h>
#include <proc.h>
#include <syscall.h>
#include <trap.h>
#include <stdio.h>
#include <pmm.h>
#include <vmm.h>
#include <error.h>
#include <assert.h>
#include <clock.h>

//lab5 2411559

/* 9 个系统调用处理函数。带用户指针的参数要在对应的 do_* 里过 user_mem_check
 * （sys_exec 的 binary 是内核地址，恰恰不能查）。 */

static int
sys_exit(uint64_t arg[])
{
    return do_exit((int)arg[0]);
}

static int
sys_fork(uint64_t arg[])
{
    (void)arg;
    struct trapframe *tf = current->tf;
    /* 子进程从父进程当前的用户栈继续；trapframe 由 do_fork → copy_thread 复制 */
    uintptr_t stack = tf->gpr.sp;
    return do_fork(0, stack, tf);
}

static int
sys_wait(uint64_t arg[])
{
    int pid = (int)arg[0];
    int *store = (int *)arg[1];
    return do_wait(pid, store);
}

static int
sys_exec(uint64_t arg[])
{
    /* 这条路径只由 kernel_execve 的 ebreak 触发：
     *   a1 = name, a2 = len, a3 = binary, a4 = size
     * binary 指向内核镜像里被 -b binary 链进去的用户程序，属于内核地址，
     * 不需要（也不能）用 user_mem_check 检查。 */
    const char *name = (const char *)arg[0];
    size_t len = (size_t)arg[1];
    unsigned char *binary = (unsigned char *)arg[2];
    size_t size = (size_t)arg[3];
    return do_execve(name, len, binary, size);
}

static int
sys_yield(uint64_t arg[])
{
    (void)arg;
    return do_yield();
}

static int
sys_kill(uint64_t arg[])
{
    int pid = (int)arg[0];
    return do_kill(pid);
}

static int
sys_getpid(uint64_t arg[])
{
    (void)arg;
    return current->pid;
}

static int
sys_putc(uint64_t arg[])
{
    int c = (int)arg[0];
    cputchar(c);
    return 0;
}

static int
sys_pgdir(uint64_t arg[])
{
    (void)arg;
    /* 框架没有提供内核侧的 print_pgdir()（pmm.h 里只有声明），
     * 这里自己按 Sv39 三级页表走一遍。
     *
     * 两个必须注意的点：
     *   ① 只扫【用户地址空间】：USERTOP = 0x80000000，对应根表下标 0、1。
     *      根表下标 2 是 entry.S 留下的 1 GB 大页（PTE[2]），它是【叶子】，
     *      若把它当地址表继续往下读，就会把物理内存当页表用 → load access fault。
     *   ② 每一级都要判叶子：非叶子 PTE 的 R/W/X 全为 0，有任意一位就是叶子，
     *      不能再往下走。 */
    pde_t *pgdir = (current->mm != NULL) ? current->mm->pgdir : boot_pgdir_va;
    cprintf("pgdir: pid = %d, pgdir = 0x%lx\n", current->pid, (uintptr_t)pgdir);

    int printed = 0;
    for (size_t i = 0; (i << PDX1SHIFT) < USERTOP && i < NPTEENTRY; i++)
    {
        if ((pgdir[i] & PTE_V) == 0 ||
            (pgdir[i] & (PTE_R | PTE_W | PTE_X)) != 0)
        {
            continue; /* 无效项，或者本身就是叶子（大页） */
        }
        pte_t *pd0 = (pte_t *)KADDR(PDE_ADDR(pgdir[i]));
        for (size_t j = 0; j < NPTEENTRY; j++)
        {
            if ((pd0[j] & PTE_V) == 0 ||
                (pd0[j] & (PTE_R | PTE_W | PTE_X)) != 0)
            {
                continue;
            }
            pte_t *pt = (pte_t *)KADDR(PDE_ADDR(pd0[j]));
            for (size_t k = 0; k < NPTEENTRY; k++)
            {
                if ((pt[k] & PTE_V) == 0)
                {
                    continue;
                }
                uintptr_t va = ((uintptr_t)i << PDX1SHIFT) |
                               ((uintptr_t)j << PDX0SHIFT) |
                               ((uintptr_t)k << PTXSHIFT);
                cprintf("  va 0x%08lx -> pa 0x%08lx, perm 0x%03lx\n",
                        va, (uintptr_t)PTE_ADDR(pt[k]),
                        (uintptr_t)(pt[k] & 0x3FF));
                if (++printed >= 12)
                {
                    cprintf("  ...\n");
                    return 0;
                }
            }
        }
    }
    return 0;
}



static int sys_gettime(uint64_t arg[]){
    return (int)ticks*10;
}
static int sys_lab6_set_priority(uint64_t arg[]){
    uint64_t priority = (uint64_t)arg[0];
    lab6_set_priority(priority);
    return 0;
}
static int (*syscalls[])(uint64_t arg[]) = {
    [SYS_exit]              sys_exit,
    [SYS_fork]              sys_fork,
    [SYS_wait]              sys_wait,
    [SYS_exec]              sys_exec,
    [SYS_yield]             sys_yield,
    [SYS_kill]              sys_kill,
    [SYS_getpid]            sys_getpid,
    [SYS_putc]              sys_putc,
    [SYS_pgdir]             sys_pgdir,
    [SYS_gettime]           sys_gettime,
    [SYS_lab6_set_priority]  sys_lab6_set_priority,
};

#define NUM_SYSCALLS        ((sizeof(syscalls)) / (sizeof(syscalls[0])))

/* 系统调用入口：从 current->tf 取号（a0）和参数（a1~a5），查表分发，
 * 把返回值写回 tf->gpr.a0（不是 return —— 我们是从 trapframe 恢复现场的）。
 * 分发表用指定初始化器写，中间有空洞（0、5~9、11、13~17 ...），
 * 所以必须判两道：num < NUM_SYSCALLS 且 表项非 NULL。 */
void
syscall(void)
{
    struct trapframe *tf = current->tf;
    uint64_t arg[5] = {
        tf->gpr.a1, tf->gpr.a2, tf->gpr.a3, tf->gpr.a4, tf->gpr.a5,
    };
    uint64_t num = tf->gpr.a0;
    int ret = -E_INVAL;

    if (num < NUM_SYSCALLS && syscalls[num] != NULL)
    {
        ret = syscalls[num](arg);
    }
    tf->gpr.a0 = ret;
}




