#define _POSIX_C_SOURCE 200809L
#include "worker_pool.h"
#include "coroutine.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CP_WORKER_COUNT 4
#define CP_WORKER_QUEUE_MAX 256

enum { JOB_QUEUED = 0, JOB_RUNNING, JOB_DONE };

struct CPWorkerJob {
    CPWorkerFn fn;
    unsigned char *input;
    size_t input_len;
    int operation_timeout_ms;
    struct timespec submitted_at;
    atomic_int cancelled;
    int state;
    int refs;                       /* caller + queue/worker */
    int result_taken;
    CPWorkerResult result;
    pthread_cond_t cv;
    struct CPWorkerJob *queue_next;
    struct CPWorkerJob *all_next;
};

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_queue_cv = PTHREAD_COND_INITIALIZER;
static pthread_t g_workers[CP_WORKER_COUNT];
static int g_worker_count = 0;
static int g_initialized = 0;
static int g_shutdown = 0;
static int g_queue_count = 0;
static CPWorkerJob *g_queue_head = NULL;
static CPWorkerJob *g_queue_tail = NULL;
static CPWorkerJob *g_jobs = NULL;

void cp_worker_result_clear(CPWorkerResult *result) {
    if (!result) return;
    free(result->data);
    free(result->aux);
    memset(result, 0, sizeof(*result));
}

static void job_free(CPWorkerJob *job) {
    cp_worker_result_clear(&job->result);
    free(job->input);
    pthread_cond_destroy(&job->cv);
    free(job);
}

static void job_remove_locked(CPWorkerJob *job) {
    CPWorkerJob **link = &g_jobs;
    while (*link && *link != job) link = &(*link)->all_next;
    if (*link) *link = job->all_next;
}

static void job_unref_locked(CPWorkerJob *job) {
    if (--job->refs == 0) {
        job_remove_locked(job);
        job_free(job);
    }
}

static CPWorkerJob *queue_pop_locked(void) {
    CPWorkerJob *job = g_queue_head;
    if (!job) return NULL;
    g_queue_head = job->queue_next;
    if (!g_queue_head) g_queue_tail = NULL;
    job->queue_next = NULL;
    g_queue_count--;
    return job;
}

static void *worker_main(void *unused) {
    (void)unused;
    for (;;) {
        pthread_mutex_lock(&g_mu);
        while (!g_queue_head && !g_shutdown)
            pthread_cond_wait(&g_queue_cv, &g_mu);
        if (!g_queue_head && g_shutdown) {
            pthread_mutex_unlock(&g_mu);
            return NULL;
        }
        CPWorkerJob *job = queue_pop_locked();
        job->state = JOB_RUNNING;
        int skip = g_shutdown || atomic_load_explicit(&job->cancelled,
                                                       memory_order_relaxed);
        int timed_out = !skip && cp_worker_timed_out(job);
        pthread_mutex_unlock(&g_mu);

        CPWorkerResult result;
        memset(&result, 0, sizeof(result));
        if (skip) {
            result.status = CP_WORK_CANCELLED;
        } else if (timed_out) {
            result.status = CP_WORK_ERROR;
            snprintf(result.error, sizeof(result.error), "operation timed out");
        } else {
            job->fn(job, job->input, job->input_len, &result);
            if (atomic_load_explicit(&job->cancelled, memory_order_relaxed)) {
                cp_worker_result_clear(&result);
                result.status = CP_WORK_CANCELLED;
            } else if (result.status == CP_WORK_OK &&
                       cp_worker_timed_out(job)) {
                cp_worker_result_clear(&result);
                result.status = CP_WORK_ERROR;
                snprintf(result.error, sizeof(result.error), "operation timed out");
            }
        }

        pthread_mutex_lock(&g_mu);
        job->result = result;
        job->state = JOB_DONE;
        pthread_cond_broadcast(&job->cv);
        job_unref_locked(job);       /* release queue/worker ownership */
        pthread_mutex_unlock(&g_mu);
    }
}

int cp_worker_init(void) {
    pthread_mutex_lock(&g_mu);
    if (g_initialized) {
        int okay = !g_shutdown;
        pthread_mutex_unlock(&g_mu);
        return okay;
    }
    g_shutdown = 0;
    g_queue_count = 0;
    g_queue_head = g_queue_tail = NULL;
    g_worker_count = 0;
    g_initialized = 1;
    for (int i = 0; i < CP_WORKER_COUNT; i++) {
        int rc = pthread_create(&g_workers[i], NULL, worker_main, NULL);
        if (rc != 0) {
            g_shutdown = 1;
            pthread_cond_broadcast(&g_queue_cv);
            int count = g_worker_count;
            pthread_mutex_unlock(&g_mu);
            for (int j = 0; j < count; j++) pthread_join(g_workers[j], NULL);
            pthread_mutex_lock(&g_mu);
            g_worker_count = 0;
            g_initialized = 0;
            pthread_mutex_unlock(&g_mu);
            return 0;
        }
        g_worker_count++;
    }
    pthread_mutex_unlock(&g_mu);
    return 1;
}

CPWorkerJob *cp_worker_submit(CPWorkerFn fn,
                              const void *input, size_t input_len,
                              int operation_timeout_ms) {
    if (!fn || (input_len && !input) || operation_timeout_ms < 0)
        return NULL;
    if (!cp_worker_init()) return NULL;

    CPWorkerJob *job = calloc(1, sizeof(*job));
    if (!job) return NULL;
    if (input_len) {
        job->input = malloc(input_len);
        if (!job->input) {
            free(job);
            return NULL;
        }
        memcpy(job->input, input, input_len);
    }
    if (pthread_cond_init(&job->cv, NULL) != 0) {
        free(job->input);
        free(job);
        return NULL;
    }
    job->fn = fn;
    job->input_len = input_len;
    job->operation_timeout_ms = operation_timeout_ms;
    job->refs = 2;
    job->state = JOB_QUEUED;
    clock_gettime(CLOCK_MONOTONIC, &job->submitted_at);
    atomic_init(&job->cancelled, 0);

    pthread_mutex_lock(&g_mu);
    if (g_shutdown || g_queue_count >= CP_WORKER_QUEUE_MAX) {
        pthread_mutex_unlock(&g_mu);
        job->refs = 1;
        job_free(job);
        return NULL;
    }
    job->all_next = g_jobs;
    g_jobs = job;
    if (g_queue_tail) g_queue_tail->queue_next = job;
    else g_queue_head = job;
    g_queue_tail = job;
    g_queue_count++;
    pthread_cond_signal(&g_queue_cv);
    pthread_mutex_unlock(&g_mu);
    return job;
}

static void deadline_after_ms(struct timespec *deadline, int timeout_ms) {
    clock_gettime(CLOCK_REALTIME, deadline);
    deadline->tv_sec += timeout_ms / 1000;
    deadline->tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (deadline->tv_nsec >= 1000000000L) {
        deadline->tv_sec++;
        deadline->tv_nsec -= 1000000000L;
    }
}

int cp_worker_wait(CPWorkerJob *job, int wait_timeout_ms,
                   CPWorkerResult *result) {
    if (!job || !result || wait_timeout_ms < -1) return CP_WORK_WAIT_ERROR;
    memset(result, 0, sizeof(*result));

    cp_co_block_begin();
    pthread_mutex_lock(&g_mu);
    int wait_rc = 0;
    struct timespec deadline;
    if (wait_timeout_ms >= 0) deadline_after_ms(&deadline, wait_timeout_ms);
    while (job->state != JOB_DONE && wait_rc == 0) {
        if (wait_timeout_ms < 0)
            wait_rc = pthread_cond_wait(&job->cv, &g_mu);
        else
            wait_rc = pthread_cond_timedwait(&job->cv, &g_mu, &deadline);
    }
    if (job->state != JOB_DONE) {
        if (wait_rc == ETIMEDOUT || wait_timeout_ms == 0) {
            atomic_store_explicit(&job->cancelled, 1, memory_order_relaxed);
            pthread_cond_broadcast(&g_queue_cv);
            pthread_mutex_unlock(&g_mu);
            cp_co_block_end();
            return CP_WORK_WAIT_TIMEOUT;
        }
        if (wait_rc != 0) {
            pthread_mutex_unlock(&g_mu);
            cp_co_block_end();
            return CP_WORK_WAIT_ERROR;
        }
    }
    if (job->state != JOB_DONE) {
        pthread_mutex_unlock(&g_mu);
        cp_co_block_end();
        return CP_WORK_WAIT_ERROR;
    }
    if (!job->result_taken) {
        *result = job->result;
        memset(&job->result, 0, sizeof(job->result));
        job->result_taken = 1;
    } else {
        result->status = CP_WORK_ERROR;
        snprintf(result->error, sizeof(result->error), "job result already consumed");
    }
    pthread_mutex_unlock(&g_mu);
    cp_co_block_end();
    return CP_WORK_WAIT_DONE;
}

void cp_worker_cancel(CPWorkerJob *job) {
    if (job) atomic_store_explicit(&job->cancelled, 1, memory_order_relaxed);
}

int cp_worker_cancelled(const CPWorkerJob *job) {
    return job && atomic_load_explicit(&job->cancelled, memory_order_relaxed);
}

int cp_worker_timed_out(const CPWorkerJob *job) {
    if (!job || job->operation_timeout_ms <= 0) return 0;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    int64_t elapsed = (int64_t)(now.tv_sec - job->submitted_at.tv_sec) * 1000 +
                      (now.tv_nsec - job->submitted_at.tv_nsec) / 1000000;
    return elapsed >= job->operation_timeout_ms;
}

int cp_worker_remaining_timeout_ms(const CPWorkerJob *job) {
    if (!job || job->operation_timeout_ms <= 0) return 0;
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    int64_t elapsed = (int64_t)(now.tv_sec - job->submitted_at.tv_sec) * 1000 +
                      (now.tv_nsec - job->submitted_at.tv_nsec) / 1000000;
    int64_t remaining = (int64_t)job->operation_timeout_ms - elapsed;
    if (remaining <= 0) return -1;
    return remaining > INT32_MAX ? INT32_MAX : (int)remaining;
}

void cp_worker_release(CPWorkerJob *job) {
    if (!job) return;
    pthread_mutex_lock(&g_mu);
    job_unref_locked(job);
    pthread_mutex_unlock(&g_mu);
}

void cp_worker_shutdown(void) {
    pthread_mutex_lock(&g_mu);
    if (!g_initialized || g_shutdown) {
        pthread_mutex_unlock(&g_mu);
        return;
    }
    g_shutdown = 1;
    for (CPWorkerJob *job = g_jobs; job; job = job->all_next)
        atomic_store_explicit(&job->cancelled, 1, memory_order_relaxed);
    pthread_cond_broadcast(&g_queue_cv);
    int count = g_worker_count;
    pthread_mutex_unlock(&g_mu);

    for (int i = 0; i < count; i++) pthread_join(g_workers[i], NULL);

    pthread_mutex_lock(&g_mu);
    g_worker_count = 0;
    g_initialized = 0;
    pthread_mutex_unlock(&g_mu);
}

/* Fork-safety: worker thread parent tidak ikut ke child. Buang antrian/job
 * warisan dan tandai belum terinisialisasi supaya lazy init membuat pool
 * baru milik child. */
void cp_worker_after_fork_child(void) {
    pthread_mutex_lock(&g_mu);
    g_worker_count = 0;
    g_initialized = 0;
    g_shutdown = 0;
    g_queue_count = 0;
    g_queue_head = NULL;
    g_queue_tail = NULL;
    g_jobs = NULL;
    /* Kondvar antrian bisa menyimpan penunggu parent; buat ulang. */
    (void)pthread_cond_init(&g_queue_cv, NULL);
    pthread_mutex_unlock(&g_mu);
}

int cp_worker_pending_jobs(void) {
    pthread_mutex_lock(&g_mu);
    int pending = 0;
    for (CPWorkerJob *job = g_jobs; job; job = job->all_next)
        if (job->state == JOB_QUEUED || job->state == JOB_RUNNING) pending++;
    pthread_mutex_unlock(&g_mu);
    return pending;
}

void cp_worker_fork_lock(void) {
    pthread_mutex_lock(&g_mu);
}

void cp_worker_fork_unlock(void) {
    pthread_mutex_unlock(&g_mu);
}
