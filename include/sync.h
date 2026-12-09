#ifndef GRAMARYE_SYNC_H
#define GRAMARYE_SYNC_H

/* No <windows.h> here: this header reaches game code that also includes
   raylib.h, and the two collide (Rectangle, CloseWindow, DrawText, ...).
   On Windows both locks are an SRWLOCK, which is exactly one pointer wide;
   sync.c includes <windows.h> and checks that size.
   Single-threaded builds need no native headers at all. */
#if !defined(GRAMARYE_SYNC_SINGLE_THREADED) && !defined(_WIN32)
#include <pthread.h>
#endif

typedef struct SyncMutex {
#if defined(GRAMARYE_SYNC_SINGLE_THREADED)
    int unused;
#elif defined(_WIN32)
    void* native; /* SRWLOCK, used exclusively (non-recursive, like a default pthread mutex) */
#else
    pthread_mutex_t native;
#endif
} SyncMutex;

typedef struct SyncRWLock {
#if defined(GRAMARYE_SYNC_SINGLE_THREADED)
    int unused;
#elif defined(_WIN32)
    void* native; /* SRWLOCK */
#else
    pthread_rwlock_t native;
#endif
} SyncRWLock;

void SyncMutex_init(SyncMutex* mutex);
void SyncMutex_destroy(SyncMutex* mutex);
void SyncMutex_lock(SyncMutex* mutex);
void SyncMutex_unlock(SyncMutex* mutex);

void SyncRWLock_init(SyncRWLock* lock);
void SyncRWLock_destroy(SyncRWLock* lock);
void SyncRWLock_read_lock(SyncRWLock* lock);
void SyncRWLock_read_unlock(SyncRWLock* lock);
void SyncRWLock_write_lock(SyncRWLock* lock);
void SyncRWLock_write_unlock(SyncRWLock* lock);

#endif


