/* Stage 1 stand-in for <pthread.h>
 *
 * The Zephyr SDK's picolibc ships no <pthread.h>; Zephyr's own
 * (include/zephyr/posix/pthread.h) needs the Kconfig of a Zephyr build,
 * which Stage 1 does not have.  The types below are Zephyr's
 * (include/zephyr/posix/posix_types.h), so code compiled here calls
 * Zephyr's POSIX layer with the same layout in Stage 2;
 * zephyr-module/src/qzephyr_thread_abi_check.c checks them against the
 * real headers.  Only what Qt's Stage 1 code calls is declared, as
 * Zephyr declares it: QWaitCondition (qwaitcondition_unix.cpp) with
 * FEATURE_thread=ON, and the parse-only use in qtdeclarative's
 * qv4stacklimits.cpp.  QThread does not use POSIX threads on Zephyr
 * (qthread_zephyr.cpp, built in Stage 2).
 */
#ifndef QZEPHYR_STAGE1_PTHREAD_H
#define QZEPHYR_STAGE1_PTHREAD_H

#include <stdint.h>
#include <stdbool.h>
#include <sys/types.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t pthread_t;
typedef uint32_t pthread_mutex_t;
typedef uint32_t pthread_cond_t;
typedef struct pthread_mutexattr {
    unsigned char type: 2;
    bool initialized: 1;
} pthread_mutexattr_t;
typedef struct pthread_condattr {
    clockid_t clock;
} pthread_condattr_t;

pthread_t pthread_self(void);

int pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *att);
int pthread_mutex_destroy(pthread_mutex_t *m);
int pthread_mutex_lock(pthread_mutex_t *m);
int pthread_mutex_trylock(pthread_mutex_t *m);
int pthread_mutex_unlock(pthread_mutex_t *m);

int pthread_cond_init(pthread_cond_t *cv, const pthread_condattr_t *att);
int pthread_cond_destroy(pthread_cond_t *cv);
int pthread_cond_signal(pthread_cond_t *cv);
int pthread_cond_broadcast(pthread_cond_t *cv);
int pthread_cond_wait(pthread_cond_t *cv, pthread_mutex_t *mut);
int pthread_cond_timedwait(pthread_cond_t *cv, pthread_mutex_t *mut,
                           const struct timespec *abstime);

#ifdef __cplusplus
}
#endif

#endif /* QZEPHYR_STAGE1_PTHREAD_H */
