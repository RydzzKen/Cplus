#ifndef CPLUS_WORKER_POOL_H
#define CPLUS_WORKER_POOL_H

#include <stddef.h>
#include <stdint.h>

typedef struct CPWorkerJob CPWorkerJob;

enum {
    CP_WORK_OK = 0,
    CP_WORK_ERROR,
    CP_WORK_CANCELLED
};

enum {
    CP_WORK_WAIT_ERROR = -1,
    CP_WORK_WAIT_TIMEOUT = 0,
    CP_WORK_WAIT_DONE = 1
};

/* Byte-only result crossing the worker/interpreter boundary. */
typedef struct {
    int status;
    int64_t code;   /* status kecil, atau ukuran file / mtime (fs) */
    unsigned char *data;
    size_t data_len;
    unsigned char *aux;
    size_t aux_len;
    char error[512];
} CPWorkerResult;

/* Worker callbacks receive only copied bytes and scheduler metadata. They
 * must not use Value, Env, evaluator TLS, or call cp_abort(). */
typedef void (*CPWorkerFn)(CPWorkerJob *job,
                           const unsigned char *input, size_t input_len,
                           CPWorkerResult *result);

int           cp_worker_init(void);
CPWorkerJob  *cp_worker_submit(CPWorkerFn fn,
                               const void *input, size_t input_len,
                               int operation_timeout_ms);
int           cp_worker_wait(CPWorkerJob *job, int wait_timeout_ms,
                             CPWorkerResult *result);
void          cp_worker_cancel(CPWorkerJob *job);
int           cp_worker_cancelled(const CPWorkerJob *job);
int           cp_worker_timed_out(const CPWorkerJob *job);
int           cp_worker_remaining_timeout_ms(const CPWorkerJob *job);
void          cp_worker_release(CPWorkerJob *job);
void          cp_worker_result_clear(CPWorkerResult *result);
void          cp_worker_shutdown(void);

/* Fork-safety: reset state worker pool di proses child. */
void          cp_worker_after_fork_child(void);
int           cp_worker_pending_jobs(void);
void          cp_worker_fork_lock(void);
void          cp_worker_fork_unlock(void);

#endif
