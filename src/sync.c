#include "sync.h"

#if defined(_WIN32) && !defined(GRAMARYE_SYNC_SINGLE_THREADED)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
/* sync.h stores each SRWLOCK as a void*; fail the build if that ever stops fitting. */
typedef char sync_srwlock_fits_in_pointer[(sizeof(SRWLOCK) == sizeof(void*)) ? 1 : -1];
#define SYNC_SRW(p) ((PSRWLOCK)&(p)->native)
#endif

void SyncMutex_init(SyncMutex* mutex) {
#if defined(GRAMARYE_SYNC_SINGLE_THREADED)
    (void)mutex;
#elif defined(_WIN32)
    InitializeSRWLock(SYNC_SRW(mutex));
#else
    pthread_mutex_init(&mutex->native, NULL);
#endif
}

void SyncMutex_destroy(SyncMutex* mutex) {
#if defined(GRAMARYE_SYNC_SINGLE_THREADED)
    (void)mutex;
#elif defined(_WIN32)
    (void)mutex; /* SRWLOCKs need no cleanup */
#else
    pthread_mutex_destroy(&mutex->native);
#endif
}

void SyncMutex_lock(SyncMutex* mutex) {
#if defined(GRAMARYE_SYNC_SINGLE_THREADED)
    (void)mutex;
#elif defined(_WIN32)
    AcquireSRWLockExclusive(SYNC_SRW(mutex));
#else
    pthread_mutex_lock(&mutex->native);
#endif
}

void SyncMutex_unlock(SyncMutex* mutex) {
#if defined(GRAMARYE_SYNC_SINGLE_THREADED)
    (void)mutex;
#elif defined(_WIN32)
    ReleaseSRWLockExclusive(SYNC_SRW(mutex));
#else
    pthread_mutex_unlock(&mutex->native);
#endif
}

void SyncRWLock_init(SyncRWLock* lock) {
#if defined(GRAMARYE_SYNC_SINGLE_THREADED)
    (void)lock;
#elif defined(_WIN32)
    InitializeSRWLock(SYNC_SRW(lock));
#else
    pthread_rwlock_init(&lock->native, NULL);
#endif
}

void SyncRWLock_destroy(SyncRWLock* lock) {
#if defined(GRAMARYE_SYNC_SINGLE_THREADED)
    (void)lock;
#elif defined(_WIN32)
    (void)lock;
#else
    pthread_rwlock_destroy(&lock->native);
#endif
}

void SyncRWLock_read_lock(SyncRWLock* lock) {
#if defined(GRAMARYE_SYNC_SINGLE_THREADED)
    (void)lock;
#elif defined(_WIN32)
    AcquireSRWLockShared(SYNC_SRW(lock));
#else
    pthread_rwlock_rdlock(&lock->native);
#endif
}

void SyncRWLock_read_unlock(SyncRWLock* lock) {
#if defined(GRAMARYE_SYNC_SINGLE_THREADED)
    (void)lock;
#elif defined(_WIN32)
    ReleaseSRWLockShared(SYNC_SRW(lock));
#else
    pthread_rwlock_unlock(&lock->native);
#endif
}

void SyncRWLock_write_lock(SyncRWLock* lock) {
#if defined(GRAMARYE_SYNC_SINGLE_THREADED)
    (void)lock;
#elif defined(_WIN32)
    AcquireSRWLockExclusive(SYNC_SRW(lock));
#else
    pthread_rwlock_wrlock(&lock->native);
#endif
}

void SyncRWLock_write_unlock(SyncRWLock* lock) {
#if defined(GRAMARYE_SYNC_SINGLE_THREADED)
    (void)lock;
#elif defined(_WIN32)
    ReleaseSRWLockExclusive(SYNC_SRW(lock));
#else
    pthread_rwlock_unlock(&lock->native);
#endif
}


