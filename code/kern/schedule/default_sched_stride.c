#include <defs.h>
#include <list.h>
#include <proc.h>
#include <assert.h>
#include <default_sched.h>
#include <stdio.h>

//lab6 function3 2411204
/*
 * Stride Scheduling 调度器
 *
 * 每个进程维护两个与调度相关的量：
 *   - lab6_stride  : 进程当前的“步数”（累计进度，越小越优先被选中）
 *   - lab6_priority: 进程优先级；每被选中一次，stride 增加 pass = BIG_STRIDE / priority
 *
 * 调度时总是选择 stride 最小的进程执行；优先级越高的进程 pass 越小，
 * stride 增长越慢，从而在足够多轮之后获得的 CPU 时间与优先级成正比。
 *
 * 就绪队列用斜堆（优先队列）组织，堆顶即 stride 最小的进程，
 * 入队/出队与取最小的复杂度均为 O(log n)。
 */

// BIG_STRIDE 取 32 位无符号整数范围的一半（2^31-1），
// 这样任意两个 stride 的“理论差”落在 int32_t 可表示范围内，
// 比较时用有符号差值就能正确处理 uint32_t 的溢出回绕。
#define BIG_STRIDE 0x7FFFFFFF

// 比较函数：返回 -1 表示 p 的 stride 更小（应排在堆顶），
// p、q 都是指向各自 lab6_run_pool 成员的指针，用 le2proc 反推进程结构体
static int
proc_stride_comp_f(void *a, void *b) {
    struct proc_struct *p = le2proc(a, lab6_run_pool);
    struct proc_struct *q = le2proc(b, lab6_run_pool);
    int32_t c = p->lab6_stride - q->lab6_stride;
    if (c > 0) {
        return 1;
    } else if (c == 0) {
        return 0;
    } else {
        return -1;
    }
}

// 初始化运行队列：链表置空、堆顶置空、进程数清零
static void
stride_init(struct run_queue *rq) {
    list_init(&(rq->run_list));
    rq->lab6_run_pool = NULL;
    rq->proc_num = 0;
    rq->max_time_slice = MAX_TIME_SLICE;
}

// 入队：把进程对应的斜堆节点插入优先队列，并初始化时间片与所属队列
static void
stride_enqueue(struct run_queue *rq, struct proc_struct *proc) {
    rq->lab6_run_pool = skew_heap_insert(rq->lab6_run_pool,
                                         &(proc->lab6_run_pool),
                                         proc_stride_comp_f);
    if (proc->time_slice == 0 || proc->time_slice > rq->max_time_slice) {
        proc->time_slice = rq->max_time_slice;
    }
    proc->rq = rq;
    rq->proc_num ++;
}

// 出队：把进程对应的斜堆节点从优先队列中删除，并同步进程数
static void
stride_dequeue(struct run_queue *rq, struct proc_struct *proc) {
    assert(rq->lab6_run_pool != NULL);
    rq->lab6_run_pool = skew_heap_remove(rq->lab6_run_pool,
                                         &(proc->lab6_run_pool),
                                         proc_stride_comp_f);
    rq->proc_num --;
}

// 选出下一个进程：取堆顶（stride 最小者），并按优先级推进它的 stride
static struct proc_struct *
stride_pick_next(struct run_queue *rq) {
    skew_heap_entry_t *le = rq->lab6_run_pool;
    if (le == NULL) {
        return NULL;
    }
    struct proc_struct *p = le2proc(le, lab6_run_pool);
    uint32_t priority = p->lab6_priority;
    if (priority == 0) {
        // 优先级为 0 不能做除数，按最低优先级处理：整步推进
        p->lab6_stride += BIG_STRIDE;
    } else {
        p->lab6_stride += BIG_STRIDE / priority;
    }
    return p;
}

// 时间片处理：每来一个时钟中断消耗 1 个 tick；耗尽时请求重新调度
static void
stride_proc_tick(struct run_queue *rq, struct proc_struct *proc) {
    if (proc->time_slice > 0) {
        proc->time_slice --;
    }
    if (proc->time_slice == 0) {
        proc->need_resched = 1;
    }
}

// 把 Stride 调度器接入统一调度框架
struct sched_class stride_sched_class = {
    .name = "stride_scheduler",
    .init = stride_init,
    .enqueue = stride_enqueue,
    .dequeue = stride_dequeue,
    .pick_next = stride_pick_next,
    .proc_tick = stride_proc_tick,
};