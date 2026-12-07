# Lab 5 spec 与提示词记录

> 本文件记录三位成员的**任务规格（spec）**与**提示词（prompt）**。
>
> 成员与棒次对应：**成员A = 2413635-曹紫煜**（前置修复 + 功能模块二），**成员B = 2411559-章伟健**（功能模块一 + 功能模块四），**成员C = 2413219-黄林林**（功能模块三 + Challenge COW）。

---

## 一、成员A（2413635-曹紫煜）：前置修复 + 功能模块二

### 1.1 spec（任务规格）

| 项目 | 内容 |
|---|---|
| 负责人 | 2413635-曹紫煜（成员A） |
| 目标 | ① 回填 lab2/lab3/lab4 共 9 处被清空的代码，让内核能编译、能启动；② 实现功能模块二（第一个用户进程）；③ 回答"用户程序何时被预先加载"这一问答题 |
| 主要文件 | `kern/mm/default_pmm.c`、`kern/mm/pmm.c`、`kern/trap/trap.c`、`kern/trap/trapentry.S`、`kern/process/proc.c`（`function2` 块）、`kern/process/switch.S`、`kern/schedule/sched.c`、`kern/init/entry.S`、`Makefile` |
| 约束 | 不改 `mmu.h`/`memlayout.h`；不修改框架自检（`basic_check`/`default_check`/`check_pgdir`/`check_boot_pgdir`）；`proc.c` 只写 `function2` 块，不碰 `function3`/`function4`；保留 `lab5` 注释并填学号 |
| 验收 | 整树编译无 error；QEMU 自检链全 succeeded；`kernel_execve: pid = 2, name = "hello".` 之后能打出 `Hello world!!.` / `hello pass.` / `init check memory pass.`；`[Test Process Create] PASS` |

### 1.2 提示词一：环境与前置修复（先过编译门，再过启动门）

````markdown
这是一个 ucore-riscv 的 lab5 工程（用户程序）。框架把 lab2/lab3/lab4 的代码清空了，
现在连编译和启动都过不去。环境：QEMU（OpenSBI `-bios default`）、WSL、`riscv64-unknown-elf-gcc`、
`make` 用 `-Wall`。

请按顺序逐项修复，每修一项说明它阻断的是**编译**还是**启动**。

**修复一（lab2 分配器）**：`kern/mm/default_pmm.c` 只剩自检函数。请按框架注释
`// below code is used to check the first fit allocation algorithm` 实现 **first fit**：
`free_list` 按起始地址升序串链，`alloc_pages` 取第一个够大的块，`free_pages` 按地址插回并
与前后空闲块合并。**注意是 first fit，不是 best fit**（lab4 才是 best fit）。

**修复二（lab2 `page_init`）**：`kern/mm/pmm.c` 报 `implicit declaration of function 'page_init'`。
回填：从设备树取内存范围 → 建 `pages[]` 描述符数组（放在内核 `end` 之后、页对齐）→
`[nbase, npage)` 全置 `PG_reserved` → 把 `[内核结束, mem_end)` 交给 `init_memmap()`。

**修复三（lab3 汇编入口）**：`kern/trap/trapentry.S` 报 `Error: unknown CSR 'sbadaddr'`，
且 `RESTORE_ALL`、`__alltraps` 被换成占位注释。请用顶部 `#define` 做等价替换（不动 `SAVE_ALL` 本体），
并按 lab3 补全两者。

**修复四（lab3 trap 分发）**：`kern/trap/trap.c` 缺 `interrupt_handler` / `exception_handler` /
`instruction_length`。按 lab3 补全，时钟中断要重新装载下一次事件。

**修复五（加载方式）**：`make qemu` 后串口**只有 OpenSBI 日志，内核一行都没打印，也没有 panic**。
原因是 `-device loader,file=...,addr=0x80200000` 只把镜像放进内存，**没有设置固件的下一跳地址**，
OpenSBI 于是跳到 0。请把 `Makefile` 的 qemu/debug/test 目标和 `tools/grade.sh` 的 `qemuopts`
统一改成 `-kernel bin/ucore.img`；另外给 `gdb` 目标加回退到 `gdb-multiarch`。

**修复六（lab4 回填）**：`kern/process/switch.S`、`kern/schedule/sched.c`、`kern/mm/pmm.c`、
`kern/process/proc.c` 里还有 4 处 lab4 标记，按 lab4 补 `switch_to`、`schedule`、
`page_insert`/`page_remove`、`cpu_idle`。注意本框架把 `idleproc` 也放进了 `proc_list`，
`schedule` 里要把它排除在轮转之外、只作兜底。

**约束**：不要修改任何框架自检函数的判定逻辑；`proc_init`/`kernel_thread`/`cpu_idle`/`schedule`
之外的 `proc.c` 勾子先放空壳让链接通过。每修一项，先说明改完应该看到的结果，再开始修。
````

### 1.3 提示词二：启动链——从"能进内核"到"不重启"

````markdown
换 `-kernel` 之后能进内核了，`check_alloc_page()`、`check_pgdir()` 都过，但紧接着串口**又打印了一次
`DTB Init`**，HartID 变成乱码，最后 `page_init: dtb reported no usable memory (base=0x0, size=0x0)` panic。

已知：内核入口是 `0x80200000`；`entry.S` 在 `csrw satp` 之后才进 C 代码。

请回答：
1. 同一个内核为什么会"第二次执行"初始化？HartID 为什么是乱码？
2. 这个 panic 是根因还是次生现象？
3. 结合 `csrw satp` 的时机，说明 `entry.S` 的启动页表为什么必须包含一条**物理地址的恒等映射**。

要求：
- 不要改 `page_init` 的内存探测算法（它是对的），先按执行顺序定位到"哪一条指令取指失败"；
- 修复方式是给启动页表补 `PTE[2]`：`VA [0x80000000, 0xC0000000) → PA 同址`，1 GB 大页，
  标志 `V|R|W|X|A|D`；
- 同时确认 `page_init` 末尾要不要像 lab4 那样"用临时 4 KB 页表重建内核映射"，为什么。

约束：整张启动页表仍然必须是精确 4 KB；不要动 `HANDOFF` 之外的链接脚本。
````

### 1.4 提示词三：内核页表重建 + 第一个用户进程

````markdown
启动已经稳定。现在做两件事。

**第一件**：`page_init` 末尾重建内核映射。要求：
1. 用 `alloc_page()` 拿一张临时根表、`memset` 清零；
2. 在临时根表上 `boot_map_segment()` 建 1 GB 恒等映射（权限含 `V|R|W|X`）；
3. **一次性**把第 511 项换到 `boot_pgdir_va`（不要"边建边用"，否则替换那一刻取指会缺页）；
4. 清掉二级表里各非叶子项的 `U` 位；
5. `flush_tlb()` 后把临时根表页还回空闲池。

**第二件**：实现 `function2` 的四块——
`alloc_proc` 更新（补 `mm`/`pgdir`/`tf`/`wait_state`/`flags` 初始化）、`kernel_thread` 更新
（内核线程 `mm` 必须为空）、`init_main`+`user_main`、以及 `kernel_execve`+`do_execve`+`load_icode`。

其中 `kernel_execve` 有特殊要求：**不要直接调用 `do_execve`**，而要用内联汇编"假装自己被系统调用
中断了"——设 `a0 = SYS_exec`、`a1 = name`、`a2 = len`、`a3 = binary`、`a4 = size`、`a7 = 10`，
然后 `ebreak`，之后从 `a0` 取返回值。这样能复用现成的 `__alltraps`/`RESTORE_ALL` 路径。

`load_icode` 要完成：校验 ELF 头 → 逐 `proghdr` 做 `mm_map` + 分配页 + `memcpy` 段内容
（`memsz > filesz` 的部分清零）→ 建用户栈（`USTACKTOP` 往下）→ 重设 trapframe
（`epc` = 程序入口、`gpr.sp` = 用户栈顶、`sstatus.SPP = 0`）→ 切 `satp`。

约束：不要改 `get_pte`/`page_insert`/`mm_map`/`setup_pgdir` 的实现；`do_wait` 由你写，但要和
成员B 的 `do_exit` 对齐"僵尸态 + 唤醒父进程"的约定。
````

### 1.5 提示词四：进用户态第一秒就缺页

````markdown
`hello` 已经能打出 `kernel_execve: pid = 2, name = "hello".`，但 `sret` 进入用户态后立刻
`cause 0x0c`（取指缺页），`epc = 0x800020`。

我把页表项 dump 出来了，根、中间、叶子三级的 `V` 位全是 1，页也在，为什么还缺页？

请**不要直接改权限位**，先做两件事：
1. 在 `load_icode` 之后加一段**只读**的走表打印，把根/中间/叶子 PTE 的原始值打出来，
   判断是"没映射"还是"权限/保留位非法"；
2. 说明 Sv39 里 D/A/U 三位**在叶子与非叶子上的语义差别**，以及本机 QEMU 的检查严格程度。

然后给出修复方案，并注意这里有个冲突：框架的 `check_pgdir()` 里有
`assert(boot_pgdir_va[0] & PTE_U)`，要求"建 U 页时父目录也要继承 U"，但规范要求非叶子 PTE 的 U 必须为 0。
请给出一个同时满足两边的方案，并说明为什么不能"把 U 全打开"。

另外请顺带检查：本机 QEMU 会不会替我们置 `PTE_A`/`PTE_D`？如果不置，哪里需要软件预置？

约束：不改 `check_pgdir`/`check_boot_pgdir`；走表打印验证完要删掉。
````

### 1.6 提示词五：`hello` 退出后差 10 页

````markdown
`hello` 能完整跑通了，但 `init_main` 最后一行断言失败：
`assert(nr_free_pages_store == nr_free_pages())` 差了 10 页。

进程明明已经打出 `all user-mode processes have quit.`，页却没回来。

请在 `do_exit` 入口打印 `mm_count`、`mm_count_dec` 的返回值、以及 `map_count`，
确认清理分支到底有没有进去；再对照 `mm_create` 的初始化，判断是"漏减"还是"漏加"。

提示：不要急着在 `do_exit` 里加 `free`——先弄清楚 `mm_count` 的生命周期应该由谁负责。
另外算一下 10 页是多少：一套用户页表 + 用户栈 + 代码/数据页大概几页？

约束：改动必须是"让计数语义自洽"，而不是"把断言凑过去"。
````

---

## 二、成员B（2411559-章伟健）：功能模块一 + 功能模块四

### 2.1 spec（任务规格）

| 项目 | 内容 |
|---|---|
| 负责人 | 2411559-章伟健（成员B） |
| 目标 | ① 实现系统调用入口与分发（`exception_handler` 的相关分支 + `syscall()` + 9 个 `sys_*`）；② 实现进程控制（`do_exit`/`do_yield`/`do_kill`）；③ 合稿实验报告与 `prompt.md` |
| 主要文件 | `kern/syscall/syscall.c`、`kern/trap/trap.c`（`exception_handler`）、`kern/process/proc.c`（`function4` 块）、`Makefile`（构建修复） |
| 约束 | 不改 `mmu.h`/`memlayout.h`/`vmm.h`；不修改框架自检与 `tools/test_lab5.c`/`tools/grade.sh`；`proc.c` 只写 `function4` 块（`copy_mm` 由成员C 负责）；保留 `lab5` 注释并填学号 |
| 验收 | `[Test Syscall] PASS`、`[Test Process Control] PASS`；`hello`/`yield`/`pgdir`/`testbss`/`faultread` 等不依赖 `fork` 的程序全部通过；`make grade` 达到 102/130 |

### 2.2 提示词一：系统调用入口（`ecall` 与 `ebreak` 两条路径）

````markdown
这是一个 ucore-riscv lab5 工程。成员A 已经把前置修复和功能模块二做完了：`hello` 能跑通，
也就是说内核线程 → `kernel_execve` → `sret` 进用户态的链路是通的。现在需要我做功能模块一（系统调用）。

先看 `kern/trap/trap.c` 里 `exception_handler` 的现状：它只有 misaligned / illegal / breakpoint /
default 四个分支，breakpoint 分支只是 `tf->epc += instruction_length(tf->epc)` 之后返回。

请补充以下分支，并说明每一条为什么必须这么写：

1. **`CAUSE_USER_ECALL`**：用户态执行 `ecall` 时进入。要求先把 `tf->epc += 4` 再调用 `syscall()`。
   请解释：`sepc` 到底指向哪条指令？不 `+= 4` 会发生什么？

2. **`CAUSE_BREAKPOINT` 的两个子情况**：成员A 的 `kernel_execve` 用内联汇编设
   `a0 = SYS_exec`、`a7 = 10` 然后 `ebreak`，借断点异常复用陷阱返回路径。
   所以断点分支必须先判 `tf->gpr.a7 == 10`：
   - 是 → 当作系统调用处理（`syscall()`），**且不要推进 `epc`**；
   - 否 → 才是真正的用户断点，推进 `epc` 后返回。
   请说明"不推进 epc"的理由（提示：`load_icode` 会重写 `tf->epc`）。

3. **页错误分支**（`CAUSE_LOAD_PAGE_FAULT` / `CAUSE_STORE_PAGE_FAULT`）：
   本实验的 `load_icode` 是"一次性映射所有页"，没有按需分页，所以用户态出现页错误即视为非法访问。
   请给出处理方式，并说明为什么**只对用户进程**这么做、内核态缺页应该怎么办。

````

### 2.3 提示词二：`syscall()` 分发与 9 个 `sys_*`

````markdown
现在实现 `kern/syscall/syscall.c`。
当前文件里有一张用指定初始化器写的分发表：
```c
static int (*syscalls[])(uint64_t arg[]) = {
    [SYS_exit] sys_exit, [SYS_fork] sys_fork, [SYS_wait] sys_wait, [SYS_exec] sys_exec,
    [SYS_yield] sys_yield, [SYS_kill] sys_kill, [SYS_getpid] sys_getpid,
    [SYS_putc] sys_putc, [SYS_pgdir] sys_pgdir,
};
#define NUM_SYSCALLS ((sizeof(syscalls)) / (sizeof(syscalls[0])))
```

表里的9个函数没有定义，所以现在编译会报 `implicit declaration`。
请完成：
1. 在分发表之前补 9 个 `static` 函数原型声明（否则表里引用的都是未声明标识符）；
2. 实现 `void syscall(void)`：
   - 从 `current->tf` 取号（`a0`）和参数（`a1`~`a5`）；
   - **两个条件都要判**：`num < NUM_SYSCALLS` **且** `syscalls[num] != NULL`。
     说说为什么只判第一个不够（提示：分发表中间有大量空洞）；
   - 非法编号返回 `-E_INVAL`；
   - 返回值写回 `tf->gpr.a0`，而不是 `return`。
3. 实现 9 个 `sys_*`，把"统一编号的请求"翻译成具体内核语义：
   `exit→do_exit`、`fork→do_fork`、`wait→do_wait`、`exec→do_execve`、`yield→do_yield`、
   `kill→do_kill`、`getpid→current->pid`、`putc→cputchar`、`pgdir→打印页表`。

请说明哪些参数是用户指针、必须过 `user_mem_check`？哪些是内核地址、不能检查？
另外：`sys_pgdir` 依赖 `print_pgdir()`，但 `pmm.h` 里只有声明没有定义。请给一个可行的处理办法。
````

### 2.4 提示词三：进程控制三件套（`do_exit` / `do_yield` / `do_kill`）

````markdown
现在实现 `kern/process/proc.c` 里 `//lab5 function4` 标记块：`do_exit`、`do_yield`、`do_kill`。

已有的约束（来自成员A 的 `do_wait` 和 `trap()` 的外层逻辑）：
- `trap()` 在 `!in_kernel` 时会检查 `current->flags & PF_EXITING`，为真就调用 `do_exit(-E_KILLED)`；
- `do_wait` 会遍历子进程找 `PROC_ZOMBIE`，并把 `exit_code` 交给父进程；
- `wakeup_proc` 里有 `assert(proc->state != PROC_ZOMBIE)`。

请实现：

**`do_exit(int error_code)`**，要求顺序严格如下，并逐条说明理由：
1. 拒绝 `idleproc` / `initproc` 退出；
2. 若 `current->mm != NULL`：**先切回内核页表**（写 `satp` 指向 `boot_pgdir_pa` + `flush_tlb`），
   再 `mm_count_dec`，减到 0 时 `exit_mmap` + `put_pgdir` + `mm_destroy`；
   然后 `mm = NULL`、`pgdir = boot_pgdir_pa`；
3. 置 `PROC_ZOMBIE` 并记录 `exit_code`；
4. 在临界区里唤醒父进程，并把自己的子进程**托孤给 initproc**（改 `cptr`/`optr`/`yptr`/`parent`）；
5. `schedule()` 让出 CPU（函数不返回）。

为什么第2步必须先切页表再释放页表？如果先置僵尸再回收资源会怎样？

**`do_yield(void)`**：置 `current->need_resched = 1` 后返回 0。

**`do_kill(int pid)`**：`find_proc` 查不到、目标是 idleproc/initproc、目标已是僵尸，都返回 `-E_INVAL`；
否则置 `PF_EXITING`；若目标在 `PROC_SLEEPING` 且 `wait_state & WT_INTERRUPTED`，唤醒它。

判分用例会直接断言 `do_kill(-1) == -E_INVAL`、`do_wait(-1, NULL) == -E_BAD_PROC`、
`do_yield() == 0 && current->need_resched`。

不改 `do_wait`（成员A 的）；不改 `wakeup_proc`；`do_exit` 里所有涉及链表的修改必须在临界区内。
````

### 2.5 提示词四：集成——整树链接失败怎么办

````markdown
功能模块一、四已经完成了，但 `make` 报链接错误：

```
kernel ... undefined reference to `copy_mm'
kernel ... undefined reference to `print_pgdir'
```

`copy_mm` 属于成员C 的功能模块三，`print_pgdir` 是框架本身只有声明、没有实现。

请给出一个能让整树先跑起来的方案。
1. `copy_mm`：能不能加一个明确标注"临时占位、成员C 请替换"的实现？
   占位至少要保证**内核线程路径正确**（`current->mm == NULL` → `mm = NULL`、`pgdir = boot_pgdir_pa`），
   用户 `fork` 路径可以先返回 `-E_NO_MEM`。说明这样会影响哪些判分用例。
2. `print_pgdir`：既然不能改框架头文件，`sys_pgdir` 里自己按 Sv39 三级页表遍历打印是否可行？
   遍历时要注意什么？（提示：根表里可能有 1 GB 大页；非叶子 PTE 的 R/W/X 全为 0）

注意不要动成员A已有的实现。
````

### 2.6 提示词五：两个运行期问题（`pgdir` 崩溃 + `divzero` 取不到 -1）

````markdown
集成后跑判分，有两个程序失败，现象如下。

**问题一：`pgdir` 崩溃**
`pgdir` 跑到 `sys_pgdir()` 里报 `cause = 0x5`（load access fault），`tval = 0xc0000000`。
我用 `objdump` 定位到出错指令是 `sys_pgdir` 里 `KADDR(PDE_ADDR(entry))` 之后的解引用。
我也确认过：根表第 511 项（内核映射）和用户项都是有效的。

请解释：为什么"页表项 `V` 位为 1"不等于"它是下一级页表的指针"？
结合 Sv39 的三级结构和本工程的 `entry.S`（那里留了一个 1 GB 大页），说明我这段遍历错在哪，
并给出修正（要求：只扫用户地址空间，且每级都要判叶子）。

**问题二：`divzero` 打印 `value is 0.` 而不是 `value is -1.`**
程序逻辑是 `cprintf("value is %d.\n", 1 / zero)`，`zero` 是 bss 里的全局 0。
RISC-V 的 `div` 除零语义是返回 -1，但实际打印 0。

请先反汇编 `obj/__user_divzero.out` 的 `main`，确认里面**有没有 `div` 指令**，
再判断这是"内核/页表问题"还是"编译器优化问题"。如果是后者，请给出**不修改测试文件**的修复方案，
并说明为什么用户程序和内核要用不同的优化等级。

修完之后请顺带评估：判分脚本每个程序要等 90 秒超时（内核不会自己退出），
有没有办法在不影响判分结果的前提下，把一轮 13 个程序从 20 分钟压到 1 分钟以内？
````

---

## 三、成员C（2413219-黄林林）：功能模块三 + Challenge（COW）

### 3.1 spec（任务规格）

| 项目     | 内容                                                                                                                                                                  |
| ------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 负责人    | 2413219-黄林林（成员C）                                                                                                                                                    |
| 任务来源   | lab5 功能模块三、`do_pgfault` 与 Challenge（COW）                                                                                                                            |
| 任务目标   | ① 实现 `copy_mm`、`dup_mmap`、`copy_range`，让普通 `fork` 获得独立 mm 和页表；② 实现 `do_pgfault` 的按需映射与 COW；③ 把 `exception_handler` 的页错误路径接到 `do_pgfault`；④ 完成父子页共享、首次写入复制、引用计数和失败清理 |
| 主要文件   | `kern/process/proc.c`（`function3`、`load_icode` 集成）、`kern/mm/vmm.c/.h`、`kern/mm/pmm.c`、`kern/mm/mmu.h`、`kern/trap/trap.c`                                            |
| 集成修复文件 | `kern/init/entry.S`、`tools/kernel.ld`、`kern/trap/trapentry.S`、`kern/mm/kmalloc.c`、`user/libs/syscall.c`、`Makefile`                                                  |
| 约束     | COW 的实现和测试由同一人负责；`copy_mm` 必须区分内核线程、共享 mm 和普通用户 fork；不修改框架自检；所有页映射统一走 `page_insert`；只读页不得标记 COW；失败路径不能泄漏页表或物理页                                                      |
| 验收     | `forktest` 的 32 个子进程通过；`badarg`、`exit`、`spin` 通过；13 个用户程序全过，`make grade = 130/130`；`forktest` 结束后 `init check memory pass.`；COW 专项测试和负对照能区分真实共享与全量复制                |

### 3.2 提示词一：先划清地址空间复制的接口与资源生命周期

````markdown
这是 ucore-riscv lab5。成员A 已经完成第一个用户进程，成员B 已经完成系统调用和进程控制；
现在 `proc.c` 的 `function3`、`vmm.c` 的 `dup_mmap/do_pgfault`、`pmm.c` 的 `copy_range`
仍是空实现或占位。请先不要写代码，先按源码整理下面几条接口约定：

1. `copy_mm` 的内核线程、`CLONE_VM`、普通用户 fork 三条路径分别要设置什么 `mm/pgdir`？
2. 普通 fork 为什么必须按 `mm_create → setup_pgdir → dup_mmap → mm_count_inc` 建地址空间？
3. `mm_count` 从哪个函数开始增加，在 `do_execve`、`do_exit`、`copy_mm` 中分别由谁减少？
4. `dup_mmap` 失败时，已经建立的 VMA、页映射、二级/三级页表和顶层 pgdir 要按什么顺序回收？
5. `dup_mmap` 负责什么，`copy_range` 负责什么，VMA 内尚未落实的页应不应该在 fork 时提前分配？

请把结论整理成“函数 → 输入输出 → 成功路径 → 失败清理 → 验收点”的表格，再给出实现顺序。

约束：
- 不改框架自检；
- 不覆盖成员A 的 `load_icode/do_wait` 和成员B 的 `do_exit`；
- `proc->pgdir` 必须保存页表物理地址；
- 失败路径必须保证不会留下半初始化的进程地址空间。
````

### 3.3 提示词二：实现普通 fork 的独立复制与 COW 共享

````markdown
现在实现 `copy_range`、`dup_mmap` 和 `copy_mm`。

**第一步：先实现 `copy_range(..., share = 0)`**

- 遍历已经有效的源 PTE，跳过 VMA 内尚未落实的页；
- 为目标进程分配新页、复制整页内容、保留 R/W/X/U 权限；
- 通过 `page_insert` 建立映射，不手写 PTE。

**第二步：实现 `copy_range(..., share = 1)` 的 COW**

- 原本可写的页：清父子双方 W 位，置软件 COW 位，映射同一物理页；
- 已经是 COW 的页再次 fork：新子进程必须继承 COW；
- 只读页：直接只读共享，不得设置 COW；
- 说明 `page_insert` 对引用计数、A/D 和 TLB 分别做了什么。

**第三步：实现 `dup_mmap`**

- 按 VMA 逐个 `mm_map`；
- 复制区间、权限和已经映射的页；
- 任意段失败时返回错误，由 `copy_mm` 统一清理。

**第四步：替换 `copy_mm` 占位**

内核线程和 `CLONE_VM` 路径保持正确，普通用户 fork 完成真实复制。

约束：
- 只读代码页不能变成可写页；
- 二级 fork 不能丢掉 COW；
- 不允许直接把父进程页表指针复制给子进程；
- 不使用未定义的 `true/false`，本框架只定义了 `bool` 类型。
````

### 3.4 提示词三：COW 写入、缺页处理与异常重试

````markdown
`copy_range` 建立了 `W=0 + PTE_COW=1` 的共享映射。现在完成 `do_pgfault`：

1. `mm == NULL`、地址不在 VMA、越界或 VMA 权限不符时返回什么？
2. VMA 合法但 PTE 无效时，如何按 VMA 权限分配并清零一页？
3. 写故障命中 COW 且 `page_ref == 1` 时，为什么可以原地恢复 W，不必复制？
4. 写故障命中 COW 且 `page_ref > 1` 时，如何分配、复制、替换映射和处理旧页引用？
5. 复制或 `page_insert` 失败时，为什么必须返回错误而不能继续写旧共享页？

然后把 `exception_handler` 的 fetch/load/store page fault 分支改为先调用 `do_pgfault`：
- 修复成功：不推进 `epc`，返回后硬件重试原指令；
- 用户非法访问：设置 `PF_EXITING`，由外层结束进程；
- 内核地址空间自身缺页：显式 panic，不能伪装成用户进程错误。

约束：
- COW 位只能放在软件保留位；
- COW PTE 必须保持 `W=0`；
- 复制后必须通过 `page_insert` 替换旧映射；
- 不能把非法地址误当成栈增长或代码页扩展。
````

### 3.5 提示词四：从“能编译”推进到完整 QEMU 回归

````markdown
地址空间复制和 COW 已经写完。现在按下面顺序做集成验证：
`hello → forktest → badarg → exit → spin → make grade`。

请对真实失败逐项定位，不要通过删除断言或放宽测试绕过问题。重点检查：

1. `kern_entry` 是否真的位于镜像首地址；
2. 多个 PT_LOAD 段共享同一个 4 KB 页时，`load_icode` 是否误判 VMA 重叠或覆盖前一段内容；
3. 用户 syscall 是否因为读取未传入的 vararg 而访问非法地址；
4. `spin` 的无限循环子进程能否被时钟抢占；
5. `forktest` 的 32 个进程全部退出后，空闲页能否回到初始值；
6. 抢占频率提高后，多个子进程的 `cprintf` 是否发生字符级交错；
7. 非 GNU 汇编器是否支持 `trapentry.S` 的宏本地标签；
8. Clang 编译 `1/0` 时是否插入 `unimp`，导致 `divzero` 偏离实验要求。

每个问题按“现象 → 定位证据（输出、符号、反汇编、页计数） → 根因 → 最小修复 → 回归结果”记录。

约束：
- 修复要兼容原 GNU RISC-V GCC + QEMU 环境；
- 不修改测试文件来掩盖问题；
- 不删除 `init_main` 的内存断言；
- 每项修复后至少重跑相关程序，最终再跑全量。
````

### 3.6 提示词五：COW 正确性、负对照与全量验收

````markdown
请为 COW 设计一套能区分“真 COW”和“fork 时全量 memcpy”的验证，不要只依赖官方 13 个程序。

至少覆盖：

1. fork 后双方都未写时，同一虚拟地址映射到同一物理页；
2. 双方 PTE 都是只读、带 COW、没有 W；
3. 子进程写入后，父子物理页分离，双方值互不影响；
4. 父进程写入后，父子同样保持隔离；
5. 连续二级 fork 仍继承 COW；
6. 全部进程退出后，物理页和 mm 引用计数能回收。

然后做负对照：把 `dup_mmap` 中的 `share=1` 临时改成 `0`，模拟“假 COW”。
要求共享页断言失败，但写后隔离和二级 fork 语义仍然通过，从而证明测试确实抓到了“没有真正共享”的问题。

最终验收：
- `forktest` 输出 `I am child 31`、`forktest pass.`、`init check memory pass.`；
- `spin` 能输出 kill/wait 和 `spin may pass.`；
- 注入三组测试全部 PASS；
- 13 个用户程序 result/output 全部 OK；
- `make grade` 最终达到 `130/130`。

约束：
- 负对照完成后必须恢复源码；
- 恢复后重新跑 COW 专项测试和全量判分；
- 报告记录真实运行证据，不把“编译通过”等同于实验完成。
````

### 3.7 实际难点与结论摘要

**地址空间复制的难点**：它不是复制一块连续内存，而是 VMA、页表层级、物理页引用、进程 PCB 和失败清理五者同时保持一致。`copy_mm`、`dup_mmap`、`copy_range` 任何一层漏项，最后都可能表现为 fork 成功但内存断言失败。

**COW 的难点**：必须同时维护“这一条 PTE 是否 COW”和“这个物理页被多少映射共享”两个维度。PTE 决定写故障会不会发生，`Page.ref` 决定故障时原地恢复还是真正复制；二者不能被一个布尔值替代。

**验证的难点**：官方测试可以证明程序语义正确，却不一定能证明页真的共享。必须直接观察 `va → pa → perm`，并用“全量复制”的负对照证明测试有区分力。
