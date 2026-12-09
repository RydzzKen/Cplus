#include "coroutine.h"
#include "env.h"
#include "error.h"
#include "eval.h"
#include "module.h"
#include "parser.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#define TASK_COUNT 1000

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

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: coroutine_harness SOURCE.cp\n");
        return 2;
    }
    char *source = read_source(argv[1]);
    if (!source) return 2;

    module_init(argv[0], argv[1]);
    cp_error_source_set(argv[1], source);
    Node *program = parse(source);
    Env *root = env_new(NULL);
    cp_co_init();
    eval_program(program, root);

    Value *worker = env_get_local(root, "worker", 6);
    Value *trace = env_get_local(root, "trace", 5);
    Value *parent = env_get_local(root, "parent", 6);
    Value *recurse = env_get_local(root, "recurse", 7);
    Value *import_worker = env_get_local(root, "import_worker", 13);
    Value *failing_worker = env_get_local(root, "failing_worker", 14);
    Value *detached_worker = env_get_local(root, "detached_worker", 15);
    if (!worker || worker->type != VAL_FUNC ||
        !trace || trace->type != VAL_ARRAY ||
        !parent || parent->type != VAL_FUNC ||
        !recurse || recurse->type != VAL_FUNC ||
        !import_worker || import_worker->type != VAL_FUNC ||
        !failing_worker || failing_worker->type != VAL_FUNC ||
        !detached_worker || detached_worker->type != VAL_FUNC) {
        fprintf(stderr, "coroutine harness source is missing expected definitions\n");
        return 1;
    }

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
        if (result.type != VAL_STRING || result.slen != 1 || result.sval[0] != 'x')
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

    int detached_id = cp_co_spawn(value_copy(*detached_worker), NULL, 0);
    if (detached_id < 0) return 1;
    cp_co_shutdown();
    cp_cleanup_thread_cleanup();
    env_force_free(root);
    env_thread_cleanup();
    free(ids);
    free(sockets);
    free(source);

    if (!fair || total != TASK_COUNT || !nested_ok || !recursion_ok ||
        import_total != 992 || !failure_ok) {
        fprintf(stderr, "coroutine harness assertion failed: fair=%d total=%d nested=%d recursion=%d imports=%d failed=%d\n",
                fair, total, nested_ok, recursion_ok, import_total, failure_ok);
        return 1;
    }
    printf("coroutines %d sockets %d done\n", TASK_COUNT, total);
    printf("nested 41 recursion 1000 imports 992 done\n");
    printf("failed true failed detached %d\n", detached_id > 0);
    return failed ? 1 : 0;
}
