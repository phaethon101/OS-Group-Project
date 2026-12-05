# Lab5 模块二 Prompt

> 模块：创建并加载第一个用户进程（`kern/process/proc.c` 的 8 个函数）
> 来源：本目录 `模块二_prompt.md`（原样保留）
> 说明：四段式完整 prompt，正文原文照录；实现效果见 `组员版_验证报告.md`。

<!-- 草稿 v1：lab5 模块二（创建并加载第一个用户进程）。
     口径：P0（lab2/3/4 代码迁移）已由我方完成，不写进本 prompt；本 prompt 只要求模块二的 8 个函数。
     目标：模块二语义正确，最终联调目标为 hello 跑通。 -->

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
