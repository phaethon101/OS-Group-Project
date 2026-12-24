#include <defs.h>
#include <list.h>
#include <proc.h>
#include <assert.h>
#include <default_sched.h>

//lab6 function2 2411204
/*
 * Round-Robin (RR) 调度器
 *
 * 就绪队列用双向链表 rq->run_list 组织：
 *   - 新就绪的进程通过 RR_enqueue() 挂到队尾；
 *   - RR_pick_next() 每次取队首的进程；
 *   - 进程被选中时会先被调度框架 dequeue，运行期间由 RR_proc_tick()
 *     递减 time_slice，减到 0 时置 need_resched，触发下一次 schedule()；
 *   - 若进程仍为 RUNNABLE，会在下一次 schedule() 中重新 enqueue 到队尾。
 *
 * 这样所有可运行进程按时间片轮流获得 CPU，实现时间片轮转。
 */

// 初始化运行队列：链表置空、进程数清零、时间片上限为 MAX_TIME_SLICE
static void
RR_init(struct run_queue *rq) {
    list_init(&(rq->run_list));
    rq->proc_num = 0;
    rq->max_time_slice = MAX_TIME_SLICE;
}

// 入队：把进程挂到队尾，并补足其时间片，同时同步 rq / proc_num 状态
static void
RR_enqueue(struct run_queue *rq, struct proc_struct *proc) {
    assert(list_empty(&(proc->run_link)));
    list_add_before(&(rq->run_list), &(proc->run_link));
    if (proc->time_slice == 0 || proc->time_slice > rq->max_time_slice) {
        proc->time_slice = rq->max_time_slice;
    }
    proc->rq = rq;
    rq->proc_num ++;
}

// 出队：从队列中摘除进程并同步进程数
static void
RR_dequeue(struct run_queue *rq, struct proc_struct *proc) {
    assert(!list_empty(&(proc->run_link)) && proc->rq == rq);
    list_del_init(&(proc->run_link));
    rq->proc_num --;
}

// 选出下一个可运行进程：取队首；队列为空返回 NULL
static struct proc_struct *
RR_pick_next(struct run_queue *rq) {
    list_entry_t *le = list_next(&(rq->run_list));
    if (le != &(rq->run_list)) {
        return le2proc(le, run_link);
    }
    return NULL;
}

// 时间片处理：每来一个时钟中断消耗 1 个 tick；耗尽时请求重新调度
static void
RR_proc_tick(struct run_queue *rq, struct proc_struct *proc) {
    if (proc->time_slice > 0) {
        proc->time_slice --;
    }
    if (proc->time_slice == 0) {
        proc->need_resched = 1;
    }
}

// 把 RR 调度器接入统一调度框架
struct sched_class default_sched_class = {
    .name = "RR_scheduler",
    .init = RR_init,
    .enqueue = RR_enqueue,
    .dequeue = RR_dequeue,
    .pick_next = RR_pick_next,
    .proc_tick = RR_proc_tick,
};