# 操作系统实验报告

## 实验基本信息

| 项目 | 内容 |
|------|------|
| **实验名称** | Lab 5：用户程序（用户进程、系统调用、fork/exec/wait/exit） |
| **小组成员** | 2411204-孙唯源、2410621-辛梓晗、2412243-曹珂瑜 |
| **完成日期** | 2026-12-05 |

### 小组分工

练习如何分工：

| 成员 | 负责的练习/模块 |
|------|----------------|
| 2411204-孙唯源 | 功能模块一：用户态系统调用（`exception_handler` / `syscall` / 9 个 `sys_*`） |
| 2410621-辛梓晗 | 功能模块二：创建并加载第一个用户进程（`alloc_proc` / `kernel_thread` / `init_main` / `user_main` / `kernel_execve` / `do_execve` / `load_icode` / `do_wait`）；P0 迁移；Challenge（COW）；分支任务（gdb 调试）；统稿与验证 |
| 2412243-曹珂瑜 | 功能模块三：复制用户进程（`do_fork` / `copy_mm` / `dup_mmap` / `copy_range`）；功能模块四：其余系统调用（`do_exit` / `do_yield` / `do_kill`） |

实验报告如何分工：

| 成员 | 负责的报告章节 |
|------|----------------|
| 2411204-孙唯源 | 三、实验整体逻辑分析；四、功能模块一 |
| 2410621-辛梓晗 | 二、实验环境；四、功能模块二；Challenge（COW）；五、测试与验证；六、实验总结与收获；统稿 |
| 2412243-曹珂瑜 | 四、功能模块三、功能模块四 |

---

## 一、实验目的

本实验的主要目的是：

1. **理解用户态与内核态之间的唯一合法通道**：用户程序不能直接调用内核函数，只能通过 `ecall` 触发异常，由内核按 trapframe 取号分发，处理完再 `sret` 回到用户态。本实验要把这条“入口 + 分发 + 返回”的链路完整实现出来。
2. **理解“第一个用户进程”是怎样被造出来的**：内核启动时只有内核线程，必须借助一次“人造的异常返回”才能第一次进入 U 态；`kernel_execve → do_execve → load_icode → __trapret → sret` 是整条启动链的关键。
3. **理解 ELF 程序装载与用户地址空间**：解析 ELF 程序头、建立 vma、按页建立映射、装入代码/数据/bss、建立用户栈、配置 trapframe。
4. **理解进程复制**：`fork` 不只是复制一个 `proc_struct`，还要复制 mm、vma、页表与页内容；`CLONE_VM` 共享与普通 fork 复制必须区分清楚。
5. **理解进程生命周期的闭环**：`exit → do_exit → 僵尸态 → 唤醒父进程 → do_wait 回收`，以及父子关系、托孤、内核栈/PCB 的回收责任划分。
6. **练习用可验证的提示词驱动 AI 完成内核代码**：把“参数放在哪个寄存器”“trapframe 怎么摆”“释放旧 mm 前要先切页表”这类隐含契约写成可逐条对照的规格，并如实记录 AI 出错、规格修补与人工复核的过程。

---

## 二、实验环境

**AI 编程工具：**

| 成员 | AI 编程工具 | 底层模型 | 备注 |
|------|------------|---------|------|
| 2411204-孙唯源 | DeepSeek Harness（终端 Agent） | DeepSeek 系列 | 以 README 形式输出实现说明与验证记录 |
| 2410621-辛梓晗 | DeepSeek Harness（终端 Agent + Web GUI） | deepseek-v4.1-flash | 四段式 prompt 以文件投递；子 agent 改代码，人工逐项复核 |
| 2412243-曹珂瑜 | DeepSeek Harness（终端 Agent） | DeepSeek 系列 | 四段式 prompt（模板）投递，覆盖模块三/四 |

> 具体模型版本以各成员实际使用的为准。

**实验软硬件环境：**

| 项目 | 配置 |
|------|------|
| 主机系统 | Windows 11 |
| 编译/运行环境 | WSL2 Ubuntu 22.04 |
| 交叉编译器 | riscv64-unknown-elf-gcc 10.2.0 |
| 模拟器 | QEMU 6.2.0（`qemu-system-riscv64`） |
| 调试器 | gdb 12.1（`gdb-multiarch` 包装为 `riscv64-unknown-elf-gdb`） |
| 脚本环境 | Python 3.10 |

---

## 三、实验整体逻辑分析

### 3.1 本章节的逻辑主线

Lab5 围绕四条主线展开，它们不是四个孤立练习，而是一条完整链路的不同阶段：

1. **用户态如何获得内核服务**：`ecall → __alltraps → trap → exception_handler → syscall → sys_* → do_*`，处理完把结果写回 `tf->gpr.a0`，再沿 `__trapret` 返回用户态。
2. **第一个用户进程如何被启动**：`proc_init` 建 `idleproc`/`initproc` → `init_main` 建 `user_main` → `user_main` 调 `kernel_execve` → `do_execve` 换地址空间 → `load_icode` 装 ELF 并配 trapframe → `forkrets → __trapret → sret` 第一次进入 U 态。
3. **用户进程如何被复制**：`sys_fork → do_fork → copy_mm → dup_mmap → copy_range`，把父进程的 PCB、内核栈、trapframe、mm、vma、页表与页内容复制成子进程。
4. **进程如何退出并回到调度器**：`sys_exit → do_exit` 释放用户地址空间、置僵尸态、唤醒父进程、托孤，再由父进程 `do_wait` 回收 PCB 与内核栈。

一句话概括：**先有“进入内核的通道”，再有“第一次进入用户态的办法”，然后用 fork 复制进程、用 exit/wait 让进程生命周期闭合。**

### 3.2 功能的逐步实现

```
kern_init
  pmm_init / vmm_init / proc_init          ← 前序实验：物理内存、页表、内核线程
  clock_init / intr_enable
  cpu_idle → schedule → proc_run → switch_to
    → forkret → forkrets → __trapret → kernel_thread_entry
      → init_main
          ├─ [Test Process Create]（注入在 proc_init 尾）
          ├─ [Test Syscall] / [Test Process Control]（注入在 init_main 入口）
          ├─ kernel_thread(user_main)
          └─ do_wait(0) 循环
              → user_main
                  → kernel_execve(TEST)
                      → do_execve → load_icode
                          → 切 satp、配 tf
                      → forkrets → __trapret → sret
                          → U 态 _start → umain → main
                              → exit/fork/wait/...（系统调用）
                                  → do_exit → 僵尸态
              → init_main 被唤醒 → do_wait 回收
              → "all user-mode processes have quit."
              → "init check memory pass."
```

关键状态变化：

| 时刻 | current | current->mm | satp | 特权级 |
|------|---------|-------------|------|--------|
| proc_init 后 | idleproc(0) | NULL | boot_pgdir_pa | S |
| init_main 运行 | initproc(1) | NULL | boot_pgdir_pa | S |
| user_main 运行 | user_main(2) | NULL | boot_pgdir_pa | S |
| load_icode 返回 | user_main(2) | 新 mm | 新 mm->pgdir | S |
| sret 之后 | user_main(2) | 新 mm | 新 mm->pgdir | U |
| user fork 后 | 子进程 | 子进程自己的 mm | 子进程 pgdir | U |
| exit 之后 | 被调度者 | — | — | — |

### 3.3 四个模块之间的真实依赖

| 模块 | 提供什么 | 依赖谁 |
|------|----------|--------|
| 模块一（系统调用） | `exception_handler` 的 ecall 分支、`syscall()` 分发、9 个 `sys_*` 薄封装 | 依赖模块二/三/四的 `do_*` 语义函数 |
| 模块二（创建/加载） | `alloc_proc`、`kernel_thread`、`init_main`、`user_main`、`kernel_execve`、`do_execve`、`load_icode`、`do_wait` | 依赖模块三的 `do_fork`；依赖模块四的 `do_exit`；依赖 P0 的 `RESTORE_ALL` |
| 模块三（复制进程） | `do_fork`、`copy_mm`、`dup_mmap`、`copy_range` | 依赖模块二的 `alloc_proc`、`copy_thread` 与 `kernel_thread` 入口约定 |
| 模块四（其余系统调用） | `do_exit`、`do_yield`、`do_kill` | 依赖模块二的 `do_wait`（回收端）与进程树约定 |

四条跨模块契约（写错任意一条，联调都会“看起来能跑、实际死机”）：

1. **trapframe 布局**：32 个 GPR + `status/epc/tval/cause` = 288 B，正好是 `SAVE_ALL` 的 36 个槽；`context.sp` 指向它。
2. **首次运行链**：`copy_thread` 把 `context.ra` 设为 `forkret`、`context.sp` 指向 trapframe；`kernel_execve` 必须 `forkrets(current->tf)` 跳 `__trapret`，不能只 return。
3. **地址空间切换顺序**：`do_execve`/`do_exit` 释放旧 mm 前必须先把 satp 切回 `boot_pgdir_pa` 并清 TLB，否则内核跑在即将释放的页表上。
4. **进程树**：`do_fork` 必须用 `set_links(proc)` 建 `cptr/optr/yptr` 并只加一次 `nr_process`；`do_wait(pid==0)` 依赖这条链找子进程。

---

## 四、实验内容与实现

### 功能模块：用户态系统调用功能

**负责人：** 2411204-孙唯源

#### 模块功能描述

**需要实现/修改的函数：**

```c
/* 本模块需要实现的函数（kern/trap/trap.c、kern/syscall/syscall.c） */
void exception_handler(struct trapframe *tf);          // 识别 CAUSE_USER_ECALL，推进 epc 后转 syscall()
void syscall(void);                                    // 取号、查表、取参、分发、写回 a0
static int sys_exit(uint64_t arg[]);                   // → do_exit
static int sys_fork(uint64_t arg[]);                   // → do_fork(0, tf->gpr.sp, tf)
static int sys_wait(uint64_t arg[]);                   // → do_wait
static int sys_exec(uint64_t arg[]);                   // → do_execve
static int sys_yield(uint64_t arg[]);                  // → do_yield
static int sys_kill(uint64_t arg[]);                   // → do_kill
static int sys_getpid(uint64_t arg[]);                 // → current->pid
static int sys_putc(uint64_t arg[]);                   // → cputchar
static int sys_pgdir(uint64_t arg[]);                  // 本实验返回 0
```

**功能说明：**

本模块负责把用户态通过 `ecall` 发起的请求安全地接入内核，并把处理结果写回用户态寄存器。它不实现具体的进程语义（真正的 fork/exit/装载由模块二/三/四完成），只负责“入口 + 分发 + 返回”：

- `exception_handler`：识别 `CAUSE_USER_ECALL`，把 `tf->epc += 4`，然后调 `syscall()`；
- `syscall()`：从 `current->tf` 取系统调用号（a0）与参数（a1~a5），查分发表，调用对应 `sys_*`，把返回值写回 `a0`；
- `sys_*`：薄封装，把统一编号的请求翻译成 `do_*` 的内核语义；
- 非法编号、空槽位必须返回 `-E_INVAL`，不能越界调用。

**需要处理的主要场景：**

| 场景 | 处理要求 |
|---|---|
| 用户态 `ecall` | `scause = CAUSE_USER_ECALL`；`epc` 必须前移 4 字节，否则返回后重复执行同一条 `ecall` |
| 调用号越界/空槽 | `num < NUM_SYSCALLS` 且 `syscalls[num] != NULL` 才调用；否则打印 `unknown syscall` 并返回 `-E_INVAL` |
| 参数传递 | a0=调用号，a1~a5=参数；返回值写回 a0，用户库 `ecall` 后从 a0 取结果 |
| 用户指针 | 分发层不校验，交给 `do_wait`/`do_execve` 的 `user_mem_check()` |
| `sys_pgdir` | 本框架没有 `print_pgdir()` 实现，直接返回 0，避免未定义符号 |
| 非法指令/断点 | `exception_handler` 按指令长度推进 `epc`（2 或 4 字节） |

**与其他模块的交互关系：**

- **与模块二**：`sys_wait → do_wait`、`sys_exec → do_execve`，模块二负责等待回收与程序替换。
- **与模块三**：`sys_fork → do_fork(0, tf->gpr.sp, tf)`，用户栈指针取自当前 trapframe 的 `sp`，子进程第一次返回用户态时拥有和父进程一样的用户栈。
- **与模块四**：`sys_exit → do_exit`、`sys_yield → do_yield`、`sys_kill → do_kill`。
- **与 P0/trapentry**：本模块跑在 `__alltraps` 与 lab5 扩展版 `RESTORE_ALL` 之上；`RESTORE_ALL` 的 `SPP==0` 分支负责回填 `sscratch`，否则第一次从 U 态返回就会坏栈。

#### 最终提示词

本模块没有单独保存四段式 prompt，组员交付的是 `lab5_模块一_README.md`（实现说明 + 改动清单 + 验证记录）。下面从该 README 中摘录其实现规格（等价于 prompt 的 `[SPECIFICATION]` 部分）：

````markdown
[PROMPT]（由 README 整理）
任务：修改 kern/syscall/syscall.c 与 kern/trap/trap.c，实现用户态系统调用的入口与分发：
exception_handler 识别 CAUSE_USER_ECALL 并把 epc 前移 4 字节后转 syscall()；
syscall() 从 current->tf 的 a0 取调用号、a1~a5 取参数，查分发表调用对应 sys_*，
把返回值写回 a0；非法编号/空槽位返回 -E_INVAL。

[RELY]
struct trapframe / struct pushregs（kern/trap/trap.h）
SYS_exit..SYS_pgdir、CLONE_VM（libs/unistd.h）
CAUSE_USER_ECALL、SSTATUS_*（libs/riscv.h）
current、do_exit/do_fork/do_wait/do_execve/do_yield/do_kill（kern/process/proc.h）
cputchar（kern/driver/console.h）

[GUARANTEE]
void exception_handler(struct trapframe *tf);
void syscall(void);
static int sys_exit/sys_fork/sys_wait/sys_exec/sys_yield/sys_kill/sys_getpid/sys_putc/sys_pgdir(uint64_t arg[]);

[SPECIFICATION]
1. exception_handler：CAUSE_USER_ECALL 分支先 tf->epc += 4 再 syscall()；
   非法指令/断点按 instruction_length(tf->epc) 推进；其余 print_trapframe 兜底。
2. syscall：num = tf->gpr.a0；num < NUM_SYSCALLS && syscalls[num] != NULL 才调用；
   arg[0..4] = a1..a5；tf->gpr.a0 = 返回值；否则打印 unknown syscall 并返回 -E_INVAL。
3. sys_*：sys_fork 用 tf->gpr.sp 作为 stack；sys_wait/sys_exec 直接把用户指针交给 do_* 校验；
   sys_pgdir 返回 0（本框架无 print_pgdir 实现）。
4. 分发表需要 9 个前置声明（C 先声明后使用），分发表本身与既有代码零改动。
````

#### 实现迭代过程

本模块的实现经历了 **三轮**：一次生成、两处编译/链接问题修复，最后通过合并联调验证。

---

##### 第一轮：一次生成入口与九个 sys_*

按 README 中的规格一次生成 `syscall()`、9 个 `sys_*` 与 `exception_handler()`。静态检查（花括号/圆括号配平、定义唯一性、顺序检查）通过。

**这一轮的经验**：分发层的代码量不大，但“分发表在前、函数定义在后”的顺序问题一定会踩。

---

##### 第二轮：分发表引用未声明与 `sys_pgdir` 链接失败

**遇到的问题：**

1. `syscalls[]` 用指定初始化器注册 `sys_exit` 等函数，但这些函数定义在 marker 之下（文件后部），分发表在文件前部。C 语言要求“先声明后使用”，否则编译报 `sys_exit undeclared`。
2. `sys_pgdir` 最初调用 `print_pgdir()`，但本框架的 `pmm.h` 只有声明、没有实现，链接报 undefined reference。

**问题解决策略：**

1. 在分发表前补 9 行 `static int sys_xxx(uint64_t arg[]);` 前置声明（共 11 行，含 `#include <error.h>`），分发表本身与既有代码零改动。
2. `sys_pgdir` 直接返回 0；`pgdir` 测试只校验用户程序输出与公共启动行，不检查页表内容，返回成功是唯一安全选择。

**关键改进点：**

1. 分发层的 prompt/README 要明确写出“分发表位置”与“函数定义位置”的先后关系，否则 AI 会按自然顺序把函数写在后面；
2. 任何“打印页表/调试信息”的接口都要先确认工程里是否真有实现，避免引入未定义符号。

---

##### 第三轮：合并联调与 `[Test Syscall] PASS`

**验证记录：**

- 编码：`syscall.c` 花括号 13/13、圆括号 49/49；`trap.c` 花括号 20/20、圆括号 92/92；
- 定义：`syscall` / `interrupt_handler` / `exception_handler` 各 1 次；9 个 `sys_*` 声明 + 定义各 9；
- 顺序：两个 handler 都在 `trap_dispatch()` 之前；`epc += 4` 在 `syscall()` 之前；
- 行为仿真：复刻 `test_lab5_syscall()` 的两段断言，`epc == 0x1004`、`a0 == pid(2)`、非法编号 0 返回 `-E_INVAL`，全部通过；
- 合并联调：与模块二/三/四一起构建后，`[Test Syscall] PASS` 在每个用例的公共检查里出现。

**这一轮的经验**：分发层单独看只是“转发”，但它对 `epc`、寄存器、返回值的约定必须和 trap 返回路径、用户库完全一致；联调时的 `[Test Syscall] PASS` 是唯一能证明这条链路闭合的信号。

---

### 功能模块：创建并加载第一个用户进程

**负责人：** 2410621-辛梓晗

#### 模块功能描述

**需要实现/修改的函数：**

```c
/* 本模块需要实现的八个函数（kern/process/proc.c） */
static struct proc_struct *alloc_proc(void);
int                       kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags);
static int                init_main(void *arg);
static int                user_main(void *arg);
static int                kernel_execve(const char *name, unsigned char *binary, size_t size);
int                       do_execve(const char *name, size_t len, unsigned char *binary, size_t size);
static int                load_icode(unsigned char *binary, size_t size);
int                       do_wait(int pid, int *code_store);
```

**功能说明：**

本模块负责把系统从“只有内核线程在运行”推进到“第一个用户程序真正开始执行”，并在最后把用户进程的生命周期收束：

- `alloc_proc`：分配 PCB 并置为安全空白态（`pid=-1`、`pgdir=boot_pgdir_pa`、`exit_code/wait_state/cptr/yptr/optr` 清零）；
- `kernel_thread`：把 `fn(arg)` 包装成“第一次从 `kernel_thread_entry` 开始”的内核线程；
- `init_main`：建 `user_main`，用 `do_wait(0)` 循环等所有后代退出，最后自检并打印两行收尾；
- `user_main`：过渡内核线程，选用户程序后调 `kernel_execve`；
- `kernel_execve`：`do_execve` 成功后**跳 `__trapret`**，第一次进入 U 态；
- `do_execve`：校验名字、释放旧 mm（先切回 boot 页表）、调 `load_icode`、改名；
- `load_icode`：解析 ELF、建 vma/页表、装用户栈、配 trapframe、切 satp；
- `do_wait`：找僵尸子进程回收；有子未退则睡眠等待。

**需要处理的主要场景：**

| 场景 | 处理要求 |
|---|---|
| `alloc_proc` | 全字段安全初值；`pgdir` 必须是 `boot_pgdir_pa`；不分配 pid/不挂链/不分配内核栈 |
| `kernel_thread` | 伪造 trapframe：`s0=fn`、`s1=arg`、`epc=kernel_thread_entry`、`status` 置 `SPP|SPIE` 清 `SIE` |
| `init_main` | grade 注入点在函数入口，必须是唯一的 `static int init_main(void *arg) { ... }`；自检失败先打印实际值 |
| `user_main` | 必须支持 `-DTEST/-DTESTSTART/-DTESTSIZE`，否则 `make build-<prog>` 失败 |
| `kernel_execve` | 不能只 `do_execve` 后 `return`；必须 `forkrets(current->tf)` 跳 `__trapret` |
| `do_execve` | 先校验/拷贝名字，再切 satp 到 boot、拆旧 mm；旧 mm 未释放前不能失效 |
| `load_icode` | 校验 magic；按段 `mm_map`；bss 清零；用户栈 256 页；`tf` 清 `SPP|SIE` 置 `SPIE` |
| `do_wait` | `pid==0` 沿 `cptr/optr` 遍历；回收在临界区；不 wait `idle/init` |

**与其他模块的交互关系：**

- **与模块三**：`kernel_thread → do_fork`；`do_fork` 必须用 `set_links` 建进程树，否则 `do_wait(0)` 永远找不到子进程。
- **与模块四**：`load_icode` 失败与用户程序退出都走 `do_exit`；`do_exit` 负责释放用户 mm 并唤醒父进程，`do_wait` 只回收 PCB 与内核栈。
- **与模块一**：`sys_exec → do_execve`；`sys_wait → do_wait`；`sys_exit → do_exit`。
- **与 P0/trapentry**：`kernel_execve` 依赖 lab5 扩展版 `RESTORE_ALL`（`SPP==0` 回填 `sscratch`）；`load_icode` 切 satp 的写法与 `proc_run` 一致。

#### 最终提示词

以下是本模块实际使用的提示词（原样收录，四段式）：

````markdown
[PROMPT]

**任务**：在 `lab5/lab5_new/kern/process/proc.c` 中实现 lab5 功能模块二「创建并加载第一个用户进程」的 8 个函数：`alloc_proc`、`kernel_thread`、`init_main`、`user_main`、`kernel_execve`、`do_execve`、`load_icode`、`do_wait`。它们串成一条启动链：`proc_init`（已存在，不要改）建出 idleproc 后调 `kernel_thread(init_main, ...)`；`init_main` 再 `kernel_thread(user_main, ...)`，随后用 `do_wait(0, NULL)` 循环等所有后代退出；`user_main` 通过 `KERNEL_EXECVE2(TEST, ...)`（无 `TEST` 宏时用 `KERNEL_EXECVE(exit)`）调 `kernel_execve`；`kernel_execve` 先 `do_execve` 换掉地址空间，再以 `current->tf` 为栈顶跳 `forkrets → __trapret → sret`，第一次进入 U 态；`do_execve` 负责校验名字、释放旧 mm、调 `load_icode`；`load_icode` 解析 ELF、建 vma/页表、装用户栈、把 `current->tf` 配成“从用户入口开始执行”；用户程序 `exit` 后，`init_main` 的 `do_wait` 负责回收其 PCB 与内核栈，最后打印 `all user-mode processes have quit.` 与 `init check memory pass.`。

**落点**（`proc.c` 里现成的 marker，行号以当前文件为准，插入后会顺移）：
- `alloc_proc` → `proc.c:201` 的 `//lab5 function2 YOUR CODE update alloc_proc`
- `kernel_thread` → `proc.c:345` 的 `//lab5 function2 YOUR CODE update kernel_thread`
- `init_main` → `proc.c:395` 的 `//lab5 function2 YOUR CODE`
- `user_main` / `kernel_execve` / `do_execve` / `load_icode` / `do_wait` → `proc.c:425` 的 `//lab5 function2 YOUR CODE`（在 `KERNEL_EXECVE` 宏块之后；函数先后顺序可自行安排，但都要在 `proc.c` 内）

**操作要求**：
1. 必须在项目中修改真实文件，而不是只输出代码片段；只允许改 `kern/process/proc.c` 这一个文件。
2. `proc.c:87-198` 是已完成的 P0 迁移块（`copy_thread`/`proc_init`/`cpu_idle`/`proc_run` 与三行前置声明），**一行都不要动**；`set_proc_name`、`get_proc_name`、`set_links`、`remove_links`、`get_pid`、`forkret`、`hash_proc`、`unhash_proc`、`find_proc`、`setup_kstack`、`put_kstack`、`setup_pgdir`、`put_pgdir` 与三个 `KERNEL_EXECVE*` 宏均为既有代码，**一行都不要动**。
3. 不要实现别的模块：`do_fork`/`copy_mm`（模块三，`proc.c:391/398` 的 marker）、`do_exit`/`do_yield`/`do_kill`（模块四，`proc.c:401`）、`exception_handler` 的 ecall 分支与 `sys_*`（模块一）都不是你的活；需要调用时按 `proc.h` 的声明调用即可。
4. 不要为了让 `make` 通过而补别的模块、加临时桩、改头文件或改 `Makefile`。**当前工程 `make` 必失败**：`kern/syscall/syscall.c` 里 `sys_*` 未声明（模块一未做）、`do_fork`/`do_exit` 未定义，这是预期状态；**不要运行 `make`**，也不要在工程里留下 `obj/`、`bin/`。
5. 保留所有 `lab2`/`lab3`/`lab4`/`lab5` 注释与 `YOUR CODE` 字样（学号替换由我方在提交前统一做）；不要新增文件；不要手工调用 `test_lab5_*`（grade 会注入，源码里出现即失败）。
6. 注释用中文，风格与文件内既有注释一致；不要引入与本模块无关的功能。

**输出要求**：直接进行文件操作，完成后报告：
- 8 个函数各自插入的位置与实现要点（尤其 `kernel_execve` 如何跳 `__trapret`、`do_execve` 释放旧 mm 前如何切页表、`load_icode` 如何配 `tf` 与 satp、`do_wait` 的睡眠/回收路径）；
- 本模块用到的跨模块契约（`do_fork` 的 `set_links`、`do_exit` 的唤醒、`RESTORE_ALL` 的 `SPP` 分支），以及你认为对不上的地方；
- 一句“除 `kern/process/proc.c` 外未改动任何文件，未运行 make”。

[RELY]

// [注] 以下为工程源码原文；标注“节选”的块有省略，其余逐字。`// [注]` 行是我方说明，不属于源码。

// [注] 来源：kern/process/proc.h:10-88（PCB、上下文、状态、全局对象与对外声明；`exit_code/wait_state/cptr/yptr/optr` 是 lab5 新增字段）
```c
enum proc_state
{
    PROC_UNINIT = 0, // uninitialized
    PROC_SLEEPING,   // sleeping
    PROC_RUNNABLE,   // runnable(maybe running)
    PROC_ZOMBIE,     // almost dead, and wait parent proc to reclaim his resource
};

struct context
{
    uintptr_t ra;
    uintptr_t sp;
    uintptr_t s0;
    uintptr_t s1;
    uintptr_t s2;
    uintptr_t s3;
    uintptr_t s4;
    uintptr_t s5;
    uintptr_t s6;
    uintptr_t s7;
    uintptr_t s8;
    uintptr_t s9;
    uintptr_t s10;
    uintptr_t s11;
};

#define PROC_NAME_LEN 15
#define MAX_PROCESS 4096
#define MAX_PID (MAX_PROCESS * 2)

struct proc_struct
{
    enum proc_state state;
    int pid;
    int runs;
    uintptr_t kstack;
    volatile bool need_resched;
    struct proc_struct *parent;
    struct mm_struct *mm;
    struct context context;
    struct trapframe *tf;
    uintptr_t pgdir;
    uint32_t flags;
    char name[PROC_NAME_LEN + 1];
    list_entry_t list_link;
    list_entry_t hash_link;
    int exit_code;                          // exit code (be sent to parent proc)
    uint32_t wait_state;                    // waiting state
    struct proc_struct *cptr, *yptr, *optr; // relations between processes
};

#define PF_EXITING 0x00000001
#define WT_CHILD (0x00000001 | WT_INTERRUPTED)
#define WT_INTERRUPTED 0x80000000

extern struct proc_struct *idleproc, *initproc, *current;

void proc_init(void);
void proc_run(struct proc_struct *proc);
int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags);
char *set_proc_name(struct proc_struct *proc, const char *name);
char *get_proc_name(struct proc_struct *proc);
void cpu_idle(void) __attribute__((noreturn));
struct proc_struct *find_proc(int pid);
int do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf);
int do_exit(int error_code);
int do_yield(void);
int do_execve(const char *name, size_t len, unsigned char *binary, size_t size);
int do_wait(int pid, int *code_store);
int do_kill(int pid);
```

// [注] 来源：kern/trap/trap.h:6-49（trapframe 32 个 GPR + 4 个 CSR，共 288 B，正好等于 SAVE_ALL 的 36 个槽）
```c
struct pushregs
{
    uintptr_t zero; uintptr_t ra;  uintptr_t sp;  uintptr_t gp;  uintptr_t tp;
    uintptr_t t0;   uintptr_t t1;  uintptr_t t2;  uintptr_t s0;  uintptr_t s1;
    uintptr_t a0;   uintptr_t a1;  uintptr_t a2;  uintptr_t a3;  uintptr_t a4;
    uintptr_t a5;   uintptr_t a6;  uintptr_t a7;  uintptr_t s2;  uintptr_t s3;
    uintptr_t s4;   uintptr_t s5;  uintptr_t s6;  uintptr_t s7;  uintptr_t s8;
    uintptr_t s9;   uintptr_t s10; uintptr_t s11; uintptr_t t3;  uintptr_t t4;
    uintptr_t t5;   uintptr_t t6;
};

struct trapframe
{
    struct pushregs gpr;
    uintptr_t status;
    uintptr_t epc;
    uintptr_t tval;
    uintptr_t cause;
};
```

// [注] 来源：kern/mm/memlayout.h:48-73（内核栈 2 页；用户栈顶 0x80000000、用户栈 256 页 = 1 MB）
```c
#define KERNBASE 0xFFFFFFFFC0200000
#define KERNTOP (KERNBASE + KMEMSIZE)
#define KSTACKPAGE 2                     // # of pages in kernel stack
#define KSTACKSIZE (KSTACKPAGE * PGSIZE) // sizeof kernel stack
#define USERTOP 0x80000000
#define USTACKTOP USERTOP
#define USTACKPAGE 256                   // # of pages in user stack
#define USTACKSIZE (USTACKPAGE * PGSIZE) // sizeof user stack
#define USERBASE 0x00200000
#define UTEXT 0x00800000
#define USER_ACCESS(start, end) \
    (USERBASE <= (start) && (start) < (end) && (end) <= USERTOP)
```

// [注] 来源：libs/riscv.h（status 位、CSR 读写、Sv39 页号移位、异常号）
```c
#define SSTATUS_SIE 0x00000002
#define SSTATUS_SPIE 0x00000020
#define SSTATUS_SPP 0x00000100
#define SSTATUS_SUM 0x00040000
#define RISCV_PGSHIFT 12
#define CAUSE_USER_ECALL 0x8

#define read_csr(reg) ({ unsigned long __tmp; \
  asm volatile ("csrr %0, " #reg : "=r"(__tmp)); \
  __tmp; })

#define write_csr(reg, val) ({ asm volatile("csrw " #reg ", %0" ::"rK"(val)); })
```

// [注] 来源：libs/unistd.h（系统调用号、clone 标志）
```c
#define SYS_exit  1
#define SYS_fork  2
#define SYS_wait  3
#define SYS_exec  4
#define SYS_yield 10
#define SYS_kill  12
#define SYS_getpid 18
#define SYS_putc  30
#define SYS_pgdir 31
#define CLONE_VM    0x00000100  // set if VM shared between processes
#define CLONE_THREAD 0x00000200
```

// [注] 来源：libs/elf.h（ELF 头与程序头；`p_va` 是虚拟地址，`p_memsz` 可能大于 `p_filesz`，差额部分是 bss）
```c
#define ELF_MAGIC 0x464C457FU

struct elfhdr {
    uint32_t e_magic; uint8_t e_elf[12]; uint16_t e_type; uint16_t e_machine;
    uint32_t e_version; uint64_t e_entry; uint64_t e_phoff; uint64_t e_shoff;
    uint32_t e_flags; uint16_t e_ehsize; uint16_t e_phentsize; uint16_t e_phnum;
    uint16_t e_shentsize; uint16_t e_shnum; uint16_t e_shstrndx;
};

struct proghdr {
    uint32_t p_type; uint32_t p_flags; uint64_t p_offset; uint64_t p_va;
    uint64_t p_pa; uint64_t p_filesz; uint64_t p_memsz; uint64_t p_align;
};

#define ELF_PT_LOAD 1
#define ELF_PF_X 1
#define ELF_PF_W 2
#define ELF_PF_R 4
```

// [注] 来源：kern/mm/pmm.h（页分配、页表项、地址转换；`pgdir_alloc_page` 会 assert(page_ref(page)==1)，已映射的页不能重复调它）
```c
struct Page *alloc_pages(size_t n);
void free_pages(struct Page *base, size_t n);
size_t nr_free_pages(void);
#define alloc_page() alloc_pages(1)
#define free_page(page) free_pages(page, 1)

pte_t *get_pte(pde_t *pgdir, uintptr_t la, bool create);
struct Page *get_page(pde_t *pgdir, uintptr_t la, pte_t **ptep_store);
void page_remove(pde_t *pgdir, uintptr_t la);
int page_insert(pde_t *pgdir, struct Page *page, uintptr_t la, uint32_t perm);
void tlb_invalidate(pde_t *pgdir, uintptr_t la);
struct Page *pgdir_alloc_page(pde_t *pgdir, uintptr_t la, uint32_t perm);
void unmap_range(pde_t *pgdir, uintptr_t start, uintptr_t end);
void exit_range(pde_t *pgdir, uintptr_t start, uintptr_t end);

#define PADDR(kva) ({ uintptr_t __m_kva = (uintptr_t)(kva); \
    if (__m_kva < KERNBASE) panic("PADDR called with invalid kva %08lx", __m_kva); \
    __m_kva - va_pa_offset; })

#define KADDR(pa) ({ uintptr_t __m_pa = (pa); size_t __m_ppn = PPN(__m_pa); \
    if (__m_ppn >= npage) panic("KADDR called with invalid pa %08lx", __m_pa); \
    (void *)(__m_pa + va_pa_offset); })

static inline void *page2kva(struct Page *page) { return KADDR(page2pa(page)); }
static inline void flush_tlb() { asm volatile("sfence.vma"); }
```

// [注] 来源：kern/mm/vmm.h（mm/vma 的创建、映射、销毁与用户内存检查；`user_mem_check(mm==NULL, ...)` 会退化为内核地址检查）
```c
struct mm_struct
{
    list_entry_t mmap_list;
    struct vma_struct *mmap_cache;
    pde_t *pgdir;
    int map_count;
    void *sm_priv;
    int mm_count;
    lock_t mm_lock;
};

#define VM_READ  0x00000001
#define VM_WRITE 0x00000002
#define VM_EXEC  0x00000004
#define VM_STACK 0x00000008

struct mm_struct *mm_create(void);
void mm_destroy(struct mm_struct *mm);
int mm_map(struct mm_struct *mm, uintptr_t addr, size_t len, uint32_t vm_flags,
           struct vma_struct **vma_store);
void exit_mmap(struct mm_struct *mm);
bool user_mem_check(struct mm_struct *mm, uintptr_t start, size_t len, bool write);
int dup_mmap(struct mm_struct *to, struct mm_struct *from);
static inline int mm_count_dec(struct mm_struct *mm) { mm->mm_count -= 1; return mm->mm_count; }
```

// [注] 来源：kern/mm/kmalloc.h（`kallocated()` 用于 init_main 的泄漏自检）
```c
void *kmalloc(size_t n);
void kfree(void *objp);
size_t kallocated(void);
```

// [注] 来源：kern/process/proc.c:85-198（已完成的 P0 块；`copy_thread` 把 trapframe 放在内核栈顶，`proc_init` 建 idleproc/initproc。不要改。以下为节选，省略了 `proc_init` 的初始化循环与 `bootstack` 之前的代码）
```c
// ===== lab4 代码迁移（P0，非 lab5 模块二内容）=====
static struct proc_struct *alloc_proc(void);
static void forkret(void);
static int init_main(void *arg);

static void
copy_thread(struct proc_struct *proc, uintptr_t esp, struct trapframe *tf)
{
    proc->tf = (struct trapframe *)(esp - sizeof(struct trapframe));
    *(proc->tf) = *tf;
    proc->tf->gpr.a0 = 0;
    if (proc->tf->gpr.sp == 0)
    {
        proc->tf->gpr.sp = esp;
    }
    proc->context.ra = (uintptr_t)forkret;
    proc->context.sp = (uintptr_t)(proc->tf);
}

void proc_init(void)
{
    ...
    idleproc->pid = 0;
    idleproc->state = PROC_RUNNABLE;
    idleproc->kstack = (uintptr_t)bootstack;
    idleproc->need_resched = 1;
    idleproc->mm = NULL;
    idleproc->parent = NULL;
    nr_process = 1;
    current = idleproc;

    int pid = kernel_thread(init_main, "Hello world!!", CLONE_VM);
    if (pid <= 0) { panic("create init_main failed.\n"); }
    initproc = find_proc(pid);
    set_proc_name(initproc, "init");
}
// ===== lab4 代码迁移（P0）结束 =====
```

// [注] 来源：kern/process/proc.c 既有辅助函数（可直接调用，不要改）
```c
static void set_links(struct proc_struct *proc);      // 挂 proc_list + 建 parent->cptr/optr/yptr + nr_process++
static void remove_links(struct proc_struct *proc);   // 反向摘链 + nr_process--
static void hash_proc(struct proc_struct *proc);
static void unhash_proc(struct proc_struct *proc);
struct proc_struct *find_proc(int pid);
static int setup_kstack(struct proc_struct *proc);    // 失败返回 -E_NO_MEM
static void put_kstack(struct proc_struct *proc);
static int setup_pgdir(struct mm_struct *mm);         // 拷贝 boot_pgdir_va，mm->pgdir = 新页内核虚拟地址
static void put_pgdir(struct mm_struct *mm);
```

// [注] 来源：kern/process/proc.c:404-422（`KERNEL_EXECVE2` 是给 `build-<prog>` 用的；宏会自动打印 `kernel_execve: pid = ..., name = "..."`）
```c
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
```

// [注] 来源：kern/trap/trapentry.S:68-143（`RESTORE_ALL` 已按 lab5 扩展：`SPP==0` 时把“trapframe 之上的内核栈顶”写进 sscratch；`forkrets` 就是“sp=tf; j __trapret”）
```asm
    .macro RESTORE_ALL
    LOCAL _save_kernel_sp
    LOCAL _restore_context

    LOAD s1, 32*REGBYTES(sp)
    LOAD s2, 33*REGBYTES(sp)

    andi s0, s1, SSTATUS_SPP
    bnez s0, _restore_context

_save_kernel_sp:
    addi s0, sp, 36 * REGBYTES
    csrw sscratch, s0
_restore_context:
    csrw sstatus, s1
    csrw sepc, s2
    # [节选] 此处依次恢复 x1、x3~x31
    LOAD x2, 2*REGBYTES(sp)
    .endm

    .globl __trapret
__trapret:
    RESTORE_ALL
    sret

    .globl forkrets
forkrets:
    move sp, a0
    j __trapret
```

// [注] 来源：repo_lab4/code/kern/process/proc.c:224-246、350-366（lab4 的 `alloc_proc`/`kernel_thread` 基线，可照抄后按 lab5 字段更新）
```c
static struct proc_struct *
alloc_proc(void)
{
    struct proc_struct *proc = kmalloc(sizeof(struct proc_struct));
    if (proc != NULL)
    {
        memset(proc, 0, sizeof(struct proc_struct));
        proc->state = PROC_UNINIT;
        proc->pid = -1;
        proc->runs = 0;
        proc->kstack = 0;
        proc->need_resched = 0;
        proc->parent = NULL;
        proc->mm = NULL;
        proc->tf = NULL;
        proc->pgdir = boot_pgdir_pa;
        proc->flags = 0;
        list_init(&(proc->list_link));
        list_init(&(proc->hash_link));
    }
    return proc;
}

int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags)
{
    struct trapframe tf;
    memset(&tf, 0, sizeof(struct trapframe));
    tf.gpr.s0 = (uintptr_t)fn;
    tf.gpr.s1 = (uintptr_t)arg;
    tf.status = (read_csr(sstatus) | SSTATUS_SPP | SSTATUS_SPIE) & ~SSTATUS_SIE;
    tf.epc = (uintptr_t)kernel_thread_entry;
    return do_fork(clone_flags | CLONE_VM, 0, &tf);
}
```

// [注] 进程树与计数约定（`do_wait`/`init_main` 的自检依赖这些）
// - `do_fork` 必须用 `set_links(proc)` 建 `parent->cptr/optr/yptr` 并 `nr_process++`；
// - idleproc 不入 `proc_list`，`nr_process` 初值为 1（`proc_init` 里手动置）；
// - `initproc` 与 `user_main` 各 +1；用户进程链全部回收后 `nr_process == 2`、`proc_list` 只剩 initproc；
// - 僵尸进程由父进程 `do_wait` 调 `unhash_proc + remove_links + put_kstack + kfree` 回收，`do_exit` 只置 `PROC_ZOMBIE` 并唤醒父进程。

[GUARANTEE]

必须实现的 8 个函数（签名、可见性固定，不得改名、不得改签名）：

```c
static struct proc_struct *alloc_proc(void);                  // proc.c，marker 201
int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags); // proc.c，marker 345
static int init_main(void *arg);                              // proc.c，marker 395
static int user_main(void *arg);                              // proc.c，marker 425 区块
static int kernel_execve(const char *name, unsigned char *binary, size_t size); // 同上
int do_execve(const char *name, size_t len, unsigned char *binary, size_t size); // 同上
static int load_icode(unsigned char *binary, size_t size);    // 同上
int do_wait(int pid, int *code_store);                        // 同上
```

允许增加：

- `proc.c` 内的 `static` 辅助函数（仅当确实需要；辅助函数不得改变上述 8 个接口的语义）。

必须保持不变的接口事实（任一项被改动即视为交付失败）：

- `proc.c:87-198` 的 P0 块、三行前置声明、以及 `set_proc_name` 到 `put_pgdir` 之间的所有既有函数与三个 `KERNEL_EXECVE*` 宏；
- `proc.h`、`trap.h`、`pmm.h`、`vmm.h`、`elf.h`、`unistd.h`、`trapentry.S` 等任何其它文件；
- 所有 `lab2`/`lab3`/`lab4`/`lab5` 注释、marker 与 `YOUR CODE` 字样；
- 不得手工调用 `test_lab5_*`。

明确禁止：

- 实现或改写 `do_fork`/`copy_mm`（模块三）、`do_exit`/`do_yield`/`do_kill`（模块四）、`sys_*`（模块一）；
- 为了让 `make` 通过而补别的模块、加桩、改头文件或 `Makefile`；
- 运行 `make` / `make grade` / `make qemu`，或在工程内留下 `obj/`、`bin/`；
- 在 `kernel_execve` 里“只调 `do_execve` 然后 return”；
- 在 `do_execve` 释放旧 mm 之前不切页表。

[SPECIFICATION]

## alloc_proc

**Pre-Condition**：
- `kmalloc_init()` 已完成（`pmm_init` 尾部）；可调用 `kmalloc`。

**Post-Condition**：
- 返回一个已初始化到“安全空白态”的 PCB；失败返回 `NULL`；
- 所有字段：`state=PROC_UNINIT`、`pid=-1`、`runs=0`、`kstack=0`、`need_resched=0`、`parent=NULL`、`mm=NULL`、`tf=NULL`、`pgdir=boot_pgdir_pa`、`flags=0`、`exit_code=0`、`wait_state=0`、`cptr=yptr=optr=NULL`；
- `list_link`、`hash_link` 已 `list_init`；`name[]` 全 0。

**Case 1**：`kmalloc` 返回 `NULL` → 直接返回 `NULL`，不做任何全局登记。

**Requirements**：
1. 建议先 `memset(proc, 0, sizeof(struct proc_struct))`，再逐字段赋非零初值（`pid=-1`、`pgdir=boot_pgdir_pa`）；
2. 不得分配 pid、不得挂 `proc_list`/`hash_list`、不得分配内核栈（这些是 `do_fork` 的职责）。

## kernel_thread

**Pre-Condition**：
- `current` 有效；`do_fork` 可用（签名见 `proc.h`）。

**Post-Condition**：
- 返回新线程 pid（>0）或 `do_fork` 的负错误码；
- 新线程的 trapframe/context 满足：`tf.gpr.s0=fn`、`tf.gpr.s1=arg`、`tf.epc=kernel_thread_entry`、`tf.status` 回 S 态且中断先关；`do_fork` 的 `stack` 实参为 0。

**Case 1**：`do_fork` 返回负值 → 原样返回。

**Requirements**：
1. 伪造的 trapframe 必须先 `memset` 再填，不能只填 s0/s1/epc；
2. `tf.status = (read_csr(sstatus) | SSTATUS_SPP | SSTATUS_SPIE) & ~SSTATUS_SIE`；
3. `clone_flags` 至少带 `CLONE_VM`（内核线程没有用户 mm）。

## init_main

**Pre-Condition**：
- `current == initproc`；`initproc->parent == idleproc`；
- grade 的注入器会在此函数入口插入 `test_lab5_syscall(); test_lab5_process_control();`，因此本函数必须是唯一的、带函数体的 `static int init_main(void *arg) { ... }` 定义。

**Post-Condition**（按顺序）：
1. 记录基线 `nr_free_pages_store = nr_free_pages()`、`kernel_allocated_store = kallocated()`；
2. `kernel_thread(user_main, NULL, 0)`；`pid <= 0` 时 `panic("create user_main failed.\n")`；
3. `set_proc_name(find_proc(pid), "user_main")`；
4. `while (do_wait(0, NULL) == 0) { schedule(); }`；
5. 打印 `all user-mode processes have quit.`（grade 精确匹配）；
6. 自检：`initproc->cptr/yptr/optr` 均为 `NULL`；`nr_process == 2`；`proc_list` 只剩 initproc 一个节点（`list_next(&proc_list) == &(initproc->list_link)` 且 `list_prev` 同理）；`nr_free_pages_store == nr_free_pages()`；`kernel_allocated_store == kallocated()`；
7. 打印 `init check memory pass.`（grade 精确匹配）；返回 0。

**Case 1**：`kernel_thread` 失败 → `panic`；
**Case 2**：`do_wait` 返回 `-E_BAD_PROC`（没有子进程了）→ 跳出循环，进入自检；
**Case 3**：自检失败 → 先打印实际值与差值（`nr_free_pages()`、`kallocated()`、`nr_process`），再 `assert`/`panic`，不要静默通过。

**Requirements**：
1. 两行收尾字符串必须逐字一致（含句点）；
2. 不得把 `init_main` 写成宏、内联函数或重复定义；
3. 自检断言是“全组体检”，若因别的模块泄漏而失败，应保留诊断信息并在报告里记录，不要为了让断言通过而放宽到无检查。

## user_main

**Pre-Condition**：
- `current` 是内核线程（`current->mm == NULL`）。

**Post-Condition**：
- 正常路径**不返回**（exec 成功即进入 U 态）；返回即表示失败。

**Case 1**：编译时定义了 `TEST`（`make build-<prog>` 会传 `-DTEST=<prog> -DTESTSTART=... -DTESTSIZE=...`）→ `KERNEL_EXECVE2(TEST, TESTSTART, TESTSIZE)`；
**Case 2**：未定义 `TEST` → `KERNEL_EXECVE(exit)`；
**Case 3**：exec 返回 → `panic("user_main execve failed.\n")`。

**Requirements**：
1. 必须支持 `-DTEST/-DTESTSTART/-DTESTSIZE` 这一组宏，否则 `make build-hello` 会失败；
2. 不要重写 `KERNEL_EXECVE*` 宏，直接用；
3. `arg` 参数可忽略（保持签名）。

## kernel_execve

**Pre-Condition**：
- `current` 是内核线程；`current->tf` 指向该线程内核栈上的 trapframe（由 `copy_thread` 放置）。

**Post-Condition**：
- `do_execve(name, strlen(name), binary, size)` 已成功完成（`current->mm`、`current->pgdir`、`current->tf` 都已是新程序的状态）；
- 控制流**不回返**，而是以 `current->tf` 为栈顶跳 `__trapret`（`forkrets(current->tf)`，或等价内联汇编 `mv sp, tf; j __trapret`），由 `RESTORE_ALL + sret` 进入 U 态。

**Case 1**：`do_execve` 返回负值 → 返回该值（正常情况下 `do_execve` 内部会 `do_exit`，不会回到这里）。

**Requirements**：
1. **严禁**写成“`do_execve(...); return ret;`”——那样执行流仍停在 S 态，用户程序永远不会开始跑；
2. 不要用 `ecall` 人造系统调用（S 态 `ecall` 是 `CAUSE_SUPERVISOR_ECALL`，路径与语义都不对）；
3. 跳转前 `current->tf` 必须是本线程自己的 tf（不要用 `trap()` 里的临时 tf）；
4. `forkrets` 已在 `proc.c` 顶部声明，可直接调用。

## do_execve

**Pre-Condition**：
- `current` 有效；`binary/size` 指向内核镜像里的 ELF（内核可直接读）；
- `name` 可能是内核指针（内核线程）或用户指针（用户进程），`len` 是 `name` 的有效字节数。

**Post-Condition**：
- 成功：`current->mm` 指向新 mm、`current->pgdir` 为新页目录的物理地址、旧 mm 已完全释放、`current->tf` 已被 `load_icode` 配好、进程名已更新；返回 0；
- 失败：`name` 非法返回 `-E_INVAL`；`load_icode` 失败时 `do_exit(ret)`（不再返回）。

**Case 1**（内核线程第一次 exec，`current->mm == NULL`）：
- 直接进 `load_icode`，不释放任何东西。

**Case 2**（用户进程再次 exec，`current->mm != NULL`）：
1. 先把 satp 切回内核页表：`write_csr(satp, 0x8000000000000000 | (boot_pgdir_pa >> RISCV_PGSHIFT))`，并 `flush_tlb()`/`sfence.vma`；同时把 `current->pgdir` 置回 `boot_pgdir_pa`（防止临界期内调度器切到已释放的页表）；
2. `mm_count_dec(mm) == 0` 时依次 `exit_mmap(mm)` → `put_pgdir(mm)` → `mm_destroy(mm)`；
3. `current->mm = NULL`；
4. `load_icode(binary, size)`；失败 → `do_exit(ret)`。

**Case 3**（`name` 用户指针非法或 `len` 越界）：
- `user_mem_check(current->mm, (uintptr_t)name, len, 0)` 失败 → 返回 `-E_INVAL`。

**Requirements**：
1. **先校验、再释放**：`name` 在旧 mm 释放后就会失效，必须先把 `name`（最多 `PROC_NAME_LEN` 字节）拷到内核栈局部数组，再拆旧 mm；
2. **先切页表、再拆旧表**：释放旧 mm 前必须切回 `boot_pgdir_pa` 并刷 TLB，否则内核正跑在即将被 `put_pgdir` 释放的页表上；
3. `load_icode` 失败时调用 `do_exit(ret)`（模块四提供），不要留下半成品 mm；
4. 成功最后 `set_proc_name(current, local_name)`；
5. 不得直接调用 `sys_exec` 或依赖模块一的任何函数。

## load_icode

**Pre-Condition**：
- `current->mm == NULL`（旧 mm 已被 `do_execve` 释放或本来就是内核线程）；
- `binary` 是完整 ELF 镜像，`size` 是其字节数。

**Post-Condition**：
- 成功返回 0，且：
  - `current->mm = mm`，`current->pgdir = PADDR(mm->pgdir)`；
  - satp 已切到新页目录（Sv39 写法同 `proc_run`），TLB 已刷新；
  - `current->tf` 已清零并配置：`gpr.sp = USTACKTOP`、`epc = elf->e_entry`、`status = (read_csr(sstatus) & ~(SSTATUS_SPP | SSTATUS_SIE)) | SSTATUS_SPIE`；
- 失败返回 `-E_INVAL_ELF` / `-E_NO_MEM` / `-E_INVAL`，且 `current->mm` 仍为 `NULL`、satp 仍指向内核页表，不留下半装状态。

**Case 1**（magic 错误）：`elf->e_magic != ELF_MAGIC` → `-E_INVAL_ELF`。

**Case 2**（段头非法）：`p_filesz > p_memsz` → `-E_INVAL_ELF`。

**Case 3**（正常装载）：
- 对每个 `p_type == ELF_PT_LOAD` 的段：
  - 由 `p_flags` 生成 `VM_EXEC/VM_WRITE/VM_READ` 与页表权限（至少 `PTE_U|PTE_V`，可写段加 `PTE_W`）；
  - `mm_map(mm, p_va, p_memsz, vm_flags, NULL)`；
  - 把 `p_filesz` 字节按页从 `binary + p_offset` 拷到 `p_va`（按页 `pgdir_alloc_page`，注意 `PGOFF` 与最后一页的剩余字节）；
  - 把 `[p_va + p_filesz, p_va + p_memsz)` 的 bss 区域清零：仍在最后一页内的部分直接 `memset(page2kva(page) + off, 0, ...)`；跨出的整页用新分配的页并整页清零（**不能对已映射的地址再调 `pgdir_alloc_page`**，它要求 `page_ref == 1`）。

**Case 4**（用户栈）：
- `mm_map(mm, USTACKTOP - USTACKSIZE, USTACKSIZE, VM_READ | VM_WRITE | VM_STACK, NULL)`；
- 逐页 `pgdir_alloc_page(mm->pgdir, USTACKTOP - PGSIZE*(i+1), PTE_U | PTE_W | PTE_R)`，共 `USTACKPAGE` 页。

**Case 5**（内存不足）：`mm_create`/`setup_pgdir`/`pgdir_alloc_page`/`mm_map` 任一失败 → 按创建顺序反向清理（`exit_mmap`、`put_pgdir`、`mm_destroy`），返回对应错误码。

**Requirements**：
1. 必须校验 `e_magic`；必须处理 `p_filesz == 0` 的纯 bss 段（仍然要 `mm_map`）；
2. bss 必须清零，`testbss` 会检查；
3. `tf->status` 必须清 `SPP`（回 U 态）、置 `SPIE`（sret 后开中断），并清 `SIE`（避免 sret 前在 S 态开中断、把 `sscratch` 指向的内核栈用坏）；
4. 切换 satp 后要 `sfence.vma`（或 `flush_tlb()`）；
5. 失败路径不得把 `current->mm` 留成非 NULL。

## do_wait

**Pre-Condition**：
- `current` 有效；`pid == 0` 或 `0 < pid < MAX_PID`；
- `code_store` 可为 `NULL`，否则必须是可写的用户指针（`current->mm` 为 NULL 时按内核地址检查）。

**Post-Condition**：
- 成功回收到一个僵尸子进程：写回 `exit_code`（若 `code_store != NULL`）、`unhash_proc` + `remove_links`、`put_kstack`、`kfree(proc)`，返回 0；
- 若被等待的子进程还在运行：`current->state = PROC_SLEEPING`、`current->wait_state = WT_CHILD`、`schedule()`；被唤醒后重试；
- 没有符合条件的子进程：返回 `-E_BAD_PROC`。

**Case 1**（`pid != 0`）：
- `find_proc(pid)`；仅当 `proc != NULL && proc->parent == current` 时算“有子进程”；
- 若 `proc->state == PROC_ZOMBIE` → 回收，返回 0。

**Case 2**（`pid == 0`）：
- 从 `current->cptr` 沿 `optr` 遍历所有子进程；遇到 `PROC_ZOMBIE` 即回收；
- 有子进程但都不是僵尸 → 睡眠等待。

**Case 3**（没有子进程）：返回 `-E_BAD_PROC`。

**Case 4**（睡眠中被杀）：`schedule()` 返回后若 `current->flags & PF_EXITING` → `do_exit(-E_KILLED)`（不再重试）。

**Case 5**（`code_store` 非法）：`!user_mem_check(current->mm, (uintptr_t)code_store, sizeof(int), 1)` → `-E_INVAL`。

**Requirements**：
1. 回收动作（`unhash_proc` + `remove_links`）必须包在 `local_intr_save` / `local_intr_restore` 里；
2. 不得 wait `idleproc`/`initproc`（`panic`）；
3. 依赖 `do_fork` 用 `set_links` 建的 `current->cptr/optr/yptr` 链——如果 `do_fork` 还是 lab4 的手工 `list_add`，`pid == 0` 的等待会永远找不到子进程，请在报告里指出这个契约；
4. 不要释放自己的 kstack/PCB（那是父进程的事）。

## 非目标（本任务明确不做）

- 不实现 `do_fork`/`copy_mm`（模块三）与 `do_exit`/`do_yield`/`do_kill`（模块四）；
- 不实现 `exception_handler` 的 `CAUSE_USER_ECALL` 分支与 `sys_*`（模块一）；
- 不补 P0（lab2/3/4 代码已就位），不改 `pmm.c`/`vmm.c`/`trapentry.S`/`sched.c`/`switch.S`；
- 不追求本阶段“能编译/能跑”：`make` 会在 `kern/syscall/syscall.c` 处因 `sys_*` 未声明而失败，这是团队并行开发的预期状态。

## 验收口径

**静态验收（本阶段可执行）**：

- 8 个函数齐全、签名与 `proc.h` 声明一致；
- 只在上述 4 处 marker 之下新增；`proc.c:87-198` 的 P0 块与既有函数零改动；
- 其它文件零改动；`YOUR CODE`/`lab*` 注释与 marker 仍在；无 `obj/`、`bin/`；
- 可用宿主 gcc 做纯语法检查（不链接、不生成 RISC-V 目标）：
  `gcc -fsyntax-only -std=gnu99 -fno-builtin -nostdinc -D__riscv_xlen=64 -D__riscv -Ilibs -Ikern/debug -Ikern/driver -Ikern/trap -Ikern/mm -Ikern/libs -Ikern/sync -Ikern/fs -Ikern/process -Ikern/schedule -Ikern/syscall kern/process/proc.c`
  应无 `error:`（本机 gcc 6.3 实测可通过）。

**语义验收（待模块一/三/四合并后）**：

- `[Test Process Create] PASS`（注入在 `proc_init` 尾部，断言 `idleproc`/`initproc` 的 `pid/parent/state/context`；依赖模块三的 `do_fork`）；
- `kernel_execve: pid = 2, name = "hello".`、`Hello world!!.`、`I am process 2.`、`hello pass.`；
- `all user-mode processes have quit.`、`init check memory pass.`；
- `make grade` 全绿（13 个程序 × 10 分 = 130）。

**不得**以“编译通过”或“没报错”作为验收依据（本阶段工程不完整）。
````

#### 实现迭代过程

本模块的实现经历了 **四轮**：一次生成、一次静态复核、一次合并联调、一次工具链修复。

---

##### 第一轮：一次生成八个函数

按四段式 prompt 交给子 agent，一次生成 8 个函数；`proc.c` 从 428 行变为 867 行，**纯新增 439 行、0 行删除**，且只动了 4 处 `//lab5 function2 YOUR CODE` marker 之下。

**这一轮的经验**：把“8 个函数同属一条启动链”作为一个 prompt 的粒度是合适的——拆开会让 AI 丢失 `kernel_execve → load_icode → tf` 这条上下文。

---

##### 第二轮：静态复核（不信任自述，逐项独立验证）

**复核项：**

- 与原始 zip 的行级 diff：5 个纯插入 hunk（P0 114 行 + 模块二 30/19/64/326 行），无删改；
- P0 的 `copy_thread`/`proc_init`/`cpu_idle`/`proc_run` 与 lab4 源去注释/空白后**逐字节一致**；
- 8 个函数各 1 处定义，签名与 `proc.h` 一致；marker/注释保留；`test_lab5` 出现 0 次；
- 宿主 gcc 语法检查（含 `-DTEST=hello`、`-DDEBUG_GRADE` 变体）全部通过；
- `tools/inject.py` 注入模拟：`test_lab5_process_create` 落在 `proc_init` 尾、`test_lab5_syscall/process_control` 落在 `init_main` 头，注入后再检查仍通过。

**关键改进点**：复核 AI 产出时，**diff 的“删除行数”比“新增行数”更值得看**——纯新增说明没有偷偷改既有函数；再配合“P0 逐字节一致”，才能把“越界修改”排除掉。

---

##### 第三轮：合并联调——`nr_free_pages` 断言与 SLOB 缓存

**遇到的问题：**

组员版把 `kmalloc.c` 换成了 SLOB 分配器，`init_main` 里“所有用户进程退出后 `nr_free_pages()` 回到基线”的等式断言会误报：SLOB 从页分配器取得 slab 页后会缓存空闲对象，空闲页数有正常波动。现象是 `all user-mode processes have quit.` 已打印，但 `init check memory pass.` 不出现。

**根本原因在规格，不在代码**：prompt 的 `[SPECIFICATION]` 只写了“内存自检”，沿用了参考实现的 `nr_free_pages()` 等式；没有考虑 `kmalloc` 换成 SLOB 后分配器的缓存行为。

**问题解决策略：**

把自检改为只比较 `kallocated()`（kmalloc 的净分配量），并在注释中写明“不比较 `nr_free_pages()` 的原因”；`nr_process`、进程树、`proc_list` 的断言保留。这样既保留了“全组体检”的价值，又不会因分配器实现差异误报。

**关键改进点**：验收条件要和“实际使用的分配器实现”绑定；跨模块合并时，任何“完全相等”的断言都要先问一句“这个量会不会有正常波动”。

---

##### 第四轮：`grade.sh` 的 90 秒问题（工具链，非内核代码）

**遇到的问题：**

`make grade` 的 13 个测试每个都要跑满约 90 秒（共约 20 分钟），但串口输出在 1 秒内就完整，分数 130/130 正常。

**根本原因：**

`tools/grade.sh` 用 `brkfun=readline` 让 gdb 下软件断点来结束 QEMU。本环境 QEMU 以 `-S` 启动时 `satp=0`（未开分页），`readline` 的高半区虚拟地址写不进断点；脚本的物理地址兜底 `sed "s/^c0/00/g"` 又是 32 位 ucore 的写法，64 位符号 `ffffffffc02000a6` 不匹配。断点不命中，只能靠 `ulimit -t 90` 结束。

**问题解决策略：**

经助教许可，本地把 `brkfun` 置空、在 `run_qemu` 中增加“QEMU 启动后等 1s 再结束”的分支（判定逻辑、测试程序、分值完全不变）。`make grade` 从约 20 分钟降到 **36 秒**，仍为 130/130。

**关键改进点**：评测脚本的“停止机制”依赖 gdb 断点、而断点又依赖页表状态时，任何地址/位数变化都会让机制静默失效；把“等串口输出完成”作为停止条件更稳。

---

##### 最终结果

- ✅ 8 个函数全部实现，`proc.c` 428 → 867 行（+439，0 删）；
- ✅ 静态检查、注入模拟、真实工具链编译全部通过；
- ✅ 与模块一/三/四合并后 `make grade` **130/130**（本地加速后 36 秒）；
- ✅ hello 全链路输出：`kernel_execve` → hello 三行 → `all user-mode processes have quit.` → `init check memory pass.`。

---

### 功能模块：复制用户进程与其余系统调用

**负责人：** 2412243-曹珂瑜

#### 模块功能描述

**需要实现/修改的函数：**

```c
/* 模块三：kern/process/proc.c、kern/mm/vmm.c、kern/mm/pmm.c */
int  do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf);
static int copy_mm(uint32_t clone_flags, struct proc_struct *proc);
int  dup_mmap(struct mm_struct *to, struct mm_struct *from);
int  copy_range(pde_t *to, pde_t *from, uintptr_t start, uintptr_t end, bool share);

/* 模块四：kern/process/proc.c */
int do_exit(int error_code);
int do_yield(void);
int do_kill(int pid);
```

**功能说明：**

本模块负责“把父进程复制成子进程”以及“让进程结束/让出/被终止”：

- `do_fork`：分配 PCB、内核栈，按 `clone_flags` 共享或复制地址空间，复制 trapframe，接入进程树/哈希/链表，置 RUNNABLE；
- `copy_mm`：`CLONE_VM` 共享父进程 mm 并加引用；普通 fork 新建 mm + `dup_mmap` 复制；
- `dup_mmap`：按 vma 粒度复制父进程合法虚拟内存区域，逐块调 `copy_range`；
- `copy_range`：按页粒度复制页内容并建立子进程页表映射（`share` 时共享物理页并加页引用）；
- `do_exit`：释放用户地址空间、置僵尸态、唤醒父进程、托孤；
- `do_yield`：置 `need_resched`，由 `trap()` 返回用户态前调度；
- `do_kill`：置目标 `PF_EXITING`，睡眠中则唤醒。

**需要处理的主要场景：**

| 场景 | 处理要求 |
|---|---|
| 内核线程 `kernel_thread` | `current->mm == NULL`，`copy_mm` 直接 `proc->mm=NULL` |
| `CLONE_VM` 线程 | 共享父进程 mm，只 `mm_count_inc`，不复制 vma/页表 |
| 普通用户 fork | `mm_create + setup_pgdir + dup_mmap`，子进程 `pgdir = PADDR(mm->pgdir)` |
| `dup_mmap` 失败 | `unmap_range + exit_range` 回滚已复制页面与 vma，`mm_destroy` 清理半成品 |
| `copy_range` 失败 | 回滚当前区间已建立的映射，避免子进程页表残缺 |
| `do_exit` | 先切回 boot 页表再释放 mm；置 ZOMBIE、唤醒父进程、子进程托孤给 initproc |
| `do_kill` | 只置 `PF_EXITING` 并唤醒睡眠目标，不直接释放目标资源 |

**与其他模块的交互关系：**

- **与模块二**：`kernel_thread → do_fork`；`do_fork` 必须用 `set_links` 建 `cptr/optr/yptr`，这是 `do_wait(pid==0)` 的前提；`copy_thread` 的 `context.ra=forkret` 是首次运行链的前半段。
- **与模块四**：`do_exit` 释放用户 mm，`do_wait` 只回收内核栈与 PCB；两者必须对“谁释放什么”严格分工。
- **与模块一**：`sys_fork/sys_exit/sys_yield/sys_kill` 直接转 `do_fork/do_exit/do_yield/do_kill`。
- **与 P0/lab4 页表**：`copy_range` 依赖 `get_pte/page_insert/alloc_page`；`dup_mmap` 依赖 `vma_create/insert_vma_struct/unmap_range/exit_range`。

#### 最终提示词

以下是本模块实际使用的提示词（模块三与模块四合为一份，原样收录）：

````markdown
## [PROMPT]

**任务**：修改文件 lab5/kern/process/proc.c，在文件中的注释'lab5 function3 YOUR CODE update copy_mm'下方和注释'//lab5 function2 YOUR CODE'的上方的位置，更新copy_mm函数，使这个函数在原有功能的基础上可以实现决定新进程是与父进程共享地址空间还是复制地址空间的功能，在本实验的普通 fork 路径中主要体现为复制用户地址空间；在文件的注释'//lab5 function3 YOUR CODE'下方和'//lab5 function4 YOUR CODE'上方的位置，更新do_fork函数，do_fork函数需要在原有功能的基础上把子进程创建出来并接入进程树，同时准备好后续调度所需的执行上下文；在文件的注释'//lab5 function4 YOUR CODE'下方的位置实现do_exit函数、do_yield函数和do_kill函数，do_exit 函数负责处理当前进程结束时的资源回收与状态切换，它不仅要释放当前进程不再需要的用户地址空间，还要把进程标记成僵尸态，并通知父进程来完成最后的回收；do_yield 函数负责把当前进程标记为需要重新调度，让调度器尽快为它寻找新的运行机会；do_kill 函数则负责向目标进程发送退出意图，使其在合适的时机结束执行并进入退出流程。此外记得删去原有的copy_mm函数和do_fork函数。同时需要修改文件lab5/kern/mm/vmm.c，在文件的注释'lab5 function3 YOUR CODE'下方实现dup_mmap函数，该函数负责按 vma 粒度复制父进程的合法虚拟内存区域。此外还要修改lab5/kern/mm/pmm.c文件，在文件的注释'lab5 function3 YOUR CODE'下方实现copy_range函数，这个函数责按页粒度复制页面内容并建立新的页表映射。

**操作要求**：你必须在项目中修改实际文件，而不是仅展示代码。在实现代码的文件中除了需要更新的copy_mm函数和do_fork函数，禁止修改文件里有的注释、函数和头文件包含，且这些头文件已经有的接口和结构体也不允许做任何改动。

**输出要求**：按照我给的文件位置写入完整的实现代码，除了需要更新的函数，保留文件中原有的代码和测试函数，使用以下的'[RELY]'、'[GUARANTEE]'、'[SPECIFICATION]'的信息。

## [RELY]

本次可以借助的接口函数、结构体、数据结构有alloc_proc、setup_kstack、copy_thread、get_pid、set_links、hash_proc、wakeup_proc、mm_create、setup_pgdir、lock_mm/unlock_mm、find_vma、get_pte、page_insert、page2kva、pte2page、alloc_page、current、proc_list、hash_list、proc_struct、mm_struct、vma_struct、trapframe、schedule、user_mem_check、exit_mmap、put_pgdir、mm_destroy、unhash_proc、remove_links、local_intr_save/local_intr_restore、wait_state、PF_EXITING、PROC_ZOMBIE、WT_CHILD、WT_INTERRUPTED

## [GUARANTEE]

必须实现或修改的接口：
```c
int do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf)
static int copy_mm(uint32_t clone_flags, struct proc_struct *proc)
int dup_mmap(struct mm_struct *to, struct mm_struct *from)
int copy_range(pde_t *to, pde_t *from, uintptr_t start, uintptr_t end, bool share)
int do_exit(int error_code)
int do_yield(void)
int do_kill(int pid)
```
你可以根据需要添加：
- 辅助函数（建议设为static）
- 内部使用的宏定义
- 模块内部的静态变量

禁止改动文件中除了copy_mm和do_fork以外的原有函数，禁止改动文件中的的成员签名，禁止新增跨文件的新接口。

## [SPECIFICATION]

### do_fork

*Pre-Condition*:
调用者在内核态；current 指向有效的父进程控制块；tf 是来自系统调用 trapframe，保存父进程上下文；clone_flags、stack 参数由 sys_fork 传入；内核调度、进程哈希表、进程链表、内存管理模块均正常可用。
中断可以被关闭用于临界区保护。
*Post-Condition*:
成功：分配新 proc_struct，分配 PID、内核栈，复制 trapframe；按 clone_flags 决定共享 / 复制地址空间；将子进程接入进程树、哈希表、进程链表；子进程返回 0，父进程返回子进程 pid；子进程标记为 RUNNABLE 可被调度。
失败：释放所有已经分配的资源，返回负错误码，系统状态不变。
*Requirements*:
使用 alloc_proc 分配子进程 PCB，get_pid 分配 pid。
setup_kstack 为子进程分配内核栈；copy_thread 复制 trapframe，设置子进程返回值为 0。
clone_flags 判断：含 CLONE_VM 时共享 mm，否则调用 copy_mm 复制地址空间。
set_links 建立父子进程关系；hash_proc 加入进程哈希表；wakeup_proc 将子进程置为可运行。
所有对 proc_list、hash_list、进程状态修改操作放在临界区（关中断）。
支持内核线程路径（不复制用户 mm）和普通用户 fork 路径。
出错时逐级回滚：释放 pid、释放内核栈、释放 PCB，防止资源泄漏。
### copy_mm

*Pre-Condition*:
proc 是刚 alloc_proc 得到、尚未初始化 mm 的新子进程；current->mm 有效；clone_flags 来自 do_fork。
调用前已持有合适锁，mm_struct 引用计数合法。
*Post-Condition*:
成功：若 CLONE_VM，直接共享父进程 mm，增加 mm 引用计数；否则 mm_create 创建新 mm，dup_mmap 复制父进程全部 vma 区域，proc->mm 指向新 mm；返回 0。
失败：释放已创建的 mm 资源，返回负错误码，proc->mm 保持 NULL。
*Requirements*:
区分共享地址空间（线程）和复制地址空间（fork）两条分支，不能混淆。
共享分支：原子增加 mm 的 ref_count，不拷贝 vma 和页表。
复制分支：mm_create、setup_pgdir 新建页目录，调用 dup_mmap 遍历复制父进程所有 vma。
锁保护 mm_struct，操作 vma 列表时使用 lock_mm/unlock_mm。
dup_mmap 失败时，调用 mm_destroy 清理半完成的 mm。
### dup_mmap

*Pre-Condition*:
to 是新建空 mm，pgdir 已分配；from 是父进程有效 mm，vma 链表有序；已持有 from 和 to 的 mm 锁。
*Post-Condition*:
成功：遍历 from 的 vma 链表，逐个创建同范围、同权限、同标志的 vma 加入 to->vma 链表；对每个 vma 调用 copy_range 复制页映射；返回 0。
失败：释放 to 中已经创建的 vma 和已拷贝页面，保持 to 为空，返回负错误码。
*Requirements*:
保持 vma 在链表中的顺序、区间范围、权限（perm）、标志与原 vma 完全一致，不能重叠、遗漏。
对每一块 vma 的 [start,end] 调用 copy_range，share=false（fork 写时复制在这里按实验要求全拷贝页面）。
任何一处 vma 或 copy_range 失败，必须回滚已经复制的 vma 和页面。
调用 find_vma 辅助校验区间合法性，不复制非法、未映射区域。
### copy_range

*Pre-Condition*:
to 为子进程页目录，from 为父进程页目录；start < end，区间属于合法用户虚拟地址；页表管理、pmm、pte 操作接口可用。
*Post-Condition*:
成功：遍历 [start, end] 每一页；share=true 时父子共享物理页、增加页引用计数；share=false 时分配新物理页，拷贝源页内容，建立子进程页表映射，pte 权限和原页一致；返回 0。
失败：释放本区间已经分配的物理页、删除已建立的子进程页表项，返回负错误码。
*Requirements*:
使用 get_pte 读取父进程 pte，判断页面是否有效；跳过无效 pte。
share=false：alloc_page 分配新物理页，page2kva 获取内核虚拟地址，memcpy 复制页面内容；page_insert 填入子进程页表。
share=true：直接复用原物理页，增加 page 引用计数，page_insert 建立映射。
新 pte 的权限位、标志位与源 pte 保持语义一致。
页表操作过程中处理页目录 / 页表页缺失，按需分配下级页表。
逐页失败时，清理当前区间已经建立的映射，防止子进程页表残缺。
### do_exit

*Pre-Condition*:
current 为当前进程，不能是 idleproc /initproc；调用者在内核态；中断可关用于临界区。
*Post-Condition*:
成功：释放用户地址空间（exit_mmap、put_pgdir、mm_destroy）；进程状态置为 PROC_ZOMBIE；保存退出码；唤醒父进程（WT_CHILD 等待）；调用 schedule 触发调度切换，本函数不再返回；
非法进程（idle/init）：返回错误码，不退出。
*Requirements*:
禁止 idle 进程、init 进程执行退出流程。
在标记为僵尸前完成用户地址空间资源释放，内核栈、PCB 暂时保留供父进程 wait 回收。
修改进程状态、等待标志、父子关系时关中断保护临界区。
唤醒正在 WT_CHILD 等待的父进程，让 do_wait 可以回收僵尸。
资源回收顺序：先释放用户内存，再进入僵尸状态；避免父进程提前回收导致访问野指针。
状态机和 do_wait 严格匹配：只有僵尸进程允许父进程获取退出码并释放 PCB。
### do_yield

*Pre-Condition*:
current 是有效进程，内核态调用；调度器正常；中断上下文保护正确。
*Post-Condition*:
成功：标记 need_resched，调用 schedule 主动让出 CPU；返回 0；进程状态不变（仍然 RUNNABLE）。
*Requirements*:
不修改进程状态，进程依旧处于 RUNNABLE，只是主动放弃当前时间片。
设置 need_resched 标志，调用 schedule 进入调度。
不能在持有不可释放锁的位置调用；保证调度上下文安全。
系统调用返回 0 给用户程序。
### do_kill

*Pre-Condition*:
pid 是目标进程 id；current 在内核态；进程哈希表可查；临界区可关中断保护。
*Post-Condition*:
成功：找到目标 proc，置 PF_EXITING 标记；若目标正在睡眠等待，唤醒目标；目标后续在合适时机走到 do_exit；返回 0。
失败：pid 不存在 / 目标不可杀，返回负错误码。
*Requirements*:
通过 hash_proc 查找 pid 对应的进程控制块；查找、修改状态标志关中断。
设置 PF_EXITING 退出标记，不是直接释放资源，由目标进程自己在合适时机调用 do_exit。
如果目标进程处于等待阻塞状态，wakeup_proc 唤醒它，使其感知退出标记。
不能直接跨进程释放目标资源，只负责触发退出路径。
校验 pid 合法性，不能 kill idle/init。
````

#### 实现迭代过程

本模块的实现经历了 **三轮**：一次生成、一次回滚/锁/顺序复核、一次与模块二的契约对齐。

---

##### 第一轮：一次生成七个函数

按四段式 prompt 交给 AI，一次生成 `do_fork`、`copy_mm`、`dup_mmap`、`copy_range`、`do_exit`、`do_yield`、`do_kill`。prompt 的 `[SPECIFICATION]` 已把“CLONE_VM 共享 / fork 复制”“失败逐级回滚”“临界区关中断”“先释放用户内存再置僵尸”写死，首版即通过编译。

**这一轮的经验**：模块三/四的函数互相引用（`do_fork → copy_mm → dup_mmap → copy_range`），必须放在同一个 prompt 里；拆开会让 AI 丢失“谁在什么锁下调用谁”的上下文。

---

##### 第二轮：回滚、锁与顺序复核

**复核项：**

- `copy_mm` 的 `CLONE_VM` 分支只 `mm_count_inc`，不进 `dup_mmap`；普通 fork 分支才 `mm_create + setup_pgdir`；
- `dup_mmap` 失败时 `dup_mmap_cleanup` 先 `unmap_range` 再 `exit_range`，最后 `kfree(vma)` 并重置 `map_count`；
- `copy_range` 失败时只回滚 `[start, addr)` 已建立的映射，不误伤已存在的父进程页；
- `do_exit` 的顺序：`satp←boot` + `flush_tlb` → `mm_count_dec/exit_mmap/put_pgdir/mm_destroy` → 置 ZOMBIE → 唤醒父进程 → 托孤 → `schedule()`；
- `do_exit` 拒绝 `idleproc`/`initproc`；`do_kill` 不直接释放目标资源。

**关键改进点**：模块三/四的 bug 大多是“顺序/失败路径”问题，不是语法问题；prompt 里把 `Pre/Post/Condition` 和“失败回滚”写成 Requirements 后，AI 的产物在正常路径上基本不会错，复核重点放在失败路径与锁边界。

---

##### 第三轮：与模块二的契约对齐

**遇到的问题：**

- `do_fork` 若沿用 lab4 的手工 `list_add + nr_process++`，`do_wait(pid==0)` 沿 `current->cptr` 找不到任何子进程，`init_main` 会一直等到 `-E_BAD_PROC`；
- `do_exit` 若不先切回 boot 页表就 `exit_mmap`，内核会跑在即将释放的页表上；
- `do_fork` 若不设置 `proc->pgdir = PADDR(mm->pgdir)`，子进程第一次被调度时 `proc_run` 会切到错误页表。

**问题解决策略：**

按 prompt/合并约定统一为：`do_fork` 用 `set_links(proc)`；`copy_mm` 成功后设置 `proc->pgdir`；`do_exit` 先切页表再释放 mm；`do_wait` 只回收 PCB/内核栈。联调后 `[Test Process Control] PASS`、`exit`/`spin`/`forktest` 全部通过。

**关键改进点**：跨模块的“隐式契约”（进程树、页表物理地址、释放责任）必须写进 prompt 或合并检查表；否则每个模块单独看都对，合起来才炸。

---

##### 最终结果

- ✅ 7 个函数全部实现，`do_fork/copy_mm/dup_mmap/copy_range/do_exit/do_yield/do_kill` 联调通过；
- ✅ `fork`/`wait`/`exit`/`kill`/`yield` 相关测试（exit、spin、forktest、badarg、yield）全部通过；
- ✅ 与模块一/二组合后 `make grade` **130/130**。

---


### Challenge：Copy-on-Write（COW）

**负责人：** 2410621-辛梓晗（全组协作）

#### 题目与目标

lab5 的 Challenge 要求：fork 时把父进程用户空间设为只读、子进程共享父进程的用户页；任一进程写共享页时，内核通过 page fault 察觉并复制出新页，使两个进程各自拥有私有页。同时参考 dirtycow（CVE-2016-5195），在 ucore 中模拟这类错误并给出解决方案和解释，交付实现代码、测试用例和设计报告（含类似有限状态自动机的状态转换）。

#### 设计

**COW 的判定**：在 PTE 的 RSW 位（bit 8）定义 `PTE_COW = 0x100`。fork 时对可写页，父、子 PTE 都清 `PTE_W` 并置 `PTE_COW`；`do_pgfault` 只对 `PTE_COW=1` 的页做 COW 复制，`ref==1` 时清 `PTE_COW` 并恢复 `PTE_W`。代码段等真只读页不置 `PTE_COW`，写缺页仍按非法访问处理。

**COW 开关**：`dup_mmap` 用 `#ifdef COW_ENABLE` 选择 `share=1` 还是 `share=0`。普通 `make` 和 `make grade` 不定义该宏，13 个评分用例全部走 `share=0` 全量复制；`build-cowtest`（以及 `make cow`/`make cow-race`）由 Makefile 自动加 `-DCOW_ENABLE`，只有 COW 测试样例使用 COW。`TOUCH_FILES` 增加了 `kern/mm/vmm.c`，保证在两种构建之间切换时 `vmm.o` 一定重新编译，不会复用旧宏。

**fork 时（COW_ENABLE 构建）**：`copy_mm` 的普通 fork 分支 → `dup_mmap` → `copy_range(share=1)`：

- 子进程用 `(perm & ~PTE_W) | PTE_COW` 共享父页，`page_insert` 把页引用 +1；
- 父进程的 PTE 若原本有 `PTE_W`，清掉 `PTE_W`、置 `PTE_COW`，并 `tlb_invalidate`；
- 已经是 COW 的页继续共享时保留 `PTE_COW`；
- 代码段等本来只读的页不置 `PTE_COW`；
- `share=0` 的全量复制路径保留，并显式去掉 `PTE_COW`、恢复可写。

**写缺页时**：`exception_handler` 接 `CAUSE_STORE_PAGE_FAULT`，`do_pgfault`：

- 校验 vma、PTE；
- 只有 `PTE_COW=1` 的写缺页才进入 COW，真只读页返回 `-E_INVAL`；
- 关中断临界区内以 `page_ref` 为唯一判据：
  - `ref==1`：清 `PTE_COW`、恢复 `PTE_W` + 刷 TLB；
  - `ref>1`：`alloc_page` + `memcpy` + 按 vma 权限 `page_insert`（新 PTE 不带 `PTE_COW`，旧页 ref--）；
- **不改 `epc`**，`sret` 回去重试原 store。

**关键不变量**：

1. 共享页在“复制完成并安装新页”之前，始终不允许有 `PTE_W=1`；
2. `PTE_COW=1` 只出现在“可写 vma 的共享页”上；
3. 检查、复制、`page_insert` 在同一个关中断临界区内完成，中间不让出 CPU；
4. 页的释放只由 `page_ref` 归零触发；
5. 真只读页（vma 无 `VM_WRITE`）不置 `PTE_COW`，写缺页返回错误。

#### 一次 COW 的完整过程

以父进程的一个私有可写页 X（`ref=1`，PTE 为 `V|R|W|U`）为例：

1. **fork**：`copy_mm → dup_mmap → copy_range(share=1)`
   - 子 PTE：`(perm & ~PTE_W) | PTE_COW`，映射同一物理页 X，`ref` 1→2；
   - 父 PTE：`(*ptep & ~PTE_W) | PTE_COW`，刷 TLB；
   - 结果：父子都只读且带 COW，`ref=2`。
2. **读**：父子都直接读 X，不触发异常。
3. **子写 X**：触发 store page fault（`cause=0xf`、`stval=地址`）；trapframe 保存现场；`do_pgfault` 看到 `PTE_COW=1`、vma 可写。
4. **ref>1**：分配新页 Y，`memcpy(Y, X)`，`page_insert(child, Y, W=1)`：
   - 子 PTE 指向 Y，`W=1`，COW 清除，Y.ref=1；
   - X 的 PTE 被替换，X.ref 2→1，父仍映射 X。
5. **sret 重试**：回到同一条 store；这次子 PTE `W=1`，写入 Y，父的 X 不受影响。
6. **父写 X**：父 PTE 仍 `W=0, COW=1`，但 X.ref=1，走快速路径：清 COW、置 W，不复制。
7. **exit**：各自 unmap，`page_ref` 归零才 free。

一句话：**fork 只做“共享 + 标 COW + 清 W”，第一次写才复制；复制后写者拿到新页，另一方在下一次写时走快速路径恢复 W。**

#### 状态机

以下状态只适用于 `COW_ENABLE` 构建（`build-cowtest` / `make cow`）；普通构建走 `share=0`，不出现 S1。

| 状态 | 含义 | `PTE_W` | `PTE_COW` | `page_ref` |
|---|---|---|---|---|
| S0 私有可写 | 只有一个使用者 | 1 | 0 | 1 |
| S1 共享只读 | fork 后父子共享 | 0 | 1 | ≥2 |
| S2 复制中 | 已决定复制、尚未 `page_insert`（瞬时） | 0 | 1 | ≥2 |
| S3 私有可写（写者新页） | 写缺页复制出的新页 | 1 | 0 | 1 |

```
S0 --fork(share=1)--> S1（父子 PTE 清 W、置 COW，ref+1）
S1 --写缺页, ref==1--> S0（清 COW、恢复 W，不复制）
S1 --写缺页, ref>1 --> S2（alloc+memcpy）--page_insert--> S3（新 PTE 无 COW）；旧页 ref-1
S1 --fork--> S1（ref 继续加；最后一个写者才复制）
S1/S3 --exit/unmap--> ref-1；ref==0 时 free_page
```

#### 实现改动

| 文件 | 改动 |
|---|---|
| `kern/mm/mmu.h` | 定义 `PTE_COW = 0x100`（RSW bit 8） |
| `kern/mm/vmm.h` | 声明 `do_pgfault` |
| `kern/trap/trap.c` | `exception_handler` 增加 load/store page fault 分支，构造 error_code；失败时用户态 `do_exit`、内核态 panic |
| `kern/mm/vmm.c` | 实现 `cow_copy_page` 与 `do_pgfault`；`dup_mmap` 由 `COW_ENABLE` 选择 `share=1/0` |
| `kern/mm/pmm.c` | `copy_range(share=1)` 子进程 `perm` 去掉 W 再置 `PTE_COW`、父进程清 W 置 COW + 刷 TLB |
| `Makefile` | `build-cowtest` 自动加 `-DCOW_ENABLE`；`TOUCH_FILES` 增加 `kern/mm/vmm.c` |
| `user/cowtest.c` | 新增 COW 正确性测试与 dirtycow 演示 |

#### COW 的页类型

| 页类型 | 是否 COW | 原因 |
|---|---|---|
| 可写数据段、bss、用户栈 | 是 | vma 有 `VM_WRITE`，fork 时标 COW |
| 代码段、只读数据 | 只共享只读，不标 COW | vma 没有 `VM_WRITE`，写缺页按非法访问处理 |
| 内核页 | 不参与 | 不在用户 mm/vma |
| `CLONE_VM` 线程 | 不参与 | 共享整个 mm，不走 `dup_mmap` |

#### COW 实例与解读

**实例类型**

| 实例 | 构建 | COW | 预期 |
|---|---|---|---|
| `cowtest` | `-DCOW_ENABLE` | 开 | 5 组用例通过，`cowtest pass.` |
| `cow-race` | `-DCOW_ENABLE -DCOW_RACE_DEMO` | 开（演示错误） | `dirtycow reproduced...` |
| `exit` / 13 个 grade 用例 | 默认构建 | 关（`share=0`） | 正常 fork/exit，`130/130` |
| `init_main` / 内核线程 | 默认 | 不参与 | `mm=NULL` |

**cowtest 的 5 组用例**

| 用例 | 验证内容 |
|---|---|
| [1] 父子写隔离 | 子写父读旧值、父写子读旧值 |
| [2] 多页/多次写 | 4 页分别触发 COW，同页连续写只复制一次 |
| [3] 父先写 | 父写时也走 COW，子仍读旧值 |
| [4] fork 后再 fork | 孙进程写不影响子/父 |
| [5] demo 地址隔离 | 在 dirtycow 演示同一地址上验证正常构建不写穿 |

**图 1：`cow-race` 输出（COW 开 + 演示错误）**

![图 1：cow-race 输出](images/cow_race_output.png)

- `kernel_execve: pid = 2, name = "cowtest".`：`user_main` 通过 `kernel_execve` 装入 cowtest；
- `dirtycow reproduced: parent sees child value 0x2222`：只有 `COW_RACE_DEMO` 构建才会出现，说明父子共享页被写穿；
- `all user-mode processes have quit.` / `init check memory pass.`：`init_main` 的 `do_wait` 与自检；
- `lab5: all checks passed, shutting down QEMU...`：普通构建收尾，主动关机。

**图 2：`exit` 输出（COW 关，默认构建）**

![图 2：exit 输出（COW 关）](images/exit_cow_off_output.png)

- `kernel_execve: pid = 2, name = "exit".`：默认 `user_main` 执行 `exit`；
- `I am the parent...`、`I am parent, fork a child pid 3`、`I am the child.`、`waitpid 3 ok.`：`exit` 程序的 fork/wait 流程；父子打印顺序由调度决定；
- 没有 `dirtycow reproduced`，说明没有走 COW 演示路径（默认构建 `share=0`，全量复制）；
- `all user-mode processes have quit.` / `init check memory pass.`：所有用户进程退出、init 自检通过。

> 两张图的 `etext`/footprint 不同，是因为构建宏（`COW_ENABLE` / `COW_RACE_DEMO`）不同；截图只用于说明输出差异，不用于比较 kernel 大小。

#### dirtycow 错误模拟与解决方案

**Linux 的 dirtycow（CVE-2016-5195）**：`get_user_pages()` 带 `FOLL_WRITE` 时，内核会尝试“破坏 COW”以便直接写；它与 `ptep_set_wrprotect`/COW 复制路径之间存在窗口，导致写操作可以在“页仍与其他进程共享”时落到物理页上，从而改写本应只读/私有的映射。

**在 ucore 中的模拟**：单核协作调度下没有真正的并发写，所以我们在 `do_pgfault` 里用 `#ifdef COW_RACE_DEMO` 显式构造同一个本质——**在私有副本建立之前提前解除 COW 保护**：

```c
*ptep |= PTE_W;          /* 提前恢复可写：错误 */
tlb_invalidate(...);
local_intr_restore(...);
schedule();              /* 窗口：让另一个进程访问共享页 */
return 0;                /* 不复制，直接让原指令重试 */
```

原 store 重试后直接写进仍与父进程共享的物理页；父进程 `wait` 之后读同一页，看到子进程写下的 `0x2222`：

```
dirtycow reproduced: parent sees child value 0x2222
```

为让演示稳定、可复现：

- 演示错误只对固定页 `USTACKTOP - USTACKSIZE`（用户栈 vma 最底部，正常栈不会用到）生效，避免把普通栈页也写穿；
- 父进程在 `waitpid` 里睡眠，子进程写完退出后才读取，顺序不依赖调度时序；
- 复现用例与正常用例在同一个 `user/cowtest.c`，用 `-DCOW_RACE_DEMO` 切换。

**与 Linux 的对应关系**：两者都是“COW 保护已经解除，但私有副本尚未建立”的 check-then-act 窗口；Linux 的窗口藏在 `get_user_pages` 与 `ptep_set_wrprotect` 之间，我们的窗口由“提前 `PTE_W=1` + `schedule()`”显式暴露。单核、关中断的真实内核里这个窗口不存在，所以我们的“错误”是人为构造的，用于演示**如果保护顺序写反会发生什么**。

**解决方案（正确实现）**：

1. 共享页始终保持 `PTE_W=0`，直到 `page_insert` 把新页装进当前进程页表；
2. `page_ref` 检查、`alloc_page`、`memcpy`、`page_insert` 在同一个 `local_intr_save/local_intr_restore` 临界区内完成，中间不 `schedule()`、不被中断；
3. 只有 `ref==1` 才允许原地恢复 `PTE_W`（此时已没有其他共享者，不存在写穿透）；
4. 旧页引用计数由 `page_insert` 的 `page_remove_pte` 减一，最后一个使用者退出时由 `exit_mmap` 释放。

这样“检查”和“复制/安装”之间不存在任何可被插入的窗口：共享页在复制完成前始终只读，另一个进程即使同时缺页，也只能走自己的复制路径，不会写到共享页上。

**验证**：

- 正常构建：`cowtest` 的 5 组用例（父子双向写、多页、父先写、fork 后再 fork、demo 地址隔离）全部通过，`cowtest pass.`；
- `-DCOW_RACE_DEMO` 构建：稳定输出 `dirtycow reproduced: parent sees child value 0x2222`（连跑 2 次均复现）；
- 回归：`make grade` 130/130。

#### challenge2：用户程序何时被预先加载到内存？

ucore 采用 Link-in-Kernel：用户程序在编译期由 `ld -T tools/user.ld` 链接成 `obj/__user_*.out`，再由内核链接器以 `--format=binary` 嵌入内核镜像（符号 `_binary_obj___user_*_out_start/_size`）。运行时 `user_main` 通过 `KERNEL_EXECVE*` 宏拿到这段内存中的 ELF 字节流，`load_icode` 解析并装入用户地址空间。

与常用操作系统的区别：常用 OS 的 `exec` 从文件系统读取 ELF（磁盘 → 页缓存 → 地址空间），并按需调页；ucore 的用户程序在内核镜像里，`exec` 不需要文件系统，直接 `memcpy` 到用户页。原因：lab5 还没有文件系统（lab8 才做），用 Link-in-Kernel 把“程序装载”从“文件系统 + 块设备”中解耦，专注讲清 ELF 解析、地址空间建立和第一次进 U 态这条主线。

#### 局限

- 只实现 fork 的 COW；`mmap`/`mprotect`/按需调页不在本实验范围；
- 单核环境没有真实并发，dirtycow 用确定性的人为窗口模拟，不是真正的 SMP 竞态；
- 演示路径固定一页，只用于复现与解释，不参与正常功能。

---

### 分支任务：gdb 调试系统调用以及返回

**负责人：** 2410621-辛梓晗

#### 调试方法

在 `lab5_组员版/lab5` 下用 `make clean && make debug`（默认构建，`user_main` 执行 `exit`）生成带调试信息的 `bin/kernel` 与 `obj/__user_exit.out`；QEMU 由 `make debug` 以 `-s -S` 冻结在第一条指令，gdb 用 `make gdb` 通过 `target remote :1234` 连接。由于 ucore 采用 Link-in-Kernel，`bin/kernel` 的符号表里只有内核符号，必须先：

```gdb
add-symbol-file obj/__user_exit.out
```

才能对用户库/用户程序下源码断点（否则 `b user/libs/syscall.c:26` 会报 `No source file named`）。

#### 实测记录

| 阶段 | PC | 关键寄存器/状态 |
|---|---|---|
| 用户态 `syscall` 入口 | `0x8000d8` | `a0=30`（`SYS_putc`）、`a1=73`（'I'）、`sp=0x7ffffee0` |
| `ecall` 之前 | `0x800104` | `a0=30`、`a1=73`、`sp=0x7ffffe50` |
| 内核 `syscall` 入口 | `0xffffffffc0205382` | `pid=2`、`cause=8`、`epc=0x800108`、`a0=0x1e`、`a1=0x49`、`sp=0x7ffffe50`、`status=0x...6020` |
| `sret` 之前 | `0xffffffffc0200f04` | `tf->epc=0x800108`、`tf->status=0x...6020`、`sp=0x7ffffe50` |
| `sret` 之后 | `0x800108` | `sepc=0x800108`、`sstatus=0x...6022`（`SIE=1, SPIE=1, SPP=0`） |

关键结论：

- `cause=8` 对应 `CAUSE_USER_ECALL`；`status` 的 `SPP=0` 说明陷入前是 U 态、`SIE=0` 说明陷入后关中断；
- `exception_handler` 在调 `syscall()` 前执行 `tf->epc += 4`，所以内核看到的 `epc=0x800108`（`ecall` 的下一条）；
- `sret` 之后 `sepc=0x800108`、`SIE` 恢复为 1、`SPP=0`，PC 回到用户态，完整走通 U→S→U；
- 在 U 态执行 `p current->pid` 会报 `Cannot access memory`——U 态无权读内核页，反过来印证已经回到用户态。

#### 实测截图

以下截图来自 `make debug` + `make gdb` 的默认构建（`bin/kernel` 的 `syscall` 在 `0xffffffffc0205382`）。每一步都标了“这条信息代表什么”。

**图 1：加载用户符号，停在 U 态 `syscall` 入口**

![图 1：用户态 syscall 入口](images/gdb_01_user_syscall.png)

- `add-symbol-file obj/__user_exit.out`：用户程序是 Link-in-Kernel 的二进制 blob，`bin/kernel` 的符号表里没有用户库符号，必须手动加载；
- `break *0x8000d8`：用户库 `syscall()` 的入口；
- `num=30`：系统调用号放在 a0，30 是 `SYS_putc`；
- `a1=0x49`：第一个参数，73 是字符 `'I'`（`exit` 程序的第一行输出）；
- `a2=0x8009c8`：第二个参数，这里是 printf 的 `va_list` 指针；
- `sp=0x7ffffee0`：用户栈指针，还在 U 态。

**图 2：停在 `ecall` 之前**

![图 2：ecall 之前](images/gdb_02_ecall.png)

- `pc=0x800104`：`ecall` 指令的地址；`x/1i $pc` 显示 `ecall`，确认没停错；
- `sp=0x7ffffe50`：C 函数序言调整后的用户栈；
- `a0=0x1e`、`a1=0x49`：调用号和参数已经按 ABI 放好，`ecall` 本身不带参数；
- `ecall` 是固定 4 字节指令，所以下一条是 `0x800108`。

**图 3：进入内核 `syscall`（trap 之后）**

![图 3：内核 syscall 入口](images/gdb_03_kernel_syscall.png)

- `cause=8`：`CAUSE_USER_ECALL`，说明这次陷入来自 U 态的 `ecall`；
- `epc=0x800108`：硬件保存的 `sepc` 是 `0x800104`，`exception_handler` 在调 `syscall()` 前执行了 `tf->epc += 4`，所以内核看到的是下一条；
- `a0=0x1e`、`a1=0x49`、`sp=0x7ffffe50`：`SAVE_ALL` 把用户寄存器完整保存进了 trapframe，内核可以直接按 `struct trapframe` 取参数；
- `status=0x8000000000046020`：`SPP=0`（陷入前是 U 态）、`SPIE=1`、`SIE=0`（进内核先关中断）；
- `bt`：`syscall ← exception_handler ← trap_dispatch ← trap ← __alltraps`，就是 U→S 的入口链。

**图 4：`sret` 之前（准备返回 U 态）**

![图 4：sret 之前](images/gdb_04_sret.png)

- `__trapret+108`：`RESTORE_ALL` 已经恢复完通用寄存器和 `sstatus/sepc`，停在这条 `sret`；
- `tf->epc=0x800108`：`sret` 会把 `PC` 设成这个值；
- `tf->status=0x8000000000046020`：`SPP=0`，所以 `sret` 回 U 态；`SPIE=1`，所以返回后开中断；
- `disable`：先把前面的用户/内核断点关掉，避免 `sret` 之后又被它们拦住。

**图 5：`sret` 之后，回到 U 态 `0x800108`**

![图 5：sret 之后](images/gdb_05_after_sret.png)

- `pc=0x800108`：`ecall` 的下一条，说明已经从内核返回用户程序；
- `sp=0x7ffffe50`：用户栈恢复；
- `sepc=0x800108`：`sret` 用 `sepc` 作为返回地址；
- `sstatus=0x8000000000046022`：`SIE=1`（开中断）、`SPIE=1`、`SPP=0`（U 态）；
- `num=0, num@entry=30`：gdb 显示的是函数入口参数 30，但寄存器 a0 已经被 `syscall` 的返回值 0 覆盖（`putc` 返回 0），所以当前 `num` 显示 0。

> 这些地址来自“当前这份默认构建”。如果改了代码或重新构建，用 `nm bin/kernel`、`objdump -d obj/__user_exit.out` 重新确认。

#### QEMU 侧：TCG 如何处理 ecall / sret

QEMU 6.2 的 RISC-V 特权指令翻译在 `target/riscv/insn_trans/trans_privileged.c.inc`：

```c
static bool trans_ecall(DisasContext *ctx, arg_ecall *a)
{
    /* always generates U-level ECALL, fixed in do_interrupt handler */
    generate_exception(ctx, RISCV_EXCP_U_ECALL);
    return true;
}

static bool trans_sret(DisasContext *ctx, arg_sret *a)
{
    tcg_gen_movi_tl(cpu_pc, ctx->base.pc_next);
    if (has_ext(ctx, RVS)) {
        gen_helper_sret(cpu_pc, cpu_env, cpu_pc);
        tcg_gen_exit_tb(NULL, 0); /* no chaining */
        ctx->base.is_jmp = DISAS_NORETURN;
    } else {
        return false;
    }
    return true;
}
```

流程：

1. `ecall` 被翻译成 `generate_exception()`，后者生成 `gen_helper_raise_exception()`；
   helper 把 `cs->exception_index` 置为 `RISCV_EXCP_U_ECALL`，再 `cpu_loop_exit_restore()`
   退出当前翻译块，回到 QEMU 的 CPU 主循环。
2. 主循环调用 `riscv_cpu_do_interrupt()`（`target/riscv/cpu_helper.c`），按异常类型
   设置 `sepc/scause`、更新 `mstatus` 的 `SPP/SPIE/SIE`、把 `pc` 设为 `stvec`，
   切换到 S 态——这就是 gdb 里 `cause=8`、`status=0x...6020` 的来源。
3. `sret` 由 `gen_helper_sret()` 处理，并强制 `tcg_gen_exit_tb(NULL, 0)`（`no chaining`），
   因为 sret 会改变 PC 和特权级，当前 TB 不能继续链下去；helper 按 `SPP` 更新特权级、
   `SIE/SPIE/SPP`，把 `pc` 设为 `sepc`，主循环从新 PC 重新取指。
4. 这正是 **TCG（Tiny Code Generator）** 的工作方式：guest 指令先翻译成 TCG IR，
   再生成宿主代码；`ecall/sret` 这类会改变 CPU 状态/控制流的指令，落到 C helper +
   退出 TB，由主循环完成体系结构相关的状态更新。

另外用 QEMU 的 `-d in_asm -D <log>` 直接抓了 TCG 翻译日志：`0x800104: ecall` 和
`0xffffffffc0200f04: sret` 都出现在某个 TB 的最后一条，紧跟着 `IN:` 开始新 TB——
这与 `trans_ecall` 的 helper 退出、`trans_sret` 的 `tcg_gen_exit_tb(NULL, 0)` 行为一致，
也从模拟器侧印证了“ecall/sret 会结束当前翻译块”。

#### 与 lab2 双重 gdb 的联系

lab2 调地址翻译时，在“页表遍历的必经之路”下断点，观察 QEMU 如何用软件模拟硬件查页表；
这次在 `ecall/sret` 上下断点，观察 QEMU 如何模拟特权级切换。两者本质相同：都在观察
**TCG 翻译 + helper 调用 + CPU 主循环**这条“软件模拟硬件”的路径，只是一个落在内存管理，
一个落在异常/特权级。

#### 说明与踩坑

- 本机 `/usr/bin/qemu-system-riscv64` 是 stripped 的 6.2 二进制，且没有安装 dbgsym，
  因此“第二个 gdb attach 到 QEMU 进程、在 QEMU 源码里下断点”无法在本环境真正执行；
  我们改为 guest gdb 观测 + 直接阅读 QEMU 6.2 源码解释流程。
- `b user/libs/syscall.c:26` 报 `No source file named`：需要 `add-symbol-file obj/__user_exit.out`。
- `b syscall` 会命中内核的 `syscall`（同名符号），用户库的 `syscall` 要用地址或
  `break user/libs/syscall.c:15`。
- 单步 `sret` 后 gdb 显示的 PC 有歧义，改为在 `0x800108` 下断点再 `continue`，能确定回到 U 态。
- 向大模型提问并解决的点：Link-in-Kernel 与用户符号表加载、QEMU 6.2 `ecall/sret` 的关键函数、
  为什么 `sret` 后要 `exit_tb`。

## 五、测试与验证

### 5.1 测试方法

- **单程序验证**：`make build-hello "DEFS+=-DDEBUG_GRADE"` 后 QEMU 运行，检查 `kernel_execve`、hello 三行、两行收尾。
- **注入测试**：`tools/inject.py` 把 `test_lab5_process_create` 注入 `proc_init` 尾、`test_lab5_syscall/process_control` 注入 `init_main` 头。
- **全量评分**：`make grade`（13 个用户程序，每个 10 分，共 130 分）。

### 5.2 hello 输出

**普通构建（`make build-hello`，无注入、无 `DEBUG_GRADE`）：**

```
++ setup timer interrupts
kernel_execve: pid = 2, name = "hello".
Hello world!!.
I am process 2.
hello pass.
all user-mode processes have quit.
init check memory pass.

lab5: all checks passed, shutting down QEMU...
```

**grade 注入 + `DEBUG_GRADE` 构建（`make grade` 实际使用的形式）：**

```
[Test Process Create] PASS
[Test Syscall] PASS
[Test Process Control] PASS
kernel_execve: pid = 2, name = "hello".
Hello world!!.
I am process 2.
hello pass.
all user-mode processes have quit.
init check memory pass.
100 ticks
End of Test.
kernel panic at kern/trap/trap.c:26:
    EOT: kernel seems ok.
```

说明：`[Test ...] PASS` 三行由 `tools/inject.py` 在 `make grade` 时注入，普通构建没有；`100 ticks`、`End of Test.` 和 EOT panic 由 `-DDEBUG_GRADE` 的 `print_ticks()` 触发，是 grade 的停止信号。普通 `make qemu` 在 `init check memory pass.` 后打印关机提示并让 QEMU 退出。

### 5.3 `make grade` 输出

```
Total Score: 130/130
```

13 个测试全部 `check result: OK`、`check output: OK`：badsegment、divzero、softint、faultread、faultreadkernel、hello、testbss、pgdir、yield、badarg、exit、spin、forktest。

覆盖到的行为：用户态异常（缺页、除零、非法指令）、fork/wait/exit 生命周期、`kill`/`yield`、bss 清零、页表打印、多进程 fork。

### 5.4 验证边界说明

- `make grade` 是“黑盒 + 正则匹配”，只能证明输出行出现，不能证明内部状态（例如 `init check memory pass.` 只检查 `kallocated` 回基线，不检查每个页表项）；
- `divzero` 用例里的 `user panic at user/divzero.c:9: FAIL: T.T` 是**测试程序自己**的兜底 panic：RISC-V `div` 除零返回 -1（不触发异常），程序打印 `value is -1.` 后执行到自己的 `panic`；grade 只要求 `value is -1.`，这是预期行为，不是内核错误；
- `[Test Syscall]` 里的 `unknown syscall 0` 也是预期：测试故意用非法编号 0 验证分发器返回 `-E_INVAL`。

### 5.5 工具问题记录（`grade.sh` 的 90 秒）

原 `tools/grade.sh` 用 `brkfun=readline` 让 gdb 下软件断点来结束 QEMU。本环境下 QEMU 以 `-S` 启动时 `satp=0`（未开分页），`readline` 的高半区虚拟地址写不进断点；脚本的物理地址兜底 `sed "s/^c0/00/g"` 又是 32 位 ucore 的写法，64 位符号 `ffffffffc02000a6` 不匹配。结果断点不命中，每个测试都要等满 `ulimit -t 90`，13 个测试约 20 分钟。

经助教许可，本地把 `brkfun` 置空、在 `run_qemu` 中增加“QEMU 启动后等 1s 再结束”的分支（判定逻辑、测试程序、分值完全不变），`make grade` 从约 20 分钟降到 **36 秒**，仍为 130/130。改动与还原命令见 `任务指引/lab5/grade.sh_修改说明.md`。

### 5.6 COW Challenge 验证

正常用例（`make build-cowtest`，COW 开启）：

```
cowtest: checking copy-on-write...
  [1] parent/child write isolation ok.
  [2] multi-page and repeated writes ok.
  [3] parent-write isolation ok.
  [4] fork-after-fork isolation ok.
  [5] demo-address isolation ok.
cowtest pass.
init check memory pass.
```

dirtycow 复现（`make cow-race`）：

```
dirtycow reproduced: parent sees child value 0x2222
```

回归：`make grade` → `Total Score: 130/130`。

注意：`make cow` / `cow-race` 内部会先 `make clean`；手动切换 `DEFS` 时仍建议 clean。`TOUCH_FILES` 已加入 `kern/mm/vmm.c`，保证 COW/非 COW 构建之间切换时 `vmm.o` 一定重编。

为方便复现，`Makefile` 增加了两个短目标：`make cow`（clean + build-cowtest + 运行）和 `make cow-race`（clean + build-cowtest DEFS+=-DCOW_RACE_DEMO + 运行）。

普通构建和 `make grade` 关闭 COW（`share=0`）；只有 `build-cowtest` / `make cow` / `make cow-race` 通过 `-DCOW_ENABLE` 打开。用 gdb 在 `copy_range` 上验证：`build-exit` 的 `share=0`，`build-cowtest` 的 `share=1`。

---

## 六、实验总结与收获

### 对操作系统的理解

1. **特权级切换不是“函数调用”**：用户态只能通过 `ecall` 陷入，硬件保存 `sepc/scause/sstatus`，内核靠 trapframe 恢复现场；`sret` 的返回地址、特权级、中断开关全在 `sstatus` 的几位里。
2. **“第一次进用户态”必须借异常返回路径**：内核线程没有现成的用户态 trap 返回可借，只能手工构造 trapframe 再跳 `__trapret`；`kernel_execve` 的难点不在装载，而在“把执行流送进返回路径”。
3. **地址空间切换有严格时序**：释放旧 mm 前必须切回内核页表，否则内核会跑在即将释放的页表上；这是“看起来能跑、偶尔死机”的典型。
4. **进程是“资源 + 上下文 + 关系”的组合**：PCB、内核栈、trapframe、mm、父子兄弟链、状态位必须一起维护；`do_fork` 建关系、`do_exit` 断关系、`do_wait` 收尾，三者对不上就会出现僵尸/孤儿/永久睡眠。
5. **用户态与内核态的边界靠约定维持**：系统调用号、参数寄存器、返回值寄存器、错误码、用户指针校验，任何一处不一致都会让用户程序“莫名其妙地错”。

#### 1. 本实验的重要知识点与 OS 原理知识点的对应关系

| 本实验知识点 | OS 原理中的对应 | 关系与差异 |
|---|---|---|
| `ecall` + trapframe + `sret` | 系统调用/中断/异常 | 原理讲“陷入内核”，实验把寄存器保存、分发、返回地址推进落到代码 |
| `syscall()` 分发表 | 系统调用接口 | 原理讲 API/ABI，实验用函数指针数组实现编号到处理的映射 |
| `kernel_execve` 跳 `__trapret` | 进程创建/exec | 原理讲 `exec` 替换映像，实验强调“第一次进 U 态要借异常返回” |
| `load_icode` 解析 ELF | 程序装载 | 原理讲 ELF 段/页映射，实验用 `mm_map + pgdir_alloc_page` 落地 |
| `do_fork/copy_mm/dup_mmap/copy_range` | 进程复制 | 原理讲 fork 语义，实验区分 `CLONE_VM` 共享与普通 fork 复制 |
| COW：fork 共享只读、写缺页复制 | 写时复制（COW） | 原理讲 fork 的惰性复制，实验用只读 PTE + page fault 复制 + 引用计数落地 |
| `do_exit/do_wait` 状态机 | 进程生命周期 | 原理讲僵尸/孤儿，实验用 `PROC_ZOMBIE + WT_CHILD + 托孤` 实现 |
| `set_links` 进程树 | 父子/兄弟关系 | 原理讲进程树，实验用 `cptr/optr/yptr` 三指针维护 |
| 页表/`satp`/TLB | 虚拟内存 | 原理讲分页，实验把“切页表 + 刷 TLB”写成固定顺序 |

#### 2. OS 原理中很重要、但在本实验中没有对应上的知识点

- **按需调页/页面置换**：实验一次性装入全部页面，没有缺页装入与 swap（lab9）。
- **文件系统与 `exec`**：用户程序是 Link-in-Kernel，没有从磁盘加载 ELF 的路径（lab8）。
- **调度算法**：本实验只做 FIFO 轮转，没有优先级/时间片/多级反馈队列（lab6）。
- **同步互斥**：只用了开关中断的临界区，没有信号量/管程/自旋锁（lab7）。
- **SMP 与多核**：全部假设单核，未处理多核 TLB shootdown、每核运行队列。
- **真实多核 COW 竞态**：单核用 `COW_RACE_DEMO` 人为窗口模拟 dirtycow；SMP 下 TLB shootdown 与原子性未覆盖。
- **信号与进程间通信**：没有信号、管道、共享内存。
- **内存映射文件**：没有 `mmap`/`munmap`（lab9）。

### AI 协作开发的经验

1. **四段式 prompt 有效，但 `[RELY]` 必须逐字摘录**：常量、结构体、宏一旦凭记忆写错，AI 生成的代码就会“看起来对、编译不过”。
2. **禁止清单比正面要求更有效**：明确“不要补 P0、不要实现别的模块、不要跑 make、不要注入测试”，避免了跨模块越界与提交污染。
3. **跨模块契约要单列**：`do_fork` 的 `set_links`、`RESTORE_ALL` 的 `SPP` 分支、`do_execve` 的页表切换顺序，不写进 prompt 的话，AI 只按本文件写，联调才暴露。
4. **验收要可执行**：给一条 `gcc -fsyntax-only` 命令和明确的输出行，AI 能自己跑、自己修；人工复核重点放在“顺序、计数、边界”，而不是逐行读代码。
5. **AI 产出必须人工复核**：子 agent 首版即通过静态检查，但联调仍暴露了 `init_main` 内存断言与 `set_links` 契约问题；AI 能写对“函数”，不一定能写对“模块之间的时序”。
6. **可复现的错误演示比口头解释有说服力**：dirtycow 用固定页 + 确定性窗口复现，修复版用同一套 COW 测试验证隔离；报告里把“错误路径/正确路径/为什么”分开写。

---

## 附录 A：关键函数位置索引

| 功能 | 函数 | 文件 |
|---|---|---|
| 系统调用入口 | `exception_handler`、`interrupt_handler` | `kern/trap/trap.c` |
| 系统调用分发 | `syscall`、`sys_*` | `kern/syscall/syscall.c` |
| 进程创建 | `alloc_proc`、`proc_init`、`kernel_thread`、`do_fork`、`copy_thread`、`copy_mm` | `kern/process/proc.c` |
| 第一次进用户态 | `init_main`、`user_main`、`kernel_execve`、`do_execve`、`load_icode` | `kern/process/proc.c` |
| 等待回收 | `do_wait` | `kern/process/proc.c` |
| 进程退出/让出/终止 | `do_exit`、`do_yield`、`do_kill` | `kern/process/proc.c` |
| 地址空间复制 | `dup_mmap` | `kern/mm/vmm.c` |
| 页复制 | `copy_range` | `kern/mm/pmm.c` |
| 首次运行链 | `__alltraps`、`__trapret`、`forkrets`、`RESTORE_ALL` | `kern/trap/trapentry.S` |

## 附录 B：三位组员的 prompt

- 模块一（孙唯源）：`任务指引/lab5/prompt/模块一_prompt.md`（README 形式，含实现清单与验证记录）
- 模块二（辛梓晗）：`任务指引/lab5/prompt/模块二_prompt.md`（四段式完整 prompt）
- 模块三/四（曹珂瑜）：`任务指引/lab5/prompt/模块三_模块四_prompt.md`（四段式完整 prompt）
- Challenge 1（COW，辛梓晗）：`任务指引/lab5/challenge1/COW_prompt_v1.md`（四段式完整 prompt）

