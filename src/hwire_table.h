#ifndef HWIRE_TABLE_H
#define HWIRE_TABLE_H

#include "hwire.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Round a requested pair count up to a supported table capacity.
 *
 * The result is an integer constant expression when n is one. Valid requests
 * are 1 through 32768; zero and out-of-range requests produce zero. Evaluate
 * n without side effects because this macro may evaluate it more than once.
 */
#define HWIRE_TABLE_CAPACITY(n)                                                \
    ((n) <= 0 || (n) > 32768 ? 0 :                                             \
     (n) <= 1                ? 1 :                                             \
     (n) <= 2                ? 2 :                                             \
     (n) <= 4                ? 4 :                                             \
     (n) <= 8                ? 8 :                                             \
     (n) <= 16               ? 16 :                                            \
     (n) <= 32               ? 32 :                                            \
     (n) <= 64               ? 64 :                                            \
     (n) <= 128              ? 128 :                                           \
     (n) <= 256              ? 256 :                                           \
     (n) <= 512              ? 512 :                                           \
     (n) <= 1024             ? 1024 :                                          \
     (n) <= 2048             ? 2048 :                                          \
     (n) <= 4096             ? 4096 :                                          \
     (n) <= 8192             ? 8192 :                                          \
     (n) <= 16384            ? 16384 :                                         \
                               32768)

/**
 * Key for AES byte hashing or SipHash-1-3. Supply 128 secret bits when
 * hash-flood resistance matters. Hash values are internal and not persistent.
 */
typedef struct {
    uint64_t words[2];
} hwire_table_key_t;

/**
 * @brief Element type for caller-owned table index storage.
 *
 * Slots and duplicate chains encode entry index + 1; zero means an empty slot
 * or the end of a chain. The insertion order, which is only stored after a
 * removal, uses plain indexes. Applications allocate the required elements with
 * HWIRE_TABLE_INDEX_CAPACITY or HWIRE_TABLE_INDEX_BOTH_CAPACITY.
 */
typedef uint16_t hwire_table_index_t;

/**
 * Slot count relative to pair capacity. Each index keeps at least twice as
 * many slots as pairs, so a full pair array still leaves empty probe slots.
 */
typedef enum {
    HWIRE_TABLE_SLOTS_CAP_2N = 2,
    HWIRE_TABLE_SLOTS_CAP_4N = 4,
    HWIRE_TABLE_SLOTS_CAP_8N = 8
} hwire_table_slots_capacity_t;

/**
 * Elements per pair for one index: the selected slot multiplier plus 2u
 * for N duplicate-next references and N duplicate-tail references, plus 2u for
 * the next and previous pair in insertion order.
 */
#define HWIRE_TABLE_INDEX_FACTOR(slots_capacity) ((size_t)(slots_capacity) + 4u)

/** Two indexes each need their own slots, duplicate-next and duplicate-tail.
 * They share the insertion order. */
#define HWIRE_TABLE_INDEX_BOTH_FACTOR(slots_capacity)                          \
    (((size_t)(slots_capacity) + 2u) * 2u + 2u)

/** Number of index elements for exact-only or CI-only lookup.
 * Both arguments must be supported values; these macros do not validate them.
 */
#define HWIRE_TABLE_INDEX_CAPACITY(capacity, slots_capacity)                   \
    ((size_t)(capacity) * HWIRE_TABLE_INDEX_FACTOR(slots_capacity))

/** Number of index elements for both exact and CI lookup. */
#define HWIRE_TABLE_INDEX_BOTH_CAPACITY(capacity, slots_capacity)              \
    ((size_t)(capacity) * HWIRE_TABLE_INDEX_BOTH_FACTOR(slots_capacity))

/** Bit set selecting key comparisons; combine the two flags with bitwise OR. */
typedef uint16_t hwire_table_mode_t;

/** Enable exact indexing. */
#define HWIRE_TABLE_CASE_SENSITIVE   UINT16_C(0x01)
/** Enable ASCII-CI indexing. */
#define HWIRE_TABLE_CASE_INSENSITIVE UINT16_C(0x02)

/** Table descriptor; initialize it before using any lookup or iteration API. */
typedef struct hwire_table {
    hwire_kv_pair_t *entries;
    hwire_table_index_t *index;
    hwire_table_key_t key;
    uint32_t mask;
    uint16_t capacity;
    uint16_t len;            /**< Used entries, including removed pairs */
    hwire_table_mode_t mode; /**< Validated indexing flags */
    /* The first removal sets the next three. While first is 0, last and free
     * are not initialized. */
    uint16_t first;           /**< First pair index + 1; 0 before a removal */
    uint16_t last;            /**< Last pair index if len equals capacity */
    uint16_t free;            /**< First removed entry index + 1, or 0 */
    struct hwire_table *next; /**< Next caller-owned segment, or NULL */
    struct hwire_table *tail; /**< Last segment; authoritative at chain root */
} hwire_table_t;

/** Current pair position. Initialize with {0} for iteration.
 * Fields are maintained by the APIs; do not modify a live cursor. */
typedef struct {
    const hwire_table_t *table;
    uint16_t index;
    uint64_t
        hashes[2]; /**< [0] exact, [1] ASCII-CI; zero triggers recomputation */
} hwire_table_iter_t;

/** A key with its precomputed hash, reusable for any number of counts.
 * Fields are maintained by the prepare functions; do not modify them. */
typedef struct {
    hwire_str_t name;        /**< Borrowed key bytes */
    hwire_table_key_t key;   /**< Hash key used for hash */
    uint64_t hash;           /**< Hash for the comparison in mode */
    hwire_table_mode_t mode; /**< Exact or ASCII-CI */
} hwire_table_query_t;

/** Results of operations that can reject an input or exhaust pair capacity. */
typedef enum {
    HWIRE_TABLE_OK     = 0,
    HWIRE_TABLE_EINVAL = -1, /**< Invalid argument, slice, link or position */
    HWIRE_TABLE_ECAPACITY = -2, /**< Unsupported initialization capacity */
    HWIRE_TABLE_EFULL     = -3  /**< Pair capacity already exhausted */
} hwire_table_code_t;

/**
 * @brief Expand a 64-bit seed into a deterministic 128-bit hash key.
 * @param key Non-NULL destination.
 * @param seed Caller-selected seed, possibly derived from a pointer or counter.
 *
 * This helper adds no entropy. A predictable seed does not provide deliberate
 * hash-flood resistance; supply a separately generated secret key if needed.
 */
void hwire_table_key_init(hwire_table_key_t *key, uint64_t seed);

/**
 * @brief Initialize or reset a table using caller-owned storage.
 * @param table Non-NULL table descriptor.
 * @param key Non-NULL hash key, copied into the table.
 * @param mode HWIRE_TABLE_CASE_SENSITIVE, HWIRE_TABLE_CASE_INSENSITIVE, or
 *             their bitwise OR. Zero and unknown bits are invalid.
 * @param entries Non-NULL mutable array of at least capacity pairs.
 * @param capacity Maximum number of pairs, including duplicates; a power of
 *                 two in [1, 32768].
 * @param index Non-NULL mutable array. Supply at least
 *              HWIRE_TABLE_INDEX_CAPACITY(capacity, slots_capacity) elements
 *              for a single index or HWIRE_TABLE_INDEX_BOTH_CAPACITY(capacity,
 *              slots_capacity) when both flags are enabled.
 * @param slots_capacity HWIRE_TABLE_SLOTS_CAP_2N, HWIRE_TABLE_SLOTS_CAP_4N,
 *                       or HWIRE_TABLE_SLOTS_CAP_8N.
 *                       Each enabled index has slots_capacity * capacity slots.
 * @return HWIRE_TABLE_OK on success; HWIRE_TABLE_EINVAL for invalid pointers,
 *         mode or slots_capacity; HWIRE_TABLE_ECAPACITY for invalid capacity.
 *
 * No allocation occurs. Initialization zeroes the slots and duplicate chains
 * for the selected mode and slot capacity, leaving the pair array unchanged.
 * The insertion order at the end of the index array is written by the first
 * removal. The build uses AES hashing when the compiler target enables ARM
 * NEON/AES or x86 AES/SSE2/SSSE3, otherwise SipHash-1-3. Use target flags such
 * as -mcpu=native on ARM or -march=native (or -maes -mssse3) on x86. Define
 * HWIRE_NO_AES or HWIRE_NO_SIMD to select SipHash-1-3. There is no runtime CPU
 * check. On invalid arguments the table, entries, and index are unchanged. A
 * successful reset invalidates prior pair and iterator results. Unlink all
 * following segments before resetting a chain root; do not reset a linked
 * segment.
 */
hwire_table_code_t
hwire_table_init(hwire_table_t *table, const hwire_table_key_t *key,
                 hwire_table_mode_t mode, hwire_kv_pair_t *entries,
                 size_t capacity, hwire_table_index_t *index,
                 hwire_table_slots_capacity_t slots_capacity);

/**
 * @brief Append an exclusively owned, standalone segment to a full chain.
 * @param table Initialized chain root; its final segment must be full, without
 *              the entry of a removed pair.
 * @param next_table Initialized standalone segment with compatible storage.
 * @return HWIRE_TABLE_OK or HWIRE_TABLE_EINVAL for NULL, self-link, nonfull
 *         tail, already linked segment, or incompatible indexing storage.
 *
 * Single-index segments may use either comparison; dual-index segments may
 * link only to dual-index chains. Copies the root key and mode, clears the
 * appended index and resets its length. Pair bytes are left untouched.
 * Each segment retains its own pair capacity and slot count; linked segments
 * may select different slot capacities. No allocation or reindexing occurs.
 * Rejection changes neither descriptor.
 * The caller must not link storage already owned by another chain. Operate on
 * the chain root for push/link/unlink and do not reset linked descriptors.
 * Link invalidates existing iterators.
 */
hwire_table_code_t hwire_table_link(hwire_table_t *table,
                                    hwire_table_t *next_table);

/**
 * @brief Detach the segment immediately following the chain root.
 * @param table Initialized chain root, or NULL.
 * @return Detached standalone segment, or NULL if none follows.
 *
 * Reconnects the remaining suffix in constant time. Detached pairs and indexes
 * remain readable; the caller owns their storage and may reuse or release it.
 * Unlink invalidates existing iterators for the affected chain.
 */
hwire_table_t *hwire_table_unlink(hwire_table_t *table);

/**
 * @brief Append a borrowed key/value pair to every enabled index.
 * @param table Initialized chain root.
 * @param kv Non-NULL pair to copy by value. A nonempty slice needs a pointer.
 * @return HWIRE_TABLE_OK, HWIRE_TABLE_EINVAL for invalid arguments, or
 *         HWIRE_TABLE_EFULL when capacity has been exhausted.
 *
 * A failed push leaves the table unchanged. The caller retains ownership of
 * key and value bytes. Values are not normalized or combined. Inserts into the
 * final segment; EFULL means that segment needs another linked segment. The new
 * pair is the last one in insertion order, also when it takes the entry of a
 * removed pair, which happens once every entry has been used.
 */
hwire_table_code_t hwire_table_push(hwire_table_t *table,
                                    const hwire_kv_pair_t *kv);

/**
 * @brief Remove every pair whose key matches exactly.
 * @param table Non-NULL initialized chain root.
 * @param key Non-NULL key bytes; use an empty string when keylen is zero.
 * @param keylen Number of key bytes; embedded NUL bytes are significant.
 * @return Number of removed pairs in all segments; zero if absent or exact
 *         indexing was disabled during initialization.
 *
 * Remaining pairs keep their addresses and insertion order, and iterators at
 * them stay valid. An iterator at a removed pair can continue with
 * hwire_table_iterate until the next change of the table. The stored key bytes
 * must still be readable. Later pushes reuse the entries of removed pairs in
 * the final segment; those in other segments stay unused.
 */
size_t hwire_table_remove(hwire_table_t *table, const char *key, size_t keylen);

/**
 * @brief Remove every pair whose key matches ignoring ASCII case.
 *
 * Arguments, result and effects are those of hwire_table_remove, with the
 * comparison of hwire_table_get_ci.
 */
size_t hwire_table_remove_ci(hwire_table_t *table, const char *key,
                             size_t keylen);

/**
 * @brief Remove the pair at an iterator position.
 * @param table Initialized chain root containing the pair.
 * @param iter Position from a lookup or iteration; not modified.
 * @return HWIRE_TABLE_OK, or HWIRE_TABLE_EINVAL without a change for NULL
 *         arguments, an empty iterator, a position outside the chain or a pair
 *         that is already removed.
 *
 * The iterator can continue with hwire_table_iterate, hwire_table_next and
 * hwire_table_next_ci until the next change of the table. Otherwise the effects
 * are those of hwire_table_remove. Follows the duplicates before the pair, so
 * the time grows with their number.
 */
hwire_table_code_t hwire_table_remove_at(hwire_table_t *table,
                                         const hwire_table_iter_t *iter);

/**
 * @brief Find the first pair whose key matches exactly, byte for byte.
 * @param table Non-NULL initialized table.
 * @param key Non-NULL query bytes; use an empty string when keylen is zero.
 * @param keylen Number of query bytes; embedded NUL bytes are significant.
 * @param iter Optional position destination; unchanged on failure.
 *             Pass NULL for first-match-only lookup.
 * @return First matching pair in push order, or NULL if absent or exact
 *         indexing was disabled during initialization.
 *
 * The table must be initialized; table and key must be non-NULL.
 * Absence is an ordinary lookup result, not an error code. Hashes once and
 * searches following segments in insertion order.
 */
const hwire_kv_pair_t *hwire_table_get(const hwire_table_t *table,
                                       const char *key, size_t keylen,
                                       hwire_table_iter_t *iter);

/**
 * @brief Find the first pair after folding only ASCII A-Z to a-z.
 * @param table Non-NULL initialized table.
 * @param key Non-NULL query bytes; use an empty string when keylen is zero.
 * @param keylen Number of query bytes; embedded NUL bytes are significant.
 * @param iter Optional position destination; unchanged on failure.
 *             Pass NULL for first-match-only lookup.
 * @return First matching pair in push order, or NULL if absent or CI indexing
 *         was disabled during initialization.
 *
 * Non-ASCII bytes are compared unchanged; this is not Unicode case folding.
 * The table must be initialized; table and key must be non-NULL.
 */
const hwire_kv_pair_t *hwire_table_get_ci(const hwire_table_t *table,
                                          const char *key, size_t keylen,
                                          hwire_table_iter_t *iter);

/**
 * @brief Return the next pair with the same exact key.
 * @param iter Non-NULL cursor from get, get_ci, iterate or next, or a
 *             zero-initialized cursor.
 * @return Next exact duplicate in push order, or NULL for an empty cursor, at
 * the end, or when exact indexing is disabled. Updates iter on success;
 * otherwise unchanged.
 *
 * Uses the local duplicate index; crossing segments reuses a cached hash or
 * computes it once if absent or the comparison changed. Comparison is selected
 * by this function regardless of how iter was obtained. Reset invalidates the
 * cursor.
 */
const hwire_kv_pair_t *hwire_table_next(hwire_table_iter_t *iter);

/**
 * @brief Return the next pair with the same ASCII-CI key.
 * @param iter Non-NULL current cursor, or a zero-initialized cursor.
 * @return Next CI duplicate in push order, or NULL for an empty cursor, at the
 * end, or when CI indexing is disabled. Updates iter on success; otherwise
 * unchanged.
 *
 * Uses the local duplicate index and a cached hash across segments. Only pairs
 * after the current position are considered; earlier CI matches are not
 * revisited.
 */
const hwire_kv_pair_t *hwire_table_next_ci(hwire_table_iter_t *iter);

/**
 * @brief Hash a key once for repeated exact counts.
 * @param key Non-NULL hash key of the tables to search.
 * @param name Key bytes to search for. A nonempty name needs a pointer.
 * @param len Number of name bytes; embedded NUL bytes are significant.
 * @param query Non-NULL destination.
 * @return HWIRE_TABLE_OK or HWIRE_TABLE_EINVAL for invalid arguments, which
 *         leave the query unchanged.
 *
 * Copies the hash key and borrows the name, whose bytes must stay valid and
 * unchanged while the query is used. Counting does not modify a query, so
 * threads may share it.
 */
hwire_table_code_t hwire_table_prepare(const hwire_table_key_t *key,
                                       const char *name, size_t len,
                                       hwire_table_query_t *query);

/**
 * @brief Hash a key once for repeated ASCII-CI counts.
 *
 * Arguments and result are those of hwire_table_prepare. The name may use any
 * letter case.
 */
hwire_table_code_t hwire_table_prepare_ci(const hwire_table_key_t *key,
                                          const char *name, size_t len,
                                          hwire_table_query_t *query);

/**
 * @brief Count the pairs whose key matches a prepared one exactly.
 * @param table Non-NULL initialized table.
 * @param query Non-NULL prepared query.
 * @param first Optional destination for the first matching pair.
 * @param iter Optional destination for the position of that pair.
 * @return Number of matching pairs in all segments; zero if absent or exact
 *         indexing was disabled during initialization, which leaves first and
 *         iter unchanged.
 *
 * One call tells whether a key is absent, unique or repeated. The first pair
 * and position are those of hwire_table_get, so hwire_table_next continues
 * from iter. This function selects the comparison: a query prepared for
 * another hash key or by hwire_table_prepare_ci gives the same result, but its
 * name is hashed again for every search.
 */
size_t hwire_table_count(const hwire_table_t *table,
                         const hwire_table_query_t *query,
                         const hwire_kv_pair_t **first,
                         hwire_table_iter_t *iter);

/**
 * @brief Count the pairs whose key matches a prepared one ignoring ASCII case.
 *
 * Arguments and result are those of hwire_table_count, with the first pair and
 * position of hwire_table_get_ci. The prepared hash is used if the query comes
 * from hwire_table_prepare_ci with the hash key of the table.
 */
size_t hwire_table_count_ci(const hwire_table_t *table,
                            const hwire_table_query_t *query,
                            const hwire_kv_pair_t **first,
                            hwire_table_iter_t *iter);

/**
 * @brief Visit every pair in push order, independently of key equality.
 * @param table Initialized chain root containing the cursor's current pair.
 * @param iter Non-NULL position; initialize with {0} before the first call.
 * @return Next pair and updates iter, or NULL at the end without changing it.
 *
 * Appends become visible on later calls. Link, unlink or reset invalidates the
 * cursor position. The same cursor may be used for next/next_ci; iterate then
 * continues after its current pair.
 */
const hwire_kv_pair_t *hwire_table_iterate(const hwire_table_t *table,
                                           hwire_table_iter_t *iter);

#ifdef __cplusplus
}
#endif
#endif
