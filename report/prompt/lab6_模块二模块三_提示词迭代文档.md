# lab6 功能模块二 · 功能模块三 · 提示词迭代文档

> 适用实验：riscv64-ucore lab6「进程调度」
> 覆盖任务：**功能模块二 —— Round Robin 调度算法**（`kern/schedule/default_sched.c`）、
> **功能模块三 —— Stride Scheduling 调度算法**（`kern/schedule/default_sched_stride.c`，
> 以及 `kern/schedule/sched.c` 的调度类选择与 `schedule()` 框架衔接）
> 提示词方法论：任务导向 / 边界清晰 / 要求可验证 / 保留工程语义 + 四段式框架（Prompt · Rely · Guarantee · Specification）

---

## 0. 使用说明（先看这节）

### 0.1 这篇文章是什么

这不是“答案”，而是一份**提示词迭代脚本**。按 §3 / §4 的顺序，在**同一个对话线程**里依次投喂 V1、V2、V3、V4，每轮记录“提示词原文 → AI 产出 → 暴露的问题 → 修正动作”，最后 V4 通过验证。这个过程本身就是实验报告要交的东西（两个模块的练习都要求“提交本任务使用的完整 prompt”）。

### 0.2 操作流程

1. 新建对话，**先把 lab6 工程目录打开**（AI 需要能读 `kern/schedule/default_sched.c`、`default_sched_stride.c`、`sched.h`、`sched.c`、`kern/process/proc.h`、`libs/skew_heap.h`、`libs/list.h`、`tools/test_lab6.c`），别把整本指导书贴进去。
2. 先做**模块二**（RR）：贴 §3.1 的 V1 → 对照 §3.3 的症状表填进 §7.1 记录表 → 贴 V2 → 贴 V3 → 贴 §3.4 的 V4。
3. 再做**模块三**（Stride）：贴 §4.1 的 V1 → 对照 §4.3 → V2 → V3 → 贴 §4.4 的 V4。
4. 如果手上的 lab6 树里 `schedule()` 还是 lab5 的 `proc_list` 扫描版，再补一轮 §5 的 V5（把 `schedule()` 接进调度类）。
5. 按 §6 的验收清单核对，保存整个对话记录，配合 §7 的段落写进报告。

> ⚠️ 每轮的“AI 实际输出”必须是你真跑出来的。§3.3 / §4.3 / §4.6 给的是**典型症状与判定标准**，用来帮你定位问题，不是让你照抄。

### 0.3 ⚠️ 前置依赖

本模块建立在前面实验之上，跑 `make grade` 前工程必须已经具备：

| 前置 | 缺了会怎样 |
|---|---|
| lab2：`page_init()`、first-fit（`default_pmm.c`） | 链接失败 |
| lab3：`interrupt_handler` / `exception_handler`（`trap.c`）、`trapentry.S` | 链接失败 |
| lab4：`switch_to`、`alloc_proc`、`schedule`、`proc_run` | 链接失败 |
| **lab5 模块二/三/四：`kernel_thread`、`proc_init`、`init_main`、`user_main`、`cpu_idle`、`do_fork`、`copy_mm`、`do_exit`、`do_wait`、`do_execve`、`do_yield`、`do_kill`、`load_icode`、`kernel_execve`** | **链接失败**（lab6 骨架的 `proc.c` 把这些整段删了，没有 `//lab5` 占位，必须从你自己的 lab5 实现补回） |
| lab6 模块一：`alloc_proc()` 里的 `rq / run_link / time_slice / lab6_run_pool / lab6_stride / lab6_priority` 初始化；`interrupt_handler()` 里的 `sched_class_proc_tick(current)` | 测试或运行失败 |

**特别注意**：你这份 lab6 zip 里 `kern/process/proc.c` 缺少上面 lab5 的那一组函数（只有 `proc.h` 里的声明）。本模块的 3 个调度文件与它们互不依赖，但如果要真的 `make` / `make grade`，必须补齐。

### 0.4 这份 zip 里 `schedule()` 还是 lab5 版

你给的 lab6 zip 中，`kern/schedule/sched.c` 第 87 行 `//lab4 请补充你在lab4中的代码` 下面填的是 **lab4/lab5 的 FIFO 版 `schedule()`**（直接遍历 `proc_list` 找下一个 RUNNABLE），而不是 lab6 的框架版。§5 的 V5 就是用来修这一点的。不修的话：

- `wakeup_proc()` 往调度类队列里塞进程、`proc_tick()` 消耗时间片，
- 但 `schedule()` 仍然自己扫 `proc_list` 选人，**从不调用 `pick_next()` / `dequeue()`**，
- 结果 RR / Stride 在真实调度中不起作用，`priority` 的 `sched result` 会是 `1 1 1 1 1`，运行队列只进不出持续膨胀。

> 注意：单元测试（`test_lab6_*_scheduler`）是**直接调用两个类的函数指针**，所以即使 `schedule()` 不改，单元测试也可能过；但 `priority` 程序就体现不出调度算法。**必须改。**

---

## 1. 写提示词前必须搞清楚的九件事

### 1.1 调度类 5 个接口分别被谁调用

```
sched_init()            → sched_class = &default_sched_class;
                          rq->max_time_slice = MAX_TIME_SLICE;
                          sched_class->init(rq);
                          cprintf("sched class: %s\n", sched_class->name);
wakeup_proc(proc)       → 进程变成 RUNNABLE 且 proc != current 时 sched_class_enqueue(proc)
schedule()              → current 仍 RUNNABLE 则 enqueue(current)
                          next = pick_next()
                          next != NULL 则 dequeue(next)
                          next == NULL 则 next = idleproc
                          next->runs++;  next != current 则 proc_run(next)
interrupt_handler()     → sched_class_proc_tick(current)
                          → sched_class->proc_tick(rq, current)
```

`idleproc` 永远不进就绪队列：`sched_class_enqueue()` 里 `if (proc != idleproc)` 做了过滤。

### 1.2 `pick_next` 只负责“选”，**不负责“摘”**

`schedule()` 选出 `next` 之后会**紧接着**调用 `sched_class_dequeue(next)`。所以 `pick_next` 里**不能**再 `list_del_init` / `skew_heap_remove`，否则同一进程会被出队两次：

- RR：第二次 `RR_dequeue` 撞上 `assert(!list_empty(...))` → 直接 panic；
- Stride：第二次 `skew_heap_remove` 会操作一个已经不在堆里的节点 → 破坏堆。

### 1.3 调度类名字是精确字符串

| 调度类 | `.name` |
|---|---|
| RR | `"RR_scheduler"`（大写 `RR`） |
| Stride | `"stride_scheduler"`（小写 `stride`） |

`test_lab6.c` 用 `strcmp` 断言，大小写、下划线错一个字符都挂。运行时会打印 `sched class: <name>`，`priority` 执行结果的示例里也是 `stride_scheduler`。

### 1.4 `RR_init` 必须自己设置 `max_time_slice`

`test_lab6_rr_scheduler()` 是这样初始化的：

```c
struct run_queue test_rq;
memset(&test_rq, 0, sizeof(test_rq));
default_sched_class.init(&test_rq);
assert(test_rq.proc_num == 0);
assert(test_rq.max_time_slice == MAX_TIME_SLICE);   /* 0 != 5 → 挂 */
```

框架的 `sched_init()` 确实会先 `rq->max_time_slice = MAX_TIME_SLICE` 再 `init`，但**单元测试不走那条路径**，它是 `memset` 成 0 后直接调 `init` 的。所以 `RR_init`（以及 `stride_init`）里要顺手把 `max_time_slice` 设成 `MAX_TIME_SLICE`。对真实路径无副作用（值相同）。这一条**测试能测出来**（对 RR 而言），也是最常见的丢分点。

### 1.5 时间片语义：入队补满、tick 消耗、耗尽置位

```
enqueue 时：  time_slice == 0 || time_slice > rq->max_time_slice
              → time_slice = rq->max_time_slice
每来 1 tick： if (time_slice > 0) time_slice--;
              if (time_slice == 0) need_resched = 1;
```

- `entry` 时 `time_slice` 是 0（`alloc_proc` 初始化为 0），所以要补满；
- 进程被 `pick_next` 选中后并没有从“时间片”角度重置，是被 `dequeue` 移出队列的；下次若它还是 RUNNABLE，`schedule()` 会重新 `enqueue(current)`，此时如果 `time_slice` 已经耗尽（0），会被重新补满。

### 1.6 Stride：stride / pass / BIG_STRIDE 与溢出比较

- 每个进程有 `lab6_stride`（初始 0）与 `lab6_priority`（默认 1，`lab6_set_priority` 会把 0 存成 1）。
- 被选中一次：`stride += BIG_STRIDE / priority`（这个增量叫 `pass`）。
- 每次总是选 **stride 最小**的进程。
- `BIG_STRIDE` 取 **`0x7FFFFFFF`**（2^31−1）。

**为什么能防溢出**：`lab6_stride` 是无符号 32 位，理论上会回绕。比较时用

```c
int32_t c = p->lab6_stride - q->lab6_stride;
```

只要任意两个 stride 的“理论差”不超过 `BIG_STRIDE < 2^31`，差值就能被 `int32_t` 正确表示，回绕后 `c` 的符号仍然正确。这正是指导书“提问 2”的答案。

⚠️ 常见错法：直接写 `if (p->lab6_stride < q->lab6_stride)`（无符号比较），在回绕点附近会选错进程；虽然 `test_lab6_stride_scheduler()` 用 0 和 100 两个值、**测不出这个 bug**，但语义是错的。

### 1.7 比较函数的返回值约定

`libs/skew_heap.h` 的 `skew_heap_merge()` 里是：

```c
if (comp(a, b) == -1) { /* a 成为堆顶 */ }
else                  { /* b 成为堆顶 */ }
```

所以 `proc_stride_comp_f(a, b)` 必须**严格返回 -1 / 0 / 1**：

- `p->stride < q->stride` → 返回 `-1`（a 更小，应在上）；
- 相等 → `0`；
- 更大 → `1`。

⚠️ 常见错法：直接 `return p->lab6_stride - q->lab6_stride;`。当差值不是恰好 -1 时，`comp(a,b) == -1` 为假，堆序就错了——`test_lab6_stride_scheduler()` 的输入（0 与 100）恰好看不出这个问题，所以**必须按规格写**。

`a`、`b` 是指向各自 `lab6_run_pool` 成员的指针，用 `le2proc(a, lab6_run_pool)` 反推 `struct proc_struct *`。

### 1.8 优先级为 0 不能做除数

`BIG_STRIDE / p->lab6_priority` 在 `lab6_priority == 0` 时会除零。虽然 `lab6_set_priority()` 会把 0 存成 1、`alloc_proc` 也默认 1，但规格里应显式处理（例如 `priority == 0` 时按最低优先级加 `BIG_STRIDE`）。测不出来，但属于工程语义。

### 1.9 `sched.c` 的两处衔接

1. **`schedule()`** 必须是 lab6 框架版（走 `sched_class_enqueue / pick_next / dequeue`）——见 §0.4、§5。
2. **`sched_init()`** 在做完模块三后要把 `sched_class` 从 `&default_sched_class` 切到 `&stride_sched_class`（模块三 Tips 的明确要求），否则系统跑的仍是 RR。

---

## 2. 迭代总览

| 模块 | 轮次 | 提示词类型 | 核心缺陷 | 结果 |
|---|---|---|---|---|
| 模块二 RR | V1 | 极简指令类 | 只说“帮我写 RR 调度器”，九个事实全缺 | 缺 `default_sched_class` / `max_time_slice` 没设 / `pick_next` 顺手出队 / `proc->rq` 忘设 / 名字不对 |
| 模块二 RR | V2 | 伪代码类 | 把“队首插入”“pick_next 里出队”写成硬性步骤 | LIFO 而非 FIFO；出队两次直接 assert 崩；`proc->rq` 缺失 |
| 模块二 RR | V3 | 任务导向但边界不清 | “注意维护队列和时间片”无法翻译成具体分支 | 漏 `max_time_slice`、漏 assert、返回 `idleproc` 而非 `NULL`、名字不匹配 |
| 模块二 RR | **V4** | **四段式框架** | —— | 通过 `test_lab6_rr_scheduler()` |
| 模块三 Stride | V1 | 极简指令类 | 没说比较函数返回值约定、没说溢出、没说切换 `sched_init` | `BIG_STRIDE` 未定义、无符号比较、`sched_init` 没切、名字错 |
| 模块三 Stride | V2 | 伪代码类 | “比较函数直接返回差值”“pick_next 里先 remove” | 堆序错、二次 remove 破坏堆、`BIG_STRIDE` 取值错 |
| 模块三 Stride | V3 | 任务导向但边界不清 | 没说 `.name` 字符串、没说重新入堆/时间片、没说 `priority==0` | 没切 `sched_init`、溢出比较错、漏除零保护 |
| 模块三 Stride | **V4** | **四段式框架** | —— | 通过 `test_lab6_stride_scheduler()`，`priority` 体现比例 |
| 框架衔接 | V5 | 四段式框架 | `schedule()` 还是 lab5 版 | `priority` 调度结果变成平均、就绪队列只进不出 |

演进逻辑一句话：

> **V1 的失败是“AI 不知道有哪些硬约束”，V2 的失败是“我把错误步骤当成了规格”，V3 的失败是“目标对了但边界和验收没量化”，V4 才同时做到任务导向 + 边界清晰 + 要求可验证 + 保留工程语义。**

---

## 3. 模块二（RR）：四轮迭代

### 3.1 第 1 轮 · V1 极简指令类（故意做错，用于对比）

#### 3.1.1 提示词原文

```text
帮我把 lab6 的 Round Robin 调度器写一下，在 kern/schedule/default_sched.c 里。
```

#### 3.1.2 这一轮想验证什么

验证**“信息不足时 AI 一定按教科书套路填空”**。这句话没有错字，但至少九个决策它只能猜：五个函数的签名、类名、`max_time_slice` 怎么来、`pick_next` 要不要出队、`proc->rq` 要不要设、`time_slice` 何时重置、链表从哪端插/取、空队列返回什么、要不要 `default_sched_class` 实例。

#### 3.1.3 典型产出与症状判定

AI 大概率会给出“看起来很像 ucore 答案”的代码，但会出现下面至少两三条：

| # | 症状 | 根因 | 现场表现 |
|---|---|---|---|
| 1 | 根本没有 `default_sched_class` 实例 | 不知道 `default_sched.h` 里 `extern` 了它、`sched.c` 在引用它 | 链接失败：`undefined reference to default_sched_class` |
| 2 | `RR_init` 里没设 `max_time_slice` | 以为框架会设（确实会，但单元测试不设） | `assert(test_rq.max_time_slice == MAX_TIME_SLICE)` 失败 |
| 3 | `RR_pick_next` 里顺手 `list_del_init` | 不知道 `schedule()` 随后还会 `dequeue` | 单元测试 `dequeue` 时 `assert(!list_empty(...))` 失败，或真实运行 panic |
| 4 | `RR_enqueue` 忘了 `proc->rq = rq` | 不知道 `dequeue` 会检查 `proc->rq == rq` | `RR_dequeue` 的 assert 失败 |
| 5 | 类名写成 `"rr"` / `"RR"` / 没有 name | 不知道测试用 `strcmp` 精确比较 | `test_lab6_rr_scheduler` 第一条断言失败后中止 |
| 6 | 入队时不重置 `time_slice` | 不知道新进程 `time_slice` 初值为 0 | 入队后 `assert(time_slice == MAX_TIME_SLICE)` 失败；真实运行里进程被选中后 tick 立刻耗尽、每次都需重调度 |
| 7 | `RR_pick_next` 空队列返回 `idleproc` | 不知道框架会兜底 `idleproc` | 与 `schedule()` 的 `next == NULL` 分支语义冲突；测试对空队列不做断言，但语义错 |

**判定**：这类输出通常能过一部分断言，但第 1/2/3/4/5 条至少中一条。**这一轮的价值在于让你看到“不写规格，AI 会漏掉哪些硬约束”。**

#### 3.1.4 迭代决策 → V2

V1 的问题是“AI 在猜”。此时最容易犯的第二个错是：既然它猜不准，我就一步步教它——于是走向 V2 伪代码类。

---

### 3.2 第 2 轮 · V2 伪代码类（第二个反例，最危险的一轮）

#### 3.2.1 提示词原文

```text
你按我说的写，不要自己发挥：
1. RR_init 里 list_init(&rq->run_list); rq->proc_num = 0;
2. RR_enqueue 里 list_add_after(&rq->run_list, &proc->run_link); proc->time_slice = rq->max_time_slice; rq->proc_num++;
3. RR_pick_next 里取 list_next(&rq->run_list)，然后 list_del_init 再返回
4. RR_dequeue 里 list_del_init(&proc->run_link); rq->proc_num--;
5. RR_proc_tick 里 if (proc->time_slice > 0) proc->time_slice--; if (proc->time_slice == 0) proc->need_resched = 1;
6. 最后定义 default_sched_class
```

#### 3.2.2 这一轮想验证什么

验证一个反直觉的结论：**伪代码式提示词比极简指令更危险。** 极简指令下错误是“AI 猜的”，你还能怀疑它；伪代码式下错误是**“我要求的”**，AI 会忠实执行并告诉你“已完成”。

这条提示里埋了三处错：

| 步骤 | 错在哪 | 后果 |
|---|---|---|
| 2 | `list_add_after(&rq->run_list, ...)` 插到 head **之后** = 插到**队首** | 变成 LIFO；刚让出 CPU 的进程立刻又被选中 → 其他进程饿死 |
| 3 | `pick_next` 里已经 `list_del_init`，而 `schedule()` 之后还会 `dequeue` | 二次出队：`assert(!list_empty(&proc->run_link))` 失败 → panic |
| 2/4 | 全程没有 `proc->rq = rq` | `RR_dequeue` 的 `assert(proc->rq == rq)` 失败 |
| 1 | 没有 `max_time_slice` | 单元测试的 `max_time_slice == MAX_TIME_SLICE` 断言失败 |

#### 3.2.3 典型症状判定

| 症状 | 说明 |
|---|---|
| 代码“完全符合你的步骤”，但测试仍挂 | 规格本身就错 |
| AI 把 `RR_dequeue` 里的 assert 删掉 / 注释掉测试断言 | 伪代码没划“不许改”的边界，AI 的优化目标漂移成“让测试不报错” |
| 追问“为什么队首要插在 head 后面”，AI 答不上来 | 它手里只有你的步骤，没有“队尾入队、队首出队 = FIFO”这个模型 |
| 问“pick_next 出队了 schedule 又出队会怎样”，AI 才发现冲突 | 步骤之间没有整体一致性检查 |

**判定**：这一轮最有价值——它证明**约束应当由“行为规格”表达，而不是由“操作步骤”表达**。要描述“队列是什么形状、返回时各字段等于多少”，让 AI 自己找路径。

#### 3.2.4 迭代决策 → V3

该描述结果了。但只描述结果还不够——还得划“哪些能改、哪些不能改”，否则 AI 会用改测试来绕过规格。

---

### 3.3 第 3 轮 · V3 任务导向但边界不清

#### 3.3.1 提示词原文

```text
在 kern/schedule/default_sched.c 里实现 lab6 的 Round Robin 调度器（时间片轮转），
让 tools/test_lab6.c 里的 RR 测试通过。注意维护好运行队列和进程时间片，
注意空队列、重复入队这些边界情况。
```

#### 3.3.2 这一轮想验证什么

这条已经比 V1/V2 好：**任务导向**做到了，也提到了“测试”这个验收锚点。但两个坑仍在：

- **边界不清**：“维护好运行队列和时间片”是形容词，不是可翻译的分支；`pick_next` 要不要出队、`proc->rq` 要不要设、类名写什么，全靠猜。
- **不点名不可改范围**：没明说 `sched.h` / `sched.c` / `tools/test_lab6.c` 不许动，AI 可能“顺手”改测试或改框架来凑。

#### 3.3.3 典型症状判定

| 症状 | 根因 |
|---|---|
| `RR_init` 仍没设 `max_time_slice` | “维护好时间片”没有指向“init 也要设”这条具体规则 |
| `RR_pick_next` 里出队 / 或反过来 `RR_dequeue` 空缺 | 没有说“只选不摘、摘由 schedule() 负责” |
| 漏 `assert(list_empty(...))` / `assert(... && proc->rq == rq)` | “边界情况”没有展开成断言 |
| 空队列返回 `idleproc` | 没有说“返回 NULL，idleproc 由 schedule() 兜底” |
| 顺手改了 `sched.c` 或注释掉测试断言 | 没有“不可修改清单” |
| 名字/签名与 `default_sched.h` 不一致 | 没有“接口清单” |
| 声称“已处理所有边界”但测试挂 | 没有可执行验收标准，AI 无法自查 |

**判定**：失败点很清晰——**“模糊的正确”等于“不可验证”**。必须把每条要求换成能一条条对账的规格。

#### 3.3.4 迭代决策 → V4

补四样东西：

1. 拆成 **Prompt（任务+约束+输出验证要求）/ Rely（最小依赖与框架事实）/ Guarantee（接口清单+不可改清单）/ Specification（逐接口行为+验收断言）**；
2. 把“维护好队列和时间片”换成 **每个函数的编号行为条**（入队位置、补片条件、出队断言、`pick_next` 不摘、tick 规则）；
3. 把“注意边界”换成**空队列 / 重复入队 / 时间片为 0 三条显式规则**；
4. 把“不要改坏别的”换成**逐项不可修改清单**，并注明 `test_lab6.c` 的断言逐条会被跑。

---

### 3.4 第 4 轮 · V4 四段式标准提示词（最终版，直接复制）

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

### 3.4.1 V4 对着四条原则的自查表

| 原则 | 在 V4 里的体现 |
|---|---|
| 任务导向 | 开篇给出“实现 RR 调度类 + 使 test_lab6_rr_scheduler() 通过”这个完整目标，而不是逐条命令 |
| 边界清晰 | 明确“只改 default_sched.c 的标记之后”“五个 static 函数”“不许改 list/sched/proc/test”；给出空队列、重复入队、time_slice 三条显式边界 |
| 要求可验证 | 验收一栏逐条抄了测试断言；每个函数有编号行为条；`pick_next` 不摘队列、初始化设 `max_time_slice` 都写成硬规格 |
| 保留工程语义 | 说明 `pick_next`/`dequeue` 的分工、`enqueue` 补时间片的时机、`proc->rq` 的作用，而不是只给一段孤立代码 |

### 3.4.2 四段式对照

| 段 | 内容 | 解决的问题 |
|---|---|---|
| Prompt | 任务详情 + 操作约束 + 输出验证要求 | 目标、范围、不可改清单、交付形态 |
| Rely | 依赖的头文件、结构体、宏、框架调用时机、测试文件 | 防止 AI 猜错接口、猜错调用顺序 |
| Guarantee | 精确签名 + `default_sched_class` 字段 + 名称字符串 | 防止符号/名字/签名漂移 |
| Specification | 逐接口编号行为 + 边界规则 + 验收断言 | 把“注意”翻译成可对账的规格 |

---

## 4. 模块三（Stride）：四轮迭代

### 4.1 第 1 轮 · V1 极简指令类

#### 4.1.1 提示词原文

```text
帮我把 lab6 的 Stride 调度器写一下，在 kern/schedule/default_sched_stride.c 里。
```

#### 4.1.2 这一轮想验证什么

同模块二 V1：信息不足时 AI 按“标准 Stride 教材”填空。Stride 特有的坑有五个：`BIG_STRIDE` 未定义、比较函数返回值约定、溢出比较、`sched_init` 切换、优先级 0 除零。

#### 4.1.3 典型产出与症状判定

| # | 症状 | 根因 | 现场表现 |
|---|---|---|---|
| 1 | 用了 `BIG_STRIDE` 但没定义 | 骨架里没有这个宏 | 编译错误：`'BIG_STRIDE' undeclared` |
| 2 | 比较函数直接返回差值、或直接 `<` 比较无符号数 | 不知道 `skew_heap_merge` 只认 `== -1`、不知道要处理溢出 | 单元测试可能侥幸过（stride 0 与 100），但真实多进程下堆序会错 |
| 3 | 忘了 `stride_sched_class` 实例或名字不对 | 不知道 `default_sched.h` 的 extern、不知道测试 `strcmp` | 链接失败或断言失败 |
| 4 | `sched_init()` 没切到 `stride_sched_class` | 不知道模块三 Tips | 系统仍跑 RR，`priority` 的 `sched result` 全是 1，`sched class: RR_scheduler` |
| 5 | `priority == 0` 时直接除 | 不知道 `lab6_set_priority` 的保护只在 syscall 入口 | 极端情况下除零 panic |
| 6 | `pick_next` 里先 `skew_heap_remove` 再返回 | 和模块二同样的“只选不摘”误解 | `schedule()` 再 `dequeue` 时二次删除，堆结构破坏 |

**判定**：至少中一条；其中第 4 条**单元测试测不出来**（测试直接调两个类），但 `priority` 运行结果会暴露。

#### 4.1.4 迭代决策 → V2

---

### 4.2 第 2 轮 · V2 伪代码类

#### 4.2.1 提示词原文

```text
按我说的写：
1. proc_stride_comp_f 直接 return p->lab6_stride - q->lab6_stride;
2. stride_init 里 list_init、lab6_run_pool = NULL、proc_num = 0;
3. stride_enqueue 里 skew_heap_insert，然后 proc->time_slice = rq->max_time_slice; proc_num++;
4. stride_pick_next 里先把堆顶 skew_heap_remove 掉，再 p->lab6_stride += BIG_STRIDE / p->lab6_priority，然后返回 p;
5. stride_dequeue 里 skew_heap_remove，proc_num--;
6. BIG_STRIDE 取 0xFFFFFFFF，这样步长最大；
7. 最后定义 stride_sched_class，并在 sched_init 里把 sched_class 换成它。
```

#### 4.2.2 这一轮想验证什么

同样验证“伪代码会把错误固化”。这条里埋了四处错：

| 步骤 | 错在哪 | 后果 |
|---|---|---|
| 1 | 比较函数返回任意差值，而 `skew_heap_merge` 判断的是 `comp(a,b) == -1` | 差值不为 -1 时一律走 `else` 分支 → 堆序错乱，选不到最小 stride |
| 4 | `pick_next` 里已经 remove，`schedule()` 随后又 `dequeue` | 二次 `skew_heap_remove`，堆指针错乱（parent/left/right 失效） |
| 6 | `BIG_STRIDE = 0xFFFFFFFF` | `BIG_STRIDE / priority` 可能 ≥ 2^31，差值无法用 int32 正确比较，溢出处理失效 |
| 3 | 没有 `proc->rq = rq` | `proc->rq` 永远不指向 rq；Stride 的 dequeue 不检查它所以测不出，但语义不完整 |

#### 4.2.3 典型症状判定

| 症状 | 说明 |
|---|---|
| `test_lab6_stride_scheduler()` 能过，但 `priority` 的 `sched result` 不对 | 步骤 1/2/6 的真实后果只在多进程下显现 |
| `priority` 运行时 `kernel panic` 或死循环 | 步骤 4 的二次 remove / 堆破坏 |
| AI 改了 `skew_heap.h` 让它能接受任意比较值 | 没划“不可改 `libs/*`”的边界 |
| AI 解释不了为什么 `BIG_STRIDE` 要取 2^31−1 | 只有你的步骤，没有溢出模型 |

**判定**：再次证明约束要写成“行为规格”（返回 -1/0/1；`stride += BIG_STRIDE/priority` 且 `BIG_STRIDE = 0x7FFFFFFF`），而不是“操作步骤”。

#### 4.2.4 迭代决策 → V3

---

### 4.3 第 3 轮 · V3 任务导向但边界不清

#### 4.3.1 提示词原文

```text
在 kern/schedule/default_sched_stride.c 里实现 lab6 的 Stride 调度器，
按优先级分配 CPU 时间，用 skew_heap 组织运行队列，注意 stride 溢出和优先级为 0 的情况，
然后把它接到调度框架里。
```

#### 4.3.2 这一轮想验证什么

比 V1/V2 好：目标、数据结构、两个边界都提到了。但：

- “接到调度框架里”太模糊 → AI 可能只写类，不动 `sched_init()`；
- 没说类名/实例名/`BIG_STRIDE` 取值；
- 没说 `pick_next` 只选不摘、`time_slice` 入队补满；
- 没说比较函数返回值约定（只说溢出）。

#### 4.3.3 典型症状判定

| 症状 | 根因 |
|---|---|
| 只写了 `stride_sched_class`，`sched_init()` 没切 | “接到框架里”没有展开成具体那一行 |
| 比较函数写成 `(int32_t)(a - b) > 0 ? 1 : (a==b ? 0 : -1)` 返回 1/0/−1 但方向反了 | 没说“-1 表示 a 更小” |
| 溢出用 `<` 无符号比较 | “注意溢出”没给方法 |
| 漏 `time_slice` 初始化 | 没说 enqueue 要补时间片 |
| 漏 `stride_dequeue` 的 `assert(rq->lab6_run_pool != NULL)` | “边界情况”没具体化 |
| 没处理 `priority == 0` | 提了但没说规则（整步加 `BIG_STRIDE`） |

**判定**：仍然“模糊的正确 = 不可验证”。

#### 4.3.4 迭代决策 → V4

---

### 4.4 第 4 轮 · V4 四段式标准提示词（最终版，直接复制）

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

### 4.4.1 V4 对着四条原则的自查表

| 原则 | 在 V4 里的体现 |
|---|---|
| 任务导向 | 目标 = “实现 Stride 调度类 + 通过 test_lab6_stride_scheduler + 让 priority 体现优先级比例” |
| 边界清晰 | 明确允许改的两个文件/两处；不可改清单点到 `skew_heap.h` 和 `tools/*`；`pick_next` 不摘、`priority==0`、溢出比较都写成规则 |
| 要求可验证 | 验收逐条抄断言；比较函数返回值、`BIG_STRIDE` 取值、`pass` 公式都量化 |
| 保留工程语义 | 解释了为什么斜堆、比较函数如何配合 `skew_heap_merge`、为什么 `pick_next` 不删、溢出为何能靠有符号差值处理 |

### 4.4.2 四段式对照

| 段 | 内容 | 解决的问题 |
|---|---|---|
| Prompt | 两个改动点 + 操作约束 + 输出验证要求 | 范围清楚（含 `sched_init` 那一行），避免漏改 |
| Rely | skew_heap API 与 `comp(...) == -1` 约定、proc/run_queue 字段、框架调用时机、`lab6_set_priority` | 防猜错比较方向、防猜错字段名 |
| Guarantee | 六个函数 + `BIG_STRIDE` + `stride_sched_class` + `.name` + sched_init 那一行 | 防符号/名字/宏取值漂移 |
| Specification | stride 规则、溢出、逐接口行为、验收断言 | 把“注意溢出/优先级 0”变成可对账的规格 |

---

## 5. 补丁轮 · V5：把 `schedule()` 接进调度类（如果树里还是 lab5 版）

> 你这份 lab6 zip 的 `schedule()` 还是 lab5 的 `proc_list` 扫描版（见 §0.4）。单元测试是直接调用两个类的函数指针，所以即使不改也可能过；但 `priority` 程序会跑不出真正的 RR/Stride 效果。用这条 prompt 修。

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

### 5.1 V5 的自查

| 检查 | 说明 |
|---|---|
| 是否仍扫 `proc_list` | 不应出现 |
| `current->state == PROC_RUNNABLE` 判断 | 必须有（否则睡眠进程也会被放回队列） |
| `pick_next()` 返回 NULL 的处理 | 必须有 `next = idleproc` |
| `proc_run(next)` 条件 | 必须 `next != current` |
| 关中断 | 必须在 `local_intr_save/restore` 之间 |

---

## 6. 验收清单

### 6.1 前置条件（先确认这些）

- [ ] lab2 的 `page_init` 与 first-fit 已补回；
- [ ] lab3 的 `interrupt_handler` / `exception_handler` / `trapentry.S` 已补回；
- [ ] lab4 的 `switch_to` / `alloc_proc` / `proc_run` 已补回；
- [ ] **lab5 的进程管理函数已补回 `kern/process/proc.c`**（`kernel_thread`、`proc_init`、`init_main`、`user_main`、`cpu_idle`、`do_fork`、`copy_mm`、`do_exit`、`do_wait`、`do_execve`、`do_yield`、`do_kill`、`load_icode`、`kernel_execve`）——缺了必链接失败；
- [ ] lab6 模块一已做：`alloc_proc` 里初始化 `rq / run_link / time_slice / lab6_run_pool / lab6_stride / lab6_priority`；`interrupt_handler` 里调用 `sched_class_proc_tick(current)`；
- [ ] `kern/schedule/sched.c` 的 `schedule()` 已是框架版（V5）；
- [ ] 先 `make clean`（zip 里带了旧的 `obj/`）。

### 6.2 编译与运行

```sh
make clean
make                 # 应无错误；无 -Werror 但尽量零警告
make grade           # 自动化打分
# 或手动观察：
make build-priority && make qemu
```

### 6.3 `make grade` 期望结果（lab6，共 60 分）

`tools/grade.sh` 的 `default_check()`：

| 项 | 分值 | 检查内容 |
|---|---|---|
| RR Scheduler | 10 | 输出含 `[Test RR Scheduler] PASS` |
| Stride Scheduler | 10 | 输出含 `[Test Stride Scheduler] PASS` |
| priority 程序输出 | 30 | `kernel_execve: pid = 2, name = "priority".`、`main: fork ok,now need to wait pids.`、`set priority to 5`、`set priority to 4`、`set priority to 3`、`set priority to 2`、`set priority to 1`、`all user-mode processes have quit.`、`init check memory pass.`，且**没有** `user panic at .*` |
| 公共启动输出 | 10 | `memory management: default_pmm_manager`、`check_alloc_page() succeeded!`、`check_pgdir() succeeded!`、`check_boot_pgdir() succeeded!`、`kmalloc_init() succeeded!`、`check_vma_struct() succeeded!`、`check_vmm() succeeded.`、`++ setup timer interrupts` |

QEMU 里应能看到 `sched class: stride_scheduler`；`priority` 程序会打印各 child 的 `acc`，`sched result:` 后面的比值应大致等于优先级比例（指导书示例 `1 1 2 2 3`，实际会随运行环境波动）。

> 注意：测试注入点 `test_lab6_rr_scheduler()` / `test_lab6_stride_scheduler()` 被插在 `sched_init()` 的末尾（`tools/inject.py`），所以 `sched_init` 必须保持**唯一一个函数定义**；`#include <default_sched.h>` 那一行也必须保持唯一（inject.py 会把 `#include <test_lab6.h>` 插在它后面）。

### 6.4 常见症状 → 提示词缺什么

| 症状 | 说明 | 提示词补什么 |
|---|---|---|
| `undefined reference to default_sched_class` / `stride_sched_class` | 只写了函数，没定义类实例 | Guarantee 里给完整的 `struct sched_class xxx = {...}` |
| `assert(test_rq.max_time_slice == MAX_TIME_SLICE)` 失败 | `init` 没设 `max_time_slice` | Specification 单列一条（§3.4/§4.4 已写） |
| `test_lab6_rr_scheduler` 在 `dequeue` 处失败 | `pick_next` 里出队 / `proc->rq` 没设 | 写明“只选不摘”与 `proc->rq = rq` |
| `strcmp(name, "RR_scheduler")` 失败 | 名字写错 | Guarantee 里写死字符串并注明大小写 |
| `priority` 的 `sched result` 全是 1 / `sched class: RR_scheduler` | `sched_init` 没切 `stride_sched_class`，或 `schedule()` 没走调度类 | 模块三 Tips + V5 |
| 编译错误 `'BIG_STRIDE' undeclared` | 比较函数用了未定义的宏 | Rely/Guarantee 里说明骨架没有它、在本文件 `#define` |
| `kernel panic`（dequeue 相关断言） | 堆被二次删除（`pick_next` 里 remove 过） | Specification 明确“pick_next 不删” |
| 进程饿死 / 时间片不均 | 入队位置写成了 `list_add_after(&rq->run_list, ...)`（队首） | Specification 明确“队尾入队、队首取出” |

---

## 7. 报告写作素材

### 7.1 迭代记录表（边做边填）

| 轮次 | 提示词要点 | AI 实际产出摘要 | 暴露的问题 | 本轮修正动作 |
|---|---|---|---|---|
| RR-V1 | | | | |
| RR-V2 | | | | |
| RR-V3 | | | | |
| RR-V4 | | | | |
| Stride-V1 | | | | |
| Stride-V2 | | | | |
| Stride-V3 | | | | |
| Stride-V4 | | | | |
| V5 | | | | |

### 7.2 报告必答：比较一个 lab5 和 lab6 中实现不同的函数

可选素材（任选一个，建议 `schedule()` 或 `wakeup_proc()`）：

| 函数 | lab5 | lab6 | 为什么改 / 不改的后果 |
|---|---|---|---|
| `schedule()` | 扫描 `proc_list` 找下一个 RUNNABLE（FIFO） | `sched_class_enqueue(current)` → `sched_class_pick_next()` → `sched_class_dequeue(next)` → `proc_run(next)` | 不改则 `pick_next`/`dequeue` 永远不被调用，RR/Stride 不生效；`priority` 结果全部平均，就绪队列只进不出 |
| `wakeup_proc()` | 只改状态、清 `wait_state` | 额外在 `proc != current` 时 `sched_class_enqueue(proc)` | 不改则新唤醒的进程不在就绪队列里，调度类永远选不到它 |
| `interrupt_handler()` | 只 `ticks++`、`print_ticks` | 额外 `sched_class_proc_tick(current)` | 不改则 `time_slice` 永不减少、`need_resched` 永不置位，RR/Stride 的抢占失效 |

### 7.3 报告必答：RR 实现各接口与边界

按 §3.4 的 Specification 展开即可，重点写：

- `RR_enqueue` 的 `list_add_before(&rq->run_list, &proc->run_link)` 为什么是“插到队尾”：`list_add_before(listelm, elm)` 把 `elm` 插到 `listelm` **之前**，而 `listelm` 是链表头 `rq->run_list`，所以新元素成为“头的上一个”= 队尾；`RR_pick_next` 取 `list_next(&rq->run_list)` = 头的下一个 = 最早入队的队首，二者配合成 FIFO。
- 边界：空队列（`list_next(head) == head` → 返回 `NULL`）；重复入队（`assert(list_empty(&proc->run_link))`）；时间片 0 或过大（enqueue 时重置）；`idleproc` 由框架层跳过。
- `pick_next` 只选不摘；`dequeue` 由 `schedule()` 随后调用；`proc->rq` 在 enqueue 时设置，dequeue 时用 `assert(proc->rq == rq)` 校验。

### 7.4 报告必答：RR 优缺点与时间片大小

- 优点：实现简单；所有就绪进程机会均等、无饥饿；响应时间可控。缺点：不区分优先级；时间片过小 → 上下文切换开销占比大；时间片过大 → 退化成 FIFO，交互响应变差（若进程主动 yield/wait 则不受影响）。
- 时间片 `MAX_TIME_SLICE = 5`，由时钟中断按 tick 递减；耗尽置 `need_resched`，在 trap 返回用户态前触发 `schedule()`。

### 7.5 报告必答：拓展思考（模块二）

**支持优先级的 RR 如何改提示词**：在 V4 的基础上增加：
- `RR_enqueue` 改为按 `proc->lab6_priority` 插入（高优先级更靠近队首）；
- 或 `RR_pick_next` 在队列里扫描选择优先级最高者；
- 说明时间片是否随优先级变化（`time_slice = max_time_slice * priority` 之类）；
- 仍保留 `.name`、五个接口、不可改范围与验收断言。

**当前实现是否支持多核**：不支持。`struct run_queue __rq` 是全局唯一的（`sched.c` 里 `static struct run_queue __rq;`），调度类里没有任何 per-CPU 状态，也没有锁/原子操作保护就绪队列。提示词若要多核，还需补充：
- 每 CPU 一个 `run_queue`（per-CPU rq）及 CPU id 获取方式；
- 就绪队列自旋锁（`rq_lock`）；
- 负载均衡（`load_balance` / 进程迁移）；
- 远程 IPI 唤醒（send IPI to target CPU）；
- 进程 `cpu_affinity` 或 `rq` 归属的维护。

### 7.6 报告必答：Stride 比例性证明

设进程 i 的优先级为 p_i，pass_i = BIG_STRIDE / p_i。调度器每次选当前 stride 最小的进程，并给它加上 pass_i。

考察从某个时刻起、所有进程都已就绪并持续参与的“稳态窗口”。记 S_min 为窗口内曾出现的最小 stride、S_max 为最大 stride；由算法可知任意时刻被选中的进程加完 pass_i 后不会超过当前最小值 + pass_max，所以可以用“所有进程的 stride 都推进到同一水位 S”近似。进程 i 要想从初始值走到 S，被选中的次数 n_i 满足：

```
n_i × pass_i ≈ S   ⇒   n_i ≈ S / pass_i = S × p_i / BIG_STRIDE   ∝   p_i
```

即**被调度次数（≈获得的 CPU 时间）与优先级成正比**。优先级 1:2:3 的仿真里 60 轮选中次数恰为 10:20:30，直接印证。

### 7.7 报告必答：Stride 提示词如何描述规则/结构/溢出/接口，生成结果是否满足

| 提示词中的描述 | 对应规格 | 检查点 |
|---|---|---|
| 规则：选最小 stride；`stride += BIG_STRIDE / priority` | Specification “Stride 规则” | `stride_pick_next` 的实现是否如此 |
| 数据结构：斜堆 `lab6_run_pool`，`run_queue.lab6_run_pool` 是堆顶，`proc.lab6_run_pool` 是节点 | Rely + Guarantee | 是否用了 `skew_heap_insert/remove`、`le2proc(le, lab6_run_pool)` |
| 溢出：`int32_t c = p->lab6_stride - q->lab6_stride`，`BIG_STRIDE = 0x7FFFFFFF` | Specification “溢出处理” | 比较函数是否用有符号差值，而非无符号 `<` |
| 接口：六个 static 函数 + `stride_sched_class`（name）+ `sched_init` 切换 | Guarantee | `.name` 是否 `"stride_scheduler"`；`sched_init` 是否切到 `stride_sched_class` |

### 7.8 与 OS 原理的对应

- 时间片轮转 = 抢占式调度的最小实现；`need_resched` + trap 返回路径构成“抢占点”；
- 调度类的函数指针表 ≈ C 里的 OOP / Linux 的 `sched_class`（`fair_sched_class`、`rt_sched_class`…）；
- Stride ≈ Linux CFS 的 `vruntime` 思想（按权重/优先级分配虚拟运行时间，选最小者）；
- 斜堆 = 优先队列的一种实现（合并代价低），对应 OS 中的“高优先级先出”抽象。

---

## 8. 追问应答预案

| 追问 | 回答要点 |
|---|---|
| 为什么 `pick_next` 不直接出队？ | 职责分离：`pick_next` 只查询最小者；`schedule()` 统一负责“选中后就把它移出就绪队列”，避免两个地方操作同一状态；RR 与 Stride 的 `dequeue` 实现不同，统一由框架调用 |
| 为什么 `RR_enqueue` 要重置 `time_slice`？ | 进程入队前 `time_slice` 可能是 0（刚耗尽时间片被切下）或初始 0（新进程），必须补满为一个完整时间片，否则一入队就被 tick 耗尽 |
| `max_time_slice` 为什么放 `RR_init`？ | 单元测试 `memset` 后直接调 `init`，且断言其为 `MAX_TIME_SLICE`；框架虽会先设，但模块要自洽 |
| Stride 为什么用斜堆而不是链表？ | 每次调度都要取最小 stride；斜堆插入/删除 O(log n)、取最小 O(1)；链表要 O(n) 扫描，进程多时很慢 |
| 为什么 `BIG_STRIDE` 取 2^31−1？ | 保证任意两 stride 的差在 `int32_t` 范围内，溢出后仍能用有符号差值正确比较 |
| Stride 的 `stride` 溢出后怎么比较？ | 用 `int32_t c = p->lab6_stride - q->lab6_stride` 的符号，负数说明 p 小 |
| `priority == 0` 怎么办？ | `lab6_set_priority` 已把 0 存为 1；调度器再加一层防御：按最低优先级 `+= BIG_STRIDE`，避免除零 |
| 为什么 `sched_init` 要切 `stride_sched_class`？ | 模块三 Tips 要求；不切跑的仍是 RR，`priority` 体现不出优先级比例 |
| `sched_class` 的 `name` 有什么用？ | 调试打印 `sched class: %s`；测试里用 `strcmp` 验证接的是哪个类 |
| 为什么 `current->state == PROC_RUNNABLE` 才入队？ | 只有可运行进程才应回到就绪队列；SLEEPING / ZOMBIE 不应被调度 |
| `next == current` 为什么不 `proc_run`？ | 自己切到自己没有意义；`proc_run` 里 `if (proc != current)` 也有保护，但框架这里显式判断更清晰 |
| 多核支持吗？ | 不支持：全局单 `__rq`、无 per-CPU 状态、无锁、无负载均衡/亲和性 |

---

## 9. 附：速查

- 关键文件：`kern/schedule/default_sched.c`、`default_sched_stride.c`、`sched.c`、`sched.h`、`default_sched.h`、`kern/process/proc.h`、`libs/list.h`、`libs/skew_heap.h`、`tools/test_lab6.c`、`tools/grade.sh`、`tools/inject.py`
- 常量：`MAX_TIME_SLICE = 5`、`BIG_STRIDE = 0x7FFFFFFF`
- 类名：`RR_scheduler`、`stride_scheduler`
- 注入点：`sched_init()` 末尾（`test_lab6_rr_scheduler(); test_lab6_stride_scheduler();`）
- 测试预期：RR 10 分 / Stride 10 分 / priority 30 分 / 公共输出 10 分 = 60 分

---

## 10. 本文与代码的对应关系

| 本文提到的实现 | 对应代码位置 |
|---|---|
| RR 五个接口 + `default_sched_class` | `lab6/kern/schedule/default_sched.c` |
| `BIG_STRIDE` + `proc_stride_comp_f` + Stride 五个接口 + `stride_sched_class` | `lab6/kern/schedule/default_sched_stride.c` |
| `schedule()` 框架版、`sched_init()` 选 `stride_sched_class` | `lab6/kern/schedule/sched.c` |
| 补丁 | `lab6_sched_module2_3.patch` |
| 实现说明 | `lab6_模块二模块三_README.md` |
