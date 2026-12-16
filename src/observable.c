#include <stddef.h>

#include "assert.h"
#include "atomic_ops.h"
#include "mem.h"
#include "observable.h"

#ifndef GRAMARYE_SYNC_SINGLE_THREADED
#include "chan.h"
#include "sync.h"
#include "thread.h"
#endif

#define T Observable_T

/* State shared by every stage of one Observable_subscribe call. */
typedef struct Run {
    AtomicU64 stop; /* non-zero once a stage wants no more values; sources poll it */
} Run;

struct T {
    void (*subscribe)(T self, Observer_T down, Run *run);
    T source; /* upstream stage, NULL for a source */

    /* range */
    int lo, hi;
    /* array */
    Array_T array;
    /* array, take */
    int count;
    /* create */
    Observable_ProduceFn *produce;
    /* operators */
    Observable_MapFn    *map;
    Observable_FilterFn *filter;
    Observable_TapFn    *tap;
    void                *cl;
    int                  in_size, out_size, workers;
#ifndef GRAMARYE_SYNC_SINGLE_THREADED
    Chan_T chan; /* map_parallel: hands values to the workers */
#endif
};

/* One operator's connection to the stage below it, alive for one subscribe call. */
typedef struct Link {
    T          op;
    Observer_T down;
    Run       *run;
    void      *out;   /* map: result buffer */
    int        taken; /* take: values passed on so far */
    int        done;  /* take: already completed downstream */
} Link;

static T node_new(Arena_T arena, void (*subscribe)(T, Observer_T, Run *), T source) {
    assert(arena);
    T o          = Arena_calloc(arena, 1, sizeof(*o), __FILE__, __LINE__);
    o->subscribe = subscribe;
    o->source    = source;
    return o;
}

static bool stopped(const Run *run) {
    return AtomicU64_load(&run->stop) != 0;
}

static void link_error(void *cl, const char *msg) {
    Link *link = cl;
    link->down.error(link->down.cl, msg);
}

static void link_complete(void *cl) {
    Link *link = cl;
    link->down.complete(link->down.cl);
}

/* ---- sources ---- */

static void range_subscribe(T self, Observer_T down, Run *run) {
    for (int i = self->lo; i < self->hi && !stopped(run); i++)
        down.next(down.cl, &i);
    down.complete(down.cl);
}

T Observable_range(Arena_T arena, int lo, int hi) {
    T o   = node_new(arena, range_subscribe, NULL);
    o->lo = lo;
    o->hi = hi;
    return o;
}

static void array_subscribe(T self, Observer_T down, Run *run) {
    for (int i = 0; i < self->count && !stopped(run); i++)
        down.next(down.cl, Array_get(self->array, i));
    down.complete(down.cl);
}

T Observable_array(Arena_T arena, Array_T array, int count) {
    assert(array);
    assert(count >= 0 && count <= Array_length(array));
    T o      = node_new(arena, array_subscribe, NULL);
    o->array = array;
    o->count = count;
    return o;
}

static void create_subscribe(T self, Observer_T down, Run *run) {
    (void)run;
    self->produce(down, self->cl);
}

T Observable_create(Arena_T arena, Observable_ProduceFn *produce, void *cl) {
    assert(produce);
    T o        = node_new(arena, create_subscribe, NULL);
    o->produce = produce;
    o->cl      = cl;
    return o;
}

/* ---- map ---- */

static void map_next(void *cl, const void *value) {
    Link *link = cl;
    link->op->map(value, link->out, link->op->cl);
    link->down.next(link->down.cl, link->out);
}

static void map_subscribe(T self, Observer_T down, Run *run) {
    Link link = {.op = self, .down = down, .run = run};
    link.out  = ALLOC(self->out_size);
    self->source->subscribe(self->source,
                            (Observer_T){map_next, link_error, link_complete, &link}, run);
    FREE(link.out);
}

T Observable_map(Arena_T arena, T source, int out_size, Observable_MapFn *fn, void *cl) {
    assert(source);
    assert(out_size > 0);
    assert(fn);
    T o         = node_new(arena, map_subscribe, source);
    o->out_size = out_size;
    o->map      = fn;
    o->cl       = cl;
    return o;
}

/* ---- filter ---- */

static void filter_next(void *cl, const void *value) {
    Link *link = cl;
    if (link->op->filter(value, link->op->cl))
        link->down.next(link->down.cl, value);
}

static void filter_subscribe(T self, Observer_T down, Run *run) {
    Link link = {.op = self, .down = down, .run = run};
    self->source->subscribe(self->source,
                            (Observer_T){filter_next, link_error, link_complete, &link}, run);
}

T Observable_filter(Arena_T arena, T source, Observable_FilterFn *fn, void *cl) {
    assert(source);
    assert(fn);
    T o       = node_new(arena, filter_subscribe, source);
    o->filter = fn;
    o->cl     = cl;
    return o;
}

/* ---- tap ---- */

static void tap_next(void *cl, const void *value) {
    Link *link = cl;
    link->op->tap(value, link->op->cl);
    link->down.next(link->down.cl, value);
}

static void tap_subscribe(T self, Observer_T down, Run *run) {
    Link link = {.op = self, .down = down, .run = run};
    self->source->subscribe(self->source,
                            (Observer_T){tap_next, link_error, link_complete, &link}, run);
}

T Observable_tap(Arena_T arena, T source, Observable_TapFn *fn, void *cl) {
    assert(source);
    assert(fn);
    T o    = node_new(arena, tap_subscribe, source);
    o->tap = fn;
    o->cl  = cl;
    return o;
}

/* ---- take ---- */

static void take_next(void *cl, const void *value) {
    Link *link = cl;
    if (link->done)
        return;
    link->down.next(link->down.cl, value);
    if (++link->taken == link->op->count) {
        link->done = 1;
        AtomicU64_fetch_add(&link->run->stop, 1);
        link->down.complete(link->down.cl);
    }
}

static void take_error(void *cl, const char *msg) {
    Link *link = cl;
    if (link->done)
        return;
    link->done = 1;
    link->down.error(link->down.cl, msg);
}

static void take_complete(void *cl) {
    Link *link = cl;
    if (link->done)
        return;
    link->done = 1;
    link->down.complete(link->down.cl);
}

static void take_subscribe(T self, Observer_T down, Run *run) {
    if (self->count == 0) {
        down.complete(down.cl);
        return;
    }
    Link link = {.op = self, .down = down, .run = run};
    self->source->subscribe(self->source,
                            (Observer_T){take_next, take_error, take_complete, &link}, run);
}

T Observable_take(Arena_T arena, T source, int count) {
    assert(source);
    assert(count >= 0);
    T o      = node_new(arena, take_subscribe, source);
    o->count = count;
    return o;
}

/* ---- map_parallel ---- */

#ifdef GRAMARYE_SYNC_SINGLE_THREADED

T Observable_map_parallel(Arena_T           arena,
                          T                 source,
                          int               in_size,
                          int               out_size,
                          int               workers,
                          Observable_MapFn *fn,
                          void             *cl) {
    assert(in_size > 0);
    assert(workers > 0);
    return Observable_map(arena, source, out_size, fn, cl);
}

#else

typedef struct Parallel {
    T          op;
    Observer_T down;
    SyncMutex  lock;     /* serialises delivery downstream */
    Thread_T  *threads;
    int        shutdown; /* workers already stopped and joined */
} Parallel;

static int parallel_worker(void *args) {
    Parallel *parallel = args;
    T         op       = parallel->op;
    void     *in       = ALLOC(op->in_size);
    void     *out      = ALLOC(op->out_size);

    /* A zero-length message is the signal to stop. */
    while (Chan_receive(op->chan, in, op->in_size) > 0) {
        op->map(in, out, op->cl);
        SyncMutex_lock(&parallel->lock);
        parallel->down.next(parallel->down.cl, out);
        SyncMutex_unlock(&parallel->lock);
    }

    FREE(in);
    FREE(out);
    return 0;
}

static void parallel_shutdown(Parallel *parallel) {
    if (parallel->shutdown)
        return;
    parallel->shutdown = 1;
    char stop          = 0;
    for (int i = 0; i < parallel->op->workers; i++)
        Chan_send(parallel->op->chan, &stop, 0);
    for (int i = 0; i < parallel->op->workers; i++)
        Thread_join(parallel->threads[i]);
}

static void parallel_next(void *cl, const void *value) {
    Parallel *parallel = cl;
    Chan_send(parallel->op->chan, value, parallel->op->in_size);
}

static void parallel_error(void *cl, const char *msg) {
    Parallel *parallel = cl;
    parallel_shutdown(parallel);
    parallel->down.error(parallel->down.cl, msg);
}

static void parallel_complete(void *cl) {
    Parallel *parallel = cl;
    parallel_shutdown(parallel);
    parallel->down.complete(parallel->down.cl);
}

static void parallel_subscribe(T self, Observer_T down, Run *run) {
    Parallel parallel = {.op = self, .down = down};
    SyncMutex_init(&parallel.lock);
    parallel.threads = ALLOC(self->workers * (long)sizeof(Thread_T));
    for (int i = 0; i < self->workers; i++)
        parallel.threads[i] = Thread_new(parallel_worker, &parallel, 0);

    self->source->subscribe(
        self->source, (Observer_T){parallel_next, parallel_error, parallel_complete, &parallel},
        run);

    parallel_shutdown(&parallel); /* in case the source returned without finishing */
    FREE(parallel.threads);
    SyncMutex_destroy(&parallel.lock);
}

T Observable_map_parallel(Arena_T           arena,
                          T                 source,
                          int               in_size,
                          int               out_size,
                          int               workers,
                          Observable_MapFn *fn,
                          void             *cl) {
    assert(source);
    assert(in_size > 0);
    assert(out_size > 0);
    assert(workers > 0);
    assert(fn);
    T o         = node_new(arena, parallel_subscribe, source);
    o->in_size  = in_size;
    o->out_size = out_size;
    o->workers  = workers;
    o->map      = fn;
    o->cl       = cl;
    o->chan     = Chan_new();
    return o;
}

#endif

/* ---- running ---- */

/* Last stage of every chain: tolerates NULL callbacks and enforces that nothing
   is delivered after error or complete. */
typedef struct Tail {
    Observer_T user;
    int        done;
} Tail;

static void tail_next(void *cl, const void *value) {
    Tail *tail = cl;
    if (!tail->done && tail->user.next)
        tail->user.next(tail->user.cl, value);
}

static void tail_error(void *cl, const char *msg) {
    Tail *tail = cl;
    if (tail->done)
        return;
    tail->done = 1;
    if (tail->user.error)
        tail->user.error(tail->user.cl, msg);
}

static void tail_complete(void *cl) {
    Tail *tail = cl;
    if (tail->done)
        return;
    tail->done = 1;
    if (tail->user.complete)
        tail->user.complete(tail->user.cl);
}

void Observable_subscribe(T observable, Observer_T observer) {
    assert(observable);
    Run run;
    AtomicU64_init(&run.stop, 0);
    Tail tail = {.user = observer};
    observable->subscribe(observable, (Observer_T){tail_next, tail_error, tail_complete, &tail},
                          &run);
}

/* ---- piping ---- */

T Observable_pipe(Arena_T arena, T source, const Observable_Op *ops, int count) {
    assert(source);
    assert(count == 0 || ops);
    T o = source;
    for (int i = 0; i < count; i++) {
        const Observable_Op *op = &ops[i];
        switch (op->kind) {
        case OBSERVABLE_OP_MAP:
            o = Observable_map(arena, o, op->out_size, op->map, op->cl);
            break;
        case OBSERVABLE_OP_FILTER:
            o = Observable_filter(arena, o, op->filter, op->cl);
            break;
        case OBSERVABLE_OP_TAP:
            o = Observable_tap(arena, o, op->tap, op->cl);
            break;
        case OBSERVABLE_OP_TAKE:
            o = Observable_take(arena, o, op->count);
            break;
        case OBSERVABLE_OP_MAP_PARALLEL:
            o = Observable_map_parallel(arena, o, op->in_size, op->out_size, op->workers, op->map,
                                        op->cl);
            break;
        default:
            assert(0);
        }
    }
    return o;
}

#undef T
