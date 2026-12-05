#include <stdio.h>
#include <ulib.h>

/*
 * cowtest - Lab5 Challenge 1 的 Copy-on-Write 正确性测试
 *
 * 正常构建（make build-cowtest）按下面的顺序检查：
 *   1. fork 后子进程写、父进程读旧值；父进程再写、子进程不受影响；
 *   2. 跨多页写、同一页连续多次写；
 *   3. 父进程先写，子进程仍读到 fork 前的旧值；
 *   4. fork 之后再 fork，孙进程的写不影响子进程/父进程；
 *   5. 在 dirtycow 演示使用的同一地址上验证隔离（证明修复版不出现写穿透）。
 *
 * COW_RACE_DEMO 构建（make build-cowtest "DEFS+=-DCOW_RACE_DEMO"）
 * 只运行 dirtycow 模拟用例，见文件末尾。
 */

#define PGSIZE 4096
#define NWORDS (PGSIZE / sizeof(unsigned int))

/* 按页对齐的全局数组，用于覆盖多个不同的物理页 */
static volatile unsigned int cow_a[4 * NWORDS] __attribute__((aligned(PGSIZE)));

/* 循环让出 CPU，给调度器机会去运行另一个进程 */
static void
spin_yield(int n)
{
    for (volatile int i = 0; i < n; i++)
    {
        yield();
    }
}

/* 等待子进程并确认它正常退出（退出码 0） */
static void
wait_child_ok(int pid)
{
    int code = -1;
    assert(waitpid(pid, &code) == 0);
    assert(code == 0);
}

/* 用例 1：最基本的父子写隔离，双向验证 */
static void
cow_basic(void)
{
    int pid;

    cow_a[0] = 0x1111;

    pid = fork();
    assert(pid >= 0);

    if (pid == 0)
    {
        /* 子进程应看到父进程 fork 前写入的值（共享页） */
        assert(cow_a[0] == 0x1111);

        /* 第一次写触发写缺页：内核复制出新页，这里只应看到自己的新值 */
        cow_a[0] = 0x2222;
        spin_yield(4);
        assert(cow_a[0] == 0x2222);
        exit(0);
    }

    assert(pid > 0);
    wait_child_ok(pid);

    /* 子进程的写不能影响父进程 */
    assert(cow_a[0] == 0x1111);

    /* 父进程再写：此时父进程也拿到自己的私有页，值保持稳定 */
    cow_a[0] = 0x3333;
    spin_yield(2);
    assert(cow_a[0] == 0x3333);

    cprintf("  [1] parent/child write isolation ok.\n");
}

/* 用例 2：跨多页写 + 同一页连续多次写 */
static void
cow_multi_page(void)
{
    int pid, p;

    for (p = 0; p < 4; p++)
    {
        cow_a[p * NWORDS] = 0x1000 + p;
    }

    pid = fork();
    assert(pid >= 0);

    if (pid == 0)
    {
        for (p = 0; p < 4; p++)
        {
            assert(cow_a[p * NWORDS] == (unsigned int)(0x1000 + p));
        }

        /* 每页各写一次：每一页都会分别触发一次写缺页 */
        for (p = 0; p < 4; p++)
        {
            cow_a[p * NWORDS] = 0x2000 + p;
        }

        /* 同一页连续写多次：第一次之后已经是私有页，后续写不再影响父进程 */
        cow_a[0] = 0x3000;
        cow_a[0] = 0x3001;
        cow_a[0] = 0x3002;
        assert(cow_a[0] == 0x3002);
        cow_a[0] = 0x2000;

        spin_yield(4);
        for (p = 0; p < 4; p++)
        {
            assert(cow_a[p * NWORDS] == (unsigned int)(0x2000 + p));
        }
        exit(0);
    }

    assert(pid > 0);
    wait_child_ok(pid);

    /* 子进程改了 4 页，父进程应原封不动地看到自己的旧值 */
    for (p = 0; p < 4; p++)
    {
        assert(cow_a[p * NWORDS] == (unsigned int)(0x1000 + p));
    }

    /* 父进程重新写这 4 页，值同样保持稳定 */
    for (p = 0; p < 4; p++)
    {
        cow_a[p * NWORDS] = 0x4000 + p;
    }
    spin_yield(2);
    for (p = 0; p < 4; p++)
    {
        assert(cow_a[p * NWORDS] == (unsigned int)(0x4000 + p));
    }

    cprintf("  [2] multi-page and repeated writes ok.\n");
}

/* 用例 3：父进程先写，子进程应继续看到 fork 前的旧值（验证父进程一侧也清 W） */
static void
cow_parent_write(void)
{
    int pid;

    cow_a[0] = 0x1111;

    pid = fork();
    assert(pid >= 0);

    if (pid == 0)
    {
        /* 子进程不写这一页，只等父进程完成写操作后检查自己仍是旧值 */
        spin_yield(8);
        assert(cow_a[0] == 0x1111);
        exit(0);
    }

    assert(pid > 0);

    /* 父进程写共享页：必须复制出自己的私有页，不能改到子进程看到的页。
     * 如果 copy_range() 只清了子进程的 PTE_W，这里会直接写穿共享页。 */
    cow_a[0] = 0x7777;
    assert(cow_a[0] == 0x7777);

    wait_child_ok(pid);
    assert(cow_a[0] == 0x7777);

    cprintf("  [3] parent-write isolation ok.\n");
}

/* 用例 4：fork 之后再 fork，孙进程的写不能穿透到子进程/父进程 */
static void
cow_fork_again(void)
{
    int pid, gpid;

    cow_a[0] = 0x4444;

    pid = fork();
    assert(pid >= 0);

    if (pid == 0)
    {
        assert(cow_a[0] == 0x4444);
        cow_a[0] = 0x5555;
        assert(cow_a[0] == 0x5555);

        gpid = fork();
        assert(gpid >= 0);

        if (gpid == 0)
        {
            /* 孙进程继承的是子进程私有页的当前值 0x5555 */
            assert(cow_a[0] == 0x5555);
            cow_a[0] = 0x6666;
            spin_yield(4);
            assert(cow_a[0] == 0x6666);
            exit(0);
        }

        assert(gpid > 0);
        wait_child_ok(gpid);

        /* 孙进程的写只影响它自己 */
        assert(cow_a[0] == 0x5555);
        exit(0);
    }

    assert(pid > 0);
    wait_child_ok(pid);
    assert(cow_a[0] == 0x4444);

    cprintf("  [4] fork-after-fork isolation ok.\n");
}

/* 用例 5：普通构建下，在与 dirtycow 演示相同的地址上验证隔离。
 * 如果 COW 修复正确，这里父子互不影响；如果保护顺序写反（提前恢复 W），
 * 这里会读到对方的写，和 demo 构建的写穿透形成对照。 */
static void
cow_demo_addr_isolation(void)
{
    volatile unsigned int *p = (volatile unsigned int *)0x7FF00000UL;
    int pid;

    p[0] = 0x1234;

    pid = fork();
    assert(pid >= 0);

    if (pid == 0)
    {
        assert(p[0] == 0x1234);
        p[0] = 0x5678;
        assert(p[0] == 0x5678);
        exit(0);
    }

    assert(pid > 0);
    wait_child_ok(pid);

    /* 修复版：子进程写的是自己的私有页，父进程仍是旧值 */
    assert(p[0] == 0x1234);

    cprintf("  [5] demo-address isolation ok.\n");
}

#ifdef COW_RACE_DEMO
/*
 * dirtycow 模拟用例（只在 COW_RACE_DEMO 构建下运行）
 *
 * 演示页固定在用户栈 vma 的最底部一页：内核 load_icode() 把
 * [USTACKTOP-1MB, USTACKTOP) 全部映射好，正常栈使用不会落到这里。
 * do_pgfault() 的 COW_RACE_DEMO 分支也只对这一页故意“只恢复 W、不复制”。
 */
#define DIRTYCOW_ADDR 0x7FF00000UL
#define DIRTYCOW_PAGE ((volatile unsigned int *)DIRTYCOW_ADDR)

static void
dirtycow_demo(void)
{
    int pid, code;

    DIRTYCOW_PAGE[0] = 0x1111;

    pid = fork();
    assert(pid >= 0);

    if (pid == 0)
    {
        assert(DIRTYCOW_PAGE[0] == 0x1111);

        /* 这次写触发 COW 写缺页。COW_RACE_DEMO 的错误路径在复制前就把
         * 共享页恢复成可写并让出 CPU，然后直接返回重试，于是写会穿透到
         * 仍与父进程共享的物理页上。 */
        DIRTYCOW_PAGE[0] = 0x2222;
        assert(DIRTYCOW_PAGE[0] == 0x2222);

        /* 多写几次，确保最终留在共享页上的是子进程的值 */
        DIRTYCOW_PAGE[0] = 0x2223;
        DIRTYCOW_PAGE[0] = 0x2222;
        yield();
        assert(DIRTYCOW_PAGE[0] == 0x2222);
        exit(0);
    }

    assert(pid > 0);

    /* 父进程在 waitpid() 里睡眠，子进程写完并退出后才会被唤醒，
     * 因此下面的读取顺序是确定的，不依赖调度时序。 */
    code = -1;
    assert(waitpid(pid, &code) == 0);
    assert(code == 0);

    if (DIRTYCOW_PAGE[0] == 0x2222)
    {
        cprintf("dirtycow reproduced: parent sees child value 0x%x\n",
                DIRTYCOW_PAGE[0]);
    }
    else
    {
        cprintf("dirtycow NOT reproduced: parent sees 0x%x\n",
                DIRTYCOW_PAGE[0]);
    }

    /* 演示用例的结论只要求打印上面的信息，这里正常退出 */
    exit(0);
}
#endif /* COW_RACE_DEMO */

int
main(void)
{
#ifdef COW_RACE_DEMO
    dirtycow_demo();
#else
    cprintf("cowtest: checking copy-on-write...\n");
    cow_basic();
    cow_multi_page();
    cow_parent_write();
    cow_fork_again();
    cow_demo_addr_isolation();
    cprintf("cowtest pass.\n");
#endif
    return 0;
}
