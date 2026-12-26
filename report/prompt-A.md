# Lab 6 角色 A 的 spec 与 prompt

## 1. 回填前序实验代码

### Spec

- 保持 Lab 6 模板文件结构，只填充对应 Lab 2、Lab 3、Lab 5 注释区。
- 首次适配分配器必须维护按地址有序的空闲块、正确拆分和合并，并保持 `nr_free` 一致。
- `page_init()` 必须使用设备树给出的内存范围，保留内核、OpenSBI 和页描述符占用区域，并建立可被 `get_pte()` 遍历的内核页表。
- 陷入入口保存完整 trapframe；返回时正确恢复特权级、中断状态、用户栈指针和 `sscratch`。
- `proc.c` 以 Lab 6 模板为骨架，只从 Lab 5 按函数迁移，保留 `lab6_set_priority()`。

### Prompt

```text
你正在完成 RISC-V 上的 ucore Lab 6。请以当前 Lab 6 模板为骨架，不要整文件覆盖。
第一，在 kern/mm/default_pmm.c 中实现首次适配物理页分配器，要求空闲块按
物理地址升序，支持 init_memmap、alloc_pages、free_pages、相邻块合并和
nr_free_pages，并保持 PageProperty 语义。
第二，在 kern/mm/pmm.c 中实现 page_init：根据 dtb_get_memory 返回的范围建立
Page 数组，保留已占用区域，再建立三级 Sv39 内核页表。不要边使用边构造
半成品页表。
第三，在 kern/trap/trapentry.S 中实现 SAVE_ALL、RESTORE_ALL 和 __alltraps。
要求保存全部 trapframe，返回用户态时恢复 sscratch，sp 最后恢复。
第四，将 Lab 5 的 18 个进程管理函数按函数迁入 kern/process/proc.c，保留
Lab 6 模板已有的 lab6_set_priority，并确保 schedule 使用 Lab 6 调度类接口。
输出完整函数，不只给 diff，并列出可能影响上下游的接口变化。
```

## 2. 任务一：更新 `alloc_proc()`

### Spec

保留 Lab 2 到 Lab 5 已有的 PCB 初始化。新增 `rq`、`run_link`、`time_slice`、`lab6_run_pool`、`lab6_stride`、`lab6_priority` 的初始化：

- `rq = NULL`
- `list_init(&run_link)`
- `time_slice = 0`
- `skew_heap_init(&lab6_run_pool)`
- `lab6_stride = 0`
- `lab6_priority = 1`

不能把进程提前放入运行队列，也不能覆盖已有字段。

### Prompt

```text
在 kern/process/proc.c 的 //lab6 function1-1 位置完成 alloc_proc 的 Lab 6
更新。先核对 kern/process/proc.h 中 struct proc_struct 的真实字段。保留前序
实验对所有字段的初始化，再初始化 rq、run_link、time_slice、
lab6_run_pool、lab6_stride、lab6_priority。链表和斜堆节点必须使用提供的
list_init 与 skew_heap_init，不能只靠 memset。优先级初值必须大于零，且
alloc_proc 不能把新进程加入任何运行队列。给出完整函数并解释每个初值。
```

## 3. Challenge 1：FIFO 与 SJF

### Spec

- 不改动角色 B 的 `default_sched.c`。
- 新建 `default_sched_fifo.c` 与 `default_sched_sjf.c`。
- 两个类都实现 `init/enqueue/dequeue/pick_next/proc_tick` 五项接口。
- 在 `default_sched.h` 中声明外部符号。
- FIFO 按到达顺序服务；SJF 按预计工作量升序服务。
- ucore 没有预计 CPU 时间字段，因此 SJF 明确复用 `lab6_priority` 表示预计工作量，值越小预计越短。
- 提供用户态测试程序，输出开始、完成、周转和响应时间。

### Prompt

```text
在现有 ucore Lab 6 调度类框架下实现两个独立 Challenge 调度类：
1. 非抢占 FIFO：入队到队尾，pick_next 取队首，proc_tick 不抢占。
2. 非抢占 SJF：入队按预计工作量升序，相同估计保持先到先服务。
不要修改 default_sched.c。新文件分别为 default_sched_fifo.c 和
default_sched_sjf.c，并把 fifo_sched_class、sjf_sched_class 加入
default_sched.h 的 extern 声明。所有类必须维护 proc->rq、run_link、
rq->proc_num。由于实验 PCB 没有预计运行时间字段，SJF 可把
lab6_priority 解释为预计服务工作量，并在代码注释中写明该语义仅限 SJF。
另写 user/sched_compare.c，创建三个工作量不同的任务并输出可计算的
响应时间与周转时间。列出 FIFO 和 SJF 的优点、缺点、复杂度、饥饿风险和
适用场景。
```

## 4. 任务三分析用的阅读 prompt

```text
请通读 kern/schedule/sched.h、sched.c、default_sched.h 和调度类实现文件，
按以下顺序解释 Lab 6 调度框架：
1. sched_class 每个函数指针的作用与调用时机；
2. Lab 5 直接扫描 proc_list 与 Lab 6 run_queue 的差异；
3. sched_init、wakeup_proc、schedule 如何与具体算法解耦；
4. 内核启动到 sched_init 完成初始化、再到 proc_init 的调用顺序；
5. 从时钟中断到 proc_tick、need_resched、schedule、pick_next、
   dequeue、proc_run 的完整流程图；
6. 新增 Stride、FIFO 或 SJF 时需要改哪些文件，以及为什么无需改公共调度流程。
分析必须引用具体字段和函数调用，避免只复述算法定义。
```
