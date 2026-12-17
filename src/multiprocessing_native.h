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

#endif
