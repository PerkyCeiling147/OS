#include <defs.h>
#include <mmu.h>
#include <memlayout.h>
#include <clock.h>
#include <trap.h>
#include <riscv.h>
#include <stdio.h>
#include <assert.h>
#include <console.h>
#include <vmm.h>
#include <kdebug.h>
#include <unistd.h>
#include <syscall.h>
#include <error.h>
#include <sched.h>
#include <sync.h>
#include <sbi.h>
#include <proc.h>

#define TICK_NUM 100

static void print_ticks()
{
    cprintf("%d ticks\n", TICK_NUM);
#ifdef DEBUG_GRADE
    /* priority 要跑 2000ms（200 tick），不能在第一个 100 tick 就 panic 掐掉；
     * 只有 CPU 已经空转到 idleproc 才说明被测程序真的跑完了（End of Test）。 */
    if (current == idleproc)
    {
        cprintf("End of Test.\n");
        panic("EOT: kernel seems ok.");
    }
#endif
}

/* idt_init - initialize IDT to each of the entry points in kern/trap/vectors.S */
void idt_init(void)
{
    extern void __alltraps(void);
    /* Set sscratch register to 0, indicating to exception vector that we are
     * presently executing in the kernel */
    write_csr(sscratch, 0);
    /* Set the exception vector address */
    write_csr(stvec, &__alltraps);
    /* Allow kernel to access user memory */
    set_csr(sstatus, SSTATUS_SUM);
}

/* trap_in_kernel - test if trap happened in kernel */
bool trap_in_kernel(struct trapframe *tf)
{
    return (tf->status & SSTATUS_SPP) != 0;
}

void print_trapframe(struct trapframe *tf)
{
    cprintf("trapframe at %p\n", tf);
    print_regs(&tf->gpr);
    cprintf("  status   0x%08x\n", tf->status);
    cprintf("  epc      0x%08x\n", tf->epc);
    cprintf("  tval 0x%08x\n", tf->tval);
    cprintf("  cause    0x%08x\n", tf->cause);
}

void print_regs(struct pushregs *gpr)
{
    cprintf("  zero     0x%08x\n", gpr->zero);
    cprintf("  ra       0x%08x\n", gpr->ra);
    cprintf("  sp       0x%08x\n", gpr->sp);
    cprintf("  gp       0x%08x\n", gpr->gp);
    cprintf("  tp       0x%08x\n", gpr->tp);
    cprintf("  t0       0x%08x\n", gpr->t0);
    cprintf("  t1       0x%08x\n", gpr->t1);
    cprintf("  t2       0x%08x\n", gpr->t2);
    cprintf("  s0       0x%08x\n", gpr->s0);
    cprintf("  s1       0x%08x\n", gpr->s1);
    cprintf("  a0       0x%08x\n", gpr->a0);
    cprintf("  a1       0x%08x\n", gpr->a1);
    cprintf("  a2       0x%08x\n", gpr->a2);
    cprintf("  a3       0x%08x\n", gpr->a3);
    cprintf("  a4       0x%08x\n", gpr->a4);
    cprintf("  a5       0x%08x\n", gpr->a5);
    cprintf("  a6       0x%08x\n", gpr->a6);
    cprintf("  a7       0x%08x\n", gpr->a7);
    cprintf("  s2       0x%08x\n", gpr->s2);
    cprintf("  s3       0x%08x\n", gpr->s3);
    cprintf("  s4       0x%08x\n", gpr->s4);
    cprintf("  s5       0x%08x\n", gpr->s5);
    cprintf("  s6       0x%08x\n", gpr->s6);
    cprintf("  s7       0x%08x\n", gpr->s7);
    cprintf("  s8       0x%08x\n", gpr->s8);
    cprintf("  s9       0x%08x\n", gpr->s9);
    cprintf("  s10      0x%08x\n", gpr->s10);
    cprintf("  s11      0x%08x\n", gpr->s11);
    cprintf("  t3       0x%08x\n", gpr->t3);
    cprintf("  t4       0x%08x\n", gpr->t4);
    cprintf("  t5       0x%08x\n", gpr->t5);
    cprintf("  t6       0x%08x\n", gpr->t6);
}

extern struct mm_struct *check_mm_struct;

//lab6 function1-2 2411559 update interrupt_handler

/* 返回 epc 处指令的长度：RISC-V 指令低两位为 11 是 32 位，否则是 16 位压缩指令 */
static inline int instruction_length(uintptr_t epc)
{
    uint16_t insn = *(uint16_t *)epc;
    return (insn & 0x3) == 0x3 ? 4 : 2;
}

/* 时钟中断：把节拍交给【当前调度类】，不要在这里写死 RR 或 Stride 的逻辑。
 * lab5 里这里是直接 current->need_resched = 1；lab6 改成
 * sched_class_proc_tick(current) —— 由 RR_proc_tick / stride_proc_tick 去消耗时间片。 */
void
interrupt_handler(struct trapframe *tf)
{
    // 最高位为 1 表示中断，去掉它得到中断号
    intptr_t cause = (intptr_t)(tf->cause << 1) >> 1;
    switch (cause)
    {
    case IRQ_S_SOFT:
        cprintf("Supervisor software interrupt\n");
        break;
    case IRQ_S_TIMER:
        clock_set_next_event();
        ticks++;
        if (current != NULL)
        {
            sched_class_proc_tick(current);
        }
        if (ticks % TICK_NUM == 0)
        {
            print_ticks();
        }
        break;
    default:
        print_trapframe(tf);
        break;
    }
}

//lab5 2411559
/* 与 kernel_execve 的接口约定（见 kernel_execve 的内联汇编）：
 *   kernel_execve 用 ebreak 发起“内核态的 exec 系统调用”，参数放在
 *   a0 = SYS_exec, a1 = name, a2 = len, a3 = binary, a4 = size, a7 = 10。
 * 所以断点分支必须先判 a7 == 10：是内核发起的就走 syscall()，
 * 否则才是真正的用户断点，需要推进 epc 再返回。 */
void
exception_handler(struct trapframe *tf)
{
    switch (tf->cause)
    {
    case CAUSE_MISALIGNED_FETCH:
        cprintf("Instruction address misaligned\n");
        if (current->mm != NULL)
        {
            current->flags |= PF_EXITING;
        }
        break;
    case CAUSE_ILLEGAL_INSTRUCTION:
        cprintf("Illegal instruction caught at 0x%x\n", tf->epc);
        if (current->mm != NULL)
        {
            /* 用户程序执行了非法指令：结束它，不要原地死循环 */
            current->flags |= PF_EXITING;
        }
        break;
    case CAUSE_BREAKPOINT:
        if (tf->gpr.a7 == 10)
        {
            /* kernel_execve 发起的 ebreak：当系统调用处理。
             * 注意【不要】推进 epc —— load_icode 已经把 tf->epc 改成了
             * 用户程序入口，sret 之后应当直接跳到用户态入口执行。 */
            syscall();
        }
        else
        {
            cprintf("Breakpoint caught at 0x%x\n", tf->epc);
            tf->epc += instruction_length(tf->epc);
        }
        break;
    case CAUSE_USER_ECALL:
        /* sepc 指向 ecall 本身，必须先前进 4 字节，
         * 否则返回用户态后会重复执行同一条 ecall。 */
        tf->epc += 4;
        syscall();
        break;
    case CAUSE_FETCH_PAGE_FAULT:
    case CAUSE_LOAD_PAGE_FAULT:
    case CAUSE_STORE_PAGE_FAULT:
        /* 合法 VMA 内的延迟映射/COW 写由 do_pgfault 修复，直接返回原指令重试。 */
        if (current->mm != NULL &&
            do_pgfault(current->mm, tf->cause, tf->tval) == 0)
        {
            break;
        }

        /* 内核地址空间自身缺页是内核 bug；用户态非法访问则终止进程。 */
        if (current->mm == NULL || trap_in_kernel(tf))
        {
            print_trapframe(tf);
            panic("unhandled page fault: cause = %d, tval = 0x%lx\n",
                  (int)tf->cause, (uintptr_t)tf->tval);
        }
        cprintf("page fault: pid = %d, cause = %d, badaddr = 0x%lx, epc = 0x%lx\n",
                current->pid, (int)tf->cause,
                (uintptr_t)tf->tval, (uintptr_t)tf->epc);
        current->flags |= PF_EXITING;
        break;
    default:
        print_trapframe(tf);
        break;
    }
}

void kernel_execve_ret(struct trapframe *tf, uintptr_t kstacktop);


static inline void trap_dispatch(struct trapframe *tf)
{
    if ((intptr_t)tf->cause < 0)
    {
        // interrupts
        interrupt_handler(tf);
    }
    else
    {
        // exceptions
        exception_handler(tf);
    }
}

/* *
 * trap - handles or dispatches an exception/interrupt. if and when trap() returns,
 * the code in kern/trap/trapentry.S restores the old CPU state saved in the
 * trapframe and then uses the iret instruction to return from the exception.
 * */
void trap(struct trapframe *tf)
{
    // dispatch based on what type of trap occurred
    //    cputs("some trap");
    if (current == NULL)
    {
        trap_dispatch(tf);
    }
    else
    {
        struct trapframe *otf = current->tf;
        current->tf = tf;

        bool in_kernel = trap_in_kernel(tf);

        trap_dispatch(tf);

        current->tf = otf;
        if (!in_kernel)
        {
            if (current->flags & PF_EXITING)
            {
                do_exit(-E_KILLED);
            }
            if (current->need_resched)
            {
                schedule();
            }
        }
    }
}
