# Lab5 模块一 Prompt / 实现说明

> 模块：用户态系统调用（`kern/syscall/syscall.c`、`kern/trap/trap.c`）
> 来源：`lab5_组员版/lab5/lab5_模块一_README.md`
> 说明：组员提供的是 README（实现说明 + 改动清单 + 验证记录），**未单独提供 `[PROMPT]` 正文**；以下为原文整理，供报告引用。

> **用户态系统调用功能**
> 目标工程：`lab5_new`（riscv64-ucore）
> 涉及文件：`kern/syscall/syscall.c`、`kern/trap/trap.c`
> 改动规模：**+216 行，0 行删除**

---

## 目录

1. [这个模块解决什么问题](#1-这个模块解决什么问题)
2. [改动范围一览](#2-改动范围一览)
3. [系统调用的完整调用链](#3-系统调用的完整调用链)
4. [寄存器约定](#4-寄存器约定)
5. [实现清单](#5-实现清单)
6. [四个关键设计决策](#6-四个关键设计决策)
7. [系统调用号与分发表](#7-系统调用号与分发表)
8. [错误码约定](#8-错误码约定)
9. [验证记录](#9-验证记录)
10. [已知限制与依赖](#10-已知限制与依赖)
11. [如何应用](#11-如何应用)
12. [FAQ](#12-faq)
13. [文件清单](#13-文件清单)

---

## 1. 这个模块解决什么问题

lab4 结束时，内核已经能创建、调度、切换**内核线程**，但用户程序还没有任何办法“请求内核帮忙”——它既不能打印、也不能 fork、更不能退出。

本模块补上的就是这条通道的**入口和分发层**：

```
用户程序调用 printf/fork/exit  →  ecall  →  内核识别 → 分发 → 内核语义函数 → 结果写回
```

它**不实现**具体的进程语义（比如真的去 fork、真的去回收内存），那些属于 `do_fork` / `do_exit` / `load_icode`（模块二、三、四）。本模块只负责**把请求准确无误地送到正确的处理函数，并把返回值放回用户能取到的位置**。

---

## 2. 改动范围一览

| 文件 | 原始行数 | 现在行数 | 改动内容 |
|---|---|---|---|
| `kern/syscall/syscall.c` | 24 | 151（**+127**） | 新增 `syscall()` + 9 个 `sys_*`；**在分发表前补 9 个前置声明** |
| `kern/trap/trap.c` | 152 | 241（**+89**） | 新增 `interrupt_handler()`、`instruction_length()`、`exception_handler()` |

### 两处占位标记的分工

`trap.c` 里有两个相邻的标记：

```c
//lab3 请补充你在lab3中的代码                        ← 第 98 行
//lab5 function1 YOUR CODE update exception_handler   ← 第 100 行
```

由于 `exception_handler` 不能定义两次，本实现的分工是：

| 标记 | 填入内容 |
|---|---|
| `lab3` 标记 | `interrupt_handler()`（lab3 的版本，lab5 未要求改动） |
| `lab5` 标记 | `instruction_length()` + `exception_handler()`（lab5 升级版） |

### 一处“标记之外”的改动

`syscall.c` 的分发表在第 22 行，而 `sys_exit` 等函数要写在**第 36 行之后**的标记处。C 语言要求「先声明后使用」，否则分发表里的标识符未声明，**编译直接失败**。

因此额外加了 11 行（均在标记区域之外）：

```c
#include <error.h>              /* 1 行：需要 -E_INVAL */

static int sys_exit(uint64_t arg[]);      /* 9 行前置声明 */
...
static int sys_pgdir(uint64_t arg[]);
```

**分发表本身、以及任何既有代码都没有改动。**

---

## 3. 系统调用的完整调用链

```
用户态
  printf() / fork() / exit() ...
      │  user/libs/syscall.c: syscall(num, ...)
      │    把 num 放进 a0，参数放进 a1~a5
      ▼
    ecall                          ← 触发 U→S 的异常，scause = 8 (CAUSE_USER_ECALL)
      │
══════╪═══════════════════════════ 特权级切换 ═══════════════════════════
      │
  硬件：sepc ← ecall 的地址；scause ← 8；sstatus.SPP ← 0(U)；SIE ← 0
        PC ← stvec = &__alltraps
      ▼
  __alltraps (trapentry.S)
      │  SAVE_ALL：32 个通用寄存器 + status/epc/tval/cause 压栈
      ▼
    trap(tf)                     ← 把 trapframe 指针当参数传给 C
      │  记录 current->tf = tf，处理完后按 need_resched 决定是否调度
      ▼
    trap_dispatch(tf)
      │  (intptr_t)tf->cause < 0 ? 中断 : 异常
      ▼
    exception_handler(tf)        ← 【本模块】
      │  case CAUSE_USER_ECALL:
      │      tf->epc += 4;       ← 先推进返回地址（ecall 固定 4 字节）
      │      syscall();
      ▼
    syscall()                    ← 【本模块】
      │  num = tf->gpr.a0
      │  边界检查 + NULL 检查
      │  arg[0..4] = tf->gpr.a1..a5
      │  tf->gpr.a0 = syscalls[num](arg)
      ▼
    sys_xxx(arg)                 ← 【本模块】，薄封装
      │  return do_xxx(...);     ← 模块二/三/四提供
      ▼
══════╪═══════════════════════════════════════════════════════════════════
      │
  __trapret → RESTORE_ALL（把 tf->gpr.a0 装回 a0）→ sret
      │  sret：PC ← sepc（已经是 ecall 的下一条）
      ▼
用户态继续执行，从 a0 取返回值
```

**三个要点**：

1. **`epc += 4` 是必须的**。`sret` 会把 `sepc` 装回 PC，如果不推进，返回后会重新执行同一条 `ecall`，形成无限系统调用。
2. **返回值走 `tf->gpr.a0`**。内核不能直接改用户的 `a0` 寄存器（那在栈上的 trapframe 里），必须写 trapframe，由 `RESTORE_ALL` 恢复。
3. **`sys_*` 只做参数搬运**。真正的 `do_*` 可能在内部睡眠、切换进程、甚至不返回（如 `do_exit`），这是分层的关键。

---

## 4. 寄存器约定

用户态封装（`user/libs/syscall.c`）与内核侧必须严格一致：

| 寄存器 | 用途 |
|---|---|
| `a0` | **入**：系统调用号　**出**：返回值 |
| `a1` | 参数 0 |
| `a2` | 参数 1 |
| `a3` | 参数 2 |
| `a4` | 参数 3 |
| `a5` | 参数 4 |

对应内核侧：

```c
uint64_t num = tf->gpr.a0;
arg[0] = tf->gpr.a1;
...
tf->gpr.a0 = syscalls[num](arg);
```

> 注意：`libs/unistd.h` 里还有个 `#define T_SYSCALL 0x80`，那是 x86 时代 `int 0x80` 的遗留宏，**RISC-V 版本全工程没有任何地方使用它**（已 grep 确认）。RISC-V 用的是 `ecall` 指令，没有"中断号"这个概念。

---

## 5. 实现清单

### 5.1 `exception_handler()` — `kern/trap/trap.c`

在 lab3 版本基础上增加 `CAUSE_USER_ECALL` 分支：

```c
void exception_handler(struct trapframe *tf)
{
    switch (tf->cause)
    {
    case CAUSE_USER_ECALL:
        tf->epc += 4;      /* ecall 是 32 位指令，固定 4 字节 */
        syscall();
        break;
    case CAUSE_ILLEGAL_INSTRUCTION:
        cprintf("Illegal instruction at 0x%016lx\n", tf->epc);
        tf->epc += instruction_length(tf->epc);
        break;
    case CAUSE_BREAKPOINT:
        cprintf("Breakpoint at 0x%016lx\n", tf->epc);
        tf->epc += instruction_length(tf->epc);
        break;
    default:
        print_trapframe(tf);
        break;
    }
}
```

### 5.2 `interrupt_handler()` — `kern/trap/trap.c`

lab3 的版本，本次只做了适配（lab5 没有 `SHUTDOWN_AFTER`，终止由 `print_ticks()` 里 `DEBUG_GRADE` 的 `panic` 负责）：

```c
uintptr_t cause = tf->cause & ~((uintptr_t)1 << (sizeof(uintptr_t) * 8 - 1));
switch (cause) {
case IRQ_S_TIMER:  clock_set_next_event(); ticks++;
                   if (ticks % TICK_NUM == 0) print_ticks(); break;
case IRQ_S_SOFT:   /* 打印 */ break;
case IRQ_S_EXT:    /* 打印 */ break;
default:           cprintf("Unknown interrupt: cause %lu\n", ...);
                   print_trapframe(tf); break;
}
```

### 5.3 `instruction_length()` — `kern/trap/trap.c`

lab3 遗留的辅助函数，按 RISC-V 编码规则判断指令长度（低 2 位是否为 `0b11`）。`ebreak` 在开启 C 扩展时可能被压缩成 2 字节的 `c.ebreak`，所以不能一律 `epc += 4`。

> 读的是 `epc` 处的指令字节；如果异常发生在用户态，那是用户地址。`idt_init()` 已经 `set_csr(sstatus, SSTATUS_SUM)`，内核可以读用户内存，因此安全。

### 5.4 `syscall()` — `kern/syscall/syscall.c`

```c
void syscall(void)
{
    struct trapframe *tf = current->tf;
    uint64_t arg[5];
    uint64_t num = tf->gpr.a0;

    if (num < NUM_SYSCALLS && syscalls[num] != NULL)
    {
        arg[0] = tf->gpr.a1;
        arg[1] = tf->gpr.a2;
        arg[2] = tf->gpr.a3;
        arg[3] = tf->gpr.a4;
        arg[4] = tf->gpr.a5;
        tf->gpr.a0 = syscalls[num](arg);
    }
    else
    {
        cprintf("unknown syscall %d\n", (int)num);
        tf->gpr.a0 = -E_INVAL;
    }
}
```

### 5.5 九个 `sys_*` — `kern/syscall/syscall.c`

| 函数 | 参数 | 转发到 |
|---|---|---|
| `sys_exit` | `arg[0]` = error_code | `do_exit(error_code)` |
| `sys_fork` | — （栈指针取自 `tf->gpr.sp`） | `do_fork(0, stack, tf)` |
| `sys_wait` | `arg[0]` = pid，`arg[1]` = `int *store` | `do_wait(pid, store)` |
| `sys_exec` | `arg[0]`=name，`arg[1]`=len，`arg[2]`=binary，`arg[3]`=size | `do_execve(...)` |
| `sys_yield` | — | `do_yield()` |
| `sys_kill` | `arg[0]` = pid | `do_kill(pid)` |
| `sys_getpid` | — | `return current->pid;` |
| `sys_putc` | `arg[0]` = 字符 | `cputchar(c); return 0;` |
| `sys_pgdir` | — | `return 0;`（见下方说明） |

**`sys_pgdir` 为什么不调 `print_pgdir()`**：`kern/mm/pmm.h` 里有 `void print_pgdir(void);` 的声明，但**全工程没有任何定义**（只有用户库 `user/libs/ulib.c` 里有同名函数，那是另一个符号）。直接调用会产生未定义引用，所以这里返回 0 表示成功。

---

## 6. 四个关键设计决策

### 6.1 两个 marker 的分工

见 [§2](#两处占位标记的分工)。核心原则：**同一函数不能定义两次**，所以把 `interrupt_handler` 放在 lab3 标记处、把升级后的 `exception_handler` 放在 lab5 标记处。这样两个标记都被填充，语义也对（lab5 要的就是"update exception_handler"）。

### 6.2 `epc += 4` 放在 `exception_handler`，而不是 `syscall()`

两种放法都能过测试，但归属不同：

| 放法 | 评价 |
|---|---|
| `exception_handler` 里（**本实现**） | ✅ 推进返回地址是**异常处理**的职责；且即使 `sys_exit` 把进程切走，返回地址已提前修好 |
| `syscall()` 里 | ⚠️ 能用，但把"异常返回地址管理"的职责混进了"系统调用分发" |

测试直接验证这一点：

```c
tf.epc = 0x1000;
exception_handler(&tf);
assert(tf.epc == 0x1004);
```

### 6.3 分发表必须判 **NULL**，不能只判范围

这是本模块最容易翻车的点。分发表用**指定初始化器**：

```c
static int (*syscalls[])(uint64_t arg[]) = {
    [SYS_exit]   sys_exit,    /* 下标 1 */
    ...
    [SYS_pgdir]  sys_pgdir,   /* 下标 31 */
};
```

- 数组长度由最大下标决定 → `NUM_SYSCALLS = 32`
- 但只有 **9 个槽位有值**，其余 **23 个是 NULL**

实际空槽位：

```
[0, 5, 6, 7, 8, 9, 11, 13, 14, 15, 16, 17, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29]
```

测试第二段恰好用**编号 0**：

```c
tf.gpr.a0 = 0;
exception_handler(&tf);
assert((int)tf.gpr.a0 == -E_INVAL);
```

如果只写 `if (num < NUM_SYSCALLS)`，`0 < 32` 成立 → 调 `syscalls[0]` → **NULL 函数指针** → 直接跑飞。所以必须双条件：

```c
if (num < NUM_SYSCALLS && syscalls[num] != NULL)
```

### 6.4 `sys_fork` 的用户栈指针

```c
static int sys_fork(uint64_t arg[])
{
    struct trapframe *tf = current->tf;
    uintptr_t stack = tf->gpr.sp;      /* 用户栈指针 */
    return do_fork(0, stack, tf);
}
```

这个 `stack` 一路传到 `copy_thread()`，用来让**子进程第一次返回用户态时拥有和父进程一样的用户栈**。

对比 `kernel_thread()` 传的是 `0`——那种情况下 `copy_thread` 会把 `sp` 指向内核栈上的 trapframe，因为内核线程不需要用户栈。如果 `sys_fork` 也传 0，子进程一 `sret` 到用户态就会用错误的栈指针。

---

## 7. 系统调用号与分发表

定义在 `libs/unistd.h`：

| 编号 | 名称 | 已注册 | 编号 | 名称 | 已注册 |
|---|---|---|---|---|---|
| 0 | —（保留） | ✗ | 12 | `SYS_kill` | ✅ |
| 1 | `SYS_exit` | ✅ | 17 | `SYS_gettime` | ✗ |
| 2 | `SYS_fork` | ✅ | 18 | `SYS_getpid` | ✅ |
| 3 | `SYS_wait` | ✅ | 19 | `SYS_brk` | ✗ |
| 4 | `SYS_exec` | ✅ | 20 | `SYS_mmap` | ✗ |
| 5 | `SYS_clone` | ✗ | 21 | `SYS_munmap` | ✗ |
| 10 | `SYS_yield` | ✅ | 22 | `SYS_shmem` | ✗ |
| 11 | `SYS_sleep` | ✗ | 30 | `SYS_putc` | ✅ |
| | | | 31 | `SYS_pgdir` | ✅ |

**已注册 9 个，未注册 23 个槽位。** 未注册的编号统一返回 `-E_INVAL`。

> 分发表的结构（`static int (*)(uint64_t arg[])`）是**给定的**，不能改。要新增系统调用只能填槽位，不能改函数签名。

---

## 8. 错误码约定

来自 `libs/error.h`，本模块只用到一个：

| 宏 | 值 | 用在哪 |
|---|---|---|
| `E_INVAL` | 3 | `syscall()` 遇到非法/未注册的系统调用号 |

返回约定：

- **成功**：`sys_*` 的返回值（如 `getpid` 返回 pid，`putc` 返回 0）
- **失败**：负数错误码（`-E_INVAL`）
- `sys_exit` 不返回（`do_exit` 会切换进程）

写回时注意类型：`tf->gpr.a0` 是 `uintptr_t`（64 位无符号），赋 `-E_INVAL` 会符号扩展成 `0xFFFFFFFFFFFFFFFD`；用户态用 `(int)` 强转就能正确读回 `-3`，这是测试里 `assert((int)tf.gpr.a0 == -E_INVAL)` 成立的原因。

---

## 9. 验证记录

本机没有 RISC-V 工具链（`riscv64-unknown-elf-gcc` / `qemu-system-riscv64` 均不可用），因此采用**静态检查 + 行为仿真**双层验证。

### 9.1 静态检查（22 项，全过）

| 类别 | 检查项 |
|---|---|
| 编码 | UTF-8 无 BOM；`syscall.c` 花括号 13/13、圆括号 49/49；`trap.c` 花括号 20/20、圆括号 92/92 |
| 标记 | `//lab5 function1` 保留 1 处；`//lab3 请补充` 保留 |
| 定义 | `syscall` / `interrupt_handler` / `exception_handler` 各定义 **1** 次；9 个 `sys_*` 声明 + 定义各 9 |
| 顺序 | 两个 handler 都在 `trap_dispatch()` 之前；`epc += 4` 在 `syscall()` 之前 |
| 关键逻辑 | `syscalls[num] != NULL` 存在；`-E_INVAL` 存在；读 `a1..a5`；写回 `a0`；`cause` 屏蔽 bit63；`clock_set_next_event` 存在；`ticks++` 存在 |

### 9.2 行为仿真

用 Python 复刻 `tools/test_lab5.c::test_lab5_syscall()` 的两段断言：

```
NUM_SYSCALLS = 32
空槽位: [0, 5, 6, 7, 8, 9, 11, 13, 14, 15, 16, 17, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29]

== 第一段：SYS_getpid ==
  epc == 0x1004  OK
  a0 == pid(2)  OK

== 第二段：非法编号 0 ==
  unknown syscall 0
  a0 == -E_INVAL(-3)  OK

ALL ASSERTIONS PASSED
```

### 9.3 尚未验证的部分

**`make` 目前无法通过**，原因见下一节。等前序代码补齐后才能实测 `[Test Syscall] PASS`。

---

## 10. 已知限制与依赖

### 10.1 缺少前序实验的代码

这棵 `lab5_new` 树是**全新骨架**，lab2/lab3/lab4 的内容都没带过来：

| 位置 | 缺什么 |
|---|---|
| `kern/mm/pmm.c:90` | `page_init()`（lab2） |
| `kern/mm/default_pmm.c:6` | first-fit 分配器（lab2） |
| `kern/trap/trapentry.S:70` | `RESTORE_ALL`（lab3，**lab5 还要求扩充为支持用户态双向返回**） |
| `kern/trap/trapentry.S:77` | `__alltraps` 里的 `jal trap`（lab3） |
| `kern/schedule/sched.c:26` | `schedule()`（lab4） |
| `kern/process/switch.S:3` | `switch_to()`（lab4） |
| `kern/process/proc.c:85` | `alloc_proc()`（lab4） |
| `kern/mm/pmm.c:324` | `page_insert` / `page_remove`（lab4） |

### 10.2 本模块引用了尚未定义的函数 → 链接必然失败

`syscall.c` 里的 9 个 `sys_*` 会调用下面 6 个函数，它们在 `proc.h` 有声明，但 `proc.c` 里**一个定义都没有**（已逐一核对）：

| 函数 | 归属模块 |
|---|---|
| `do_exit` | 模块四 |
| `do_fork` | 模块三 |
| `do_wait` | 模块二 |
| `do_execve` | 模块二 |
| `do_yield` | 模块四 |
| `do_kill` | 模块四 |

所以链接时会看到 6 个 `undefined reference`。**这是设计如此**——模块一是分发层，它下面的语义层属于后三个模块。

### 10.3 `RESTORE_ALL` 需要 lab5 版升级

lab5 的 exercise 明确要求：

> 原来 lab3 的 `RESTORE_ALL` 宏，它仅能用于纯内核、无用户态的系统。请在此基础上修改，扩充为支持用户态 / 内核态双向异常返回的完整版上下文恢复宏。

这一项**不属于模块一**，但模块一跑在它之上——不升级的话，用户态第一次 `sret` 就会出错。

---

## 11. 如何应用

### 方式一：直接覆盖两个文件

```powershell
$src = "C:\Users\86139\Documents\deepseek-harness\default-workspace\lab5"
$dst = "你的\lab5_new"

Copy-Item "$src\kern\syscall\syscall.c" "$dst\kern\syscall\syscall.c" -Force
Copy-Item "$src\kern\trap\trap.c"       "$dst\kern\trap\trap.c"       -Force
```

### 方式二：打补丁

```bash
# 在 lab5_new 目录下
patch -p1 < lab5_module1.patch
```

补丁内容：`+216` 行，`-0` 行（纯新增，不改任何既有代码）。

### 验证（需先补齐前序代码）

```bash
make            # 应零警告通过
make qemu       # 应看到 check_pgdir() succeeded! → ++ setup timer interrupts
make grade      # [Test Syscall] PASS 应出现在每个用例的公共检查里
```

---

## 12. FAQ

**Q：为什么不直接把 `epc` 推进放在 `syscall()` 里？**
A：能跑，但职责混乱。推进返回地址属于"异常处理"，分发属于"系统调用"。而且 `sys_exit` 会切走进程，提前修好 `epc` 更安全。

**Q：`ecall` 为什么是 4 字节，不能用 `instruction_length()` 算？**
A：`ecall` 是标准的 32 位指令，**没有压缩形式**，一定占 4 字节。用 `instruction_length()` 虽然也能得到 4，但没必要多读一次内存，而且语义上应该写死——`ecall` 的长度由 ISA 保证。

**Q：为什么 `num` 用 `uint64_t` 而不是 `int`？**
A：`tf->gpr.a0` 是 64 位无符号。用 `int` 会在负数/超大值时产生实现相关行为。用 `uint64_t` 后，`num < NUM_SYSCALLS` 对任何非法大值都直接判否，安全。

**Q：用户传进来的指针（`sys_wait` 的 store、`sys_exec` 的 name/binary）不用检查吗？**
A：按分层原则，**用户指针的合法性由 `do_*` 函数用 `user_mem_check()` 检查**，不属于分发层。比如 `badarg` 测试里 `waitpid(pid, (void *)0xC0000000)` 必须返回非 0，那是 `do_wait()` 的职责。分发层只做"搬运"，不重复校验。

**Q：`sys_pgdir` 什么都不做，`pgdir` 测试怎么过？**
A：`pgdir` 用例校验的是用户程序的输出（`I am 2, print pgdir.`）和公共启动输出，不检查页表内容。而 `print_pgdir()` 在本框架里只有声明没有定义，调用会导致链接失败，所以返回 0 是唯一安全的选择。

**Q：`T_SYSCALL 0x80` 是什么？**
A：x86 时代 `int 0x80` 的遗留宏。RISC-V 用 `ecall` 指令，没有中断号概念。全工程 grep 确认**无人使用**。

**Q：`interrupt_handler` 里 `SHUTDOWN_AFTER` 去哪了？**
A：lab3 的版本里有"累计 N 次后关机"，但 lab5 的 `trap.c` **没有 `SHUTDOWN_AFTER` 定义**。lab5 的终止由 `print_ticks()` 里 `#ifdef DEBUG_GRADE` 的 `panic("EOT: kernel seems ok.")` 负责——评测脚本定义 `DEBUG_GRADE`，靠这个 panic 进入 `kmonitor`，再由 `grade.sh` 的 `brkfun=readline` 断点停下。

---

## 13. 文件清单

### 修改的文件

| 文件 | 说明 |
|---|---|
| `kern/syscall/syscall.c` | **+127 行**：9 个前置声明、`syscall()`、9 个 `sys_*` |
| `kern/trap/trap.c` | **+89 行**：`interrupt_handler()`、`instruction_length()`、`exception_handler()` |

### 依赖但未修改的文件

| 文件 | 用到什么 |
|---|---|
| `libs/unistd.h` | `SYS_*` 系统调用号 |
| `libs/error.h` | `E_INVAL` |
| `libs/riscv.h` | `CAUSE_USER_ECALL`、`IRQ_S_*`、`SSTATUS_SUM` |
| `kern/trap/trap.h` | `struct trapframe` / `struct pushregs` |
| `kern/syscall/syscall.h` | `syscall()` 的声明 |
| `kern/process/proc.h` | `current`、`do_*` 的声明 |
| `kern/driver/clock.h` | `ticks`、`clock_set_next_event()` |
| `libs/stdio.h` | `cprintf()`、`cputchar()` |
| `tools/test_lab5.c` | 验收断言来源 |
| `tools/grade.sh` | `[Test Syscall] PASS` 等 sentinel |

### 相关但由其他模块负责的文件

| 文件 | 归属 |
|---|---|
| `kern/process/proc.c` | 模块二/三/四（`do_*` 全部在此） |
| `kern/mm/vmm.c` | 模块三（`dup_mmap`） |
| `kern/mm/pmm.c` | 模块三（`copy_range`）+ lab4 遗留（`page_insert`） |
| `kern/trap/trapentry.S` | lab3 遗留 + lab5 要求的 `RESTORE_ALL` 升级 |

---

*本文档描述的是 `lab5_new` 骨架上的模块一实现，代码位于工作区 `lab5/` 目录。*
