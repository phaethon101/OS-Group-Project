<!-- 草稿 v1：Lab5 Challenge 1（COW）
     口径：vma VM_WRITE + PTE 缺 W 作为 COW 判定；不新增 PTE 位/Page 标志；
     要一个可复现的 dirtycow 错误用例（放在 cowtest.c 的 COW_RACE_DEMO 分支，不新增 cowrace.c）；
     保留 copy_range 的 share=0 旧路径。 -->

[PROMPT]

**任务**：在 `lab5_组员版/lab5` 上实现 **Copy-on-Write（COW）**：`fork` 时父子共享用户物理页并置为只读，任一进程写共享页时触发 page fault，由内核复制出新页、恢复可写；同时提供一个可复现的、模拟 dirtycow 类竞态的错误用例。

需要完成：

1. `kern/mm/vmm.h`：新增 `int do_pgfault(struct mm_struct *mm, uint32_t error_code, uintptr_t addr);` 声明。
2. `kern/trap/trap.c`：`exception_handler()` 增加 `CAUSE_LOAD_PAGE_FAULT` 与 `CAUSE_STORE_PAGE_FAULT` 分支，构造 `error_code` 后调用 `do_pgfault()`；**不要改 `tf->epc`**，让 `sret` 回去重试同一条指令。
3. `kern/mm/vmm.c`：实现 `do_pgfault()`（COW 的快速路径/复制路径/错误路径），并加 `static int cow_copy_page(...)` 辅助函数；`dup_mmap()` 中普通 fork 改为调用 `copy_range(..., share=1)`。
4. `kern/mm/pmm.c`：`copy_range()` 的 `share=1` 分支改为 COW 语义——子进程用 `perm & ~PTE_W` 建立共享映射，同时把父进程对应 PTE 的 `PTE_W` 清掉并 `tlb_invalidate()`；`share=0` 的原全量复制路径保留。
5. 新增 `user/cowtest.c`：COW 正确性测试；在同一文件里用 `#ifdef COW_RACE_DEMO` 提供 dirtycow 错误复现用例（不新增 `cowrace.c`）。
6. `do_pgfault()` 内用 `#ifdef COW_RACE_DEMO` 提供**故意错误**的演示路径（见 [SPECIFICATION] 第 6 节），用于复现“检查与复制不原子”导致的写穿透；正常构建不启用。

**操作要求**：必须在项目中修改真实文件，而不是只输出代码片段；只允许改上述 4 个内核文件 + 新增 `user/cowtest.c`；不要改动模块一/二/四的既有函数（`syscall.c`、`proc.c` 的模块二/四函数、`trap.c` 的 ecall/非法指令/断点分支）、`do_exit`/`do_yield`/`do_kill`、`tools/`、`Makefile`、`grade.sh`；不要手工注入 `test_lab5_*`；保留所有 `lab*` 注释与 `YOUR CODE` 字样；注释用中文，风格与文件内既有注释一致。

**输出要求**：直接改文件；以工程真实代码为准；完成后报告每个文件的改动点、COW 状态转换、dirtycow 复现结果与验证命令。

[RELY]

// [注] 以下为工程源码原文/节选；`// [注]` 行是我方说明。

// [注] 来源：kern/mm/vmm.h（mm/vma 结构与可借助的接口；`do_pgfault` 目前只有注释，没有声明）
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

struct vma_struct *find_vma(struct mm_struct *mm, uintptr_t addr);
int mm_map(struct mm_struct *mm, uintptr_t addr, size_t len, uint32_t vm_flags,
           struct vma_struct **vma_store);
int dup_mmap(struct mm_struct *to, struct mm_struct *from);
void exit_mmap(struct mm_struct *mm);
bool user_mem_check(struct mm_struct *mm, uintptr_t start, size_t len, bool write);
```

// [注] 来源：libs/riscv.h（缺页异常号；trapframe 里 tval 是出错地址）
```c
#define CAUSE_FETCH_PAGE_FAULT 0xc
#define CAUSE_LOAD_PAGE_FAULT  0xd
#define CAUSE_STORE_PAGE_FAULT 0xf
```

// [注] 来源：kern/trap/trap.h（trapframe：gpr / status / epc / tval / cause；SPP 在 status bit8）
```c
struct trapframe
{
    struct pushregs gpr;
    uintptr_t status;
    uintptr_t epc;
    uintptr_t tval;
    uintptr_t cause;
};
bool trap_in_kernel(struct trapframe *tf);   // (tf->status & SSTATUS_SPP) != 0
```

// [注] 来源：kern/mm/mmu.h（PTE 位；PTE_SOFT 保留未用；PTE_USER 用于从父 PTE 取权限）
```c
#define PTE_V 0x001
#define PTE_R 0x002
#define PTE_W 0x004
#define PTE_X 0x008
#define PTE_U 0x010
#define PTE_SOFT 0x300
#define PTE_USER (PTE_R | PTE_W | PTE_X | PTE_U | PTE_V)
```

// [注] 来源：kern/mm/pmm.h（页表项、页引用、页分配；page_insert 会对旧映射做 page_remove_pte）
```c
pte_t *get_pte(pde_t *pgdir, uintptr_t la, bool create);
int page_insert(pde_t *pgdir, struct Page *page, uintptr_t la, uint32_t perm);
void page_remove(pde_t *pgdir, uintptr_t la);
void tlb_invalidate(pde_t *pgdir, uintptr_t la);
struct Page *alloc_page(void);   // 宏：alloc_pages(1)
void free_page(struct Page *page);
static inline void *page2kva(struct Page *page);
static inline struct Page *pte2page(pte_t pte);
static inline int page_ref(struct Page *page);
static inline int page_ref_inc(struct Page *page);
static inline int page_ref_dec(struct Page *page);
```

// [注] 来源：kern/mm/pmm.c:409-467（当前 copy_range 全文；share 分支现在只是共享，没有清 W）
```c
int copy_range(pde_t *to, pde_t *from, uintptr_t start, uintptr_t end, bool share)
{
    assert(start % PGSIZE == 0 && end % PGSIZE == 0);
    assert(USER_ACCESS(start, end));

    uintptr_t addr = start;
    while (addr < end)
    {
        pte_t *ptep = get_pte(from, addr, 0);
        if (ptep == NULL)
        {
            addr = ROUNDDOWN(addr + PTSIZE, PTSIZE);
            continue;
        }
        if (*ptep & PTE_V)
        {
            uint32_t perm = (*ptep & PTE_USER);
            struct Page *page = pte2page(*ptep);
            if (share)
            {
                if (page_insert(to, page, addr, perm) != 0)
                {
                    goto bad_copy_range;
                }
            }
            else
            {
                struct Page *npage = alloc_page();
                if (npage == NULL) { goto bad_copy_range; }
                memcpy(page2kva(npage), page2kva(page), PGSIZE);
                if (page_insert(to, npage, addr, perm) != 0)
                {
                    free_page(npage);
                    goto bad_copy_range;
                }
            }
        }
        addr += PGSIZE;
    }
    return 0;

bad_copy_range:
    if (addr > start)
    {
        unmap_range(to, start, addr);
        exit_range(to, start, addr);
    }
    return -E_NO_MEM;
}
```

// [注] 来源：kern/mm/vmm.c:226 起（dup_mmap 当前调 share=0；失败清理 dup_mmap_cleanup）
```c
if (copy_range(to->pgdir, from->pgdir, vma->vm_start,
               vma->vm_end, 0) != 0)
{
    goto bad_dup_mmap;
}
```

// [注] 来源：kern/trap/trap.c:164 起（exception_handler 当前只处理 ecall/非法指令/断点；缺页会落到 default）
```c
void exception_handler(struct trapframe *tf)
{
    switch (tf->cause)
    {
    case CAUSE_USER_ECALL:
        tf->epc += 4;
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

// [注] 来源：kern/process/proc.h / proc.c（do_exit 可用于用户态缺页失败时杀掉进程）
```c
int do_exit(int error_code);
struct proc_struct *current;
```

// [注] 来源：user/libs/ulib.h / user/libs/stdio.c（写 cowtest 可用的 API；用户态 printf 走 sys_putc）
```c
void __noreturn exit(int error_code);
int fork(void);
int wait(void);
int waitpid(int pid, int *store);
void yield(void);
int getpid(void);
int cprintf(const char *fmt, ...);
```

// [注] 来源：Makefile（user/*.c 目录级 glob，新增 user/cowtest.c 会自动参与构建；build-<prog> 传 TEST 宏）
```make
USRCDIR += user
$(call add_files_cc,$(call listf_cc,$(USRCDIR)),uprog,$(UCFLAGS))
build-%: touch
    $(V)$(MAKE) $(MAKEOPTS) "DEFS+=-DTEST=$* -DTESTSTART=$(RUN_PREFIX)$*_out_start -DTESTSIZE=$(RUN_PREFIX)$*_out_size"
```

// [注] 用户程序链接脚本：`tools/user.ld` 静态链接到 0x800020；测试可直接用全局变量/数组。

[GUARANTEE]

必须实现/修改的接口：

```c
// 新增（vmm.h 声明，vmm.c 实现）
int do_pgfault(struct mm_struct *mm, uint32_t error_code, uintptr_t addr);

// 修改（增加缺页分支；epc 不改）
void exception_handler(struct trapframe *tf);

// 修改（share=1 的 COW 语义）
int copy_range(pde_t *to, pde_t *from, uintptr_t start, uintptr_t end, bool share);

// 修改（普通 fork 改 share=1）
int dup_mmap(struct mm_struct *to, struct mm_struct *from);
```

新增文件：`user/cowtest.c`（COW 正确性测试 + `#ifdef COW_RACE_DEMO` 的错误复现）。

允许增加：
- `vmm.c` 内的 `static` 辅助函数（如 `cow_copy_page`、`cow_restore_write`）；
- `copy_range` 内的局部变量/注释。

必须保持：
- `share=0` 的全量复制路径保留（可回退、可对比）；
- `trap.c` 的 ecall/非法指令/断点分支、`proc.c` 的模块二/四函数、`syscall.c`、`tools/`、`Makefile`、`grade.sh` 零改动；
- 所有 `lab*` 注释与既有函数签名不变。

明确禁止：
- 使用 `PTE_SOFT` 或新增 `Page.flags` 位作为 COW 标记（本任务选定 vma `VM_WRITE` + PTE 缺 `W`）；
- 在 page fault 分支里改 `tf->epc`（必须重试原指令）；
- 用 `share=0` 的“先复制再改权限”伪装 COW（必须真正共享物理页）；
- 改 `tools/`、`grade.sh`、`Makefile`，或手工注入 `test_lab5_*`；
- 在正常构建里启用 `COW_RACE_DEMO` 的故意错误路径。

[SPECIFICATION]

## do_pgfault

**Pre-Condition**：
- `mm` 是当前进程的地址空间；`addr` 是触发缺页的地址（`tf->tval`）；
- `error_code`：bit0 = 1 表示写（store），bit1 = 1 表示用户态；
- 该地址属于某个 vma，且页已经映射（COW 只处理已映射页，不做按需零页）。

**Post-Condition**：
- 成功返回 0：出错的指令可以重试；共享页已被复制或恢复为可写；
- 失败返回负错误码：由 `exception_handler` 决定杀进程或 panic。

**Case 1（写缺页，vma 可写，`page_ref == 1`）**：
- 直接把该 PTE 的 `PTE_W` 置 1，`tlb_invalidate(mm->pgdir, addr)`，返回 0；
- 不分配新页（只剩一个使用者，没必要复制）。

**Case 2（写缺页，vma 可写，`page_ref > 1`）**：
- `alloc_page()` 新页；把旧页内容 `memcpy` 到新页；
- 按 vma 的 `VM_READ/VM_WRITE/VM_EXEC` 生成 `perm`（含 `PTE_U`、`PTE_W`），`page_insert(mm->pgdir, npage, addr, perm)` 建立新映射（旧页引用会被 `page_remove_pte` 减一）；
- `tlb_invalidate`；返回 0。失败时 `free_page(npage)`，返回 `-E_NO_MEM`。

**Case 3（读缺页，vma 可读）**：
- 若 PTE 有效（只是被 COW 写成只读），读操作本来就不该 fault；若发生，直接返回 0 让指令重试（或按需恢复读权限）。

**Case 4（地址不在任何 vma / vma 不可写却发生写缺页 / PTE 无效）**：
- 返回 `-E_INVAL`；由调用者杀进程/panic。**不能**把代码段等真只读页也复制。

**Requirements**：
1. **不改 `tf->epc`**（与 ecall 的 `+4` 相反）；
2. `ref == 1` 的快速路径必须实现；
3. 复制与 `page_insert` 必须在 `local_intr_save/local_intr_restore` 临界区内完成，且以 `page_ref` 为唯一判据；
4. 只处理 `PTE_V=1` 的页；不实现 swap/按需调页。

## exception_handler（缺页分支）

**Pre-Condition**：`tf->cause` 为 `CAUSE_LOAD_PAGE_FAULT` 或 `CAUSE_STORE_PAGE_FAULT`；`tf->tval` 是出错地址。

**Post-Condition**：
- `do_pgfault()` 返回 0 → `epc` 不变，`sret` 重试；
- 返回负值 → 用户态（`!trap_in_kernel(tf)`）调用 `do_exit(-E_INVAL)`；内核态 `panic`（或打印 trapframe 后 panic）。

**Requirements**：
1. `error_code = (cause == CAUSE_STORE_PAGE_FAULT ? 1 : 0) | (trap_in_kernel(tf) ? 0 : 2)`；
2. 不修改 `epc`；
3. 不破坏原有 ecall/非法指令/断点分支。

## copy_range（share=1）

**Pre-Condition**：`to` 是子进程页目录，`from` 是父进程页目录；`[start,end)` 合法；`share=1` 表示 COW 共享。

**Post-Condition**：
- 子进程页表项映射到与父进程相同的物理页，`page_ref` +1；
- 对**原本可写**的页（父 PTE 有 `PTE_W`）：子 PTE 的 `PTE_W` 清掉（`perm & ~PTE_W`）；父 PTE 的 `PTE_W` 也清掉，并 `tlb_invalidate(from, addr)`；
- 对本来就只读的页（代码段）：保持只读共享，不改权限；
- `share=0` 的旧路径保持原样（全量复制、权限不变）。

**Requirements**：
1. 父子两侧都要清 W，不能只清子进程；
2. 清 W 后必须刷 TLB；
3. 失败回滚沿用 `bad_copy_range`（`unmap_range + exit_range`）。

## dup_mmap

- 普通 fork 分支调用 `copy_range(to->pgdir, from->pgdir, vma->vm_start, vma->vm_end, 1)`；
- `CLONE_VM` 分支不走 `dup_mmap`（共享整个 mm，不做 COW）；
- 失败清理逻辑不变。

## user/cowtest.c

**正常构建（`make build-cowtest`）**：

1. 父进程写一页为 `0x1111`，`fork`；
2. 子进程把该页改成 `0x2222`，`yield()` 若干次后检查自己看到 `0x2222`；`exit(0)`；
3. 父进程 `wait` 后检查自己仍看到 `0x1111`；
4. 父进程再把该页改成 `0x3333`，检查子进程的修改没有影响自己；
5. 多页/多次写/fork 后再 fork 各做一轮；
6. 每步用 `assert`（`ulib.h` 的宏），最后 `cprintf("cowtest pass.\n")`。

**`#ifdef COW_RACE_DEMO`（错误复现）**：

- 构造“检查与复制不原子”的窗口：父/子同时写同一共享页，内核的演示路径在复制前提前恢复 `PTE_W` 并 `schedule()`；
- 期望观察到：一方的写被另一方看到（或数据丢失/重复页），打印形如
  `dirtycow reproduced: parent sees child value 0x2222`；
- 该分支只用于演示，不要求退出码为 0；正常构建不定义此宏。

## 故意错误路径（`#ifdef COW_RACE_DEMO`，仅演示）

在 `do_pgfault` 的 Case 2 之前插入：

```c
#ifdef COW_RACE_DEMO
    /* 故意错误：在复制前把共享页恢复为可写，并让出 CPU，
     * 模拟 dirtycow 中“检查/复制不原子”的窗口。正常构建不编译。 */
    *ptep |= PTE_W;
    tlb_invalidate(mm->pgdir, addr);
    schedule();   /* 让另一个进程写入共享页 */
#endif
```

并配注释说明：真实修复是“保持 W=0，直到新页 `page_insert` 完成；检查/复制/插入在关中断临界区内”。

## 验收口径

**构建**：

```bash
cd "/mnt/c/Users/xzh58/Desktop/OS实验/lab5_组员版/lab5"
make
make build-cowtest
```

**正常用例**（应打印 `cowtest pass.`）：

```bash
timeout 10 qemu-system-riscv64 -machine virt -nographic -bios default \
  -device loader,file=bin/ucore.img,addr=0x80200000
```

**dirtycow 复现**（应打印 `dirtycow reproduced: ...`）：

```bash
make build-cowtest "DEFS+=-DCOW_RACE_DEMO"
timeout 10 qemu-system-riscv64 -machine virt -nographic -bios default \
  -device loader,file=bin/ucore.img,addr=0x80200000
```

**回归**（必须仍为 130/130）：

```bash
make grade
```

**静态检查**：

- 只改 `vmm.h`、`vmm.c`、`trap.c`、`pmm.c`，新增 `user/cowtest.c`；
- `share=0` 路径仍在；`PTE_SOFT`/`Page.flags` 未被用作 COW 标记；
- 所有 `lab*` 注释与既有函数签名不变。
