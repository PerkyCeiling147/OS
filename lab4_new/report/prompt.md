# Lab 4 spec 与提示词记录

## 一、第一棒（章伟健）：虚拟内存页操作

### 1.1 把启动页表的大页换成三级映射

````markdown
现在内核能启动了。下一步是让页表"可被软件逐页验证"。

问题：`entry.S` 给根表第 511 项放的是一个1 GB 大页，它是叶子节点，
`get_pte()` 无法在这样的项上继续往下走表。而 `pmm_init()` 之后的
`check_boot_pgdir()` 会这样校验：

```c
for (i = ROUNDDOWN(KERNBASE, PGSIZE); i < npage * PGSIZE; i += PGSIZE) {
    assert((ptep = get_pte(boot_pgdir_va, (uintptr_t)KADDR(i), 0)) != NULL);
    assert(PTE_ADDR(*ptep) == i);
}
```

所以必须把第 511 项从"1 GB 叶子"换成"指向二级表的指针"，并建出完整的三级映射。

要求：
1. 用 `alloc_page()` 拿一张临时根表，`memset` 清零；
2. 在临时根表上 `boot_map_segment()` 建 1 GB 恒等映射，权限至少包含 `PTE_W | PTE_R | PTE_X`；
3. 一次性把第 511 项换到 `boot_pgdir_va`，然后 `flush_tlb()`，最后把临时根表页还回空闲池；
4. 打印一行"页表已重建"和重建后的区间，方便对照串口输出。

不要修改 `get_pte()`、`boot_map_segment()` 本身的实现，也不要改 `boot_pgdir_va` / `boot_pgdir_pa`
的赋值位置（`pmm_init()` 里会把它们指向 `boot_page_table_sv39`）。
````

### 1.2 功能模块一 —— `page_insert()` / `page_remove()`

````markdown
现在实现 `//LAB4 function1` 标记块里的三个函数。

`page_insert(pde_t *pgdir, struct Page *page, uintptr_t la, uint32_t perm)`：
把物理页 `page` 映射到线性地址 `la`，`perm` 是 `PTE_R/W/X/U` 的组合。
成功返回 0，中间级页表页分配失败返回 `-E_NO_MEM`。

要求按下面的顺序处理，这部分是本实验最容易写错的地方：
1. `get_pte(pgdir, la, 1)` 定位；返回 `NULL` 时直接返回 `-E_NO_MEM`，不要留下半成品映射；
2. 先 `page_ref_inc(page)`；
3. 若 `*ptep & PTE_V`（原来已有映射），必须分两种情况：
   同一物理页 → 引用计数不变（`+1` 后立刻 `-1` 抵消，只更新权限）；
   不同物理页 → 旧页 `page_ref_dec`，减到 0 时 `free_page`；
4. 写新 PTE（`pte_create(page2ppn(page), PTE_V | perm)`）；
5. `tlb_invalidate(pgdir, la)`。

`page_remove(pde_t *pgdir, uintptr_t la)`：
必须幂等，地址本来没有映射时安静返回，不把"未映射"当异常。
用 `get_pte(pgdir, la, 0)`，`create = 0` 时不会新建页表页；
判定要同时看 `ptep != NULL && (*ptep & PTE_V)`，因为"返回 NULL"不等于"这一格是空的"。
删到引用计数为 0 才 `free_page`，然后 `*ptep = 0` 并刷 TLB。

约束：不要回收页表页（`page_remove` 只删叶子 PTE）；不要改 `get_pte()` / `get_page()` /
`check_pgdir()`；`tlb_invalidate()` 保持框架原样。
此时`make grade` 应出现 `-check PMM: OK`、`Total Score: 10/30`。
````

### 1.3 运行期排错（切页表后静默死循环，随后低地址访问缺页）

````markdown
页表重建的代码写完了，但内核卡死：串口打印到"根表第 511 项已替换"之后就没有了，
既没有 panic 也没有异常信息。

已知证据：
1. 用 `qemu-system-riscv64 ... -d int -D /tmp/int.log` 抓异常日志，统计后有一百多万次
   `exec_page_fault`，`epc` 先指向 `cprintf` 的地址，之后固定在内核入口；
2. 打印过 `satp`、`boot_pgdir_pa` 和第 511 项的值，都符合预期
   （`satp = 0x8000000000080208`、`PPN = 0x80208`、`root[511] = 0x20102c11`）；
3. 用软件方式按 `PDE_ADDR` 逐级走表，得到的叶子 PTE 也是对的
   （`0x200800cf`，指向 `0x80200000`）。

请只根据这些证据给出最可能的根因和最小改动的修复。
提示方向：`sfence.vma` 之后 TLB 被清空，下一条指令必须经新映射取指，
所以"内核映射的权限位"和"PTE 的保留位"都值得怀疑；本机 QEMU 的硬件 A/D 更新可能没有开启。

修好之后还会出现第二个现象：`check_pgdir()` 能过，但紧接着
`check_boot_pgdir()` 里的 `strcpy((void *)0x100, str)` 触发 `store_page_fault`（`tval = 0x100`），
随后内核"重新启动"，最后报
`kernel panic: page_init: dtb reported no usable memory (base=0x0, size=0x0)`。
注意这个 panic 是二次启动后的次生现象，不是根因。请在 `page_insert()` 里临时打印
`la / ptep / *ptep` 以及中间级表项的值来定位，定位完把调试输出删干净。

约束：不许修改框架测试；不许为了绕过问题而关闭分页或去掉 flush；
每次只改一处，改完说明"应该观察到的现象"和"对应的验证命令"。
````

---

## 二、第二棒（黄林林）：进程创建与初始化

### 2.1 根据任务材料确认 B 的职责范围

职责分析阶段的提示词记录如下。

````markdown
请阅读压缩包中的《任务分配》、实验指导书、实验流程图 proc.png，以及 lab4_new/kern/process/proc.c 的现有代码。

目前 A 已完成页表和异常处理，C 尚未实现调度。请回答：
1. B 应实现哪些函数，每个函数位于哪个文件；
2. B 与 A、C 的接口边界分别是什么；
3. B 完成后 Test Process Create 应检查哪些字段；
4. 哪些代码属于 A 或 C，B 不应修改。

约束：
- 只分析 B 的功能模块二，不要展开实现整个实验；
- 以 test_lab4.c 的实际断言为准；
- 注意该骨架中的 idleproc 是“当前启动现场的包装”，不是普通 fork 出来的线程。
````

### 2.2 实现进程创建与初始化模块

实现阶段的提示词记录如下。

````markdown
现在实现 Lab4 第二棒模块二，只修改 kern/process/proc.c 中
//LAB4 function2 YOUR CODE 标记区域，不修改 A 的 pmm/trap 代码，也不修改 C 的
schedule、proc_run、switch_to。

需要实现：
1. alloc_proc()
2. proc_init()
3. kernel_thread()
4. do_fork()
5. copy_thread()
6. copy_mm()

具体要求：
- alloc_proc 使用 kmalloc 分配 PCB 并清零；
  state=PROC_UNINIT、pid=-1、pgdir=boot_pgdir_pa，链表节点安全初始化；
- proc_init 初始化 proc_list 和 hash_list；
  把当前执行现场包装成 idleproc：pid=0、RUNNABLE、kstack=bootstack、
  need_resched=1、parent=NULL、mm=NULL、tf=NULL、context.ra=0；
  然后调用 kernel_thread(init_main, "Hello world!!", 0) 创建 initproc；
- kernel_thread 构造临时 trapframe：
  s0=fn、s1=arg、epc=kernel_thread_entry；
  status 从 sstatus 复制，置 SPP 和 SPIE，清 SIE；
- do_fork 按七步完成：
  alloc_proc → setup_kstack → copy_mm → copy_thread → 分配 PID 并加入 hash/list
  → wakeup_proc → 返回 pid；
  PID、hash、list 和 nr_process 的更新必须用 local_intr_save/restore 保护；
  setup_kstack 或 copy_mm 失败时必须逆序回收资源；
- copy_thread 在新内核栈顶放置 trapframe：
  子线程 a0=0，gpr.sp 指向新栈中的有效位置；
  context.ra=forkret，context.sp 指向 trapframe；
- copy_mm 在本实验中保持 proc->mm=NULL 并返回 0，因为内核线程共享内核地址空间。

完成后检查：
- TODO(B) 必须全部消失，LAB4 function2 注释填写学号 2413219；
- 不改变已有函数签名；
- 说明 forkret → forkrets → __trapret → sret → kernel_thread_entry 的首次运行链；
- make grade 目标为 Test Process Create 通过、Total Score 20/30。
````

### 2.3 审查首版代码并排查首次运行风险

完成首版代码后，按测试字段审查容易隐藏的运行期错误。

````markdown
六个函数已经完成。请以代码审查者的身份检查，不要直接假设首版实现正确。

已知需要重点检查：
1. idleproc 是否被误写成普通 fork 线程；它必须复用 bootstack，
   tf=NULL、context.ra=0；
2. copy_thread 是否同时设置了 context.sp 和 trapframe.gpr.sp；
   只设置 context.sp 会导致目标函数首次使用栈时访问非法地址；
3. kernel_thread 是否置 SPP/SPIE、清 SIE；
4. do_fork 失败时是否释放已经分配的 PCB 和内核栈；
5. PID、hash_list、proc_list 和进程计数是否在关中断区间更新；
6. initproc 的 parent 是否为 idleproc，context.ra/context.sp 是否均非 0。

请逐项给出：
- 当前代码是否满足；
- 若不满足，指出具体行和最小修复；
- 对应的测试断言；
- 修复后应该观察到的 make grade 输出。

只修复 B 的 function2 区域，不修改 A/C 的实现。
````

### 2.4 运行判分并解释首次运行链路

联调阶段的提示词记录如下。

````markdown
请根据当前代码和实际输出分析 B 模块是否完成。

已知 make grade 输出：
  -check PMM:              OK
  -check Process Create:   OK
  -check Schedule:         WRONG
  Total Score: 20/30

请说明：
1. 为什么 Schedule 失败不能说明 Process Create 失败；
2. idleproc 和 initproc 在 PID、内核栈、parent、tf、context.ra 上的区别；
3. initproc 的三行运行输出为什么是 B、C 联合验证；
4. 若最终整合版达到 30/30，B 为 C 提供了哪些可直接使用的上下文。

回答时同时给出 30 秒口述版本，控制在 200 字以内。
````

---

## 三、第三棒（曹紫煜）：进程调度

### 3.1 实现模块三

````markdown
前两棒已经拿下 [Test PMM] PASS 和 [Test Process Create] PASS，第三棒要补的是
//LAB4 function3 标记块，一共四个函数，验收看 make grade 的 -check Schedule: OK
和 Total Score: 30/30。

涉及三个文件：kern/schedule/sched.c 的 schedule()，kern/process/proc.c 的
proc_run() / cpu_idle()，kern/process/switch.S 的 switch_to()。

schedule()：本实验是最简单的 FIFO 轮转，按指导书的三种情况选 next。实现时下面几步
的先后顺序不能乱：
1. 整个"选择 + 切换"放在 local_intr_save(intr_flag) / local_intr_restore(intr_flag) 里，
   因为选好 next 后被时钟中断打断，中断看到的 current 和实际在跑的线程会不一致；
2. 先 current->need_resched = 0；
3. 起点：current 不是 idleproc 时从 &current->list_link 开始往后找；
   是 idleproc 时从 &proc_list 开始找；
4. 遍历用 do-while，list_next() 回到 &proc_list 时跳过，le2proc(le, list_link) 取 PCB；
   只接受 state == PROC_RUNNABLE 的进程；
5. 整圈没找到时用 idleproc 兜底，判断条件是
   next == NULL || next->state != PROC_RUNNABLE；
6. next->runs++；只有 next != current 才调 proc_run(next)。

proc_run(proc)：proc == current 时直接返回。否则关中断做三件事：
1. current = proc；
2. write_csr(satp, (SATP_MODE_SV39 << 60) | (proc->pgdir >> RISCV_PGSHIFT))；
3. flush_tlb()，然后 switch_to(&prev->context, &current->context)。

switch_to(from, to)：a0 = from，a1 = to。struct context 只有 14 个 uintptr_t
（ra、sp、s0~s11），只保存/恢复这 14 个 callee-saved 寄存器，偏移依次是 0、8、…、104，
最后 ret。不要保存 caller-saved（t0~t6、a0~a7），switch_to 是函数内切换，编译器已经处理。

cpu_idle()：while (1)，current->need_resched 为真时调用 schedule()。

约束：保留 //LAB4 function3 注释并把 YOUR CODE 换成学号 2413635；只改这三个文件，
不动第一、二棒的代码；不新增全局变量；页表切换不要用 libs/riscv.h 里的 lsatp()，
那是 Sv32 的遗留实现，拼不出 Sv39 需要的"模式位在 bit63~60、PPN 在 bit43~0"的格式。

写完后确认：make grade 三条 check ... OK、Total Score: 30/30；不注入测试直接运行时，
串口打印 idleproc pid = 0 / initproc pid = 1 和 this initproc, pid = 1, name = "init" 三行。
````

### 3.2 运行期排错

````markdown
四个函数写完了，但 make grade 仍是 20/30：-check Schedule: WRONG，
缺 [Test Schedule] PASS 和 this initproc, pid = 1, name = "init"。
直接跑 QEMU 时串口只反复打印 100 ticks，init_main 的三行输出一个字都没有。

目前掌握的信息：
1. 在 /tmp 的注入副本（不改源码）里给 schedule() 和 proc_run() 加调试打印，得到：
   DBG sched cur=0
   DBG sched next=1 st=2
   DBG run to=1 ra=...3314 sp=...6ee0 satp=0x80209
   DBG sched cur=1
   DBG sched next=0 st=2
   DBG run to=0 ra=...3896 sp=...8f90 satp=0x80209
   100 ticks
   即第一次切换（idle → init）成功，initproc 已开始执行并调用 schedule()，
   但第二次切换把 CPU 交回给了 idleproc，此后不再有任何切换。
2. proc_init() 里 idleproc->need_resched = 1；第一次调度时它在 schedule() 里被清 0，
   之后没有任何地方再把它置 1。
3. kern/trap/trap.c 的 IRQ_S_TIMER 分支只有 clock_set_next_event()、ticks++、
   打印和关机判断，不设置 need_resched。
4. proc_init() 第 358 行把 idleproc 也 list_add 进了 proc_list，
   且 idleproc->state = PROC_RUNNABLE；判分注入两个测试线程后，链表顺序是
   [测试线程2, 测试线程1, initproc, idleproc]。

结合上面四条证据，判断系统卡死在哪一步、根因是什么，并给出改动最小的修复方案。
可以先想两个问题：从 initproc 往后找，第一个 PROC_RUNNABLE 的进程是谁？
切回 idle 之后，还有谁会再把 need_resched 置 1，让 cpu_idle 的 if 成立？

修好之后的验证：make grade 回到 30/30；串口出现三行 init_main 输出；
objdump -d bin/kernel 检查 switch_to 的 14 组 sd/ld 偏移是 0、8、…、104，
与 struct context 字段顺序一致。

边界要求：框架自带的测试文件不能动；如果某个修复必须删掉 proc_init() 里的
list_add 才能成立，那说明方向错了，停下来重新分析，不要改第一、二棒的代码；
一次只验证一个改动；调试打印只加在 /tmp 副本上，正式源码始终保持干净。
````
