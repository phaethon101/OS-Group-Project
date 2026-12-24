# 操作系统实验报告

## 实验基本信息

| 项目 | 内容 |
|------|------|
| 实验名称 | Lab6：进程调度（调度器框架、Round Robin、Stride Scheduling） |
| 实验平台 | riscv64-ucore（QEMU virt，单核） |
| 小组成员 | 2412243 曹珂瑜、2411204 孙唯源、2410621 辛梓晗 |
| 完成日期 | 2026-12-24 |
| 提交人 | 2410621 辛梓晗 |

### 小组分工

**代码与功能模块：**

| 成员 | 负责内容 |
|------|----------|
| 2412243 曹珂瑜 | 功能模块一：调度器框架准备（`alloc_proc` 调度字段初始化、`interrupt_handler` 时钟节拍转发）以及任务三框架理解；撰写模块一提示词与规格 |
| 2411204 孙唯源 | 功能模块二：Round Robin 调度器；功能模块三：Stride Scheduling 调度器；`sched_init` 调度类选择与 `schedule()` 框架衔接；完成 V1–V5 提示词迭代 |
| 2410621 辛梓晗 | 复现编译与运行环境、交叉验证、整合阶段问题定位与回归测试；汇总、统稿实验报告并提交 |

**报告章节分工：**

| 成员 | 负责撰写的章节 |
|------|----------------|
| 2412243 曹珂瑜 | 4.1 功能模块一；4.1.3 任务三的六个调度框架分析问题 |
| 2411204 孙唯源 | 4.2 功能模块二；4.3 功能模块三；2、3 章的模块逻辑与提示词迭代材料 |
| 2410621 辛梓晗 | 1、2、3 章的统稿与补充；第 5 章测试验证；第 6 章总结；附录整理与最终提交 |

> 说明：本报告覆盖 Lab6 的功能模块一、二、三。第 4.1 节的规格/提示词来自曹珂瑜完成的模块一文档；第 4.2、4.3 节的提示词迭代与实现说明来自孙唯源完成的模块二/三文档；第 5 章的测试输出为小组在最终工作树上的复跑结果。

---

## 一、实验目的

1. 理解操作系统的调度管理机制，弄清“调度时机、就绪队列、进程状态、上下文切换”之间的关系。
2. 熟悉 ucore 的调度器框架：`struct sched_class`、`struct run_queue`、`sched_init()`、`wakeup_proc()`、`schedule()` 等，理解策略与机制分离的设计。
3. 实现缺省的 Round Robin（时间片轮转）调度算法，掌握时间片递减、`need_resched` 和 trap 返回路径上的延迟调度。
4. 基于同一调度器框架实现 Stride Scheduling，用斜堆维护运行队列，理解 `stride`、`pass`、优先级权重和 32 位溢出比较。
5. 把 `sched_init()` 的默认调度类从 RR 切换为 Stride，并用 `priority` 程序验证按优先级分配 CPU 时间的效果。
6. 练习用可验证的提示词驱动 AI 完成内核代码：把接口、边界、调用时机、不可修改范围和验收条件写清楚，并如实记录提示词迭代中暴露的问题与修正。

---

## 二、实验环境

**软硬件环境：**

| 项目 | 配置 |
|------|------|
| 主机系统 | Windows 11 |
| 编译/运行环境 | WSL2 Ubuntu 22.04.5 LTS |
| 交叉编译器 | `riscv64-unknown-elf-gcc` 10.2.0 |
| 模拟器 | `qemu-system-riscv64` 6.2.0 |
| 构建工具 | GNU Make 4.3 |
| 调试器 | `gdb-multiarch` 12.1 |
| 脚本环境 | Python 3（`make grade` 的测试注入） |
| 工作目录 | `lab6/` |

**AI 协作方式：**

| 成员 | 使用方式 | 说明 |
|------|----------|------|
| 曹珂瑜 | 对话式 AI 编程助手 | 用 `[PROMPT]` + `[GUARANTEE]` + `[SPECIFICATION]`（模板中的 `[RELY]` 留空）生成 `alloc_proc`、`interrupt_handler` |
| 孙唯源 | 对话式 AI 编程助手 + 多轮提示词迭代 | 用 V1–V4 迭代 RR、Stride，用 V5 补调度框架衔接 |
| 辛梓晗 | DeepSeek Harness（终端 Agent） | 环境复现、构建与回归验证、问题定位、报告统稿与提交 |

> 具体模型/版本以各成员实际会话为准；本报告记录的是提示词、代码结果和最终验证，不依赖某个特定模型版本。

---

## 三、实验整体逻辑分析

### 3.1 本章节的逻辑主线

Lab6 不是从零开始写调度器，而是在 Lab5 已经能够创建用户进程、运行用户程序的基础上，把“下一个运行谁”这个策略从写死的 FIFO 轮转中抽象出来，交给可替换的调度类。围绕的主线是：

```
Lab5：proc_struct、进程生命周期（fork/exit/wait）、用户程序
        │
        │ 模块一：为 PCB 增加调度字段初始化；
        │         时钟中断把 tick 转交给 sched_class_proc_tick(current)
        ▼
Lab6 调度框架：struct sched_class + struct run_queue + sched_init/wakeup_proc/schedule
        │
        ├── 模块二：default_sched_class —— Round Robin（时间片轮转）
        │
        └── 模块三：stride_sched_class —— Stride Scheduling（按优先级比例分配）
                    │
                    └── 在 sched_init() 中切换默认调度类
                              │
                              ▼
                    priority 用户程序验证调度效果
```

关键变化在于：Lab5 的 `schedule()` 是自己扫描 `proc_list` 找一个 RUNNABLE 进程；Lab6 的 `schedule()` 只负责通用的“把当前进程重新入队 → 调 `pick_next()` 选下一个 → 调 `dequeue()` 摘掉选中的 → `proc_run()` 切换”，而“哪一个进程被选中”由 `sched_class` 的函数指针决定。

### 3.2 功能的逐步实现

1. **先补齐 Lab2–Lab5 的平台基础**：物理内存管理、页表、中断/异常返回、`proc_struct` 和进程生命周期。这些是 Lab6 能编译、能运行用户程序的前提；本实验的最终树保留了前序实验恢复后的实现。
2. **模块一：更新分配与时钟中断**。`alloc_proc()` 在原有 PCB 初始化之后，显式初始化 `rq`、`run_link`、`time_slice`、`lab6_run_pool`、`lab6_stride`、`lab6_priority`；`interrupt_handler()` 在 `IRQ_S_TIMER` 分支中重设下一次时钟事件、递增 `ticks`、调用 `sched_class_proc_tick(current)`，把“如何消耗时间片、何时请求重调度”留给调度类。
3. **建立/使用调度框架**。`sched_init()` 选择调度类并调用其 `init()`；`wakeup_proc()` 把被唤醒的、非当前进程通过调度类入队；`schedule()` 统一完成入队/pick/dequeue/切换；trap 返回用户态前检查 `need_resched`。
4. **模块二：实现 Round Robin**。在 `default_sched.c` 中实现 `RR_init/enqueue/dequeue/pick_next/proc_tick`，定义 `default_sched_class`；用 `list.h` 的循环双向链表维护 FIFO 就绪队列，时间片耗尽时置 `need_resched`。
5. **模块三：实现 Stride 并切换**。在 `default_sched_stride.c` 中实现比较函数、五个调度接口和 `stride_sched_class`；将 `sched_init()` 的绑定改为 `&stride_sched_class`；通过 `make grade` 和 `priority` 观察 Stride 行为。

### 3.3 模块间依赖和接口契约

| 环节 | 依赖的接口/字段 | 不满足时的后果 |
|------|------------------|----------------|
| 进程分配 | `alloc_proc` 初始化 `rq=NULL`、`run_link`、`lab6_run_pool`、`time_slice`、`stride`、`priority` | 链节点/斜堆节点带脏值、时间片未定义、首次入队或堆操作破坏内存 |
| 时钟节拍 | `interrupt_handler` → `sched_class_proc_tick(current)` → `proc_tick` | `time_slice` 不递减、`need_resched` 不置位，RR/Stride 的抢占失效 |
| 进程唤醒 | `wakeup_proc` 中 `sched_class_enqueue(proc)` | 新唤醒进程不在运行队列中，调度类永远选不到它 |
| 调度主流程 | `schedule()` 中 `enqueue(current)` → `pick_next()` → `dequeue(next)` → `proc_run(next)` | `pick_next`/`dequeue` 不被调用，调度类只是“测试时能直接调用”的孤立函数 |
| 调度类选择 | `sched_init()` 绑定 `sched_class` | 跑的是 RR 还是 Stride 取决于这一指针；不切换则 `priority` 体现不出 Stride 比例 |
| 契约细节 | `pick_next` 只选不摘、`enqueue` 补时间片、类名/符号名精确匹配 | 重复出队触发 assert/破坏堆；时间片一入队就为 0；单元测试或链接失败 |

因此，三个模块不是互相独立的三个练习：模块一把进程和时钟接入调度框架，模块二、三在同一框架下提供两个可替换策略，最后通过 `sched_init` 和 `schedule` 的衔接让策略在真实用户程序中生效。

---

## 四、实验内容与实现

### 4.1 功能模块一：调度器框架准备、代码更新与理解（曹珂瑜）

本模块负责两个“接入点”：**新进程的调度字段怎样初始化**，以及**时钟中断怎样把节拍交给调度类**。此外还包括对调度类、运行队列、框架初始化流程和进程调度流程的理解（任务三）。

#### 4.1.1 `alloc_proc`：初始化调度字段

修改位置：`kern/process/proc.c` 中 `//lab6 function1-1 YOUR CODE update alloc_proc` 标记处的 `alloc_proc()`。

在原有 Lab2–Lab5 PCB 字段初始化之后，补充了：

```c
// lab6 新增调度字段初始化：进程尚未加入任何运行队列
proc->rq = NULL;
list_init(&(proc->run_link));
proc->time_slice = 0;
skew_heap_init(&(proc->lab6_run_pool));
proc->lab6_stride = 0;
proc->lab6_priority = 1;
```

设计要点：

- `proc->rq = NULL`：新 PCB 尚未归属任何运行队列，真正入队时由 `sched_class->enqueue` 设置。
- `list_init(&(proc->run_link))`：`run_link` 是 RR 运行队列的链表节点。链表节点必须回到“空链接”状态，不能靠随机内存值。
- `time_slice = 0`：新进程入队时，`RR_enqueue`/`stride_enqueue` 通过 `time_slice == 0 || time_slice > rq->max_time_slice` 补满时间片。
- `skew_heap_init(&(proc->lab6_run_pool))`：把斜堆节点的 `parent/left/right` 清零，供 Stride 的 `skew_heap_insert` 使用。
- `lab6_stride = 0`：Stride 初始虚拟 stride；`lab6_priority = 1`：默认优先级。Stride 的 `pass = BIG_STRIDE / priority`，默认不能为 0，Stride 的 `pick_next` 里也对 0 做了防御。
- 这里**不调用** `wakeup_proc`、`sched_class_enqueue` 等入队函数，也不把进程提前挂入运行队列；分配失败时返回 `NULL`。
- `alloc_proc` 实现先 `memset(proc, 0, sizeof(struct proc_struct))` 再逐项赋非零初值；这保证了 Lab5 及此前新增字段（如 `exit_code`、`wait_state`、`cptr/optr/yptr`）也有确定初值，同时保留 Lab2–Lab5 的既有初始化。

#### 4.1.2 `interrupt_handler`：时钟节拍转交调度类

修改位置：`kern/trap/trap.c` 中 `interrupt_handler()` 的 `IRQ_S_TIMER` 分支。

核心实现为：

```c
case IRQ_S_TIMER:
    clock_set_next_event();
    ticks++;
    if (current != NULL) {
        sched_class_proc_tick(current);
    }
    if (ticks % TICK_NUM == 0) {
        print_ticks();
    }
    break;
```

其余 `IRQ_S_SOFT`、`IRQ_S_EXT`、`default` 分支保持 Lab3 的行为。说明：

1. `clock_set_next_event()` 必须首先调用，否则时钟中断只触发一次，后续的 `ticks`、时间片递减和调度都无法持续。
2. `ticks++` 维护全局节拍计数；它也被 `sys_gettime()` 换算为毫秒（每个 tick 约 10ms）。
3. `if (current != NULL)` 防止在极早期/异常上下文中访问空指针；`sched_class_proc_tick(current)` 内部会判断是否为 `idleproc`。
4. 本函数**不直接修改** `current->time_slice` 或 `current->need_resched`：非 idle 进程的时间片和重调度标记由当前调度类的 `proc_tick` 负责；`idleproc` 由调度框架在 `sched_class_proc_tick` 中直接置 `need_resched = 1`。这样中断处理与具体调度算法解耦。
5. `TICK_NUM` 仍为 500，每 500 个 tick 打印一次 tick 信息，保留原调试输出。

#### 4.1.3 任务三：调度器框架理解

##### （1）`struct sched_class` 结构体分析

`struct sched_class` 是 Lab6 调度框架的核心抽象，包含：

| 成员 | 作用 | 典型调用位置 |
|------|------|--------------|
| `const char *name` | 调度类名字，仅用于识别/调试，不是函数指针 | `sched_init()` 打印 `sched class: %s`；单元测试用 `strcmp` 校验 |
| `void (*init)(struct run_queue *rq)` | 初始化当前算法私有的运行队列状态 | `sched_init()` 中调用一次 |
| `void (*enqueue)(struct run_queue *rq, struct proc_struct *proc)` | 进程入队 | `wakeup_proc()` 中通过 `sched_class_enqueue()`；`schedule()` 中当前进程仍 RUNNABLE 时重新入队 |
| `void (*dequeue)(struct run_queue *rq, struct proc_struct *proc)` | 进程出队 | `schedule()` 在 `pick_next()` 选中 `next` 后调用 `sched_class_dequeue(next)` |
| `struct proc_struct *(*pick_next)(struct run_queue *rq)` | 选出下一个可运行进程（只选不摘） | `schedule()` 中通过 `sched_class_pick_next()` |
| `void (*proc_tick)(struct run_queue *rq, struct proc_struct *proc)` | 处理一个时钟 tick | `interrupt_handler()` → `sched_class_proc_tick(current)` → 非 idle 时调用 |

`enqueue`/`dequeue` 会在关中断或持有运行队列保护的临界区内调用，因为它们在修改共享的队列/堆状态；`pick_next` 返回 `NULL` 表示队列为空，由 `schedule()` 兜底选择 `idleproc`，而不是由调度类返回 `idleproc`。

采用函数指针组织接口，而不是在 `schedule()`、`trap.c`、`wakeup_proc()` 中直接写死 RR/Stride，是因为这实现了**机制与策略分离**：

- 机制（通用的入队时机、选出后出队、`need_resched`、`proc_run()` 上下文切换）在 `sched.c` 中只实现一次；
- 策略（FIFO 还是按 stride 选、时间片怎么用）封装在各自的 `sched_class` 实现中；
- 更换算法只需实现一组函数并定义一个 `sched_class` 实例，核心流程几乎不改；
- 函数指针表使各算法可以被 `tools/test_lab6.c` 用 mock `run_queue` 单独测试；
- 结构体中保留的 `load_balance`、`get_proc` 注释也说明这种抽象为将来的 SMP/多调度类扩展预留了位置。

##### （2）运行队列结构体分析

Lab5 并没有真正的 `struct run_queue`：`kern/schedule/sched.h` 只声明了调度入口，`proc_struct` 中也没有 `rq`、`run_link`、`time_slice`、`lab6_*` 等字段；所有可运行进程靠全局 `proc_list` 维护，`schedule()` 从当前进程的链表位置开始扫描 `proc_list` 找一个 RUNNABLE 进程。也就是说，Lab5 的运行队列隐含在全局进程链表中，调度策略固定为“扫描式轮转”。

Lab6 引入独立的 `struct run_queue`：

```c
struct run_queue
{
    list_entry_t run_list;              // RR：双向循环链表头
    unsigned int proc_num;              // 当前运行队列中的进程数
    int max_time_slice;                 // 框架设置的时间片上限
    skew_heap_entry_t *lab6_run_pool;   // Stride：斜堆根指针
};
```

同时 `proc_struct` 增加 `rq`、`run_link`、`time_slice`、`lab6_run_pool`、`lab6_stride`、`lab6_priority`。这里并不是“某一个算法同时用链表和斜堆”，而是同一个 `struct run_queue` 作为统一句柄传给所有调度类，让不同的调度类可以按需使用不同字段：

- RR 需要 FIFO 队列，`run_list` 双向链表可以 O(1) 入队尾、O(1) 取队首、O(1) 出队；
- Stride 需要反复选出 `lab6_stride` 最小的进程，用 `libs/skew_heap.h` 的斜堆，取最小为 O(1)，插入/删除的摊还代价为 O(log n)，避免链表 O(n) 扫描。

把两种结构放进同一个 `run_queue`，使 `sched_init()` 和 `schedule()` 只维护一个全局 `__rq` 指针，不需要 `if (当前算法 == RR) ... else if (当前算法 == Stride) ...`；每个算法只使用自己需要的字段，额外开销只是少量指针，换来核心调度代码对具体算法完全无感知。

##### （3）调度器框架函数分析

- **`sched_init()`**：初始化 `timer_list`，把 `sched_class` 绑定到具体调度类（模块二使用 `&default_sched_class`，完成模块三后切换为 `&stride_sched_class`），让 `rq = &__rq`，设置 `rq->max_time_slice = MAX_TIME_SLICE`，调用 `sched_class->init(rq)`，并打印 `sched_class->name`。它只完成通用运行队列初始化和绑定/初始化钩子，不关心 `init` 内部是初始化链表还是斜堆；切换算法主要就是改绑定。
- **`wakeup_proc()`**：Lab5 中只负责把进程状态改为 RUNNABLE、清 `wait_state`；Lab6 额外在关中断保护下，若 `proc != current` 则调用 `sched_class_enqueue(proc)`，把被唤醒且不在 CPU 上的进程加入运行队列。`sched_class_enqueue()` 内部排除 `idleproc`，因为空闲进程永远不进入运行队列。
- **`schedule()`**：Lab5/Lab4 直接扫描 `proc_list` 找 RUNNABLE；Lab6 版关中断后：
  1. `current->need_resched = 0`；
  2. 若 `current->state == PROC_RUNNABLE`，调用 `sched_class_enqueue(current)` 把自己放回运行队列；SLEEPING/ZOMBIE 不入队；
  3. 调用 `sched_class_pick_next()` 选出 `next`；
  4. 若 `next` 非空，立即调用 `sched_class_dequeue(next)` 将其从运行队列移除；为 `NULL` 则兜底 `next = idleproc`；
  5. `next->runs++`；
  6. 若 `next != current`，调用 `proc_run(next)` 切换地址空间/上下文；`next == current` 时不做无意义的自我切换；
  7. 恢复中断。
  
  `schedule()` 本身不含任何 RR/Stride 策略判断，只依赖 `sched_class` 抽象接口。
- **`sched_class_proc_tick()`**：`interrupt_handler()` 中调用它；它判断 `proc != idleproc` 时转发 `sched_class->proc_tick(rq, proc)`，而 idleproc 由框架直接 `proc->need_resched = 1`。这样空闲循环能够进入 `schedule()`，而时间片语义不污染 idle 进程。

总结：外部模块只调用 `wakeup_proc()`、`schedule()`、`sched_class_proc_tick()` 等框架函数；框架通过 `sched_class` 指针转发到当前算法；`proc_run()` 只负责“怎么切换”，调度类负责“选谁、何时该换”。

##### （4）调度类初始化流程

内核启动顺序（`kern/init/init.c`）是：

```
memset(BSS) → cons_init() → print_kerninfo() → dtb_init()
→ pmm_init() → pic_init() → idt_init() → vmm_init()
→ sched_init() → proc_init() → clock_init() → intr_enable() → cpu_idle()
```

`sched_init()` 必须在 `proc_init()` 之前：`proc_init()` 创建 `initproc` 时会走 `kernel_thread() → do_fork() → wakeup_proc()`，而 `wakeup_proc()` 会通过 `sched_class` 和 `rq` 入队；如果调度器尚未初始化，就会访问未绑定的 `sched_class` 或未初始化的 `__rq`。

`default_sched_class` 与框架的关联方式是“编译/链接期符号 + 启动时指针绑定”：

- `default_sched.h` 用 `extern struct sched_class default_sched_class;` 声明；
- `default_sched.c` 定义该全局实例，把 `.name` 设为 `"RR_scheduler"`，五个函数指针指向 RR 实现；
- Makefile 的 `KSRCDIR` 包含整个 `kern/schedule` 目录，新增的 `.c` 会自动编译并链接；
- `sched.c` 包含 `default_sched.h`，在 `sched_init()` 中执行 `sched_class = &default_sched_class;` 时把静态指针绑定过去；模块三完成 Stride 后，这一行变为 `sched_class = &stride_sched_class;`。
- 绑定后所有 `sched_class->xxx()` 分派到对应算法；不需要运行期注册链表。当前绑定是启动时的静态选择，若要运行期动态切换，需要额外增加选择接口和运行队列迁移逻辑。

##### （5）进程调度流程

完整流程可以概括为：

1. 时钟中断到来，`kern/trap/trapentry.S` 保存当前 trapframe，进入 `trap(tf)`；
2. `trap()` 保存旧的 `current->tf`，设置 `current->tf = tf`，记录 `in_kernel`，调用 `trap_dispatch(tf)`；
3. 中断类 cause 进入 `interrupt_handler()` 的 `IRQ_S_TIMER` 分支：`clock_set_next_event()` 重设定时器，`ticks++`，`current != NULL` 时调用 `sched_class_proc_tick(current)`；
4. `sched_class_proc_tick()` 中：若 `current == idleproc` 则直接置 `idleproc->need_resched = 1`；否则调用当前调度类的 `proc_tick(rq, current)`，由 RR/Stride 递减 `time_slice` 并在耗尽时置 `need_resched = 1`；
5. `interrupt_handler()` 返回后 `trap()` 恢复 `current->tf`。若即将返回用户态（`!in_kernel`），先检查 `PF_EXITING`，再检查 `current->need_resched`；为真时调用 `schedule()`；
6. `schedule()` 关中断，清 `current->need_resched`，若 current 仍为 RUNNABLE 则调用 `sched_class_enqueue(current)` 放回队列，调用 `pick_next()` 选 `next`，非空则 `dequeue(next)`，为空则 `next = idleproc`，`next->runs++`，`next != current` 时 `proc_run(next)`；
7. `proc_run()` 更新 `current`，写 `satp` 切换页目录，刷新 TLB，`switch_to()` 保存/恢复上下文；之后新进程在对应返回路径继续运行；
8. `do_yield()` 只设置 `current->need_resched = 1`，延迟让出；`do_wait()`、`do_exit()` 等把进程改成非 RUNNABLE 后主动调用 `schedule()`；`do_fork()` 等通过 `wakeup_proc()` 将新进程入队。

`need_resched` 是“延迟调度请求”：时钟中断或 `do_yield()` 只置位，不在中断处理/内核临界区中直接切换；真正的切换在安全点（当前实现为 trap 返回用户态前）由 `schedule()` 完成，`schedule()` 开始时再清零。当前 ucore 的 trap 只在返回用户态时检查 `need_resched`，因此内核态不会被时钟中断直接抢占；内核线程主动调用 `schedule()` 或进入空闲循环后才会切换。

##### （6）调度算法切换机制

添加新算法（以 Stride 为例）需要：

1. 在 `kern/schedule/default_sched_stride.c` 中实现 `stride_init()`、`stride_enqueue()`、`stride_dequeue()`、`stride_pick_next()`、`stride_proc_tick()` 和比较函数；定义 `stride_sched_class`，`.name = "stride_scheduler"`，其余函数指针指向实现；
2. `default_sched.h` 中已有 `extern struct sched_class stride_sched_class;`；
3. `struct run_queue` 已有 `lab6_run_pool`，`proc_struct` 已有 `lab6_run_pool`、`lab6_stride`、`lab6_priority`；`libs/skew_heap.h` 已有斜堆增删接口；`alloc_proc()` 已初始化这些字段；`lab6_set_priority()` 已提供优先级设置；
4. 在 `sched.c::sched_init()` 中把 `sched_class = &default_sched_class;` 改为 `sched_class = &stride_sched_class;`；
5. 若 `schedule()` 仍保留 Lab5 的 `proc_list` 扫描版，必须按模块二/三的框架版修改，否则 `pick_next/dequeue` 不会被真正调用；
6. Makefile 的 `KSRCDIR` 已包含 `kern/schedule`，新增算法文件自动参与编译。

框架便于切换的原因是：外部只依赖 `struct sched_class` 这层抽象，`schedule()`、`wakeup_proc()`、`sched_class_proc_tick()` 与 `trap.c` 均不包含具体算法逻辑；机制（入队出队、关中断、`need_resched`、`proc_run`）与策略（按什么顺序选进程）完全分离。当前实现的局限是默认调度类在启动时静态绑定，没有运行期动态切换 API；若要运行期切换，还需要在关中断下迁移运行队列中已有的进程。

#### 4.1.4 模块一的提示词、spec 与问题记录

模块一提示词以 Prompt + Guarantee + Specification 的结构编写（原文档中的 `[RELY]` 段留空，接口与依赖信息放在了 Prompt 和 Specification 中）：

- **Prompt**：明确任务位置（`kern/trap/trap.c` 和 `kern/process/proc.c` 的标记处）、操作要求（修改实际文件、保留未要求修改的函数/头文件/结构体）、输出要求（完整实现、保留原代码和测试）；
- **Guarantee**：只实现两个函数，禁止新增跨文件接口、禁止修改未要求修改的函数/签名/头文件/注释；
- **Specification**：分别给出 Pre-Condition、Post-Condition、Requirements，逐条规定初始化的六个调度字段、`IRQ_S_TIMER` 的处理顺序、`current` 判空、不硬编码算法、保留其他中断分支等；同时在模块一文档的任务三中完成框架理解分析。

**本模块提示词/实现中发现并处理的问题：**

1. **接口名不一致**：模块一提示词的条件部分把定时器续约接口写作 `set_next_timer_event()`，而工程实际头文件 `clock.h` 中的符号是 `clock_set_next_event()`。如果直接按提示词字面写会编译失败。处理方式是以实际头文件/`trap.c` 中已有调用为准，最终代码使用 `clock_set_next_event()`；这也说明 `[RELY]` 必须从工程真实声明中摘录，不能凭概念名称填写。
2. **`alloc_proc` 的初始化遗漏风险**：`lab6_run_pool` 是斜堆节点，必须调用 `skew_heap_init()`；`run_link` 必须 `list_init()`；若只清零不调用初始化函数，或漏掉 `lab6_priority=1`，会在首次入队/比较时暴露。最终按 Specification 逐项核对六个字段，并通过后续 RR/Stride 单元测试和真实运行验证。
3. **时钟节拍不得在中断中直接写算法逻辑**：早期容易在 `IRQ_S_TIMER` 中直接写 `current->need_resched = 1` 或直接减 `time_slice`，这样会绕开调度类。最终统一改为 `sched_class_proc_tick(current)`，由调度类处理；`current` 先判空，其他中断分支保持 Lab3 原样。

---

### 4.2 功能模块二：Round Robin 调度算法（孙唯源）

#### 4.2.1 实现与接口行为

在 `kern/schedule/default_sched.c` 中实现 RR 的五个接口，并定义 `default_sched_class`（`.name = "RR_scheduler"`）。核心代码：

```c
static void
RR_init(struct run_queue *rq) {
    list_init(&(rq->run_list));
    rq->proc_num = 0;
    rq->max_time_slice = MAX_TIME_SLICE;
}

static void
RR_enqueue(struct run_queue *rq, struct proc_struct *proc) {
    assert(list_empty(&(proc->run_link)));
    list_add_before(&(rq->run_list), &(proc->run_link));
    if (proc->time_slice == 0 || proc->time_slice > rq->max_time_slice) {
        proc->time_slice = rq->max_time_slice;
    }
    proc->rq = rq;
    rq->proc_num ++;
}

static void
RR_dequeue(struct run_queue *rq, struct proc_struct *proc) {
    assert(!list_empty(&(proc->run_link)) && proc->rq == rq);
    list_del_init(&(proc->run_link));
    rq->proc_num --;
}

static struct proc_struct *
RR_pick_next(struct run_queue *rq) {
    list_entry_t *le = list_next(&(rq->run_list));
    if (le != &(rq->run_list)) {
        return le2proc(le, run_link);
    }
    return NULL;
}

static void
RR_proc_tick(struct run_queue *rq, struct proc_struct *proc) {
    if (proc->time_slice > 0) {
        proc->time_slice --;
    }
    if (proc->time_slice == 0) {
        proc->need_resched = 1;
    }
}
```

各接口细节与边界：

- **入队位置是队尾**：`list_add_before(&(rq->run_list), &(proc->run_link))` 把新节点插在链表头之前；对双向循环链表来说，链表头的“前一个”就是队尾，因此新进程排在已有进程之后。`RR_pick_next` 使用 `list_next(&(rq->run_list))` 取链表头的“下一个”，即最开始入队的队首，二者配合实现 FIFO。
- **重复入队**：`assert(list_empty(&(proc->run_link)))`。如果节点已经在队列中，直接插入会破坏链表或导致重复计数。
- **`proc->rq`**：入队时设置 `proc->rq = rq`；出队时 assert 它属于当前 `rq`，前后状态一致。`schedule()` 中的 `wakeup_proc`、当前进程重新入队等所有路径都经过同一 wrapper。
- **时间片**：入队时如果 `time_slice == 0`（刚耗尽、或被重新入队、或新进程为 0）或超过 `max_time_slice`，补到 `rq->max_time_slice`；每 tick 减 1，减到 0 置 `need_resched`。`RR_init` 必须显式把 `max_time_slice` 设为 `MAX_TIME_SLICE`，因为单元测试用 `memset` 后直接调用 `init()`，不会走框架的 `sched_init()` 路径。
- **空队列**：`list_next(&(rq->run_list)) == &(rq->run_list)` 时返回 `NULL`，由 `schedule()` 兜底 `idleproc`，不是返回 `idleproc`。
- **只选不摘**：`RR_pick_next` 不移除节点；`schedule()` 在选出 `next` 后立即调用 `RR_dequeue(next)`。若 `pick_next` 也删除，会二次出队，触发 `RR_dequeue` 的 assert 或破坏链表状态。
- **idleproc 不进队列**：`sched_class_enqueue()` 内部跳过 `idleproc`，`sched_class_proc_tick()` 对 idleproc 也走特殊分支，不进 RR 的 `proc_tick`。
- **类名**：`"RR_scheduler"` 精确匹配测试中的 `strcmp`；五个函数指针均非空。

#### 4.2.2 提示词设计与迭代（V1–V4）

RR 模块采用了多轮提示词对照（详细原文见附录 C 的 V4 完整提示词）：

| 轮次 | 提示词特点 | 暴露的问题 | 修正动作/结论 |
|------|------------|------------|---------------|
| V1 | 极简指令：“帮我把 lab6 的 Round Robin 调度器写一下，在 `default_sched.c` 里。” | AI 不知道要提供哪些符号：容易漏 `default_sched_class` 实例、`max_time_slice` 设置、`proc->rq`、`pick_next` 不摘、时间片补满规则、空队列语义和类名 | 仅说明任务不够，必须把接口、依赖和验收条件写进 prompt |
| V2 | 伪代码式地把每一步都列出来（包括 `list_add_after`、`pick_next` 中 `list_del_init`） | 把错误步骤当规格：`list_add_after` 插到队首变成 LIFO；`pick_next` 已经摘除后 `schedule()` 再 `dequeue` 造成二次出队；未设置 `proc->rq`；未设时间片 | 不再直接给“操作步骤”，改为描述队列形状、字段不变量和每个函数的输入输出行为 |
| V3 | 任务导向：“注意维护好运行队列和进程时间片，注意空队列、重复入队这些边界情况。” | 目标正确但边界不可验证：漏 `max_time_slice`、漏 assert、空队列可能返回 `idleproc`、名字/符号可能漂移，且没有划清不可修改范围 | 将“注意”拆成具体规则：断言、返回值、时间片条件、符号名、验收断言 |
| V4 | 四段式标准提示词（Prompt/RELY/GUARANTEE/SPECIFICATION） | 最终版本；明确任务、约束、依赖、接口签名、`.name`、逐函数行为、边界和测试断言 | 通过 `test_lab6_rr_scheduler()`，代码可编译运行 |

V4 的关键改进可以归纳为四点：

1. **任务导向**：目标是实现 RR 调度类并让 `test_lab6_rr_scheduler()` 的全部断言通过，而不是给 AI 一堆零散步骤。
2. **边界清晰**：只允许改 `default_sched.c` 的标记之后；禁止改 `sched.c`、`sched.h`、`proc.[ch]`、`libs/*`、`tools/*`；明确 `pick_next` 只选不摘、`init` 自己设 `max_time_slice`、空队列返回 `NULL`。
3. **要求可验证**：把验收条件直接抄成测试断言：类名、函数指针非空、`proc_num`、时间片、`pick_next` 返回的 pid、`proc_tick` 后的 `need_resched`、`dequeue` 后的 `proc_num`。
4. **保留工程语义**：说明 `list_add_before(head, ...)` 为什么是队尾、`proc->rq` 的作用、入队补时间片的时机，以及 `schedule()` 与 `dequeue` 的职责分工。

#### 4.2.3 比较 Lab5 和 Lab6 中实现不同的函数

按要求比较一个在 Lab5 与 Lab6 中均存在但实现不同的函数；这里以 `schedule()` 为主，并补充两个相关的框架衔接函数。

| 函数 | Lab5 实现 | Lab6 实现 | 为什么改 / 不改会怎样 |
|------|-----------|-----------|------------------------|
| `schedule()` | 直接遍历全局 `proc_list`，从当前进程附近寻找一个 `PROC_RUNNABLE` 的进程，调度策略固定为扫描式 FIFO | 关中断后：当前进程若仍 RUNNABLE 则 `sched_class_enqueue(current)`；调用 `sched_class_pick_next()` 选 `next`；非空则立即 `sched_class_dequeue(next)`；为空则 `idleproc`；`next->runs++`；`next != current` 时 `proc_run(next)` | **不改则**：调度类的 `pick_next()`/`dequeue()` 永远不会被真实调度路径调用，RR/Stride 只在单元测试中“看起来能过”，真实运行时仍是 Lab5 的扫描版，`priority` 的 `sched result` 会退化成平均，运行队列只进不出。改为框架版后，策略才真正由 `sched_class` 决定。 |
| `wakeup_proc()` | 把进程状态改为 RUNNABLE、清 `wait_state`，不负责把进程放进调度类队列 | 在状态从非 RUNNABLE 变为 RUNNABLE、清除 `wait_state` 的基础上，若 `proc != current`，在关中断保护下调用 `sched_class_enqueue(proc)`；`sched_class_enqueue` 跳过 `idleproc` | **不改则**：被唤醒的进程虽然状态为 RUNNABLE，但不在当前调度类的运行队列中，`pick_next()` 永远选不到它，表现为进程睡眠后不再被调度或 `do_wait` 无法正常唤醒。 |
| `interrupt_handler()`（时钟分支） | Lab5 的时钟中断主要维护 `ticks` 等节拍状态，调度相关动作停留在旧的固定实现 | `clock_set_next_event()` 后 `ticks++`；`current != NULL` 时调用 `sched_class_proc_tick(current)`；由当前调度类的 `proc_tick()` 决定是否递减时间片和设置 `need_resched` | **不改则**：RR/Stride 的 `proc_tick` 不被调用，时间片不消耗，`need_resched` 不置位，时钟驱动的抢占失效；同时硬编码算法会破坏策略/机制分离。 |

这里的核心思想是：Lab5 的调度逻辑是“过程式、写死策略”的；Lab6 把 `schedule`、`wakeup_proc`、`interrupt_handler` 都改成只与 `sched_class` 抽象交互，策略集中在调度类里。`schedule()` 是最直接体现这一变化的函数，所以作为主要比较对象。

#### 4.2.4 验证结果

- 单元测试：`make grade` 中 `test_lab6_rr_scheduler()` 通过，输出 `[Test RR Scheduler] PASS`，说明 RR 的 vtable、init/enqueue/pick_next/proc_tick/dequeue 全部满足断言。
- `make grade` 最终总分 60/60，完整输出与 `priority`/QEMU 观察见第 5 章 5.3、5.4。
- `RR_init`、`enqueue`、`dequeue`、`pick_next`、`proc_tick` 的边界处理在单元测试与代码复核中逐项对应：空队列返回 NULL、重复入队断言、时间片补满、出队计数、不提前摘除等。

#### 4.2.5 RR 的优缺点与时间片大小

**优点**：

- 实现简单：FIFO 队列 + 时间片，`list` 操作均为 O(1)；
- 公平：所有就绪进程按时间片轮流获得 CPU，不会因优先级差异而饿死；
- 响应性较好：只要时间片选择合理，交互/CPU 混合的进程都能获得运行机会；不依赖“提前知道 burst”。

**缺点**：

- 不区分进程优先级和重要性；高优先级/交互进程与 CPU 密集型进程享受同样的时间片机会；
- 时间片过小 → 上下文切换频率上升，`switch_to`、页表切换、缓存/TLB 开销占比大；
- 时间片过大 → 退化为 FIFO，短作业/交互作业等待时间长，出现 convoy effect；
- 对 I/O 密集型/频繁阻塞进程，若时间片固定且不考虑等待行为，可能不如多级反馈队列。

**本实验时间片**：`MAX_TIME_SLICE = 5` 个 tick；每个 tick 由时钟中断驱动，tick 约 10ms，因此一个时间片约 50ms。进程在时间片用尽时由 `RR_proc_tick` 设置 `need_resched`，在 trap 返回用户态前由 `schedule()` 重新选择。

#### 4.2.6 拓展思考

**若要让 RR 支持优先级**，提示词可以在 V4 基础上增加：

1. 在 `RR_enqueue` 中按 `proc->lab6_priority` 将进程插入合适位置（高优先级更靠近队首），或在 `RR_pick_next` 扫描队列选择最高优先级；
2. 说明时间片与优先级的关系：可以保持固定时间片（只影响选择顺序），也可以让高优先级获得更多时间片；
3. 保留 `.name`、五个函数名/签名、不可修改清单和验收断言；增加“相同优先级保持 FIFO、优先级改变后的行为”等规格；
4. 若希望避免低优先级饥饿，可加入 aging（提示词要写清 aging 的触发条件和修改哪个字段）。

**当前实现是否支持多核**：不支持。当前 `static struct run_queue __rq;` 是全局唯一的，调度类没有 per-CPU 状态、没有运行队列锁，也没有负载均衡/CPU affinity/IPI。若要让提示词支持多核，需要补充：

- 每 CPU 一个 `run_queue` 和获取当前 CPU id 的接口；
- 运行队列自旋锁/关中断与锁的获取顺序；
- 负载均衡（`load_balance`/进程迁移）；
- 远程 IPI 唤醒与 TLB shootdown；
- 进程的 CPU affinity、`rq` 归属维护、每个 CPU 的 idle 处理。

当前实验运行在 QEMU 单核 `virt` 上，因此单全局运行队列足以验证调度策略；多核是操作系统原理中“SMP 调度/一致性”的另一层内容。

---

### 4.3 功能模块三：Stride Scheduling 调度算法（孙唯源）

#### 4.3.1 实现与接口行为

实现文件：`kern/schedule/default_sched_stride.c`；另外在 `kern/schedule/sched.c::sched_init()` 中把默认调度类切到 `stride_sched_class`。

核心数据：

- 每个进程有 `lab6_stride`（累计虚拟 stride，初始 0）和 `lab6_priority`（优先级，默认 1，越大获得 CPU 越多）；
- 每次被选中后 `p->lab6_stride += pass`，其中 `pass = BIG_STRIDE / p->lab6_priority`；
- 每次选择当前就绪进程中 `lab6_stride` 最小者；
- `BIG_STRIDE` 取 `0x7FFFFFFF`，用 `int32_t c = p->lab6_stride - q->lab6_stride` 做有符号比较，正确处理 `uint32_t` 回绕。

比较函数与关键接口：

```c
#define BIG_STRIDE 0x7FFFFFFF

static int
proc_stride_comp_f(void *a, void *b) {
    struct proc_struct *p = le2proc(a, lab6_run_pool);
    struct proc_struct *q = le2proc(b, lab6_run_pool);
    int32_t c = p->lab6_stride - q->lab6_stride;
    if (c > 0) return 1;
    else if (c == 0) return 0;
    else return -1;
}
```

- `proc_stride_comp_f` 必须严格返回 -1/0/1：`skew_heap_merge` 用 `if (comp(a, b) == -1)` 判断哪个元素成为堆顶；若直接返回任意差值，只有差值为 -1 时才满足堆序，其他值会错乱。
- `stride_init`：`list_init(&run_list)`、`lab6_run_pool = NULL`、`proc_num = 0`、`max_time_slice = MAX_TIME_SLICE`。
- `stride_enqueue`：`skew_heap_insert(rq->lab6_run_pool, &proc->lab6_run_pool, proc_stride_comp_f)`；若 `time_slice==0` 或超过上限则补到 `max_time_slice`；`proc->rq = rq`；`proc_num++`。
- `stride_dequeue`：断言堆非空；`skew_heap_remove(...)`；`proc_num--`。
- `stride_pick_next`：若堆空返回 `NULL`；否则取堆顶 `le2proc(le, lab6_run_pool)`；`priority==0` 时按最低优先级加 `BIG_STRIDE` 防止除零，否则加 `BIG_STRIDE / priority`；返回 p，**不在 pick_next 内删除堆节点**，删除交给 `schedule()` 的 `dequeue`。
- `stride_proc_tick`：时间片 >0 则减 1，减到 0 置 `need_resched`。
- `stride_sched_class`：`.name = "stride_scheduler"`，五个函数指针齐全；`sched_init()` 中 `sched_class = &stride_sched_class;`。

#### 4.3.2 提示词如何描述 Stride，以及生成结果是否满足

Stride V4 提示词按四段式写明：

| 提示词部分 | 写明的关键约束 |
|------------|----------------|
| Prompt | 在 `default_sched_stride.c` 标记处实现 Stride 调度类；定义 `BIG_STRIDE`；在 `sched.c` 中把 `sched_init()` 的绑定改为 `stride_sched_class`；目标是 `test_lab6_stride_scheduler()` 通过，并让 `priority` 体现优先级比例 |
| Rely | 斜堆接口与 `skew_heap_merge` 使用 `comp(a,b)==-1` 判定堆顶；`proc_struct` 的 `lab6_run_pool/stride/priority`、`time_slice`；`run_queue` 字段；`default_sched.h` 的 extern；`lab6_set_priority` 的 0→1 保护；框架的调用时机 |
| Guarantee | `BIG_STRIDE` 宏、6 个静态函数签名、`stride_sched_class` 实例、`.name = "stride_scheduler"`、`sched_init` 绑定行；规定不可修改的符号/标记/头文件 |
| Specification | stride/pass 公式与“选最小 stride”；`BIG_STRIDE=0x7FFFFFFF` 与有符号差值比较；每个接口的逐条行为（init/enqueue/dequeue/pick_next/tick）；`priority==0` 防线；验收断言（1 个 mock 进程、2 个 mock 进程、最小 stride、tick、两次 dequeue 后堆空） |

生成结果对照检查：

| 规格 | 最终代码/验证 | 结论 |
|------|----------------|------|
| `BIG_STRIDE = 0x7FFFFFFF`，用 `int32_t` 差值比较 | 宏定义正确；`proc_stride_comp_f` 使用 `int32_t c = p->lab6_stride - q->lab6_stride` 并归一化为 -1/0/1 | 满足，避免无符号回绕比较错误 |
| 斜堆组织运行队列 | `stride_enqueue`/`dequeue` 使用 `skew_heap_insert/remove`；`pick_next` 用 `le2proc` 取堆顶 | 满足 |
| `pick_next` 只选不摘 | `stride_pick_next` 没有调用 remove；`schedule()` 随后调用 dequeue | 满足；没有二次删除/堆破坏 |
| 入队补时间片、设置 `proc->rq`、维护 `proc_num` | 代码逐项设置 | 满足 |
| `priority==0` 不除零 | 显式 `priority == 0` 时 `+= BIG_STRIDE`，否则 `+= BIG_STRIDE/priority` | 满足 |
| 类名和 `sched_init` 切换 | `.name="stride_scheduler"`；`sched_init` 中绑定 `&stride_sched_class` | 满足；QEMU 输出 `sched class: stride_scheduler` |
| 单元测试 | `test_lab6_stride_scheduler()` 通过 | 满足 |

#### 4.3.3 提示词迭代与 bug 记录（V1–V4 + V5）

Stride 同样经历了四轮提示词迭代：

| 轮次 | 提示词特点 | 暴露的问题 | 修正动作/结论 |
|------|------------|------------|---------------|
| V1 | 极简指令：把 Stride 调度器写到 `default_sched_stride.c` | 不知道 `BIG_STRIDE` 要自定义、比较函数返回约定、溢出处理、类名/实例、`sched_init` 切换；可能 `pick_next` 中先 remove 再返回 | 需要在 Prompt 中把算法规则和框架接口都列为规格，而不能让 AI 猜 |
| V2 | 伪代码式：`proc_stride_comp_f` 直接返回 `p->lab6_stride - q->lab6_stride`；`BIG_STRIDE = 0xFFFFFFFF`；`pick_next` 里先 `skew_heap_remove`；未设置 `proc->rq` | 比较函数不满足 -1/0/1 约定 → 堆序错；`BIG_STRIDE` 过大 → 差值无法用 `int32_t` 保证；`pick_next` 已删除后 `schedule()` 再 dequeue → 二次删除/堆破坏 | 伪代码把错误固化成“硬步骤”，必须改成行为规格：返回值、溢出模型、职责分工 |
| V3 | 任务导向：“按优先级分配 CPU、用 skew_heap、注意 stride 溢出和优先级 0，再接到框架里” | “接到框架里”未落到 `sched_init` 具体行；没说比较方向、`time_slice` 入队补满、`pick_next` 只选不摘、类名/宏名/断言；仍无法逐条验收 | 拆成四段式，把比较器返回值、`BIG_STRIDE`、`.name`、优先级 0 规则、逐方法边界全部量化 |
| V4 | 四段式标准提示词（附录 D） | 最终版本；明确 Stride 规则、斜堆接口、溢出处理、类/函数签名、`sched_init` 切换、验收断言 | 通过 `test_lab6_stride_scheduler()`；`priority` 观察到优先级比例趋势 |

**V5 补丁：框架衔接（`schedule()`）**

即使 RR/Stride 的类实现正确，如果 `schedule()` 仍使用 Lab5 版（扫描 `proc_list` 选 RUNNABLE），真实运行中仍然不会调用调度类的 `pick_next()`/`dequeue()`。其症状是：

- `make grade` 的单元测试可能仍然通过（它们直接调用两个类的函数指针）；
- 但 `priority` 程序的 `sched result` 会退化成 `1 1 1 1 1`，`sched class` 与真实调度行为不匹配，运行队列只进不出。

V5 提示词的要求是：`schedule()` 必须在关中断下，按“当前 RUNNABLE 则 enqueue → pick_next → 非空则 dequeue → 空则 idleproc → runs++ → next != current 则 proc_run”实现，并且不得再扫描 `proc_list`。最终 `sched.c` 已采用框架版 `schedule()`，这是调度类能真正生效的关键。

#### 4.3.4 Stride 比例性证明

设进程 i 的优先级为 \(p_i\)，`pass_i = BIG_STRIDE / p_i`。Stride 每次选择当前 `stride` 最小的进程，并给被选中的进程加上 `pass_i`。

考虑所有进程都就绪并持续参与调度的稳态窗口。记窗口内各进程被调度次数为 \(n_i\)。由于每次总是给最小值加 `pass`，被选中进程的 stride 会不断被推进到与其它进程接近的水平。若把窗口内各进程的 stride 从初值推进到同一“水位” \(S\)，则近似有：

\[
n_i \cdot pass_i \approx S
\]

因此：

\[
n_i \approx \frac{S}{pass_i} = \frac{S \cdot p_i}{BIG\_STRIDE} \propto p_i
\]

即经过足够多次调度后，每个进程获得的 CPU 时间（≈被调度次数 × 时间片）与优先级 \(p_i\) 成正比。优先级的数值越大，`pass` 越小，stride 增长越慢，被选中的次数越多。

需要注意：

- 上式是稳态近似；有限窗口、整数除法向下取整、初始 stride 差异、优先级在运行中被修改，都会导致实际比例偏离理论值；
- 本实验 `priority` 程序运行时间只有约 2 秒，且 `gettime_msec`/循环计数存在采样波动；观察值只能说明“趋势符合”，不要求精确到整数比。第 5 章给出的一次运行中，优先级 1~5 的累计 `acc` 约为 376000、604000、788000、992000、1168000，`sched result: 1 2 2 3 3`，与指导书示例的量级一致（示例为 `1 1 2 2 3`，会随环境波动）。

#### 4.3.5 本模块的测试与观察

- `test_lab6_stride_scheduler()` 验证：类名、五个函数指针、init 后堆空/proc_num 0、两个 mock 进程入队、pick_next 取 stride 最小的 mock_proc1 且推进其 stride、proc_tick 递减并置 need_resched、两次 dequeue 后堆空/proc_num 0。
- `priority` 观察到优先级越高累计 `acc` 越大；具体输出见 5.4。
- 代码复核覆盖了单元测试不易覆盖的边界：`BIG_STRIDE` 的取值、比较函数严格返回 -1/0/1、有符号差值处理溢出、`priority==0` 的除零保护、`pick_next` 不摘堆等。

---

## 五、测试与验证

### 5.1 测试方法

在 WSL Ubuntu 22.04 中进入 `lab6/`，使用以下步骤：

```sh
make clean
make
make grade
make build-priority
# 运行 QEMU 观察 priority
qemu-system-riscv64 -machine virt -nographic -bios default \
  -device loader,file=bin/ucore.img,addr=0x80200000 -monitor none -no-reboot
```

`make grade` 会用 `tools/inject.py` 把 `tools/test_lab6.c` 注入临时工程，在 `sched_init()` 末尾调用 `test_lab6_rr_scheduler()`、`test_lab6_stride_scheduler()`，再运行 `priority` 程序并对输出做正则检查。默认最终构建中 `sched_init()` 已绑定 `stride_sched_class`。

### 5.2 编译结果

`make clean && make` 成功，生成 `bin/kernel`、`bin/ucore.img`；没有因模块一/二/三导致的编译错误。构建中仅见到既有用户测试 `user/testbss.c` 的编译告警，不影响本次构建与本实验功能。

### 5.3 `make grade` 输出

实际运行结果（完整关键输出）：

```text
lab6 injection complete
priority:                (6.3s)
  -check result:                               -RR Scheduler:                             OK
                                               -Stride Scheduler:                         OK
OK
  -check output:                             OK
Total Score: 60/60
```

包含的检查项：

- `[Test RR Scheduler] PASS`：RR 类名、五个函数指针、init/enqueue/pick_next/proc_tick/dequeue 断言；
- `[Test Stride Scheduler] PASS`：Stride 类名、五个函数指针、堆/计数/选择/时间片/出队断言；
- `priority` 程序：能够 fork 子进程、等待子进程、`sched result` 出现优先级比例趋势、没有 `user panic at .*`；
- 启动公共输出：`default_pmm_manager`、`check_alloc_page()`、`check_pgdir()`、`check_vma_struct()`、`check_vmm()`、`++ setup timer interrupts` 等全部 OK。

### 5.4 QEMU 运行观察

**（1）默认构建（`user/main` 执行 `exit` 用例）**

```text
memory management: default_pmm_manager
check_alloc_page() succeeded!
check_pgdir() succeeded!
check_boot_pgdir() succeeded!
kmalloc_init() succeeded!
check_vma_struct() succeeded!
check_vmm() succeeded.
sched class: stride_scheduler
++ setup timer interrupts
kernel_execve: pid = 2, name = "exit".
...
exit pass.
all user-mode processes have quit.
init check memory pass.
```

可以看到默认调度类为 `stride_scheduler`，用户程序能正常退出，`init` 的内存检查通过。

**（2）`make build-priority` 后运行**

实际一次运行的末尾输出：

```text
sched class: stride_scheduler
...
set priority to 5
set priority to 4
set priority to 3
set priority to 2
set priority to 1
...
child pid 3, acc 376000, time 2010
child pid 7, acc 1168000, time 2010
child pid 6, acc 992000, time 2010
child pid 5, acc 788000, time 2020
child pid 4, acc 604000, time 2020
...
sched result: 1 2 2 3 3
all user-mode processes have quit.
init check memory pass.
```

将 `priority[i]` 从 1 到 5 的累计 `acc` 整理如下（数值来自该次运行，受 QEMU/宿主负载影响会有波动）：

| 优先级 | acc（循环计数） | 相对优先级 1 的比值 |
|--------|-----------------|---------------------|
| 1 | 376000 | 1.00 |
| 2 | 604000 | 1.61 |
| 3 | 788000 | 2.10 |
| 4 | 992000 | 2.64 |
| 5 | 1168000 | 3.11 |

公平性/权重比例为 1:2:3:4:5 时，Stride 的理想比例应随优先级逐步升高；实际结果呈单调升高趋势，`sched result` 为 `1 2 2 3 3`，与指导书示例 `1 1 2 2 3` 属同一量级。差异来自有限采样时间、整数 `BIG_STRIDE / priority` 的截断、子进程启动顺序和 QEMU 调度抖动；这符合前面对有限窗口比例性的分析。

### 5.5 测试覆盖与边界说明

- **已覆盖**：RR/Stride 类名和 vtable 完整性；`init()` 对 `proc_num`、`max_time_slice`、堆指针的初始化；入队/出队计数；RR 的队首选择与时间片递减/置位；Stride 的堆顶选择、stride 推进、两次 dequeue 后堆空；`priority` 用户程序；默认 `exit` 用户程序的启动与内存检查。
- **单元测试不易覆盖但已复核**：`proc_stride_comp_f` 对 32 位回绕的真实比较（使用 `int32_t` 差值）、`priority==0` 的防御、`pick_next` 不摘除、`sched_init` 默认绑定 Stride。`tools/test_lab6.c` 的 mock 数据（stride 0 与 100、priority 1 与 2）不足以直接制造溢出/零优先级，因此这些点需要靠代码审查和额外构造测试验证，不能只看 PASS 输出。
- **验证限制**：本实验在单核 QEMU 上运行；`sched_class` 是启动时静态绑定，没有多核 per-CPU 运行队列、没有运行期切换 API；`priority` 采样只有约 2 秒，不能把它当成严格的精度证明。

### 5.6 整合验证中的额外回归问题

为保证 `priority` 的父子进程隔离和调度观察可靠，最终验证还处理了一个不属于 Lab6 调度模块、但会影响调度测试的回归问题：

- 下载的工程中随带的 COW 实现是简化版：`dup_mmap()` 无条件走共享，`do_pgfault()` 在写缺页时只恢复 PTE 的写位而没有真正复制物理页，导致 fork 后父子仍写同一页。`priority` 中父进程的 `pids[]` 会被子进程写穿，表现为 `main: pid 0`、优先级比例异常。
- 处理：将 Lab5 已验证的 COW 实现（`PTE_COW` 标记、缺页时按 `page_ref` 判断快速恢复写或复制新页、TLB 刷新）带回 Lab6；默认构建走 `share=0` 全量复制，`COW_ENABLE` 构建才开启 COW，并引入 `user/cowtest.c` 作为回归用例。
- 回归结果：`make grade` 仍为 **60/60**；`make build-cowtest` 运行得到：

```text
kernel_execve: pid = 2, name = "cowtest".
cowtest: checking copy-on-write...
cowtest pass.
init check memory pass.
```

该修复不改变 Lab6 三个调度器模块的接口与逻辑，只保证 `priority` 等 fork 测试能正确观察调度结果。

---

## 六、实验总结与收获

### 6.1 对调度框架的整体理解

本实验最核心的收获是理解了“调度器框架”与“调度算法”的分层：

- **机制**：进程如何入队/出队、何时检查 `need_resched`、如何在 trap 返回或主动阻塞时调用 `schedule()`、如何通过 `proc_run()` 切换地址空间与上下文；
- **策略**：从就绪队列中选哪个进程（FIFO/RR/Stride）、时间片如何消耗、何时请求重调度，全部由 `sched_class` 的五个函数指针表达。

一旦分层正确，`schedule()` 就不再需要知道当前是 RR 还是 Stride：它只负责“入队当前 → pick_next → dequeue 下一个 → 切换”。这使得添加 Stride、以及将来添加其他算法都只需实现一个调度类。与此同时，模块一的两个“接入点”也体现了同样的原则：`alloc_proc` 只初始化、不入队；时钟中断只转交节拍、不直接写算法。

### 6.2 本实验重要知识点与 OS 原理的对应关系

| 本实验知识点 | OS 原理中的对应知识点 | 含义、关系与差异 |
|--------------|------------------------|------------------|
| `struct sched_class` 函数指针表、`sched_init()` 绑定 | 调度器框架、策略与机制分离（Linux `sched_class`） | 原理强调调度策略可替换；实验用 C 函数指针表实现“虚函数”，`sched.c` 只依赖抽象接口。差异：实验只有 RR/Stride 两个类，没有优先级类/调度域/调度组 |
| `need_resched` + trap 返回用户态时 `schedule()` | 抢占点、延迟调度 | 原理：时钟中断触发抢占；实验：中断只置 `need_resched`，真正切换在安全点进行，内核态不直接抢占。差异：无内核抢占、无高精度定时器 |
| `time_slice`、`MAX_TIME_SLICE`、`proc_tick` | 时间片轮转（RR） | 原理：时间片平衡响应时间与上下文切换开销；实验用固定 5 ticks、单级轮转。差异：没有动态时间片/多级队列，时间单位是定时器 tick |
| `struct run_queue`、`list.h` 双向链表 | 就绪队列 | 原理：就绪队列可用 FIFO/优先队列实现；实验用 `run_list` 存 RR 队列，用 `lab6_run_pool` 存 Stride 斜堆，统一放在同一个 `run_queue`。差异：单核单个 `__rq`，无多核负载均衡 |
| Stride 的 `stride`、`pass`、`BIG_STRIDE` | 比例公平调度、虚拟运行时间（CFS `vruntime`） | 原理：按权重比例分配 CPU，权重越大虚拟时间增长越慢；实验用 `pass=BIG_STRIDE/priority` 和最小 stride 选择。差异：实现比 CFS 简化，未实现 CFS 的 `min_vruntime`/红黑树/负载权重组 |
| 斜堆、`skew_heap_insert/remove` | 优先队列/堆 | 原理：选最小/最大元素用优先队列；实验用斜堆支持取最小 stride、插入删除 O(log n)。差异：比较函数必须遵守 `-1/0/1` 约定，堆内节点嵌在 PCB 中 |
| `uint32_t` stride 的有符号差值比较 | 整数回绕/溢出处理 | 原理：虚拟时间/计数器会回绕，直接无符号比较可能出错；实验取 `BIG_STRIDE=2^31-1` 并计算 `int32_t` 差值。差异：这是实验人为选择的边界，真实内核需更复杂的时钟/计数器回绕处理 |
| `alloc_proc` 中的调度字段、`proc_struct` | PCB（进程控制块） | 原理：PCB 保存进程标识、状态、上下文和调度信息；实验增加 `rq/run_link/time_slice/lab6_run_pool/stride/priority`，要求分配时完备初始化但不提前入队。差异：没有线程组/调度实体等层次 |
| `idleproc` 兜底、`schedule()` 无可运行进程时切换 idle | 空闲进程/空闲循环 | 原理：CPU 空闲时运行 idle 循环；实验 `idleproc` 永不进入运行队列，`pick_next()==NULL` 时由 `schedule()` 选它，`sched_class_proc_tick` 对 idle 直接置 `need_resched`。差异：实验用单 idle、无真正的低功耗 HLT |
| `priority` 测试、`lab6_setpriority` | 优先级/用户接口、权限与公平性 | 原理：用户可通过接口设置优先级，但真实 OS 需权限控制、资源隔离；实验为了观察比例直接允许用户设置。差异：无 cgroup、nice 权限、优先级继承 |

### 6.3 OS 原理中重要但本实验没有对应上的知识点

1. **多核/SMP 调度**：每 CPU 运行队列、负载均衡、进程迁移、CPU affinity、IPI、TLB shootdown、远程唤醒与核间同步。本实验只有单核单全局队列。
2. **实时调度**：EDF、速率单调（RM）、截止期保证、可调度性分析；本实验只关注普通 RR 与比例公平。
3. **更复杂的公平调度**：Linux CFS/EEVDF、`vruntime`、红黑树、组调度/CPU 带宽控制、cgroup、权重继承；Stride 只体现其中“按权重比例分配”的思想。
4. **优先级反转与调度相关同步**：互斥量、信号量、优先级继承/优先级天花板、自旋锁与关中断的边界；本实验没有多线程共享同步对象和调度交互。
5. **阻塞/唤醒与 I/O 密集行为的精细建模**：休眠进程的等待队列、超时唤醒、I/O 完成唤醒、时间片与阻塞时间折算；本实验没有真正的 sleep/定时器和设备 I/O 调度模型。
6. **内核抢占、高精度定时器/无滴答内核、节能调度**：本实验的抢占只发生在用户态返回点，定时器为周期 tick，没有 tickless、CPU 频率调节、温度/NUMA 等考虑。
7. **调度统计与可观测性**：真实 OS 会统计运行时间、等待时间、上下文切换次数、负载等并提供 procfs/sysfs 接口；本实验仅依靠单元测试和 `priority` 打印。
8. **安全与权限**：用户设置优先级/调整调度策略需要权限控制、资源限制和审计；本实验没有权限模型。

### 6.4 AI 协作与提示词工程经验

1. **四段式提示词有效，但 `[RELY]` 要来自真实工程**：结构体字段、函数名、宏、调用时机必须逐字摘录。模块一的 `set_next_timer_event()` 与工程实际 `clock_set_next_event()` 的命名差异说明：凭概念名写提示词会生成编译不过的代码。
2. **“行为规格”优于“操作步骤”**：RR/Stride 的 V2 伪代码式提示词会把错误步骤固化（如 `list_add_after` 变 LIFO、`pick_next` 里删除导致二次 dequeue、比较函数返回任意差值、`BIG_STRIDE=0xFFFFFFFF`）；V4 改成每个函数的输入输出、边界和验收断言后，AI 才能生成可验证的实现。
3. **把边界和不变量写清楚**：空队列返回 `NULL` 而不是 `idleproc`；重复入队用 assert；`pick_next` 只选不摘；入队时补时间片；`max_time_slice` 需要在 `init` 中设置以兼容单元测试；`priority==0` 要防除零；`stride` 比较要有符号差值。这些并不是“风格问题”，都会在真实运行或测试中导致错误。
4. **同时写清“不可修改范围”**：明确不能改 `sched.h`、`sched.c`、`proc.[ch]`、`libs/*`、`tools/*`，避免 AI 通过改测试或改框架来“修复”问题；也避免污染其他模块。
5. **框架衔接是隐藏的模块契约**：调度类实现正确并不代表真实系统会使用它；`schedule()`、`wakeup_proc()`、`interrupt_handler()` 的调用点必须一起改。V5 的 `schedule()` 修正说明：单元测试直接调用函数指针可能通过，但真实运行仍可能走旧路径。
6. **最终结果必须人工复核并回归**：查看函数指针是否全部接上、类名和符号是否匹配、堆/链表状态是否一致；运行 `make grade`、`priority`，并注意 COW/fork 隔离等跨模块问题对调度测试的影响。报告中的结论应来自实际输出或明确的代码证据，不能只引用提示词里的“应该”。

### 6.5 总结

本次实验在 Lab5 的进程管理基础上，完成了 Lab6 的三个功能模块：

- 在 `alloc_proc()` 中完成调度字段初始化，在 `interrupt_handler()` 中把时钟节拍转交调度类；
- 在统一 `sched_class` 框架下实现 RR 调度器，掌握时间片、`need_resched`、入队/出队分工和空队列/重复入队等边界；
- 实现 Stride 调度器，使用斜堆、`stride/pass`、`BIG_STRIDE` 和有符号溢出比较，并通过 `sched_init()` 切换默认调度器；
- 最终 `make grade` 达到 **60/60**，默认运行输出 `sched class: stride_scheduler`，`priority` 的累计 CPU 计数随优先级单调升高，`sched result: 1 2 2 3 3`，与理论趋势一致。

同时，通过提示词迭代体会了“让 AI 写内核代码”的关键：不是给步骤，而是给任务目标、依赖事实、接口契约、不可变边界和可执行验收；并通过最终的构建、单元测试和真实 QEMU 运行验证来闭环。

---

## 附录 A：关键函数位置索引

| 功能 | 函数/符号 | 文件 |
|------|-----------|------|
| 调度字段初始化 | `alloc_proc()` 中的 `rq/run_link/time_slice/lab6_*` | `kern/process/proc.c` |
| 时钟中断处理 | `interrupt_handler()` | `kern/trap/trap.c` |
| 调度类接口、运行队列、常量 | `struct sched_class`、`struct run_queue`、`MAX_TIME_SLICE` | `kern/schedule/sched.h` |
| 调度框架初始化/唤醒/切换 | `sched_init()`、`wakeup_proc()`、`schedule()`、`sched_class_proc_tick()`、`sched_class_enqueue()` 等 | `kern/schedule/sched.c` |
| RR 调度器 | `RR_init`、`RR_enqueue`、`RR_dequeue`、`RR_pick_next`、`RR_proc_tick`、`default_sched_class` | `kern/schedule/default_sched.c` |
| Stride 调度器 | `proc_stride_comp_f`、`stride_init`、`stride_enqueue`、`stride_dequeue`、`stride_pick_next`、`stride_proc_tick`、`stride_sched_class` | `kern/schedule/default_sched_stride.c` |
| 调度类声明 | `default_sched_class`、`stride_sched_class` 的 `extern` | `kern/schedule/default_sched.h` |
| 优先级测试程序 | `main()`、`lab6_setpriority()` 调用 | `user/priority.c` |
| 单元测试/注入 | `test_lab6_rr_scheduler()`、`test_lab6_stride_scheduler()`、`inject.py`、`grade.sh` | `tools/test_lab6.c`、`tools/inject.py`、`tools/grade.sh` |
| 前序平台依赖（已回填） | 物理内存/页表/中断/进程生命周期等 | `kern/mm/*`、`kern/trap/*`、`kern/process/*`、`kern/syscall/*` |

## 附录 B：功能模块一完整提示词（曹珂瑜）

> 原文来自模块一最终提示词。说明：原文的接口条件中出现 `set_next_timer_event()` 的名称；工程实际实现使用 `clock_set_next_event()`，正文 4.1.2/4.1.4 已按实际符号说明。附录保留原文，便于对照提示词与实现。

````text
Prompt
[PROMPT]
**任务**：修改文件 kern/trap/trap.c，在文件中的注释'lab6 function1-2 YOUR CODE update interrupt_handler'下方的位置，更新interrupt_handler函数，其中的IRQ_S_TIMER 分支需要重新设置下一次时钟事件、更新时钟计数，并通过 sched_class_proc_tick(current) 将时钟节拍交给当前调度类处理，使 RR 或 Stride 能够更新进程时间片和 need_resched。同时还需要在kern/process/proc.c文件的注释'lab6 function1-1 YOUR CODE update alloc_proc'下方的位置，更新alloc_proc函数中，使其可以初始化调度器使用的 rq、run_link、time_slice、lab6_run_pool、lab6_stride 和 lab6_priority 字段，使新建进程进入调度框架前具有确定的初始状态。

**操作要求**：你必须在项目中修改实际文件，而不是仅展示代码。文件里有的注释、未要求修改函数和头文件包含不允许做任何改动，且这些头文件已经有的接口和结构体也不允许做任何改动。

**输出要求**：按照我给的文件位置写入完整的实现代码，保留文件中原有的代码和测试函数，使用以下的'[RELY]'、'[GUARANTEE]'、'[SPECIFICATION]'的信息。

[RELY]

[GUARANTEE]
必须实现或修改的接口：
```c
static struct proc_struct *alloc_proc(void); 
void interrupt_handler(struct trapframe *tf); 
```

你可以根据需要添加：
- 辅助函数（建议设为static）
- 内部使用的宏定义
- 模块内部的静态变量

禁止改动未要求修改函数，禁止改动文件内的的成员签名、头文件、注释，禁止新增跨文件的新接口。

[SPECIFICATION]
## static struct proc_struct *alloc_proc(void);
**Pre-Condition**:
内核堆内存分配接口 kmalloc 功能正常可用，可以分配内核内存；
struct proc_struct 结构体完整定义，包含 lab2‑lab5 的原有 PCB 字段，以及 lab6 新增调度字段：rq、run_link、time_slice、lab6_run_pool、lab6_stride、lab6_priority；
工具函数 list_init()、skew_heap_init() 已实现，可用于链表、斜堆节点初始化；
没有持有该待分配 PCB，调用前不存在本次要创建的进程控制块。
**Post-Condition**:
内存分配成功：返回有效 struct proc_struct *；lab2‑lab5 原有 PCB 字段已经完成原有初始化；lab6 新增全部调度字段完成显式初始化；
proc->rq = NULL
run_link 链表节点完成 list_init()
lab6_run_pool 斜堆节点完成 skew_heap_init()
time_slice、lab6_stride、lab6_priority 设置合法初始值
内存分配失败：返回 NULL，无新 PCB 对象产生；
返回的 PCB没有加入任何运行队列，未执行任何入队操作。
**Requirements**:
不得删除、修改 lab2‑lab5 已有的 PCB 初始化代码，只追加 lab6 调度字段初始化逻辑；
run_link、lab6_run_pool 必须调用对应初始化函数，禁止保留内存脏随机值；
rq 必须置为NULL，新建进程尚未归属任何运行队列；
禁止调用wakeup_proc、调度类enqueue等入队函数，不能将进程加入调度队列；
lab6 新增的全部调度字段必须显式初始化，杜绝未初始化野值；
分配失败直接返回NULL，不能返回半初始化的 PCB。
## void interrupt_handler(struct trapframe *tf);
**Pre-Condition**:
参数 tf 是合法有效的中断栈帧指针；
lab3 原有全部中断处理逻辑完整可用，各个中断 case 分支已经实现；
调度框架接口 sched_class_proc_tick(struct proc_struct *proc) 可用；
全局变量 current（当前运行进程）、ticks（时钟节拍计数）定义有效；
定时器接口 set_next_timer_event() 可用，中断常量 IRQ_S_TIMER 已定义。
**Post-Condition**:
除IRQ_S_TIMER时钟中断以外，其余所有中断分支行为和 lab3 完全一致；
进入IRQ_S_TIMER分支：
全局节拍计数器 ticks 自增 1；
调用set_next_timer_event()配置下一次时钟中断，保证定时器周期性触发；
如果current != NULL，执行 sched_class_proc_tick(current)，把时钟节拍交给当前调度类；
如果current == NULL，跳过调度 tick 调用；
函数内部不直接修改进程的time_slice、need_resched，时间片与重调度标记由调度类内部处理。
**Requirements**:
完整保留 lab3 全部原有中断分支，不删除、不改写其他中断处理逻辑；
禁止在该函数内部硬编码 RR/Stride 调度算法的具体实现；
访问current前必须判空，只有current != NULL才调用sched_class_proc_tick()，防止空指针；
必须调用set_next_timer_event()，保证时钟中断能够持续产生；
仅在IRQ_S_TIMER分支指定标记位置追加 lab6 新增代码，其余代码保持原样。
````

## 附录 C：功能模块二完整提示词（孙唯源，RR V4）

> 这是模块二最终使用的四段式提示词，包含任务说明、依赖说明、接口清单和行为规格/验收条件。

````text
# 任务：实现 riscv64-ucore lab6 的 Round-Robin（RR）调度器

## 【Prompt｜任务说明】

### 任务详情
在 riscv64-ucore 的 lab6 工程中，补全 kern/schedule/default_sched.c 中
“//lab6 function2 YOUR CODE”标记处的内容，实现 Round-Robin（时间片轮转）调度类：
- RR_init / RR_enqueue / RR_dequeue / RR_pick_next / RR_proc_tick 五个接口；
- struct sched_class default_sched_class 实例（.name = "RR_scheduler"，五个函数指针全部接上）。

目标是使 tools/test_lab6.c 中的 test_lab6_rr_scheduler() 全部断言通过，
并让系统在 default_sched_class 被 sched_init() 选中时能按时间片轮转调度进程。

### 操作约束
- 只允许修改 kern/schedule/default_sched.c，且只在“//lab6 function2 YOUR CODE”这一行之后新增内容。
- 必须原样保留该标记行（不要删、不要改字）。
- 不得修改 kern/schedule/sched.c、sched.h、kern/process/proc.[ch]、libs/*、tools/*。
- 五个接口必须是 static 函数；函数名、参数列表必须与【Guarantee】完全一致。
- 代码风格：4 空格缩进、K&R 花括号风格。
- 本模块不改 sched_init() 里调度类的选择（保持 default_sched_class）；调度类切换到 Stride 在另一个模块做。

### 输出验证要求
- 给出完整的 kern/schedule/default_sched.c 内容（可直接编译）。
- 逐条列出五个函数分别满足【Specification】里的哪些行为条。
- 逐条确认 test_lab6_rr_scheduler() 的每个断言都成立（见【Specification】的“验收”）。
- 单独说明空队列、重复入队、时间片为 0 三种边界分别怎么处理。

## 【Rely｜依赖说明】

- kern/schedule/sched.h：
  - #define MAX_TIME_SLICE 5
  - struct sched_class { const char *name; void (*init)(struct run_queue *);
      void (*enqueue)(struct run_queue *, struct proc_struct *);
      void (*dequeue)(struct run_queue *, struct proc_struct *);
      struct proc_struct *(*pick_next)(struct run_queue *);
      void (*proc_tick)(struct run_queue *, struct proc_struct *); };
  - struct run_queue { list_entry_t run_list; unsigned int proc_num;
      int max_time_slice; skew_heap_entry_t *lab6_run_pool; };
- kern/process/proc.h：
  - struct proc_struct 含 int time_slice; volatile bool need_resched;
    struct run_queue *rq; list_entry_t run_link; enum proc_state state;
  - #define le2proc(le, member) to_struct((le), struct proc_struct, member)
- kern/schedule/default_sched.h：extern struct sched_class default_sched_class;
- libs/list.h：list_init / list_add_before(listelm, elm)（插到 listelm 之前）
  / list_del_init / list_next / list_empty（用 macros，都是 static inline）。
- libs/assert.h：assert(...)。
- 框架调用时机（kern/schedule/sched.c）：
  - sched_init()：sched_class = &default_sched_class; rq = &__rq;
    rq->max_time_slice = MAX_TIME_SLICE; sched_class->init(rq);
    cprintf("sched class: %s\n", sched_class->name);
  - wakeup_proc(proc)：proc 变为 RUNNABLE 且 proc != current 时 sched_class_enqueue(proc)
    （sched_class_enqueue 内部会跳过 idleproc）；
  - schedule()：current->state == PROC_RUNNABLE 时 enqueue(current)；
    next = pick_next()；next != NULL 时紧接 dequeue(next)；next == NULL 时用 idleproc；
  - sched_class_proc_tick(current)：时钟中断里转调 sched_class->proc_tick(rq, current)。
- tools/test_lab6.c::test_lab6_rr_scheduler()（由 tools/inject.py 注入到 sched_init() 尾部）。

## 【Guarantee｜接口清单】

static void RR_init(struct run_queue *rq);
static void RR_enqueue(struct run_queue *rq, struct proc_struct *proc);
static void RR_dequeue(struct run_queue *rq, struct proc_struct *proc);
static struct proc_struct *RR_pick_next(struct run_queue *rq);
static void RR_proc_tick(struct run_queue *rq, struct proc_struct *proc);

struct sched_class default_sched_class = {
    .name = "RR_scheduler",
    .init = RR_init,
    .enqueue = RR_enqueue,
    .dequeue = RR_dequeue,
    .pick_next = RR_pick_next,
    .proc_tick = RR_proc_tick,
};

不可修改：标记行、上述符号名、.name 字符串（必须精确等于 "RR_scheduler"，注意大小写）。

## 【Specification｜行为规格】

### 数据结构
- 就绪队列用 rq->run_list 这条双向链表组织；rq->proc_num 记录队列中的进程数。
- 入队位置：队尾（list_add_before(&rq->run_list, &proc->run_link)）。
- 取进程：队首（list_next(&rq->run_list)）。

### RR_init(struct run_queue *rq)
1. list_init(&(rq->run_list));
2. rq->proc_num = 0;
3. rq->max_time_slice = MAX_TIME_SLICE;   /* 必须设，见下方说明 */

### RR_enqueue(struct run_queue *rq, struct proc_struct *proc)
1. assert(list_empty(&(proc->run_link)));   /* 重复入队是 bug */
2. list_add_before(&(rq->run_list), &(proc->run_link));   /* 入队尾 */
3. if (proc->time_slice == 0 || proc->time_slice > rq->max_time_slice)
       proc->time_slice = rq->max_time_slice;
4. proc->rq = rq;
5. rq->proc_num ++;

### RR_dequeue(struct run_queue *rq, struct proc_struct *proc)
1. assert(!list_empty(&(proc->run_link)) && proc->rq == rq);
2. list_del_init(&(proc->run_link));
3. rq->proc_num --;

### RR_pick_next(struct run_queue *rq)
1. list_entry_t *le = list_next(&(rq->run_list));
2. 若 le != &(rq->run_list)，返回 le2proc(le, run_link)；否则返回 NULL；
3. 不得在 pick_next 里出队——出队由 schedule() 之后调 dequeue() 完成；
4. 队列为空时返回 NULL（不要返回 idleproc，idleproc 由 schedule() 兜底）。

### RR_proc_tick(struct run_queue *rq, struct proc_struct *proc)
1. if (proc->time_slice > 0) proc->time_slice --;
2. if (proc->time_slice == 0) proc->need_resched = 1;

### 为什么 RR_init 必须自己设置 max_time_slice
test_lab6_rr_scheduler() 里先 memset(&test_rq, 0, sizeof(test_rq)) 再直接调用
default_sched_class.init(&test_rq)，随后断言 test_rq.max_time_slice == MAX_TIME_SLICE。
框架的 sched_init() 虽然会提前设置，但单元测试不走那条路径，因此 init 必须自己设。

### 验收（会被真实运行）
出现 “[Test RR Scheduler] PASS” 说明下列断言全部成立：
- default_sched_class.name != NULL 且 strcmp(name, "RR_scheduler") == 0；
- init / enqueue / dequeue / pick_next / proc_tick 五个指针都非 NULL；
- memset 后调 init：proc_num == 0 且 max_time_slice == MAX_TIME_SLICE；
- 入队一个 time_slice == 0 的 mock 进程后：proc_num == 1 且 time_slice == MAX_TIME_SLICE；
- pick_next 返回该进程（pid == 100）；
- 该进程 time_slice = 1、need_resched = 0 时调用 proc_tick：time_slice == 0 且 need_resched == 1；
- dequeue 之后：proc_num == 0。
````

## 附录 D：功能模块三完整提示词（孙唯源，Stride V4）

> 这是模块三最终使用的四段式提示词；除 Stride 自身外，还明确要求在 `sched_init()` 中绑定 `stride_sched_class`。

````text
# 任务：实现 riscv64-ucore lab6 的 Stride Scheduling 调度器并接入调度框架

## 【Prompt｜任务说明】

### 任务详情
1. 补全 kern/schedule/default_sched_stride.c 中“//lab6 function3 YOUR CODE”标记处的内容，
   实现 Stride Scheduling 调度类：
   - proc_stride_comp_f / stride_init / stride_enqueue / stride_dequeue /
     stride_pick_next / stride_proc_tick；
   - struct sched_class stride_sched_class 实例（.name = "stride_scheduler"）；
   - 在本文件内定义 BIG_STRIDE。
2. 在 kern/schedule/sched.c 的 sched_init() 中把 sched_class 从 &default_sched_class
   改为 &stride_sched_class（否则系统运行的仍是 RR）。

目标是使 tools/test_lab6.c 中的 test_lab6_stride_scheduler() 全部断言通过，
并让 user/priority.c 体现按优先级的 CPU 时间分配（sched result 大致为 1 1 2 2 3）。

### 操作约束
- 允许修改的文件：
  (a) kern/schedule/default_sched_stride.c —— 只在标记行之后新增内容；
  (b) kern/schedule/sched.c —— 只改 sched_init() 里 sched_class = ... 这一行。
- 必须原样保留“//lab6 function3 YOUR CODE”标记行。
- 不得修改 sched.h、default_sched.h、kern/process/proc.[ch]、libs/skew_heap.h、libs/*、tools/*。
- 六个调度函数必须是 static；BIG_STRIDE 在本文件内 #define。
- 代码风格：4 空格缩进、K&R 花括号风格。

### 输出验证要求
- 给出完整的 kern/schedule/default_sched_stride.c，以及修改后的 sched_init() 相关行。
- 说明 BIG_STRIDE 的取值，以及为什么用它之后溢出时的比较仍然正确。
- 说明 proc_stride_comp_f 的返回值约定如何配合 skew_heap_merge。
- 说明 priority == 0 时如何避免除零。
- 逐条确认 test_lab6_stride_scheduler() 的每个断言成立（见【Specification】的“验收”）。

## 【Rely｜依赖说明】

- libs/skew_heap.h：
  - typedef struct skew_heap_entry { struct skew_heap_entry *parent, *left, *right; } skew_heap_entry_t;
  - typedef int (*compare_f)(void *a, void *b);
  - skew_heap_init(entry)：把 left/right/parent 置 NULL；
  - skew_heap_insert(head, node, comp)：内部先 skew_heap_init(node)，再 merge，返回新的堆顶；
  - skew_heap_remove(head, node, comp)：从堆中删除 node，返回新的堆顶；
  - skew_heap_merge 里用 “if (comp(a, b) == -1)” 判断 a 是否应成为堆顶。
    因此 comp(a,b) 必须返回 -1（a 的 stride 更小）/ 0 / 1。
- kern/process/proc.h：struct proc_struct 含
  skew_heap_entry_t lab6_run_pool; uint32_t lab6_stride; uint32_t lab6_priority;
  int time_slice; volatile bool need_resched; struct run_queue *rq;
  #define le2proc(le, member) to_struct((le), struct proc_struct, member)
- kern/schedule/sched.h：
  - struct sched_class（name / init / enqueue / dequeue / pick_next / proc_tick）；
  - struct run_queue { list_entry_t run_list; unsigned int proc_num;
      int max_time_slice; skew_heap_entry_t *lab6_run_pool; };
  - #define MAX_TIME_SLICE 5
- kern/schedule/default_sched.h：extern struct sched_class stride_sched_class;
- kern/process/proc.c::lab6_set_priority()：priority == 0 时存为 1（但调度器仍要防御 0）。
- 框架调用时机（kern/schedule/sched.c）：
  - sched_init()：选调度类、设 rq->max_time_slice、调用 sched_class->init(rq)、打印 name；
  - wakeup_proc(proc)：proc != current 时 sched_class_enqueue(proc)；
  - schedule()：若 current 是 RUNNABLE 则 enqueue(current)；
    next = pick_next()；next != NULL 则紧接 dequeue(next)；否则 next = idleproc；
  - sched_class_proc_tick(current)：时钟中断里转调 sched_class->proc_tick(rq, current)。
- tools/test_lab6.c::test_lab6_stride_scheduler()；tools/grade.sh 还会运行 user/priority.c。
- libs/defs.h：已有 int32_t、uint32_t 类型。

## 【Guarantee｜接口清单】

#define BIG_STRIDE 0x7FFFFFFF

static int proc_stride_comp_f(void *a, void *b);
static void stride_init(struct run_queue *rq);
static void stride_enqueue(struct run_queue *rq, struct proc_struct *proc);
static void stride_dequeue(struct run_queue *rq, struct proc_struct *proc);
static struct proc_struct *stride_pick_next(struct run_queue *rq);
static void stride_proc_tick(struct run_queue *rq, struct proc_struct *proc);

struct sched_class stride_sched_class = {
    .name = "stride_scheduler",
    .init = stride_init,
    .enqueue = stride_enqueue,
    .dequeue = stride_dequeue,
    .pick_next = stride_pick_next,
    .proc_tick = stride_proc_tick,
};

kern/schedule/sched.c::sched_init() 中：
    sched_class = &stride_sched_class;

不可修改：标记行、上述符号名、.name 字符串（必须精确等于 "stride_scheduler"，注意小写）、
BIG_STRIDE 的宏名与取值。

## 【Specification｜行为规格】

### Stride 规则
- proc->lab6_stride 初始为 0；
- 被选中一次：proc->lab6_stride += pass，其中 pass = BIG_STRIDE / proc->lab6_priority；
- 每次调度选择“当前 stride 最小”的可运行进程；
- 优先级越大 → pass 越小 → stride 增长越慢 → 被选中越频繁。

### BIG_STRIDE 与溢出处理
- BIG_STRIDE 取 0x7FFFFFFF（2^31 − 1）。
- lab6_stride 为 uint32_t，比较必须用有符号 32 位差值：
      int32_t c = p->lab6_stride - q->lab6_stride;
  BIG_STRIDE < 2^31 保证任意两 stride 的理论差落在 int32_t 可表示范围内，
  回绕后 c 的符号仍然正确。
- 不得用无符号的 < 或 > 直接比较两个 lab6_stride。

### proc_stride_comp_f(void *a, void *b)
1. struct proc_struct *p = le2proc(a, lab6_run_pool);
   struct proc_struct *q = le2proc(b, lab6_run_pool);
2. int32_t c = p->lab6_stride - q->lab6_stride;
3. c > 0 返回 1；c == 0 返回 0；c < 0 返回 -1。

### stride_init(struct run_queue *rq)
1. list_init(&(rq->run_list));
2. rq->lab6_run_pool = NULL;
3. rq->proc_num = 0;
4. rq->max_time_slice = MAX_TIME_SLICE;   /* 与模块二一样，初始化兜底 */

### stride_enqueue(struct run_queue *rq, struct proc_struct *proc)
1. rq->lab6_run_pool = skew_heap_insert(rq->lab6_run_pool,
                                        &(proc->lab6_run_pool), proc_stride_comp_f);
2. if (proc->time_slice == 0 || proc->time_slice > rq->max_time_slice)
       proc->time_slice = rq->max_time_slice;
3. proc->rq = rq;
4. rq->proc_num ++;

### stride_dequeue(struct run_queue *rq, struct proc_struct *proc)
1. assert(rq->lab6_run_pool != NULL);
2. rq->lab6_run_pool = skew_heap_remove(rq->lab6_run_pool,
                                        &(proc->lab6_run_pool), proc_stride_comp_f);
3. rq->proc_num --;

### stride_pick_next(struct run_queue *rq)
1. 若 rq->lab6_run_pool == NULL，返回 NULL；
2. p = le2proc(rq->lab6_run_pool, lab6_run_pool)；
3. 若 p->lab6_priority == 0：p->lab6_stride += BIG_STRIDE（避免除零，按最低优先级）；
   否则 p->lab6_stride += BIG_STRIDE / p->lab6_priority；
4. 返回 p；
5. 不得在 pick_next 里把节点从堆中删除——由 schedule() 随后调用 dequeue() 完成。

### stride_proc_tick(struct run_queue *rq, struct proc_struct *proc)
1. if (proc->time_slice > 0) proc->time_slice --;
2. if (proc->time_slice == 0) proc->need_resched = 1;

### 验收（会被真实运行）
出现 “[Test Stride Scheduler] PASS” 说明下列断言全部成立：
- stride_sched_class.name != NULL 且 strcmp(name, "stride_scheduler") == 0；
- 五个函数指针都非 NULL；
- memset 后调 init：proc_num == 0 且 lab6_run_pool == NULL；
- 入队 mock_proc1（priority=1，stride=0）后：proc_num == 1 且 lab6_run_pool != NULL；
- 再入队 mock_proc2（priority=2，stride=100）后：proc_num == 2；
- pick_next 返回 pid == 101 的进程，且 mock_proc1.lab6_stride > 0；
- 对该进程 proc_tick（time_slice=1）后：time_slice == 0 且 need_resched == 1；
- 两次 dequeue 后：proc_num == 0 且 lab6_run_pool == NULL。
另外：
- sched_init() 打印 “sched class: stride_scheduler”；
- priority 程序输出 set priority to 5..1、sched result（约 “1 1 2 2 3”）、
  all user-mode processes have quit.、init check memory pass.
````

## 附录 E：调度框架衔接补丁提示词（孙唯源，V5）

> 当工程中的 `schedule()` 还是 Lab5 的 `proc_list` 扫描版时，用它补成 Lab6 的调度类框架版；本工程最终采用该框架版 `schedule()`。

````text
# 任务：把 lab6 的 schedule() 改为通过调度类选择进程

## 【Prompt｜任务说明】

### 任务详情
kern/schedule/sched.c 中的 schedule() 目前是 lab4/lab5 的实现：直接遍历 proc_list 找下一个
RUNNABLE 进程。lab6 的调度框架要求 schedule() 只负责“入队当前进程 → 让调度类选下一个 →
出队选中的进程 → 切换”，具体选谁由 sched_class 的函数指针决定。
请把 schedule() 改成框架版。

### 操作约束
- 只修改 kern/schedule/sched.c 中 schedule() 的函数体；保留函数签名 void schedule(void)。
- 不得修改 sched_class_enqueue / sched_class_dequeue / sched_class_pick_next 这三个 static inline。
- 不得修改 sched_init()、wakeup_proc()、sched_class_proc_tick()。
- 不得修改 tools/* 与其它文件。
- 保留“//lab4 请补充你在lab4中的代码”这行注释（如果存在）。

### 输出验证要求
- 给出完整的 schedule() 函数。
- 说明每一步为什么不能省略（尤其“先 enqueue 当前进程”和“next == NULL 时用 idleproc”）。
- 说明 next == current 时不调用 proc_run 的原因。

## 【Rely｜依赖说明】

- kern/schedule/sched.c 已有：
  - static inline void sched_class_enqueue(struct proc_struct *proc);
    （若 proc == idleproc 则跳过）
  - static inline void sched_class_dequeue(struct proc_struct *proc);
  - static inline struct proc_struct *sched_class_pick_next(void);
- proc.h：current、idleproc、struct proc_struct{ state, need_resched, runs }；
  proc_run(struct proc_struct *next)；
- sync.h：local_intr_save(intr_flag) / local_intr_restore(intr_flag)；
- 调用时机：trap() 在返回用户态前，若 current->need_resched 则调用 schedule()；
  do_exit / do_wait 等也会调用 schedule()。

## 【Guarantee｜接口清单】

void schedule(void);    /* 签名不变 */

调度框架约定：pick_next() 只选不摘，dequeue(next) 随后负责摘除；
空队列时 pick_next() 返回 NULL，此时用 idleproc 兜底。

## 【Specification｜行为规格】

void schedule(void) 的步骤必须等价于：
1. bool intr_flag; struct proc_struct *next = NULL;
2. local_intr_save(intr_flag);
3. current->need_resched = 0;
4. if (current->state == PROC_RUNNABLE) sched_class_enqueue(current);
5. if ((next = sched_class_pick_next()) != NULL) sched_class_dequeue(next);
6. if (next == NULL) next = idleproc;
7. next->runs ++;
8. if (next != current) proc_run(next);
9. local_intr_restore(intr_flag);

约束：
- 必须在关中断状态下完成“入队→选择→出队→切换”→ 用 local_intr_save/restore 包住整个函数体；
- current 只有在 PROC_RUNNABLE 时才入队（SLEEPING/ZOMBIE 不能入队）；
- next == current 时不要调用 proc_run（否则会自己切到自己）；
- 不得再出现 proc_list 遍历逻辑。
````
