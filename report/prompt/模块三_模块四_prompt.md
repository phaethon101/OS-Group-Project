# Lab5 模块三 / 模块四 Prompt（整理自 prompt模板.txt）

> 来源：`lab5_组员版/lab5/prompt模板.txt`
> 覆盖：`do_fork`、`copy_mm`、`dup_mmap`、`copy_range`、`do_exit`、`do_yield`、`do_kill`
> 说明：正文原文照录，仅补充 Markdown 标题层级与空行；表格/代码块内容未改。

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
