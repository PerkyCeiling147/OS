# Lab 6 角色 C 的 spec 与 prompt

> 覆盖：Lab 4 / Lab 5 回填（`kern/mm/pmm.c` 的 `page_remove` / `page_insert` / `copy_range`、
> `kern/mm/vmm.c` 的 `dup_mmap` / `do_pgfault`、`kern/mm/mmu.h` 的 `PTE_COW`）、
> 功能模块三（Stride 调度器，`kern/schedule/default_sched_stride.c`）、
> 切换调度类（`kern/schedule/sched.c` 的 `sched_init`）。
> 每一节先写我整理的 spec，再写实际发给 AI 的 prompt 原文。
> 报告里要求的「完整 prompt」指的就是第 2 节那段（和 `实验报告-C.md` 3.4 节一字不差）。

---

## 1. 回填 Lab 4 / Lab 5 的 mm（含 COW）

### Spec

- 只填 Lab 6 模板里 `//lab4 请补充你在lab4中的代码` / `//lab5 请补充你在lab5中的代码` 标注区，
  不动 A 的 `page_init` 区域，也不动 `proc.c`。
- `page_remove(pgdir, la)`：`get_pte(pgdir, la, 0)`（**不创建**页表），有表项才交给
  `page_remove_pte` 去 `page_ref_dec` / 归零释放 / 清 PTE / 刷 TLB。
- `page_insert(pgdir, page, la, perm)`：
  1. `get_pte(pgdir, la, 1)`，失败返回 `-E_NO_MEM`；
  2. **先** `page_ref_inc(page)`，再处理旧映射（旧页与 `page` 相同只减一次；不同则旧页 `ref--`，
     归零释放）；
  3. `pte = pte_create(page2ppn(page), PTE_V | perm)`，顺手把 `PTE_A | PTE_D` 也置上
     （不依赖硬件/模拟器是否自动置位；实测本机 QEMU 会自己置，预置只是保险）；
  4. 同步路径上中间级页表项的 `U` 位：Sv39 规定非叶子 PTE 的 `U` 必须为 0，而 `get_pte`
     建中间表时统一写了 `PTE_U|PTE_V`。`set_parent_u` 对非 `boot_pgdir_va` 的页表一律清 `U`；
     对 `boot_pgdir_va` 按 `perm` 正常置/清（`check_pgdir()` 里先断言 `boot_pgdir_va[0] & PTE_U`，
     后面又要求一次 `perm = 0` 的插入把 `U` 清掉）；
  5. `tlb_invalidate`。
- `copy_range(to, from, start, end, share)`（带 COW）：
  - 逐页（`start += PGSIZE`）`get_pte(from, start, 0)`；这一页没有二级页表则
    `start = ROUNDDOWN(start + PTSIZE, PTSIZE)` 跳过整个 2MB 区域；`*ptep` 无效（VMA 内尚未
    落实的页）直接跳过；
  - `perm = *ptep & PTE_USER`（只取 R/W/X/U/V，不搬 RSW 里的软件位）；
  - `share == 0`：`alloc_page` → `memcpy` → `page_insert(to, npage, start, perm)`，失败释放新页返回
    `-E_NO_MEM`；
  - `share == 1`（fork 的 COW 共享）：
    - `need_cow = (perm & PTE_W) || (*ptep & PTE_COW)` —— 父页可写、**或**父页已经是 COW 页
      （二次 fork 继承 COW）都要标 COW，防止子进程绕过 COW 写共享页；
    - `need_cow` 时 `perm = (perm & ~PTE_W) | PTE_COW`；
    - `page_insert(to, page, start, perm)` 让子、父共享同一物理页（ref+1）；
    - 父进程（`from`）那一侧也要摘掉 `PTE_W`、置 `PTE_COW` 并 `tlb_invalidate(from, start)`；
    - 只读页（`VM_READ`/`VM_EXEC`、无 `PTE_W` 且无 `PTE_COW`）只共享、不标 COW：本来就不能写，
      没有写时复制的必要。
- `dup_mmap(to, from)`：遍历 `from->mmap_list` 的每个 VMA，`vma_create` 同区间同权限的 `nvma`，
  `insert_vma_struct(to, nvma)`，再 `copy_range(to->pgdir, from->pgdir, vm_start, vm_end, 1)`；
  失败返回 `-E_NO_MEM`，由调用方 `copy_mm` 统一 `exit_mmap + put_pgdir + mm_destroy`。
- `do_pgfault(mm, error_code, addr)`（`error_code` 在本实验直接是 RISC-V `scause`：
  FETCH=12、LOAD=13、STORE=15）：
  1. `find_vma(mm, addr)`，找不到或 `vma->vm_start > addr` → `-E_INVAL`；`pgfault_num++`；
  2. 按故障类型查 VMA 权限：取指要 `VM_EXEC`，写要 `VM_WRITE`，读故障要 `VM_READ|VM_EXEC` 之一；
  3. 由 VMA 权限拼 PTE 权限：`PTE_U` 恒置；`VM_WRITE` 要同时给 `PTE_R|PTE_W`（Sv39 无只写页）；
  4. `ptep = get_pte(mm->pgdir, la, 1)`，失败 `-E_NO_MEM`；
  5. `*ptep == 0`：VMA 内首次访问 → `pgdir_alloc_page(mm->pgdir, la, perm)`（就是
     `alloc_page` + `page_insert`，不负责清零内存）；
  6. `is_write && (*ptep & PTE_COW)`：
     - `page_ref(page) == 1`：只剩自己 → 就地清 `PTE_COW`、恢复 `PTE_W`（保留 A/D）、刷 TLB；
     - `page_ref(page) > 1`：`alloc_page` → `memcpy` → `page_insert(mm->pgdir, npage, la, perm|PTE_W)`
       （旧页 `ref--` 由 `page_insert` 统一做，失败则 `free_page(npage)` 返回 `-E_NO_MEM`）；
  7. 其余（页表项存在却仍缺页、无 COW 的只读页被写、非可执行页被取指）→ `-E_INVAL`，
     `exception_handler` 看到修不了就给用户进程致命信号；
  8. 成功返回 0，`exception_handler` 原 `epc` 重试指令。
- `mmu.h` 新增 `#define PTE_COW 0x100`（Sv39 PTE 的 RSW[0]，硬件忽略，软件自用）。

### Prompt

```text
你正在完成 RISC-V（Sv39 三级页表）上的 ucore Lab 6。请只填充 kern/mm/pmm.c 中
//lab4 与 //lab5 两个标注区（exit_range 之后、tlb_invalidate 之前），以及
kern/mm/vmm.c 中 //lab5 标注区（dup_mmap 与 do_pgfault），并在 kern/mm/mmu.h
PTE_SOFT 旁边加 #define PTE_COW 0x100。不要改 page_init，不要改 proc.c。

第一，pmm.c 的 page_remove(pgdir, la)：get_pte(pgdir, la, 0) 拿不到就什么也不做；
拿到就调用本文件已有的 page_remove_pte(pgdir, la, ptep) 完成 ref--、归零释放、
清表项和刷 TLB。

第二，pmm.c 的 page_insert(pgdir, page, la, perm)：get_pte(pgdir, la, 1)，失败返回
-E_NO_MEM；先 page_ref_inc(page)；若原 *ptep 有效，取旧页 old = pte2page(*ptep)：
old == page 时把刚才多加的一次减回去，否则 page_ref_dec(old) 且 ref 归零就 free_page(old)；
再写 *ptep = pte_create(page2ppn(page), PTE_V | perm) | PTE_A | PTE_D（在 PTE_V | perm 的基础上
顺手把 A/D 也置上，不依赖硬件是否代置）；
然后同步 la 路径上两级中间页表项（pdep1、pdep0）的 U 位：Sv39 要求非叶子 PTE 的 U=0，
而 get_pte 造中间表时写了 PTE_U|PTE_V，所以当 perm 不含 PTE_U 时要清掉 pdep1/pdep0 的 U，
含 PTE_U 时置上；注意 boot_pgdir_va 要按 perm 正常置/清 U（check_pgdir 既断言过它带 PTE_U，
也断言过 perm=0 的插入会把 U 清掉），只有其他 pgdir 才一律清 U。
最后 tlb_invalidate(pgdir, la)，返回 0。

第三，pmm.c 的 copy_range(to, from, start, end, share)，带写时复制（COW）：
start/end 页对齐且 USER_ACCESS；循环 start += PGSIZE：
  ptep = get_pte(from, start, 0)；若为空（该 2MB 没有二级页表），start 跳到
  ROUNDDOWN(start + PTSIZE, PTSIZE) 继续；若 *ptep 无效（VMA 内还没落实的页）跳过；
  否则 page = pte2page(*ptep)，perm = *ptep & PTE_USER；
  share==0：alloc_page 新页、memcpy 整页、page_insert(to, npage, start, perm)，
           失败 free_page 且返回 -E_NO_MEM；
  share==1：need_cow = (perm & PTE_W) != 0 || (*ptep & PTE_COW) != 0；
            need_cow 时把 perm 改成 (perm & ~PTE_W) | PTE_COW；
            page_insert(to, page, start, perm)（两边共享同一物理页，引用计数 +1）；
            need_cow 时还要把父侧 *ptep 改成 (*ptep & ~PTE_W) | PTE_COW 并
            tlb_invalidate(from, start)；只读页不标 COW。
循环结束返回 0。要求 share 分支对二次 fork（父页已是 COW、W 已被清）也能正确继承 COW。

第四，vmm.c 的 dup_mmap(to, from)：遍历 from->mmap_list 的每个 vma，vma_create 出
同 vm_start/vm_end/vm_flags 的 nvma，insert_vma_struct(to, nvma)，
copy_range(to->pgdir, from->pgdir, vma->vm_start, vma->vm_end, 1)；任一 VMA 失败返回
-E_NO_MEM（清理由调用方 copy_mm 做：exit_mmap + put_pgdir + mm_destroy）。

第五，vmm.c 的 do_pgfault(mm, error_code, addr)，注意 error_code 是 RISC-V scause
（CAUSE_FETCH_PAGE_FAULT/CAUSE_LOAD_PAGE_FAULT/CAUSE_STORE_PAGE_FAULT）：
find_vma(mm, addr)，无效则 cprintf 并返回 -E_INVAL；pgfault_num++；
按 is_exec = (error_code==CAUSE_FETCH_PAGE_FAULT)、is_write = (error_code==
CAUSE_STORE_PAGE_FAULT) 查 VMA 权限（exec 要 VM_EXEC；write 要 VM_WRITE；否则读故障要
VM_READ|VM_EXEC 之一），不符就往回 -E_INVAL；
拼 perm：PTE_U 恒有；VM_READ → PTE_R；VM_WRITE → PTE_R|PTE_W；VM_EXEC → PTE_X；
la = ROUNDDOWN(addr, PGSIZE)；ptep = get_pte(mm->pgdir, la, 1)，空则 -E_NO_MEM；
若 *ptep == 0：pgdir_alloc_page(mm->pgdir, la, perm)，失败 -E_NO_MEM；
否则若 is_write 且 *ptep & PTE_COW：page = pte2page(*ptep)；
  page_ref(page) == 1：就地 *ptep = (*ptep & ~PTE_COW) | PTE_W | PTE_A | PTE_D 并
     tlb_invalidate(mm->pgdir, la)；
  否则 alloc_page 新页、memcpy 整页、page_insert(mm->pgdir, npage, la, perm | PTE_W)
     （旧页 ref-- 交给 page_insert），失败 free_page(npage) 返回 -E_NO_MEM；
其余情况返回 -E_INVAL。成功返回 0。
同时扮演审查者：指出上述流程里引用计数/TLB/权限位容易错的地方。输出完整函数，不只给 diff。
```

---

## 2. 功能模块三：Stride Scheduling

### Spec

在 `kern/schedule/default_sched_stride.c` 的 `//lab6 function3` 位置实现：

| 接口 | 要点 |
|---|---|
| `proc_stride_comp_f(a, b)` | 取 `le2proc(..., lab6_run_pool)`，用**有符号差值** `(int32_t)(p->lab6_stride - q->lab6_stride)` 比较，**归一化**成 `-1 / 0 / 1`（`skew_heap_merge` 只认 `== -1` 为 a 更小） |
| `stride_init(rq)` | `list_init(&rq->run_list)`、`rq->lab6_run_pool = NULL`、`rq->proc_num = 0`、`rq->max_time_slice = MAX_TIME_SLICE` |
| `stride_enqueue(rq, proc)` | `rq->lab6_run_pool = skew_heap_insert(rq->lab6_run_pool, &(proc->lab6_run_pool), proc_stride_comp_f)`（内部会 `skew_heap_init` 节点）；`time_slice <= 0 || > max` 重置为 `max_time_slice`；`proc->rq = rq`；`proc_num++`；**不清零 `lab6_stride`** |
| `stride_dequeue(rq, proc)` | `assert(proc->rq == rq && proc_num > 0)`；`skew_heap_remove`；`proc->rq = NULL`；`proc_num--` |
| `stride_pick_next(rq)` | 堆空返回 `NULL`；取堆顶 `le2proc(rq->lab6_run_pool, lab6_run_pool)`；`priority = p->lab6_priority ? : 1`；`p->lab6_stride += BIG_STRIDE / priority`；返回 `p` |
| `stride_proc_tick(rq, proc)` | `time_slice > 0` 则 `--`；减到 0 置 `proc->need_resched = 1` |
| `struct sched_class stride_sched_class` | `.name = "stride_scheduler"`（官方注入测试 `strcmp` 精确比对），五个函数指针按名字填 |

- `#define BIG_STRIDE ((uint32_t)0x7fffffff)`：32 位无符号 stride + 有符号差值比较时能保证正确性的
  最大值（推导见 `实验报告-C.md` 3.7 节）。
- 运行队列用斜堆：`rq->lab6_run_pool` 是堆顶指针（空为 NULL），`proc->lab6_run_pool` 是节点。
  斜堆按 `comp` 做最小堆，堆顶就是 stride 最小的进程；`skew_heap_insert/remove` 自身维护
  `parent/left/right`。
- 不改 `sched.c` 的 `schedule()` 流程：框架负责 `enqueue(current) → pick_next → dequeue(next) → proc_run`。

### 完整 Prompt（报告 ① 要的那段）

```text
你正在完成 RISC-V 上的 ucore Lab 6 功能模块三：Stride Scheduling 调度器。
请先阅读 kern/schedule/sched.h 的 struct sched_class、struct run_queue（字段 run_list、
proc_num、max_time_slice、lab6_run_pool），kern/process/proc.h 的 struct proc_struct
（字段 rq、time_slice、lab6_run_pool、lab6_stride、lab6_priority、need_resched），以及
libs/skew_heap.h 的 skew_heap_init / skew_heap_insert / skew_heap_remove 和 libs/list.h
的 le2proc。然后在 kern/schedule/default_sched_stride.c 的 //lab6 function3 位置
（模板里这一行是 //lab6 function3 YOUR CODE）写出完整实现，不改 sched.c 的调度流程。

【Stride 规则】
- 每个进程有 stride（虚拟运行量，累计值）和 priority；步长 pass = BIG_STRIDE / priority。
- 每次调度选当前可运行进程中 stride 最小的那个；被选中的进程立刻把它的 stride 加上自己的
  pass（在 pick_next 里完成），其余进程的 stride 不动。
- 默认优先级是 1，lab6_priority 为 0 时按 1 处理，绝不能除以 0。

【运行队列数据结构（优先队列 / 斜堆）】
- run_queue 的 lab6_run_pool 当作斜堆根指针（空队列为 NULL），proc 的 lab6_run_pool 是
  它在堆里的节点；不用 rq->run_list 链表（保留 list_init 初始化即可）。
- 比较函数 static int proc_stride_comp_f(void *a, void *b)：用 le2proc(a, lab6_run_pool)
  和 le2proc(b, lab6_run_pool) 取回两个 proc，比较它们的 lab6_stride。
- 必须自己写比较函数传给 skew_heap_insert / skew_heap_remove。注意 skew_heap_merge 只用
  comp(a,b) == -1 来判断 a 更小，所以比较函数只能返回 -1、0、1，不能返回任意负数/正数。
- stride_enqueue 里不要重置 lab6_stride（它是跨调度累计量，重置会破坏比例）；skew_heap_insert
  内部会初始化节点，不要手改 parent/left/right。
- stride_enqueue 要把 proc->time_slice 修正到合法范围：time_slice <= 0 或大于
  rq->max_time_slice 时设为 rq->max_time_slice，并维护 proc->rq = rq、rq->proc_num++。
- stride_dequeue 先 assert(proc->rq == rq && rq->proc_num > 0)，skew_heap_remove 摘除，
  proc->rq = NULL，rq->proc_num--。
- stride_init：list_init(&rq->run_list)，rq->lab6_run_pool = NULL，rq->proc_num = 0，
  rq->max_time_slice = MAX_TIME_SLICE。

【stride 溢出处理】
- lab6_stride 是无符号 32 位 uint32_t，长期累加会回绕。比较两个 stride 时不能直接比大小，
  要用有符号差值 int32_t c = (int32_t)(p->lab6_stride - q->lab6_stride)，再按 c>0 返回 1、
  c<0 返回 -1、c==0 返回 0。
- 该比较成立的前提是任意两个可运行进程的 stride 之差 ≤ 2^31-1，所以定义
  #define BIG_STRIDE ((uint32_t)0x7fffffff)；pass 最大（priority=1 时）恰为 0x7fffffff。
  说明这个取值为什么够用。

【调度框架接口】
- 实现 stride_init / stride_enqueue / stride_dequeue / stride_pick_next / stride_proc_tick
  五个 static 函数，并定义
  struct sched_class stride_sched_class = {
      .name = "stride_scheduler", .init = stride_init, .enqueue = stride_enqueue,
      .dequeue = stride_dequeue, .pick_next = stride_pick_next, .proc_tick = stride_proc_tick,
  };
  name 必须精确为 "stride_scheduler"（default_sched.h 已有 extern 声明，不要另起名字）。
- stride_pick_next 在堆为空时返回 NULL（schedule() 会兜底切 idleproc）；否则取
  le2proc(rq->lab6_run_pool, lab6_run_pool)，加 pass 后返回。注意框架的 schedule() 会接着
  dequeue(next)，不要自己从堆里删。
- stride_proc_tick(rq, proc)：time_slice > 0 就减一；减到 0 时置 proc->need_resched = 1，
  不动其他字段。idleproc 不会入队，不用特殊处理。

输出完整文件，不要只给 diff；并逐条说明：比较函数为什么要归一化、为什么用有符号差值、
enqueue 不重置 stride 的原因，以及这五个接口分别被框架的哪个函数在什么时机调用。
```

---

## 3. 切换调度类

### Spec

`kern/schedule/sched.c` 的 `sched_init()` 里把 `sched_class = &default_sched_class;`
改为 `sched_class = &stride_sched_class;`；其余一律不动（`schedule()` / `wakeup_proc()` 是 B 的改动）。

### Prompt

```text
在 kern/schedule/sched.c 的 sched_init() 中，把调度类指针从 &default_sched_class 改为
&stride_sched_class（default_sched.h 里已 extern 声明），其余 schedule()/wakeup_proc()
一行都不要动。确认 cprintf("sched class: %s\n", sched_class->name) 会打印
stride_scheduler，且 RR 的 default_sched_class 仍保留以便随时切回。
```
