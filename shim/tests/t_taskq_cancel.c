// SPDX-License-Identifier: BSD-2-Clause
// extract: shim/src/fbsd/xg_task.c xg_tq_worker xg_tq_running taskqueue_enqueue_flags taskqueue_enqueue taskqueue_cancel taskqueue_drain xg_tq_busy taskqueue_drain_all
// Real queue functions and pthread primitives. Hold a worker in a task while
// another thread cancels, requeues and drains work, as LinuxKPI kthread does.
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/queue.h>
#include <time.h>

#define TASKQUEUE_FAIL_IF_PENDING 1
#define TASKQUEUE_FAIL_IF_CANCELING 2
#define XG_TQ_THREADS 8
#define XG_TD_MUST 1
#define xg_td_enter(x) ((void)(x))
#define xg_td_leave() ((void)0)
#define curthread ((void *)1)
#define thread_terminate(t) ((void)0)
#define free(p,kind) free(p)
#define mtx_lock(p) assert(!pthread_mutex_lock(p))
#define mtx_unlock(p) assert(!pthread_mutex_unlock(p))
#define cv_signal(c) assert(!pthread_cond_signal(c))
#define cv_broadcast(c) assert(!pthread_cond_broadcast(c))
struct task {
    STAILQ_ENTRY(task) ta_link;
    uint16_t ta_pending;
    uint8_t ta_priority;
    void (*ta_func)(void *, int);
    void *ta_context;
};
struct taskqueue {
    STAILQ_HEAD(, task) tq_queue;
    pthread_mutex_t tq_mutex;
    pthread_cond_t tq_cv, tq_idle;
    struct task *tq_running[XG_TQ_THREADS];
    int tq_canceling[XG_TQ_THREADS];
    void *tq_td[XG_TQ_THREADS];
    int tq_nthreads, tq_exit, tq_alive;
};
struct xg_tq_arg { struct taskqueue *tq; int slot; };
static struct taskqueue q = {.tq_mutex=PTHREAD_MUTEX_INITIALIZER,
    .tq_cv=PTHREAD_COND_INITIALIZER, .tq_idle=PTHREAD_COND_INITIALIZER, .tq_nthreads=1, .tq_alive=1};
static pthread_cond_t phase = PTHREAD_COND_INITIALIZER;
static int waiting;
static void cv_wait(pthread_cond_t *c, pthread_mutex_t *m)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 4;
    if (c == &q.tq_idle) {
        ++waiting;
        cv_broadcast(&phase);
    }
    assert(!pthread_cond_timedwait(c, m, &ts));
}
#include "t_taskq_cancel.inc"

static const int flags = TASKQUEUE_FAIL_IF_CANCELING | TASKQUEUE_FAIL_IF_PENDING;
static struct task busy, pending, low, high, peer;
static int started, release, done, failed, order[8], pos;
#define CHECK(name, x) do { if (!(x)) { printf("FAIL %s\n", name); ++failed; } else printf("ok %s\n", name); } while (0)
static void hold(void *ctx, int n)
{
    mtx_lock(&q.tq_mutex);
    started++;
    cv_broadcast(&phase);
    while (!release) cv_wait(&phase, &q.tq_mutex);
    mtx_unlock(&q.tq_mutex);
}
static void record(void *ctx, int n)
{
    assert(pos < 8);
    order[pos++] = (int)(intptr_t)ctx * 10 + n;
}
static void *worker(void *arg) { xg_tq_worker(arg, 0); return NULL; }
static void *drain(void *arg)
{
    taskqueue_drain(&q, arg);
    mtx_lock(&q.tq_mutex);
    done = 1;
    cv_broadcast(&phase);
    mtx_unlock(&q.tq_mutex);
    return NULL;
}
int main(void)
{
    setbuf(stdout, NULL);
    STAILQ_INIT(&q.tq_queue);
    busy.ta_func = hold;
    low = (struct task){.ta_func=record, .ta_context=(void *)1};
    high = (struct task){.ta_priority=7, .ta_func=record, .ta_context=(void *)2};
    peer = (struct task){.ta_priority=7, .ta_func=record, .ta_context=(void *)3};
    pthread_t thread, waiter;
    struct xg_tq_arg *arg = calloc(1, sizeof *arg);
    assert(arg);
    arg->tq = &q;
    assert(!taskqueue_enqueue(&q, &busy));
    assert(!pthread_create(&thread, NULL, worker, arg));
    mtx_lock(&q.tq_mutex);
    while (!started) cv_wait(&phase, &q.tq_mutex);
    mtx_unlock(&q.tq_mutex);
    unsigned n = 0;
    CHECK("running work can enqueue before cancellation", !taskqueue_enqueue_flags(&q, &busy, flags));
    CHECK("duplicate is refused", taskqueue_enqueue_flags(&q, &busy, flags) == EEXIST);
    CHECK("cancel returns pending count", taskqueue_cancel(&q, &busy, &n) == EBUSY && n == 1);
    CHECK("kthread cannot requeue canceling callback", taskqueue_enqueue_flags(&q, &busy, flags) == ECANCELED);
    assert(taskqueue_cancel(&q, &busy, NULL) == EBUSY);
    CHECK("ordinary requeue still allowed", !taskqueue_enqueue(&q, &busy));
    CHECK("canceling precedes pending", taskqueue_enqueue_flags(&q, &busy, flags) == ECANCELED);
    assert(taskqueue_cancel(&q, &busy, NULL) == EBUSY);
    assert(!taskqueue_enqueue(&q, &pending));
    assert(!pthread_create(&waiter, NULL, drain, &pending));
    mtx_lock(&q.tq_mutex);
    while (!waiting) cv_wait(&phase, &q.tq_mutex);
    mtx_unlock(&q.tq_mutex);
    CHECK("remove last queued callback", !taskqueue_cancel(&q, &pending, &n) && n == 1);
    mtx_lock(&q.tq_mutex);
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec++;
    while (!done && !pthread_cond_timedwait(&phase, &q.tq_mutex, &ts)) {}
    CHECK("drain completes without unrelated work retiring", done);
    mtx_unlock(&q.tq_mutex);
    assert(!taskqueue_enqueue(&q, &low));
    assert(!taskqueue_enqueue(&q, &high));
    assert(!taskqueue_enqueue(&q, &peer));
    assert(!taskqueue_enqueue(&q, &high));
    mtx_lock(&q.tq_mutex);
    release = 1;
    cv_broadcast(&phase);
    mtx_unlock(&q.tq_mutex);
    assert(!pthread_join(waiter, NULL));
    taskqueue_drain_all(&q);
    CHECK("descending priority, FIFO for ties and no double insertion",
          pos == 3 && order[0] == 22 && order[1] == 31 && order[2] == 11);
    CHECK("same work reusable after return", !taskqueue_enqueue_flags(&q, &busy, flags));
    taskqueue_drain(&q, &busy);
    mtx_lock(&q.tq_mutex);
    CHECK("no residue", started == 2 && !q.tq_canceling[0] && !xg_tq_busy(&q));
    q.tq_exit = 1;
    cv_signal(&q.tq_cv);
    mtx_unlock(&q.tq_mutex);
    assert(!pthread_join(thread, NULL) && !q.tq_alive);
    return failed != 0;
}
