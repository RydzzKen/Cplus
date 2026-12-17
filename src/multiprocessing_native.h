#ifndef CPLUS_MULTIPROCESSING_NATIVE_H
#define CPLUS_MULTIPROCESSING_NATIVE_H

#include "env.h"
#include <sys/types.h>

/* Modul bawaan internal `multiprocessing_native`.
 *
 * Fase 0 menyediakan fondasi fork-safety: pendaftaran pthread_atfork dan
 * helper mp_fork_quiet() yang memeriksa kontrak fork diam (ADR-3).
 * Fase 1 menambahkan lifecycle Process native (fork, pipe hasil, waitpid per
 * pid, penangkapan error child, dan pembersihan atexit).
 * Fase 2 menambahkan Queue (frame JSON, header mmap, semaphore lintas proses).
 * Fase 3a menambahkan Pipe/Connection, current_process_id, dan active_children.
 * Fase 3b menambahkan sync lintas proses (Lock/Event/Semaphore/Barrier via
 * sem_open + mmap) serta start_method/get_context.
 * API publik multiprocessing dibungkus oleh lib/multiprocessing.cp. */
void  mp_atfork_init(void);
pid_t mp_fork_quiet(void);
void  mp_process_shutdown(void);   /* join/terminate/reap child + bebas handle */
Value mp_call(int line, const char *fn, int fnlen, Value *args, int argc);

/* Fase 7: entry point worker `cplus --mp-worker <fd>` (spawn/forkserver). */
int mp_worker_run(const char *argv0, int fd);

/* Fase 7: hook objek native indexable (Array/Value) untuk evaluator. */
int  mp_native_is_indexable(Value obj);
int  mp_native_index_get(Value obj, Value key, Value *out);
int  mp_native_index_set(Value obj, Value key, Value rhs);
int  mp_native_len(Value obj, int64_t *out);
int  mp_native_member_get(Value obj, const char *name, int len, Value *out, int *found);
int  mp_native_member_set(Value obj, const char *name, int len, Value rhs, int *found);
Value mp_native_object_call(int line, Value obj, const char *fn, int fnlen,
                            Value *args, int argc);

#endif
