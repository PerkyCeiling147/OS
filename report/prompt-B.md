# Lab 6 角色 B 的 spec 与 prompt

> 覆盖：Lab 4 / Lab 5 回填（`switch.S`、`sched.c`、`syscall.c`、`trap.c`）、
> 任务二（`interrupt_handler` 接调度框架）、功能模块二（Round Robin）。

---

## 1. 回填 Lab 4 / Lab 5

### Spec

- 保持 Lab 6 模板文件结构，只填充对应 Lab 4、Lab 5 的注释区。
- `switch_to` 只保存/恢复 callee-saved 寄存器（`ra, sp, s0~s11`），顺序与 `struct context` 一致。
- `schedule()` **不能**沿用 Lab 5 扫描 `proc_list` 的写法，必须改走 `sched_class` 四步：
  `enqueue(current) → pick_next() → dequeue(next) → proc_run(next)`，空队列兜底 `idleproc`。
- `syscall()` 必须同时检查 `num < NUM_SYSCALLS` 和 `syscalls[num] != NULL`（分发表有空洞），
  返回值写回 `tf->gpr.a0`。
- `exception_handler` 保留 7 个 case；`CAUSE_BREAKPOINT` 先判 `a7 == 10`（kernel_execve），
  是则不推进 `epc`；否则按 `instruction_length` 推进 2 或 4 字节；`CAUSE_USER_ECALL` 先 `epc += 4`。
- `interrupt_handler` 的时钟分支改调 `sched_class_proc_tick(current)`，不再写死 `need_resched`。

### Prompt

```text
现在需要完成 RISC-V 上的 ucore Lab 6。请以当前 Lab 6 模板为骨架，不要整文件覆盖。

第一，在 kern/process/switch.S 中实现 switch_to：保存 from（a0）的 ra、sp、
s0~s11 到其 struct context，再从 to（a1）的 context 恢复这 14 个寄存器并 ret。
只处理 callee-saved 寄存器，顺序必须与 struct context 的字段顺序一致。

第二，在 kern/schedule/sched.c 中实现 schedule()。Lab 6 必须使用调度类接口：
先 current->need_resched = 0；若 current->state == PROC_RUNNABLE 则
sched_class_enqueue(current)；然后 next = sched_class_pick_next()，非空时
sched_class_dequeue(next)；若 next == NULL 则 next = idleproc；next->runs++；
若 next != current 则 proc_run(next)。整个流程用 local_intr_save/restore 包住。
不要沿用 Lab 5 扫描 proc_list 的写法。

第三，在 kern/syscall/syscall.c 中实现 syscall() 和 9 个 sys_*（exit/fork/wait/
exec/yield/kill/getpid/putc/pgdir）。参数是 tf->gpr.a1~a5，号是 tf->gpr.a0，
返回值写回 tf->gpr.a0。查表必须同时检查 num < NUM_SYSCALLS 和 syscalls[num]
!= NULL。Lab 6 模板已有的 sys_gettime 与 sys_lab6_set_priority 必须保留。

第四，在 kern/trap/trap.c 中实现异常与中断处理：
- interrupt_handler 的 IRQ_S_TIMER 分支：clock_set_next_event()、ticks++、
  current != NULL 时调用 sched_class_proc_tick(current)、每 TICK_NUM 打印；
- exception_handler 有 7 个 case：MISALIGNED_FETCH、ILLEGAL_INSTRUCTION、
  BREAKPOINT（先判 a7 == 10 走 syscall 且不推进 epc，否则按指令长度推进）、
  USER_ECALL（先 tf->epc += 4 再 syscall）、FETCH/LOAD/STORE_PAGE_FAULT
  （先 do_pgfault，修不了且内核态则 panic，否则 PF_EXITING）。
输出完整函数，不只给 diff，并列出可能影响上下游的接口变化。
```

---

## 2. 任务二：更新 `interrupt_handler()`

### Spec

保留 Lab 3 已有的中断处理代码，只改 `IRQ_S_TIMER` 分支：

- 继续调用 `clock_set_next_event()` 和 `ticks++`；
- 把原来写死的 `current->need_resched = 1` 换成 `sched_class_proc_tick(current)`；
- 保留每 `TICK_NUM` 的 `print_ticks()`；
- 不能删除其他中断原因的处理。

### Prompt

```text
在 kern/trap/trap.c 的 //lab6 function1-2 位置完成 interrupt_handler 的 Lab 6
更新。保留 Lab 3 的中断处理代码，只改 IRQ_S_TIMER 分支：继续调用
clock_set_next_event() 和 ticks++，把原来的 current->need_resched = 1 删除，
改成在 current != NULL 时调用 sched_class_proc_tick(current)，由当前调度类的
proc_tick 去递减 time_slice 并在耗尽时置 need_resched。保留每 TICK_NUM 的
print_ticks() 和 IRQ_S_SOFT 分支。注意不要在中断处理函数里直接实现某一种
调度算法。给出完整函数并解释为什么不能写死 need_resched。
```

---

## 3. 功能模块二：Round Robin

### Spec

在 `kern/schedule/default_sched.c` 实现 `RR_init`、`RR_enqueue`、`RR_dequeue`、
`RR_pick_next`、`RR_proc_tick`，并定义 `struct sched_class default_sched_class`：

- `name` 必须是 **`"RR_scheduler"`**（官方注入测试 `strcmp` 精确比对）；
- 只用 `rq->run_list` 链表，`lab6_run_pool` 保持 NULL；
- `enqueue`：插到队尾；`time_slice` 无效（`<=0` 或 `> max`）时重置为 `max_time_slice`；
  维护 `proc->rq` 与 `rq->proc_num`；
- `dequeue`：从链表摘除并复位节点，`proc->rq = NULL`，`proc_num--`；
- `pick_next`：取队首，空队列返回 NULL；
- `proc_tick`：`time_slice--`，减到 0 时置 `need_resched = 1`；
- 重复入队、空队列、时间片无效等边界要处理，必要时 `assert`。

> 依赖：必须先有 Lab 6 框架的 `schedule()`（走 `sched_class`）。否则 RR 写对了也不会被调用。

### Prompt

```text
现在需要完成 ucore Lab 6 的功能模块二（Round Robin 调度器）。请先阅读
kern/schedule/sched.h 中的 struct sched_class 与 struct run_queue，以及
kern/process/proc.h 中的 struct proc_struct。在 kern/schedule/default_sched.c
的 //lab6 function2 位置实现五个接口并定义 default_sched_class：

1. RR_init(rq)：list_init(&rq->run_list)，rq->proc_num = 0，
   rq->max_time_slice = MAX_TIME_SLICE，rq->lab6_run_pool = NULL。
2. RR_enqueue(rq, proc)：assert 进程不在队列里（proc->rq == NULL 且
   list_empty(&proc->run_link)）；用 list_add_before(&rq->run_list,
   &proc->run_link) 挂到队尾；若 time_slice <= 0 或 > max_time_slice 则重置为
   max_time_slice；proc->rq = rq；rq->proc_num++。
3. RR_dequeue(rq, proc)：assert(proc->rq == rq && !list_empty(&proc->run_link))；
   proc->rq = NULL；list_del_init(&proc->run_link)；rq->proc_num--。
4. RR_pick_next(rq)：空队列返回 NULL，否则返回
   le2proc(list_next(&rq->run_list), run_link)。
5. RR_proc_tick(rq, proc)：time_slice > 0 时减一；减到 0 时 proc->need_resched = 1。

最后定义：
  struct sched_class default_sched_class = {
      .name = "RR_scheduler", .init = RR_init, .enqueue = RR_enqueue,
      .dequeue = RR_dequeue, .pick_next = RR_pick_next, .proc_tick = RR_proc_tick,
  };
name 必须精确为 "RR_scheduler"。不要修改 sched.c 的调度流程。请说明每个
接口对应 sched_class 中的哪一项、以及空队列/重复入队/时间片无效各自怎么处理。
```

---
