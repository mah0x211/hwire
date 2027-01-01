#include "hwire_table.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum {
    SEGMENTS     = 3,
    MAX_CAPACITY = 32,
    MAX_PAIRS    = SEGMENTS * MAX_CAPACITY,
    /* Pairs with the same number differ only in letter case. */
    NAMES        = 16
};

static const struct {
    hwire_str_t name;
    int folded;
} names[NAMES] = {
    {{.ptr = "foo", .len = 3},                     0 },
    {{.ptr = "Foo", .len = 3},                     0 },
    {{.ptr = "FOO", .len = 3},                     0 },
    {{.ptr = "via", .len = 3},                     1 },
    {{.ptr = "Via", .len = 3},                     1 },
    {{.ptr = "", .len = 0},                        2 },
    {{.ptr = "f\0o", .len = 3},                    3 },
    {{.ptr = "content-type-of-a-body", .len = 22}, 4 },
    {{.ptr = "Content-Type-Of-A-Body", .len = 22}, 4 },
    {{.ptr = "a", .len = 1},                       5 },
    {{.ptr = "b", .len = 1},                       6 },
    {{.ptr = "c", .len = 1},                       7 },
    {{.ptr = "d", .len = 1},                       8 },
    {{.ptr = "e", .len = 1},                       9 },
    {{.ptr = "g", .len = 1},                       10},
    {{.ptr = "h", .len = 1},                       11},
};

/* What a table must contain, in insertion order. */
typedef struct {
    size_t name;
    size_t segment;
    const char *value;
    const hwire_kv_pair_t *entry; /* Set when the pair is seen first. */
} expected_t;

static expected_t expected[MAX_PAIRS];
static size_t nexpected;
static const char values[65536];

static hwire_table_t tables[SEGMENTS];
static hwire_kv_pair_t storage[SEGMENTS][MAX_CAPACITY];
static hwire_table_index_t indexes[SEGMENTS][HWIRE_TABLE_INDEX_BOTH_CAPACITY(
    MAX_CAPACITY, HWIRE_TABLE_SLOTS_CAP_8N)];

static uint64_t random_state;

static size_t random_below(size_t limit)
{
    random_state ^= random_state << 13u;
    random_state ^= random_state >> 7u;
    random_state ^= random_state << 17u;
    return (size_t)(random_state >> 33u) % limit;
}

static int same_name(size_t a, size_t b, int ci)
{
    return a == b || (ci && names[a].folded == names[b].folded);
}

/* Return the number of dropped pairs. Move *position with the pairs after it.
 */
static size_t drop_name(size_t name, int ci, size_t *position)
{
    size_t kept   = 0;
    size_t before = 0;
    for (size_t i = 0; i < nexpected; ++i) {
        if (!same_name(expected[i].name, name, ci)) {
            before += i < *position;
            expected[kept++] = expected[i];
        }
    }
    size_t count = nexpected - kept;
    nexpected    = kept;
    *position    = before;
    return count;
}

static void drop_at(size_t position)
{
    --nexpected;
    memmove(&expected[position], &expected[position + 1u],
            (nexpected - position) * sizeof(expected[0]));
}

static const hwire_kv_pair_t *next_match(hwire_table_iter_t *iter, int ci)
{
    return ci ? hwire_table_next_ci(iter) : hwire_table_next(iter);
}

/* Return the first expected pair from position on, or NULL. */
static const hwire_kv_pair_t *expected_match(size_t position, size_t name,
                                             int ci)
{
    for (; position < nexpected; ++position) {
        if (same_name(expected[position].name, name, ci)) {
            return expected[position].entry;
        }
    }
    return NULL;
}

static void check_table(void)
{
    const hwire_table_t *table = &tables[0];
    hwire_table_iter_t iter    = {.table = NULL};
    for (size_t i = 0; i < nexpected; ++i) {
        const hwire_kv_pair_t *entry = hwire_table_iterate(table, &iter);
        assert(entry && entry->value.ptr == expected[i].value);
        assert(iter.table == &tables[expected[i].segment]);
        if (!expected[i].entry) {
            expected[i].entry = entry;
        }
        assert(entry == expected[i].entry);
    }
    assert(hwire_table_iterate(table, &iter) == NULL);

    for (size_t name = 0; name < NAMES; ++name) {
        const hwire_str_t key = names[name].name;
        for (int ci = 0; ci < 2; ++ci) {
            int enabled  = table->mode & (ci ? HWIRE_TABLE_CASE_INSENSITIVE :
                                               HWIRE_TABLE_CASE_SENSITIVE);
            size_t count = 0;
            iter         = (hwire_table_iter_t){.table = NULL};
            const hwire_kv_pair_t *entry =
                ci ? hwire_table_get_ci(table, key.ptr, key.len, &iter) :
                     hwire_table_get(table, key.ptr, key.len, &iter);
            for (size_t i = 0; enabled && i < nexpected; ++i) {
                if (same_name(expected[i].name, name, ci)) {
                    assert(entry == expected[i].entry);
                    entry = next_match(&iter, ci);
                    ++count;
                }
            }
            assert(entry == NULL);

            hwire_table_query_t query;
            assert((ci ? hwire_table_prepare_ci :
                         hwire_table_prepare)(&table->key, key.ptr, key.len,
                                              &query) == HWIRE_TABLE_OK);
            assert((ci ? hwire_table_count_ci : hwire_table_count)(
                       table, &query, NULL, NULL) == count);
        }
    }
}

/* Push a pair, or check that the last segment is full. */
static void push_random(size_t last, size_t capacity, size_t *value)
{
    size_t used = 0;
    for (size_t i = 0; i < nexpected; ++i) {
        used += expected[i].segment == last;
    }
    size_t name          = random_below(NAMES);
    hwire_kv_pair_t pair = {
        .key = names[name].name, .value = {.ptr = &values[*value], .len = 1}
    };
    hwire_table_code_t code = hwire_table_push(&tables[0], &pair);
    if (used == capacity) {
        assert(code == HWIRE_TABLE_EFULL);
        return;
    }
    assert(code == HWIRE_TABLE_OK);
    expected[nexpected++] = (expected_t){
        .name    = name,
        .segment = last,
        .value   = pair.value.ptr,
    };
    ++*value;
}

static size_t remove_name(size_t name, int ci)
{
    const hwire_str_t key = names[name].name;
    return ci ? hwire_table_remove_ci(&tables[0], key.ptr, key.len) :
                hwire_table_remove(&tables[0], key.ptr, key.len);
}

/* Visit all pairs and remove some of them on the way. */
static void remove_while_iterating(hwire_table_mode_t mode)
{
    hwire_table_iter_t iter = {.table = NULL};
    const hwire_kv_pair_t *entry;
    size_t position = 0;
    while ((entry = hwire_table_iterate(&tables[0], &iter)) != NULL) {
        assert(position < nexpected && entry == expected[position].entry);
        size_t name   = expected[position].name;
        size_t action = random_below(12);
        if (action == 0) {
            assert(hwire_table_remove_at(&tables[0], &iter) == HWIRE_TABLE_OK);
            assert(hwire_table_remove_at(&tables[0], &iter) ==
                   HWIRE_TABLE_EINVAL);
            drop_at(position);
            for (int ci = 0; ci < 2; ++ci) {
                if (mode & (ci ? HWIRE_TABLE_CASE_INSENSITIVE :
                                 HWIRE_TABLE_CASE_SENSITIVE)) {
                    hwire_table_iter_t copy = iter;
                    assert(next_match(&copy, ci) ==
                           expected_match(position, name, ci));
                }
            }
        } else if (action < 3) {
            int ci = action == 2;
            if (mode & (ci ? HWIRE_TABLE_CASE_INSENSITIVE :
                             HWIRE_TABLE_CASE_SENSITIVE)) {
                size_t count = drop_name(name, ci, &position);
                assert(remove_name(name, ci) == count);
            } else {
                assert(remove_name(name, ci) == 0);
                ++position;
            }
        } else {
            ++position;
        }
    }
    assert(position == nexpected);
}

/* Compare a table with a plain list after every step. */
static void test_random(hwire_table_mode_t mode, size_t capacity,
                        hwire_table_slots_capacity_t slots_capacity)
{
    hwire_table_key_t key;
    size_t last  = 0;
    size_t value = 0;
    nexpected    = 0;
    random_state = mode * UINT64_C(1000003) + capacity * 101u + slots_capacity;
    hwire_table_key_init(&key, random_state);
    /* Removal must not depend on what the storage contained. */
    memset(tables, 0xa5, sizeof(tables));
    memset(indexes, 0xa5, sizeof(indexes));
    assert(hwire_table_init(&tables[0], &key, mode, storage[0], capacity,
                            indexes[0], slots_capacity) == HWIRE_TABLE_OK);

    for (size_t step = 0; step < 900; ++step) {
        size_t action  = random_below(100);
        size_t ignored = 0;
        /* Alternate between filling and emptying. */
        if (action < ((step / 100u) % 2u ? 45u : 80u)) {
            push_random(last, capacity, &value);
        } else if (action < 95) {
            size_t name  = random_below(NAMES);
            int ci       = (int)random_below(2);
            size_t count = mode & (ci ? HWIRE_TABLE_CASE_INSENSITIVE :
                                        HWIRE_TABLE_CASE_SENSITIVE) ?
                               drop_name(name, ci, &ignored) :
                               0;
            assert(remove_name(name, ci) == count);
        } else {
            remove_while_iterating(mode);
        }
        check_table();

        if (step % 300u == 299u && last + 1u < SEGMENTS) {
            size_t next = last + 1u;
            assert(hwire_table_init(&tables[next], &key, mode, storage[next],
                                    capacity, indexes[next],
                                    slots_capacity) == HWIRE_TABLE_OK);
            /* A segment with the entry of a removed pair is not full. */
            size_t used;
            do {
                used = 0;
                for (size_t i = 0; i < nexpected; ++i) {
                    used += expected[i].segment == last;
                }
                assert(
                    hwire_table_link(&tables[0], &tables[next]) ==
                    (used == capacity ? HWIRE_TABLE_OK : HWIRE_TABLE_EINVAL));
                if (used < capacity) {
                    push_random(last, capacity, &value);
                }
            } while (used < capacity);
            last = next;
            check_table();
        }
    }
}

static void init_table(hwire_table_t *table, hwire_table_mode_t mode,
                       size_t segment, size_t capacity)
{
    hwire_table_key_t key;
    hwire_table_key_init(&key, 42);
    assert(hwire_table_init(table, &key, mode, storage[segment], capacity,
                            indexes[segment],
                            HWIRE_TABLE_SLOTS_CAP_2N) == HWIRE_TABLE_OK);
}

static void push_name(hwire_table_t *table, const char *name)
{
    hwire_kv_pair_t pair = {
        .key = {.ptr = name, .len = strlen(name)}
    };
    assert(hwire_table_push(table, &pair) == HWIRE_TABLE_OK);
}

static void test_invalid_position(void)
{
    hwire_table_t *root     = &tables[0];
    hwire_table_t *child    = &tables[1];
    hwire_table_t *other    = &tables[2];
    hwire_table_iter_t iter = {.table = NULL};
    init_table(root, HWIRE_TABLE_CASE_INSENSITIVE, 0, 1);
    init_table(child, HWIRE_TABLE_CASE_INSENSITIVE, 1, 2);
    init_table(other, HWIRE_TABLE_CASE_INSENSITIVE, 2, 2);
    push_name(root, "foo");
    push_name(other, "foo");

    assert(hwire_table_remove_at(root, NULL) == HWIRE_TABLE_EINVAL);
    assert(hwire_table_iterate(NULL, &iter) == NULL);
    assert(hwire_table_remove_at(root, &iter) == HWIRE_TABLE_EINVAL);
    assert(hwire_table_get_ci(other, "foo", 3, &iter) != NULL);
    assert(hwire_table_remove_at(NULL, &iter) == HWIRE_TABLE_EINVAL);
    assert(hwire_table_remove_at(root, &iter) == HWIRE_TABLE_EINVAL);
    /* The unused entry must not even be read. */
    storage[2][1] = (hwire_kv_pair_t){
        .key = {.ptr = NULL, .len = 3}
    };
    iter = (hwire_table_iter_t){.table = other, .index = 1};
    assert(hwire_table_remove_at(other, &iter) == HWIRE_TABLE_EINVAL);

    /* A detached segment no longer belongs to the chain. */
    assert(hwire_table_link(root, child) == HWIRE_TABLE_OK);
    push_name(root, "Foo");
    assert(hwire_table_unlink(root) == child);
    assert(hwire_table_get_ci(child, "foo", 3, &iter) != NULL);
    assert(hwire_table_remove_at(root, &iter) == HWIRE_TABLE_EINVAL);
    assert(hwire_table_remove_at(child, &iter) == HWIRE_TABLE_OK);
    assert(hwire_table_get_ci(child, "foo", 3, NULL) == NULL);
    assert(hwire_table_get_ci(root, "foo", 3, NULL) != NULL);
    assert(hwire_table_get_ci(other, "foo", 3, NULL) != NULL);
}

/* A reset table starts without the order of its earlier pairs. */
static void test_reset(void)
{
    hwire_table_t *table    = &tables[0];
    hwire_table_iter_t iter = {.table = NULL};
    init_table(table, HWIRE_TABLE_CASE_SENSITIVE, 0, 2);
    push_name(table, "a");
    push_name(table, "b");
    assert(hwire_table_remove(table, "a", 1) == 1);

    init_table(table, HWIRE_TABLE_CASE_SENSITIVE, 0, 2);
    push_name(table, "c");
    push_name(table, "d");
    hwire_kv_pair_t extra = {
        .key = {.ptr = "e", .len = 1}
    };
    assert(hwire_table_push(table, &extra) == HWIRE_TABLE_EFULL);
    assert(hwire_table_iterate(table, &iter) == &storage[0][0]);
    assert(hwire_table_iterate(table, &iter) == &storage[0][1]);
    assert(hwire_table_iterate(table, &iter) == NULL);

    /* So does a segment that is linked again. */
    init_table(&tables[1], HWIRE_TABLE_CASE_SENSITIVE, 1, 2);
    push_name(&tables[1], "x");
    push_name(&tables[1], "y");
    assert(hwire_table_remove(&tables[1], "x", 1) == 1);
    assert(hwire_table_link(table, &tables[1]) == HWIRE_TABLE_OK);
    push_name(table, "e");
    iter = (hwire_table_iter_t){.table = NULL};
    assert(hwire_table_iterate(table, &iter) == &storage[0][0]);
    assert(hwire_table_iterate(table, &iter) == &storage[0][1]);
    assert(hwire_table_iterate(table, &iter) == &storage[1][0]);
    assert(hwire_table_iterate(table, &iter) == NULL);
}

/* Every reference must fit its type in the largest table. */
static void test_max_capacity(void)
{
    enum {
        COUNT = 32768
    };
    static hwire_kv_pair_t pairs[COUNT];
    static hwire_table_index_t
        index[HWIRE_TABLE_INDEX_CAPACITY(COUNT, HWIRE_TABLE_SLOTS_CAP_2N)];
    static char keys[COUNT][8];
    hwire_table_t table;
    hwire_table_key_t key;
    hwire_table_key_init(&key, 7);
    assert(hwire_table_init(&table, &key, HWIRE_TABLE_CASE_SENSITIVE, pairs,
                            COUNT, index,
                            HWIRE_TABLE_SLOTS_CAP_2N) == HWIRE_TABLE_OK);
    for (unsigned i = 0; i < COUNT; ++i) {
        assert(snprintf(keys[i], sizeof(keys[i]), "%u", i) > 0);
        push_name(&table, keys[i]);
    }
    for (int round = 0; round < 2; ++round) {
        for (size_t i = 0; i < COUNT; ++i) {
            assert(hwire_table_remove(&table, keys[i], strlen(keys[i])) == 1);
        }
        hwire_table_iter_t iter = {.table = NULL};
        assert(hwire_table_iterate(&table, &iter) == NULL);
        for (size_t i = 0; i < COUNT; ++i) {
            push_name(&table, keys[i]);
        }
        for (size_t i = 0; i < COUNT; ++i) {
            const hwire_kv_pair_t *entry = hwire_table_iterate(&table, &iter);
            assert(entry && entry->key.ptr == keys[i]);
        }
        assert(hwire_table_iterate(&table, &iter) == NULL);
    }
}

int main(void)
{
    static const hwire_table_slots_capacity_t slots[] = {
        HWIRE_TABLE_SLOTS_CAP_2N, HWIRE_TABLE_SLOTS_CAP_4N,
        HWIRE_TABLE_SLOTS_CAP_8N};
    for (hwire_table_mode_t mode = HWIRE_TABLE_CASE_SENSITIVE; mode <= 3;
         ++mode) {
        for (size_t capacity = 1; capacity <= MAX_CAPACITY; capacity *= 2) {
            for (size_t i = 0; i < sizeof(slots) / sizeof(slots[0]); ++i) {
                test_random(mode, capacity, slots[i]);
            }
        }
    }
    test_invalid_position();
    test_reset();
    test_max_capacity();
    puts("removal tests passed");
    return 0;
}
