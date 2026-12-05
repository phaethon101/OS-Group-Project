#include <defs.h>
#include <mmu.h>
#include <memlayout.h>
#include <clock.h>
#include <trap.h>
#include <riscv.h>
#include <stdio.h>
#include <assert.h>
#include <console.h>
#include <vmm.h>
#include <kdebug.h>
#include <unistd.h>
#include <syscall.h>
#include <error.h>
#include <sched.h>
#include <sync.h>
#include <sbi.h>

#define TICK_NUM 100

static void print_ticks()
{
    cprintf("%d ticks\n", TICK_NUM);
#ifdef DEBUG_GRADE
    cprintf("End of Test.\n");
    panic("EOT: kernel seems ok.");
#endif
}

/* idt_init - initialize IDT to each of the entry points in kern/trap/vectors.S */
void idt_init(void)
{
    extern void __alltraps(void);
    /* Set sscratch register to 0, indicating to exception vector that we are
     * presently executing in the kernel */
    write_csr(sscratch, 0);
    /* Set the exception vector address */
    write_csr(stvec, &__alltraps);
    /* Allow kernel to access user memory */
    set_csr(sstatus, SSTATUS_SUM);
}

/* trap_in_kernel - test if trap happened in kernel */
bool trap_in_kernel(struct trapframe *tf)
{
    return (tf->status & SSTATUS_SPP) != 0;
}

void print_trapframe(struct trapframe *tf)
{
    cprintf("trapframe at %p\n", tf);
    // cprintf("trapframe at 0x%x\n", tf);
    print_regs(&tf->gpr);
    cprintf("  status   0x%08x\n", tf->status);
    cprintf("  epc      0x%08x\n", tf->epc);
    cprintf("  tval 0x%08x\n", tf->tval);
    cprintf("  cause    0x%08x\n", tf->cause);
}

void print_regs(struct pushregs *gpr)
{
    cprintf("  zero     0x%08x\n", gpr->zero);
    cprintf("  ra       0x%08x\n", gpr->ra);
    cprintf("  sp       0x%08x\n", gpr->sp);
    cprintf("  gp       0x%08x\n", gpr->gp);
    cprintf("  tp       0x%08x\n", gpr->tp);
    cprintf("  t0       0x%08x\n", gpr->t0);
    cprintf("  t1       0x%08x\n", gpr->t1);
    cprintf("  t2       0x%08x\n", gpr->t2);
    cprintf("  s0       0x%08x\n", gpr->s0);
    cprintf("  s1       0x%08x\n", gpr->s1);
    cprintf("  a0       0x%08x\n", gpr->a0);
    cprintf("  a1       0x%08x\n", gpr->a1);
    cprintf("  a2       0x%08x\n", gpr->a2);
    cprintf("  a3       0x%08x\n", gpr->a3);
    cprintf("  a4       0x%08x\n", gpr->a4);
    cprintf("  a5       0x%08x\n", gpr->a5);
    cprintf("  a6       0x%08x\n", gpr->a6);
    cprintf("  a7       0x%08x\n", gpr->a7);
    cprintf("  s2       0x%08x\n", gpr->s2);
    cprintf("  s3       0x%08x\n", gpr->s3);
    cprintf("  s4       0x%08x\n", gpr->s4);
    cprintf("  s5       0x%08x\n", gpr->s5);
    cprintf("  s6       0x%08x\n", gpr->s6);
    cprintf("  s7       0x%08x\n", gpr->s7);
    cprintf("  s8       0x%08x\n", gpr->s8);
    cprintf("  s9       0x%08x\n", gpr->s9);
    cprintf("  s10      0x%08x\n", gpr->s10);
    cprintf("  s11      0x%08x\n", gpr->s11);
    cprintf("  t3       0x%08x\n", gpr->t3);
    cprintf("  t4       0x%08x\n", gpr->t4);
    cprintf("  t5       0x%08x\n", gpr->t5);
    cprintf("  t6       0x%08x\n", gpr->t6);
}

extern struct mm_struct *check_mm_struct;

//lab3 请补充你在lab3中的代码
static uintptr_t trap_cause_code(uintptr_t cause) {
    return cause & ~((uintptr_t)1 << (sizeof(uintptr_t) * 8 - 1));
}
/* *
 * interrupt_handler - 处理中断（scause 最高位为 1）
 *
 * 时钟中断必须在这里重新装载下一次时钟事件，否则只会响一次；
 * 其余中断只做类型区分，无法识别的用 print_trapframe() 兜底。
 * */
void interrupt_handler(struct trapframe *tf) {
    uintptr_t cause = trap_cause_code(tf->cause);

    switch (cause) {
    case IRQ_S_TIMER:
        /* 先续上下一次时钟事件，避免后续处理把定时精度拖偏 */
        clock_set_next_event();
        ticks++;
        /* 时钟中断只标记需要重新调度，真正的进程切换由 trap() 在
         * 返回用户态前统一完成；在中断处理函数里直接 schedule() 不安全。 */
        if (current != NULL) {
            current->need_resched = 1;
        }
        if (ticks % TICK_NUM == 0) {
            print_ticks();
        }
        break;
    case IRQ_S_SOFT:
        cprintf("Supervisor software interrupt at 0x%016lx\n", tf->epc);
        break;
    case IRQ_S_EXT:
        cprintf("Supervisor external interrupt at 0x%016lx\n", tf->epc);
        break;
    default:
        cprintf("Unknown interrupt: cause %lu\n", (unsigned long)cause);
        print_trapframe(tf);
        break;
    }
}
//lab5 function1 YOUR CODE update exception_handler

/* *
 * instruction_length - 返回 epc 处那条指令的字节长度（2 或 4）
 *
 * RISC-V 规定 32 位指令的低 2 位恒为 0b11，否则是 16 位压缩指令。
 * 本项目默认开启 C 扩展，ebreak 可能被汇编成 2 字节的 c.ebreak，
 * 所以 epc 的推进量不能一律按 4 计算。
 *
 * 这里读的是 epc 处的指令字节，若异常发生在用户态就是用户地址；
 * idt_init() 已经置位 sstatus.SUM，内核可以读用户内存，因此安全。
 * */
static size_t instruction_length(uintptr_t epc)
{
    uint16_t insn = *(volatile uint16_t *)epc;
    return ((insn & 0x3) == 0x3) ? 4 : 2;
}

/* *
 * exception_handler - 处理异常（scause 最高位为 0）
 *
 * lab3 的版本只处理内核自己的非法指令与断点；lab5 增加用户态系统调用分支：
 * 用户程序执行 ecall 后 scause = CAUSE_USER_ECALL，交给 syscall() 分发。
 *
 * ecall/非法指令/断点分支处理完必须推进 tf->epc，否则 sret 回去会重新
 * 执行同一条指令，形成异常死循环；缺页异常是例外：epc 必须保持不变，
 * 让 sret 回到出错指令重试。
 * */
void exception_handler(struct trapframe *tf)
{
    switch (tf->cause)
    {
    case CAUSE_USER_ECALL:
        /* ecall 是 32 位指令，固定占 4 字节；先推进返回地址再分发，
         * 这样即使 syscall 把进程切走，下次回来也不会重复陷入。 */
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
    case CAUSE_LOAD_PAGE_FAULT:
    case CAUSE_STORE_PAGE_FAULT:
    {
        /* 缺页与 ecall 不同：绝不能推进 epc，处理成功后必须回到原指令重试。
         * error_code bit0=1 表示写缺页（store），bit1=1 表示异常来自用户态。 */
        uint32_t error_code = (tf->cause == CAUSE_STORE_PAGE_FAULT ? 0x1 : 0x0) |
                              (trap_in_kernel(tf) ? 0x0 : 0x2);
        // current 可能还没建立（极早期异常），此时 mm 传 NULL 让 do_pgfault 拒绝
        struct mm_struct *mm = (current == NULL) ? NULL : current->mm;
        int ret = do_pgfault(mm, error_code, tf->tval);
        if (ret != 0)
        {
            if (!trap_in_kernel(tf))
            {
                /* 用户态非法访问：杀掉当前进程，交给父进程 wait 回收 */
                do_exit(-E_INVAL);
            }
            else
            {
                /* 内核态缺页无法安全恢复：打印现场后 panic */
                print_trapframe(tf);
                panic("page fault in kernel mode at 0x%016lx", tf->tval);
            }
        }
        break;
    }
    default:
        /* 未要求具体处理的异常统一兜底输出，便于定位问题 */
        print_trapframe(tf);
        break;
    }
}

static inline void trap_dispatch(struct trapframe *tf)
{
    if ((intptr_t)tf->cause < 0)
    {
        // interrupts
        interrupt_handler(tf);
    }
    else
    {
        // exceptions
        exception_handler(tf);
    }
}

/* *
 * trap - handles or dispatches an exception/interrupt. if and when trap() returns,
 * the code in kern/trap/trapentry.S restores the old CPU state saved in the
 * trapframe and then uses the iret instruction to return from the exception.
 * */
void trap(struct trapframe *tf)
{
    // dispatch based on what type of trap occurred
    //    cputs("some trap");
    if (current == NULL)
    {
        trap_dispatch(tf);
    }
    else
    {
        struct trapframe *otf = current->tf;
        current->tf = tf;

        bool in_kernel = trap_in_kernel(tf);

        trap_dispatch(tf);

        current->tf = otf;
        if (!in_kernel)
        {
            if (current->flags & PF_EXITING)
            {
                do_exit(-E_KILLED);
            }
            if (current->need_resched)
            {
                schedule();
            }
        }
    }
}
