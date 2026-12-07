#include <unistd.h>
#include <proc.h>
#include <syscall.h>
#include <trap.h>
#include <stdio.h>
#include <pmm.h>
#include <vmm.h>
#include <error.h>
#include <assert.h>

/* 下面这张分发表要用到这 9 个处理函数，而它们的定义放在文件末尾的
 * function1 区，所以先把原型声明出来（否则分发表里全是 implicit declaration）。 */
static int sys_exit(uint64_t arg[]);
static int sys_fork(uint64_t arg[]);
static int sys_wait(uint64_t arg[]);
static int sys_exec(uint64_t arg[]);
static int sys_yield(uint64_t arg[]);
static int sys_kill(uint64_t arg[]);
static int sys_getpid(uint64_t arg[]);
static int sys_putc(uint64_t arg[]);
static int sys_pgdir(uint64_t arg[]);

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
};

#define NUM_SYSCALLS        ((sizeof(syscalls)) / (sizeof(syscalls[0])))

//lab5 function1 2411559

/* ============================ 系统调用入口 ============================
 * syscall() 由 exception_handler 在识别到"用户态 ecall"或"kernel_execve 的
 * ebreak"之后调用。它从 current->tf 里取系统调用号和参数，分发到对应的
 * sys_* 处理函数，再把返回值写回 a0。
 *
 * 寄存器约定（与 user/libs/syscall.c 一致）：
 *   a0      : 系统调用号（返回时放返回值）
 *   a1 ~ a5 : 第 1 ~ 5 个参数
 *
 * 注意：分发表是用指定初始化器写的，中间有大量空洞（0、6~9、11~17 ...），
 *       所以不能只判 num < NUM_SYSCALLS，还必须判表项非 NULL，
 *       否则非法编号会调到空指针上。 */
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

/* ============================ 9 个处理函数 ============================
 * 每个函数把"统一编号的请求"翻译成具体的内核语义。
 * 凡带用户指针的参数都要过 user_mem_check（在对应的 do_* 里做）。 */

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
     *      若把它当地址表继续往下读，就会把物理内存当页表用，
     *      PDE_ADDR 会算出越界物理地址 → load access fault。
     *   ② 每一级都要判叶子：非叶子 PTE 的 R/W/X 全为 0，有任意一位就是叶子，
     *      不能再往下走。这也是 get_pte() 里"前两级一定要建表"的原因。 */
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
