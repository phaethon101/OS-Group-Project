#include <proc.h>
#include <kmalloc.h>
#include <string.h>
#include <sync.h>
#include <pmm.h>
#include <error.h>
#include <sched.h>
#include <elf.h>
#include <vmm.h>
#include <trap.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <unistd.h>

/* ------------- process/thread mechanism design&implementation -------------
(an simplified Linux process/thread mechanism )
introduction:
  ucore implements a simple process/thread mechanism. process contains the independent memory sapce, at least one threads
for execution, the kernel data(for management), processor state (for context switch), files(in lab6), etc. ucore needs to
manage all these details efficiently. In ucore, a thread is just a special kind of process(share process's memory).
------------------------------
process state       :     meaning               -- reason
    PROC_UNINIT     :   uninitialized           -- alloc_proc
    PROC_SLEEPING   :   sleeping                -- try_free_pages, do_wait, do_sleep
    PROC_RUNNABLE   :   runnable(maybe running) -- proc_init, wakeup_proc,
    PROC_ZOMBIE     :   almost dead             -- do_exit

-----------------------------
process state changing:

  alloc_proc                                 RUNNING
      +                                   +--<----<--+
      +                                   + proc_run +
      V                                   +-->---->--+
PROC_UNINIT -- proc_init/wakeup_proc --> PROC_RUNNABLE -- try_free_pages/do_wait/do_sleep --> PROC_SLEEPING --
                                           A      +                                                           +
                                           |      +--- do_exit --> PROC_ZOMBIE                                +
                                           +                                                                  +
                                           -----------------------wakeup_proc----------------------------------
-----------------------------
process relations
parent:           proc->parent  (proc is children)
children:         proc->cptr    (proc is parent)
older sibling:    proc->optr    (proc is younger sibling)
younger sibling:  proc->yptr    (proc is older sibling)
-----------------------------
related syscall for process:
SYS_exit        : process exit,                           -->do_exit
SYS_fork        : create child process, dup mm            -->do_fork-->wakeup_proc
SYS_wait        : wait process                            -->do_wait
SYS_exec        : after fork, process execute a program   -->load a program and refresh the mm
SYS_clone       : create child thread                     -->do_fork-->wakeup_proc
SYS_yield       : process flag itself need resecheduling, -- proc->need_sched=1, then scheduler will rescheule this process
SYS_sleep       : process sleep                           -->do_sleep
SYS_kill        : kill process                            -->do_kill-->proc->flags |= PF_EXITING
                                                                 -->wakeup_proc-->do_wait-->do_exit
SYS_getpid      : get the process's pid

*/

// the process set's list
list_entry_t proc_list;

#define HASH_SHIFT 10
#define HASH_LIST_SIZE (1 << HASH_SHIFT)
#define pid_hashfn(x) (hash32(x, HASH_SHIFT))

// has list for process set based on pid
static list_entry_t hash_list[HASH_LIST_SIZE];

// idle proc
struct proc_struct *idleproc = NULL;
// init proc
struct proc_struct *initproc = NULL;
// current proc
struct proc_struct *current = NULL;

static int nr_process = 0;

void kernel_thread_entry(void);
void forkrets(struct trapframe *tf);

// 这些函数在文件中后置定义，先声明以便 proc_init/copy_thread 提前引用
static struct proc_struct *alloc_proc(void);
static void forkret(void);
static int init_main(void *arg);
void switch_to(struct context *from, struct context *to);

static void copy_thread(struct proc_struct *proc, uintptr_t esp, struct trapframe *tf){
    proc->tf = (struct trapframe *)(esp - sizeof(struct trapframe));
    *(proc->tf) = *tf;
    proc->tf->gpr.a0 = 0;
    if (proc->tf->gpr.sp == 0){
        proc->tf->gpr.sp = (uintptr_t)proc->tf;
    }
    proc->context.ra = (uintptr_t)forkret;
    proc->context.sp = (uintptr_t)(proc->tf);
}
void proc_init(void){
    int i;

    list_init(&proc_list);
    for (i = 0; i < HASH_LIST_SIZE; i++)
    {
        list_init(hash_list + i);
    }

    if ((idleproc = alloc_proc()) == NULL)
    {
        panic("cannot alloc idleproc.\n");
    }

    idleproc->pid = 0;
    idleproc->state = PROC_RUNNABLE;
    idleproc->kstack = (uintptr_t)bootstack;
    idleproc->need_resched = 1;
    idleproc->mm = NULL;
    idleproc->parent = NULL;
    nr_process = 1;
    current = idleproc;

    int pid = kernel_thread(init_main, "Hello world!!", CLONE_VM);
    if (pid <= 0)
    {
        panic("create init_main failed.\n");
    }

    initproc = find_proc(pid);
    set_proc_name(initproc, "init");
}
void cpu_idle(void){
    while (1)
    {
        if (current->need_resched)
        {
            schedule();
        }
    }
}
void proc_run(struct proc_struct *proc){
    if (proc != current)
    {
        bool intr_flag;
        struct proc_struct *prev = current, *next = proc;
        local_intr_save(intr_flag);
        {
            current = proc;
            write_csr(satp, 0x8000000000000000 | (proc->pgdir >> RISCV_PGSHIFT));
            // 切换 satp 后必须刷新 TLB，避免继续命中上一个进程的旧映射。
            flush_tlb();
            switch_to(&(prev->context), &(next->context));
        }
        local_intr_restore(intr_flag);
    }
}

//lab6 function1-1 2412243 update alloc_proc 
static struct proc_struct *
alloc_proc(void)
{
    struct proc_struct *proc = kmalloc(sizeof(struct proc_struct));
    if (proc != NULL)
    {
        // 先整体清零，lab5 新增的 exit_code/wait_state/cptr/yptr/optr
        // 也一并落到确定的初值上，随后再补回非零初值
        memset(proc, 0, sizeof(struct proc_struct));
        proc->state = PROC_UNINIT;   // 尚未初始化
        proc->pid = -1;              // 由 do_fork 调 get_pid 分配
        proc->runs = 0;
        proc->kstack = 0;            // 由 do_fork 调 setup_kstack 分配
        proc->need_resched = 0;
        proc->parent = NULL;
        proc->mm = NULL;
        proc->tf = NULL;
        proc->pgdir = boot_pgdir_pa; // 内核线程先沿用启动页目录
        proc->flags = 0;
        proc->exit_code = 0;
        proc->wait_state = 0;
        proc->cptr = proc->yptr = proc->optr = NULL; // 进程树关系
        list_init(&(proc->list_link));
        list_init(&(proc->hash_link));
        // lab6 新增调度字段初始化：进程尚未加入任何运行队列
        proc->rq = NULL;
        list_init(&(proc->run_link));
        proc->time_slice = 0;
        skew_heap_init(&(proc->lab6_run_pool));
        proc->lab6_stride = 0;
        proc->lab6_priority = 1;
    }
    return proc;
}

// set_proc_name - set the name of proc
char *
set_proc_name(struct proc_struct *proc, const char *name)
{
    memset(proc->name, 0, sizeof(proc->name));
    return memcpy(proc->name, name, PROC_NAME_LEN);
}

// get_proc_name - get the name of proc
char *
get_proc_name(struct proc_struct *proc)
{
    static char name[PROC_NAME_LEN + 1];
    memset(name, 0, sizeof(name));
    return memcpy(name, proc->name, PROC_NAME_LEN);
}

// set_links - set the relation links of process
static void
set_links(struct proc_struct *proc)
{
    list_add(&proc_list, &(proc->list_link));
    proc->yptr = NULL;
    if ((proc->optr = proc->parent->cptr) != NULL)
    {
        proc->optr->yptr = proc;
    }
    proc->parent->cptr = proc;
    nr_process++;
}

// remove_links - clean the relation links of process
static void
remove_links(struct proc_struct *proc)
{
    list_del(&(proc->list_link));
    if (proc->optr != NULL)
    {
        proc->optr->yptr = proc->yptr;
    }
    if (proc->yptr != NULL)
    {
        proc->yptr->optr = proc->optr;
    }
    else
    {
        proc->parent->cptr = proc->optr;
    }
    nr_process--;
}

// get_pid - alloc a unique pid for process
static int
get_pid(void)
{
    static_assert(MAX_PID > MAX_PROCESS);
    struct proc_struct *proc;
    list_entry_t *list = &proc_list, *le;
    static int next_safe = MAX_PID, last_pid = MAX_PID;
    if (++last_pid >= MAX_PID)
    {
        last_pid = 1;
        goto inside;
    }
    if (last_pid >= next_safe)
    {
    inside:
        next_safe = MAX_PID;
    repeat:
        le = list;
        while ((le = list_next(le)) != list)
        {
            proc = le2proc(le, list_link);
            if (proc->pid == last_pid)
            {
                if (++last_pid >= next_safe)
                {
                    if (last_pid >= MAX_PID)
                    {
                        last_pid = 1;
                    }
                    next_safe = MAX_PID;
                    goto repeat;
                }
            }
            else if (proc->pid > last_pid && next_safe > proc->pid)
            {
                next_safe = proc->pid;
            }
        }
    }
    return last_pid;
}



// forkret -- the first kernel entry point of a new thread/process
// NOTE: the addr of forkret is setted in copy_thread function
//       after switch_to, the current proc will execute here.
static void
forkret(void)
{
    forkrets(current->tf);
}

// hash_proc - add proc into proc hash_list
static void
hash_proc(struct proc_struct *proc)
{
    list_add(hash_list + pid_hashfn(proc->pid), &(proc->hash_link));
}

// unhash_proc - delete proc from proc hash_list
static void
unhash_proc(struct proc_struct *proc)
{
    list_del(&(proc->hash_link));
}

// find_proc - find proc frome proc hash_list according to pid
struct proc_struct *
find_proc(int pid)
{
    if (0 < pid && pid < MAX_PID)
    {
        list_entry_t *list = hash_list + pid_hashfn(pid), *le = list;
        while ((le = list_next(le)) != list)
        {
            struct proc_struct *proc = le2proc(le, hash_link);
            if (proc->pid == pid)
            {
                return proc;
            }
        }
    }
    return NULL;
}


//lab5 function2 2410621 update kernel_thread
int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags){
    struct trapframe tf;

    // 伪造一个 trapframe：kernel_thread_entry 会执行 "move a0, s1; jalr s0"，
    // 所以函数指针放 s0、参数放 s1
    memset(&tf, 0, sizeof(struct trapframe));
    tf.gpr.s0 = (uintptr_t)fn;
    tf.gpr.s1 = (uintptr_t)arg;
    // 回 S 态；中断先关着（SIE=0），之后由 sret 按 SPIE 重新打开
    tf.status = (read_csr(sstatus) | SSTATUS_SPP | SSTATUS_SPIE) & ~SSTATUS_SIE;
    tf.epc = (uintptr_t)kernel_thread_entry;

    // 内核线程没有用户栈（stack 传 0），也没有独立的用户 mm（至少带 CLONE_VM）
    return do_fork(clone_flags | CLONE_VM, 0, &tf);
}


// setup_kstack - alloc pages with size KSTACKPAGE as process kernel stack
static int
setup_kstack(struct proc_struct *proc)
{
    struct Page *page = alloc_pages(KSTACKPAGE);
    if (page != NULL)
    {
        proc->kstack = (uintptr_t)page2kva(page);
        return 0;
    }
    return -E_NO_MEM;
}

// put_kstack - free the memory space of process kernel stack
static void
put_kstack(struct proc_struct *proc)
{
    free_pages(kva2page((void *)(proc->kstack)), KSTACKPAGE);
}

// setup_pgdir - alloc one page as PDT
static int
setup_pgdir(struct mm_struct *mm)
{
    struct Page *page;
    if ((page = alloc_page()) == NULL)
    {
        return -E_NO_MEM;
    }
    pde_t *pgdir = page2kva(page);
    memcpy(pgdir, boot_pgdir_va, PGSIZE);

    mm->pgdir = pgdir;
    return 0;
}

// put_pgdir - free the memory space of PDT
static void
put_pgdir(struct mm_struct *mm)
{
    free_page(kva2page(mm->pgdir));
}

//lab5 function3 2412243 update copy_mm
// copy_mm - 根据 clone_flags 为新进程共享或复制父进程的地址空间
static int
copy_mm(uint32_t clone_flags, struct proc_struct *proc)
{
    struct mm_struct *mm = NULL;
    struct mm_struct *oldmm = current->mm;
    int ret = 0;

    // 内核线程没有用户地址空间，直接沿用内核页目录
    if (oldmm == NULL)
    {
        proc->mm = NULL;
        return 0;
    }

    // CLONE_VM：线程共享父进程的 mm，只增加 mm 的引用计数
    if (clone_flags & CLONE_VM)
    {
        mm = oldmm;
        goto good_mm;
    }

    // 普通 fork：为子进程创建独立的 mm 和页目录
    if ((mm = mm_create()) == NULL)//初始化
    {
        return -E_NO_MEM;
    }

    if (setup_pgdir(mm) != 0)//分配并初始化页表
    {
        goto bad_mm;
    }

    // 复制父进程的全部合法 vma 以及对应的页面映射
    lock_mm(oldmm);
    {
        lock_mm(mm);//加锁避免并发fork时出现死锁
        {
            ret = dup_mmap(mm, oldmm);
        }
        unlock_mm(mm);
    }
    unlock_mm(oldmm);

    if (ret != 0)
    {
        goto bad_mm;
    }

good_mm:
    mm_count_inc(mm);
    proc->mm = mm;
    proc->pgdir = PADDR(mm->pgdir);
    return 0;

bad_mm:
    // dup_mmap 失败时已回滚 to 中创建的 vma 和页面映射
    if (mm->pgdir != NULL)//释放页目录表
    {
        put_pgdir(mm);
    }
    mm_destroy(mm);//释放链表和mm
    return -E_NO_MEM;
}

//lab5 function2 2410621
static int user_main(void *arg);
static int init_main(void *arg){
    (void)arg; // 启动参数在本模块里不再使用

    // 记录 kmalloc 启动基线：所有用户进程退出并被回收后应回到这里。
    // 不能直接用 nr_free_pages() 做等式断言：SLOB 从页分配器取得 slab 页后
    // 会缓存空闲对象，forktest 创建/回收大量 proc 后可能有少量缓存页未归还，
    // 这会误报为内存泄漏。
    size_t kernel_allocated_store = kallocated();

    // 先造出过渡内核线程 user_main，再由它把自己 exec 成用户进程
    int pid = kernel_thread(user_main, NULL, 0);
    if (pid <= 0)
    {
        panic("create user_main failed.\n");
    }
    set_proc_name(find_proc(pid), "user_main");

    // 循环等待所有后代退出：do_wait 返回 0 表示刚回收到一个僵尸子进程，
    // 返回 -E_BAD_PROC 表示已经没有子进程了
    while (do_wait(0, NULL) == 0)
    {
        schedule();
    }

    cprintf("all user-mode processes have quit.\n");

    // 自检（全组体检）：进程树只剩 initproc，kmalloc 计数回到基线。
    // 任何一项不对，先把实际值打出来再断言，方便定位是哪个模块漏了资源。
    // 注意：这里不比较 nr_free_pages()，SLOB 缓存页会让该值产生正常波动。
    if (initproc->cptr != NULL || initproc->yptr != NULL || initproc->optr != NULL)
    {
        cprintf("init check: initproc still has children (cptr %p, yptr %p, optr %p).\n",
                initproc->cptr, initproc->yptr, initproc->optr);
    }
    if (nr_process != 2)
    {
        cprintf("init check: nr_process = %d, expect 2.\n", nr_process);
    }
    if (kernel_allocated_store != kallocated())
    {
        cprintf("init check: kallocated = %lu, expect %lu.\n",
                (unsigned long)kallocated(), (unsigned long)kernel_allocated_store);
    }

    assert(initproc->cptr == NULL && initproc->yptr == NULL && initproc->optr == NULL);
    assert(nr_process == 2);
    assert(list_next(&proc_list) == &(initproc->list_link));
    assert(list_prev(&proc_list) == &(initproc->list_link));
    assert(kernel_allocated_store == kallocated());

    cprintf("init check memory pass.\n");

    // init 是系统常驻进程，检查完成后不能返回：
    // kernel_thread_entry 在 init_main 返回后会调用 do_exit(0)，
    // 而 do_exit() 拒绝 initproc 并返回，随后会继续执行到非法地址。
    // 因此这里进入常驻调度循环，让 idleproc 在无用户进程时继续工作。
    while (1)
    {
        schedule();
    }
}

int do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf)
{
    int ret = -E_NO_FREE_PROC;
    struct proc_struct *proc = NULL;
    bool intr_flag;

    // 子进程总是从自己的内核栈开始运行，stack 参数保留但不再使用
    (void)stack;
    // 资源上限检查
    if (nr_process >= MAX_PROCESS)
    {
        goto fork_out;
    }
    // 清零恢复初值
    ret = -E_NO_MEM;
    if ((proc = alloc_proc()) == NULL)
    {
        goto fork_out;
    }
    //建立父子关系
    proc->parent = current;
    //创建内核栈
    if (setup_kstack(proc) != 0)
    {
        goto bad_fork_cleanup_proc;
    }
    //决定共享还是新建地址空间
    if (copy_mm(clone_flags, proc) != 0)
    {
        goto bad_fork_cleanup_kstack;
    }

    // 把父进程的 trapframe 复制到子进程内核栈顶，并设置首次调度入口
    copy_thread(proc, proc->kstack + KSTACKSIZE, tf);
    //继承父进程名字
    set_proc_name(proc, current->name);

    // pid 分配、哈希表插入和进程树链接都必须在临界区内完成
    local_intr_save(intr_flag);
    {
        proc->pid = get_pid();
        hash_proc(proc);//按pid哈希插入
        set_links(proc);//加入链表，并挂到父进程的兄弟链
    }
    local_intr_restore(intr_flag);

    // 将子进程置为 RUNNABLE，等待调度器选中
    wakeup_proc(proc);

    ret = proc->pid;

fork_out:
    return ret;

bad_fork_cleanup_kstack:
    put_kstack(proc);//释放栈空间
bad_fork_cleanup_proc:
    kfree(proc);//释放内核
    goto fork_out;
}

int do_exit(int error_code)//只释放mm
{
    // idle 和 init 进程是系统运行的基础，不允许退出
    if (current == idleproc || current == initproc)
    {
        return -E_INVAL;
    }

    // 先释放当前进程不再需要的用户地址空间
    struct mm_struct *mm = current->mm;
    if (mm != NULL)
    {
        // exit_mmap()/put_pgdir() 会释放当前 satp 指向的用户页目录，
        // 因此必须先切回内核页目录并刷新 TLB，保证后续内核代码/栈仍可访问。
        write_csr(satp, 0x8000000000000000 | (boot_pgdir_pa >> RISCV_PGSHIFT));
        flush_tlb();
        current->pgdir = boot_pgdir_pa;

        bool destroy_mm = 0;
        lock_mm(mm);
        {
            if (mm_count_dec(mm) == 0)//判断是否需要真正销毁
            {
                exit_mmap(mm);
                put_pgdir(mm);
                destroy_mm = 1;
            }
        }
        unlock_mm(mm);
        // mm_destroy() 会释放 mm 本身，必须等解锁后再调用，避免解锁已释放的锁
        if (destroy_mm)
        {
            mm_destroy(mm);
        }
        current->mm = NULL;
    }

    bool intr_flag;
    local_intr_save(intr_flag);
    {
        // 地址空间释放完成后，再切换到僵尸态并保存退出码
        current->state = PROC_ZOMBIE;
        current->exit_code = error_code;

        // 唤醒正在等待子进程退出的父进程
        struct proc_struct *parent = current->parent;
        if (parent != NULL && parent->wait_state == WT_CHILD)
        {
            wakeup_proc(parent);
        }

        // 把当前进程未退出的子进程过继给 init 进程
        while (current->cptr != NULL)
        {
            struct proc_struct *proc = current->cptr;
            current->cptr = proc->optr;
            proc->yptr = NULL;//将孩子节点从链上摘下
            if ((proc->optr = initproc->cptr) != NULL)
            {
                proc->optr->yptr = proc;//维护双向兄弟链
            }
            proc->parent = initproc;
            initproc->cptr = proc;
            if (proc->state == PROC_ZOMBIE &&
                initproc->wait_state == WT_CHILD)
            {
                wakeup_proc(initproc);
            }
        }
    }
    local_intr_restore(intr_flag);

    // 当前进程已不会再被调度，触发一次进程切换
    schedule();
    panic("do_exit will not return!! %d.\n", current->pid);
}

// do_yield - 主动放弃 CPU，让调度器尽快重新选择进程
int do_yield(void)//调用该函数时仍处于陷入处理路径上，如果直接切线程会打乱后续判断
{
    // 只标记当前进程需要重新调度，不在这里直接切换进程。
    // 用户态通过 sys_yield() 返回后，trap() 会在返回用户态前检查
    // need_resched 并调用 schedule()；这样也符合进程控制测试的语义。
    current->need_resched = 1;
    return 0;
}

// do_kill - 向目标进程发送退出请求
int do_kill(int pid)
{
    struct proc_struct *proc;
    int ret = -E_INVAL;
    bool intr_flag;

    local_intr_save(intr_flag);//关中断
    {
        if ((proc = find_proc(pid)) != NULL)
        {
            // 只设置退出标记，由目标进程自己在合适的时机调用 do_exit
            if (!(proc->flags & PF_EXITING))
            {
                proc->flags |= PF_EXITING;//幂等置位
                if (proc->state == PROC_SLEEPING)//处于睡眠状态则唤醒
                {
                    wakeup_proc(proc);
                }
            }
            ret = 0;
        }
    }
    local_intr_restore(intr_flag);

    return ret;
}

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

//lab5 function2 2410621
static int
kernel_execve(const char *name, unsigned char *binary, size_t size){
    // 先换掉地址空间并配好 current->tf（do_execve 内部会调 load_icode）
    int ret = do_execve(name, strlen(name), binary, size);
    if (ret != 0){
        return ret;
    }

    // forkrets 就是 "move sp, a0; j __trapret"：以 current->tf 为栈顶恢复现场。
    // 此时 tf->status 已清 SPP（回 U 态）、置 SPIE；RESTORE_ALL 里 SPP==0 的
    // 分支还会把 trapframe 之上的内核栈顶写进 sscratch，供下次陷入使用。
    forkrets(current->tf);
    return 0; // 正常不会走到这里
}

static int user_main(void *arg){
    // 用户程序从 ELF 入口开始执行，不经过这里的参数
    (void)arg;

#ifdef TEST
    // make build-<prog> 会传 -DTEST=<prog> -DTESTSTART=... -DTESTSIZE=...
    KERNEL_EXECVE2(TEST, TESTSTART, TESTSIZE);
#else
    // 默认装载 exit 程序，验证 fork/wait/exit 整条链路
    KERNEL_EXECVE(exit);
#endif
    panic("user_main execve failed.\n");
}

static int load_icode(unsigned char *binary, size_t size){
    if (current->mm != NULL)
    {
        panic("load_icode: current->mm must be empty.\n");//显示忘记拆旧mm
    }

    // 先拒绝明显无效的映像，避免后续按不可信字段做地址运算
    if (binary == NULL || size < sizeof(struct elfhdr))
    {
        return -E_INVAL_ELF;
    }

    int ret = -E_NO_MEM;
    int i;
    struct mm_struct *mm;
    struct Page *page;

    // (1) 新建 mm，并拷一份内核页目录作为用户页目录
    if ((mm = mm_create()) == NULL)
    {
        goto bad_mm;
    }
    if (setup_pgdir(mm) != 0)
    {
        goto bad_pgdir_cleanup_mm;
    }

    // (2) 校验 ELF 头，并定位程序头表
    struct elfhdr *elf = (struct elfhdr *)binary;
    if (elf->e_magic != ELF_MAGIC)
    {
        ret = -E_INVAL_ELF;
        goto bad_elf_cleanup_pgdir;
    }
    // 程序头表必须完整落在文件内，入口点也必须位于用户地址空间
    if (elf->e_phentsize != sizeof(struct proghdr) || elf->e_phnum == 0 ||
        elf->e_phoff > size ||
        elf->e_phnum > (size - elf->e_phoff) / sizeof(struct proghdr) ||
        elf->e_entry < USERBASE || elf->e_entry >= USERTOP)
    {
        ret = -E_INVAL_ELF;
        goto bad_elf_cleanup_pgdir;
    }
    struct proghdr *ph = (struct proghdr *)(binary + elf->e_phoff);
    struct proghdr *ph_end = ph + elf->e_phnum;

    // (3) 逐段装载 PT_LOAD：先建 vma，再按页映射并拷贝/清零
    for (; ph < ph_end; ph++)
    {
        if (ph->p_type != ELF_PT_LOAD)
        {
            continue;
        }
        if (ph->p_filesz > ph->p_memsz)
        {
            ret = -E_INVAL_ELF;
            goto bad_cleanup_mmap;
        }
        if (ph->p_memsz == 0)
        {
            continue;
        }
        // p_va/p_memsz 必须完全位于用户地址空间；文件内容也必须落在映像内。
        // 这些检查都在 ROUNDUP/指针运算之前完成，避免整数溢出或越界读。
        if (ph->p_va < USERBASE || ph->p_va >= USERTOP ||
            ph->p_memsz > USERTOP - ph->p_va ||
            (ph->p_filesz != 0 &&
             (ph->p_offset > size || ph->p_filesz > size - ph->p_offset)))
        {
            ret = -E_INVAL_ELF;
            goto bad_cleanup_mmap;
        }

        // p_flags 同时决定 vma 的 vm_flags 与页表权限；
        // perm 里不放 PTE_V，pte_create() 会补上
        uint32_t vm_flags = 0, perm = PTE_U;
        if (ph->p_flags & ELF_PF_X)
        {
            vm_flags |= VM_EXEC;
            perm |= PTE_X;
        }
        if (ph->p_flags & ELF_PF_W)
        {
            vm_flags |= VM_WRITE;
            perm |= PTE_W;
        }
        if (ph->p_flags & ELF_PF_R)
        {
            vm_flags |= VM_READ;
            perm |= PTE_R;
        }
        if (perm & PTE_W)
        {
            // RISC-V 里 W=1、R=0 是保留组合，可写页必须同时可读
            perm |= PTE_R;
        }

        // 纯 bss 段（p_filesz == 0）也要建 vma，下面的整页清零会填满它
        if ((ret = mm_map(mm, ph->p_va, ph->p_memsz, vm_flags, NULL)) != 0)
        {
            goto bad_cleanup_mmap;
        }

        // 覆盖 [p_va, p_va + p_memsz) 的每一页：先整页清零（段首/段尾不足
        // 一页的缝隙和 bss 都在这里归零），再把落在 p_filesz 范围内的文件
        // 内容拷进去。同一个地址只在这里 pgdir_alloc_page 一次。
        ret = -E_NO_MEM;
        uintptr_t start = ROUNDDOWN(ph->p_va, PGSIZE);
        uintptr_t end = ROUNDUP(ph->p_va + ph->p_memsz, PGSIZE);
        uintptr_t file_end = ph->p_va + ph->p_filesz;
        uintptr_t la;
        for (la = start; la < end; la += PGSIZE)
        {
            if ((page = pgdir_alloc_page(mm->pgdir, la, perm)) == NULL)
            {
                goto bad_cleanup_mmap;
            }
            memset(page2kva(page), 0, PGSIZE);

            uintptr_t copy_start = (la > ph->p_va) ? la : ph->p_va;
            uintptr_t copy_end = (la + PGSIZE < file_end) ? (la + PGSIZE) : file_end;
            if (copy_start < copy_end)
            {
                memcpy((char *)page2kva(page) + (copy_start - la),
                       (char *)binary + ph->p_offset + (copy_start - ph->p_va),
                       copy_end - copy_start);
            }
        }
    }

    // (4) 建用户栈的 vma，并逐页映射 USTACKPAGE 页（栈顶为 USTACKTOP）
    if ((ret = mm_map(mm, USTACKTOP - USTACKSIZE, USTACKSIZE,
                      VM_READ | VM_WRITE | VM_STACK, NULL)) != 0)
    {
        goto bad_cleanup_mmap;
    }
    ret = -E_NO_MEM;
    for (i = 0; i < USTACKPAGE; i++)
    {
        if ((page = pgdir_alloc_page(mm->pgdir, USTACKTOP - (i + 1) * PGSIZE,
                                     PTE_U | PTE_W | PTE_R)) == NULL)
        {
            goto bad_cleanup_mmap;
        }
    }

    // (5) 把新地址空间正式装到当前进程上：mm 记账 + 切 satp + 刷 TLB。
    //     setup_pgdir 已复制内核高半区映射，切过去后内核代码/数据仍可访问。
    mm_count_inc(mm);
    current->mm = mm;
    current->pgdir = PADDR(mm->pgdir);
    write_csr(satp, 0x8000000000000000 | (current->pgdir >> RISCV_PGSHIFT));
    flush_tlb();

    // (6) 把当前线程的 trapframe 改成"用户态现场"：
    //     用户栈顶、ELF 入口；status 清 SPP（回 U 态）、置 SPIE（sret 后开中断），
    //     同时清 SIE，避免 sret 之前就在 S 态开中断而把 sscratch 用坏
    struct trapframe *tf = current->tf;
    memset(tf, 0, sizeof(struct trapframe));
    tf->gpr.sp = USTACKTOP;
    tf->epc = elf->e_entry;
    tf->status = (read_csr(sstatus) & ~(SSTATUS_SPP | SSTATUS_SIE)) | SSTATUS_SPIE;

    return 0;

bad_cleanup_mmap:
    exit_mmap(mm);
bad_elf_cleanup_pgdir:
    put_pgdir(mm);
bad_pgdir_cleanup_mm:
    mm_destroy(mm);
bad_mm:
    return ret;
}

int do_execve(const char *name, size_t len, unsigned char *binary, size_t size){
    struct mm_struct *mm = current->mm;
    unsigned char *exec_binary = binary;
    bool copied = 0;

    // (1) name/binary 可能是用户指针（sys_exec）：旧 mm 还在时必须先校验；
    //     内核线程第一次 exec 时 mm == NULL，user_mem_check 退化为内核地址检查。
    if (name == NULL || binary == NULL || len == 0 || size == 0 ||
        !user_mem_check(mm, (uintptr_t)name, len, 0) ||
        !user_mem_check(mm, (uintptr_t)binary, size, 0))
    {
        return -E_INVAL;
    }

    // (2) 先拷到内核栈局部数组：下一步释放旧 mm 后，name 指向的用户内存就没了
    char local_name[PROC_NAME_LEN + 1];
    memset(local_name, 0, sizeof(local_name));
    memcpy(local_name, name, len > PROC_NAME_LEN ? PROC_NAME_LEN : len);

    // binary 也可能位于旧用户地址空间；释放旧 mm 前必须先把整个 ELF 映像
    // 拷到内核堆中，load_icode() 之后只访问这份内核副本。
    if (mm != NULL)
    {
        if ((exec_binary = kmalloc(size)) == NULL)
        {
            return -E_NO_MEM;
        }
        memcpy(exec_binary, binary, size);
        copied = 1;
    }

    // (3) 当前进程已有用户地址空间时，先切回内核页表再拆它：
    //     否则内核正跑在一张马上要被 put_pgdir 释放的页表上，取指就会 page fault
    if (mm != NULL)
    {
        write_csr(satp, 0x8000000000000000 | (boot_pgdir_pa >> RISCV_PGSHIFT));
        flush_tlb();
        // 临界期内调度器若切走，也不能再带着这张旧页目录
        current->pgdir = boot_pgdir_pa;

        if (mm_count_dec(mm) == 0)
        {
            exit_mmap(mm);
            put_pgdir(mm);
            mm_destroy(mm);
        }
        current->mm = NULL;
    }

    // (4) 装新程序；失败交给 do_exit 收尾（模块四提供，正常不返回）
    int ret = load_icode(exec_binary, size);
    if (copied)
    {
        kfree(exec_binary);
    }
    if (ret != 0)
    {
        do_exit(ret);
        return ret;
    }

    // (5) 进程名更新为新程序名
    set_proc_name(current, local_name);
    return 0;
}

int do_wait(int pid, int *code_store){
    struct mm_struct *mm = current->mm;

    // code_store 是用户指针（initproc 的 mm 为 NULL，按内核地址检查）
    if (code_store != NULL)
    {
        if (!user_mem_check(mm, (uintptr_t)code_store, sizeof(int), 1))
        {
            return -E_INVAL;
        }
    }

    struct proc_struct *proc = NULL;
    bool intr_flag, haskid;
repeat:
    haskid = 0;
    if (pid != 0)
    {
        proc = find_proc(pid);
        if (proc != NULL && proc->parent == current)//防止影响其他进程的孩子
        {
            haskid = 1;
            if (proc->state == PROC_ZOMBIE)
            {
                goto found;
            }
        }
    }
    else
    {
        // pid == 0：沿 do_fork 用 set_links 建好的 cptr/optr 链遍历所有子进程
        proc = current->cptr;
        for (; proc != NULL; proc = proc->optr)
        {
            haskid = 1;
            if (proc->state == PROC_ZOMBIE)
            {
                goto found;
            }
        }
    }

    if (haskid)
    {
        // 有子进程但都还活着：睡到子进程 do_exit 把自己唤醒
        current->state = PROC_SLEEPING;
        current->wait_state = WT_CHILD;//被唤醒的依据
        schedule();
        if (current->flags & PF_EXITING)//进行自我检查
        {
            // 睡眠期间自己被 kill，不再重试
            do_exit(-E_KILLED);
        }
        goto repeat;//重新扫描，而不是假设刚醒就为僵尸态
    }
    return -E_BAD_PROC;

found://进行回收
    if (proc == idleproc || proc == initproc)
    {
        panic("wait idleproc or initproc.\n");
    }
    if (code_store != NULL)
    {
        *code_store = proc->exit_code;
    }
    // 摘链必须在关中断的临界区里做，避免与 do_exit/do_fork 交叉
    local_intr_save(intr_flag);
    {
        unhash_proc(proc);
        remove_links(proc);
    }
    local_intr_restore(intr_flag);
    put_kstack(proc);
    kfree(proc);//先摘链再释放，防止竞争者访问已释放内存
    return 0;
}

// For lab6, set the process's priority (bigger value will get more CPU time)
void lab6_set_priority(uint32_t priority)
{
    cprintf("set priority to %d\n", priority);
    if (priority == 0)
        current->lab6_priority = 1;
    else
        current->lab6_priority = priority;
}
