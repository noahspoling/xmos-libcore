#ifndef OBSERVABLE_INCLUDED
#define OBSERVABLE_INCLUDED

/* Observables: push-based streams of values with RxJS-style operators.

   An Observable_T describes a stream; nothing runs until Observable_subscribe.
   Subscribing is synchronous: it pushes every value through the chain and
   returns once the stream has completed or failed.

   Values are passed as `const void *` and are only valid for the duration of
   the call that delivers them. Copy what you need to keep.

   Every Observable_T is allocated from the Arena_T given when it was built and
   lives until that arena is freed. An observable may be subscribed any number
   of times, but only by one thread at a time. */

#include <stdbool.h>

#include "arena.h"
#include "array.h"

/* The listener. Any callback may be NULL. After `error` or `complete` nothing
   further is delivered. */
typedef struct Observer_T {
    void (*next)(void *cl, const void *value);
    void (*error)(void *cl, const char *msg);
    void (*complete)(void *cl);
    void *cl;
} Observer_T;

#define T Observable_T
typedef struct T *T;

typedef void Observable_ProduceFn(Observer_T out, void *cl);
typedef void Observable_MapFn(const void *in, void *out, void *cl);
typedef bool Observable_FilterFn(const void *value, void *cl);
typedef void Observable_TapFn(const void *value, void *cl);

/* ---- sources ---- */

/* Emits each int in [lo, hi). */
extern T Observable_range(Arena_T arena, int lo, int hi);

/* Emits a pointer to each of the first `count` elements of `array`. */
extern T Observable_array(Arena_T arena, Array_T array, int count);

/* Custom source: `produce` calls out.next(out.cl, value) for each value, then
   out.complete(out.cl) or out.error(out.cl, msg). All three are always set. */
extern T Observable_create(Arena_T arena, Observable_ProduceFn *produce, void *cl);

/* ---- operators ---- */

/* Transforms each value: fn reads `in` and writes `out_size` bytes to `out`. */
extern T Observable_map(Arena_T arena, T source, int out_size, Observable_MapFn *fn, void *cl);

/* Passes on only the values for which fn returns true. */
extern T Observable_filter(Arena_T arena, T source, Observable_FilterFn *fn, void *cl);

/* Calls fn on each value and passes the value on unchanged. */
extern T Observable_tap(Arena_T arena, T source, Observable_TapFn *fn, void *cl);

/* Passes on the first `count` values, then completes and stops the source. */
extern T Observable_take(Arena_T arena, T source, int count);

/* Like Observable_map, but fn runs on `workers` threads at once.
   `in_size` is the size of the values coming from `source`; each is copied to
   the worker that handles it. Results are delivered downstream one at a time,
   in whatever order the workers finish, so everything downstream stays
   single-threaded. fn and its closure must be safe to call concurrently.
   The subscribing thread must have called Thread_init first, as for Chan_T.
   Without GRAMARYE_THREADING this is the same as Observable_map. */
extern T Observable_map_parallel(Arena_T           arena,
                                 T                 source,
                                 int               in_size,
                                 int               out_size,
                                 int               workers,
                                 Observable_MapFn *fn,
                                 void             *cl);

/* ---- running ---- */

/* Runs the stream, delivering to `observer`. Returns when it has finished. */
extern void Observable_subscribe(T observable, Observer_T observer);

/* ---- piping ----

   Observable_T squares = OBSERVABLE_PIPE(arena, Observable_range(arena, 0, 10),
                                          Rx_filter(is_even, NULL),
                                          Rx_map(sizeof(int), square, NULL));
*/

typedef enum Observable_OpKind {
    OBSERVABLE_OP_MAP,
    OBSERVABLE_OP_FILTER,
    OBSERVABLE_OP_TAP,
    OBSERVABLE_OP_TAKE,
    OBSERVABLE_OP_MAP_PARALLEL
} Observable_OpKind;

typedef struct Observable_Op {
    Observable_OpKind    kind;
    int                  in_size;
    int                  out_size;
    int                  count;
    int                  workers;
    Observable_MapFn    *map;
    Observable_FilterFn *filter;
    Observable_TapFn    *tap;
    void                *cl;
} Observable_Op;

/* Applies `ops` to `source` in order and returns the final observable. */
extern T Observable_pipe(Arena_T arena, T source, const Observable_Op *ops, int count);

#define OBSERVABLE_PIPE(arena, source, ...)                                                        \
    Observable_pipe((arena), (source), (const Observable_Op[]){__VA_ARGS__},                       \
                    (int)(sizeof((const Observable_Op[]){__VA_ARGS__}) / sizeof(Observable_Op)))

static inline Observable_Op Rx_map(int out_size, Observable_MapFn *fn, void *cl) {
    Observable_Op op = {.kind = OBSERVABLE_OP_MAP, .out_size = out_size, .map = fn, .cl = cl};
    return op;
}

static inline Observable_Op Rx_filter(Observable_FilterFn *fn, void *cl) {
    Observable_Op op = {.kind = OBSERVABLE_OP_FILTER, .filter = fn, .cl = cl};
    return op;
}

static inline Observable_Op Rx_tap(Observable_TapFn *fn, void *cl) {
    Observable_Op op = {.kind = OBSERVABLE_OP_TAP, .tap = fn, .cl = cl};
    return op;
}

static inline Observable_Op Rx_take(int count) {
    Observable_Op op = {.kind = OBSERVABLE_OP_TAKE, .count = count};
    return op;
}

static inline Observable_Op
Rx_map_parallel(int in_size, int out_size, int workers, Observable_MapFn *fn, void *cl) {
    Observable_Op op = {.kind     = OBSERVABLE_OP_MAP_PARALLEL,
                        .in_size  = in_size,
                        .out_size = out_size,
                        .workers  = workers,
                        .map      = fn,
                        .cl       = cl};
    return op;
}

#undef T
#endif // OBSERVABLE_INCLUDED
