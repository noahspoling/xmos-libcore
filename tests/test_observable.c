#include "test_common.h"
#include "arena.h"
#include "array.h"
#include "atomic_ops.h"
#include "observable.h"
#include "thread.h"

/* Collects everything an observer is told, for checking afterwards. */
typedef struct Recorder {
    int         values[64];
    int         count;
    long        sum;
    int         completed;
    int         errors;
    const char *last_error;
} Recorder;

static void record_next(void *cl, const void *value) {
    Recorder *r = cl;
    int       v = *(const int *)value;
    if (r->count < 64)
        r->values[r->count] = v;
    r->count++;
    r->sum += v;
}

static void record_error(void *cl, const char *msg) {
    Recorder *r = cl;
    r->errors++;
    r->last_error = msg;
}

static void record_complete(void *cl) {
    Recorder *r = cl;
    r->completed++;
}

static Observer_T recorder(Recorder *r) {
    return (Observer_T){record_next, record_error, record_complete, r};
}

static bool is_even(const void *value, void *cl) {
    (void)cl;
    return *(const int *)value % 2 == 0;
}

static void square(const void *in, void *out, void *cl) {
    (void)cl;
    int v       = *(const int *)in;
    *(int *)out = v * v;
}

static void count_calls(const void *value, void *cl) {
    (void)value;
    (*(int *)cl)++;
}

static void test_range_filter_map(void) {
    printf("  Testing range -> filter -> map delivers values in order then completes...\n");
    Arena_T arena = Arena_new();

    Observable_T numbers = Observable_range(arena, 0, 10);
    Observable_T evens   = Observable_filter(arena, numbers, is_even, NULL);
    Observable_T squares = Observable_map(arena, evens, sizeof(int), square, NULL);

    Recorder r = {0};
    Observable_subscribe(squares, recorder(&r));

    int expected[] = {0, 4, 16, 36, 64};
    TEST_ASSERT_EQ(r.count, 5, "Five even numbers should come through");
    for (int i = 0; i < 5; i++)
        TEST_ASSERT_EQ(r.values[i], expected[i], "Values should be the squares of the evens, in order");
    TEST_ASSERT_EQ(r.completed, 1, "complete should be called exactly once");
    TEST_ASSERT_EQ(r.errors, 0, "error should not be called");

    Recorder again = {0};
    Observable_subscribe(squares, recorder(&again));
    TEST_ASSERT_EQ(again.sum, 120, "Subscribing a second time should replay the stream");

    Arena_dispose(&arena);
}

static void test_pipe_macro(void) {
    printf("  Testing OBSERVABLE_PIPE builds the same chain as nested calls...\n");
    Arena_T arena = Arena_new();

    Observable_T squares = OBSERVABLE_PIPE(arena, Observable_range(arena, 0, 10),
                                           Rx_filter(is_even, NULL),
                                           Rx_map(sizeof(int), square, NULL));
    Recorder r = {0};
    Observable_subscribe(squares, recorder(&r));
    TEST_ASSERT_EQ(r.count, 5, "Piped chain should deliver five values");
    TEST_ASSERT_EQ(r.sum, 120, "Piped chain should sum to 0+4+16+36+64");

    Observable_T same = Observable_pipe(arena, squares, NULL, 0);
    TEST_ASSERT_TRUE(same == squares, "A pipe with no operators should return the source");

    Arena_dispose(&arena);
}

static void test_take_stops_source(void) {
    printf("  Testing take completes early and stops the source...\n");
    Arena_T arena = Arena_new();

    int          produced = 0;
    Observable_T firsts   = OBSERVABLE_PIPE(arena, Observable_range(arena, 0, 1000000),
                                            Rx_tap(count_calls, &produced), Rx_take(3));
    Recorder r = {0};
    Observable_subscribe(firsts, recorder(&r));
    TEST_ASSERT_EQ(r.count, 3, "take(3) should deliver three values");
    TEST_ASSERT_EQ(r.sum, 3, "take(3) of a range from 0 should deliver 0, 1, 2");
    TEST_ASSERT_EQ(r.completed, 1, "take should complete exactly once");
    TEST_ASSERT_EQ(produced, 3, "The source should stop producing once take is satisfied");

    Recorder none = {0};
    Observable_subscribe(Observable_take(arena, Observable_range(arena, 0, 5), 0), recorder(&none));
    TEST_ASSERT_EQ(none.count, 0, "take(0) should deliver nothing");
    TEST_ASSERT_EQ(none.completed, 1, "take(0) should still complete");

    Arena_dispose(&arena);
}

static void test_array_source(void) {
    printf("  Testing an Array_T source emits only the used elements...\n");
    Arena_T arena = Arena_new();
    Array_T array = Array_new(8, sizeof(int));
    for (int i = 0; i < 5; i++) {
        int v = (i + 1) * 10;
        Array_put(array, i, &v);
    }

    Recorder r = {0};
    Observable_subscribe(Observable_array(arena, array, 5), recorder(&r));
    TEST_ASSERT_EQ(r.count, 5, "Only the first `count` elements should be emitted");
    TEST_ASSERT_EQ(r.sum, 150, "Elements should be 10, 20, 30, 40, 50");
    TEST_ASSERT_EQ(r.values[4], 50, "Elements should arrive in index order");

    Array_free(&array);
    Arena_dispose(&arena);
}

static void failing_source(Observer_T out, void *cl) {
    (void)cl;
    int v = 1;
    out.next(out.cl, &v);
    out.error(out.cl, "boom");
    v = 2;
    out.next(out.cl, &v);  /* a misbehaving source: must be ignored */
    out.complete(out.cl);  /* likewise */
}

static void test_error_ends_stream(void) {
    printf("  Testing an error passes through operators and ends the stream...\n");
    Arena_T arena = Arena_new();

    Observable_T chain = OBSERVABLE_PIPE(arena, Observable_create(arena, failing_source, NULL),
                                         Rx_map(sizeof(int), square, NULL));
    Recorder r = {0};
    Observable_subscribe(chain, recorder(&r));
    TEST_ASSERT_EQ(r.count, 1, "Only the value before the error should be delivered");
    TEST_ASSERT_EQ(r.errors, 1, "error should be called exactly once");
    TEST_ASSERT_TRUE(r.last_error != NULL && r.last_error[0] == 'b', "The error message should be passed on");
    TEST_ASSERT_EQ(r.completed, 0, "complete should not be called after an error");

    Arena_dispose(&arena);
}

static void test_null_callbacks(void) {
    printf("  Testing an observer with NULL callbacks is accepted...\n");
    Arena_T arena = Arena_new();

    int          seen = 0;
    Observable_T o    = OBSERVABLE_PIPE(arena, Observable_range(arena, 0, 4), Rx_tap(count_calls, &seen));
    Observable_subscribe(o, (Observer_T){0});
    TEST_ASSERT_EQ(seen, 4, "The stream should still run with no callbacks set");

    Arena_dispose(&arena);
}

static void slow_square(const void *in, void *out, void *cl) {
    AtomicU64_fetch_add((AtomicU64 *)cl, 1);
    int      v    = *(const int *)in;
    unsigned spin = 0;
    for (int i = 0; i < 2000; i++) /* a little work so the workers overlap */
        spin = spin * 31u + (unsigned)i;
    *(int *)out = v * v + (int)(spin & 0u);
}

static void test_map_parallel(void) {
    printf("  Testing map_parallel delivers every result exactly once across 4 workers...\n");
    Arena_T arena = Arena_new();

    enum { N = 2000 };
    AtomicU64 calls;
    AtomicU64_init(&calls, 0);

    Observable_T squares =
        OBSERVABLE_PIPE(arena, Observable_range(arena, 0, N),
                        Rx_map_parallel(sizeof(int), sizeof(int), 4, slow_square, &calls));

    Recorder r = {0};
    Observable_subscribe(squares, recorder(&r));

    long expected = 0;
    for (long i = 0; i < N; i++)
        expected += i * i;
    TEST_ASSERT_EQ(r.count, N, "Every input should produce one output");
    TEST_ASSERT_TRUE(r.sum == expected, "The results should be the squares, in any order");
    TEST_ASSERT_EQ((int)AtomicU64_load(&calls), N, "The map function should run once per value");
    TEST_ASSERT_EQ(r.completed, 1, "complete should be called once, after all workers finish");

    Recorder again = {0};
    Observable_subscribe(squares, recorder(&again));
    TEST_ASSERT_TRUE(again.sum == expected, "A parallel stage should be reusable for a second subscribe");

    Arena_dispose(&arena);
}

static void test_map_parallel_with_take(void) {
    printf("  Testing take after map_parallel ends cleanly without hanging...\n");
    Arena_T arena = Arena_new();

    AtomicU64 calls;
    AtomicU64_init(&calls, 0);
    Observable_T firsts =
        OBSERVABLE_PIPE(arena, Observable_range(arena, 0, 1000000),
                        Rx_map_parallel(sizeof(int), sizeof(int), 4, slow_square, &calls),
                        Rx_take(10));

    Recorder r = {0};
    Observable_subscribe(firsts, recorder(&r));
    TEST_ASSERT_EQ(r.count, 10, "take(10) should deliver exactly ten results");
    TEST_ASSERT_EQ(r.completed, 1, "The stream should complete exactly once");
    TEST_ASSERT_TRUE(AtomicU64_load(&calls) < 1000000, "The source should stop early once take is satisfied");

    Arena_dispose(&arena);
}

bool test_observable(void) {
    printf("\n=== Observable Tests ===\n");

    /* map_parallel uses Chan and Thread, which rely on Thread_self() identity. */
    Thread_init(0);

    bool ok = true;
    TRY
        test_range_filter_map();
        test_pipe_macro();
        test_take_stops_source();
        test_array_source();
        test_error_ends_stream();
        test_null_callbacks();
        test_map_parallel();
        test_map_parallel_with_take();
    EXCEPT(Test_Failed)
        ok = false;
    END_TRY;
    return ok;
}
