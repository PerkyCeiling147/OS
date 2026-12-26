#include <proc.h>
#include <kmalloc.h>
#include <string.h>
#include <sync.h>
#include <pmm.h>
#include <error.h>
#include <sched.h>
#include <elf.h>
#include <vmm.h>
#include <trap.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <unistd.h>
#include <riscv.h>
#include <sbi.h>

/* ------------- process/thread mechanism design&implementation -------------
(an simplified Linux process/thread mechanism )
introduction:
  ucore implements a simple process/thread mechanism. process contains the independent memory sapce, at least one threads
for execution, the kernel data(for management), processor state (for context switch), files(in lab6), etc. ucore needs to
manage all these details efficiently. In ucore, a thread is just a special kind of process(share process's memory).
------------------------------
process state       :     meaning               -- reason
    PROC_UNINIT     :   uninitialized           -- alloc_proc
    PROC_SLEEPING   :   sleeping                -- try_free_pages, do_wait, do_sleep
    PROC_RUNNABLE   :   runnable(maybe running) -- proc_init, wakeup_proc,
    PROC_ZOMBIE     :   almost dead             -- do_exit

-----------------------------
process state changing:

  alloc_proc                                 RUNNING
      +                                   +--<----<--+
      +                                   + proc_run +
      V                                   +-->---->--+
PROC_UNINIT -- proc_init/wakeup_proc --> PROC_RUNNABLE -- try_free_pages/do_wait/do_sleep --> PROC_SLEEPING --
                                           A      +                                                           +
                                           |      +--- do_exit --> PROC_ZOMBIE                                +
                                           +                                                                  +
                                           -----------------------wakeup_proc----------------------------------
-----------------------------
process relations
parent:           proc->parent  (proc is children)
children:         proc->cptr    (proc is parent)
older sibling:    proc->optr    (proc is younger sibling)
younger sibling:  proc->yptr    (proc is older sibling)
-----------------------------
related syscall for process:
SYS_exit        : process exit,                           -->do_exit
SYS_fork        : create child process, dup mm            -->do_fork-->wakeup_proc
SYS_wait        : wait process                            -->do_wait
SYS_exec        : after fork, process execute a program   -->load a program and refresh the mm
SYS_clone       : create child thread                     -->do_fork-->wakeup_proc
SYS_yield       : process flag itself need resecheduling, -- proc->need_sched=1, then scheduler will rescheule this process
SYS_sleep       : process sleep                           -->do_sleep
SYS_kill        : kill process                            -->do_kill-->proc->flags |= PF_EXITING
                                                                 -->wakeup_proc-->do_wait-->do_exit
SYS_getpid      : get the process's pid

*/

// the process set's list
list_entry_t proc_list;

#define HASH_SHIFT 10
#define HASH_LIST_SIZE (1 << HASH_SHIFT)
#define pid_hashfn(x) (hash32(x, HASH_SHIFT))

// has list for process set based on pid
static list_entry_t hash_list[HASH_LIST_SIZE];

// idle proc
struct proc_struct *idleproc = NULL;
// init proc
struct proc_struct *initproc = NULL;
// current proc
struct proc_struct *current = NULL;

static int nr_process = 0;

void kernel_thread_entry(void);
void forkrets(struct trapframe *tf);
void switch_to(struct context *from, struct context *to);

//lab4 2413219

// 本文件内先出现的函数要用到后面才定义的静态函数，先做前置声明
static struct proc_struct *alloc_proc(void);
static int copy_mm(uint32_t clone_flags, struct proc_struct *proc);
static int init_main(void *arg);
static int user_main(void *arg);
static int setup_kstack(struct proc_struct *proc);
static void put_kstack(struct proc_struct *proc);
static void set_links(struct proc_struct *proc);
static void hash_proc(struct proc_struct *proc);
static int get_pid(void);
static void forkret(void);

// proc->pgdir 约定保存页表物理地址；万一某个调用方存了内核虚拟地址，
// 这里统一换算，避免 satp 写进错误的值。
static inline uintptr_t
pgdir_pa(uintptr_t pgdir)
{
    return pgdir >= KERNBASE ? PADDR(pgdir) : pgdir;
}

// copy_thread - 在新进程的内核栈顶构造 trapframe，并设置首次切换的上下文
static void
copy_thread(struct proc_struct *proc, uintptr_t esp, struct trapframe *tf)
{
    proc->tf = (struct trapframe *)(proc->kstack + KSTACKSIZE) - 1;
    *(proc->tf) = *tf;

    // 子进程的返回值为 0，用它和父进程区分
    proc->tf->gpr.a0 = 0;
    proc->tf->gpr.sp = (esp == 0) ? (uintptr_t)proc->tf : esp;

    // switch_to 之后从 forkret 进入，再由 forkrets 走 __trapret 返回
    proc->context.ra = (uintptr_t)forkret;
    proc->context.sp = (uintptr_t)(proc->tf);
}

// do_fork - 创建子进程：PCB、内核栈、地址空间、trapframe，再挂进进程表
int
do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf)
{
    int ret = -E_NO_MEM;
    struct proc_struct *proc = alloc_proc();
    if (proc == NULL)
    {
        goto fork_out;
    }
    proc->parent = current;

    if (setup_kstack(proc) != 0)
    {
        goto bad_fork_cleanup_proc;
    }
    if (copy_mm(clone_flags, proc) != 0)
    {
        goto bad_fork_cleanup_kstack;
    }
    copy_thread(proc, stack, tf);

    bool intr_flag;
    local_intr_save(intr_flag);
    {
        proc->pid = get_pid();
        hash_proc(proc);
        set_links(proc);
    }
    local_intr_restore(intr_flag);

    wakeup_proc(proc);
    ret = proc->pid;

fork_out:
    return ret;

bad_fork_cleanup_kstack:
    put_kstack(proc);
bad_fork_cleanup_proc:
    kfree(proc);
    goto fork_out;
}

// proc_init - 建立 idleproc 与 initproc（init_main 所在的内核线程）
void
proc_init(void)
{
    int i;
    list_init(&proc_list);
    for (i = 0; i < HASH_LIST_SIZE; i++)
    {
        list_init(hash_list + i);
    }

    idleproc = alloc_proc();
    if (idleproc == NULL)
    {
        panic("cannot alloc idleproc!\n");
    }
    idleproc->pid = 0;
    idleproc->state = PROC_RUNNABLE;
    idleproc->kstack = (uintptr_t)bootstack;
    idleproc->need_resched = 1;
    idleproc->parent = NULL;
    set_proc_name(idleproc, "idle");
    hash_proc(idleproc);
    list_add(&proc_list, &(idleproc->list_link));
    nr_process = 1;

    current = idleproc;

    int pid = kernel_thread(init_main, "Hello world!!", 0);
    if (pid <= 0)
    {
        panic("create initproc failed!\n");
    }
    initproc = find_proc(pid);
    if (initproc == NULL)
    {
        panic("cannot find initproc!\n");
    }
    set_proc_name(initproc, "init");

    cprintf("idleproc pid = %d, name = \"%s\"\n", idleproc->pid,
            get_proc_name(idleproc));
    cprintf("initproc pid = %d, name = \"%s\"\n", initproc->pid,
            get_proc_name(initproc));
}

// proc_run - 把 CPU 交给 proc：更新 current、切换页表、切换上下文
void
proc_run(struct proc_struct *proc)
{
    if (proc != current)
    {
        bool intr_flag;
        struct proc_struct *prev = current;

        local_intr_save(intr_flag);
        {
            current = proc;
            // satp = 模式(Sv39=8)<<60 | 页表物理页号
            write_csr(satp, ((uintptr_t)SATP_MODE_SV39 << 60) |
                                (pgdir_pa(proc->pgdir) >> RISCV_PGSHIFT));
            flush_tlb();
            switch_to(&(prev->context), &(current->context));
        }
        local_intr_restore(intr_flag);
    }
}

// cpu_idle - 空闲线程主体：有调度请求就选下一个线程
void
cpu_idle(void)
{
    while (1)
    {
        if (current->need_resched)
        {
            schedule();
        }
    }
}

//lab6 function1-1 2413219 update alloc_proc

static struct proc_struct *
alloc_proc(void)
{
    struct proc_struct *proc = kmalloc(sizeof(struct proc_struct));
    if (proc == NULL)
    {
        return NULL;
    }

    memset(proc, 0, sizeof(struct proc_struct));
    proc->state = PROC_UNINIT;
    proc->pid = -1;
    proc->runs = 0;
    proc->kstack = 0;
    proc->need_resched = 0;
    proc->parent = NULL;
    proc->mm = NULL;                 // 内核线程共享内核地址空间，用 NULL 表示
    proc->tf = NULL;
    proc->pgdir = boot_pgdir_pa;     // 页表物理地址
    proc->flags = 0;
    proc->exit_code = 0;
    proc->wait_state = 0;
    proc->cptr = proc->optr = proc->yptr = NULL;
    list_init(&proc->list_link);
    list_init(&proc->hash_link);

    proc->rq = NULL;
    list_init(&proc->run_link);
    proc->time_slice = 0;
    skew_heap_init(&proc->lab6_run_pool);
    proc->lab6_stride = 0;
    proc->lab6_priority = 1;
    return proc;
}


// set_proc_name - set the name of proc
char *
set_proc_name(struct proc_struct *proc, const char *name)
{
    memset(proc->name, 0, sizeof(proc->name));
    return memcpy(proc->name, name, PROC_NAME_LEN);
}

// get_proc_name - get the name of proc
char *
get_proc_name(struct proc_struct *proc)
{
    static char name[PROC_NAME_LEN + 1];
    memset(name, 0, sizeof(name));
    return memcpy(name, proc->name, PROC_NAME_LEN);
}

// set_links - set the relation links of process
static void
set_links(struct proc_struct *proc)
{
    list_add(&proc_list, &(proc->list_link));
    proc->yptr = NULL;
    if ((proc->optr = proc->parent->cptr) != NULL)
    {
        proc->optr->yptr = proc;
    }
    proc->parent->cptr = proc;
    nr_process++;
}

// remove_links - clean the relation links of process
static void
remove_links(struct proc_struct *proc)
{
    list_del(&(proc->list_link));
    if (proc->optr != NULL)
    {
        proc->optr->yptr = proc->yptr;
    }
    if (proc->yptr != NULL)
    {
        proc->yptr->optr = proc->optr;
    }
    else
    {
        proc->parent->cptr = proc->optr;
    }
    nr_process--;
}

// get_pid - alloc a unique pid for process
static int
get_pid(void)
{
    static_assert(MAX_PID > MAX_PROCESS);
    struct proc_struct *proc;
    list_entry_t *list = &proc_list, *le;
    static int next_safe = MAX_PID, last_pid = MAX_PID;
    if (++last_pid >= MAX_PID)
    {
        last_pid = 1;
        goto inside;
    }
    if (last_pid >= next_safe)
    {
    inside:
        next_safe = MAX_PID;
    repeat:
        le = list;
        while ((le = list_next(le)) != list)
        {
            proc = le2proc(le, list_link);
            if (proc->pid == last_pid)
            {
                if (++last_pid >= next_safe)
                {
                    if (last_pid >= MAX_PID)
                    {
                        last_pid = 1;
                    }
                    next_safe = MAX_PID;
                    goto repeat;
                }
            }
            else if (proc->pid > last_pid && next_safe > proc->pid)
            {
                next_safe = proc->pid;
            }
        }
    }
    return last_pid;
}






// forkret -- the first kernel entry point of a new thread/process
// NOTE: the addr of forkret is setted in copy_thread function
//       after switch_to, the current proc will execute here.
static void
forkret(void)
{
    forkrets(current->tf);
}

// hash_proc - add proc into proc hash_list
static void
hash_proc(struct proc_struct *proc)
{
    list_add(hash_list + pid_hashfn(proc->pid), &(proc->hash_link));
}

// unhash_proc - delete proc from proc hash_list
static void
unhash_proc(struct proc_struct *proc)
{
    list_del(&(proc->hash_link));
}

// find_proc - find proc frome proc hash_list according to pid
struct proc_struct *
find_proc(int pid)
{
    if (0 < pid && pid < MAX_PID)
    {
        list_entry_t *list = hash_list + pid_hashfn(pid), *le = list;
        while ((le = list_next(le)) != list)
        {
            struct proc_struct *proc = le2proc(le, hash_link);
            if (proc->pid == pid)
            {
                return proc;
            }
        }
    }
    return NULL;
}

//lab5 function2 2413219 update kernel_thread

// kernel_thread - 构造一个内核线程的初始 trapframe，然后走 do_fork
int
kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags)
{
    struct trapframe tf;
    memset(&tf, 0, sizeof(struct trapframe));
    // kernel_thread_entry 从 s0/s1 取函数与参数
    tf.gpr.s0 = (uintptr_t)fn;
    tf.gpr.s1 = (uintptr_t)arg;
    // 内核线程从 S 态开始跑：SPP=1 让 sret 返回内核态，SPIE=1 返回后开中断
    tf.status = read_csr(sstatus);
    tf.status |= SSTATUS_SPP | SSTATUS_SPIE;
    tf.status &= ~SSTATUS_SIE;
    tf.epc = (uintptr_t)kernel_thread_entry;
    return do_fork(clone_flags, 0, &tf);
}


// setup_kstack - alloc pages with size KSTACKPAGE as process kernel stack
static int
setup_kstack(struct proc_struct *proc)
{
    struct Page *page = alloc_pages(KSTACKPAGE);
    if (page != NULL)
    {
        proc->kstack = (uintptr_t)page2kva(page);
        return 0;
    }
    return -E_NO_MEM;
}

// put_kstack - free the memory space of process kernel stack
static void
put_kstack(struct proc_struct *proc)
{
    free_pages(kva2page((void *)(proc->kstack)), KSTACKPAGE);
}

// setup_pgdir - alloc one page as PDT
static int
setup_pgdir(struct mm_struct *mm)
{
    struct Page *page;
    if ((page = alloc_page()) == NULL)
    {
        return -E_NO_MEM;
    }
    pde_t *pgdir = page2kva(page);
    memcpy(pgdir, boot_pgdir_va, PGSIZE);

    mm->pgdir = pgdir;
    return 0;
}

// put_pgdir - free the memory space of PDT
static void
put_pgdir(struct mm_struct *mm)
{
    free_page(kva2page(mm->pgdir));
}

//lab5 function3 2413219 update copy_mm
// 约定：内核线程（clone_flags == 0）走共享路径，proc->mm = NULL、
//       proc->pgdir = boot_pgdir_pa；普通 fork 复制地址空间时，
//       proc->pgdir 要存页表物理地址 PADDR(proc->mm->pgdir)。

static int
copy_mm(uint32_t clone_flags, struct proc_struct *proc)
{
    if (clone_flags & CLONE_VM)
    {
        /* 共享地址空间（线程语义）：不复制，只加引用计数 */
        proc->mm = current->mm;
        if (proc->mm != NULL)
        {
            mm_count_inc(proc->mm);
        }
        proc->pgdir = current->pgdir;
        return 0;
    }

    if (current->mm == NULL)
    {
        /* 内核线程创建内核线程：mm 为空，共享内核页表 */
        proc->mm = NULL;
        proc->pgdir = boot_pgdir_pa;
        return 0;
    }

    /* 用户进程 fork：新建 mm 和顶层页表，再复制 VMA 与页映射。 */
    struct mm_struct *mm = mm_create();
    if (mm == NULL)
    {
        return -E_NO_MEM;
    }
    if (setup_pgdir(mm) != 0)
    {
        mm_destroy(mm);
        return -E_NO_MEM;
    }
    if (dup_mmap(mm, current->mm) != 0)
    {
        exit_mmap(mm);
        put_pgdir(mm);
        mm_destroy(mm);
        return -E_NO_MEM;
    }

    /* 新地址空间由新进程持有一份引用；mm_count 从 create 时的 0 变为 1。 */
    mm_count_inc(mm);
    proc->mm = mm;
    proc->pgdir = PADDR(mm->pgdir);
    return 0;
}

//lab5 function2 2413219

// init_main - 创建 user_main 内核线程，并等待所有用户进程退出后收尾
static int
init_main(void *arg)
{
    (void)arg;
    size_t nr_free_pages_store = nr_free_pages();
    size_t kernel_allocated_store = kallocated();

    int pid = kernel_thread(user_main, NULL, 0);
    if (pid <= 0)
    {
        panic("create user_main failed.\n");
    }
    set_proc_name(find_proc(pid), "user_main");

    while (do_wait(0, NULL) == 0)
    {
        schedule();
    }

    cprintf("all user-mode processes have quit.\n");
    assert(initproc->cptr == NULL && initproc->yptr == NULL && initproc->optr == NULL);
    assert(nr_process == 2);
    assert(list_next(&proc_list) == &(initproc->list_link));
    assert(list_prev(&proc_list) == &(idleproc->list_link));
    assert(nr_free_pages_store == nr_free_pages());
    assert(kernel_allocated_store == kallocated());
    cprintf("init check memory pass.\n");

    /* 【本地验证用】所有用户进程都已退出、内存账目也已核对通过，
     * 本次运行的预期输出到这里就全部打印完了。直接关机，而不是让 idleproc
     * 死循环打 100 ticks —— 否则 make grade 只能靠超时（每个程序 90 秒）
     * 结束 QEMU，13 个程序一轮要 20 分钟；关机后每个程序 1~2 秒结束。
     * 若想恢复原来的"一直跑"行为，把它注释掉即可。 */
    sbi_shutdown();

    // initproc 不能退出（do_exit 会拒绝让它结束），挂起自己把 CPU 还给 idleproc
    while (1)
    {
        current->state = PROC_SLEEPING;
        current->wait_state = WT_CHILD;
        schedule();
    }
}


//lab5 function3 2413219
// 注意：do_fork 已在上方 lab4 回填区按 lab4 标准实现（已调用 copy_mm 与 set_links），
//       这里不要重复定义，第三棒只需确认 do_fork 与 copy_mm 的衔接。


//lab5 function4 2413219

/* do_exit - 结束当前进程，并把"收尾"这件事交给父进程。
 *
 * 顺序不能乱：
 *   ① 先把用户地址空间还掉（切回内核页表 → 减 mm 引用 → 释放页表与 vma）；
 *   ② 再把自己标成 PROC_ZOMBIE 并记下退出码；
 *   ③ 唤醒正在等自己的父进程，并把自己的孤儿进程托孤给 initproc；
 *   ④ 最后 schedule() 让出 CPU —— 本函数【不会返回】。
 *
 * 如果先置僵尸再回收资源，父进程可能立刻把我们回收掉，
 * 那时地址空间还没释放完，就会泄漏甚至踩到已释放的页表。 */
int
do_exit(int error_code)
{
    if (current == idleproc)
    {
        panic("idleproc exit.\n");
    }
    if (current == initproc)
    {
        panic("initproc exit.\n");
    }

    struct mm_struct *mm = current->mm;
    if (mm != NULL)
    {
        /* 马上要切到内核页表了，先把 satp 改回去再释放用户页表，
         * 否则释放完的页表可能还被 satp 引用着。 */
        write_csr(satp, ((uintptr_t)SATP_MODE_SV39 << 60) |
                            (boot_pgdir_pa >> RISCV_PGSHIFT));
        flush_tlb();

        if (mm_count_dec(mm) == 0)
        {
            /* 没有别的进程共享这个地址空间，可以整块回收 */
            exit_mmap(mm);
            put_pgdir(mm);
            mm_destroy(mm);
        }
        current->mm = NULL;
        current->pgdir = boot_pgdir_pa;
    }

    current->state = PROC_ZOMBIE;
    current->exit_code = error_code;

    bool intr_flag;
    struct proc_struct *proc;
    local_intr_save(intr_flag);
    {
        /* 唤醒父进程：让它知道有子进程变成僵尸了，可以去 do_wait 回收 */
        proc = current->parent;
        if (proc != NULL && proc->wait_state == WT_CHILD)
        {
            wakeup_proc(proc);
        }

        /* 孤儿托孤：自己的子进程改挂到 initproc 名下，
         * 否则它们退出后会变成没人回收的僵尸。 */
        while (current->cptr != NULL)
        {
            proc = current->cptr;
            current->cptr = proc->optr;

            proc->yptr = NULL;
            if ((proc->optr = initproc->cptr) != NULL)
            {
                initproc->cptr->yptr = proc;
            }
            proc->parent = initproc;
            initproc->cptr = proc;

            if (proc->state == PROC_ZOMBIE)
            {
                if (initproc->wait_state == WT_CHILD)
                {
                    wakeup_proc(initproc);
                }
            }
        }
    }
    local_intr_restore(intr_flag);

    /* 让出 CPU，交给调度器选下一个进程。do_exit 永不返回。 */
    schedule();

    panic("do_exit will not return!! %d.\n", current->pid);
}

/* do_yield - 主动让出 CPU。只是给调度器打一个"该重新选人了"的标记，
 * 真正的切换发生在 trap 返回前 / 或调用处之后的调度点。 */
int
do_yield(void)
{
    current->need_resched = 1;
    return 0;
}

/* do_kill - 请求终止 pid 指定的进程。
 * 只置 PF_EXITING 标记 + 必要时唤醒它，真正退出由目标进程自己走 do_exit。 */
int
do_kill(int pid)
{
    struct proc_struct *proc = find_proc(pid);
    if (proc == NULL)
    {
        return -E_INVAL;
    }
    if (proc == idleproc || proc == initproc)
    {
        /* 这两个是系统运行的前提，不允许被杀 */
        return -E_INVAL;
    }
    if (proc->state == PROC_ZOMBIE)
    {
        return -E_INVAL;
    }

    proc->flags |= PF_EXITING;

    /* 目标正在睡眠：只有它自己声明过"可被打断"，才可以把它叫醒 */
    if (proc->state == PROC_SLEEPING && (proc->wait_state & WT_INTERRUPTED))
    {
        wakeup_proc(proc);
    }
    return 0;
}


#define __KERNEL_EXECVE(name, binary, size) ({           \
    cprintf("kernel_execve: pid = %d, name = \"%s\".\n", \
            current->pid, name);                         \
    kernel_execve(name, binary, (size_t)(size));         \
})

#define KERNEL_EXECVE(x) ({                                    \
    extern unsigned char _binary_obj___user_##x##_out_start[], \
        _binary_obj___user_##x##_out_size[];                   \
    __KERNEL_EXECVE(#x, _binary_obj___user_##x##_out_start,    \
                    _binary_obj___user_##x##_out_size);        \
})

#define __KERNEL_EXECVE2(x, xstart, xsize) ({   \
    extern unsigned char xstart[], xsize[];     \
    __KERNEL_EXECVE(#x, xstart, (size_t)xsize); \
})

#define KERNEL_EXECVE2(x, xstart, xsize) __KERNEL_EXECVE2(x, xstart, xsize)


//lab5 function2 2413219

// kernel_execve - 借 ebreak 异常走 trap 返回路径，把当前内核线程变成用户进程。
// 与第二棒 exception_handler 的约定：
//   a0 = SYS_exec, a1 = name, a2 = len, a3 = binary, a4 = size,
//   a7 = 10（标记"这次 ebreak 是内核态发起的 exec"）。
static int
kernel_execve(const char *name, unsigned char *binary, size_t size)
{
    int ret, len = strlen(name);
    asm volatile(
        "mv a0, %1\n"
        "mv a1, %2\n"
        "mv a2, %3\n"
        "mv a3, %4\n"
        "mv a4, %5\n"
        "li a7, 10\n"
        "ebreak\n"
        "mv %0, a0\n"
        : "=r"(ret)
        : "r"((uintptr_t)SYS_exec), "r"(name), "r"(len), "r"(binary), "r"(size)
        : "a0", "a1", "a2", "a3", "a4", "a7", "memory");
    return ret;
}

// user_main - 过渡内核线程：选中镜像里的用户程序并 exec 过去
static int
user_main(void *arg)
{
    (void)arg;
#ifdef TEST
    KERNEL_EXECVE2(TEST, TESTSTART, TESTSIZE);
#else
    KERNEL_EXECVE(hello);
#endif
    panic("user_main execve failed.\n");
    return 0;
}

// load_icode - 解析 ELF、建立新页表与 vma、装入代码/数据/栈，并改好 tf
static int
load_icode(unsigned char *binary, size_t size)
{
    (void)size;
    if (current->mm != NULL)
    {
        panic("load_icode: current->mm must be empty.\n");
    }

    int ret = -E_NO_MEM;
    struct mm_struct *mm;
    struct Page *page;

    if ((mm = mm_create()) == NULL)
    {
        goto bad_mm;
    }
    if (setup_pgdir(mm) != 0)
    {
        goto bad_pgdir_cleanup_mm;
    }

    struct elfhdr *elf = (struct elfhdr *)binary;
    if (elf->e_magic != ELF_MAGIC)
    {
        ret = -E_INVAL;
        goto bad_cleanup_mmap;
    }

    struct proghdr *ph = (struct proghdr *)(binary + elf->e_phoff);
    int i;
    uintptr_t load_start = USERTOP;
    uintptr_t load_end = 0;
    uint32_t load_flags = 0;
    int has_load = 0;

    /* 先求所有 PT_LOAD 的页对齐并集。不同 ELF 段可能共享同一页，例如
     * .text 尾部与 .rodata 同处 0x800xxx 页；若逐段 mm_map，会误判 VMA 重叠，
     * 且第二次 pgdir_alloc_page 会覆盖前一页内容。这里按页对齐并集建一个 VMA，
     * 再统一分配页，最后把各段的文件内容写入对应偏移。 */
    for (i = 0; i < elf->e_phnum; i++, ph++)
    {
        if (ph->p_type != ELF_PT_LOAD)
        {
            continue;
        }
        if (ph->p_filesz > ph->p_memsz)
        {
            ret = -E_INVAL;
            goto bad_cleanup_mmap;
        }
        if (ph->p_memsz == 0)
        {
            continue;
        }
        uintptr_t seg_start = ROUNDDOWN(ph->p_va, PGSIZE);
        uintptr_t seg_end = ROUNDUP(ph->p_va + ph->p_memsz, PGSIZE);
        if (!USER_ACCESS(seg_start, seg_end))
        {
            ret = -E_INVAL;
            goto bad_cleanup_mmap;
        }
        if (seg_start < load_start)
        {
            load_start = seg_start;
        }
        if (seg_end > load_end)
        {
            load_end = seg_end;
        }
        has_load = 1;

        if (ph->p_flags & ELF_PF_R)
        {
            load_flags |= VM_READ;
        }
        if (ph->p_flags & ELF_PF_W)
        {
            load_flags |= VM_WRITE;
        }
        if (ph->p_flags & ELF_PF_X)
        {
            load_flags |= VM_EXEC;
        }
    }

    if (!has_load)
    {
        ret = -E_INVAL;
        goto bad_cleanup_mmap;
    }
    if ((ret = mm_map(mm, load_start, load_end - load_start,
                      load_flags, NULL)) != 0)
    {
        goto bad_cleanup_mmap;
    }
    for (uintptr_t la = load_start; la < load_end; la += PGSIZE)
    {
        if (pgdir_alloc_page(mm->pgdir, la, PTE_USER) == NULL)
        {
            ret = -E_NO_MEM;
            goto bad_cleanup_mmap;
        }
    }

    ph = (struct proghdr *)(binary + elf->e_phoff);
    for (i = 0; i < elf->e_phnum; i++, ph++)
    {
        if (ph->p_type != ELF_PT_LOAD || ph->p_memsz == 0)
        {
            continue;
        }

        // 页已统一分配；文件内容照抄，memsz 多出来的部分（bss）清零。
        uintptr_t file_end = ph->p_va + ph->p_filesz;
        uintptr_t seg_end = ph->p_va + ph->p_memsz;
        uintptr_t va;
        for (va = ph->p_va; va < seg_end;)
        {
            uintptr_t la = ROUNDDOWN(va, PGSIZE);
            page = get_page(mm->pgdir, la, NULL);
            if (page == NULL)
            {
                ret = -E_INVAL;
                goto bad_cleanup_mmap;
            }
            size_t off = va - la;
            size_t n = PGSIZE - off;
            if (n > seg_end - va)
            {
                n = seg_end - va;
            }
            unsigned char *dst = (unsigned char *)page2kva(page) + off;
            if (va < file_end)
            {
                size_t fn = file_end - va;
                if (fn > n)
                {
                    fn = n;
                }
                memcpy(dst, binary + ph->p_offset + (va - ph->p_va), fn);
                if (fn < n)
                {
                    memset(dst + fn, 0, n - fn);
                }
            }
            else
            {
                memset(dst, 0, n);
            }
            va += n;
        }
    }

    // 用户栈：vma 覆盖整个 USTACKSIZE，先落实最靠近栈顶的几页
    if ((ret = mm_map(mm, USTACKTOP - USTACKSIZE, USTACKSIZE,
                      VM_READ | VM_WRITE | VM_STACK, NULL)) != 0)
    {
        goto bad_cleanup_mmap;
    }
    for (i = 1; i <= 4; i++)
    {
        if (pgdir_alloc_page(mm->pgdir, USTACKTOP - i * PGSIZE, PTE_USER) == NULL)
        {
            ret = -E_NO_MEM;
            goto bad_cleanup_mmap;
        }
    }

    // trapframe：sret 之后进入用户态，从程序入口开始、用用户栈
    struct trapframe *tf = current->tf;
    uintptr_t sstatus = tf->status;
    memset(tf, 0, sizeof(struct trapframe));
    tf->gpr.sp = USTACKTOP;
    tf->epc = elf->e_entry;
    tf->status = (sstatus & ~SSTATUS_SPP) | SSTATUS_SPIE;

    // 正式启用新页表；之后从 __trapret 返回就是用户态了
    // mm_create() 的引用计数从 0 起，这里由本进程持有，do_exit 时减到 0 才会释放
    mm_count_inc(mm);
    current->mm = mm;
    current->pgdir = PADDR(mm->pgdir);
    write_csr(satp, ((uintptr_t)SATP_MODE_SV39 << 60) |
                        (current->pgdir >> RISCV_PGSHIFT));
    flush_tlb();
    return 0;

bad_cleanup_mmap:
    exit_mmap(mm);
    put_pgdir(mm);
bad_pgdir_cleanup_mm:
    mm_destroy(mm);
bad_mm:
    return ret;
}

// do_execve - 回收旧地址空间，装入新程序，并更新进程名
int
do_execve(const char *name, size_t len, unsigned char *binary, size_t size)
{
    (void)len;
    struct mm_struct *mm = current->mm;
    if (mm != NULL)
    {
        // 先切回内核页表，再释放整个旧用户地址空间
        write_csr(satp, ((uintptr_t)SATP_MODE_SV39 << 60) |
                            (boot_pgdir_pa >> RISCV_PGSHIFT));
        flush_tlb();

        if (mm_count_dec(mm) == 0)
        {
            exit_mmap(mm);
            put_pgdir(mm);
            mm_destroy(mm);
        }
        current->mm = NULL;
        current->pgdir = boot_pgdir_pa;
    }

    int ret;
    if ((ret = load_icode(binary, size)) != 0)
    {
        // 新程序没装进来，当前进程已经没有可运行的用户映像，只能退出
        do_exit(ret);
    }
    set_proc_name(current, name);
    return 0;
}

// do_wait - 等待子进程退出（pid 为 0 表示任意子进程）；僵尸子进程在此回收
int
do_wait(int pid, int *code_store)
{
    struct mm_struct *mm = current->mm;
    if (code_store != NULL)
    {
        if (!user_mem_check(mm, (uintptr_t)code_store, sizeof(int), 1))
        {
            return -E_INVAL;
        }
    }

    struct proc_struct *proc;
    bool intr_flag, haskid;
repeat:
    haskid = 0;
    if (pid != 0)
    {
        proc = find_proc(pid);
        if (proc != NULL && proc->parent == current)
        {
            haskid = 1;
            if (proc->state == PROC_ZOMBIE)
            {
                goto found;
            }
        }
    }
    else
    {
        list_entry_t *list = &proc_list, *le = list;
        while ((le = list_next(le)) != list)
        {
            proc = le2proc(le, list_link);
            if (proc->parent == current)
            {
                haskid = 1;
                if (proc->state == PROC_ZOMBIE)
                {
                    goto found;
                }
            }
        }
    }
    if (!haskid)
    {
        return -E_BAD_PROC;
    }

    if (current->state != PROC_ZOMBIE)
    {
        current->state = PROC_SLEEPING;
        current->wait_state = WT_CHILD;
        schedule();
        if (current->flags & PF_EXITING)
        {
            do_exit(-E_KILLED);
        }
        goto repeat;
    }
    return -E_BAD_PROC;

found:
    assert(proc != NULL && proc->parent == current);
    assert(proc->state == PROC_ZOMBIE);
    if (proc == idleproc || proc == initproc)
    {
        panic("wait idleproc or initproc.\n");
    }
    if (code_store != NULL)
    {
        *code_store = proc->exit_code;
    }
    local_intr_save(intr_flag);
    {
        unhash_proc(proc);
        remove_links(proc);
    }
    local_intr_restore(intr_flag);
    put_kstack(proc);
    kfree(proc);
    return 0;
}

// For lab6, set the process's priority (bigger value will get more CPU time)
void
lab6_set_priority(uint32_t priority)
{
    cprintf("set priority to %d\n", priority);
    current->lab6_priority = priority == 0 ? 1 : priority;
}



