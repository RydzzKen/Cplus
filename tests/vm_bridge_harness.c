/* Harness uji jembatan fungsi AST <-> VM (Fase 1).
 *
 * Memastikan:
 * 1. VM dapat memanggil fungsi yang dibuat backend AST (termasuk default/kwargs).
 * 2. AST dapat memanggil fungsi closure bytecode (VAL_VM_FUNC) dan melewati
 *    error arity VM ke try/catch AST tanpa bocor/crash.
 */
#include "async_io.h"
#include "compiler.h"
#include "coroutine.h"
#include "error.h"
#include "eval.h"
#include "multiprocessing_native.h"
#include "parser.h"
#include "vm.h"
#include <stdio.h>
#include <string.h>

static void run_ast(const char *src, Env *env) {
    cp_error_source_set("<ast>", src);
    Node *prog = parse(src);
    eval_program(prog, env);
}

static Program *run_vm(const char *src, Env *env) {
    cp_error_source_set("<vm>", src);
    Node *prog = parse(src);
    Program *bc = compile_program(prog);
    Value r = vm_run_program(bc, env);
    value_free(r);
    return bc;
}

int main(void) {
    Env *env = env_new(NULL);

    /* 1. Fungsi AST di globals dipanggil dari kode VM: top-level, closure
     *    AST yang menangkap Env, dan rekursi silang AST<->VM. */
    run_ast(
        "fn ast_add(a, b = 10) { return a + b }\n"
        "fn ast_hook(name) { return \"ast:\" + name }\n"
        "fn ast_make(k) { return fn(x) { return x * k } }\n"
        "let ast_times3 = ast_make(3)\n"
        "fn ast_step(n) { if n <= 0 { return 0 } return 1 + vm_step(n - 1) }\n",
        env);

    const char *vm_src =
        "fn vm_mul(a, b = 2) { return a * b }\n"
        "fn vm_hook(name) { return \"hook:\" + name }\n"
        "fn vm_make(k) { return fn(x) { return x + k } }\n"
        "let vm_add5 = vm_make(5)\n"
        "fn vm_step(n) { if n <= 0 { return 0 } return 10 + ast_step(n - 1) }\n"
        "let dvm = {\"__getattr__\": ast_hook}\n"
        "print(ast_add(2), ast_add(2, b = 20), vm_mul(3), vm_mul(3, b = 4))\n"
        "print(ast_times3(4), vm_add5(7), dvm.xyz)\n"
        "print(ast_step(3))\n";
    Program *bc = run_vm(vm_src, env);

    /* 2. Fungsi VM (didefinisikan program sebelumnya) dipanggil dari AST,
     *    termasuk closure ber-upvalue dan error arity yang ditangkap
     *    try/catch AST. */
    run_ast(
        "print(vm_mul(5), vm_mul(5, b = 6))\n"
        "try { vm_mul() } catch e { print(\"caught:\", e) }\n",
        env);

    /* 3. Hook dictionary AST yang memanggil fungsi VM (jalur
     *    cp_member_get/cp_index_get -> eval_call_value -> vm_call_function). */
    run_ast(
        "let d = {\"__getattr__\": vm_hook, \"__getindex__\": vm_add5}\n"
        "print(d.abc, d[7])\n",
        env);

    cp_co_shutdown();
    cp_io_shutdown();
    cp_cleanup_thread_cleanup();
    mp_process_shutdown();
    env_force_free(env);
    program_free(bc);
    env_thread_cleanup();
    return 0;
}
