#ifndef CPLUS_ASYNC_IO_H
#define CPLUS_ASYNC_IO_H

#include "worker_pool.h"
#include <stddef.h>
#include <stdint.h>

typedef enum {
    CP_IO_FS_READ = 1,
    CP_IO_FS_READ_RANGE,
    CP_IO_FS_WRITE,
    CP_IO_FS_APPEND,
    CP_IO_FS_EXISTS,
    CP_IO_FS_IS_FILE,
    CP_IO_FS_IS_DIR,
    CP_IO_FS_MKDIR,
    CP_IO_FS_REMOVE,
    CP_IO_FS_RENAME,
    CP_IO_FS_SIZE,
    CP_IO_FS_MTIME,
    CP_IO_FS_LIST,
    CP_IO_FS_REALPATH,
    CP_IO_FS_IS_SYMLINK,
    CP_IO_FS_STAT,
    CP_IO_FS_TRUNCATE,
    CP_IO_FS_CHMOD,
    CP_IO_FS_WRITE_ATOMIC,
    CP_IO_SHELL_RUN,
    CP_IO_SHELL_EXEC,
    CP_IO_SHELL_WHICH,
    CP_IO_HTTP_REQUEST
} CPIOOperation;

typedef struct {
    CPIOOperation operation;
    const void *a;
    size_t a_len;
    const void *b;
    size_t b_len;
    int64_t x;   /* read_range/truncate: offset atau ukuran; chmod: mode */
    int64_t y;   /* read_range: length */
    int operation_timeout_ms;       /* 0 = no worker-side deadline */
} CPIORequest;

/* Payload hasil CP_IO_FS_STAT; dikirim sebagai byte di hasil worker. */
typedef struct {
    int64_t mode;
    int64_t size;
    int64_t mtime;
    int64_t is_file;
    int64_t is_dir;
    int64_t is_symlink;
} CPIOStat;

typedef CPWorkerJob CPIOJob;
typedef CPWorkerResult CPIOResult;

/* Submit copies every input byte before returning. No Value/Env pointer or
 * interpreter-owned storage is retained by a worker. */
CPIOJob *cp_io_submit(const CPIORequest *request);
int      cp_io_wait(CPIOJob *job, int timeout_ms, CPIOResult *result);
void     cp_io_cancel(CPIOJob *job);
void     cp_io_release(CPIOJob *job);
void     cp_io_result_clear(CPIOResult *result);
int      cp_io_execute(const CPIORequest *request, CPIOResult *result);
void     cp_io_shutdown(void);

#endif
