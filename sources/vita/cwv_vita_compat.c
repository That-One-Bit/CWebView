/* Vita toolchain gaps: POSIX thread symbols the VitaSDK newlib may not offer.
 *
 * libcurl's static archive and libcrypto are both built with POSIX threads and
 * reference pthread_* and sched_yield.  Two layers cover that:
 *
 *   1. CMake links ${VITASDK}/arm-vita-eabi/lib/libpthread.a when the SDK has
 *      it (see VITA_PTHREAD_LIB in CMakeLists.txt).
 *   2. When it does not, CMake defines CWV_VITA_NO_PTHREAD and the stubs below
 *      are compiled instead.
 *
 * sched_yield and pthread_atfork are weak and always compiled: they are libc
 * symbols rather than pthread ones, so they can be missing even when the SDK
 * does ship libpthread.  Weak linkage means a real implementation always wins.
 *
 * The browser is single threaded, so the stubs are no-ops that report success;
 * there is no concurrency for them to protect.  They are only correct while
 * that stays true, which the file name and this comment are meant to keep
 * honest.
 */
#if defined(__vita__)

int sched_yield(void);
int pthread_atfork(void (*prepare)(void), void (*parent)(void),
                   void (*child)(void));

__attribute__((weak)) int sched_yield(void) {
    return 0;   /* nothing else can run on this target */
}

__attribute__((weak)) int pthread_atfork(void (*prepare)(void),
                                        void (*parent)(void),
                                        void (*child)(void)) {
    (void)prepare;
    (void)parent;
    (void)child;
    return 0;   /* no fork(2) on Vita */
}

#if defined(CWV_VITA_NO_PTHREAD)

#include <pthread.h>
#include <string.h>

int pthread_rwlock_init(pthread_rwlock_t *lock,
                        const pthread_rwlockattr_t *attr) {
    (void)attr;
    memset(lock, 0, sizeof(*lock));   /* opaque on both newlib and glibc */
    return 0;
}
int pthread_rwlock_destroy(pthread_rwlock_t *lock) { (void)lock; return 0; }
int pthread_rwlock_rdlock(pthread_rwlock_t *lock) { (void)lock; return 0; }
int pthread_rwlock_wrlock(pthread_rwlock_t *lock) { (void)lock; return 0; }
int pthread_rwlock_tryrdlock(pthread_rwlock_t *lock) { (void)lock; return 0; }
int pthread_rwlock_trywrlock(pthread_rwlock_t *lock) { (void)lock; return 0; }
int pthread_rwlock_unlock(pthread_rwlock_t *lock) { (void)lock; return 0; }

int pthread_once(pthread_once_t *once, void (*init)(void)) {
    if (*once == PTHREAD_ONCE_INIT) {
        *once = 2;          /* done, before the call: no re-entry if it throws */
        init();
    }
    return 0;
}

/* Thread-specific storage: one slot per key, no threads to separate them. */
enum { CWV_VITA_KEYS = 32 };
static struct { int used; void *value; } g_keys[CWV_VITA_KEYS];

int pthread_key_create(pthread_key_t *key, void (*destructor)(void *)) {
    int i;
    (void)destructor;
    for (i = 0; i < CWV_VITA_KEYS; i++) {
        if (!g_keys[i].used) {
            g_keys[i].used = 1;
            g_keys[i].value = NULL;
            *key = (pthread_key_t)i;
            return 0;
        }
    }
    return -1;              /* table full: libcrypto asks for one or two */
}

int pthread_key_delete(pthread_key_t key) {
    if ((int)key < 0 || (int)key >= CWV_VITA_KEYS) return -1;
    g_keys[key].used = 0;
    g_keys[key].value = NULL;
    return 0;
}

void *pthread_getspecific(pthread_key_t key) {
    if ((int)key < 0 || (int)key >= CWV_VITA_KEYS) return NULL;
    return g_keys[key].value;
}

int pthread_setspecific(pthread_key_t key, const void *value) {
    if ((int)key < 0 || (int)key >= CWV_VITA_KEYS) return -1;
    g_keys[key].value = (void *)value;
    return 0;
}

pthread_t pthread_self(void) { return (pthread_t)1; }
int pthread_equal(pthread_t a, pthread_t b) { return a == b; }

#endif /* CWV_VITA_NO_PTHREAD */
#endif /* __vita__ */
