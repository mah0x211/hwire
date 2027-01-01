#define _POSIX_C_SOURCE 200809L
#include "bench_input.h"
#include "bench_stats.h"
#include "hashmap_hash.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>

enum { PILOT_OPS = 16384, MAX_OPS = 1000000 };
static const double SAMPLE_NS = 1000000;
typedef void *(*new_fn)(size_t);
typedef void (*free_fn)(void *);
typedef size_t (*stat_fn)(const void *);
typedef double (*loadfactor_fn)(const void *);
typedef void (*populate_fn)(void *, size_t);
typedef double (*lookup_fn)(const void *, const hwire_str_t *, size_t, size_t);
typedef void (*push_fn)(void *, const hwire_kv_pair_t *, size_t);
typedef void (*remove_fn)(void *, const hwire_str_t *, size_t);
typedef struct {
    const char *id;
    const char *(*name)(void);
    new_fn create, create_ci, grow, grow_ci;
    free_fn destroy;
    stat_fn bytes;
    loadfactor_fn loadfactor;
    stat_fn growths;
    populate_fn populate;
    lookup_fn hit, hit_ci;
    push_fn push;
    remove_fn remove, remove_ci;
    lookup_fn search, search_ci;
} hashmap_t;
typedef struct {
    size_t bytes, growths;
    double loadfactor;
} metadata_t;
static volatile uintptr_t sink;
static int quick, metadata_only;
static const char *scenario;
static size_t key_count;
static double timer_overhead;

/* Removal workload, prepared for the current capacity. */
static size_t filled, replaced;
static hwire_kv_pair_t refilled_pairs[MAX_KEYS];
static hwire_str_t removed_keys[MAX_KEYS], removed_ci_keys[MAX_KEYS];

/* Queries in random order. Reading many keys in the order of their insertion
 * would favor maps that store the pairs in this order. */
enum { RANDOM_ORDER_KEYS = 512 };
static hwire_str_t random_hits[MAX_KEYS], random_ci_hits[MAX_KEYS];
static hwire_str_t random_misses[MAX_KEYS];

static inline double now_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e9 + (double)t.tv_nsec;
}
#define BENCH_DIRECT_LOOKUP(wrapper, operation) \
static double wrapper(const void *ctx, const hwire_str_t *query, size_t count, size_t ops) \
{ \
    uintptr_t result = 0; \
    double start = now_ns(); \
    for (size_t i = 0; i < ops; i++) { \
        const hwire_str_t *key = &query[i & (count - 1)]; \
        result ^= (uintptr_t)operation(ctx, key->ptr, key->len); \
    } \
    double elapsed = now_ns() - start - timer_overhead; \
    sink ^= result; \
    return elapsed / (double)ops; \
}
#define BENCH_DIRECT_POPULATE(wrapper, operation) \
static void wrapper(void *ctx, size_t count) \
{ \
    for (size_t i = 0; i < count; i++) { \
        operation(ctx, &selected_pairs[i]); \
    } \
}
#define BENCH_DIRECT_PUSH(wrapper, operation) \
static void wrapper(void *ctx, const hwire_kv_pair_t *pairs, size_t count) \
{ \
    for (size_t i = 0; i < count; i++) { \
        operation(ctx, &pairs[i]); \
    } \
}
#define BENCH_DIRECT_REMOVE(wrapper, operation) \
static void wrapper(void *ctx, const hwire_str_t *keys, size_t count) \
{ \
    for (size_t i = 0; i < count; i++) { \
        operation(ctx, keys[i].ptr, keys[i].len); \
    } \
}
/* Like BENCH_DIRECT_LOOKUP, for any number of keys. ops is a multiple of it. */
#define BENCH_DIRECT_SEARCH(wrapper, operation) \
static double wrapper(const void *ctx, const hwire_str_t *query, size_t count, size_t ops) \
{ \
    uintptr_t result = 0; \
    double start = now_ns(); \
    for (size_t done = 0; done < ops; done += count) { \
        for (size_t i = 0; i < count; i++) { \
            result ^= (uintptr_t)operation(ctx, query[i].ptr, query[i].len); \
        } \
    } \
    double elapsed = now_ns() - start - timer_overhead; \
    sink ^= result; \
    return elapsed / (double)ops; \
}
#include "maplist.c"
#undef BENCH_DIRECT_LOOKUP
#undef BENCH_DIRECT_POPULATE
#undef BENCH_DIRECT_PUSH
#undef BENCH_DIRECT_REMOVE
#undef BENCH_DIRECT_SEARCH

static void *create_context(new_fn create)
{
    void *ctx = create(key_count);
    if (ctx == NULL) {
        fputs("allocation failed\n", stderr);
        exit(1);
    }
    return ctx;
}
/* One untimed population records final metadata.
 * This does not inspect results or repeat key/value correctness comparisons. */
static metadata_t prepare_case(const hashmap_t *map, new_fn create, int removal)
{
    void *ctx = create_context(create);
    if (removal) {
        map->push(ctx, refilled_pairs, filled);
    } else {
        map->populate(ctx, key_count);
    }
    metadata_t info = {
        .bytes = map->bytes(ctx),
        .loadfactor = map->loadfactor(ctx),
        .growths = map->growths(ctx)
    };
    map->destroy(ctx);
    return info;
}
static double measure_lookup(const hashmap_t *map, new_fn create, lookup_fn find,
                             const hwire_str_t *query, size_t ops)
{
    void *ctx = create_context(create);
    map->populate(ctx, key_count);
    double value = find(ctx, query, key_count, ops);
    map->destroy(ctx);
    return value;
}
static double measure_build(const hashmap_t *map, new_fn create, size_t ops,
                            int include_initial)
{
    size_t batches = ops / key_count;
    double elapsed = 0;
    for (size_t i = 0; i < batches; i++) {
        void *ctx;
        double start;
        if (include_initial) {
            /* Initial allocation and initialization are timed. */
            start = now_ns();
            ctx = create(key_count);
        } else {
            ctx = create_context(create);
            start = now_ns();
        }
        map->populate(ctx, key_count);
        elapsed += now_ns() - start - timer_overhead;
        map->destroy(ctx);
    }
    return elapsed / (double)(include_initial ? batches : batches * key_count);
}
static void shuffle(size_t *order, size_t count)
{
    uint32_t seed = 42;
    for (size_t i = count; i > 1; i--) {
        size_t j = input_random(&seed) % i;
        size_t tmp = order[i - 1];
        order[i - 1] = order[j];
        order[j] = tmp;
    }
}
static void prepare_queries(size_t *order, size_t count)
{
    shuffle(order, count);
    for (size_t i = 0; i < count; i++) {
        random_hits[i] = selected_hits[order[i]];
        random_ci_hits[i] = selected_ci_hits[order[i]];
        random_misses[i] = selected_misses[order[i]];
    }
}
/* Fill 80% of the capacity, remove a random half and add as many other keys.
 * Every map and sample uses the same keys in the same order. */
static void prepare_removal(void)
{
    size_t order[MAX_KEYS];
    int removed[MAX_KEYS] = {0};
    size_t n = 0;

    filled = key_count * 4 / 5;
    replaced = filled / 2;
    for (size_t i = 0; i < filled; i++) {
        order[i] = i;
    }
    shuffle(order, filled);
    for (size_t i = 0; i < replaced; i++) {
        removed[order[i]] = 1;
        removed_keys[i] = selected_hits[order[i]];
        removed_ci_keys[i] = selected_ci_hits[order[i]];
    }
    for (size_t i = 0; i < filled + replaced; i++) {
        if (!removed[i]) {
            refilled_pairs[n] = selected_pairs[i];
            order[n++] = i;
        }
    }
    prepare_queries(order, n);
}
/* Time removals, or the insertions that follow them. */
static double measure_replacement(const hashmap_t *map, int ci, size_t ops,
                                  int insert)
{
    remove_fn remove = ci ? map->remove_ci : map->remove;
    const hwire_str_t *keys = ci ? removed_ci_keys : removed_keys;
    size_t batches = ops / replaced;
    double elapsed = 0;
    for (size_t i = 0; i < batches; i++) {
        void *ctx = create_context(ci ? map->create_ci : map->create);
        double start;
        map->push(ctx, selected_pairs, filled);
        if (insert) {
            remove(ctx, keys, replaced);
            start = now_ns();
            map->push(ctx, &selected_pairs[filled], replaced);
        } else {
            start = now_ns();
            remove(ctx, keys, replaced);
        }
        elapsed += now_ns() - start - timer_overhead;
        map->destroy(ctx);
    }
    return elapsed / (double)(batches * replaced);
}
/* Search a map after removals, or one that is filled with the same pairs. */
static double measure_refilled(const hashmap_t *map, int ci, size_t ops,
                               int miss, int removal)
{
    const hwire_str_t *query = miss ? random_misses :
                              ci ? random_ci_hits : random_hits;
    void *ctx = create_context(ci ? map->create_ci : map->create);
    if (removal) {
        map->push(ctx, selected_pairs, filled);
        (ci ? map->remove_ci : map->remove)(
            ctx, ci ? removed_ci_keys : removed_keys, replaced);
        map->push(ctx, &selected_pairs[filled], replaced);
    } else {
        map->push(ctx, refilled_pairs, filled);
    }
    double value = (ci ? map->search_ci : map->search)(ctx, query, filled, ops);
    map->destroy(ctx);
    return value;
}
/* batch is the number of keys in one pass of the operation. */
static size_t sample_ops(double ns_per_key, size_t batch)
{
    double batches = ceil(SAMPLE_NS / (ns_per_key * (double)batch));
    size_t limit = MAX_OPS / batch;
    if (quick) {
        return batch * 4;
    }
    if (batches < 1) {
        batches = 1;
    }
    if (batches > (double)limit) {
        batches = (double)limit;
    }
    return (size_t)batches * batch;
}
static void progress(const hashmap_t *map, int ci, const char *operation,
                     const bench_stats_t *stats)
{
    fprintf(stderr, "%s/%s %s %zu keys %s %s: %zu samples",
            map->name(), BENCH_VARIANT, scenario, key_count,
            ci ? "case-insensitive" : "case-sensitive", operation, stats->count);
    if (!quick) {
        double rciw = bench_stats_rciw(stats);
        fprintf(stderr, ", RCIW %.2f%% / 2.00%%%s", 100 * rciw,
                rciw <= TARGET_RCIW ? "" : " (target unmet)");
    }
    fputc('\n', stderr);
    fflush(stderr);
}
enum {
    OP_BUILD,
    OP_INSERT,
    OP_HIT,
    OP_MISS,
    OP_REMOVE,
    OP_REFILL,
    OP_HIT_REFILLED,
    OP_MISS_REFILLED,
    OP_HIT_DIRECT,
    OP_MISS_DIRECT,
    OP_COUNT
};
static const char *const operations[OP_COUNT] = {
    "build", "insert", "hit", "miss",
    "remove", "insert-after-removal",
    "hit-after-removal", "miss-after-removal",
    "hit-without-removal", "miss-without-removal"
};
static double measure(const hashmap_t *map, new_fn create, int ci, size_t op,
                      size_t ops)
{
    int random = key_count >= RANDOM_ORDER_KEYS;
    switch (op) {
    case OP_BUILD:
    case OP_INSERT:
        return measure_build(map, create, ops, op == OP_BUILD);
    case OP_HIT:
        return measure_lookup(map, create, ci ? map->hit_ci : map->hit,
                              random ? (ci ? random_ci_hits : random_hits) :
                                       (ci ? selected_ci_hits : selected_hits),
                              ops);
    case OP_MISS:
        return measure_lookup(map, create, ci ? map->hit_ci : map->hit,
                              random ? random_misses : selected_misses, ops);
    case OP_REMOVE:
    case OP_REFILL:
        return measure_replacement(map, ci, ops, op == OP_REFILL);
    default:
        return measure_refilled(map, ci, ops,
                                op == OP_MISS_REFILLED || op == OP_MISS_DIRECT,
                                op < OP_HIT_DIRECT);
    }
}
static void bench_case(FILE *out, const hashmap_t *map, new_fn create, int ci,
                       int removal)
{
    metadata_t info = prepare_case(map, create, removal);
    if (metadata_only) {
        fprintf(out, "%s,%s,%zu,%s,%.17g\n", map->name(), scenario, key_count,
                ci ? "case-insensitive" : "case-sensitive", info.loadfactor);
        return;
    }
    for (size_t op = removal ? OP_REMOVE : OP_BUILD;
         op < (removal ? OP_COUNT : OP_REMOVE); op++) {
        bench_stats_t stats = {0};
        size_t batch = op < OP_REMOVE       ? key_count :
                       op < OP_HIT_REFILLED ? replaced :
                                              filled;
        size_t pilot_ops = quick ? batch * 4 : PILOT_OPS / batch * batch;
        double pilot = measure(map, create, ci, op, pilot_ops);
        size_t ops = sample_ops(op == OP_BUILD ? pilot / (double)key_count : pilot,
                                batch);
        do {
            bench_stats_add(&stats, measure(map, create, ci, op, ops));
            if (!quick && stats.count >= MIN_SAMPLES &&
                (stats.count - MIN_SAMPLES) % SAMPLE_STEP == 0) {
                progress(map, ci, operations[op], &stats);
            }
        } while (quick ? stats.count < 3 : !bench_stats_done(&stats));
        if (quick) {
            progress(map, ci, operations[op], &stats);
        }
        fprintf(out, "%s,%s,%zu,%s,%s,%zu,%zu,%.9g,%.9g,%zu,%zu,%.17g,",
                map->name(), scenario, key_count,
                ci ? "case-insensitive" : "case-sensitive", operations[op],
                stats.count, ops, stats.mean, bench_stats_stddev(&stats),
                info.bytes, info.growths, info.loadfactor);
        if (quick) {
            fputs(",\n", out);
        } else {
            fprintf(out, "%.9g,%.9g\n", bench_stats_rciw(&stats), TARGET_RCIW);
        }
        fflush(out);
    }
}
int main(int argc, char **argv)
{
    int growth_only = 0;
    const char *only = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--quick") == 0) {
            quick = 1;
        } else if (strcmp(argv[i], "--metadata") == 0) {
            metadata_only = 1;
        } else if (strcmp(argv[i], "--growth") == 0) {
            growth_only = 1;
        } else if (strcmp(argv[i], "--map") == 0 && i + 1 < argc) {
            only = argv[++i];
        } else if (strcmp(argv[i], "--describe") == 0) {
            printf("hash: %s\n", hashmap_hash_backend());
            return 0;
        } else {
            fprintf(stderr, "usage: %s [--quick] [--growth] [--map ID] [--describe|--metadata]\n", argv[0]);
            return 1;
        }
    }
    prepare_input();
    if (!metadata_only) {
        /* Mean cost of an empty timer pair, excluded from all measured intervals. */
        for (size_t i = 0; i < 100000; i++) {
            double start = now_ns();
            timer_overhead += now_ns() - start;
        }
        timer_overhead /= 100000;
        fprintf(stderr, "timer pair overhead: %.2f ns\n", timer_overhead);
        mkdir("results", 0755);
        mkdir("results/storage", 0755);
    } else {
        fputs("map,scenario,count,mode,load_factor\n", stdout);
    }
    enum { RESERVED, GROWTH, REMOVAL };
    static const char *const scenarios[] = {"reserved", "growth-allocated", "removal"};
    static const struct {
        size_t count;
        int scenario;
    } cases[] = {
        {32, RESERVED}, {64, RESERVED}, {128, RESERVED},
        {512, RESERVED}, {1024, RESERVED}, {8192, RESERVED},
        {256, GROWTH}, {512, GROWTH}, {1024, GROWTH}, {8192, GROWTH},
        {32, REMOVAL}, {64, REMOVAL}, {128, REMOVAL}
    };
    for (size_t m = 0; m < sizeof(maps) / sizeof(maps[0]); m++) {
        const hashmap_t *map = &maps[m];
        if (only && strcmp(only, map->id) != 0) {
            continue;
        }
        char path[256];
        snprintf(path, sizeof(path), "results/storage/%s-%s.csv", map->id, BENCH_VARIANT);
        FILE *out = metadata_only ? stdout : fopen(path, "w");
        if (out == NULL) {
            perror(path);
            return 1;
        }
        if (!metadata_only) {
            fputs("map,scenario,count,mode,operation,samples,iterations,mean_ns,stddev_ns,container_bytes,growths,load_factor,rciw,target_rciw\n", out);
        }
        for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
            int growth = cases[c].scenario == GROWTH;
            int removal = cases[c].scenario == REMOVAL;
            if ((growth_only && !growth) || (metadata_only && removal)) {
                continue;
            }
            key_count = cases[c].count;
            scenario = scenarios[cases[c].scenario];
            if (removal) {
                prepare_removal();
            } else if (key_count >= RANDOM_ORDER_KEYS) {
                static size_t order[MAX_KEYS];
                for (size_t i = 0; i < key_count; i++) {
                    order[i] = i;
                }
                prepare_queries(order, key_count);
            }
            fprintf(stderr, "%s/%s %s %zu keys: starting\n",
                    map->name(), BENCH_VARIANT, scenario, key_count);
            for (int ci = 0; ci < 2; ci++) {
                new_fn create = growth ? (ci ? map->grow_ci : map->grow) :
                                         (ci ? map->create_ci : map->create);
                bench_case(out, map, create, ci, removal);
            }
        }
        if (!metadata_only) {
            fclose(out);
        }
    }
    return 0;
}
