#include <unistd.h>
#include <proc.h>
#include <syscall.h>
#include <trap.h>
#include <stdio.h>
#include <pmm.h>
#include <assert.h>
#include <clock.h>
#include <error.h>

//lab5 请补充你在lab5中的代码
static int sys_exit(uint64_t arg[]);
static int sys_fork(uint64_t arg[]);
static int sys_wait(uint64_t arg[]);
static int sys_exec(uint64_t arg[]);
static int sys_yield(uint64_t arg[]);
static int sys_kill(uint64_t arg[]);
static int sys_getpid(uint64_t arg[]);
static int sys_putc(uint64_t arg[]);
static int sys_pgdir(uint64_t arg[]);
static int sys_gettime(uint64_t arg[]);
static int sys_lab6_set_priority(uint64_t arg[]);

static int (*syscalls[])(uint64_t arg[]) = {
    [SYS_exit]              sys_exit,
    [SYS_fork]              sys_fork,
    [SYS_wait]              sys_wait,
    [SYS_exec]              sys_exec,
    [SYS_yield]             sys_yield,
    [SYS_kill]              sys_kill,
    [SYS_getpid]            sys_getpid,
    [SYS_putc]              sys_putc,
    [SYS_pgdir]             sys_pgdir,
    [SYS_gettime]           sys_gettime,
    [SYS_lab6_set_priority]  sys_lab6_set_priority,
};

#define NUM_SYSCALLS        ((sizeof(syscalls)) / (sizeof(syscalls[0])))

void syscall(void)
{
    struct trapframe *tf = current->tf;
    uint64_t arg[5];
    uint64_t num = tf->gpr.a0;

    /* 边界检查必须同时判两件事：
     *   1) 编号落在分发表范围内；
     *   2) 该槽位确实注册了处理函数。
     * 分发表用的是指定初始化器（[SYS_exit] = ...），中间没注册的下标
     * （例如 0、5~9、13~16）是 NULL，只判范围就调用会直接跑飞。 */
    if (num < NUM_SYSCALLS && syscalls[num] != NULL)
    {
        arg[0] = tf->gpr.a1;
        arg[1] = tf->gpr.a2;
        arg[2] = tf->gpr.a3;
        arg[3] = tf->gpr.a4;
        arg[4] = tf->gpr.a5;

        tf->gpr.a0 = syscalls[num](arg);
    }
    else
    {
        /* 非法编号不能被当成有效请求处理 */
        cprintf("unknown syscall %d\n", (int)num);
        tf->gpr.a0 = -E_INVAL;
    }
}

/* sys_exit - 结束当前进程，退出码在 arg[0] */
static int sys_exit(uint64_t arg[])
{
    int error_code = (int)arg[0];
    return do_exit(error_code);
}

/* sys_fork - 复制当前进程
 *
 * 用户栈指针取自当前 trapframe 的 sp：子进程第一次返回用户态时
 * 应该拥有和父进程一样的用户栈，所以把它一路传给 copy_thread。 */
static int sys_fork(uint64_t arg[])
{
    struct trapframe *tf = current->tf;
    uintptr_t stack = tf->gpr.sp;
    return do_fork(0, stack, tf);
}

/* sys_wait - 等待子进程结束
 * arg[0] = pid（-1 表示任意子进程），arg[1] = 存放退出码的用户指针 */
static int sys_wait(uint64_t arg[])
{
    int pid = (int)arg[0];
    int *store = (int *)arg[1];
    return do_wait(pid, store);
}

/* sys_exec - 用新程序替换当前进程映像
 * arg[0]/arg[1] = 程序名与长度，arg[2]/arg[3] = ELF 内容与大小 */
static int sys_exec(uint64_t arg[])
{
    const char *name = (const char *)arg[0];
    size_t len = (size_t)arg[1];
    unsigned char *binary = (unsigned char *)arg[2];
    size_t size = (size_t)arg[3];
    return do_execve(name, len, binary, size);
}

/* sys_yield - 主动让出 CPU */
static int sys_yield(uint64_t arg[])
{
    (void)arg;
    return do_yield();
}

/* sys_kill - 结束 pid 指定的进程 */
static int sys_kill(uint64_t arg[])
{
    int pid = (int)arg[0];
    return do_kill(pid);
}

/* sys_getpid - 返回当前进程号 */
static int sys_getpid(uint64_t arg[])
{
    (void)arg;
    return current->pid;
}

/* sys_putc - 向控制台输出一个字符 */
static int sys_putc(uint64_t arg[])
{
    int c = (int)arg[0];
    cputchar(c);
    return 0;
}

/* sys_pgdir - 打印当前页表
 * 本实验框架没有提供 print_pgdir() 的实现（pmm.h 只有声明），
 * 因此这里直接返回成功，避免引入未定义符号。 */
static int sys_pgdir(uint64_t arg[])
{
    (void)arg;
    return 0;
}

static int sys_gettime(uint64_t arg[]){
    return (int)ticks*10;
}
static int sys_lab6_set_priority(uint64_t arg[]){
    uint64_t priority = (uint64_t)arg[0];
    lab6_set_priority(priority);
    return 0;
}
