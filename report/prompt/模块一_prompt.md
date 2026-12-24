# Lab6 模块一 Prompt（曹珂瑜）

> 来源：`内容.docx` 中的 Prompt / Guarantee / Specification 段。
> 原文保留。注意：原文把定时器接口写作 `set_next_timer_event()`；工程实际接口名为 `clock_set_next_event()`，正文 4.1.4 与本文件按实际工程名说明。
> 规格、提示词的报告收录位置：`report/lab6_实验报告.md` 附录 B。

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
