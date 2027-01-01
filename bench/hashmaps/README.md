# Benchmarking Hashmaps

Compare hashmap storage for HTTP header and query key/value slices.
Case-sensitive and ASCII
case-insensitive maps are measured separately. HTTP parsing is excluded.


## Workloads

| Scenario | Keys | Initial reserve | Storage acquisition |
|---|---:|---:|---|
| Reserved | 32 / 64 / 128 / 512 / 1024 / 8192 | Same as key count | Before insert/lookup timing; included in build |
| Growth, allocated | 256 / 512 / 1024 / 8192 | 32 | Standard library allocation |
| Removal | 25 / 51 / 102 | 32 / 64 / 128 | Before removal timing |

A request has few headers, and `hwire_table` is made for such small sets: one
segment holds at most 32768 pairs, and its slots store only pair numbers.
512 and more keys show the cost of this design, not an expected use. Their
containers, keys and queries leave the L1 data cache, and with 8192 keys also
a 512 KiB L2 cache.

Growth starts with room for 32 keys. `hwire_table` links another segment and
moves no pair; its searches visit the segments in turn. The other maps move and
rehash their pairs into larger storage.

Removal fills 80% of the reserve, removes a random half of the keys and inserts
as many other keys:

| Reserve | Filled | Removed and inserted |
|---:|---:|---:|
| 32 | 25 | 12 |
| 64 | 51 | 25 |
| 128 | 102 | 51 |

The driver selects keys from the pre-generated
[header corpus](../data/headers/headers_512.h). It removes ASCII-CI duplicates,
then shuffles with seed 42 and takes prefixes without replacement. Synthetic
names, `X-` and 6–22 random letters, follow the 496 distinct corpus names. Every
map, mode and sample uses the same sets. Key/value slices borrow immutable corpus
storage. Hit queries use separate buffers; CI queries swap ASCII casing.
Miss keys use the corpus's first-byte replacement. This controls key sizes
without claiming to reproduce the frequency of headers in browser traffic.
Searches visit 512 and more keys in random order; the order of insertion would
favor maps that store the pairs in this order.

Adapter code contains storage operations only, with no
timers, samples or result validation.


## Metrics

| Metric | Meaning |
|---|---|
| Mean ± SD | Mean operation time ± sample standard deviation; each sample is an average over repeated operations |
| Relative | Time tables: mean / fastest mean. Memory tables: live bytes / smallest live bytes. 1.00× is the baseline; 1.20× means 20% more time or memory |
| RCIW | Full confidence interval width / mean; describes uncertainty in the estimated mean |
| Build, ns/table | Initial context/storage acquisition and initialization, then all insertions |
| Insert, ns/key | All insertions; initial setup excluded, growth included |
| Hit / miss, ns/lookup | Searches in the fully populated container |
| Remove, ns/key | Removals by key from the filled container |
| Insert after removal, ns/key | Insertions of other keys after the removals |
| Hit / miss after removal, ns/lookup | Searches after the removals and insertions, next to the same searches in a container filled with the same pairs without a removal |
| Memory (bytes) / Bytes/key | Final live container/storage bytes / stored unique keys |
| Slot load factor | Stored unique keys / allocated hash slots, returned by each adapter; distinct from entry-capacity usage and the configured maximum |
| Extensions | Additional capacity transitions after the initial 32-key reservation |

Cleanup runs after timing. Build includes initial allocation, initialization
and all insertions. Insert excludes initial setup and includes allocations
triggered by expansion. Lookup setup and input preparation are outside timing.

Memory excludes borrowed key/value contents and system allocator metadata.


### Sampling

Sampling starts with 20 samples and checks every 10 up to 100. Target RCIW
is 2% (full interval width / mean), using Student-t intervals with Bonferroni
correction over nine stopping points. Iterations are calibrated to about
1 ms measured work per sample, up to one million key operations. Progress and
achieved precision appear on stderr; unmet targets are marked in the report.
The mean cost of an empty timer pair is calibrated before measurement and
subtracted from each measured interval. Build/insert time a complete population; hit/miss time repeated complete
traversals, amortizing timer calls. Removal times all removals or insertions of
one container at once. No fixed lookup-count scenario is added.


## Adding a Benchmark Target

Add `<name>/hashmap.c` or `<name>/hashmap.cpp`, using a directory name that
matches `[A-Za-z][A-Za-z0-9_]*`. Registration and `maplist.c`
are generated from those directories. Export every function below, using
`extern "C"` for C++ implementations.

### Dependency setup and build configuration

Each adapter owns its dependency retrieval and build settings. Neither the
registration script nor the Makefile needs library-specific download rules.

- Optional `<name>/setup.sh check|install` checks system dependencies or installs
  them when `INSTALL_DEPS=1`. Return nonzero on failure; `fetch.sh` runs only
  after setup succeeds. Both scripts run from the suite directory.
- Optional `<name>/fetch.sh` downloads a fixed upstream revision. `make setup`
  calls it with `sh` from the hashmap suite directory; use the script's directory
  to locate adapter files. Return zero on success, including when the requested
  revision is already present; return nonzero on failure.
- Optional `<name>/config.mk` declares the settings below. Paths are relative to
  `bench/hashmaps/`. Each variable uses the adapter directory name as its prefix.
- The adapter chooses its download directory and excludes it in its own
  `.gitignore`. The included adapters use `deps/`; other names are supported.
- `make` and `make build` run setup before compilation. `_`-prefixed adapters
  contribute no fetch scripts, configuration or sources.

```make
# example/config.mk
example_CPPFLAGS := -Iexample/vendor/include
example_SOURCES := example/vendor/src/map.cpp
example_CFLAGS :=
example_CXXFLAGS :=
example_LDLIBS :=
```

| Variable | Meaning |
|---|---|
| `<name>_CPPFLAGS` | Additional preprocessor/include flags for this adapter and its dependency sources |
| `<name>_SOURCES` | Additional C/C++ translation units; `hashmap.c` or `hashmap.cpp` is registered automatically |
| `<name>_CFLAGS` | Additional flags for this adapter's C translation units |
| `<name>_CXXFLAGS` | Additional flags for this adapter's C++ translation units |
| `<name>_LDLIBS` | Additional linker flags/libraries for the timing binary |
| `<name>_ENV` | Space-separated `NAME=value` assignments (shell quoting supported) for this adapter’s setup, fetch, build and execution |

All settings are optional. Dependency source paths must remain under the
adapter directory so that its compilation flags apply. Header files within
registered adapter directories are tracked as build dependencies.

### Adapter contract

- Use the library's standard allocator and `hashmap_hash.h` for the common
  hash. Initialize hash keys with seed 42 in constructors.
- Copy the `hwire_kv_pair_t` descriptor into the map. Its key/value bytes are
  borrowed from immutable input that remains alive until context destruction.
- Case-sensitive contexts compare keys by length and exact bytes. CI contexts
  hash and compare under ASCII case folding; preserve all non-ASCII bytes.
  Use `hashmap_key.h` for the common wordwise CI comparison.
- The driver supplies valid arguments, sufficient input lifetimes and unique
  keys under the selected comparison mode. Add storage operations without
  input-validation loops, timers, sampling logic or result checks.
- Each constructor creates a fresh, empty context. Reserved constructors
  provide room for the full dataset; growth constructors initially reserve
  32 keys and expand during pushes. Use the same implementation for both
  modes, with only the hash/equality rules and required index storage changing.

The driver uses the functions as follows:

| Measurement | Before timing | Timed calls | After timing |
|---|---|---|---|
| Build | Input preparation | Constructor, then one push per key | Free context |
| Insert | Constructor | One push per key, including triggered growth | Free context |
| Hit / Miss | Constructor and population | Repeated get or get_ci | Free context |
| Remove | Constructor and population to 80% | One remove or remove_ci per removed key | Free context |
| Insert after removal | The same and all removals | One push per new key | Free context |
| Hit / Miss after removal | The same and all insertions | Repeated get or get_ci | Free context |
| Memory / load / extensions | Constructor and population | No timed interval | Read metadata, then free context |

Construction and population also run during untimed metadata preparation and
lookup setup. Timed calibration runs determine iteration counts and are excluded
from the reported sample statistics. Each measurement context is released before
the next population; adapters must not reuse a previously populated map.

### Functions

```c
/**
 * Return a stable display name for CSV rows and progress output.
 * Called outside timed intervals; the returned string must remain valid for
 * the entire benchmark run. Include the configuration when names would
 * otherwise be ambiguous, for example "Map (configuration)". Use a name without
 * commas or line breaks because it is written as a CSV field.
 *
 * @return A borrowed, non-NULL, NUL-terminated display name.
 */
const char *name_hashmap_name(void);

/**
 * Create an empty case-sensitive map with room for the reserved dataset.
 * Allocate the context and reserve storage using the library's native API.
 * Subsequent pushes of capacity unique keys must not trigger growth.
 * Called inside Build timing; outside Insert and Hit/Miss timing, and during
 * untimed metadata preparation. Return only after initialization is complete.
 *
 * @param capacity Number of unique keys to store: currently 32, 64 or 128.
 * @return An owned context released by name_hashmap_free, or NULL on failure.
 */
void *name_hashmap_new_exact(size_t capacity);

/**
 * Create an empty ASCII case-insensitive map for the reserved dataset.
 * Reserve room for capacity unique keys and configure consistent CI hashing
 * and equality. Select only the CI index when the implementation allows it.
 * Called at the same points and with the same timing as new_exact.
 *
 * @param capacity Number of unique keys to store: currently 32, 64 or 128.
 * @return An owned context released by name_hashmap_free, or NULL on failure.
 */
void *name_hashmap_new_ci(size_t capacity);

/**
 * Create an empty case-sensitive map for the allocated-growth workload.
 * Reserve 32 keys initially; final_capacity is the final dataset size, not
 * the initial reservation. Pushes use the implementation's growth mechanism.
 * Do not reserve the full
 * dataset or preallocate expansion blocks in this constructor.
 * Initial allocation/initialization is inside Build timing and outside Insert
 * and Hit/Miss timing. Allocation and initialization triggered by pushes are
 * inside both Build and Insert timing.
 *
 * @param final_capacity Final number of unique keys.
 * @return An owned context released by name_hashmap_free, or NULL on failure.
 */
void *name_hashmap_new_growth_exact(size_t final_capacity);

/**
 * Create an empty ASCII case-insensitive map for allocated growth.
 * Use the same initial reservation and growth policy as new_growth_exact,
 * with CI hashing/equality and only the required CI index storage.
 * Called at the same points and with the same timing as new_growth_exact.
 *
 * @param final_capacity Final number of unique keys.
 * @return An owned context released by name_hashmap_free, or NULL on failure.
 */
void *name_hashmap_new_growth_ci(size_t final_capacity);

/**
 * Destroy the map and release all allocations owned by its context.
 * For linked tables, release every segment as well as the initial context.
 * Called after every population/lookup measurement and metadata preparation,
 * always outside timing. Do not release borrowed key/value bytes.
 *
 * @param context Context returned by a successful constructor.
 */
void name_hashmap_free(void *context);

/**
 * Store one key/value descriptor using the context's configured mode.
 * Copy the descriptor; retain references to the caller's key/value bytes.
 * Use the native insertion API and acquire/initialize additional storage when
 * growth requires it. Called once per selected key inside Build and Insert
 * timing, and outside timing when preparing metadata or Hit/Miss contexts.
 * Input keys are unique under the selected mode; no duplicate-retention
 * mechanism is required by this workload.
 *
 * @param context Initialized map receiving the insertion.
 * @param pair Borrowed descriptor; its slice bytes outlive the context.
 * @return Nonzero on successful insertion; zero on failure.
 */
int name_hashmap_push(void *context, const hwire_kv_pair_t *pair);

/**
 * Remove a key by its length and exact bytes from a case-sensitive context.
 * Use the native removal API. Called once per removed key inside Remove timing,
 * and outside timing when preparing the measurements after removal. Later
 * pushes may reuse the space; the map never holds more keys than reserved.
 *
 * @param context Map created by a reserved case-sensitive constructor.
 * @param key Borrowed key bytes; NUL termination is not required.
 * @param len Key length in bytes, excluding any terminating NUL.
 * @return Nonzero if a pair was removed; zero if the key is absent.
 */
int name_hashmap_remove(void *context, const char *key, size_t len);

/**
 * Remove a key using ASCII case-insensitive hashing and equality.
 * Called like name_hashmap_remove, for a CI context. Keys may differ in ASCII
 * casing from stored keys.
 *
 * @param context Map created by a reserved CI constructor.
 * @param key Borrowed key bytes; NUL termination is not required.
 * @param len Key length in bytes, excluding any terminating NUL.
 * @return Nonzero if a pair was removed; zero if the key is absent.
 */
int name_hashmap_remove_ci(void *context, const char *key, size_t len);

/**
 * Find a key by its length and exact bytes in a case-sensitive context.
 * Called repeatedly inside both Hit and Miss timing after population.
 * Hash the supplied slice and use the map's native lookup. Return the stored
 * descriptor directly, without allocating, copying or modifying the map.
 *
 * @param context Fully populated map created by an exact constructor.
 * @param key Borrowed query bytes; NUL termination is not required.
 * @param len Query length in bytes, excluding any terminating NUL.
 * @return Borrowed stored descriptor, or NULL if the key is absent.
 */
const hwire_kv_pair_t *name_hashmap_get(const void *context,
                                     const char *key, size_t len);

/**
 * Find a key using ASCII case-insensitive hashing and equality.
 * Called repeatedly inside both Hit and Miss timing for a CI context.
 * Queries may differ in ASCII casing from stored keys. Use the native lookup
 * with CI hashing/equality; do not allocate a normalized key or result copy.
 *
 * @param context Fully populated map created by a CI constructor.
 * @param key Borrowed query bytes; NUL termination is not required.
 * @param len Query length in bytes, excluding any terminating NUL.
 * @return Borrowed stored descriptor, or NULL if the key is absent.
 */
const hwire_kv_pair_t *name_hashmap_get_ci(const void *context,
                                        const char *key, size_t len);

/**
 * Report final live memory owned by the populated map.
 * Called only during untimed metadata preparation. Include the context,
 * bucket/control arrays, stored descriptors and every retained table segment.
 * Use native size metadata or the implementation's actual allocation layout.
 * Exclude borrowed key/value bytes, system allocator metadata and buffers
 * already released by resizing. Do not return cumulative allocated bytes.
 *
 * @param context Fully populated map.
 * @return Final live memory in bytes.
 */
size_t name_hashmap_bytes(const void *context);

/**
 * Report actual occupied hash slots divided by allocated hash slots.
 * Called only during untimed metadata preparation. Use the native container's
 * occupancy and slot capacity, not its configured maximum load factor or the
 * requested key capacity. For linked tables, divide total occupied slots by
 * total allocated slots; do not average per-table load factors.
 *
 * @param context Fully populated map with unique keys.
 * @return Actual slot occupancy as a ratio from 0.0 to 1.0.
 */
double name_hashmap_loadfactor(const void *context);

/**
 * Report capacity extensions after the initial reservation.
 * Called only during untimed metadata preparation. Count native capacity
 * transitions or appended storage segments. Doubling implementations may derive
 * the count from initial and final slot capacities. Initial reservation is
 * excluded; an extension can involve multiple allocation calls.
 *
 * @param context Fully populated map.
 * @return Zero for Reserved Capacity, otherwise the number of extensions.
 */
size_t name_hashmap_growths(const void *context);
```

### Additional configurations

An adapter may also export `name_hashmap_new_exact_<config>`,
`name_hashmap_new_ci_<config>`, their `new_growth_` counterparts and
`name_hashmap_name_<config>`. The generator discovers these constructor
suffixes and registers additional configurations sharing the base adapter's
lookup, insertion, removal and cleanup functions. Configuration suffixes and display
names are supplied by adapters; registration embeds no implementation names.

# Benchmark

<!-- benchmark-environment -->
## Environment

```text
date                 : 2027-01-01T12:35:51+09:00
uname                : Linux 6.8.0-155-generic x86_64
os                   : Ubuntu 24.04.3 LTS
cpu                  : AMD Ryzen 7 PRO 4750GE with Radeon Graphics
clock                : 3.09 GHz
cores                : 2
memory               : 1894 MiB
cache l1-Data        : 64K
cache l1-Instruction : 64K
cache l2-Unified     : 512K
cache l3-Unified     : 16384K
virtualization       : kvm
```
<!-- /benchmark-environment -->

## Requirements

- GNU Make: Build and run the suite.
- Python 3.10+: Register adapters, generate inputs and render reports.
- C11 compiler and linker: Compile the driver and C adapters.
- C++17 compiler and `ar`: Build C++ adapters and static archives.
- `curl`, `tar` and network access: Fetch pinned dependencies during initial setup.

Dependencies are fetched before timing. Repeated setup reuses downloaded
revisions; each target owns its `fetch.sh` and `config.mk`.


## Commands

| Command | Action |
|---|---|
| `make` / `make run` | Build and measure all scenarios |
| `make setup` | Fetch the pinned dependencies of registered adapters |
| `make build` | Fetch dependencies and build the timing binaries |
| `make growth` | Measure only the expansion scenario |
| `make report` | Render saved CSVs as Markdown tables |
| `python3 scripts/report_hashmaps.py --write-readme` | Replace the Benchmark section with saved results |
| `make adapters` | Build adapter static libraries |
| `make check` | Build and check only the statistical helper |
| `make list` | List registered maps |
| `make clean` | Remove build artifacts, retain results |

Results are saved locally in `results/storage/<map>-<variant>.csv` and excluded
from version control. The generated tables are published in this README.
`--quick` runs a short development measurement, not publication sampling.
`--map ID` selects one registered adapter. `--metadata` outputs actual load factors
without timing or replacing saved results. Directory prefixes `_` disable
adapters and their configurations, including dependencies, without changing
the driver.


### Dependencies and failures

The Makefile includes `../shared/runner.mk`, which invokes the shared
`../shared/scripts/run.py`. Each adapter owns its optional `setup.sh`, `fetch.sh`
and `config.mk`. The runner calls `setup.sh check` first, then runs `fetch.sh`
only after setup succeeds.
Use `make run INSTALL_DEPS=1` to permit installation through the adapter's
`setup.sh install`; ordinary local runs only check dependencies. CI enables
installation. Adapter setup may use the [shared dependency helpers](../shared/README.md); dependency
names and toolchain requirements remain in the adapter directory.

Adapters and supported build variants are built and measured independently.
A setup, source-fetch, build or measurement failure is recorded and other targets
continue. The report compares only successful measurements and ends with a
Failed Benchmark Targets table containing short errors. Full logs and
`status.json` are retained in the result directory and uploaded by Actions.
After generating the report, the command exits nonzero if any target failed.

Each `make run` replaces the suite's generated measurements, status and logs.
Failed or partially completed measurements and older results are excluded.
`make build` and `make setup` also continue across adapters; their statuses and
logs are kept under `bin/status/`, without replacing saved measurements.

### Configuration

Native x86 builds use `-march=native`. `make VARIANTS=siphash` selects
the fallback hash build. Hashing and comparison details
for the supplied adapters are documented under Benchmark.

Release builds use `-O2 -DNDEBUG`. The platform file records the compiler,
flags and hash backend. Published measurements use the x86 reference system.


## Benchmark Targets

Compiler and flag entries below record the published measurements.

Compare fixed-capacity linked tables with three expandable maps, using C/C++
adapters for borrowed HTTP header and query key/value slices. Each target is
measured with case-sensitive and ASCII case-insensitive keys.

All targets use the same seeded hash backend: native AES, or SipHash-1-3 with
`make VARIANTS=siphash`. ASCII-CI comparisons fold and compare eight bytes at a
time, with bytewise handling of the remainder. Adapters report load from native
containers. Equal extension counts do not imply equal allocation counts, resize
points, memory use or rehash work.

### hwire_table

Caller-supplied pair/index arrays support fixed capacities and linked expansion,
while retaining insertion order and duplicate values.

<details>
<summary>Adapter and build details</summary>

- Adapter: [hashmap.c](hwire/hashmap.c)
- Library: Current sources in `../../src/`
- Compiler: <!-- compiler:compiler -->`cc (Ubuntu 13.3.0-6ubuntu2~24.04.2) 13.3.0`<!-- /compiler -->
- CFLAGS: <!-- flags:cflags -->`-O2 -DNDEBUG -std=c11`<!-- /flags -->
  - `native`: `-march=native` on x86-64; `-mcpu=native` on ARM.
  - `siphash`: Native flags plus `-DHWIRE_NO_AES`; selects SipHash-1-3 for the shared hash backend.
- Build: `C`; native CPU target; AES hash; 2N / 4N / 8N slot configurations

Only index slot capacity differs between configurations. Every pair array is
filled completely; slot loads are 50%, 25% and 12.5% respectively. Growth uses
32+32+64+… entries: the initial segment, then extensions that double the total. Linked tables
report aggregate slot load. Each KV is stored once in the pair array, and the
hash may be inlined.

The first removal stores the insertion order of the whole pair array. Remove
includes this work. About half of the insertions after the removals use entries
of removed pairs.

</details>


### CC

An expandable map with custom hashing/comparison for borrowed string keys.

<details>
<summary>Adapter and build details</summary>

- Adapter: [hashmap.cpp](cc/hashmap.cpp)
- Library: CC v1.4.3, revision pinned in [fetch.sh](cc/fetch.sh)
- Compiler: <!-- compiler:cxx -->`g++`<!-- /compiler -->
- CFLAGS: <!-- flags:cxxflags -->`-O2 -DNDEBUG -std=c++17`<!-- /flags --> (CXXFLAGS)
  - `native`: `-march=native` on x86-64; `-mcpu=native` on ARM.
  - `siphash`: Native flags plus `-DHWIRE_NO_AES`; selects SipHash-1-3 for the shared hash backend.
- Build: `C++17` adapter; native CPU target; shared AES hash

Reserve 32 keys for growth, then use native automatic expansion. The map stores
a key descriptor and copied KV value. Custom CI comparison retains CC's ordering
when keys differ. Hashing calls the shared bridge.

</details>


### absl::flat_hash_map

An expandable C++ flat hash map with custom hashing and key equality.

<details>
<summary>Adapter and build details</summary>

- Adapter: [hashmap.cpp](abseil/hashmap.cpp)
- Library: Abseil 20260817.0, revision pinned in [fetch.sh](abseil/fetch.sh)
- Compiler: <!-- compiler:cxx -->`g++`<!-- /compiler -->
- CFLAGS: <!-- flags:cxxflags -->`-O2 -DNDEBUG -std=c++17`<!-- /flags --> (CXXFLAGS)
  - `native`: `-march=native` on x86-64; `-mcpu=native` on ARM.
  - `siphash`: Native flags plus `-DHWIRE_NO_AES`; selects SipHash-1-3 for the shared hash backend.
- Build: `C++17`; native CPU target; shared AES hash

Reserve 32 keys for growth, then use native automatic expansion. The map stores
the copied KV value with its key. Hashing calls the shared bridge.

</details>


### khashl

An expandable C hash map with custom hashing and equality for borrowed keys.

<details>
<summary>Adapter and build details</summary>

- Adapter: [hashmap.c](khashl/hashmap.c)
- Library: Revision pinned in [UPSTREAM.md](khashl/UPSTREAM.md) and [fetch.sh](khashl/fetch.sh)
- Compiler: <!-- compiler:compiler -->`cc (Ubuntu 13.3.0-6ubuntu2~24.04.2) 13.3.0`<!-- /compiler -->
- CFLAGS: <!-- flags:cflags -->`-O2 -DNDEBUG -std=c11`<!-- /flags -->
  - `native`: `-march=native` on x86-64; `-mcpu=native` on ARM.
  - `siphash`: Native flags plus `-DHWIRE_NO_AES`; selects SipHash-1-3 for the shared hash backend.
- Build: `C`; native CPU target; shared AES hash (low 32 bits)

Reserve 32 keys for growth, then use native automatic expansion. The map stores
a key descriptor and copied KV value. Its native hash interface consumes the
low 32 bits of the shared hash bridge result. Native representation costs are
included in memory measurements for every target.

</details>


## Sampling and precision

| Setting / result | Value |
|---|---|
| Target RCIW | 2% (full confidence interval width / mean) |
| Sample count | 20–100, checked every 10 samples |
| Iterations | Calibrated to approximately 1 ms per sample, capped at one million key operations |
| Allocated Growth extensions | 3, 4, 5 and 8 for 256, 512, 1024 and 8192 keys, the same for every implementation |
| Results meeting Target RCIW | 635 / 696 |
| Results reaching the sample limit above target | 61, marked `unmet` in the tables |
| Execution files | Raw CSVs and platform metadata retained locally, outside version control |

- **Selected run:** the tables show one of five complete runs on an otherwise
  idle host, the one closest to the medians of all five. Its results are within
  8% of them. A sixth run was discarded because the host was not idle.
- **Largest unmet intervals:** khashl, case-sensitive Removal, capacity 128,
  Miss After Removal has RCIW 6.65%; hwire 2N, case-sensitive Reserved Capacity,
  512-key Insert has RCIW 6.27%. Their speed and crossover comparisons have
  wider uncertainty.
- **Function placement:** the address at which the linker places a function
  changes its speed, for every implementation and also in applications. Linking
  the same objects in 16 random function orders, with at most 256 keys, changed
  the results by 6–13% in the median case and by up to 49%. The tables use one
  ordinary build, so small differences are not a ranking.
- **Short intervals:** one container is removed from or refilled at a time.
  Against 64 containers in one interval, this reported up to 3.6 ns/key less,
  depending on the implementation.


## Case-Sensitive Reserved Capacity

Exact byte comparisons. Store unique keys with storage reserved for the entire dataset. Build includes initial allocation, initialization and all insertions; no capacity expansion occurs.

Cleanup runs outside all timed intervals.


### Key Count Overview

Mean times from the sections below.

**Insert (ns/key)**


| Map                 | 32 keys | 64 keys | 128 keys | 512 keys | 1024 keys | 8192 keys |
| ------------------- | ------- | ------- | -------- | -------- | --------- | --------- |
| absl::flat_hash_map | 17.21   | 17.97   | 18.45    | 20.51    | 20.59     | 22.06     |
| CC                  | 12.21   | 12.71   | 12.37    | 13.34    | 14.23     | 21.55     |
| hwire_table (2N)    | 9.29    | 8.81    | 8.97     | 11.00    | 11.43     | 16.69     |
| hwire_table (4N)    | 8.75    | 8.91    | 8.88     | 9.97     | 10.91     | 13.45     |
| hwire_table (8N)    | 8.88    | 8.88    | 8.83     | 10.07    | 10.71     | 12.55     |
| khashl              | 8.90    | 9.24    | 9.46     | 10.48    | 11.11     | 17.45     |

**Hit (ns/lookup)**


| Map                 | 32 keys | 64 keys | 128 keys | 512 keys | 1024 keys | 8192 keys |
| ------------------- | ------- | ------- | -------- | -------- | --------- | --------- |
| absl::flat_hash_map | 12.58   | 13.40   | 14.47    | 15.80    | 16.14     | 24.17     |
| CC                  | 9.99    | 10.95   | 11.99    | 13.72    | 14.81     | 24.84     |
| hwire_table (2N)    | 8.82    | 8.73    | 9.29     | 11.11    | 12.82     | 25.99     |
| hwire_table (4N)    | 8.59    | 8.48    | 9.15     | 11.12    | 12.24     | 22.28     |
| hwire_table (8N)    | 8.44    | 8.45    | 9.47     | 11.23    | 12.07     | 21.86     |
| khashl              | 10.37   | 10.74   | 12.49    | 14.18    | 16.34     | 29.60     |

**Miss (ns/lookup)**


| Map                 | 32 keys | 64 keys | 128 keys | 512 keys | 1024 keys | 8192 keys |
| ------------------- | ------- | ------- | -------- | -------- | --------- | --------- |
| absl::flat_hash_map | 7.73    | 8.17    | 8.17     | 9.59     | 10.50     | 13.65     |
| CC                  | 7.24    | 7.24    | 6.96     | 8.56     | 10.33     | 17.12     |
| hwire_table (2N)    | 6.75    | 6.49    | 6.41     | 7.47     | 8.64      | 24.01     |
| hwire_table (4N)    | 5.45    | 5.58    | 5.41     | 6.26     | 7.01      | 14.54     |
| hwire_table (8N)    | 5.26    | 5.20    | 5.22     | 6.12     | 6.71      | 11.42     |
| khashl              | 8.17    | 8.12    | 9.09     | 9.59     | 12.17     | 25.81     |


### Memory

Final live container/storage bytes; borrowed key/value contents and allocator metadata are excluded.

**32 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor |
| ------------------- | -------------- | -------- | --------- | ---------------- |
| hwire_table (2N)    | 1488           | 1.00×    | 46.50     | 50.00%           |
| hwire_table (4N)    | 1616           | 1.09×    | 50.50     | 25.00%           |
| hwire_table (8N)    | 1872           | 1.26×    | 58.50     | 12.50%           |
| absl::flat_hash_map | 2896           | 1.95×    | 90.50     | 50.79%           |
| khashl              | 3640           | 2.45×    | 113.75    | 50.00%           |
| CC                  | 3776           | 2.54×    | 118.00    | 50.00%           |

**64 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor |
| ------------------- | -------------- | -------- | --------- | ---------------- |
| hwire_table (2N)    | 2896           | 1.00×    | 45.25     | 50.00%           |
| hwire_table (4N)    | 3152           | 1.09×    | 49.25     | 25.00%           |
| hwire_table (8N)    | 3664           | 1.27×    | 57.25     | 12.50%           |
| absl::flat_hash_map | 6032           | 2.08×    | 94.25     | 50.39%           |
| khashl              | 7232           | 2.50×    | 113.00    | 50.00%           |
| CC                  | 7488           | 2.59×    | 117.00    | 50.00%           |

**128 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor |
| ------------------- | -------------- | -------- | --------- | ---------------- |
| hwire_table (2N)    | 5712           | 1.00×    | 44.62     | 50.00%           |
| hwire_table (4N)    | 6224           | 1.09×    | 48.62     | 25.00%           |
| hwire_table (8N)    | 7248           | 1.27×    | 56.62     | 12.50%           |
| absl::flat_hash_map | 12312          | 2.16×    | 96.19     | 50.20%           |
| khashl              | 14416          | 2.52×    | 112.62    | 50.00%           |
| CC                  | 14912          | 2.61×    | 116.50    | 50.00%           |

**512 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor |
| ------------------- | -------------- | -------- | --------- | ---------------- |
| hwire_table (2N)    | 22608          | 1.00×    | 44.16     | 50.00%           |
| hwire_table (4N)    | 24656          | 1.09×    | 48.16     | 25.00%           |
| hwire_table (8N)    | 28752          | 1.27×    | 56.16     | 12.50%           |
| absl::flat_hash_map | 49944          | 2.21×    | 97.55     | 50.05%           |
| khashl              | 57520          | 2.54×    | 112.34    | 50.00%           |
| CC                  | 59456          | 2.63×    | 116.12    | 50.00%           |

**1024 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor |
| ------------------- | -------------- | -------- | --------- | ---------------- |
| hwire_table (2N)    | 45136          | 1.00×    | 44.08     | 50.00%           |
| hwire_table (4N)    | 49232          | 1.09×    | 48.08     | 25.00%           |
| hwire_table (8N)    | 57424          | 1.27×    | 56.08     | 12.50%           |
| absl::flat_hash_map | 100120         | 2.22×    | 97.77     | 50.02%           |
| khashl              | 114992         | 2.55×    | 112.30    | 50.00%           |
| CC                  | 118848         | 2.63×    | 116.06    | 50.00%           |

**8192 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor |
| ------------------- | -------------- | -------- | --------- | ---------------- |
| hwire_table (2N)    | 360528         | 1.00×    | 44.01     | 50.00%           |
| hwire_table (4N)    | 393296         | 1.09×    | 48.01     | 25.00%           |
| hwire_table (8N)    | 458832         | 1.27×    | 56.01     | 12.50%           |
| absl::flat_hash_map | 802584         | 2.23×    | 97.97     | 50.00%           |
| khashl              | 919600         | 2.55×    | 112.26    | 50.00%           |
| CC                  | 950336         | 2.64×    | 116.01    | 50.00%           |


### Build

Initial acquisition and initialization plus all insertions; any expansion is included.

**32 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | -------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 303.17 ±2.75         | 1.00×    | 3.30   | 20      | 1.27% |
| hwire_table (4N)    | 303.27 ±1.95         | 1.00×    | 3.30   | 20      | 0.90% |
| hwire_table (2N)    | 306.02 ±2.79         | 1.01×    | 3.27   | 20      | 1.28% |
| khashl              | 345.82 ±3.63         | 1.14×    | 2.89   | 20      | 1.47% |
| CC                  | 416.45 ±4.83         | 1.37×    | 2.40   | 20      | 1.62% |
| absl::flat_hash_map | 591.90 ±7.19         | 1.95×    | 1.69   | 20      | 1.70% |

**64 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | -------------------- | -------- | ------ | ------- | ------------- |
| hwire_table (2N)    | 586.78 ±3.52         | 1.00×    | 1.70   | 20      | 0.84%         |
| hwire_table (4N)    | 596.97 ±13.45        | 1.02×    | 1.68   | 50      | 1.85%         |
| hwire_table (8N)    | 597.70 ±4.76         | 1.02×    | 1.67   | 20      | 1.11%         |
| khashl              | 662.73 ±40.82        | 1.13×    | 1.51   | 100     | 3.49% (unmet) |
| CC                  | 838.89 ±7.11         | 1.43×    | 1.19   | 20      | 1.19%         |
| absl::flat_hash_map | 1202.42 ±21.01       | 2.05×    | 0.83   | 30      | 1.91%         |

**128 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | -------------------- | -------- | ------ | ------- | ------------- |
| hwire_table (4N)    | 1168.84 ±20.23       | 1.00×    | 0.86   | 30      | 1.89%         |
| hwire_table (8N)    | 1181.20 ±27.67       | 1.01×    | 0.85   | 60      | 1.74%         |
| hwire_table (2N)    | 1223.86 ±125.45      | 1.05×    | 0.82   | 100     | 5.81% (unmet) |
| khashl              | 1279.90 ±29.11       | 1.10×    | 0.78   | 60      | 1.69%         |
| CC                  | 1611.71 ±7.63        | 1.38×    | 0.62   | 20      | 0.66%         |
| absl::flat_hash_map | 2406.34 ±19.67       | 2.06×    | 0.42   | 20      | 1.14%         |

**512 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | -------------------- | -------- | ------ | ------- | ----- |
| hwire_table (4N)    | 5163.58 ±28.62       | 1.00×    | 0.19   | 20      | 0.78% |
| hwire_table (8N)    | 5282.38 ±30.27       | 1.02×    | 0.19   | 20      | 0.80% |
| hwire_table (2N)    | 5330.43 ±24.65       | 1.03×    | 0.19   | 20      | 0.65% |
| khashl              | 5418.91 ±92.92       | 1.05×    | 0.18   | 40      | 1.59% |
| CC                  | 6911.55 ±36.05       | 1.34×    | 0.14   | 20      | 0.73% |
| absl::flat_hash_map | 10556.54 ±152.82     | 2.04×    | 0.09   | 30      | 1.58% |

**1024 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | -------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 11155.84 ±41.29      | 1.00×    | 0.09   | 20      | 0.52% |
| hwire_table (4N)    | 11263.47 ±48.83      | 1.01×    | 0.09   | 20      | 0.61% |
| khashl              | 11459.75 ±53.89      | 1.03×    | 0.09   | 20      | 0.66% |
| hwire_table (2N)    | 11793.67 ±269.68     | 1.06×    | 0.08   | 50      | 1.88% |
| CC                  | 14744.13 ±81.27      | 1.32×    | 0.07   | 20      | 0.77% |
| absl::flat_hash_map | 21232.20 ±394.68     | 1.90×    | 0.05   | 40      | 1.73% |

**8192 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | -------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 104253.78 ±482.23    | 1.00×    | 0.01   | 20      | 0.65% |
| hwire_table (4N)    | 111255.08 ±1510.03   | 1.07×    | 0.01   | 20      | 1.90% |
| hwire_table (2N)    | 138215.80 ±751.40    | 1.33×    | 0.01   | 20      | 0.76% |
| khashl              | 139198.68 ±948.84    | 1.34×    | 0.01   | 20      | 0.95% |
| CC                  | 176797.81 ±1461.90   | 1.70×    | 0.01   | 20      | 1.16% |
| absl::flat_hash_map | 180455.83 ±1452.24   | 1.73×    | 0.01   | 20      | 1.13% |


### Insert

Insertions only; initial setup is excluded and insertion-triggered expansion is included.

**32 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | ------------------ | -------- | ------ | ------- | ------------- |
| hwire_table (4N)    | 8.75 ±0.11         | 1.00×    | 114.29 | 30      | 1.39%         |
| hwire_table (8N)    | 8.88 ±0.79         | 1.01×    | 112.61 | 100     | 5.02% (unmet) |
| khashl              | 8.90 ±0.22         | 1.02×    | 112.36 | 50      | 1.99%         |
| hwire_table (2N)    | 9.29 ±0.98         | 1.06×    | 107.64 | 100     | 5.98% (unmet) |
| CC                  | 12.21 ±0.10        | 1.40×    | 81.90  | 20      | 1.11%         |
| absl::flat_hash_map | 17.21 ±0.26        | 1.97×    | 58.11  | 30      | 1.68%         |

**64 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| hwire_table (2N)    | 8.81 ±0.19         | 1.00×    | 113.51 | 40      | 1.97% |
| hwire_table (8N)    | 8.88 ±0.08         | 1.01×    | 112.61 | 20      | 1.32% |
| hwire_table (4N)    | 8.91 ±0.18         | 1.01×    | 112.23 | 50      | 1.67% |
| khashl              | 9.24 ±0.08         | 1.05×    | 108.23 | 20      | 1.18% |
| CC                  | 12.71 ±0.22        | 1.44×    | 78.68  | 30      | 1.93% |
| absl::flat_hash_map | 17.97 ±0.21        | 2.04×    | 55.65  | 20      | 1.65% |

**128 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 8.83 ±0.06         | 1.00×    | 113.25 | 20      | 0.88% |
| hwire_table (4N)    | 8.88 ±0.16         | 1.01×    | 112.61 | 40      | 1.62% |
| hwire_table (2N)    | 8.97 ±0.24         | 1.02×    | 111.48 | 60      | 1.99% |
| khashl              | 9.46 ±0.22         | 1.07×    | 105.71 | 50      | 1.89% |
| CC                  | 12.37 ±0.06        | 1.40×    | 80.84  | 20      | 0.67% |
| absl::flat_hash_map | 18.45 ±0.30        | 2.09×    | 54.20  | 30      | 1.79% |

**512 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | ------------------ | -------- | ------ | ------- | ------------- |
| hwire_table (4N)    | 9.97 ±0.21         | 1.00×    | 100.30 | 40      | 1.98%         |
| hwire_table (8N)    | 10.07 ±0.07        | 1.01×    | 99.30  | 20      | 0.96%         |
| khashl              | 10.48 ±0.46        | 1.05×    | 95.42  | 100     | 2.50% (unmet) |
| hwire_table (2N)    | 11.00 ±1.22        | 1.10×    | 90.91  | 100     | 6.27% (unmet) |
| CC                  | 13.34 ±0.07        | 1.34×    | 74.96  | 20      | 0.69%         |
| absl::flat_hash_map | 20.51 ±0.28        | 2.06×    | 48.76  | 20      | 1.94%         |

**1024 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 10.71 ±0.04        | 1.00×    | 93.37  | 20      | 0.47% |
| hwire_table (4N)    | 10.91 ±0.29        | 1.02×    | 91.66  | 70      | 1.85% |
| khashl              | 11.11 ±0.33        | 1.04×    | 90.01  | 80      | 1.87% |
| hwire_table (2N)    | 11.43 ±0.05        | 1.07×    | 87.49  | 20      | 0.57% |
| CC                  | 14.23 ±0.13        | 1.33×    | 70.27  | 20      | 1.24% |
| absl::flat_hash_map | 20.59 ±0.18        | 1.92×    | 48.57  | 20      | 1.20% |

**8192 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 12.55 ±0.05        | 1.00×    | 79.68  | 20      | 0.58% |
| hwire_table (4N)    | 13.45 ±0.13        | 1.07×    | 74.35  | 20      | 1.32% |
| hwire_table (2N)    | 16.69 ±0.06        | 1.33×    | 59.92  | 20      | 0.47% |
| khashl              | 17.45 ±0.42        | 1.39×    | 57.31  | 60      | 1.81% |
| CC                  | 21.55 ±0.13        | 1.72×    | 46.40  | 20      | 0.83% |
| absl::flat_hash_map | 22.06 ±0.17        | 1.76×    | 45.33  | 20      | 1.09% |


### Hit

Successful searches in the fully populated map, with equal frequency for each selected key.

**32 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | --------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 8.44 ±0.07            | 1.00×    | 118.48 | 20      | 1.15% |
| hwire_table (4N)    | 8.59 ±0.03            | 1.02×    | 116.41 | 20      | 0.48% |
| hwire_table (2N)    | 8.82 ±0.18            | 1.05×    | 113.38 | 40      | 1.87% |
| CC                  | 9.99 ±0.06            | 1.18×    | 100.10 | 20      | 0.82% |
| khashl              | 10.37 ±0.11           | 1.23×    | 96.43  | 20      | 1.42% |
| absl::flat_hash_map | 12.58 ±0.14           | 1.49×    | 79.49  | 20      | 1.53% |

**64 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| hwire_table (8N)    | 8.45 ±0.03            | 1.00×    | 118.34 | 20      | 0.55%         |
| hwire_table (4N)    | 8.48 ±0.06            | 1.00×    | 117.92 | 20      | 1.06%         |
| hwire_table (2N)    | 8.73 ±0.41            | 1.03×    | 114.55 | 100     | 2.67% (unmet) |
| khashl              | 10.74 ±0.62           | 1.27×    | 93.11  | 100     | 3.25% (unmet) |
| CC                  | 10.95 ±0.25           | 1.30×    | 91.32  | 50      | 1.85%         |
| absl::flat_hash_map | 13.40 ±0.09           | 1.59×    | 74.63  | 20      | 0.92%         |

**128 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | --------------------- | -------- | ------ | ------- | ----- |
| hwire_table (4N)    | 9.15 ±0.04            | 1.00×    | 109.29 | 20      | 0.55% |
| hwire_table (2N)    | 9.29 ±0.18            | 1.02×    | 107.64 | 50      | 1.61% |
| hwire_table (8N)    | 9.47 ±0.16            | 1.03×    | 105.60 | 30      | 1.87% |
| CC                  | 11.99 ±0.04           | 1.31×    | 83.40  | 20      | 0.46% |
| khashl              | 12.49 ±0.14           | 1.37×    | 80.06  | 20      | 1.54% |
| absl::flat_hash_map | 14.47 ±0.10           | 1.58×    | 69.11  | 20      | 0.94% |

**512 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | --------------------- | -------- | ------ | ------- | ----- |
| hwire_table (2N)    | 11.11 ±0.19           | 1.00×    | 90.01  | 40      | 1.59% |
| hwire_table (4N)    | 11.12 ±0.03           | 1.00×    | 89.93  | 20      | 0.42% |
| hwire_table (8N)    | 11.23 ±0.05           | 1.01×    | 89.05  | 20      | 0.61% |
| CC                  | 13.72 ±0.04           | 1.23×    | 72.89  | 20      | 0.43% |
| khashl              | 14.18 ±0.07           | 1.28×    | 70.52  | 20      | 0.69% |
| absl::flat_hash_map | 15.80 ±0.23           | 1.42×    | 63.29  | 30      | 1.61% |

**1024 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | --------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 12.07 ±0.10           | 1.00×    | 82.85  | 20      | 1.18% |
| hwire_table (4N)    | 12.24 ±0.20           | 1.01×    | 81.70  | 30      | 1.82% |
| hwire_table (2N)    | 12.82 ±0.42           | 1.06×    | 78.00  | 90      | 1.98% |
| CC                  | 14.81 ±0.06           | 1.23×    | 67.52  | 20      | 0.60% |
| absl::flat_hash_map | 16.14 ±0.35           | 1.34×    | 61.96  | 50      | 1.76% |
| khashl              | 16.34 ±0.29           | 1.35×    | 61.20  | 30      | 1.97% |

**8192 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| hwire_table (8N)    | 21.86 ±0.10           | 1.00×    | 45.75  | 20      | 0.66%         |
| hwire_table (4N)    | 22.28 ±0.13           | 1.02×    | 44.88  | 20      | 0.82%         |
| absl::flat_hash_map | 24.17 ±0.30           | 1.11×    | 41.37  | 20      | 1.74%         |
| CC                  | 24.84 ±0.19           | 1.14×    | 40.26  | 20      | 1.05%         |
| hwire_table (2N)    | 25.99 ±0.17           | 1.19×    | 38.48  | 20      | 0.90%         |
| khashl              | 29.60 ±1.86           | 1.35×    | 33.78  | 100     | 3.55% (unmet) |


### Miss

Unsuccessful searches in the fully populated map using the prepared miss keys.

**32 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| hwire_table (8N)    | 5.26 ±0.02            | 1.00×    | 190.11 | 20      | 0.55%         |
| hwire_table (4N)    | 5.45 ±0.02            | 1.04×    | 183.49 | 20      | 0.57%         |
| hwire_table (2N)    | 6.75 ±0.48            | 1.28×    | 148.15 | 100     | 4.05% (unmet) |
| CC                  | 7.24 ±0.10            | 1.38×    | 138.12 | 30      | 1.47%         |
| absl::flat_hash_map | 7.73 ±0.02            | 1.47×    | 129.37 | 20      | 0.45%         |
| khashl              | 8.17 ±0.11            | 1.55×    | 122.40 | 20      | 1.81%         |

**64 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | --------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 5.20 ±0.02            | 1.00×    | 192.31 | 20      | 0.47% |
| hwire_table (4N)    | 5.58 ±0.02            | 1.07×    | 179.21 | 20      | 0.43% |
| hwire_table (2N)    | 6.49 ±0.02            | 1.25×    | 154.08 | 20      | 0.38% |
| CC                  | 7.24 ±0.11            | 1.39×    | 138.12 | 30      | 1.71% |
| khashl              | 8.12 ±0.04            | 1.56×    | 123.15 | 20      | 0.62% |
| absl::flat_hash_map | 8.17 ±0.06            | 1.57×    | 122.40 | 20      | 1.10% |

**128 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| hwire_table (8N)    | 5.22 ±0.03            | 1.00×    | 191.57 | 20      | 0.86%         |
| hwire_table (4N)    | 5.41 ±0.02            | 1.04×    | 184.84 | 20      | 0.55%         |
| hwire_table (2N)    | 6.41 ±0.07            | 1.23×    | 156.01 | 20      | 1.55%         |
| CC                  | 6.96 ±0.05            | 1.33×    | 143.68 | 20      | 0.97%         |
| absl::flat_hash_map | 8.17 ±0.08            | 1.57×    | 122.40 | 20      | 1.42%         |
| khashl              | 9.09 ±0.80            | 1.74×    | 110.01 | 100     | 4.97% (unmet) |

**512 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | --------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 6.12 ±0.15            | 1.00×    | 163.40 | 60      | 1.81% |
| hwire_table (4N)    | 6.26 ±0.02            | 1.02×    | 159.74 | 20      | 0.49% |
| hwire_table (2N)    | 7.47 ±0.23            | 1.22×    | 133.87 | 80      | 1.99% |
| CC                  | 8.56 ±0.09            | 1.40×    | 116.82 | 20      | 1.55% |
| absl::flat_hash_map | 9.59 ±0.12            | 1.57×    | 104.28 | 20      | 1.77% |
| khashl              | 9.59 ±0.19            | 1.57×    | 104.28 | 40      | 1.82% |

**1024 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | --------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 6.71 ±0.03            | 1.00×    | 149.03 | 20      | 0.60% |
| hwire_table (4N)    | 7.01 ±0.14            | 1.04×    | 142.65 | 40      | 1.91% |
| hwire_table (2N)    | 8.64 ±0.26            | 1.29×    | 115.74 | 80      | 1.91% |
| CC                  | 10.33 ±0.07           | 1.54×    | 96.81  | 20      | 0.92% |
| absl::flat_hash_map | 10.50 ±0.19           | 1.56×    | 95.24  | 40      | 1.64% |
| khashl              | 12.17 ±0.13           | 1.81×    | 82.17  | 20      | 1.47% |

**8192 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | --------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 11.42 ±0.06           | 1.00×    | 87.57  | 20      | 0.75% |
| absl::flat_hash_map | 13.65 ±0.18           | 1.20×    | 73.26  | 30      | 1.41% |
| hwire_table (4N)    | 14.54 ±0.26           | 1.27×    | 68.78  | 30      | 1.98% |
| CC                  | 17.12 ±0.08           | 1.50×    | 58.41  | 20      | 0.68% |
| hwire_table (2N)    | 24.01 ±0.19           | 2.10×    | 41.65  | 20      | 1.09% |
| khashl              | 25.81 ±0.11           | 2.26×    | 38.74  | 20      | 0.60% |


### First Lookup Cost and Break-even

Estimate the total time to build and populate a map and perform its first key lookup. Each table shows that total, the per-lookup cost, and how many lookups are needed for faster searches to recover a higher construction cost.

Totals use the displayed means: `Build + Q × lookup mean`. Hit and Miss are shown separately; for hit fraction p, the combined estimate is `Build + Q × (p × hit + (1 − p) × miss)`. Lookup costs are measured on a fully populated warm map; the first-lookup total is estimated, not timed immediately after construction.

Each table uses the fastest Build + 1 lookup as its baseline. The crossover is the first integer Q that beats that baseline; No crossover means it cannot overtake under this model. † marks an input with unmet Target RCIW; small timing differences make crossover estimates uncertain.


#### Build + Hit

**32 keys**


| Map                 | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| hwire_table (8N)    | 0.312              | 1.00×    | 8.44 ±0.07                | Baseline                 |
| hwire_table (4N)    | 0.312              | 1.00×    | 8.59 ±0.03                | No crossover             |
| hwire_table (2N)    | 0.315              | 1.01×    | 8.82 ±0.18                | No crossover             |
| khashl              | 0.356              | 1.14×    | 10.37 ±0.11               | No crossover             |
| CC                  | 0.426              | 1.37×    | 9.99 ±0.06                | No crossover             |
| absl::flat_hash_map | 0.604              | 1.94×    | 12.58 ±0.14               | No crossover             |

**64 keys**


| Map                 | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| hwire_table (2N) †  | 0.596              | 1.00×    | 8.73 ±0.41                | Baseline                 |
| hwire_table (4N)    | 0.605              | 1.02×    | 8.48 ±0.06                | 41                       |
| hwire_table (8N)    | 0.606              | 1.02×    | 8.45 ±0.03                | 40                       |
| khashl †            | 0.673              | 1.13×    | 10.74 ±0.62               | No crossover             |
| CC                  | 0.850              | 1.43×    | 10.95 ±0.25               | No crossover             |
| absl::flat_hash_map | 1.216              | 2.04×    | 13.40 ±0.09               | No crossover             |

**128 keys**


| Map                 | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| hwire_table (4N)    | 1.178              | 1.00×    | 9.15 ±0.04                | Baseline                 |
| hwire_table (8N)    | 1.191              | 1.01×    | 9.47 ±0.16                | No crossover             |
| hwire_table (2N) †  | 1.233              | 1.05×    | 9.29 ±0.18                | No crossover             |
| khashl              | 1.292              | 1.10×    | 12.49 ±0.14               | No crossover             |
| CC                  | 1.624              | 1.38×    | 11.99 ±0.04               | No crossover             |
| absl::flat_hash_map | 2.421              | 2.06×    | 14.47 ±0.10               | No crossover             |

**512 keys**


| Map                 | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| hwire_table (4N)    | 5.175              | 1.00×    | 11.12 ±0.03               | Baseline                 |
| hwire_table (8N)    | 5.294              | 1.02×    | 11.23 ±0.05               | No crossover             |
| hwire_table (2N)    | 5.342              | 1.03×    | 11.11 ±0.19               | 16,686                   |
| khashl              | 5.433              | 1.05×    | 14.18 ±0.07               | No crossover             |
| CC                  | 6.925              | 1.34×    | 13.72 ±0.04               | No crossover             |
| absl::flat_hash_map | 10.572             | 2.04×    | 15.80 ±0.23               | No crossover             |

**1024 keys**


| Map                 | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| hwire_table (8N)    | 11.168             | 1.00×    | 12.07 ±0.10               | Baseline                 |
| hwire_table (4N)    | 11.276             | 1.01×    | 12.24 ±0.20               | No crossover             |
| khashl              | 11.476             | 1.03×    | 16.34 ±0.29               | No crossover             |
| hwire_table (2N)    | 11.806             | 1.06×    | 12.82 ±0.42               | No crossover             |
| CC                  | 14.759             | 1.32×    | 14.81 ±0.06               | No crossover             |
| absl::flat_hash_map | 21.248             | 1.90×    | 16.14 ±0.35               | No crossover             |

**8192 keys**


| Map                 | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| hwire_table (8N)    | 104.276            | 1.00×    | 21.86 ±0.10               | Baseline                 |
| hwire_table (4N)    | 111.277            | 1.07×    | 22.28 ±0.13               | No crossover             |
| hwire_table (2N)    | 138.242            | 1.33×    | 25.99 ±0.17               | No crossover             |
| khashl †            | 139.228            | 1.34×    | 29.60 ±1.86               | No crossover             |
| CC                  | 176.823            | 1.70×    | 24.84 ±0.19               | No crossover             |
| absl::flat_hash_map | 180.480            | 1.73×    | 24.17 ±0.30               | No crossover             |


#### Build + Miss

**32 keys**


| Map                 | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| hwire_table (8N)    | 0.308               | 1.00×    | 5.26 ±0.02                 | Baseline                 |
| hwire_table (4N)    | 0.309               | 1.00×    | 5.45 ±0.02                 | No crossover             |
| hwire_table (2N) †  | 0.313               | 1.01×    | 6.75 ±0.48                 | No crossover             |
| khashl              | 0.354               | 1.15×    | 8.17 ±0.11                 | No crossover             |
| CC                  | 0.424               | 1.37×    | 7.24 ±0.10                 | No crossover             |
| absl::flat_hash_map | 0.600               | 1.94×    | 7.73 ±0.02                 | No crossover             |

**64 keys**


| Map                 | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| hwire_table (2N)    | 0.593               | 1.00×    | 6.49 ±0.02                 | Baseline                 |
| hwire_table (4N)    | 0.603               | 1.02×    | 5.58 ±0.02                 | 12                       |
| hwire_table (8N)    | 0.603               | 1.02×    | 5.20 ±0.02                 | 9                        |
| khashl †            | 0.671               | 1.13×    | 8.12 ±0.04                 | No crossover             |
| CC                  | 0.846               | 1.43×    | 7.24 ±0.11                 | No crossover             |
| absl::flat_hash_map | 1.211               | 2.04×    | 8.17 ±0.06                 | No crossover             |

**128 keys**


| Map                 | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| hwire_table (4N)    | 1.174               | 1.00×    | 5.41 ±0.02                 | Baseline                 |
| hwire_table (8N)    | 1.186               | 1.01×    | 5.22 ±0.03                 | 66                       |
| hwire_table (2N) †  | 1.230               | 1.05×    | 6.41 ±0.07                 | No crossover             |
| khashl †            | 1.289               | 1.10×    | 9.09 ±0.80                 | No crossover             |
| CC                  | 1.619               | 1.38×    | 6.96 ±0.05                 | No crossover             |
| absl::flat_hash_map | 2.415               | 2.06×    | 8.17 ±0.08                 | No crossover             |

**512 keys**


| Map                 | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| hwire_table (4N)    | 5.170               | 1.00×    | 6.26 ±0.02                 | Baseline                 |
| hwire_table (8N)    | 5.288               | 1.02×    | 6.12 ±0.15                 | 849                      |
| hwire_table (2N)    | 5.338               | 1.03×    | 7.47 ±0.23                 | No crossover             |
| khashl              | 5.428               | 1.05×    | 9.59 ±0.19                 | No crossover             |
| CC                  | 6.920               | 1.34×    | 8.56 ±0.09                 | No crossover             |
| absl::flat_hash_map | 10.566              | 2.04×    | 9.59 ±0.12                 | No crossover             |

**1024 keys**


| Map                 | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| hwire_table (8N)    | 11.163              | 1.00×    | 6.71 ±0.03                 | Baseline                 |
| hwire_table (4N)    | 11.270              | 1.01×    | 7.01 ±0.14                 | No crossover             |
| khashl              | 11.472              | 1.03×    | 12.17 ±0.13                | No crossover             |
| hwire_table (2N)    | 11.802              | 1.06×    | 8.64 ±0.26                 | No crossover             |
| CC                  | 14.754              | 1.32×    | 10.33 ±0.07                | No crossover             |
| absl::flat_hash_map | 21.243              | 1.90×    | 10.50 ±0.19                | No crossover             |

**8192 keys**


| Map                 | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| hwire_table (8N)    | 104.265             | 1.00×    | 11.42 ±0.06                | Baseline                 |
| hwire_table (4N)    | 111.270             | 1.07×    | 14.54 ±0.26                | No crossover             |
| hwire_table (2N)    | 138.240             | 1.33×    | 24.01 ±0.19                | No crossover             |
| khashl              | 139.224             | 1.34×    | 25.81 ±0.11                | No crossover             |
| CC                  | 176.815             | 1.70×    | 17.12 ±0.08                | No crossover             |
| absl::flat_hash_map | 180.469             | 1.73×    | 13.65 ±0.18                | No crossover             |


## Case-Insensitive Reserved Capacity

ASCII case-insensitive comparisons. Store unique keys with storage reserved for the entire dataset. Build includes initial allocation, initialization and all insertions; no capacity expansion occurs.

Cleanup runs outside all timed intervals.


### Key Count Overview

Mean times from the sections below.

**Insert (ns/key)**


| Map                 | 32 keys | 64 keys | 128 keys | 512 keys | 1024 keys | 8192 keys |
| ------------------- | ------- | ------- | -------- | -------- | --------- | --------- |
| absl::flat_hash_map | 18.95   | 19.88   | 20.41    | 22.13    | 22.23     | 23.83     |
| CC                  | 14.21   | 13.78   | 13.32    | 14.37    | 15.01     | 22.77     |
| hwire_table (2N)    | 11.20   | 10.74   | 11.16    | 12.28    | 13.24     | 18.19     |
| hwire_table (4N)    | 10.84   | 10.85   | 11.03    | 11.83    | 12.76     | 14.79     |
| hwire_table (8N)    | 10.79   | 10.88   | 11.02    | 11.93    | 12.43     | 13.90     |
| khashl              | 10.48   | 11.06   | 10.91    | 11.57    | 11.89     | 18.75     |

**Hit (ns/lookup)**


| Map                 | 32 keys | 64 keys | 128 keys | 512 keys | 1024 keys | 8192 keys |
| ------------------- | ------- | ------- | -------- | -------- | --------- | --------- |
| absl::flat_hash_map | 20.74   | 20.67   | 22.20    | 23.40    | 24.59     | 41.75     |
| CC                  | 19.43   | 18.77   | 20.12    | 22.02    | 23.91     | 43.65     |
| hwire_table (2N)    | 19.18   | 18.51   | 19.38    | 22.42    | 24.77     | 47.54     |
| hwire_table (4N)    | 18.68   | 18.25   | 19.41    | 22.15    | 24.31     | 45.53     |
| hwire_table (8N)    | 18.60   | 18.18   | 19.58    | 22.50    | 24.55     | 45.75     |
| khashl              | 18.31   | 19.40   | 20.06    | 22.34    | 25.55     | 45.72     |

**Miss (ns/lookup)**


| Map                 | 32 keys | 64 keys | 128 keys | 512 keys | 1024 keys | 8192 keys |
| ------------------- | ------- | ------- | -------- | -------- | --------- | --------- |
| absl::flat_hash_map | 9.76    | 10.17   | 10.06    | 11.02    | 11.70     | 15.97     |
| CC                  | 7.93    | 7.83    | 7.89     | 8.81     | 10.41     | 18.11     |
| hwire_table (2N)    | 11.52   | 9.46    | 9.09     | 10.37    | 11.59     | 25.92     |
| hwire_table (4N)    | 7.80    | 7.55    | 7.81     | 8.68     | 9.94      | 16.03     |
| hwire_table (8N)    | 7.15    | 7.25    | 7.36     | 8.48     | 9.72      | 13.50     |
| khashl              | 8.42    | 10.55   | 9.29     | 11.48    | 12.65     | 27.47     |


### Memory

Final live container/storage bytes; borrowed key/value contents and allocator metadata are excluded.

**32 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor |
| ------------------- | -------------- | -------- | --------- | ---------------- |
| hwire_table (2N)    | 1488           | 1.00×    | 46.50     | 50.00%           |
| hwire_table (4N)    | 1616           | 1.09×    | 50.50     | 25.00%           |
| hwire_table (8N)    | 1872           | 1.26×    | 58.50     | 12.50%           |
| absl::flat_hash_map | 2896           | 1.95×    | 90.50     | 50.79%           |
| khashl              | 3640           | 2.45×    | 113.75    | 50.00%           |
| CC                  | 3776           | 2.54×    | 118.00    | 50.00%           |

**64 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor |
| ------------------- | -------------- | -------- | --------- | ---------------- |
| hwire_table (2N)    | 2896           | 1.00×    | 45.25     | 50.00%           |
| hwire_table (4N)    | 3152           | 1.09×    | 49.25     | 25.00%           |
| hwire_table (8N)    | 3664           | 1.27×    | 57.25     | 12.50%           |
| absl::flat_hash_map | 6032           | 2.08×    | 94.25     | 50.39%           |
| khashl              | 7232           | 2.50×    | 113.00    | 50.00%           |
| CC                  | 7488           | 2.59×    | 117.00    | 50.00%           |

**128 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor |
| ------------------- | -------------- | -------- | --------- | ---------------- |
| hwire_table (2N)    | 5712           | 1.00×    | 44.62     | 50.00%           |
| hwire_table (4N)    | 6224           | 1.09×    | 48.62     | 25.00%           |
| hwire_table (8N)    | 7248           | 1.27×    | 56.62     | 12.50%           |
| absl::flat_hash_map | 12312          | 2.16×    | 96.19     | 50.20%           |
| khashl              | 14416          | 2.52×    | 112.62    | 50.00%           |
| CC                  | 14912          | 2.61×    | 116.50    | 50.00%           |

**512 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor |
| ------------------- | -------------- | -------- | --------- | ---------------- |
| hwire_table (2N)    | 22608          | 1.00×    | 44.16     | 50.00%           |
| hwire_table (4N)    | 24656          | 1.09×    | 48.16     | 25.00%           |
| hwire_table (8N)    | 28752          | 1.27×    | 56.16     | 12.50%           |
| absl::flat_hash_map | 49944          | 2.21×    | 97.55     | 50.05%           |
| khashl              | 57520          | 2.54×    | 112.34    | 50.00%           |
| CC                  | 59456          | 2.63×    | 116.12    | 50.00%           |

**1024 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor |
| ------------------- | -------------- | -------- | --------- | ---------------- |
| hwire_table (2N)    | 45136          | 1.00×    | 44.08     | 50.00%           |
| hwire_table (4N)    | 49232          | 1.09×    | 48.08     | 25.00%           |
| hwire_table (8N)    | 57424          | 1.27×    | 56.08     | 12.50%           |
| absl::flat_hash_map | 100120         | 2.22×    | 97.77     | 50.02%           |
| khashl              | 114992         | 2.55×    | 112.30    | 50.00%           |
| CC                  | 118848         | 2.63×    | 116.06    | 50.00%           |

**8192 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor |
| ------------------- | -------------- | -------- | --------- | ---------------- |
| hwire_table (2N)    | 360528         | 1.00×    | 44.01     | 50.00%           |
| hwire_table (4N)    | 393296         | 1.09×    | 48.01     | 25.00%           |
| hwire_table (8N)    | 458832         | 1.27×    | 56.01     | 12.50%           |
| absl::flat_hash_map | 802584         | 2.23×    | 97.97     | 50.00%           |
| khashl              | 919600         | 2.55×    | 112.26    | 50.00%           |
| CC                  | 950336         | 2.64×    | 116.01    | 50.00%           |


### Build

Initial acquisition and initialization plus all insertions; any expansion is included.

**32 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | -------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 376.62 ±8.38         | 1.00×    | 2.66   | 50      | 1.83% |
| hwire_table (4N)    | 376.97 ±11.14        | 1.00×    | 2.65   | 80      | 1.88% |
| hwire_table (2N)    | 389.08 ±2.09         | 1.03×    | 2.57   | 20      | 0.75% |
| khashl              | 405.06 ±8.93         | 1.08×    | 2.47   | 50      | 1.81% |
| CC                  | 486.75 ±6.94         | 1.29×    | 2.05   | 20      | 1.99% |
| absl::flat_hash_map | 661.09 ±13.27        | 1.76×    | 1.51   | 40      | 1.86% |

**64 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | -------------------- | -------- | ------ | ------- | ----- |
| hwire_table (2N)    | 718.92 ±5.59         | 1.00×    | 1.39   | 20      | 1.09% |
| hwire_table (8N)    | 728.32 ±4.06         | 1.01×    | 1.37   | 20      | 0.78% |
| hwire_table (4N)    | 728.82 ±6.71         | 1.01×    | 1.37   | 20      | 1.29% |
| khashl              | 748.11 ±2.08         | 1.04×    | 1.34   | 20      | 0.39% |
| CC                  | 911.01 ±5.91         | 1.27×    | 1.10   | 20      | 0.91% |
| absl::flat_hash_map | 1319.44 ±18.30       | 1.84×    | 0.76   | 20      | 1.94% |

**128 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | -------------------- | -------- | ------ | ------- | ----- |
| hwire_table (4N)    | 1439.62 ±4.31        | 1.00×    | 0.69   | 20      | 0.42% |
| hwire_table (8N)    | 1444.03 ±5.14        | 1.00×    | 0.69   | 20      | 0.50% |
| hwire_table (2N)    | 1467.66 ±19.65       | 1.02×    | 0.68   | 30      | 1.46% |
| khashl              | 1470.42 ±16.92       | 1.02×    | 0.68   | 20      | 1.61% |
| CC                  | 1743.77 ±9.54        | 1.21×    | 0.57   | 20      | 0.76% |
| absl::flat_hash_map | 2660.79 ±20.59       | 1.85×    | 0.38   | 20      | 1.08% |

**512 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | -------------------- | -------- | ------ | ------- | ----- |
| khashl              | 5981.30 ±122.57      | 1.00×    | 0.17   | 50      | 1.68% |
| hwire_table (4N)    | 6104.30 ±25.89       | 1.02×    | 0.16   | 20      | 0.59% |
| hwire_table (8N)    | 6204.58 ±19.08       | 1.04×    | 0.16   | 20      | 0.43% |
| hwire_table (2N)    | 6370.89 ±40.45       | 1.07×    | 0.16   | 20      | 0.89% |
| CC                  | 7470.74 ±61.59       | 1.25×    | 0.13   | 20      | 1.15% |
| absl::flat_hash_map | 11450.39 ±82.78      | 1.91×    | 0.09   | 20      | 1.01% |

**1024 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | -------------------- | -------- | ------ | ------- | ------------- |
| khashl              | 12411.94 ±600.53     | 1.00×    | 0.08   | 100     | 2.74% (unmet) |
| hwire_table (8N)    | 12903.18 ±36.72      | 1.04×    | 0.08   | 20      | 0.40%         |
| hwire_table (4N)    | 13138.35 ±41.90      | 1.06×    | 0.08   | 20      | 0.45%         |
| hwire_table (2N)    | 13658.00 ±68.49      | 1.10×    | 0.07   | 20      | 0.70%         |
| CC                  | 15573.55 ±158.36     | 1.25×    | 0.06   | 20      | 1.42%         |
| absl::flat_hash_map | 22787.04 ±124.82     | 1.84×    | 0.04   | 20      | 0.77%         |

**8192 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | -------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 115268.21 ±393.38    | 1.00×    | 0.01   | 20      | 0.48% |
| hwire_table (4N)    | 120903.97 ±354.97    | 1.05×    | 0.01   | 20      | 0.41% |
| hwire_table (2N)    | 147729.49 ±503.66    | 1.28×    | 0.01   | 20      | 0.48% |
| khashl              | 154198.88 ±4391.02   | 1.34×    | 0.01   | 80      | 1.82% |
| CC                  | 185731.37 ±1201.26   | 1.61×    | 0.01   | 20      | 0.90% |
| absl::flat_hash_map | 195469.68 ±1935.50   | 1.70×    | 0.01   | 20      | 1.38% |


### Insert

Insertions only; initial setup is excluded and insertion-triggered expansion is included.

**32 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| khashl              | 10.48 ±0.06        | 1.00×    | 95.42  | 20      | 0.85% |
| hwire_table (8N)    | 10.79 ±0.19        | 1.03×    | 92.68  | 30      | 1.94% |
| hwire_table (4N)    | 10.84 ±0.21        | 1.03×    | 92.25  | 50      | 1.62% |
| hwire_table (2N)    | 11.20 ±0.10        | 1.07×    | 89.29  | 20      | 1.27% |
| CC                  | 14.21 ±0.12        | 1.36×    | 70.37  | 20      | 1.19% |
| absl::flat_hash_map | 18.95 ±0.15        | 1.81×    | 52.77  | 20      | 1.08% |

**64 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | ------------------ | -------- | ------ | ------- | ------------- |
| hwire_table (2N)    | 10.74 ±0.06        | 1.00×    | 93.11  | 20      | 0.84%         |
| hwire_table (4N)    | 10.85 ±0.07        | 1.01×    | 92.17  | 20      | 0.85%         |
| hwire_table (8N)    | 10.88 ±0.06        | 1.01×    | 91.91  | 20      | 0.75%         |
| khashl              | 11.06 ±0.79        | 1.03×    | 90.42  | 100     | 4.06% (unmet) |
| CC                  | 13.78 ±0.14        | 1.28×    | 72.57  | 20      | 1.41%         |
| absl::flat_hash_map | 19.88 ±0.29        | 1.85×    | 50.30  | 30      | 1.61%         |

**128 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| khashl              | 10.91 ±0.08        | 1.00×    | 91.66  | 20      | 0.97% |
| hwire_table (8N)    | 11.02 ±0.29        | 1.01×    | 90.74  | 60      | 1.96% |
| hwire_table (4N)    | 11.03 ±0.25        | 1.01×    | 90.66  | 50      | 1.83% |
| hwire_table (2N)    | 11.16 ±0.07        | 1.02×    | 89.61  | 20      | 0.84% |
| CC                  | 13.32 ±0.05        | 1.22×    | 75.08  | 20      | 0.49% |
| absl::flat_hash_map | 20.41 ±0.28        | 1.87×    | 49.00  | 20      | 1.95% |

**512 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | ------------------ | -------- | ------ | ------- | ------------- |
| khashl              | 11.57 ±0.68        | 1.00×    | 86.43  | 100     | 3.35% (unmet) |
| hwire_table (4N)    | 11.83 ±0.29        | 1.02×    | 84.53  | 50      | 1.99%         |
| hwire_table (8N)    | 11.93 ±0.05        | 1.03×    | 83.82  | 20      | 0.63%         |
| hwire_table (2N)    | 12.28 ±0.05        | 1.06×    | 81.43  | 20      | 0.60%         |
| CC                  | 14.37 ±0.07        | 1.24×    | 69.59  | 20      | 0.69%         |
| absl::flat_hash_map | 22.13 ±0.11        | 1.91×    | 45.19  | 20      | 0.68%         |

**1024 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| khashl              | 11.89 ±0.09        | 1.00×    | 84.10  | 20      | 1.01% |
| hwire_table (8N)    | 12.43 ±0.04        | 1.05×    | 80.45  | 20      | 0.43% |
| hwire_table (4N)    | 12.76 ±0.17        | 1.07×    | 78.37  | 30      | 1.46% |
| hwire_table (2N)    | 13.24 ±0.31        | 1.11×    | 75.53  | 50      | 1.92% |
| CC                  | 15.01 ±0.17        | 1.26×    | 66.62  | 20      | 1.61% |
| absl::flat_hash_map | 22.23 ±0.13        | 1.87×    | 44.98  | 20      | 0.84% |

**8192 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | ------------------ | -------- | ------ | ------- | ------------- |
| hwire_table (8N)    | 13.90 ±0.05        | 1.00×    | 71.94  | 20      | 0.55%         |
| hwire_table (4N)    | 14.79 ±0.35        | 1.06×    | 67.61  | 60      | 1.74%         |
| hwire_table (2N)    | 18.19 ±0.91        | 1.31×    | 54.98  | 100     | 2.83% (unmet) |
| khashl              | 18.75 ±0.57        | 1.35×    | 53.33  | 90      | 1.82%         |
| CC                  | 22.77 ±0.71        | 1.64×    | 43.92  | 90      | 1.88%         |
| absl::flat_hash_map | 23.83 ±0.16        | 1.71×    | 41.96  | 20      | 0.94%         |


### Hit

Successful searches in the fully populated map, with equal frequency for each selected key.

**32 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | --------------------- | -------- | ------ | ------- | ----- |
| khashl              | 18.31 ±0.55           | 1.00×    | 54.61  | 80      | 1.90% |
| hwire_table (8N)    | 18.60 ±0.21           | 1.02×    | 53.76  | 20      | 1.60% |
| hwire_table (4N)    | 18.68 ±0.11           | 1.02×    | 53.53  | 20      | 0.81% |
| hwire_table (2N)    | 19.18 ±0.08           | 1.05×    | 52.14  | 20      | 0.59% |
| CC                  | 19.43 ±0.45           | 1.06×    | 51.47  | 50      | 1.90% |
| absl::flat_hash_map | 20.74 ±0.34           | 1.13×    | 48.22  | 30      | 1.79% |

**64 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | --------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 18.18 ±0.08           | 1.00×    | 55.01  | 20      | 0.60% |
| hwire_table (4N)    | 18.25 ±0.13           | 1.00×    | 54.79  | 20      | 0.98% |
| hwire_table (2N)    | 18.51 ±0.09           | 1.02×    | 54.02  | 20      | 0.69% |
| CC                  | 18.77 ±0.32           | 1.03×    | 53.28  | 40      | 1.58% |
| khashl              | 19.40 ±0.24           | 1.07×    | 51.55  | 20      | 1.76% |
| absl::flat_hash_map | 20.67 ±0.07           | 1.14×    | 48.38  | 20      | 0.48% |

**128 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | --------------------- | -------- | ------ | ------- | ----- |
| hwire_table (2N)    | 19.38 ±0.12           | 1.00×    | 51.60  | 20      | 0.88% |
| hwire_table (4N)    | 19.41 ±0.11           | 1.00×    | 51.52  | 20      | 0.80% |
| hwire_table (8N)    | 19.58 ±0.10           | 1.01×    | 51.07  | 20      | 0.70% |
| khashl              | 20.06 ±0.22           | 1.04×    | 49.85  | 20      | 1.56% |
| CC                  | 20.12 ±0.07           | 1.04×    | 49.70  | 20      | 0.51% |
| absl::flat_hash_map | 22.20 ±0.12           | 1.15×    | 45.05  | 20      | 0.77% |

**512 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | --------------------- | -------- | ------ | ------- | ----- |
| CC                  | 22.02 ±0.32           | 1.00×    | 45.41  | 30      | 1.59% |
| hwire_table (4N)    | 22.15 ±0.11           | 1.01×    | 45.15  | 20      | 0.69% |
| khashl              | 22.34 ±0.17           | 1.01×    | 44.76  | 20      | 1.05% |
| hwire_table (2N)    | 22.42 ±0.21           | 1.02×    | 44.60  | 20      | 1.34% |
| hwire_table (8N)    | 22.50 ±0.06           | 1.02×    | 44.44  | 20      | 0.39% |
| absl::flat_hash_map | 23.40 ±0.73           | 1.06×    | 42.74  | 80      | 2.00% |

**1024 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | --------------------- | -------- | ------ | ------- | ----- |
| CC                  | 23.91 ±0.17           | 1.00×    | 41.82  | 20      | 0.97% |
| hwire_table (4N)    | 24.31 ±0.19           | 1.02×    | 41.14  | 20      | 1.09% |
| hwire_table (8N)    | 24.55 ±0.45           | 1.03×    | 40.73  | 30      | 1.99% |
| absl::flat_hash_map | 24.59 ±0.25           | 1.03×    | 40.67  | 20      | 1.39% |
| hwire_table (2N)    | 24.77 ±0.26           | 1.04×    | 40.37  | 20      | 1.46% |
| khashl              | 25.55 ±0.75           | 1.07×    | 39.14  | 80      | 1.86% |

**8192 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| absl::flat_hash_map | 41.75 ±2.83           | 1.00×    | 23.95  | 100     | 3.84% (unmet) |
| CC                  | 43.65 ±0.37           | 1.05×    | 22.91  | 20      | 1.17%         |
| hwire_table (4N)    | 45.53 ±0.85           | 1.09×    | 21.96  | 40      | 1.73%         |
| khashl              | 45.72 ±0.26           | 1.10×    | 21.87  | 20      | 0.80%         |
| hwire_table (8N)    | 45.75 ±0.32           | 1.10×    | 21.86  | 20      | 0.96%         |
| hwire_table (2N)    | 47.54 ±0.36           | 1.14×    | 21.03  | 20      | 1.04%         |


### Miss

Unsuccessful searches in the fully populated map using the prepared miss keys.

**32 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | --------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 7.15 ±0.02            | 1.00×    | 139.86 | 20      | 0.42% |
| hwire_table (4N)    | 7.80 ±0.11            | 1.09×    | 128.21 | 20      | 1.93% |
| CC                  | 7.93 ±0.05            | 1.11×    | 126.10 | 20      | 0.88% |
| khashl              | 8.42 ±0.16            | 1.18×    | 118.76 | 40      | 1.74% |
| absl::flat_hash_map | 9.76 ±0.13            | 1.37×    | 102.46 | 30      | 1.45% |
| hwire_table (2N)    | 11.52 ±0.05           | 1.61×    | 86.81  | 20      | 0.66% |

**64 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| hwire_table (8N)    | 7.25 ±0.03            | 1.00×    | 137.93 | 20      | 0.55%         |
| hwire_table (4N)    | 7.55 ±0.19            | 1.04×    | 132.45 | 60      | 1.89%         |
| CC                  | 7.83 ±0.05            | 1.08×    | 127.71 | 20      | 0.86%         |
| hwire_table (2N)    | 9.46 ±0.03            | 1.30×    | 105.71 | 20      | 0.51%         |
| absl::flat_hash_map | 10.17 ±0.11           | 1.40×    | 98.33  | 20      | 1.50%         |
| khashl              | 10.55 ±0.50           | 1.46×    | 94.79  | 100     | 2.67% (unmet) |

**128 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| hwire_table (8N)    | 7.36 ±0.04            | 1.00×    | 135.87 | 20      | 0.77%         |
| hwire_table (4N)    | 7.81 ±0.10            | 1.06×    | 128.04 | 20      | 1.83%         |
| CC                  | 7.89 ±0.07            | 1.07×    | 126.74 | 20      | 1.23%         |
| hwire_table (2N)    | 9.09 ±0.44            | 1.24×    | 110.01 | 100     | 2.73% (unmet) |
| khashl              | 9.29 ±0.03            | 1.26×    | 107.64 | 20      | 0.41%         |
| absl::flat_hash_map | 10.06 ±0.12           | 1.37×    | 99.40  | 20      | 1.70%         |

**512 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| hwire_table (8N)    | 8.48 ±0.03            | 1.00×    | 117.92 | 20      | 0.49%         |
| hwire_table (4N)    | 8.68 ±0.06            | 1.02×    | 115.21 | 20      | 0.92%         |
| CC                  | 8.81 ±0.05            | 1.04×    | 113.51 | 20      | 0.86%         |
| hwire_table (2N)    | 10.37 ±0.34           | 1.22×    | 96.43  | 100     | 1.86%         |
| absl::flat_hash_map | 11.02 ±0.14           | 1.30×    | 90.74  | 20      | 1.81%         |
| khashl              | 11.48 ±0.72           | 1.35×    | 87.11  | 100     | 3.58% (unmet) |

**1024 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | --------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 9.72 ±0.02            | 1.00×    | 102.88 | 20      | 0.33% |
| hwire_table (4N)    | 9.94 ±0.31            | 1.02×    | 100.60 | 90      | 1.89% |
| CC                  | 10.41 ±0.12           | 1.07×    | 96.06  | 20      | 1.66% |
| hwire_table (2N)    | 11.59 ±0.19           | 1.19×    | 86.28  | 30      | 1.76% |
| absl::flat_hash_map | 11.70 ±0.30           | 1.20×    | 85.47  | 60      | 1.92% |
| khashl              | 12.65 ±0.13           | 1.30×    | 79.05  | 20      | 1.41% |

**8192 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| hwire_table (8N)    | 13.50 ±0.22           | 1.00×    | 74.07  | 30      | 1.81%         |
| absl::flat_hash_map | 15.97 ±0.27           | 1.18×    | 62.62  | 30      | 1.87%         |
| hwire_table (4N)    | 16.03 ±0.08           | 1.19×    | 62.38  | 20      | 0.67%         |
| CC                  | 18.11 ±0.07           | 1.34×    | 55.22  | 20      | 0.58%         |
| hwire_table (2N)    | 25.92 ±0.10           | 1.92×    | 38.58  | 20      | 0.55%         |
| khashl              | 27.47 ±1.17           | 2.03×    | 36.40  | 100     | 2.41% (unmet) |


### First Lookup Cost and Break-even

Estimate the total time to build and populate a map and perform its first key lookup. Each table shows that total, the per-lookup cost, and how many lookups are needed for faster searches to recover a higher construction cost.

Totals use the displayed means: `Build + Q × lookup mean`. Hit and Miss are shown separately; for hit fraction p, the combined estimate is `Build + Q × (p × hit + (1 − p) × miss)`. Lookup costs are measured on a fully populated warm map; the first-lookup total is estimated, not timed immediately after construction.

Each table uses the fastest Build + 1 lookup as its baseline. The crossover is the first integer Q that beats that baseline; No crossover means it cannot overtake under this model. † marks an input with unmet Target RCIW; small timing differences make crossover estimates uncertain.


#### Build + Hit

**32 keys**


| Map                 | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| hwire_table (8N)    | 0.395              | 1.00×    | 18.60 ±0.21               | Baseline                 |
| hwire_table (4N)    | 0.396              | 1.00×    | 18.68 ±0.11               | No crossover             |
| hwire_table (2N)    | 0.408              | 1.03×    | 19.18 ±0.08               | No crossover             |
| khashl              | 0.423              | 1.07×    | 18.31 ±0.55               | 99                       |
| CC                  | 0.506              | 1.28×    | 19.43 ±0.45               | No crossover             |
| absl::flat_hash_map | 0.682              | 1.73×    | 20.74 ±0.34               | No crossover             |

**64 keys**


| Map                 | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| hwire_table (2N)    | 0.737              | 1.00×    | 18.51 ±0.09               | Baseline                 |
| hwire_table (8N)    | 0.747              | 1.01×    | 18.18 ±0.08               | 29                       |
| hwire_table (4N)    | 0.747              | 1.01×    | 18.25 ±0.13               | 39                       |
| khashl              | 0.768              | 1.04×    | 19.40 ±0.24               | No crossover             |
| CC                  | 0.930              | 1.26×    | 18.77 ±0.32               | No crossover             |
| absl::flat_hash_map | 1.340              | 1.82×    | 20.67 ±0.07               | No crossover             |

**128 keys**


| Map                 | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| hwire_table (4N)    | 1.459              | 1.00×    | 19.41 ±0.11               | Baseline                 |
| hwire_table (8N)    | 1.464              | 1.00×    | 19.58 ±0.10               | No crossover             |
| hwire_table (2N)    | 1.487              | 1.02×    | 19.38 ±0.12               | 935                      |
| khashl              | 1.490              | 1.02×    | 20.06 ±0.22               | No crossover             |
| CC                  | 1.764              | 1.21×    | 20.12 ±0.07               | No crossover             |
| absl::flat_hash_map | 2.683              | 1.84×    | 22.20 ±0.12               | No crossover             |

**512 keys**


| Map                 | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| khashl              | 6.004              | 1.00×    | 22.34 ±0.17               | Baseline                 |
| hwire_table (4N)    | 6.126              | 1.02×    | 22.15 ±0.11               | 648                      |
| hwire_table (8N)    | 6.227              | 1.04×    | 22.50 ±0.06               | No crossover             |
| hwire_table (2N)    | 6.393              | 1.06×    | 22.42 ±0.21               | No crossover             |
| CC                  | 7.493              | 1.25×    | 22.02 ±0.32               | 4,655                    |
| absl::flat_hash_map | 11.474             | 1.91×    | 23.40 ±0.73               | No crossover             |

**1024 keys**


| Map                 | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| khashl †            | 12.437             | 1.00×    | 25.55 ±0.75               | Baseline                 |
| hwire_table (8N)    | 12.928             | 1.04×    | 24.55 ±0.45               | 492                      |
| hwire_table (4N)    | 13.163             | 1.06×    | 24.31 ±0.19               | 586                      |
| hwire_table (2N)    | 13.683             | 1.10×    | 24.77 ±0.26               | 1,598                    |
| CC                  | 15.597             | 1.25×    | 23.91 ±0.17               | 1,928                    |
| absl::flat_hash_map | 22.812             | 1.83×    | 24.59 ±0.25               | 10,808                   |

**8192 keys**


| Map                   | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| --------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| hwire_table (8N)      | 115.314            | 1.00×    | 45.75 ±0.32               | Baseline                 |
| hwire_table (4N)      | 120.950            | 1.05×    | 45.53 ±0.85               | 25,618                   |
| hwire_table (2N)      | 147.777            | 1.28×    | 47.54 ±0.36               | No crossover             |
| khashl                | 154.245            | 1.34×    | 45.72 ±0.26               | 1,297,690                |
| CC                    | 185.775            | 1.61×    | 43.65 ±0.37               | 33,554                   |
| absl::flat_hash_map † | 195.511            | 1.70×    | 41.75 ±2.83               | 20,051                   |


#### Build + Miss

**32 keys**


| Map                 | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| hwire_table (8N)    | 0.384               | 1.00×    | 7.15 ±0.02                 | Baseline                 |
| hwire_table (4N)    | 0.385               | 1.00×    | 7.80 ±0.11                 | No crossover             |
| hwire_table (2N)    | 0.401               | 1.04×    | 11.52 ±0.05                | No crossover             |
| khashl              | 0.413               | 1.08×    | 8.42 ±0.16                 | No crossover             |
| CC                  | 0.495               | 1.29×    | 7.93 ±0.05                 | No crossover             |
| absl::flat_hash_map | 0.671               | 1.75×    | 9.76 ±0.13                 | No crossover             |

**64 keys**


| Map                 | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| hwire_table (2N)    | 0.728               | 1.00×    | 9.46 ±0.03                 | Baseline                 |
| hwire_table (8N)    | 0.736               | 1.01×    | 7.25 ±0.03                 | 5                        |
| hwire_table (4N)    | 0.736               | 1.01×    | 7.55 ±0.19                 | 6                        |
| khashl †            | 0.759               | 1.04×    | 10.55 ±0.50                | No crossover             |
| CC                  | 0.919               | 1.26×    | 7.83 ±0.05                 | 118                      |
| absl::flat_hash_map | 1.330               | 1.83×    | 10.17 ±0.11                | No crossover             |

**128 keys**


| Map                 | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| hwire_table (4N)    | 1.447               | 1.00×    | 7.81 ±0.10                 | Baseline                 |
| hwire_table (8N)    | 1.451               | 1.00×    | 7.36 ±0.04                 | 10                       |
| hwire_table (2N) †  | 1.477               | 1.02×    | 9.09 ±0.44                 | No crossover             |
| khashl              | 1.480               | 1.02×    | 9.29 ±0.03                 | No crossover             |
| CC                  | 1.752               | 1.21×    | 7.89 ±0.07                 | No crossover             |
| absl::flat_hash_map | 2.671               | 1.85×    | 10.06 ±0.12                | No crossover             |

**512 keys**


| Map                 | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| khashl †            | 5.993               | 1.00×    | 11.48 ±0.72                | Baseline                 |
| hwire_table (4N)    | 6.113               | 1.02×    | 8.68 ±0.06                 | 44                       |
| hwire_table (8N)    | 6.213               | 1.04×    | 8.48 ±0.03                 | 75                       |
| hwire_table (2N)    | 6.381               | 1.06×    | 10.37 ±0.34                | 351                      |
| CC                  | 7.480               | 1.25×    | 8.81 ±0.05                 | 558                      |
| absl::flat_hash_map | 11.461              | 1.91×    | 11.02 ±0.14                | 11,890                   |

**1024 keys**


| Map                 | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| khashl †            | 12.425              | 1.00×    | 12.65 ±0.13                | Baseline                 |
| hwire_table (8N)    | 12.913              | 1.04×    | 9.72 ±0.02                 | 168                      |
| hwire_table (4N)    | 13.148              | 1.06×    | 9.94 ±0.31                 | 269                      |
| hwire_table (2N)    | 13.670              | 1.10×    | 11.59 ±0.19                | 1,176                    |
| CC                  | 15.584              | 1.25×    | 10.41 ±0.12                | 1,412                    |
| absl::flat_hash_map | 22.799              | 1.83×    | 11.70 ±0.30                | 10,922                   |

**8192 keys**


| Map                 | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| hwire_table (8N)    | 115.282             | 1.00×    | 13.50 ±0.22                | Baseline                 |
| hwire_table (4N)    | 120.920             | 1.05×    | 16.03 ±0.08                | No crossover             |
| hwire_table (2N)    | 147.755             | 1.28×    | 25.92 ±0.10                | No crossover             |
| khashl †            | 154.226             | 1.34×    | 27.47 ±1.17                | No crossover             |
| CC                  | 185.749             | 1.61×    | 18.11 ±0.07                | No crossover             |
| absl::flat_hash_map | 195.486             | 1.70×    | 15.97 ±0.27                | No crossover             |


## Case-Sensitive Allocated Growth

Exact byte comparisons. Grow from an initial reservation of 32 keys. hwire_table links another segment and moves no pair, and its searches visit the segments in turn; the other maps move and rehash their pairs into larger storage. Build includes initial allocation, initialization, insertion and expansion work, including ordinary heap allocations and any copying or rehashing.

Cleanup runs outside all timed intervals.


### Key Count Overview

Mean times from the sections below.

**Insert (ns/key)**


| Map                 | 256 keys | 512 keys | 1024 keys | 8192 keys |
| ------------------- | -------- | -------- | --------- | --------- |
| absl::flat_hash_map | 37.95    | 40.44    | 42.12     | 89.07     |
| CC                  | 33.24    | 40.95    | 54.07     | 119.59    |
| hwire_table (2N)    | 9.95     | 10.63    | 11.78     | 16.46     |
| hwire_table (4N)    | 9.91     | 10.39    | 11.05     | 13.46     |
| hwire_table (8N)    | 9.81     | 10.54    | 11.10     | 13.01     |
| khashl              | 27.18    | 31.89    | 46.35     | 64.24     |

**Hit (ns/lookup)**


| Map                 | 256 keys | 512 keys | 1024 keys | 8192 keys |
| ------------------- | -------- | -------- | --------- | --------- |
| absl::flat_hash_map | 15.42    | 16.20    | 16.60     | 27.50     |
| CC                  | 12.88    | 13.67    | 15.12     | 27.07     |
| hwire_table (2N)    | 15.36    | 20.63    | 51.53     | 107.74    |
| hwire_table (4N)    | 12.32    | 15.11    | 25.17     | 68.75     |
| hwire_table (8N)    | 11.89    | 14.61    | 19.97     | 49.24     |
| khashl              | 12.81    | 14.45    | 16.18     | 28.82     |

**Miss (ns/lookup)**


| Map                 | 256 keys | 512 keys | 1024 keys | 8192 keys |
| ------------------- | -------- | -------- | --------- | --------- |
| absl::flat_hash_map | 9.14     | 9.68     | 10.36     | 15.23     |
| CC                  | 7.80     | 8.54     | 10.21     | 18.37     |
| hwire_table (2N)    | 15.45    | 22.54    | 61.35     | 110.39    |
| hwire_table (4N)    | 10.42    | 12.40    | 22.62     | 59.72     |
| hwire_table (8N)    | 8.89     | 10.97    | 14.68     | 38.16     |
| khashl              | 8.11     | 9.41     | 11.29     | 25.29     |


### Memory

Final live container/storage bytes; borrowed key/value contents and allocator metadata are excluded.

**256 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor | Extensions |
| ------------------- | -------------- | -------- | --------- | ---------------- | ---------- |
| hwire_table (2N)    | 11584          | 1.00×    | 45.25     | 50.00%           | 3          |
| hwire_table (4N)    | 12608          | 1.09×    | 49.25     | 25.00%           | 3          |
| hwire_table (8N)    | 14656          | 1.27×    | 57.25     | 12.50%           | 3          |
| absl::flat_hash_map | 25096          | 2.17×    | 98.03     | 50.10%           | 3          |
| khashl              | 28784          | 2.48×    | 112.44    | 50.00%           | 3          |
| CC                  | 29760          | 2.57×    | 116.25    | 50.00%           | 3          |

**512 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor | Extensions |
| ------------------- | -------------- | -------- | --------- | ---------------- | ---------- |
| hwire_table (2N)    | 22928          | 1.00×    | 44.78     | 50.00%           | 4          |
| hwire_table (4N)    | 24976          | 1.09×    | 48.78     | 25.00%           | 4          |
| hwire_table (8N)    | 29072          | 1.27×    | 56.78     | 12.50%           | 4          |
| absl::flat_hash_map | 50184          | 2.19×    | 98.02     | 50.05%           | 4          |
| khashl              | 57520          | 2.51×    | 112.34    | 50.00%           | 4          |
| CC                  | 59456          | 2.59×    | 116.12    | 50.00%           | 4          |

**1024 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor | Extensions |
| ------------------- | -------------- | -------- | --------- | ---------------- | ---------- |
| hwire_table (2N)    | 45536          | 1.00×    | 44.47     | 50.00%           | 5          |
| hwire_table (4N)    | 49632          | 1.09×    | 48.47     | 25.00%           | 5          |
| hwire_table (8N)    | 57824          | 1.27×    | 56.47     | 12.50%           | 5          |
| absl::flat_hash_map | 100360         | 2.20×    | 98.01     | 50.02%           | 5          |
| khashl              | 114992         | 2.53×    | 112.30    | 50.00%           | 5          |
| CC                  | 118848         | 2.61×    | 116.06    | 50.00%           | 5          |

**8192 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor | Extensions |
| ------------------- | -------------- | -------- | --------- | ---------------- | ---------- |
| hwire_table (2N)    | 361168         | 1.00×    | 44.09     | 50.00%           | 8          |
| hwire_table (4N)    | 393936         | 1.09×    | 48.09     | 25.00%           | 8          |
| hwire_table (8N)    | 459472         | 1.27×    | 56.09     | 12.50%           | 8          |
| absl::flat_hash_map | 802824         | 2.22×    | 98.00     | 50.00%           | 8          |
| khashl              | 919600         | 2.55×    | 112.26    | 50.00%           | 8          |
| CC                  | 950336         | 2.63×    | 116.01    | 50.00%           | 8          |


### Build

Initial acquisition and initialization plus all insertions; any expansion is included.

**256 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | -------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 2529.28 ±9.58        | 1.00×    | 0.40   | 20      | 0.53% |
| hwire_table (2N)    | 2566.68 ±16.80       | 1.01×    | 0.39   | 20      | 0.92% |
| hwire_table (4N)    | 2567.03 ±18.57       | 1.01×    | 0.39   | 20      | 1.01% |
| khashl              | 7233.08 ±240.81      | 2.86×    | 0.14   | 100     | 1.89% |
| CC                  | 8625.07 ±42.96       | 3.41×    | 0.12   | 20      | 0.70% |
| absl::flat_hash_map | 9795.09 ±82.85       | 3.87×    | 0.10   | 20      | 1.18% |

**512 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | -------------------- | -------- | ------ | ------- | ----- |
| hwire_table (4N)    | 5337.30 ±25.33       | 1.00×    | 0.19   | 20      | 0.66% |
| hwire_table (8N)    | 5458.85 ±128.04      | 1.02×    | 0.18   | 60      | 1.74% |
| hwire_table (2N)    | 5509.70 ±22.69       | 1.03×    | 0.18   | 20      | 0.58% |
| khashl              | 16837.73 ±146.40     | 3.15×    | 0.06   | 20      | 1.22% |
| absl::flat_hash_map | 20800.03 ±293.30     | 3.90×    | 0.05   | 20      | 1.97% |
| CC                  | 21348.30 ±178.54     | 4.00×    | 0.05   | 20      | 1.17% |

**1024 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | -------------------- | -------- | ------ | ------- | ----- |
| hwire_table (4N)    | 11347.15 ±29.15      | 1.00×    | 0.09   | 20      | 0.36% |
| hwire_table (8N)    | 11369.82 ±273.89     | 1.00×    | 0.09   | 50      | 1.98% |
| hwire_table (2N)    | 11861.06 ±49.03      | 1.05×    | 0.08   | 20      | 0.58% |
| absl::flat_hash_map | 43484.83 ±570.30     | 3.83×    | 0.02   | 20      | 1.83% |
| khashl              | 48521.80 ±793.74     | 4.28×    | 0.02   | 30      | 1.79% |
| CC                  | 56238.21 ±622.97     | 4.96×    | 0.02   | 20      | 1.55% |

**8192 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | -------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 104523.97 ±575.64    | 1.00×    | 0.01   | 20      | 0.77% |
| hwire_table (4N)    | 110364.81 ±268.57    | 1.06×    | 0.01   | 20      | 0.34% |
| hwire_table (2N)    | 135473.79 ±3631.00   | 1.30×    | 0.01   | 70      | 1.83% |
| khashl              | 525132.62 ±3107.76   | 5.02×    | 0.00   | 20      | 0.83% |
| absl::flat_hash_map | 730047.50 ±22305.73  | 6.98×    | 0.00   | 90      | 1.83% |
| CC                  | 974792.80 ±8147.58   | 9.33×    | 0.00   | 20      | 1.17% |


### Insert

Insertions only; initial setup is excluded and insertion-triggered expansion is included.

**256 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 9.81 ±0.05         | 1.00×    | 101.94 | 20      | 0.78% |
| hwire_table (4N)    | 9.91 ±0.03         | 1.01×    | 100.91 | 20      | 0.36% |
| hwire_table (2N)    | 9.95 ±0.05         | 1.01×    | 100.50 | 20      | 0.76% |
| khashl              | 27.18 ±0.59        | 2.77×    | 36.79  | 50      | 1.77% |
| CC                  | 33.24 ±0.23        | 3.39×    | 30.08  | 20      | 0.98% |
| absl::flat_hash_map | 37.95 ±0.07        | 3.87×    | 26.35  | 20      | 0.25% |

**512 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| hwire_table (4N)    | 10.39 ±0.03        | 1.00×    | 96.25  | 20      | 0.47% |
| hwire_table (8N)    | 10.54 ±0.04        | 1.01×    | 94.88  | 20      | 0.58% |
| hwire_table (2N)    | 10.63 ±0.29        | 1.02×    | 94.07  | 80      | 1.77% |
| khashl              | 31.89 ±0.33        | 3.07×    | 31.36  | 20      | 1.46% |
| absl::flat_hash_map | 40.44 ±0.30        | 3.89×    | 24.73  | 20      | 1.05% |
| CC                  | 40.95 ±0.25        | 3.94×    | 24.42  | 20      | 0.84% |

**1024 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | ------------------ | -------- | ------ | ------- | ------------- |
| hwire_table (4N)    | 11.05 ±0.04        | 1.00×    | 90.50  | 20      | 0.47%         |
| hwire_table (8N)    | 11.10 ±0.14        | 1.00×    | 90.09  | 20      | 1.70%         |
| hwire_table (2N)    | 11.78 ±0.78        | 1.07×    | 84.89  | 100     | 3.74% (unmet) |
| absl::flat_hash_map | 42.12 ±0.44        | 3.81×    | 23.74  | 20      | 1.46%         |
| khashl              | 46.35 ±0.31        | 4.19×    | 21.57  | 20      | 0.94%         |
| CC                  | 54.07 ±0.17        | 4.89×    | 18.49  | 20      | 0.44%         |

**8192 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 13.01 ±0.37        | 1.00×    | 76.86  | 70      | 1.93% |
| hwire_table (4N)    | 13.46 ±0.05        | 1.03×    | 74.29  | 20      | 0.49% |
| hwire_table (2N)    | 16.46 ±0.06        | 1.27×    | 60.75  | 20      | 0.52% |
| khashl              | 64.24 ±0.25        | 4.94×    | 15.57  | 20      | 0.54% |
| absl::flat_hash_map | 89.07 ±2.80        | 6.85×    | 11.23  | 90      | 1.88% |
| CC                  | 119.59 ±2.33       | 9.19×    | 8.36   | 40      | 1.81% |


### Hit

Successful searches in the fully populated map, with equal frequency for each selected key.

**256 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | --------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 11.89 ±0.19           | 1.00×    | 84.10  | 30      | 1.76% |
| hwire_table (4N)    | 12.32 ±0.11           | 1.04×    | 81.17  | 20      | 1.30% |
| khashl              | 12.81 ±0.06           | 1.08×    | 78.06  | 20      | 0.61% |
| CC                  | 12.88 ±0.06           | 1.08×    | 77.64  | 20      | 0.63% |
| hwire_table (2N)    | 15.36 ±0.20           | 1.29×    | 65.10  | 20      | 1.81% |
| absl::flat_hash_map | 15.42 ±0.21           | 1.30×    | 64.85  | 30      | 1.48% |

**512 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| CC                  | 13.67 ±0.05           | 1.00×    | 73.15  | 20      | 0.52%         |
| khashl              | 14.45 ±0.13           | 1.06×    | 69.20  | 20      | 1.26%         |
| hwire_table (8N)    | 14.61 ±0.17           | 1.07×    | 68.45  | 20      | 1.66%         |
| hwire_table (4N)    | 15.11 ±0.62           | 1.11×    | 66.18  | 100     | 2.33% (unmet) |
| absl::flat_hash_map | 16.20 ±0.21           | 1.19×    | 61.73  | 30      | 1.43%         |
| hwire_table (2N)    | 20.63 ±1.06           | 1.51×    | 48.47  | 100     | 2.91% (unmet) |

**1024 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| CC                  | 15.12 ±0.04           | 1.00×    | 66.14  | 20      | 0.41%         |
| khashl              | 16.18 ±0.42           | 1.07×    | 61.80  | 70      | 1.76%         |
| absl::flat_hash_map | 16.60 ±0.28           | 1.10×    | 60.24  | 40      | 1.59%         |
| hwire_table (8N)    | 19.97 ±0.76           | 1.32×    | 50.08  | 100     | 2.17% (unmet) |
| hwire_table (4N)    | 25.17 ±1.30           | 1.66×    | 39.73  | 100     | 2.94% (unmet) |
| hwire_table (2N)    | 51.53 ±1.42           | 3.41×    | 19.41  | 70      | 1.89%         |

**8192 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| CC                  | 27.07 ±0.20           | 1.00×    | 36.94  | 20      | 1.01%         |
| absl::flat_hash_map | 27.50 ±0.58           | 1.02×    | 36.36  | 50      | 1.74%         |
| khashl              | 28.82 ±2.45           | 1.06×    | 34.70  | 100     | 4.81% (unmet) |
| hwire_table (8N)    | 49.24 ±2.92           | 1.82×    | 20.31  | 100     | 3.37% (unmet) |
| hwire_table (4N)    | 68.75 ±1.21           | 2.54×    | 14.55  | 40      | 1.63%         |
| hwire_table (2N)    | 107.74 ±2.17          | 3.98×    | 9.28   | 50      | 1.65%         |


### Miss

Unsuccessful searches in the fully populated map using the prepared miss keys.

**256 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| CC                  | 7.80 ±0.13            | 1.00×    | 128.21 | 30      | 1.83%         |
| khashl              | 8.11 ±0.14            | 1.04×    | 123.30 | 30      | 1.95%         |
| hwire_table (8N)    | 8.89 ±0.07            | 1.14×    | 112.49 | 20      | 1.04%         |
| absl::flat_hash_map | 9.14 ±0.07            | 1.17×    | 109.41 | 20      | 1.12%         |
| hwire_table (4N)    | 10.42 ±0.12           | 1.34×    | 95.97  | 20      | 1.57%         |
| hwire_table (2N)    | 15.45 ±0.55           | 1.98×    | 64.72  | 100     | 2.02% (unmet) |

**512 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| CC                  | 8.54 ±0.06            | 1.00×    | 117.10 | 20      | 1.05%         |
| khashl              | 9.41 ±0.23            | 1.10×    | 106.27 | 60      | 1.79%         |
| absl::flat_hash_map | 9.68 ±0.15            | 1.13×    | 103.31 | 30      | 1.68%         |
| hwire_table (8N)    | 10.97 ±0.08           | 1.28×    | 91.16  | 20      | 1.01%         |
| hwire_table (4N)    | 12.40 ±0.82           | 1.45×    | 80.65  | 100     | 3.74% (unmet) |
| hwire_table (2N)    | 22.54 ±2.32           | 2.64×    | 44.37  | 100     | 5.83% (unmet) |

**1024 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| CC                  | 10.21 ±0.11           | 1.00×    | 97.94  | 20      | 1.47%         |
| absl::flat_hash_map | 10.36 ±0.05           | 1.01×    | 96.53  | 20      | 0.69%         |
| khashl              | 11.29 ±0.35           | 1.11×    | 88.57  | 80      | 1.99%         |
| hwire_table (8N)    | 14.68 ±0.41           | 1.44×    | 68.12  | 70      | 1.92%         |
| hwire_table (4N)    | 22.62 ±0.80           | 2.22×    | 44.21  | 100     | 2.01% (unmet) |
| hwire_table (2N)    | 61.35 ±0.47           | 6.01×    | 16.30  | 20      | 1.07%         |

**8192 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| absl::flat_hash_map | 15.23 ±0.71           | 1.00×    | 65.66  | 100     | 2.66% (unmet) |
| CC                  | 18.37 ±0.30           | 1.21×    | 54.44  | 30      | 1.79%         |
| khashl              | 25.29 ±0.12           | 1.66×    | 39.54  | 20      | 0.64%         |
| hwire_table (8N)    | 38.16 ±1.09           | 2.51×    | 26.21  | 80      | 1.83%         |
| hwire_table (4N)    | 59.72 ±0.26           | 3.92×    | 16.74  | 20      | 0.61%         |
| hwire_table (2N)    | 110.39 ±2.77          | 7.25×    | 9.06   | 60      | 1.86%         |


### First Lookup Cost and Break-even

Estimate the total time to build and populate a map and perform its first key lookup. Each table shows that total, the per-lookup cost, and how many lookups are needed for faster searches to recover a higher construction cost.

Totals use the displayed means: `Build + Q × lookup mean`. Hit and Miss are shown separately; for hit fraction p, the combined estimate is `Build + Q × (p × hit + (1 − p) × miss)`. Lookup costs are measured on a fully populated warm map; the first-lookup total is estimated, not timed immediately after construction.

Each table uses the fastest Build + 1 lookup as its baseline. The crossover is the first integer Q that beats that baseline; No crossover means it cannot overtake under this model. † marks an input with unmet Target RCIW; small timing differences make crossover estimates uncertain.


#### Build + Hit

**256 keys**


| Map                 | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| hwire_table (8N)    | 2.541              | 1.00×    | 11.89 ±0.19               | Baseline                 |
| hwire_table (4N)    | 2.579              | 1.02×    | 12.32 ±0.11               | No crossover             |
| hwire_table (2N)    | 2.582              | 1.02×    | 15.36 ±0.20               | No crossover             |
| khashl              | 7.246              | 2.85×    | 12.81 ±0.06               | No crossover             |
| CC                  | 8.638              | 3.40×    | 12.88 ±0.06               | No crossover             |
| absl::flat_hash_map | 9.811              | 3.86×    | 15.42 ±0.21               | No crossover             |

**512 keys**


| Map                 | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| hwire_table (4N) †  | 5.352              | 1.00×    | 15.11 ±0.62               | Baseline                 |
| hwire_table (8N)    | 5.473              | 1.02×    | 14.61 ±0.17               | 244                      |
| hwire_table (2N) †  | 5.530              | 1.03×    | 20.63 ±1.06               | No crossover             |
| khashl              | 16.852             | 3.15×    | 14.45 ±0.13               | 17,425                   |
| absl::flat_hash_map | 20.816             | 3.89×    | 16.20 ±0.21               | No crossover             |
| CC                  | 21.362             | 3.99×    | 13.67 ±0.05               | 11,119                   |

**1024 keys**


| Map                 | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| hwire_table (4N) †  | 11.372             | 1.00×    | 25.17 ±1.30               | Baseline                 |
| hwire_table (8N) †  | 11.390             | 1.00×    | 19.97 ±0.76               | 5                        |
| hwire_table (2N)    | 11.913             | 1.05×    | 51.53 ±1.42               | No crossover             |
| absl::flat_hash_map | 43.501             | 3.83×    | 16.60 ±0.28               | 3,751                    |
| khashl              | 48.538             | 4.27×    | 16.18 ±0.42               | 4,136                    |
| CC                  | 56.253             | 4.95×    | 15.12 ±0.04               | 4,467                    |

**8192 keys**


| Map                 | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| hwire_table (8N) †  | 104.573            | 1.00×    | 49.24 ±2.92               | Baseline                 |
| hwire_table (4N)    | 110.434            | 1.06×    | 68.75 ±1.21               | No crossover             |
| hwire_table (2N)    | 135.582            | 1.30×    | 107.74 ±2.17              | No crossover             |
| khashl †            | 525.161            | 5.02×    | 28.82 ±2.45               | 20,598                   |
| absl::flat_hash_map | 730.075            | 6.98×    | 27.50 ±0.58               | 28,773                   |
| CC                  | 974.820            | 9.32×    | 27.07 ±0.20               | 39,255                   |


#### Build + Miss

**256 keys**


| Map                 | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| hwire_table (8N)    | 2.538               | 1.00×    | 8.89 ±0.07                 | Baseline                 |
| hwire_table (4N)    | 2.577               | 1.02×    | 10.42 ±0.12                | No crossover             |
| hwire_table (2N) †  | 2.582               | 1.02×    | 15.45 ±0.55                | No crossover             |
| khashl              | 7.241               | 2.85×    | 8.11 ±0.14                 | 6,031                    |
| CC                  | 8.633               | 3.40×    | 7.80 ±0.13                 | 5,593                    |
| absl::flat_hash_map | 9.804               | 3.86×    | 9.14 ±0.07                 | No crossover             |

**512 keys**


| Map                 | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| hwire_table (4N) †  | 5.350               | 1.00×    | 12.40 ±0.82                | Baseline                 |
| hwire_table (8N)    | 5.470               | 1.02×    | 10.97 ±0.08                | 86                       |
| hwire_table (2N) †  | 5.532               | 1.03×    | 22.54 ±2.32                | No crossover             |
| khashl              | 16.847              | 3.15×    | 9.41 ±0.23                 | 3,847                    |
| absl::flat_hash_map | 20.810              | 3.89×    | 9.68 ±0.15                 | 5,685                    |
| CC                  | 21.357              | 3.99×    | 8.54 ±0.06                 | 4,148                    |

**1024 keys**


| Map                 | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| hwire_table (4N) †  | 11.370              | 1.00×    | 22.62 ±0.80                | Baseline                 |
| hwire_table (8N)    | 11.384              | 1.00×    | 14.68 ±0.41                | 3                        |
| hwire_table (2N)    | 11.922              | 1.05×    | 61.35 ±0.47                | No crossover             |
| absl::flat_hash_map | 43.495              | 3.83×    | 10.36 ±0.05                | 2,622                    |
| khashl              | 48.533              | 4.27×    | 11.29 ±0.35                | 3,282                    |
| CC                  | 56.248              | 4.95×    | 10.21 ±0.11                | 3,618                    |

**8192 keys**


| Map                   | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| --------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| hwire_table (8N)      | 104.562             | 1.00×    | 38.16 ±1.09                | Baseline                 |
| hwire_table (4N)      | 110.425             | 1.06×    | 59.72 ±0.26                | No crossover             |
| hwire_table (2N)      | 135.584             | 1.30×    | 110.39 ±2.77               | No crossover             |
| khashl                | 525.158             | 5.02×    | 25.29 ±0.12                | 32,682                   |
| absl::flat_hash_map † | 730.063             | 6.98×    | 15.23 ±0.71                | 27,280                   |
| CC                    | 974.811             | 9.32×    | 18.37 ±0.30                | 43,976                   |


## Case-Insensitive Allocated Growth

ASCII case-insensitive comparisons. Grow from an initial reservation of 32 keys. hwire_table links another segment and moves no pair, and its searches visit the segments in turn; the other maps move and rehash their pairs into larger storage. Build includes initial allocation, initialization, insertion and expansion work, including ordinary heap allocations and any copying or rehashing.

Cleanup runs outside all timed intervals.


### Key Count Overview

Mean times from the sections below.

**Insert (ns/key)**


| Map                 | 256 keys | 512 keys | 1024 keys | 8192 keys |
| ------------------- | -------- | -------- | --------- | --------- |
| absl::flat_hash_map | 37.98    | 40.79    | 42.97     | 90.90     |
| CC                  | 36.60    | 43.01    | 56.04     | 122.21    |
| hwire_table (2N)    | 12.16    | 12.98    | 13.78     | 17.58     |
| hwire_table (4N)    | 12.07    | 12.61    | 12.90     | 14.83     |
| hwire_table (8N)    | 12.05    | 12.44    | 12.57     | 14.19     |
| khashl              | 32.19    | 37.12    | 51.23     | 69.34     |

**Hit (ns/lookup)**


| Map                 | 256 keys | 512 keys | 1024 keys | 8192 keys |
| ------------------- | -------- | -------- | --------- | --------- |
| absl::flat_hash_map | 23.19    | 23.81    | 25.32     | 46.26     |
| CC                  | 21.07    | 21.61    | 23.86     | 47.58     |
| hwire_table (2N)    | 26.90    | 36.01    | 74.17     | 131.51    |
| hwire_table (4N)    | 23.08    | 26.05    | 43.55     | 88.18     |
| hwire_table (8N)    | 22.41    | 25.55    | 34.15     | 70.37     |
| khashl              | 21.18    | 22.41    | 25.31     | 46.81     |

**Miss (ns/lookup)**


| Map                 | 256 keys | 512 keys | 1024 keys | 8192 keys |
| ------------------- | -------- | -------- | --------- | --------- |
| absl::flat_hash_map | 10.31    | 10.99    | 11.57     | 16.56     |
| CC                  | 8.28     | 8.82     | 10.45     | 19.98     |
| hwire_table (2N)    | 21.19    | 32.74    | 68.89     | 119.50    |
| hwire_table (4N)    | 12.72    | 14.79    | 23.42     | 62.85     |
| hwire_table (8N)    | 11.42    | 13.60    | 17.31     | 40.87     |
| khashl              | 10.83    | 11.20    | 12.11     | 26.99     |


### Memory

Final live container/storage bytes; borrowed key/value contents and allocator metadata are excluded.

**256 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor | Extensions |
| ------------------- | -------------- | -------- | --------- | ---------------- | ---------- |
| hwire_table (2N)    | 11584          | 1.00×    | 45.25     | 50.00%           | 3          |
| hwire_table (4N)    | 12608          | 1.09×    | 49.25     | 25.00%           | 3          |
| hwire_table (8N)    | 14656          | 1.27×    | 57.25     | 12.50%           | 3          |
| absl::flat_hash_map | 25096          | 2.17×    | 98.03     | 50.10%           | 3          |
| khashl              | 28784          | 2.48×    | 112.44    | 50.00%           | 3          |
| CC                  | 29760          | 2.57×    | 116.25    | 50.00%           | 3          |

**512 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor | Extensions |
| ------------------- | -------------- | -------- | --------- | ---------------- | ---------- |
| hwire_table (2N)    | 22928          | 1.00×    | 44.78     | 50.00%           | 4          |
| hwire_table (4N)    | 24976          | 1.09×    | 48.78     | 25.00%           | 4          |
| hwire_table (8N)    | 29072          | 1.27×    | 56.78     | 12.50%           | 4          |
| absl::flat_hash_map | 50184          | 2.19×    | 98.02     | 50.05%           | 4          |
| khashl              | 57520          | 2.51×    | 112.34    | 50.00%           | 4          |
| CC                  | 59456          | 2.59×    | 116.12    | 50.00%           | 4          |

**1024 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor | Extensions |
| ------------------- | -------------- | -------- | --------- | ---------------- | ---------- |
| hwire_table (2N)    | 45536          | 1.00×    | 44.47     | 50.00%           | 5          |
| hwire_table (4N)    | 49632          | 1.09×    | 48.47     | 25.00%           | 5          |
| hwire_table (8N)    | 57824          | 1.27×    | 56.47     | 12.50%           | 5          |
| absl::flat_hash_map | 100360         | 2.20×    | 98.01     | 50.02%           | 5          |
| khashl              | 114992         | 2.53×    | 112.30    | 50.00%           | 5          |
| CC                  | 118848         | 2.61×    | 116.06    | 50.00%           | 5          |

**8192 keys**


| Map                 | Memory (bytes) | Relative | Bytes/key | Slot load factor | Extensions |
| ------------------- | -------------- | -------- | --------- | ---------------- | ---------- |
| hwire_table (2N)    | 361168         | 1.00×    | 44.09     | 50.00%           | 8          |
| hwire_table (4N)    | 393936         | 1.09×    | 48.09     | 25.00%           | 8          |
| hwire_table (8N)    | 459472         | 1.27×    | 56.09     | 12.50%           | 8          |
| absl::flat_hash_map | 802824         | 2.22×    | 98.00     | 50.00%           | 8          |
| khashl              | 919600         | 2.55×    | 112.26    | 50.00%           | 8          |
| CC                  | 950336         | 2.63×    | 116.01    | 50.00%           | 8          |


### Build

Initial acquisition and initialization plus all insertions; any expansion is included.

**256 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | -------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 3114.51 ±17.99       | 1.00×    | 0.32   | 20      | 0.81% |
| hwire_table (4N)    | 3124.25 ±71.32       | 1.00×    | 0.32   | 60      | 1.70% |
| hwire_table (2N)    | 3132.39 ±14.68       | 1.01×    | 0.32   | 20      | 0.66% |
| khashl              | 8341.83 ±108.29      | 2.68×    | 0.12   | 30      | 1.42% |
| CC                  | 9545.91 ±55.77       | 3.06×    | 0.10   | 20      | 0.82% |
| absl::flat_hash_map | 9811.22 ±112.79      | 3.15×    | 0.10   | 20      | 1.61% |

**512 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | -------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 6435.46 ±196.91      | 1.00×    | 0.16   | 90      | 1.83% |
| hwire_table (4N)    | 6504.84 ±81.11       | 1.01×    | 0.15   | 20      | 1.74% |
| hwire_table (2N)    | 6695.22 ±21.51       | 1.04×    | 0.15   | 20      | 0.45% |
| khashl              | 19507.70 ±152.22     | 3.03×    | 0.05   | 20      | 1.09% |
| absl::flat_hash_map | 20934.12 ±306.02     | 3.25×    | 0.05   | 30      | 1.60% |
| CC                  | 22347.30 ±350.42     | 3.47×    | 0.04   | 30      | 1.72% |

**1024 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | -------------------- | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 12969.68 ±328.93     | 1.00×    | 0.08   | 60      | 1.89% |
| hwire_table (4N)    | 13208.29 ±53.07      | 1.02×    | 0.08   | 20      | 0.56% |
| hwire_table (2N)    | 13570.91 ±313.42     | 1.05×    | 0.07   | 60      | 1.72% |
| absl::flat_hash_map | 44458.41 ±405.54     | 3.43×    | 0.02   | 20      | 1.28% |
| khashl              | 53197.64 ±405.58     | 4.10×    | 0.02   | 20      | 1.07% |
| CC                  | 58035.84 ±511.63     | 4.47×    | 0.02   | 20      | 1.23% |

**8192 keys**


| Map                 | Mean ± SD (ns/table) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | -------------------- | -------- | ------ | ------- | ------------- |
| hwire_table (8N)    | 116122.57 ±5025.56   | 1.00×    | 0.01   | 100     | 2.45% (unmet) |
| hwire_table (4N)    | 121571.84 ±2066.85   | 1.05×    | 0.01   | 30      | 1.86%         |
| hwire_table (2N)    | 144663.35 ±3732.66   | 1.25×    | 0.01   | 60      | 1.92%         |
| khashl              | 564247.42 ±4466.97   | 4.86×    | 0.00   | 20      | 1.11%         |
| absl::flat_hash_map | 742503.94 ±15902.27  | 6.39×    | 0.00   | 50      | 1.76%         |
| CC                  | 1001959.30 ±8322.72  | 8.63×    | 0.00   | 20      | 1.16%         |


### Insert

Insertions only; initial setup is excluded and insertion-triggered expansion is included.

**256 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 12.05 ±0.05        | 1.00×    | 82.99  | 20      | 0.58% |
| hwire_table (4N)    | 12.07 ±0.04        | 1.00×    | 82.85  | 20      | 0.45% |
| hwire_table (2N)    | 12.16 ±0.05        | 1.01×    | 82.24  | 20      | 0.57% |
| khashl              | 32.19 ±0.59        | 2.67×    | 31.07  | 30      | 1.99% |
| CC                  | 36.60 ±0.16        | 3.04×    | 27.32  | 20      | 0.60% |
| absl::flat_hash_map | 37.98 ±0.35        | 3.15×    | 26.33  | 20      | 1.30% |

**512 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| hwire_table (8N)    | 12.44 ±0.33        | 1.00×    | 80.39  | 60      | 1.97% |
| hwire_table (4N)    | 12.61 ±0.05        | 1.01×    | 79.30  | 20      | 0.51% |
| hwire_table (2N)    | 12.98 ±0.03        | 1.04×    | 77.04  | 20      | 0.37% |
| khashl              | 37.12 ±0.28        | 2.98×    | 26.94  | 20      | 1.05% |
| absl::flat_hash_map | 40.79 ±0.51        | 3.28×    | 24.52  | 30      | 1.37% |
| CC                  | 43.01 ±0.26        | 3.46×    | 23.25  | 20      | 0.85% |

**1024 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | ------------------ | -------- | ------ | ------- | ------------- |
| hwire_table (8N)    | 12.57 ±0.05        | 1.00×    | 79.55  | 20      | 0.59%         |
| hwire_table (4N)    | 12.90 ±0.05        | 1.03×    | 77.52  | 20      | 0.49%         |
| hwire_table (2N)    | 13.78 ±1.24        | 1.10×    | 72.57  | 100     | 5.08% (unmet) |
| absl::flat_hash_map | 42.97 ±0.38        | 3.42×    | 23.27  | 20      | 1.23%         |
| khashl              | 51.23 ±0.25        | 4.08×    | 19.52  | 20      | 0.69%         |
| CC                  | 56.04 ±0.23        | 4.46×    | 17.84  | 20      | 0.59%         |

**8192 keys**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | ------------------ | -------- | ------ | ------- | ------------- |
| hwire_table (8N)    | 14.19 ±0.36        | 1.00×    | 70.47  | 60      | 1.88%         |
| hwire_table (4N)    | 14.83 ±0.16        | 1.05×    | 67.43  | 20      | 1.55%         |
| hwire_table (2N)    | 17.58 ±0.22        | 1.24×    | 56.88  | 30      | 1.36%         |
| khashl              | 69.34 ±2.65        | 4.89×    | 14.42  | 100     | 2.17% (unmet) |
| absl::flat_hash_map | 90.90 ±2.75        | 6.41×    | 11.00  | 80      | 1.93%         |
| CC                  | 122.21 ±1.30       | 8.61×    | 8.18   | 20      | 1.49%         |


### Hit

Successful searches in the fully populated map, with equal frequency for each selected key.

**256 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | --------------------- | -------- | ------ | ------- | ----- |
| CC                  | 21.07 ±0.14           | 1.00×    | 47.46  | 20      | 0.93% |
| khashl              | 21.18 ±0.65           | 1.01×    | 47.21  | 80      | 1.96% |
| hwire_table (8N)    | 22.41 ±0.17           | 1.06×    | 44.62  | 20      | 1.06% |
| hwire_table (4N)    | 23.08 ±0.77           | 1.10×    | 43.33  | 90      | 1.99% |
| absl::flat_hash_map | 23.19 ±0.13           | 1.10×    | 43.12  | 20      | 0.81% |
| hwire_table (2N)    | 26.90 ±0.60           | 1.28×    | 37.17  | 50      | 1.84% |

**512 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| CC                  | 21.61 ±0.15           | 1.00×    | 46.27  | 20      | 1.00%         |
| khashl              | 22.41 ±0.82           | 1.04×    | 44.62  | 100     | 2.08% (unmet) |
| absl::flat_hash_map | 23.81 ±0.65           | 1.10×    | 42.00  | 70      | 1.88%         |
| hwire_table (8N)    | 25.55 ±0.21           | 1.18×    | 39.14  | 20      | 1.13%         |
| hwire_table (4N)    | 26.05 ±1.23           | 1.21×    | 38.39  | 100     | 2.68% (unmet) |
| hwire_table (2N)    | 36.01 ±2.47           | 1.67×    | 27.77  | 100     | 3.88% (unmet) |

**1024 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | --------------------- | -------- | ------ | ------- | ----- |
| CC                  | 23.86 ±0.18           | 1.00×    | 41.91  | 20      | 1.07% |
| khashl              | 25.31 ±0.23           | 1.06×    | 39.51  | 20      | 1.26% |
| absl::flat_hash_map | 25.32 ±0.43           | 1.06×    | 39.49  | 30      | 1.87% |
| hwire_table (8N)    | 34.15 ±0.29           | 1.43×    | 29.28  | 20      | 1.19% |
| hwire_table (4N)    | 43.55 ±0.47           | 1.83×    | 22.96  | 20      | 1.51% |
| hwire_table (2N)    | 74.17 ±0.54           | 3.11×    | 13.48  | 20      | 1.01% |

**8192 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| absl::flat_hash_map | 46.26 ±1.67           | 1.00×    | 21.62  | 100     | 2.05% (unmet) |
| khashl              | 46.81 ±4.27           | 1.01×    | 21.36  | 100     | 5.17% (unmet) |
| CC                  | 47.58 ±0.63           | 1.03×    | 21.02  | 20      | 1.84%         |
| hwire_table (8N)    | 70.37 ±0.41           | 1.52×    | 14.21  | 20      | 0.82%         |
| hwire_table (4N)    | 88.18 ±0.50           | 1.91×    | 11.34  | 20      | 0.80%         |
| hwire_table (2N)    | 131.51 ±6.35          | 2.84×    | 7.60   | 100     | 2.74% (unmet) |


### Miss

Unsuccessful searches in the fully populated map using the prepared miss keys.

**256 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| CC                  | 8.28 ±0.08            | 1.00×    | 120.77 | 20      | 1.28%         |
| absl::flat_hash_map | 10.31 ±0.37           | 1.25×    | 96.99  | 100     | 2.04% (unmet) |
| khashl              | 10.83 ±0.14           | 1.31×    | 92.34  | 20      | 1.84%         |
| hwire_table (8N)    | 11.42 ±0.05           | 1.38×    | 87.57  | 20      | 0.65%         |
| hwire_table (4N)    | 12.72 ±0.11           | 1.54×    | 78.62  | 20      | 1.17%         |
| hwire_table (2N)    | 21.19 ±0.28           | 2.56×    | 47.19  | 20      | 1.87%         |

**512 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| CC                  | 8.82 ±0.05            | 1.00×    | 113.38 | 20      | 0.86%         |
| absl::flat_hash_map | 10.99 ±0.11           | 1.25×    | 90.99  | 20      | 1.45%         |
| khashl              | 11.20 ±0.47           | 1.27×    | 89.29  | 100     | 2.37% (unmet) |
| hwire_table (8N)    | 13.60 ±0.19           | 1.54×    | 73.53  | 20      | 1.96%         |
| hwire_table (4N)    | 14.79 ±0.45           | 1.68×    | 67.61  | 80      | 1.92%         |
| hwire_table (2N)    | 32.74 ±2.24           | 3.71×    | 30.54  | 100     | 3.89% (unmet) |

**1024 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| CC                  | 10.45 ±0.06           | 1.00×    | 95.69  | 20      | 0.82%         |
| absl::flat_hash_map | 11.57 ±0.09           | 1.11×    | 86.43  | 20      | 1.11%         |
| khashl              | 12.11 ±0.31           | 1.16×    | 82.58  | 60      | 1.91%         |
| hwire_table (8N)    | 17.31 ±0.54           | 1.66×    | 57.77  | 90      | 1.87%         |
| hwire_table (4N)    | 23.42 ±1.38           | 2.24×    | 42.70  | 100     | 3.34% (unmet) |
| hwire_table (2N)    | 68.89 ±0.55           | 6.59×    | 14.52  | 20      | 1.11%         |

**8192 keys**


| Map                 | Mean ± SD (ns/lookup) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | --------------------- | -------- | ------ | ------- | ------------- |
| absl::flat_hash_map | 16.56 ±0.40           | 1.00×    | 60.39  | 60      | 1.79%         |
| CC                  | 19.98 ±0.23           | 1.21×    | 50.05  | 20      | 1.62%         |
| khashl              | 26.99 ±1.28           | 1.63×    | 37.05  | 100     | 2.69% (unmet) |
| hwire_table (8N)    | 40.87 ±0.21           | 2.47×    | 24.47  | 20      | 0.71%         |
| hwire_table (4N)    | 62.85 ±0.24           | 3.80×    | 15.91  | 20      | 0.53%         |
| hwire_table (2N)    | 119.50 ±2.17          | 7.22×    | 8.37   | 30      | 1.99%         |


### First Lookup Cost and Break-even

Estimate the total time to build and populate a map and perform its first key lookup. Each table shows that total, the per-lookup cost, and how many lookups are needed for faster searches to recover a higher construction cost.

Totals use the displayed means: `Build + Q × lookup mean`. Hit and Miss are shown separately; for hit fraction p, the combined estimate is `Build + Q × (p × hit + (1 − p) × miss)`. Lookup costs are measured on a fully populated warm map; the first-lookup total is estimated, not timed immediately after construction.

Each table uses the fastest Build + 1 lookup as its baseline. The crossover is the first integer Q that beats that baseline; No crossover means it cannot overtake under this model. † marks an input with unmet Target RCIW; small timing differences make crossover estimates uncertain.


#### Build + Hit

**256 keys**


| Map                 | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| hwire_table (8N)    | 3.137              | 1.00×    | 22.41 ±0.17               | Baseline                 |
| hwire_table (4N)    | 3.147              | 1.00×    | 23.08 ±0.77               | No crossover             |
| hwire_table (2N)    | 3.159              | 1.01×    | 26.90 ±0.60               | No crossover             |
| khashl              | 8.363              | 2.67×    | 21.18 ±0.65               | 4,250                    |
| CC                  | 9.567              | 3.05×    | 21.07 ±0.14               | 4,800                    |
| absl::flat_hash_map | 9.834              | 3.14×    | 23.19 ±0.13               | No crossover             |

**512 keys**


| Map                 | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| hwire_table (8N)    | 6.461              | 1.00×    | 25.55 ±0.21               | Baseline                 |
| hwire_table (4N) †  | 6.531              | 1.01×    | 26.05 ±1.23               | No crossover             |
| hwire_table (2N) †  | 6.731              | 1.04×    | 36.01 ±2.47               | No crossover             |
| khashl †            | 19.530             | 3.02×    | 22.41 ±0.82               | 4,164                    |
| absl::flat_hash_map | 20.958             | 3.24×    | 23.81 ±0.65               | 8,333                    |
| CC                  | 22.369             | 3.46×    | 21.61 ±0.15               | 4,039                    |

**1024 keys**


| Map                 | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| hwire_table (8N)    | 13.004             | 1.00×    | 34.15 ±0.29               | Baseline                 |
| hwire_table (4N)    | 13.252             | 1.02×    | 43.55 ±0.47               | No crossover             |
| hwire_table (2N)    | 13.645             | 1.05×    | 74.17 ±0.54               | No crossover             |
| absl::flat_hash_map | 44.484             | 3.42×    | 25.32 ±0.43               | 3,567                    |
| khashl              | 53.223             | 4.09×    | 25.31 ±0.23               | 4,551                    |
| CC                  | 58.060             | 4.46×    | 23.86 ±0.18               | 4,380                    |

**8192 keys**


| Map                   | Build + 1 Hit (µs) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| --------------------- | ------------------ | -------- | ------------------------- | ------------------------ |
| hwire_table (8N) †    | 116.193            | 1.00×    | 70.37 ±0.41               | Baseline                 |
| hwire_table (4N)      | 121.660            | 1.05×    | 88.18 ±0.50               | No crossover             |
| hwire_table (2N) †    | 144.795            | 1.25×    | 131.51 ±6.35              | No crossover             |
| khashl †              | 564.294            | 4.86×    | 46.81 ±4.27               | 19,021                   |
| absl::flat_hash_map † | 742.550            | 6.39×    | 46.26 ±1.67               | 25,981                   |
| CC                    | 1002.007           | 8.62×    | 47.58 ±0.63               | 38,870                   |


#### Build + Miss

**256 keys**


| Map                   | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| --------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| hwire_table (8N)      | 3.126               | 1.00×    | 11.42 ±0.05                | Baseline                 |
| hwire_table (4N)      | 3.137               | 1.00×    | 12.72 ±0.11                | No crossover             |
| hwire_table (2N)      | 3.154               | 1.01×    | 21.19 ±0.28                | No crossover             |
| khashl                | 8.353               | 2.67×    | 10.83 ±0.14                | 8,860                    |
| CC                    | 9.554               | 3.06×    | 8.28 ±0.08                 | 2,049                    |
| absl::flat_hash_map † | 9.822               | 3.14×    | 10.31 ±0.37                | 6,034                    |

**512 keys**


| Map                 | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| hwire_table (8N)    | 6.449               | 1.00×    | 13.60 ±0.19                | Baseline                 |
| hwire_table (4N)    | 6.520               | 1.01×    | 14.79 ±0.45                | No crossover             |
| hwire_table (2N) †  | 6.728               | 1.04×    | 32.74 ±2.24                | No crossover             |
| khashl †            | 19.519              | 3.03×    | 11.20 ±0.47                | 5,447                    |
| absl::flat_hash_map | 20.945              | 3.25×    | 10.99 ±0.11                | 5,556                    |
| CC                  | 22.356              | 3.47×    | 8.82 ±0.05                 | 3,329                    |

**1024 keys**


| Map                 | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| hwire_table (8N)    | 12.987              | 1.00×    | 17.31 ±0.54                | Baseline                 |
| hwire_table (4N) †  | 13.232              | 1.02×    | 23.42 ±1.38                | No crossover             |
| hwire_table (2N)    | 13.640              | 1.05×    | 68.89 ±0.55                | No crossover             |
| absl::flat_hash_map | 44.470              | 3.42×    | 11.57 ±0.09                | 5,486                    |
| khashl              | 53.210              | 4.10×    | 12.11 ±0.31                | 7,737                    |
| CC                  | 58.046              | 4.47×    | 10.45 ±0.06                | 6,570                    |

**8192 keys**


| Map                 | Build + 1 Miss (µs) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ------------------- | ------------------- | -------- | -------------------------- | ------------------------ |
| hwire_table (8N) †  | 116.163             | 1.00×    | 40.87 ±0.21                | Baseline                 |
| hwire_table (4N)    | 121.635             | 1.05×    | 62.85 ±0.24                | No crossover             |
| hwire_table (2N)    | 144.783             | 1.25×    | 119.50 ±2.17               | No crossover             |
| khashl †            | 564.274             | 4.86×    | 26.99 ±1.28                | 32,286                   |
| absl::flat_hash_map | 742.520             | 6.39×    | 16.56 ±0.40                | 25,767                   |
| CC                  | 1001.979            | 8.63×    | 19.98 ±0.23                | 42,405                   |


## Case-Sensitive Removal

Exact byte comparisons. Fill 80% of the reserved capacity, remove a random half of the keys and insert the same number of other keys. Every map removes and inserts the same keys in the same order.

Cleanup runs outside all timed intervals.


### Remove

Removals by key, in random order.

**Capacity 32**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | ------------------ | -------- | ------ | ------- | ------------- |
| CC                  | 11.24 ±0.17        | 1.00×    | 88.97  | 30      | 1.63%         |
| khashl              | 14.51 ±0.40        | 1.29×    | 68.92  | 70      | 1.91%         |
| hwire_table (8N)    | 17.19 ±0.65        | 1.53×    | 58.17  | 100     | 2.14% (unmet) |
| hwire_table (4N)    | 17.58 ±0.29        | 1.56×    | 56.88  | 30      | 1.78%         |
| absl::flat_hash_map | 18.16 ±0.37        | 1.62×    | 55.07  | 40      | 1.87%         |
| hwire_table (2N)    | 18.29 ±0.18        | 1.63×    | 54.67  | 20      | 1.39%         |

**Capacity 64**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| CC                  | 11.62 ±0.11        | 1.00×    | 86.06  | 20      | 1.38% |
| khashl              | 15.61 ±0.42        | 1.34×    | 64.06  | 70      | 1.84% |
| hwire_table (4N)    | 18.37 ±0.38        | 1.58×    | 54.44  | 40      | 1.93% |
| hwire_table (8N)    | 18.55 ±0.18        | 1.60×    | 53.91  | 20      | 1.33% |
| absl::flat_hash_map | 18.77 ±0.30        | 1.62×    | 53.28  | 30      | 1.78% |
| hwire_table (2N)    | 18.85 ±0.49        | 1.62×    | 53.05  | 60      | 1.94% |

**Capacity 128**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| CC                  | 12.29 ±0.14        | 1.00×    | 81.37  | 20      | 1.62% |
| khashl              | 16.67 ±0.22        | 1.36×    | 59.99  | 20      | 1.87% |
| hwire_table (4N)    | 18.95 ±0.15        | 1.54×    | 52.77  | 20      | 1.10% |
| hwire_table (8N)    | 19.03 ±0.13        | 1.55×    | 52.55  | 20      | 0.95% |
| hwire_table (2N)    | 19.33 ±0.18        | 1.57×    | 51.73  | 20      | 1.31% |
| absl::flat_hash_map | 20.38 ±0.21        | 1.66×    | 49.07  | 20      | 1.41% |


### Insert After Removal

Insertions of as many other keys as were removed.

**Capacity 32**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | ------------------ | -------- | ------ | ------- | ------------- |
| khashl              | 9.22 ±0.40         | 1.00×    | 108.46 | 100     | 2.47% (unmet) |
| hwire_table (8N)    | 11.61 ±0.29        | 1.26×    | 86.13  | 60      | 1.85%         |
| hwire_table (4N)    | 11.62 ±0.11        | 1.26×    | 86.06  | 20      | 1.37%         |
| hwire_table (2N)    | 11.83 ±0.67        | 1.28×    | 84.53  | 100     | 3.19% (unmet) |
| CC                  | 12.40 ±0.21        | 1.34×    | 80.65  | 40      | 1.60%         |
| absl::flat_hash_map | 18.03 ±0.27        | 1.96×    | 55.46  | 30      | 1.63%         |

**Capacity 64**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW          |
| ------------------- | ------------------ | -------- | ------ | ------- | ------------- |
| khashl              | 9.06 ±0.12         | 1.00×    | 110.38 | 20      | 1.85%         |
| hwire_table (2N)    | 12.10 ±0.10        | 1.34×    | 82.64  | 20      | 1.20%         |
| hwire_table (8N)    | 12.18 ±0.43        | 1.34×    | 82.10  | 100     | 2.01% (unmet) |
| hwire_table (4N)    | 12.51 ±0.08        | 1.38×    | 79.94  | 20      | 0.88%         |
| CC                  | 12.76 ±0.22        | 1.41×    | 78.37  | 30      | 1.86%         |
| absl::flat_hash_map | 18.59 ±0.32        | 2.05×    | 53.79  | 30      | 1.85%         |

**Capacity 128**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| khashl              | 9.52 ±0.10         | 1.00×    | 105.04 | 20      | 1.44% |
| CC                  | 12.42 ±0.08        | 1.30×    | 80.52  | 20      | 0.86% |
| hwire_table (4N)    | 12.43 ±0.19        | 1.31×    | 80.45  | 30      | 1.64% |
| hwire_table (8N)    | 12.44 ±0.15        | 1.31×    | 80.39  | 20      | 1.66% |
| hwire_table (2N)    | 12.54 ±0.21        | 1.32×    | 79.74  | 30      | 1.82% |
| absl::flat_hash_map | 19.68 ±0.18        | 2.07×    | 50.81  | 20      | 1.26% |


### Hit After Removal

Successful searches after the removals and insertions, and in a map that was filled with the same pairs without a removal. † marks an input with unmet Target RCIW.

**Capacity 32**


| Map                 | After removal (ns/lookup) | Relative | Without removal (ns/lookup) | Change |
| ------------------- | ------------------------- | -------- | --------------------------- | ------ |
| hwire_table (8N)    | 8.29 ±0.21                | 1.00×    | 8.25 ±0.03                  | +0.5%  |
| hwire_table (4N)    | 8.32 ±0.04                | 1.00×    | 8.38 ±0.22                  | -0.7%  |
| hwire_table (2N)    | 8.41 ±0.02                | 1.01×    | 8.42 ±0.03                  | -0.1%  |
| CC                  | 9.86 ±0.04                | 1.19×    | 9.87 ±0.05                  | -0.1%  |
| khashl              | 10.14 ±0.18               | 1.22×    | 10.13 ±0.11                 | +0.1%  |
| absl::flat_hash_map | 12.68 ±0.12               | 1.53×    | 12.69 ±0.34                 | -0.1%  |

**Capacity 64**


| Map                 | After removal (ns/lookup) | Relative | Without removal (ns/lookup) | Change |
| ------------------- | ------------------------- | -------- | --------------------------- | ------ |
| hwire_table (8N)    | 8.36 ±0.05                | 1.00×    | 8.40 ±0.16                  | -0.5%  |
| hwire_table (4N)    | 8.41 ±0.09                | 1.01×    | 8.44 ±0.04                  | -0.4%  |
| hwire_table (2N) †  | 8.42 ±0.05                | 1.01×    | 8.60 ±0.61                  | -2.1%  |
| khashl              | 10.11 ±0.13               | 1.21×    | 10.28 ±0.04                 | -1.7%  |
| CC                  | 10.33 ±0.14               | 1.24×    | 10.09 ±0.14                 | +2.4%  |
| absl::flat_hash_map | 13.53 ±0.29               | 1.62×    | 13.54 ±0.17                 | -0.1%  |

**Capacity 128**


| Map                 | After removal (ns/lookup) | Relative | Without removal (ns/lookup) | Change |
| ------------------- | ------------------------- | -------- | --------------------------- | ------ |
| hwire_table (8N)    | 9.03 ±0.03                | 1.00×    | 8.92 ±0.04                  | +1.2%  |
| hwire_table (4N) †  | 9.04 ±0.19                | 1.00×    | 9.20 ±0.67                  | -1.7%  |
| hwire_table (2N)    | 9.08 ±0.04                | 1.01×    | 8.94 ±0.06                  | +1.6%  |
| khashl              | 11.49 ±0.06               | 1.27×    | 11.69 ±0.27                 | -1.7%  |
| CC                  | 11.66 ±0.08               | 1.29×    | 11.59 ±0.04                 | +0.6%  |
| absl::flat_hash_map | 14.34 ±0.13               | 1.59×    | 14.44 ±0.32                 | -0.7%  |


### Miss After Removal

Unsuccessful searches after the removals and insertions, and in a map that was filled with the same pairs without a removal. † marks an input with unmet Target RCIW.

**Capacity 32**


| Map                 | After removal (ns/lookup) | Relative | Without removal (ns/lookup) | Change |
| ------------------- | ------------------------- | -------- | --------------------------- | ------ |
| hwire_table (8N) †  | 4.99 ±0.04                | 1.00×    | 5.10 ±0.47                  | -2.2%  |
| hwire_table (4N)    | 5.21 ±0.08                | 1.04×    | 5.19 ±0.02                  | +0.4%  |
| hwire_table (2N) †  | 5.65 ±0.47                | 1.13×    | 5.55 ±0.14                  | +1.8%  |
| khashl              | 6.12 ±0.09                | 1.23×    | 6.08 ±0.06                  | +0.7%  |
| CC                  | 6.46 ±0.04                | 1.29×    | 6.48 ±0.03                  | -0.3%  |
| absl::flat_hash_map | 7.97 ±0.11                | 1.60×    | 7.86 ±0.14                  | +1.4%  |

**Capacity 64**


| Map                 | After removal (ns/lookup) | Relative | Without removal (ns/lookup) | Change |
| ------------------- | ------------------------- | -------- | --------------------------- | ------ |
| hwire_table (8N)    | 5.04 ±0.04                | 1.00×    | 5.03 ±0.02                  | +0.2%  |
| hwire_table (4N)    | 5.47 ±0.03                | 1.09×    | 5.47 ±0.09                  | +0.0%  |
| hwire_table (2N) †  | 6.12 ±0.58                | 1.21×    | 5.94 ±0.06                  | +3.0%  |
| CC                  | 6.75 ±0.04                | 1.34×    | 6.76 ±0.06                  | -0.1%  |
| khashl              | 7.46 ±0.15                | 1.48×    | 7.31 ±0.13                  | +2.1%  |
| absl::flat_hash_map | 8.27 ±0.16                | 1.64×    | 8.22 ±0.17                  | +0.6%  |

**Capacity 128**


| Map                 | After removal (ns/lookup) | Relative | Without removal (ns/lookup) | Change |
| ------------------- | ------------------------- | -------- | --------------------------- | ------ |
| hwire_table (8N)    | 5.05 ±0.02                | 1.00×    | 5.06 ±0.03                  | -0.2%  |
| hwire_table (4N)    | 5.22 ±0.09                | 1.03×    | 5.24 ±0.13                  | -0.4%  |
| hwire_table (2N)    | 5.76 ±0.03                | 1.14×    | 5.77 ±0.03                  | -0.2%  |
| CC                  | 6.73 ±0.03                | 1.33×    | 6.81 ±0.03                  | -1.2%  |
| khashl †            | 7.17 ±0.84                | 1.42×    | 6.67 ±0.18                  | +7.5%  |
| absl::flat_hash_map | 8.21 ±0.11                | 1.63×    | 8.25 ±0.20                  | -0.5%  |


## Case-Insensitive Removal

ASCII case-insensitive comparisons. Fill 80% of the reserved capacity, remove a random half of the keys and insert the same number of other keys. Every map removes and inserts the same keys in the same order.

Cleanup runs outside all timed intervals.


### Remove

Removals by key, in random order.

**Capacity 32**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| CC                  | 19.95 ±0.17        | 1.00×    | 50.13  | 20      | 1.20% |
| hwire_table (8N)    | 25.52 ±0.76        | 1.28×    | 39.18  | 80      | 1.90% |
| khashl              | 26.70 ±0.57        | 1.34×    | 37.45  | 40      | 1.97% |
| absl::flat_hash_map | 27.16 ±0.57        | 1.36×    | 36.82  | 40      | 1.95% |
| hwire_table (4N)    | 27.16 ±0.54        | 1.36×    | 36.82  | 50      | 1.63% |
| hwire_table (2N)    | 28.04 ±0.24        | 1.41×    | 35.66  | 20      | 1.18% |

**Capacity 64**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| CC                  | 19.34 ±0.26        | 1.00×    | 51.71  | 30      | 1.47% |
| khashl              | 23.06 ±0.32        | 1.19×    | 43.37  | 30      | 1.53% |
| hwire_table (8N)    | 25.08 ±0.61        | 1.30×    | 39.87  | 60      | 1.82% |
| hwire_table (4N)    | 25.10 ±0.17        | 1.30×    | 39.84  | 20      | 0.94% |
| absl::flat_hash_map | 26.89 ±0.56        | 1.39×    | 37.19  | 40      | 1.93% |
| hwire_table (2N)    | 27.95 ±0.68        | 1.45×    | 35.78  | 60      | 1.81% |

**Capacity 128**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| CC                  | 20.41 ±0.16        | 1.00×    | 49.00  | 20      | 1.11% |
| khashl              | 24.35 ±0.16        | 1.19×    | 41.07  | 20      | 0.92% |
| hwire_table (8N)    | 26.09 ±0.47        | 1.28×    | 38.33  | 30      | 1.99% |
| hwire_table (4N)    | 26.57 ±0.12        | 1.30×    | 37.64  | 20      | 0.65% |
| hwire_table (2N)    | 27.65 ±0.63        | 1.35×    | 36.17  | 60      | 1.70% |
| absl::flat_hash_map | 28.22 ±0.34        | 1.38×    | 35.44  | 20      | 1.69% |


### Insert After Removal

Insertions of as many other keys as were removed.

**Capacity 32**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| khashl              | 10.13 ±0.30        | 1.00×    | 98.72  | 80      | 1.86% |
| hwire_table (8N)    | 12.16 ±0.25        | 1.20×    | 82.24  | 50      | 1.68% |
| hwire_table (4N)    | 12.77 ±0.12        | 1.26×    | 78.31  | 20      | 1.36% |
| hwire_table (2N)    | 12.93 ±0.34        | 1.28×    | 77.34  | 70      | 1.79% |
| CC                  | 12.94 ±0.17        | 1.28×    | 77.28  | 20      | 1.88% |
| absl::flat_hash_map | 19.25 ±0.55        | 1.90×    | 51.95  | 70      | 1.94% |

**Capacity 64**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| khashl              | 11.63 ±0.10        | 1.00×    | 85.98  | 20      | 1.17% |
| CC                  | 12.41 ±0.33        | 1.07×    | 80.58  | 70      | 1.83% |
| hwire_table (2N)    | 13.03 ±0.08        | 1.12×    | 76.75  | 20      | 0.83% |
| hwire_table (8N)    | 13.11 ±0.13        | 1.13×    | 76.28  | 20      | 1.34% |
| hwire_table (4N)    | 13.28 ±0.13        | 1.14×    | 75.30  | 20      | 1.35% |
| absl::flat_hash_map | 20.31 ±0.48        | 1.75×    | 49.24  | 50      | 1.93% |

**Capacity 128**


| Map                 | Mean ± SD (ns/key) | Relative | Mops/s | Samples | RCIW  |
| ------------------- | ------------------ | -------- | ------ | ------- | ----- |
| khashl              | 11.22 ±0.10        | 1.00×    | 89.13  | 20      | 1.23% |
| hwire_table (4N)    | 13.59 ±0.12        | 1.21×    | 73.58  | 20      | 1.23% |
| hwire_table (2N)    | 13.69 ±0.10        | 1.22×    | 73.05  | 20      | 0.97% |
| hwire_table (8N)    | 14.11 ±0.13        | 1.26×    | 70.87  | 20      | 1.26% |
| CC                  | 14.17 ±0.22        | 1.26×    | 70.57  | 30      | 1.68% |
| absl::flat_hash_map | 21.74 ±0.30        | 1.94×    | 46.00  | 20      | 1.94% |


### Hit After Removal

Successful searches after the removals and insertions, and in a map that was filled with the same pairs without a removal. † marks an input with unmet Target RCIW.

**Capacity 32**


| Map                 | After removal (ns/lookup) | Relative | Without removal (ns/lookup) | Change |
| ------------------- | ------------------------- | -------- | --------------------------- | ------ |
| khashl              | 17.07 ±0.27               | 1.00×    | 17.03 ±0.10                 | +0.2%  |
| CC                  | 17.83 ±0.08               | 1.04×    | 17.85 ±0.10                 | -0.1%  |
| hwire_table (8N)    | 18.05 ±0.09               | 1.06×    | 18.01 ±0.07                 | +0.2%  |
| hwire_table (4N)    | 18.47 ±0.35               | 1.08×    | 18.36 ±0.09                 | +0.6%  |
| hwire_table (2N)    | 18.54 ±0.16               | 1.09×    | 18.54 ±0.09                 | +0.0%  |
| absl::flat_hash_map | 20.21 ±0.52               | 1.18×    | 19.92 ±0.11                 | +1.5%  |

**Capacity 64**


| Map                 | After removal (ns/lookup) | Relative | Without removal (ns/lookup) | Change |
| ------------------- | ------------------------- | -------- | --------------------------- | ------ |
| CC                  | 17.92 ±0.08               | 1.00×    | 17.93 ±0.06                 | -0.1%  |
| hwire_table (8N)    | 18.45 ±0.11               | 1.03×    | 18.43 ±0.09                 | +0.1%  |
| hwire_table (4N)    | 18.54 ±0.57               | 1.03×    | 18.52 ±0.23                 | +0.1%  |
| hwire_table (2N) †  | 18.83 ±1.06               | 1.05×    | 18.52 ±0.13                 | +1.7%  |
| khashl †            | 18.84 ±1.36               | 1.05×    | 18.07 ±0.08                 | +4.3%  |
| absl::flat_hash_map | 20.53 ±0.48               | 1.15×    | 20.61 ±0.49                 | -0.4%  |

**Capacity 128**


| Map                 | After removal (ns/lookup) | Relative | Without removal (ns/lookup) | Change |
| ------------------- | ------------------------- | -------- | --------------------------- | ------ |
| khashl              | 19.23 ±0.50               | 1.00×    | 19.20 ±0.39                 | +0.2%  |
| hwire_table (8N)    | 19.28 ±0.39               | 1.00×    | 19.07 ±0.07                 | +1.1%  |
| hwire_table (4N)    | 19.29 ±0.11               | 1.00×    | 19.14 ±0.33                 | +0.8%  |
| hwire_table (2N)    | 19.36 ±0.43               | 1.01×    | 19.32 ±0.27                 | +0.2%  |
| CC                  | 19.69 ±0.06               | 1.02×    | 19.72 ±0.08                 | -0.2%  |
| absl::flat_hash_map | 21.78 ±0.24               | 1.13×    | 21.88 ±0.49                 | -0.5%  |


### Miss After Removal

Unsuccessful searches after the removals and insertions, and in a map that was filled with the same pairs without a removal. † marks an input with unmet Target RCIW.

**Capacity 32**


| Map                 | After removal (ns/lookup) | Relative | Without removal (ns/lookup) | Change |
| ------------------- | ------------------------- | -------- | --------------------------- | ------ |
| hwire_table (8N)    | 6.94 ±0.02                | 1.00×    | 6.92 ±0.03                  | +0.3%  |
| hwire_table (4N) †  | 7.31 ±0.13                | 1.05×    | 7.38 ±0.48                  | -0.9%  |
| CC                  | 7.72 ±0.03                | 1.11×    | 7.71 ±0.03                  | +0.1%  |
| khashl              | 8.47 ±0.11                | 1.22×    | 8.52 ±0.16                  | -0.6%  |
| hwire_table (2N) †  | 9.06 ±0.67                | 1.31×    | 8.92 ±0.18                  | +1.6%  |
| absl::flat_hash_map | 9.29 ±0.11                | 1.34×    | 9.44 ±0.22                  | -1.6%  |

**Capacity 64**


| Map                 | After removal (ns/lookup) | Relative | Without removal (ns/lookup) | Change |
| ------------------- | ------------------------- | -------- | --------------------------- | ------ |
| hwire_table (8N)    | 7.20 ±0.13                | 1.00×    | 7.18 ±0.11                  | +0.3%  |
| hwire_table (4N)    | 7.30 ±0.09                | 1.01×    | 7.41 ±0.19                  | -1.5%  |
| CC                  | 7.91 ±0.11                | 1.10×    | 7.83 ±0.03                  | +1.0%  |
| hwire_table (2N)    | 7.96 ±0.11                | 1.11×    | 7.83 ±0.06                  | +1.7%  |
| khashl              | 8.28 ±0.04                | 1.15×    | 8.30 ±0.17                  | -0.2%  |
| absl::flat_hash_map | 9.72 ±0.18                | 1.35×    | 9.72 ±0.16                  | +0.0%  |

**Capacity 128**


| Map                 | After removal (ns/lookup) | Relative | Without removal (ns/lookup) | Change |
| ------------------- | ------------------------- | -------- | --------------------------- | ------ |
| CC                  | 7.57 ±0.03                | 1.00×    | 7.54 ±0.03                  | +0.4%  |
| hwire_table (8N) †  | 7.66 ±0.77                | 1.01×    | 7.26 ±0.04                  | +5.5%  |
| hwire_table (4N)    | 7.76 ±0.08                | 1.03×    | 7.63 ±0.06                  | +1.7%  |
| khashl              | 7.98 ±0.03                | 1.05×    | 7.99 ±0.03                  | -0.1%  |
| hwire_table (2N)    | 8.35 ±0.05                | 1.10×    | 8.50 ±0.08                  | -1.8%  |
| absl::flat_hash_map | 9.70 ±0.17                | 1.28×    | 9.65 ±0.10                  | +0.5%  |
