/* Stage 1 stand-in for <semaphore.h>
 *
 * Zephyr's sem_t is a struct k_sem, whose size depends on the Kconfig
 * of the Zephyr build (CONFIG_POLL, CONFIG_OBJ_CORE_SEM, ...), which
 * Stage 1 does not know.  QMutex (qmutex_unix.cpp) keeps a sem_t inside
 * QMutexPrivate and only passes its address to sem_*(), so an opaque
 * block that is large and aligned enough for any k_sem will do;
 * zephyr-module/src/qzephyr_thread_abi_check.c checks the size and
 * alignment against the Zephyr being linked.
 */
#ifndef QZEPHYR_STAGE1_SEMAPHORE_H
#define QZEPHYR_STAGE1_SEMAPHORE_H

#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define QZEPHYR_STAGE1_SEM_SIZE 96
#define QZEPHYR_STAGE1_SEM_ALIGN 8

#ifdef __cplusplus
#define QZEPHYR_STAGE1_ALIGNAS(n) alignas(n)
#else
#define QZEPHYR_STAGE1_ALIGNAS(n) _Alignas(n)
#endif

typedef struct {
    QZEPHYR_STAGE1_ALIGNAS(QZEPHYR_STAGE1_SEM_ALIGN) unsigned char opaque[QZEPHYR_STAGE1_SEM_SIZE];
} sem_t;

int sem_init(sem_t *semaphore, int pshared, unsigned int value);
int sem_destroy(sem_t *semaphore);
int sem_post(sem_t *semaphore);
int sem_wait(sem_t *semaphore);
int sem_trywait(sem_t *semaphore);
int sem_timedwait(sem_t *semaphore, struct timespec *abstime);

#ifdef __cplusplus
}
#endif

#endif /* QZEPHYR_STAGE1_SEMAPHORE_H */
