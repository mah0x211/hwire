/* The driver selects a seeded permutation of case-insensitively unique keys.
 * Synthetic names follow when more keys are needed than the corpus has.
 * Preparation runs before timing; adapters receive valid borrowed slices. */
#ifndef BENCH_INPUT_H
#define BENCH_INPUT_H
#include "../data/headers/headers_512.h"
#include <stdint.h>
#include <string.h>
enum { MAX_KEYS = 8192 };
static hwire_kv_pair_t selected_pairs[MAX_KEYS];
static hwire_str_t selected_hits[MAX_KEYS];
static hwire_str_t selected_ci_hits[MAX_KEYS];
static hwire_str_t selected_misses[MAX_KEYS];
static char synthetic_keys[MAX_KEYS][HEADER_MAX_KEY + 1];
static char synthetic_hits[MAX_KEYS][HEADER_MAX_KEY + 1];
static char synthetic_ci_hits[MAX_KEYS][HEADER_MAX_KEY + 1];
static char synthetic_misses[MAX_KEYS][HEADER_MAX_KEY + 1];

static int input_equal_ci(hwire_str_t a, hwire_str_t b)
{
    if (a.len != b.len) {
        return 0;
    }
    for (size_t i = 0; i < a.len; i++) {
        unsigned char x = (unsigned char)a.ptr[i], y = (unsigned char)b.ptr[i];
        x = x >= 'A' && x <= 'Z' ? x + ('a' - 'A') : x;
        y = y >= 'A' && y <= 'Z' ? y + ('a' - 'A') : y;
        if (x != y) {
            return 0;
        }
    }
    return 1;
}
static uint32_t input_random(uint32_t *seed)
{
    *seed ^= *seed << 13;
    *seed ^= *seed >> 17;
    *seed ^= *seed << 5;
    return *seed;
}
/* Like the synthetic names of the corpus: X- and 6-22 random letters. */
static void prepare_synthetic_keys(size_t first, uint32_t *seed)
{
    for (size_t i = first; i < MAX_KEYS; i++) {
        hwire_str_t key = {0, synthetic_keys[i]};
        size_t j;
        do {
            memcpy(synthetic_keys[i], "X-", 2);
            key.len = 8 + input_random(seed) % 17;
            for (size_t c = 2; c < key.len; c++) {
                synthetic_keys[i][c] = (char)('a' + input_random(seed) % 26);
            }
            for (j = 0; j < i && !input_equal_ci(key, selected_pairs[j].key); j++) {
            }
        } while (j < i);
        for (size_t c = 0; c < key.len; c++) {
            synthetic_hits[i][c] = key.ptr[c];
            synthetic_ci_hits[i][c] = key.ptr[c] == '-' ? '-' : key.ptr[c] ^ 0x20;
            synthetic_misses[i][c] = c ? key.ptr[c] : '!';
        }
        selected_pairs[i].key = key;
        selected_pairs[i].value = HEADER_PAIRS[i % HEADER_COUNT].value;
        selected_hits[i] = (hwire_str_t){key.len, synthetic_hits[i]};
        selected_ci_hits[i] = (hwire_str_t){key.len, synthetic_ci_hits[i]};
        selected_misses[i] = (hwire_str_t){key.len, synthetic_misses[i]};
    }
}
static void prepare_input(void)
{
    size_t unique[HEADER_COUNT];
    size_t n = 0;
    for (size_t i = 0; i < HEADER_COUNT; i++) {
        size_t j = 0;
        while (j < n && !input_equal_ci(HEADER_PAIRS[i].key, HEADER_PAIRS[unique[j]].key)) {
            j++;
        }
        if (j == n) {
            unique[n++] = i;
        }
    }
    /* Fixed xorshift seed makes every implementation/sample use the same set.
     * Fisher-Yates selects without replacement; nested prefixes isolate size. */
    uint32_t seed = 42;
    for (size_t i = n; i > 1; i--) {
        size_t j = input_random(&seed) % i;
        size_t tmp = unique[i - 1];
        unique[i - 1] = unique[j];
        unique[j] = tmp;
    }
    for (size_t i = 0; i < n; i++) {
        size_t k = unique[i];
        selected_pairs[i] = HEADER_PAIRS[k];
        selected_hits[i] = hits[k];
        selected_ci_hits[i] = ci_hits[k];
        selected_misses[i] = misses[k];
    }
    prepare_synthetic_keys(n, &seed);
}
#endif
