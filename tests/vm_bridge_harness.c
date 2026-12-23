/* Harness uji jembatan fungsi AST <-> VM (Fase 1-2).
 *
 * Memastikan:
 * 1. VM dapat memanggil fungsi yang dibuat backend AST (termasuk default/kwargs).
 * 2. AST dapat memanggil fungsi closure bytecode (VAL_VM_FUNC) dan melewati
 *    error arity VM ke try/catch AST tanpa bocor/crash.
 * 3. Modul/objek native (json, multiprocessing_native) berjalan lewat VM dan
 *    jembatan dua arah, termasuk pesan error + caret yang identik dengan AST.
 */
#define _POSIX_C_SOURCE 200809L
#include "async_io.h"
#include "compiler.h"
#include "coroutine.h"
#include "error.h"
#include "eval.h"
#include "module.h"
#include "multiprocessing_native.h"
#include "parser.h"
#include "vm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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


static int capture_program(const char *src, Env *env, int use_vm,
                           char *err, size_t errcap) {
    cp_error_source_set("<native>", src);
    Node *prog = parse(src);
    Program *bc = use_vm ? compile_program(prog) : NULL;
    int saved_depth = eval_depth_get();
    FILE *tmp = tmpfile();
    if (!tmp) {
        if (bc) program_free(bc);
        return -1;
    }
    fflush(stdout);
    fflush(stderr);
    int saved_fd = dup(fileno(stderr));
    if (saved_fd < 0) {
        fclose(tmp);
        if (bc) program_free(bc);
        return -1;
    }
    dup2(fileno(tmp), fileno(stderr));
    clearerr(stderr);
    cp_error_source_set("<native>", src);
    Env *local = env_new(env);
    cp_error_arm(1);
    int rc = 0;
    if (setjmp(*cp_error_jmp()) == 0) {
        if (use_vm) {
            Value r = vm_run_program(bc, local);
            value_free(r);
        } else {
            eval_program(prog, local);
        }
    } else {
        rc = 1;
    }
    cp_error_arm(0);
    fflush(stderr);
    dup2(saved_fd, fileno(stderr));
    close(saved_fd);
    clearerr(stderr);
    env_release(local);
    env_thread_cleanup();
    if (bc) program_free(bc);
    eval_depth_set(saved_depth);
    cp_try_reset();
    fseek(tmp, 0, SEEK_SET);
    size_t n = errcap > 0 ? fread(err, 1, errcap - 1, tmp) : 0;
    if (errcap > 0) err[n] = '\0';
    fclose(tmp);
    return rc;
}

static void check_native_diag(Env *env, const char *name, const char *src,
                              int *ok, int *bad) {
    char ast_err[4096], vm_err[4096];
    int arc = capture_program(src, env, 0, ast_err, sizeof ast_err);
    int vrc = capture_program(src, env, 1, vm_err, sizeof vm_err);
    if (arc == vrc && strcmp(ast_err, vm_err) == 0) {
        (*ok)++;
        return;
    }
    (*bad)++;
    printf("native diag GAGAL %s: ast_rc=%d vm_rc=%d\n", name, arc, vrc);
    printf("--- ast ---\n%s--- vm ---\n%s--- end ---\n", ast_err, vm_err);
}

int main(int argc, char **argv) {
    (void)argc;
    module_init(argv[0], NULL);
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

    /* 4. Modul native (json) dan objek native (multiprocessing_native) lewat
     *    VM, termasuk pemanggilan dua arah AST<->VM yang menyentuh native. */
    run_ast(
        "import \"json\"\n"
        "import \"multiprocessing_native\"\n"
        "fn ast_json_get(s) { return json.parse(s).x }\n"
        "fn ast_mp_get(v) {\n"
        "  let o = multiprocessing_native.value_new(\"i\", v)\n"
        "  return o.get()\n"
        "}\n",
        env);

    const char *native_src =
        "let mp = multiprocessing_native.value_new(\"i\", 5)\n"
        "print(json.stringify({\"a\": 1, \"b\": [true, nil]}), "
        "json.parse(\"{\\\"x\\\": 2}\").x)\n"
        "print(json.quote(\"a\\\"b\"), json.get(\"{\\\"k\\\": 3}\", \"k\"))\n"
        "print(mp.get(), mp.value)\n"
        "mp.set(9)\n"
        "mp.value = 12\n"
        "print(mp.get())\n"
        "let av = multiprocessing_native.array_new(\"i\", 3)\n"
        "print(av.size(), len(av.to_array()))\n"
        "av.close()\n"
        "try { json.parse(\"bad\") } catch e { print(\"jerr\", e) }\n"
        "try { json.parse(x = 1) } catch e { print(\"jkw\", e) }\n"
        "fn side() { print(\"SIDE\"); return 1 }\n"
        "try { json.parse(x = side()) } catch e { print(\"jside\", e) }\n"
        "try { mp.set(\"x\") } catch e { print(\"mperr\", e) }\n"
        "try { mp.nope() } catch e { print(\"mpmeth\", e) }\n"
        "try { multiprocessing_native.cpu_count(foo = 1) } catch e "
        "{ print(\"mpkw\", e) }\n"
        "try { mp.set(x = 1) } catch e { print(\"mpmkw\", e) }\n"
        "print(ast_json_get(\"{\\\"x\\\": 6}\"), ast_mp_get(8))\n"
        "fn vm_json_get(s) { return json.parse(s).x }\n"
        "fn vm_mp_get(v) {\n"
        "  let o = multiprocessing_native.value_new(\"i\", v)\n"
        "  return o.get()\n"
        "}\n"
        "print(vm_json_get(\"{\\\"x\\\": 7}\"), vm_mp_get(9))\n";
    Program *bc2 = run_vm(native_src, env);
    run_ast(
        "print(vm_json_get(\"{\\\"x\\\": 10}\"), vm_mp_get(11))\n",
        env);


    /* 5. Diagnostik error modul/objek native: stderr (pesan, line/col/caret,
     *    snippet source) dan exit harus identik AST vs VM. */
    {
        static const char *diag_srcs[][2] = {
            {"json_parse_invalid", "json.parse(\"bad\")\n"},
            {"json_parse_kwargs", "json.parse(x = 1)\n"},
            {"json_quote_type", "json.quote(1)\n"},
            {"json_get_invalid", "json.get(\"{bad}\", \"k\")\n"},
            {"mp_value_new_type", "multiprocessing_native.value_new(\"z\", 1)\n"},
            {"mp_cpu_kwargs", "multiprocessing_native.cpu_count(foo = 1)\n"},
            {"mp_set_type", "if true {\n  let mp = multiprocessing_native.value_new(\"i\", 1)\n  mp.set(\"x\")\n}\n"},
            {"mp_no_method", "if true {\n  let mp = multiprocessing_native.value_new(\"i\", 1)\n  mp.nope()\n}\n"},
            {"mp_method_kwargs", "if true {\n  let mp = multiprocessing_native.value_new(\"i\", 1)\n  mp.set(x = 1)\n}\n"},
            {"mp_set_arity", "if true {\n  let mp = multiprocessing_native.value_new(\"i\", 1)\n  mp.set(1, 2)\n}\n"},
            {"mp_member_get_then_error", "if true {\n  let mp = multiprocessing_native.value_new(\"i\", 1)\n  let a = mp.value\n  mp.set(7)\n  let b = mp.get()\n  error(\"after\")\n}\n"},
            {"native_in_function", "fn f() {\n  return json.parse(\"bad\")\n}\nf()\n"},
        };
        int ok = 0, bad = 0;
        int n = (int)(sizeof diag_srcs / sizeof diag_srcs[0]);
        for (int i = 0; i < n; i++)
            check_native_diag(env, diag_srcs[i][0], diag_srcs[i][1], &ok, &bad);
        if (bad == 0)
            printf("native diagnostics: %d ok\n", ok);
    }

    cp_co_shutdown();
    cp_io_shutdown();
    cp_cleanup_thread_cleanup();
    mp_process_shutdown();
    env_force_free(env);
    program_free(bc2);
    program_free(bc);
    env_thread_cleanup();
    return 0;
}
