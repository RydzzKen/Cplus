#define _POSIX_C_SOURCE 200809L
#include "async_io.h"
#include "compiler.h"
#include "coroutine.h"
#include "env.h"
#include "error.h"
#include "eval.h"
#include "module.h"
#include "parser.h"
#include "vm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <pthread.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define TASK_COUNT 1000

#ifdef HAVE_CURL
static int g_http_listener = -1;

static void *http_fixture_main(void *unused) {
    (void)unused;
    int client = accept(g_http_listener, NULL, NULL);
    if (client >= 0) {
        char request[2048];
        size_t used = 0;
        while (used + 1 < sizeof(request)) {
            ssize_t n = read(client, request + used, sizeof(request) - used - 1);
            if (n <= 0) break;
            used += (size_t)n;
            request[used] = '\0';
            if (strstr(request, "\r\n\r\n")) break;
        }
        static const char response[] =
            "HTTP/1.1 201 Created\r\n"
            "Content-Length: 5\r\n"
            "Connection: close\r\n"
            "X-Fixture: pool\r\n\r\n"
            "hello";
        (void)write(client, response, sizeof(response) - 1);
        close(client);
    }
    return NULL;
}

static int http_fixture_start(char *url, size_t url_size) {
    g_http_listener = socket(AF_INET, SOCK_STREAM, 0);
    if (g_http_listener < 0) return 0;
    int one = 1;
    setsockopt(g_http_listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(g_http_listener, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        listen(g_http_listener, 4) != 0) {
        close(g_http_listener);
        g_http_listener = -1;
        return 0;
    }
    socklen_t addr_len = sizeof(addr);
    if (getsockname(g_http_listener, (struct sockaddr *)&addr, &addr_len) != 0) {
        close(g_http_listener);
        g_http_listener = -1;
        return 0;
    }
    snprintf(url, url_size, "http://127.0.0.1:%u/worker",
             (unsigned)ntohs(addr.sin_port));
    return 1;
}
#endif

static char *read_source(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long size = ftell(f);
    if (size < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    char *source = malloc((size_t)size + 1);
    if (!source) {
        fclose(f);
        return NULL;
    }
    size_t n = fread(source, 1, (size_t)size, f);
    source[n] = '\0';
    fclose(f);
    return source;
}

static int number_at(Value array, int index, int expected) {
    Value *value = value_collection_at(array, index);
    return value && value->type == VAL_NUMBER && value->ival == expected;
}

static int is_fn(Value *v) {
    return v && (v->type == VAL_FUNC || v->type == VAL_VM_FUNC);
}

int main(int argc, char **argv) {
    int use_vm = 0;
    const char *src_path = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--vm") == 0) use_vm = 1;
        else src_path = argv[i];
    }
    if (!src_path) {
        fprintf(stderr, "usage: coroutine_harness [--vm] SOURCE.cp\n");
        return 2;
    }
    char *source = read_source(src_path);
    if (!source) return 2;

    module_init(argv[0], src_path);
    if (use_vm) module_set_runner(vm_run_parsed);
    cp_error_source_set(src_path, source);
    Node *program = parse(source);
    Env *root = env_new(NULL);
    cp_co_init();
    if (use_vm) {
        Program *bc = compile_program(program);
        snprintf(bc->source_path, sizeof bc->source_path, "%s", src_path);
        bc->source_text = source;
        Value r = vm_run_program(bc, root);
        value_free(r);
        /* biarkan bc hidup seperti module program */
    } else {
        eval_program(program, root);
    }

    Value *worker = env_get_local(root, "worker", 6);
    Value *trace = env_get_local(root, "trace", 5);
    Value *parent = env_get_local(root, "parent", 6);
    Value *recurse = env_get_local(root, "recurse", 7);
    Value *import_worker = env_get_local(root, "import_worker", 13);
    Value *failing_worker = env_get_local(root, "failing_worker", 14);
    Value *async_error_catcher = env_get_local(root, "async_error_catcher", 19);
    Value *detached_worker = env_get_local(root, "detached_worker", 15);
    Value *pool_fs_worker = env_get_local(root, "pool_fs_worker", 14);
    Value *pool_shell_worker = env_get_local(root, "pool_shell_worker", 17);
    Value *pool_quick_worker = env_get_local(root, "pool_quick_worker", 17);
    Value *pool_http_worker = env_get_local(root, "pool_http_worker", 16);
    if (!is_fn(worker) ||
        !trace || trace->type != VAL_ARRAY ||
        !is_fn(parent) ||
        !is_fn(recurse) ||
        !is_fn(import_worker) ||
        !is_fn(failing_worker) ||
        !is_fn(async_error_catcher) ||
        !is_fn(detached_worker) ||
        !is_fn(pool_fs_worker) ||
        !is_fn(pool_shell_worker) ||
        !is_fn(pool_quick_worker) ||
        !is_fn(pool_http_worker)) {
        fprintf(stderr, "coroutine harness source is missing expected definitions\n");
        return 1;
    }

    Value *park_result = env_get_local(root, "park_ok", 7);
    int park_tests_ok = park_result && park_result->type == VAL_NUMBER &&
                        park_result->ival == 1;

    int *ids = malloc(sizeof(int) * TASK_COUNT);
    int *sockets = malloc(sizeof(int) * TASK_COUNT);
    if (!ids || !sockets) return 2;
    int failed = 0;
    for (int i = 0; i < TASK_COUNT; i++) {
        int pair[2];
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, pair) != 0) {
            perror("socketpair");
            return 2;
        }
        if (write(pair[1], "x", 1) != 1) {
            perror("write");
            return 2;
        }
        close(pair[1]);
        int flags = fcntl(pair[0], F_GETFL, 0);
        if (flags < 0 || fcntl(pair[0], F_SETFL, flags | O_NONBLOCK) < 0) {
            perror("fcntl(O_NONBLOCK)");
            return 2;
        }
        sockets[i] = pair[0];

        Value *args = malloc(sizeof(Value));
        if (!args) return 2;
        args[0] = value_number(sockets[i]);
        ids[i] = cp_co_spawn(value_copy(*worker), args, 1);
        if (ids[i] < 0) {
            fprintf(stderr, "failed to create coroutine %d\n", i);
            return 1;
        }
    }

    /* Every task runs to the first evaluator checkpoint, in FIFO order. */
    cp_co_yield();
    int fair = value_collection_length(*trace) == TASK_COUNT;
    for (int i = 0; fair && i < TASK_COUNT; i++)
        fair = number_at(*trace, i, 1);

    int total = 0;
    for (int i = 0; i < TASK_COUNT; i++) {
        Value result = cp_co_await(ids[i]);
        if (result.type != VAL_BYTES || result.slen != 1 || result.sval[0] != 'x')
            failed = 1;
        else total++;
        value_free(result);
        close(sockets[i]);
    }

    Value *parent_args = malloc(sizeof(Value));
    if (!parent_args) return 2;
    parent_args[0] = value_number(40);
    int parent_id = cp_co_spawn(value_copy(*parent), parent_args, 1);
    if (parent_id < 0) return 1;
    Value nested = cp_co_await(parent_id);
    int nested_ok = nested.type == VAL_NUMBER && nested.ival == 41 &&
                    strcmp(cp_co_status(parent_id), "done") == 0;
    value_free(nested);

    Value *recurse_args = malloc(sizeof(Value));
    if (!recurse_args) return 2;
    recurse_args[0] = value_number(1000);
    int recurse_id = cp_co_spawn(value_copy(*recurse), recurse_args, 1);
    if (recurse_id < 0) return 1;
    Value recursive = cp_co_await(recurse_id);
    int recursion_ok = recursive.type == VAL_NUMBER && recursive.ival == 1000;
    value_free(recursive);

    int import_ids[32];
    int import_total = 0;
    for (int i = 0; i < 32; i++) {
        Value *args = malloc(sizeof(Value));
        if (!args) return 2;
        args[0] = value_number(i);
        import_ids[i] = cp_co_spawn(value_copy(*import_worker), args, 1);
        if (import_ids[i] < 0) return 1;
    }
    for (int i = 0; i < 32; i++) {
        Value result = cp_co_await(import_ids[i]);
        if (result.type != VAL_NUMBER) failed = 1;
        else import_total += result.ival;
        value_free(result);
    }

    Value *failure_args = malloc(sizeof(Value));
    if (!failure_args) return 2;
    failure_args[0] = value_number(7);
    int failure_id = cp_co_spawn(value_copy(*failing_worker), failure_args, 1);
    if (failure_id < 0) return 1;
    Value failure_result = cp_co_await(failure_id);
    int failure_ok = failure_result.type == VAL_NIL &&
                     strcmp(cp_co_status(failure_id), "failed") == 0;
    value_free(failure_result);
    int catcher_id = cp_co_spawn(value_copy(*async_error_catcher), NULL, 0);
    if (catcher_id < 0) return 1;
    Value caught_error = cp_co_await(catcher_id);
    int async_error_ok = caught_error.type == VAL_STRING &&
                         strstr(caught_error.sval, "unknown variable") != NULL;
    value_free(caught_error);

    char fixture_path[] = "/tmp/cplus-io-fixture-XXXXXX";
    int fixture_fd = mkstemp(fixture_path);
    static const unsigned char fixture_bytes[] = { 'A', 0, 'B', 255, 'Z' };
    int fixture_ok = fixture_fd >= 0 &&
                     write(fixture_fd, fixture_bytes, sizeof(fixture_bytes)) ==
                         (ssize_t)sizeof(fixture_bytes);
    if (fixture_fd >= 0) close(fixture_fd);
    if (!fixture_ok) {
        perror("create worker-pool fixture");
        return 2;
    }
    Value *fs_args = malloc(sizeof(Value));
    if (!fs_args) return 2;
    fs_args[0] = value_string(fixture_path, (int)strlen(fixture_path));
    int fs_id = cp_co_spawn(value_copy(*pool_fs_worker), fs_args, 1);
    if (fs_id < 0) return 1;

    int shell_id = cp_co_spawn(value_copy(*pool_shell_worker), NULL, 0);
    int quick_id = cp_co_spawn(value_copy(*pool_quick_worker), NULL, 0);
    if (shell_id < 0 || quick_id < 0) return 1;
#ifdef HAVE_CURL
    char http_url[128];
    pthread_t http_server;
    int http_ok = http_fixture_start(http_url, sizeof(http_url)) &&
                  pthread_create(&http_server, NULL, http_fixture_main, NULL) == 0;
    if (!http_ok) return 1;
    Value *http_args = malloc(sizeof(Value));
    if (!http_args) return 2;
    http_args[0] = value_string(http_url, (int)strlen(http_url));
    int http_id = cp_co_spawn(value_copy(*pool_http_worker), http_args, 1);
    if (http_id < 0) return 1;
#endif

    struct timespec quick_start, quick_end;
    clock_gettime(CLOCK_MONOTONIC, &quick_start);
    Value quick_result = cp_co_await(quick_id);
    clock_gettime(CLOCK_MONOTONIC, &quick_end);
    long quick_elapsed_ms =
        (quick_end.tv_sec - quick_start.tv_sec) * 1000L +
        (quick_end.tv_nsec - quick_start.tv_nsec) / 1000000L;
    int quick_ok = quick_result.type == VAL_NUMBER && quick_result.ival == 77 &&
                   quick_elapsed_ms < 400;
    value_free(quick_result);
    Value fs_result = cp_co_await(fs_id);
    int fs_ok = fs_result.type == VAL_BYTES &&
                fs_result.slen == (int)sizeof(fixture_bytes) &&
                memcmp(fs_result.sval, fixture_bytes, sizeof(fixture_bytes)) == 0;
    value_free(fs_result);
    Value shell_result = cp_co_await(shell_id);
    Value *shell_out = value_dict_get(shell_result, "out", 3);
    Value *shell_err = value_dict_get(shell_result, "err", 3);
    int shell_ok = shell_result.type == VAL_DICT &&
                   shell_out && shell_out->type == VAL_STRING &&
                   shell_out->slen == 8 && memcmp(shell_out->sval, "pool-out", 8) == 0 &&
                   shell_err && shell_err->type == VAL_STRING &&
                   shell_err->slen == 8 && memcmp(shell_err->sval, "pool-err", 8) == 0;
    value_free(shell_result);
#ifdef HAVE_CURL
    Value http_result = cp_co_await(http_id);
    Value *http_status = http_result.type == VAL_MODULE ?
                         env_get_local(http_result.env, "status_code", 11) : NULL;
    Value *http_headers = http_result.type == VAL_MODULE ?
                          env_get_local(http_result.env, "headers", 7) : NULL;
    Value *http_fixture = http_headers && http_headers->type == VAL_DICT ?
                          value_dict_get(*http_headers, "x-fixture", 9) : NULL;
    const char *http_body = value_response_text(http_result);
    int http_body_len = value_response_text_length(http_result);
    int http_result_ok = http_result.type == VAL_MODULE &&
                         http_status && http_status->type == VAL_NUMBER &&
                         http_status->ival == 201 &&
                         http_body && http_body_len == 5 &&
                         memcmp(http_body, "hello", 5) == 0 &&
                         http_fixture && http_fixture->type == VAL_STRING &&
                         http_fixture->slen == 4 &&
                         memcmp(http_fixture->sval, "pool", 4) == 0;
    value_free(http_result);
    pthread_join(http_server, NULL);
    close(g_http_listener);
    g_http_listener = -1;
#else
    int http_result_ok = 1;
#endif
    unlink(fixture_path);

    CPIORequest timeout_request = {
        .operation = CP_IO_SHELL_RUN,
        .a = "sleep 5",
        .a_len = 7,
        .operation_timeout_ms = 40
    };
    CPIOJob *timeout_job = cp_io_submit(&timeout_request);
    CPIOResult timeout_result;
    int timeout_done = timeout_job &&
                       cp_io_wait(timeout_job, -1, &timeout_result) ==
                           CP_WORK_WAIT_DONE &&
                       timeout_result.status == CP_WORK_ERROR &&
                       strstr(timeout_result.error, "timed out") != NULL;
    if (timeout_job) {
        cp_io_result_clear(&timeout_result);
        cp_io_release(timeout_job);
    }

    CPIORequest cancel_request = {
        .operation = CP_IO_SHELL_RUN,
        .a = "sleep 5",
        .a_len = 7,
        .operation_timeout_ms = 5000
    };
    CPIOJob *cancel_job = cp_io_submit(&cancel_request);
    CPIOResult cancel_result;
    int cancel_done = 0;
    if (cancel_job) {
        cp_io_cancel(cancel_job);
        cancel_done = cp_io_wait(cancel_job, 1000, &cancel_result) ==
                          CP_WORK_WAIT_DONE &&
                      cancel_result.status == CP_WORK_CANCELLED;
        cp_io_result_clear(&cancel_result);
        cp_io_release(cancel_job);
    }

    CPIORequest wait_timeout_request = {
        .operation = CP_IO_SHELL_RUN,
        .a = "sleep 5",
        .a_len = 7,
        .operation_timeout_ms = 5000
    };
    CPIOJob *wait_timeout_job = cp_io_submit(&wait_timeout_request);
    CPIOResult wait_timeout_result;
    int wait_timeout = wait_timeout_job &&
                       cp_io_wait(wait_timeout_job, 30, &wait_timeout_result) ==
                           CP_WORK_WAIT_TIMEOUT;
    if (wait_timeout_job) {
        int cancelled_after_timeout =
            cp_io_wait(wait_timeout_job, 1000, &wait_timeout_result) ==
                CP_WORK_WAIT_DONE &&
            wait_timeout_result.status == CP_WORK_CANCELLED;
        wait_timeout = wait_timeout && cancelled_after_timeout;
        cp_io_result_clear(&wait_timeout_result);
        cp_io_release(wait_timeout_job);
    }

    CPIOJob *blockers[4] = {0};
    int blockers_ok = 1;
    CPIORequest blocker_request = {
        .operation = CP_IO_SHELL_RUN,
        .a = "sleep 0.25",
        .a_len = 10,
        .operation_timeout_ms = 2000
    };
    for (int i = 0; i < 4; i++) {
        blockers[i] = cp_io_submit(&blocker_request);
        if (!blockers[i]) blockers_ok = 0;
    }
    CPIORequest queued_timeout_request = {
        .operation = CP_IO_SHELL_RUN,
        .a = "printf should-not-run",
        .a_len = 21,
        .operation_timeout_ms = 40
    };
    CPIOJob *queued_timeout_job = cp_io_submit(&queued_timeout_request);
    CPIOResult queued_timeout_result;
    int queued_timeout = queued_timeout_job &&
        cp_io_wait(queued_timeout_job, -1, &queued_timeout_result) ==
            CP_WORK_WAIT_DONE &&
        queued_timeout_result.status == CP_WORK_ERROR &&
        strstr(queued_timeout_result.error, "timed out") != NULL;
    if (queued_timeout_job) {
        cp_io_result_clear(&queued_timeout_result);
        cp_io_release(queued_timeout_job);
    }
    for (int i = 0; i < 4; i++) {
        CPIOResult blocker_result;
        if (!blockers[i] ||
            cp_io_wait(blockers[i], 3000, &blocker_result) != CP_WORK_WAIT_DONE ||
            blocker_result.status != CP_WORK_OK)
            blockers_ok = 0;
        if (blockers[i]) {
            cp_io_result_clear(&blocker_result);
            cp_io_release(blockers[i]);
        }
    }

    int detached_id = cp_co_spawn(value_copy(*detached_worker), NULL, 0);
    if (detached_id < 0) return 1;
    cp_co_shutdown();
    cp_io_shutdown();
    const char *path = getenv("PATH");
    if (!path) path = "/usr/local/bin:/usr/bin:/bin";
    CPIORequest restart_request = {
        .operation = CP_IO_SHELL_WHICH,
        .a = "sh",
        .a_len = 2,
        .b = path,
        .b_len = strlen(path)
    };
    CPIOResult restart_result;
    int restarted = cp_io_execute(&restart_request, &restart_result) &&
                    restart_result.status == CP_WORK_OK &&
                    restart_result.code == 1;
    cp_io_result_clear(&restart_result);
    cp_io_shutdown();
    cp_cleanup_thread_cleanup();
    env_force_free(root);
    env_thread_cleanup();
    free(ids);
    free(sockets);
    free(source);

    if (!fair || total != TASK_COUNT || !nested_ok || !recursion_ok ||
        import_total != 992 || !failure_ok || !quick_ok || !fs_ok || !shell_ok ||
        !http_result_ok || !timeout_done || !cancel_done || !wait_timeout ||
        !blockers_ok || !queued_timeout || !restarted || !async_error_ok ||
        !park_tests_ok) {
        fprintf(stderr, "harness failed: fair=%d nested=%d recursion=%d imports=%d "
                "errors=%d quick=%d fs=%d shell=%d http=%d timeout=%d cancel=%d "
                "wait_timeout=%d blockers=%d queued_timeout=%d restart=%d "
                "async_error=%d park=%d\n",
                fair, nested_ok, recursion_ok, import_total, failure_ok, quick_ok,
                fs_ok, shell_ok, http_result_ok, timeout_done, cancel_done,
                wait_timeout, blockers_ok, queued_timeout, restarted, async_error_ok,
                park_tests_ok);
        return 1;
    }
    printf("coroutines %d sockets %d done\n", TASK_COUNT, total);
    printf("nested 41 recursion 1000 imports 992 done\n");
    printf("failed true failed detached %d\n", detached_id > 0);
    printf("async error caught done\n");
    printf("park wake timeout done\n");
    printf("pool fs shell http quick timeout cancel restart done\n");
    return failed ? 1 : 0;
}
