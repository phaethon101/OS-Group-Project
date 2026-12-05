#include <vmm.h>
#include <sync.h>
#include <string.h>
#include <assert.h>
#include <stdio.h>
#include <error.h>
#include <pmm.h>
#include <riscv.h>
#include <kmalloc.h>

/*
  vmm design include two parts: mm_struct (mm) & vma_struct (vma)
  mm is the memory manager for the set of continuous virtual memory
  area which have the same PDT. vma is a continuous virtual memory area.
  There a linear link list for vma & a redblack link list for vma in mm.
---------------
  mm related functions:
   golbal functions
     struct mm_struct * mm_create(void)
     void mm_destroy(struct mm_struct *mm)
     int do_pgfault(struct mm_struct *mm, uint32_t error_code, uintptr_t addr)
--------------
  vma related functions:
   global functions
     struct vma_struct * vma_create (uintptr_t vm_start, uintptr_t vm_end,...)
     void insert_vma_struct(struct mm_struct *mm, struct vma_struct *vma)
     struct vma_struct * find_vma(struct mm_struct *mm, uintptr_t addr)
   local functions
     inline void check_vma_overlap(struct vma_struct *prev, struct vma_struct *next)
---------------
   check correctness functions
     void check_vmm(void);
     void check_vma_struct(void);
     void check_pgfault(void);
*/

static void check_vmm(void);
static void check_vma_struct(void);

// mm_create -  alloc a mm_struct & initialize it.
struct mm_struct *
mm_create(void)
{
    struct mm_struct *mm = kmalloc(sizeof(struct mm_struct));

    if (mm != NULL)
    {
        list_init(&(mm->mmap_list));
        mm->mmap_cache = NULL;
        mm->pgdir = NULL;
        mm->map_count = 0;

        mm->sm_priv = NULL;

        set_mm_count(mm, 0);
        lock_init(&(mm->mm_lock));
    }
    return mm;
}

// vma_create - alloc a vma_struct & initialize it. (addr range: vm_start~vm_end)
struct vma_struct *
vma_create(uintptr_t vm_start, uintptr_t vm_end, uint32_t vm_flags)
{
    struct vma_struct *vma = kmalloc(sizeof(struct vma_struct));

    if (vma != NULL)
    {
        vma->vm_start = vm_start;
        vma->vm_end = vm_end;
        vma->vm_flags = vm_flags;
    }
    return vma;
}

// find_vma - find a vma  (vma->vm_start <= addr <= vma_vm_end)
struct vma_struct *
find_vma(struct mm_struct *mm, uintptr_t addr)
{
    struct vma_struct *vma = NULL;
    if (mm != NULL)
    {
        vma = mm->mmap_cache;
        if (!(vma != NULL && vma->vm_start <= addr && vma->vm_end > addr))
        {
            bool found = 0;
            list_entry_t *list = &(mm->mmap_list), *le = list;
            while ((le = list_next(le)) != list)
            {
                vma = le2vma(le, list_link);
                if (vma->vm_start <= addr && addr < vma->vm_end)
                {
                    found = 1;
                    break;
                }
            }
            if (!found)
            {
                vma = NULL;
            }
        }
        if (vma != NULL)
        {
            mm->mmap_cache = vma;
        }
    }
    return vma;
}

// check_vma_overlap - check if vma1 overlaps vma2 ?
static inline void
check_vma_overlap(struct vma_struct *prev, struct vma_struct *next)
{
    assert(prev->vm_start < prev->vm_end);
    assert(prev->vm_end <= next->vm_start);
    assert(next->vm_start < next->vm_end);
}

// insert_vma_struct -insert vma in mm's list link
void insert_vma_struct(struct mm_struct *mm, struct vma_struct *vma)
{
    assert(vma->vm_start < vma->vm_end);
    list_entry_t *list = &(mm->mmap_list);
    list_entry_t *le_prev = list, *le_next;

    list_entry_t *le = list;
    while ((le = list_next(le)) != list)
    {
        struct vma_struct *mmap_prev = le2vma(le, list_link);
        if (mmap_prev->vm_start > vma->vm_start)
        {
            break;
        }
        le_prev = le;
    }

    le_next = list_next(le_prev);

    /* check overlap */
    if (le_prev != list)
    {
        check_vma_overlap(le2vma(le_prev, list_link), vma);
    }
    if (le_next != list)
    {
        check_vma_overlap(vma, le2vma(le_next, list_link));
    }

    vma->vm_mm = mm;
    list_add_after(le_prev, &(vma->list_link));

    mm->map_count++;
}

// mm_destroy - free mm and mm internal fields
void mm_destroy(struct mm_struct *mm)
{
    assert(mm_count(mm) == 0);

    list_entry_t *list = &(mm->mmap_list), *le;
    while ((le = list_next(list)) != list)
    {
        list_del(le);
        kfree(le2vma(le, list_link)); // kfree vma
    }
    kfree(mm); // kfree mm
    mm = NULL;
}

// cow_copy_page - 为写缺页分配一页私有副本，并替换当前进程的共享只读映射
//                 调用者必须已经关中断，且保证 (*ptep & PTE_V) 与 page_ref > 1
static int
cow_copy_page(struct mm_struct *mm, struct vma_struct *vma, uintptr_t addr, pte_t *ptep)
{
    struct Page *page = pte2page(*ptep);
    struct Page *npage = alloc_page();
    if (npage == NULL)
    {
        return -E_NO_MEM;
    }

    // 整页拷贝旧内容；此刻页表还指向旧页，其它共享该页的进程不受影响
    memcpy(page2kva(npage), page2kva(page), PGSIZE);

    // 新页按 vma 的真实权限建映射；RISC-V 规定 W=1 时 R 必须同时为 1
    uint32_t perm = PTE_U;
    if (vma->vm_flags & VM_READ)
    {
        perm |= PTE_R;
    }
    if (vma->vm_flags & VM_EXEC)
    {
        perm |= PTE_X;
    }
    if (vma->vm_flags & VM_WRITE)
    {
        perm |= PTE_W | PTE_R;
    }

    // page_insert() 先把新页引用计数加一，再把旧页的引用计数减一；
    // 旧页只有在最后一个使用者退出时才会真正回收。
    perm &= ~PTE_COW;
    if (page_insert(mm->pgdir, npage, addr, perm) != 0)
    {
        free_page(npage);
        return -E_NO_MEM;
    }
    tlb_invalidate(mm->pgdir, addr);
    return 0;
}

#ifdef COW_RACE_DEMO
/* 演示页地址：用户栈 vma 的最底部一页 [USTACKTOP-USTACKSIZE, USTACKTOP)，
 * load_icode() 已经把它映射好，正常栈使用不会落到这里。
 * 把演示错误限制在这一页，避免演示构建下把普通栈页也写穿，
 * 影响进程自己的栈帧。user/cowtest.c 里用的是同一个地址。 */
#define COW_RACE_DEMO_ADDR (USTACKTOP - USTACKSIZE)
#endif

// do_pgfault - 缺页异常处理：COW 的快速路径、复制路径与错误路径
//             返回 0 表示可以重试原指令（调用者不能修改 tf->epc），
//             返回负错误码表示这次访问非法或内存不足。
int do_pgfault(struct mm_struct *mm, uint32_t error_code, uintptr_t addr)
{
    struct vma_struct *vma;
    pte_t *ptep;
    struct Page *page;
    bool intr_flag;
    int ret;

    if (mm == NULL || mm->pgdir == NULL)
    {
        return -E_INVAL;
    }

    // (1) 地址必须落在某个 vma 内：本实验不做按需调页，只处理已映射的页
    vma = find_vma(mm, addr);
    if (vma == NULL || addr < vma->vm_start || addr >= vma->vm_end)
    {
        return -E_INVAL;
    }

    // (2) 页表项必须有效，COW 只处理“已经在页表里、只是缺少 W”的页
    ptep = get_pte(mm->pgdir, addr, 0);
    if (ptep == NULL || !(*ptep & PTE_V))
    {
        return -E_INVAL;
    }

    // (3) 读缺页：COW 只清了 W，读权限仍然有效，直接让指令重试
    if (!(error_code & 0x1))
    {
        return 0;
    }

    // (4) 写缺页：vma 必须真的可写。代码段等只读 vma 的写缺页是非法访问，
    //     不能按 COW 复制，否则会破坏真正的只读保护。
    if (!(vma->vm_flags & VM_WRITE))
    {
        return -E_INVAL;
    }

    // 写缺页：PTE 已可写说明是伪缺页；没有 COW 标记说明是真只读页。
    if (*ptep & PTE_W)
    {
        return 0;
    }
    if (!(*ptep & PTE_COW))
    {
        return -E_INVAL;
    }

    // (5) 关中断后以 page_ref 为唯一判据：只剩一个使用者就恢复 W，
    //     仍被共享才复制。检查、复制、page_insert 必须整体原子。
    local_intr_save(intr_flag);
    {
        page = pte2page(*ptep);

        // 快速路径：没有其它进程共享该页，直接把 PTE 恢复成可写
        if (page_ref(page) == 1)
        {
            *ptep = (*ptep & ~PTE_COW) | PTE_W;
            tlb_invalidate(mm->pgdir, addr);
            local_intr_restore(intr_flag);
            return 0;
        }

#ifdef COW_RACE_DEMO
        /* 故意错误（仅 COW_RACE_DEMO 演示构建，正常构建不编译）：
         * 在复制之前就把共享页恢复为可写，并主动让出 CPU，模拟 dirtycow
         * 中“检查与复制不原子”的窗口：此时 PTE_W 已经是 1，但物理页仍然
         * 与其它进程共享；下面的 return 0 让出错指令直接重试，写就会绕过
         * COW 落到共享页上，另一个进程随后能看到这次写（写穿透）。
         * 正确修法：始终保持 PTE_W=0，直到 cow_copy_page() 用 page_insert()
         * 换成私有新页；ref 检查、memcpy、page_insert 必须在同一个
         * local_intr_save/local_intr_restore 临界区内完成，中途不能让出 CPU。 */
        if ((error_code & 0x2) &&
            ((addr & ~(uintptr_t)(PGSIZE - 1)) == COW_RACE_DEMO_ADDR))
        {
            *ptep = (*ptep & ~PTE_COW) | PTE_W;
            tlb_invalidate(mm->pgdir, addr);
            local_intr_restore(intr_flag);
            schedule(); /* 模拟被抢占：让其它进程在窗口内访问共享页 */
            return 0;
        }
#endif

        // 复制路径：分配新页，整页拷贝后按 vma 权限建立私有可写映射
        ret = cow_copy_page(mm, vma, addr, ptep);
    }
    local_intr_restore(intr_flag);
    return ret;
}

int mm_map(struct mm_struct *mm, uintptr_t addr, size_t len, uint32_t vm_flags,
           struct vma_struct **vma_store)
{
    uintptr_t start = ROUNDDOWN(addr, PGSIZE), end = ROUNDUP(addr + len, PGSIZE);
    if (!USER_ACCESS(start, end))
    {
        return -E_INVAL;
    }

    assert(mm != NULL);

    int ret = -E_INVAL;

    struct vma_struct *vma;
    if ((vma = find_vma(mm, start)) != NULL && end > vma->vm_start)
    {
        goto out;
    }
    ret = -E_NO_MEM;

    if ((vma = vma_create(start, end, vm_flags)) == NULL)
    {
        goto out;
    }
    insert_vma_struct(mm, vma);
    if (vma_store != NULL)
    {
        *vma_store = vma;
    }
    ret = 0;

out:
    return ret;
}

//lab5 function3 2412243 
// dup_mmap_cleanup - 回滚 dup_mmap 过程中已经复制到 to 的 vma 和页面
static void
dup_mmap_cleanup(struct mm_struct *to)
{
    list_entry_t *list = &(to->mmap_list), *le;
    while ((le = list_next(list)) != list)
    {
        struct vma_struct *vma = le2vma(le, list_link);
        // 先撤销页表映射并释放已拷贝的物理页，再回收 vma
        unmap_range(to->pgdir, vma->vm_start, vma->vm_end);
        exit_range(to->pgdir, vma->vm_start, vma->vm_end);
        list_del(le);
        kfree(vma);
    }
    to->mmap_cache = NULL;
    to->map_count = 0;
    set_mm_count(to, 0);
}

// dup_mmap - 按 vma 粒度把 from 的合法虚拟内存区域复制到 to
int dup_mmap(struct mm_struct *to, struct mm_struct *from)
{
    assert(to != NULL && from != NULL && to->pgdir != NULL);

    list_entry_t *list = &(from->mmap_list), *le = list;
    while ((le = list_next(le)) != list)
    {
        struct vma_struct *vma = le2vma(le, list_link);

        // 借助 find_vma 校验区间确实属于父进程的合法映射
        if (vma->vm_start >= vma->vm_end ||
            !USER_ACCESS(vma->vm_start, vma->vm_end) ||
            find_vma(from, vma->vm_start) != vma)
        {
            continue;
        }

        struct vma_struct *nvma = vma_create(vma->vm_start, vma->vm_end,
                                             vma->vm_flags);
        if (nvma == NULL)
        {
            goto bad_dup_mmap;
        }
        insert_vma_struct(to, nvma);

        // 普通 fork 走 COW：父子共享物理页、双方都只读，写缺页时再复制。
        // share=0 的整页复制路径保留在 copy_range() 里，便于回退和对比。
        /* 只有 COW_ENABLE 构建（build-cowtest / make cow）才共享；
         * 普通构建和 make grade 的 13 个测试走 share=0 全量复制。 */
        bool share = 0;
#ifdef COW_ENABLE
        share = 1;
#endif
        if (copy_range(to->pgdir, from->pgdir, vma->vm_start,
                       vma->vm_end, share) != 0)
        {
            goto bad_dup_mmap;
        }
    }
    return 0;

bad_dup_mmap:
    dup_mmap_cleanup(to);
    return -E_NO_MEM;
}



void exit_mmap(struct mm_struct *mm)
{
    assert(mm != NULL && mm_count(mm) == 0);
    pde_t *pgdir = mm->pgdir;
    list_entry_t *list = &(mm->mmap_list), *le = list;
    while ((le = list_next(le)) != list)
    {
        struct vma_struct *vma = le2vma(le, list_link);
        unmap_range(pgdir, vma->vm_start, vma->vm_end);
    }
    while ((le = list_next(le)) != list)
    {
        struct vma_struct *vma = le2vma(le, list_link);
        exit_range(pgdir, vma->vm_start, vma->vm_end);
    }
}

bool copy_from_user(struct mm_struct *mm, void *dst, const void *src, size_t len, bool writable)
{
    if (!user_mem_check(mm, (uintptr_t)src, len, writable))
    {
        return 0;
    }
    memcpy(dst, src, len);
    return 1;
}

bool copy_to_user(struct mm_struct *mm, void *dst, const void *src, size_t len)
{
    if (!user_mem_check(mm, (uintptr_t)dst, len, 1))
    {
        return 0;
    }
    memcpy(dst, src, len);
    return 1;
}

// vmm_init - initialize virtual memory management
//          - now just call check_vmm to check correctness of vmm
void vmm_init(void)
{
    check_vmm();
}

// check_vmm - check correctness of vmm
static void
check_vmm(void)
{
    // size_t nr_free_pages_store = nr_free_pages();

    check_vma_struct();
    // check_pgfault();

    cprintf("check_vmm() succeeded.\n");
}

static void
check_vma_struct(void)
{
    // size_t nr_free_pages_store = nr_free_pages();

    struct mm_struct *mm = mm_create();
    assert(mm != NULL);

    int step1 = 10, step2 = step1 * 10;

    int i;
    for (i = step1; i >= 1; i--)
    {
        struct vma_struct *vma = vma_create(i * 5, i * 5 + 2, 0);
        assert(vma != NULL);
        insert_vma_struct(mm, vma);
    }

    for (i = step1 + 1; i <= step2; i++)
    {
        struct vma_struct *vma = vma_create(i * 5, i * 5 + 2, 0);
        assert(vma != NULL);
        insert_vma_struct(mm, vma);
    }

    list_entry_t *le = list_next(&(mm->mmap_list));

    for (i = 1; i <= step2; i++)
    {
        assert(le != &(mm->mmap_list));
        struct vma_struct *mmap = le2vma(le, list_link);
        assert(mmap->vm_start == i * 5 && mmap->vm_end == i * 5 + 2);
        le = list_next(le);
    }

    for (i = 5; i <= 5 * step2; i += 5)
    {
        struct vma_struct *vma1 = find_vma(mm, i);
        assert(vma1 != NULL);
        struct vma_struct *vma2 = find_vma(mm, i + 1);
        assert(vma2 != NULL);
        struct vma_struct *vma3 = find_vma(mm, i + 2);
        assert(vma3 == NULL);
        struct vma_struct *vma4 = find_vma(mm, i + 3);
        assert(vma4 == NULL);
        struct vma_struct *vma5 = find_vma(mm, i + 4);
        assert(vma5 == NULL);

        assert(vma1->vm_start == i && vma1->vm_end == i + 2);
        assert(vma2->vm_start == i && vma2->vm_end == i + 2);
    }

    for (i = 4; i >= 0; i--)
    {
        struct vma_struct *vma_below_5 = find_vma(mm, i);
        if (vma_below_5 != NULL)
        {
            cprintf("vma_below_5: i %x, start %x, end %x\n", i, vma_below_5->vm_start, vma_below_5->vm_end);
        }
        assert(vma_below_5 == NULL);
    }

    mm_destroy(mm);

    cprintf("check_vma_struct() succeeded!\n");
}
bool user_mem_check(struct mm_struct *mm, uintptr_t addr, size_t len, bool write)
{
    if (mm != NULL)
    {
        if (!USER_ACCESS(addr, addr + len))
        {
            return 0;
        }
        struct vma_struct *vma;
        uintptr_t start = addr, end = addr + len;
        while (start < end)
        {
            if ((vma = find_vma(mm, start)) == NULL || start < vma->vm_start)
            {
                return 0;
            }
            if (!(vma->vm_flags & ((write) ? VM_WRITE : VM_READ)))
            {
                return 0;
            }
            if (write && (vma->vm_flags & VM_STACK))
            {
                if (start < vma->vm_start + PGSIZE)
                { // check stack start & size
                    return 0;
                }
            }
            start = vma->vm_end;
        }
        return 1;
    }
    return KERN_ACCESS(addr, addr + len);
}