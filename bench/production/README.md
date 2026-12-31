# Benchmarking Production Usage

Measure request parsing, native header storage and string lookup. Input
preparation, system allocation and cleanup are excluded under the
preallocated-memory policy below.


## Workload

The production workload compares HTTP request parsing, native header storage
and header lookup with memory preallocated. It excludes routing, header-value
validation, body processing and query decomposition. Inputs are a browser GET
request forwarded through a CDN and a 4,201-byte
variant with a synthetic JWT-shaped Authorization value and a large session
Cookie. Both contain fewer than 32 headers; artificial header-growth inputs
are excluded.

The large input is measured complete and in two calls, split after 50% or 90%
of its bytes. Each split operation measures all parser attempts and final
storage construction together. This is a supplemental comparison of retry
behavior; it does not model TCP segment boundaries, arrival delays or the
frequency of incomplete reads in a server.

| Outside timing | Inside timing |
| --- | --- |
| Memory allocation for request objects, storage and pool backing | Acquisition of preallocated memory and object/storage initialization |
| Provisioning memory needed by storage expansion | Parsing, native name normalization, copying and header insertion |
| Input preparation and context cleanup | Lookup-index construction and container expansion using preallocated memory |

Every parse operation starts with empty header storage. Only allocated capacity may
be reused; previous headers, lookup indexes and cached lookup results must not
be reused. The preallocated-memory policy applies to request contexts and all header
storage, including storage created after parsing.
Lookup timing uses a completed context.


## Metrics

| Metric | Meaning |
| --- | --- |
| Mean ± SD | Mean time per operation ± sample standard deviation; each sample averages repeated operations |
| Relative | Mean / fastest mean for the same operation and fixture; 1.00× is the baseline and 1.20× means 20% more time |
| Throughput | Operations per second, calculated as 1 second / mean operation time |
| RCIW | Full confidence interval width / mean; describes uncertainty in the estimated mean |
| Message bytes | Input length through the header terminator, including CRLF and excluding the C string terminator |

Parse + Post-process includes initialization, parsing and native header storage.
Lookup measurements use completed contexts.


### Sampling

An untimed parse warms up lazy runtime and thread-local initialization before
the request arena is activated. Per-request context initialization remains timed.

Adaptive sampling uses 20–100 samples, Target RCIW 2% and approximately 1 ms
per sample. Parse operations are timed individually; lookup samples use batches.
Empty timer intervals are subtracted. Progress reports samples and achieved
RCIW; unmet targets are marked.


## Adding a Benchmark Target

Add `<name>/request.c` under this suite. The directory
name must match `[A-Za-z][A-Za-z0-9_]*`. Directories prefixed with `_` are disabled.
The suite's registration script discovers exported functions and generates the
included registration table. C declarations of Rust-exported functions are also
supported. Adapters contain native processing and no timers or driver macros.

### Dependencies and build configuration

Each implementation owns its `setup.sh`, `fetch.sh`, `config.mk` and dependency directory.

- Optional `setup.sh check|install` prepares system dependencies before `fetch.sh`.
  `check` reports missing dependencies without installing; `install` is invoked
  only with `INSTALL_DEPS=1`. Return nonzero on failure.
- Optional `fetch.sh` downloads pinned native sources and returns nonzero on
  failure. It runs before compilation; repeated setup reuses fetched revisions.
- Optional `config.mk` provides the variables below, using paths relative to
  this suite and the implementation directory as the variable prefix.
- Optional `build.sh` builds a native library before linking the timing binary.
  It receives the build variant as its first argument and `CARGO` through the
  environment. Native Rust builds use locked dependencies and run offline.
- Ignore downloaded sources and native build caches. Disabled implementations
  contribute no sources, configuration, setup or native builds.

| Variable | Meaning |
| --- | --- |
| `<name>_SOURCES` | Additional native translation units; adapter `*.c` files are discovered automatically |
| `<name>_CPPFLAGS` | Include paths and preprocessor flags |
| `<name>_CFLAGS` | Compilation flags for sources under the implementation directory |
| `<name>_LDLIBS` | Link flags; `%` expands to the build variant |
| `<name>_VARIANTS` | Supported variants; defaults to the requested variants when omitted |
| `<name>_NAME` | Report display name; defaults to the directory name |
| `<name>_BUILD_INFO` | Native toolchain/build description recorded in the measurement metadata |
| `<name>_BUILD_DEPS` | Native source/manifests that trigger rebuilding |
| `<name>_ENV` | Space-separated `NAME=value` assignments (shell quoting supported) for this adapter’s setup, fetch, build and execution |

### Entry points

The caller supplies valid fixture bytes; omit argument validation and result
validation in timed adapters. Return zero on success and nonzero on failure.
The caller initializes the context pointer to NULL before invoking an entry
point and retains the input until context cleanup. Cleanup is outside timing.

```c
/**
 * Initialize native request/storage state and parse a request into that storage.
 * Called once per timed operation during warmup, calibration and sampling.
 * Native allocation uses the driver's preallocated arena on Linux and macOS; include
 * initialization, conversion, storage insertion and necessary growth here.
 * @param context Owned output used by later lookup; caller sets it to NULL.
 * @param data Valid writable input retained until context cleanup.
 * @param len Input byte length.
 * @param header_capacity Application header limit where the native API supports it.
 * @return Zero on success; nonzero on acquisition or parsing failure.
 */
int name_request_with_store(void **context, const unsigned char *data,
                            size_t len, size_t header_capacity);

/**
 * Search completed native storage from the original header-name string.
 * Called repeatedly inside lookup timing. Include required native name
 * conversion, hashing and temporary allocation/release. Do not cache converted
 * identifiers or matching entries across calls.
 * @param context Completed output from request_with_store.
 * @param key Valid ASCII name bytes, not necessarily NUL-terminated.
 * @param len Name byte length.
 * @return Value length + 1 on hit, zero on miss; empty values return 1.
 */
size_t name_header_lookup(const void *context, const char *key, size_t len);

/**
 * Release the native context and its storage after timing; accept NULL.
 * Release native recycling caches before the driver resets its arena.
 */
void name_context_free(void *context);
```


### Optional split-input parsing

An adapter can register the entry point below. The same buffer is exposed
through `split_at` bytes first, then through `len` bytes. Use native continuation
or retry behavior, retaining completed storage where native APIs permit it.
Complete and split entry points contain their own parsing flow; avoid a shared
function that selects the input mode at runtime. Do not introduce custom
end-of-headers scans or omit repeated callbacks.

```c
/**
 * Initialize request state, process a partial prefix and finish with full input.
 * Called once per timed split operation; both attempts and final native storage
 * conversion are included. Cleanup follows the normal context contract.
 * @param split_at Prefix length, strictly between zero and len. The fixture
 *                 guarantees that the first call needs more input.
 * @return Zero after completed parsing; nonzero on native processing failure.
 */
int name_request_with_store_split(void **context, const unsigned char *data,
                                  size_t len, size_t header_capacity,
                                  size_t split_at);
```

Targets without this optional entry point contribute only complete-input results.


### Optional reusable queries

Adapters may add all three entry points below. Queries must contain only
request-independent information, own any copied name bytes, and remain reusable
across requests and threads while immutable. Query preparation cannot inspect a
request context. Entry pointers, matching positions and cached results are not
permitted. Targets without these entry points retain string-only measurements.

```c
/**
 * Prepare one immutable header-name query before lookup timing and before the
 * request arena is activated. Return an owned query or NULL on failure.
 * The query must remain usable with independently parsed request contexts.
 * Copy name bytes if retained; the caller may release the original key.
 */
void *name_header_query_new(const char *key, size_t len);

/**
 * Search the supplied completed request using a previously prepared query.
 * Called repeatedly inside lookup timing; include native search and access.
 * Do not cache request-specific entries or modify the shared query.
 * Return value length + 1 on hit and zero on miss.
 */
size_t name_header_lookup_prepared(const void *context, const void *query);

/**
 * Release an owned query after lookup timing and after the request arena ends.
 * Queries are independent of request/context lifetime. Accept NULL.
 */
void name_header_query_free(void *query);
```


# Benchmark

<!-- benchmark-environment -->
## Environment

```text
date                 : 2027-01-01T00:27:53+09:00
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
- C11 compiler and linker: Compile the driver, C adapters and arena helpers.
- Cargo and rustc 1.88+: Required when Rust adapters are enabled.
- `curl`, `tar` and network access: Fetch pinned dependencies during initial setup.
- OpenSSL development headers: Required when the H2O target is enabled (for example, `libssl-dev` on Debian/Ubuntu). `pkg-config` discovers nonstandard include paths; otherwise add the include path to `CFLAGS`.

- libuv development headers: Required for the H2O target on Linux and macOS (`libuv1-dev` on Debian/Ubuntu); include paths are discovered with `pkg-config`.

Dependencies are fetched before timing. Repeated setup reuses downloaded
revisions; each target owns its `fetch.sh` and `config.mk`.


## Commands

Run from `bench/production/`.

| Command | Action |
| --- | --- |
| `make` / `make run` | Build, measure and report native request/header processing and lookup |
| `make setup` | Fetch pinned dependencies for active implementations |
| `make build` | Build the active production variants |
| `make VARIANTS=siphash` | Measure the SipHash fallback |
| `make report` | Render saved measurements |
| `make update-readme` | Publish saved measurements in this README |
| `make check` | Run arena regression and adapter checks outside timing |
| `make list` | List implementations and variants |
| `make clean` | Remove timing binaries/results; retain dependency caches |

Downloads live in each
implementation's ignored dependency directories. Raw results and metadata live in `results/`;
binaries and generated registration tables live in `bin/`. These files are not
committed. Timing binaries support `--quick` for development and `--check` for
untimed success checks; `--quick` is not publication sampling.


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

The default run measures scalar builds and each target's supported SIMD/native
builds. `nosimd` disables explicit parser SIMD and compiler loop vectorization;
`native` uses `-march=native` on x86-64 and `-mcpu=native` on ARM.
Use `VARIANTS=...` to select builds. Each adapter's `config.mk` declares its
supported variants; unsupported combinations are excluded. Target-specific
flags are listed below.

Linux and macOS production builds redirect malloc, calloc, realloc,
aligned_alloc, posix_memalign and free to the same reusable aligned arena.
Linux uses linker wrapping; macOS links a driver-owned interposing dylib,
loaded relative to the timing binary without additional environment variables.
Arena acquisition and per-operation reset are outside timing. Allocation
bookkeeping, initialization, insertion and table linking remain timed.
Other platforms use ordinary allocation, including its cost in timing;
reports identify the allocation policy. Pool hooks belong to the driver.


Release C builds use `-O2 -DNDEBUG -std=c11`.


## Benchmark Targets

Compiler and flag entries below record the published measurements.

These targets compare direct header-map construction, native pool/list storage
and conversion from stack-parsed headers into application storage. They model
header-processing integrations, not complete server throughput.

### hwire + hwire_table

Callbacks retain request slices and construct a case-insensitive header map
during parsing.

<details>
<summary>Adapter and build details</summary>

- Adapter: [request.c](hwire/request.c)
- Library: Current sources in `../../src/`
- Compiler: <!-- compiler:compiler -->`cc (Ubuntu 13.3.0-6ubuntu2~24.04.2) 13.3.0`<!-- /compiler -->
- CFLAGS: <!-- flags:cflags -->`-O2 -DNDEBUG -std=c11`<!-- /flags -->
  - `nosimd`: `-DHWIRE_NO_SIMD -DHWIRE_NO_AES -fno-tree-vectorize`; scalar parser and SipHash-1-3.
  - `sse2`: Default x86-64 target; SSE2 parser and SipHash-1-3.
  - `sse42`: `-msse4.2`; SSE4.2 parser and SipHash-1-3.
  - `neon` (ARM): Default compiler target; NEON parser and the available hash backend.
  - `native`: `-march=native` on x86-64; `-mcpu=native` on ARM; AES hash when enabled by the target.
  - `siphash`: Native flags plus `-DHWIRE_NO_AES`; selects the SipHash-1-3 backend.
- Build: `C`; scalar, supported SIMD and native CPU targets

The adapter acquires `app_request_t` and a 32-entry table together, with the parser
context on the stack. The table uses an 8N index and a deterministic key derived
from seed 42. `make VARIANTS=siphash` adds `-DHWIRE_NO_AES` to select the fallback.
String lookup calls `hwire_table_get_ci` directly. Prepared lookup owns a copy of
the name with its hash and calls `hwire_table_count_ci`, which skips hashing but
still compares the name and also counts repeated headers. The table has no
reserved names.

</details>


### nginx

Native request structures retain parsed headers in pool-backed list blocks,
with dedicated references for known header names.

<details>
<summary>Adapter and build details</summary>

- Adapter: [request.c](nginx/request.c)
- Library: [nginx 1.31.6](https://github.com/nginx/nginx/tree/release-1.31.6), revision `45a318d05a0fd23f57ffe9579f7f0969c0fe402a`
- Compiler: <!-- compiler:compiler -->`cc (Ubuntu 13.3.0-6ubuntu2~24.04.2) 13.3.0`<!-- /compiler -->
- CFLAGS: <!-- flags:cflags -->`-O2 -DNDEBUG -std=c11`<!-- /flags --> `-ffunction-sections -fdata-sections`
  - `nosimd`: `-fno-tree-vectorize`; no explicit parser SIMD path.
  - `native`: `-march=native` on x86-64; `-mcpu=native` on ARM.
- Build: `C`; scalar and native CPU targets; `--with-compat`

The adapter initializes the full request structure, a 4096-byte pool, incoming
and outgoing header lists and trailers. List blocks hold 20 headers; the
21- and 22-field inputs add a second block. The build enables 31 known-name definitions.
Metadata retains upstream feature guards; value-validation handlers and routing
state are excluded.

Prepared lookup stores the native known-header field offset resolved at
preparation time. nginx has no general prepared-query object; the adapter owns
an immutable selector containing that offset and a lowercase name. It accesses
the supplied request's dedicated field for known names and scans native list
blocks for unknown names. No request or matching-entry pointer is cached.

</details>


### H2O

picohttpparser produces stack header slices, which are converted into the native
H2O request/header representation.

<details>
<summary>Adapter and build details</summary>

- Adapter: [request.c](h2o/request.c)
- Library: [H2O](https://github.com/h2o/h2o/tree/5da50541a4b6a038c9cea493f740747cf964f4a8), revision `5da50541a4b6a038c9cea493f740747cf964f4a8`; uses the bundled picohttpparser
- Compiler: <!-- compiler:compiler -->`cc (Ubuntu 13.3.0-6ubuntu2~24.04.2) 13.3.0`<!-- /compiler -->
- CFLAGS: <!-- flags:cflags -->`-O2 -DNDEBUG -std=c11`<!-- /flags --> `-D_GNU_SOURCE -ffunction-sections -fdata-sections`
  - `nosimd`: `-fno-tree-vectorize`; baseline picohttpparser without SSE4.2.
  - `sse42` (x86-64): `-msse4.2`; enables picohttpparser's SSE4.2 path.
  - `native`: `-march=native` on x86-64; `-mcpu=native` on ARM.
- Build: `C`; scalar, SSE4.2 and native CPU targets; OpenSSL development headers required

The adapter uses `h2o_req_t`, `h2o_init_request` and unmodified header, token,
string and memory functions. It reproduces HTTP/1 header population from a
100-field stack array, preserving original names and retaining method, path,
version and authority. Host is stored as authority. The registry defines 79
normal-header tokens and 6 pseudo-header tokens. `H2O_MAX_TOKENS` limits the
token-definition array, not the number of stored headers. TLS processing is
outside the workload.

Prepared lookup retains H2O's shared static token when available, otherwise
an owned lowercase name. Token lookup still scans the request's header array
using token identity; Host uses the native authority field. Unknown names use
native string search. Neither representation retains a request or result.

</details>


### Actix Web

httparse produces stack header slices, which are converted into native Request,
RequestHead and HeaderMap objects.

<details>
<summary>Adapter and build details</summary>

- Adapter: [request.c](actix_web/request.c), [parser.rs](actix_web/parser.rs)
- Library: [Actix Web](https://github.com/actix/actix-web/tree/714572c5eca7a012b771dd9a978767e7573697a8), revision `714572c5eca7a012b771dd9a978767e7573697a8`; actix-http 3.18.12; httparse 1.10.1 fetched by Cargo and pinned in `Cargo.lock`
- Compiler: <!-- compiler:actix_web -->`rustc 1.93.1 (01f6ddf75 2026-02-11)`<!-- /compiler -->; C ABI shim: <!-- compiler:compiler -->`cc (Ubuntu 13.3.0-6ubuntu2~24.04.2) 13.3.0`<!-- /compiler -->
- CFLAGS: <!-- flags:cflags -->`-O2 -DNDEBUG -std=c11`<!-- /flags --> (C ABI shim)
  - `native`: `-march=native` on x86-64; `-mcpu=native` on ARM.
- RUSTFLAGS:
  - `nosimd`: `-C no-vectorize-loops -C no-vectorize-slp`; `HTTPARSE_DISABLE_SIMD=1` disables httparse SIMD.
  - `sse42`: `-C target-feature=+sse4.2,-avx2`; enables the SSE4.2 parser path.
  - `neon` (ARM): `-C target-feature=+neon`.
  - `native`: `-C target-cpu=native`; enables supported CPU paths, including AVX2 on this machine.
- Build: <!-- build:actix_web -->opt-level=2; panic=abort; scalar for nosimd; SSE4.2 for sse42; NEON for neon; native CPU including AVX2<!-- /build -->

The adapter uses a 96-field stack array and native HeaderMap reservation for
16 headers. It reproduces the decoder's private HeaderIndex span-recording step,
then converts and retains method, URI, version and headers. Borrowed input has
shared Bytes ownership metadata for native HeaderValue construction. The
`http` 0.2.12 registry defines 81 standard header names.

The thread-local request-head pool is initialized outside timing and kept empty
during operations. Completed arena-backed heads are reclaimed by arena reset,
instead of being returned to that pool. Measurements reconstruct native objects
rather than retaining container capacity between requests.

Prepared lookup owns a native `HeaderName` and passes a borrowed reference to
`HeaderMap::get`. It skips string-to-name conversion while native map hashing
and lookup remain timed. Immutable `HeaderName` values are reusable across
requests and threads; no matched entry is cached.

</details>


## Production Usage Benchmark

This compares the adapters' HTTP parsing and native header-storage paths.
Request/storage memory is preallocated outside timing; the initialization,
parsing and storage-construction steps below are included in Parse + Post-process.

### Memory

Linux and macOS integrations use a common arena preallocated once outside timing. Other platforms include system allocation, as described under Configuration. Native
allocation calls use this backing memory; system malloc-family allocation
costs are excluded.

- Before each operation, reset the arena's allocation position outside timing.
- Reconstruct fresh request objects and header storage for each operation;
  reuse backing memory, not previously constructed objects or container state.
- Include region bookkeeping, structure/index initialization, calloc zeroing
  and realloc copying in timing.
- Run context cleanup and release native recycling caches outside timing,
  before resetting the arena for the next operation.

Each operation receives a fresh writable copy of the input, prepared outside
timing for native lowercase conversion and NUL termination. The receive buffer
stays alive until context cleanup. Temporary lookup-name allocations reuse arena space on last-in,
first-out release; other allocations are reclaimed by request cleanup and arena
reset. System malloc/free costs are excluded, but region acquisition and release
bookkeeping are timed. This models fresh header-storage construction using
preallocated memory.


### Header Storage

| Implementation | Capacity | Data structure | Lookup |
| --- | --- | --- | --- |
| hwire + hwire_table | During and after parsing: 32 headers; 256 slots (8N) | During and after parsing: hash map supporting duplicate values | Case-insensitive hash lookup |
| nginx | During and after parsing: 20 headers per array block | During and after parsing: linked array blocks | Resolve known-header references from the string; linear search for other headers |
| H2O | During parsing: 100 headers<br>After parsing: parsed header count, rounded up to a power of two | During parsing: stack array<br>After parsing: dynamic array | Linear search using header tokens or names |
| Actix Web | During parsing: 96 headers<br>After parsing: initial reservation for 16 headers, with growth as needed | During parsing: stack array<br>After parsing: hash map supporting duplicate values | Native case-insensitive hash lookup |

Capacity describes entry storage or the requested reservation. Hash-map
implementations may round reservations and grow internally. nginx links
additional array blocks when a block fills; individual headers are not linked
list nodes.


### Processing flow

| Phase | hwire + hwire_table | nginx | H2O | Actix Web |
| --- | --- | --- | --- | --- |
| Initialize (use pre-allocated memory) | Initialize the request parsing context and header storage | Initialize the request parsing context, memory pool and header storage | Initialize the native request context and memory pool; prepare a stack header array | Initialize the request parsing context and a stack header array |
| Parse | Parse and retain the request line; callbacks store each header immediately | Parse and retain the request line; store each header immediately | Parse the request line into the request context and headers into a stack array | Parse the request line and headers into a temporary request context and stack array |
| Post-process | None; headers are stored during parsing | None; headers are stored during parsing | Prepare storage and convert the stack-parsed headers into the native representation | Initialize the native request and header storage; convert and retain method, URI, version and headers |
| Lookup | Hash and search the original header-name string with `hwire_table_get_ci` | Lowercase and hash the string; resolve a known-header reference or search the header list | Lowercase the string and resolve its token; search by token or name, with Host read from authority | Pass the string to `HeaderMap::get`; convert it to `HeaderName` and search the map |

Initialize, Parse and Post-process are included in the measured
Parse + Post-process operation. Native container initialization may occur after parsing, as indicated
above. Implementations that store headers during parsing require no separate
post-processing step. Lookup is measured separately on the completed context.
The Lookup phase above describes the string-search path.

These flows cover header processing; server routing, body processing and
header-value validation handlers are excluded.


### String and Prepared Lookup Comparison

String lookup starts from the original header-name string and includes native
name conversion and search. Prepared lookup uses immutable queries reusable
across requests and threads; query preparation and destruction are outside
timing. Native search and access to the current request remain timed.

Rows marked `(string)` and `(prepared)` use the same names and parsing/storage
path. Relative uses the fastest lookup in each table as its baseline.

Known/unknown describes native header-name definitions. Unknown hit names are
present in the message but absent from those definitions; hwire_table treats
all names as strings. Key lengths differ between groups, so costs include both
name representation and key length. Lookup time is the mean per search on a
completed warm context.

<!-- production-results -->

## Browser GET via CDN

Constructed CDN-to-origin browser navigation with 21 header fields, Cookie and forwarded-client metadata. Query text is parsed only as part of the request target.

<details>
<summary>Message (998 bytes)</summary>

```http
GET /search?q=cache%20locality&page=2&sort=recent&lang=ja HTTP/1.1
Host: app.example.com
Connection: keep-alive
Upgrade-Insecure-Requests: 1
User-Agent: Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36
Accept: text/html,application/xhtml+xml,application/xml;q=0.9,image/avif,image/webp,*/*;q=0.8
Accept-Encoding: br, gzip
Accept-Language: ja,en-US;q=0.9,en;q=0.8
Sec-Fetch-Site: same-origin
Sec-Fetch-Mode: navigate
Sec-Fetch-User: ?1
Sec-Fetch-Dest: document
Sec-CH-UA: "Chromium";v="131", "Not_A Brand";v="24"
Sec-CH-UA-Mobile: ?0
Sec-CH-UA-Platform: "macOS"
Referer: https://app.example.com/
Priority: u=0, i
Cookie: session=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef; csrf=abcdef0123456789abcdef0123456789; locale=ja_JP; theme=dark; consent=%7B%22analytics%22%3Atrue%7D
CF-Connecting-IP: 192.0.2.1
X-Forwarded-For: 192.0.2.1
X-Forwarded-Proto: https
Cf-Ray: 8a1234567890abcd-NRT

```

</details>

Supported CPU builds; memory preallocated (system allocation excluded); application header limit 128; headers only.

Parse + Post-process includes initialization, HTTP parsing and native header storage, including any growth. Query decomposition, decoding and storage are excluded. Input preparation and context cleanup are outside timing.

† Target RCIW was not reached; calculated totals inherit the marker from either component.


### Parse + Post-process — Complete Input

| Implementation               | Mean ± SD (ns/request) | Relative | Throughput   | RCIW  |
| ---------------------------- | ---------------------- | -------- | ------------ | ----- |
| hwire + hwire_table (native) | 454.24 ±3.25           | 1.00×    | 2.20 M req/s | 1.00% |
| hwire + hwire_table (SSE4.2) | 667.70 ±9.82           | 1.47×    | 1.50 M req/s | 1.61% |
| hwire + hwire_table (SSE2)   | 720.81 ±13.04          | 1.59×    | 1.39 M req/s | 1.98% |
| H2O (native)                 | 820.91 ±10.49          | 1.81×    | 1.22 M req/s | 1.79% |
| H2O (SSE4.2)                 | 839.36 ±6.68           | 1.85×    | 1.19 M req/s | 1.11% |
| hwire + hwire_table (scalar) | 906.24 ±15.85          | 2.00×    | 1.10 M req/s | 1.91% |
| H2O (scalar)                 | 1040.98 ±15.84         | 2.29×    | 0.96 M req/s | 1.66% |
| nginx (scalar)               | 1153.24 ±20.67         | 2.54×    | 0.87 M req/s | 1.96% |
| nginx (native)               | 1265.50 ±19.21         | 2.79×    | 0.79 M req/s | 1.66% |
| Actix Web (native)           | 1384.63 ±29.34         | 3.05×    | 0.72 M req/s | 1.97% |
| Actix Web (scalar)           | 1450.68 ±9.77          | 3.19×    | 0.69 M req/s | 0.94% |
| Actix Web (SSE4.2)           | 1612.29 ±176.93 †      | 3.55×    | 0.62 M req/s | 6.22% |


### Lookup Hit — Known Headers

| Implementation                          | Mean ± SD (ns/lookup) | Relative | Throughput         | RCIW  |
| --------------------------------------- | --------------------- | -------- | ------------------ | ----- |
| nginx (scalar) (prepared)               | 2.67 ±0.02            | 1.00×    | 374.53 M lookups/s | 0.97% |
| nginx (native) (prepared)               | 2.69 ±0.04            | 1.01×    | 371.75 M lookups/s | 1.42% |
| H2O (native) (prepared)                 | 4.48 ±0.07            | 1.68×    | 223.21 M lookups/s | 1.58% |
| H2O (scalar) (prepared)                 | 5.45 ±0.05            | 2.04×    | 183.49 M lookups/s | 1.25% |
| H2O (SSE4.2) (prepared)                 | 5.99 ±0.14            | 2.24×    | 166.94 M lookups/s | 1.98% |
| Actix Web (native) (prepared)           | 6.58 ±0.08            | 2.46×    | 151.98 M lookups/s | 1.72% |
| Actix Web (SSE4.2) (prepared)           | 6.63 ±0.02            | 2.48×    | 150.83 M lookups/s | 0.46% |
| Actix Web (scalar) (prepared)           | 6.73 ±0.03            | 2.52×    | 148.59 M lookups/s | 0.58% |
| hwire + hwire_table (native) (prepared) | 11.77 ±0.05           | 4.41×    | 84.96 M lookups/s  | 0.61% |
| hwire + hwire_table (SSE2) (prepared)   | 11.90 ±0.11           | 4.46×    | 84.03 M lookups/s  | 1.28% |
| hwire + hwire_table (scalar) (prepared) | 11.96 ±0.07           | 4.48×    | 83.61 M lookups/s  | 0.86% |
| hwire + hwire_table (SSE4.2) (prepared) | 13.37 ±0.50 †         | 5.01×    | 74.79 M lookups/s  | 2.11% |
| H2O (native) (string)                   | 14.81 ±0.13           | 5.55×    | 67.52 M lookups/s  | 1.24% |
| nginx (scalar) (string)                 | 15.95 ±0.09           | 5.97×    | 62.70 M lookups/s  | 0.79% |
| H2O (SSE4.2) (string)                   | 16.70 ±0.23           | 6.25×    | 59.88 M lookups/s  | 1.90% |
| nginx (native) (string)                 | 16.70 ±2.27 †         | 6.25×    | 59.88 M lookups/s  | 7.69% |
| hwire + hwire_table (native) (string)   | 17.27 ±0.21           | 6.47×    | 57.90 M lookups/s  | 1.72% |
| H2O (scalar) (string)                   | 17.41 ±0.57           | 6.52×    | 57.44 M lookups/s  | 1.86% |
| Actix Web (native) (string)             | 20.96 ±0.09           | 7.85×    | 47.71 M lookups/s  | 0.59% |
| Actix Web (scalar) (string)             | 21.79 ±0.06           | 8.16×    | 45.89 M lookups/s  | 0.40% |
| hwire + hwire_table (scalar) (string)   | 21.89 ±0.15           | 8.20×    | 45.68 M lookups/s  | 0.95% |
| hwire + hwire_table (SSE2) (string)     | 21.89 ±0.25           | 8.20×    | 45.68 M lookups/s  | 1.61% |
| Actix Web (SSE4.2) (string)             | 21.90 ±0.05           | 8.20×    | 45.66 M lookups/s  | 0.34% |
| hwire + hwire_table (SSE4.2) (string)   | 21.90 ±0.12           | 8.20×    | 45.66 M lookups/s  | 0.75% |

Searches Host, Accept, Cookie, User-Agent, Connection and Referer, in that order, repeated with equal frequency.


### Lookup Hit — Unknown Headers

| Implementation                          | Mean ± SD (ns/lookup) | Relative | Throughput         | RCIW  |
| --------------------------------------- | --------------------- | -------- | ------------------ | ----- |
| Actix Web (native) (prepared)           | 9.93 ±0.04            | 1.00×    | 100.70 M lookups/s | 0.59% |
| Actix Web (SSE4.2) (prepared)           | 10.05 ±0.05           | 1.01×    | 99.50 M lookups/s  | 0.75% |
| Actix Web (scalar) (prepared)           | 10.14 ±0.17           | 1.02×    | 98.62 M lookups/s  | 1.88% |
| nginx (scalar) (prepared)               | 11.66 ±0.44 †         | 1.17×    | 85.76 M lookups/s  | 2.16% |
| H2O (scalar) (prepared)                 | 12.48 ±0.09           | 1.26×    | 80.13 M lookups/s  | 0.95% |
| H2O (native) (prepared)                 | 12.78 ±0.29           | 1.29×    | 78.25 M lookups/s  | 1.87% |
| H2O (SSE4.2) (prepared)                 | 12.90 ±0.44           | 1.30×    | 77.52 M lookups/s  | 1.94% |
| nginx (native) (prepared)               | 13.21 ±0.09           | 1.33×    | 75.70 M lookups/s  | 0.96% |
| hwire + hwire_table (native) (prepared) | 13.90 ±0.07           | 1.40×    | 71.94 M lookups/s  | 0.70% |
| hwire + hwire_table (scalar) (prepared) | 14.26 ±0.30           | 1.44×    | 70.13 M lookups/s  | 1.71% |
| hwire + hwire_table (SSE2) (prepared)   | 14.71 ±1.62 †         | 1.48×    | 67.98 M lookups/s  | 6.25% |
| hwire + hwire_table (SSE4.2) (prepared) | 15.82 ±0.30           | 1.59×    | 63.21 M lookups/s  | 1.79% |
| hwire + hwire_table (native) (string)   | 20.06 ±0.10           | 2.02×    | 49.85 M lookups/s  | 0.71% |
| H2O (SSE4.2) (string)                   | 23.44 ±0.19           | 2.36×    | 42.66 M lookups/s  | 1.11% |
| hwire + hwire_table (SSE2) (string)     | 26.41 ±0.08           | 2.66×    | 37.86 M lookups/s  | 0.42% |
| hwire + hwire_table (scalar) (string)   | 26.48 ±0.46           | 2.67×    | 37.76 M lookups/s  | 1.63% |
| hwire + hwire_table (SSE4.2) (string)   | 26.52 ±0.10           | 2.67×    | 37.71 M lookups/s  | 0.54% |
| H2O (scalar) (string)                   | 27.47 ±1.23 †         | 2.77×    | 36.40 M lookups/s  | 2.54% |
| nginx (native) (string)                 | 28.99 ±0.51           | 2.92×    | 34.49 M lookups/s  | 1.64% |
| nginx (scalar) (string)                 | 29.05 ±0.62           | 2.93×    | 34.42 M lookups/s  | 1.97% |
| H2O (native) (string)                   | 29.47 ±0.31           | 2.97×    | 33.93 M lookups/s  | 1.46% |
| Actix Web (native) (string)             | 53.38 ±0.71           | 5.38×    | 18.73 M lookups/s  | 1.47% |
| Actix Web (scalar) (string)             | 54.02 ±0.17           | 5.44×    | 18.51 M lookups/s  | 0.44% |
| Actix Web (SSE4.2) (string)             | 54.17 ±0.31           | 5.46×    | 18.46 M lookups/s  | 0.79% |

Searches Sec-Fetch-Site, Sec-Fetch-Mode, Sec-Fetch-User, Sec-Fetch-Dest, Sec-CH-UA and Sec-CH-UA-Platform, in that order, repeated with equal frequency.


### Lookup Hit — Mixed Headers

| Implementation                          | Mean ± SD (ns/lookup) | Relative | Throughput         | RCIW  |
| --------------------------------------- | --------------------- | -------- | ------------------ | ----- |
| nginx (scalar) (prepared)               | 5.95 ±0.30 †          | 1.00×    | 168.07 M lookups/s | 2.82% |
| nginx (native) (prepared)               | 7.05 ±0.15            | 1.18×    | 141.84 M lookups/s | 1.79% |
| H2O (native) (prepared)                 | 7.38 ±0.15            | 1.24×    | 135.50 M lookups/s | 1.90% |
| H2O (scalar) (prepared)                 | 7.41 ±0.10            | 1.25×    | 134.95 M lookups/s | 1.81% |
| H2O (SSE4.2) (prepared)                 | 7.89 ±0.12            | 1.33×    | 126.74 M lookups/s | 1.70% |
| Actix Web (native) (prepared)           | 8.59 ±0.18            | 1.44×    | 116.41 M lookups/s | 1.95% |
| Actix Web (scalar) (prepared)           | 8.67 ±0.20            | 1.46×    | 115.34 M lookups/s | 1.75% |
| Actix Web (SSE4.2) (prepared)           | 9.20 ±0.05            | 1.55×    | 108.70 M lookups/s | 0.83% |
| hwire + hwire_table (native) (prepared) | 12.94 ±0.29           | 2.17×    | 77.28 M lookups/s  | 1.87% |
| hwire + hwire_table (SSE2) (prepared)   | 13.07 ±0.07           | 2.20×    | 76.51 M lookups/s  | 0.76% |
| hwire + hwire_table (scalar) (prepared) | 13.13 ±0.31           | 2.21×    | 76.16 M lookups/s  | 1.76% |
| hwire + hwire_table (SSE4.2) (prepared) | 14.79 ±0.35           | 2.49×    | 67.61 M lookups/s  | 1.92% |
| hwire + hwire_table (native) (string)   | 18.49 ±0.12           | 3.11×    | 54.08 M lookups/s  | 0.88% |
| H2O (SSE4.2) (string)                   | 20.05 ±0.34           | 3.37×    | 49.88 M lookups/s  | 1.83% |
| nginx (scalar) (string)                 | 22.34 ±0.25           | 3.75×    | 44.76 M lookups/s  | 1.56% |
| H2O (scalar) (string)                   | 22.53 ±0.13           | 3.79×    | 44.39 M lookups/s  | 0.78% |
| nginx (native) (string)                 | 22.66 ±0.65           | 3.81×    | 44.13 M lookups/s  | 1.95% |
| H2O (native) (string)                   | 23.15 ±0.74           | 3.89×    | 43.20 M lookups/s  | 1.82% |
| hwire + hwire_table (SSE4.2) (string)   | 24.25 ±0.09           | 4.08×    | 41.24 M lookups/s  | 0.52% |
| hwire + hwire_table (scalar) (string)   | 24.32 ±0.32           | 4.09×    | 41.12 M lookups/s  | 1.86% |
| hwire + hwire_table (SSE2) (string)     | 24.68 ±0.98 †         | 4.15×    | 40.52 M lookups/s  | 2.26% |
| Actix Web (SSE4.2) (string)             | 36.16 ±0.18           | 6.08×    | 27.65 M lookups/s  | 0.71% |
| Actix Web (native) (string)             | 36.46 ±0.41           | 6.13×    | 27.43 M lookups/s  | 1.57% |
| Actix Web (scalar) (string)             | 36.54 ±0.18           | 6.14×    | 27.37 M lookups/s  | 0.70% |

Searches Host, Sec-Fetch-Site, Cookie, Sec-Fetch-Mode, Connection and Sec-CH-UA-Platform, in that order, repeated with equal frequency.


### Lookup Miss

| Implementation                          | Mean ± SD (ns/lookup) | Relative | Throughput         | RCIW  |
| --------------------------------------- | --------------------- | -------- | ------------------ | ----- |
| hwire + hwire_table (SSE4.2) (prepared) | 4.64 ±0.06            | 1.00×    | 215.52 M lookups/s | 1.89% |
| hwire + hwire_table (native) (prepared) | 4.66 ±0.04            | 1.00×    | 214.59 M lookups/s | 1.14% |
| hwire + hwire_table (scalar) (prepared) | 4.78 ±0.14            | 1.03×    | 209.21 M lookups/s | 1.85% |
| hwire + hwire_table (SSE2) (prepared)   | 4.82 ±0.05            | 1.04×    | 207.47 M lookups/s | 1.47% |
| Actix Web (SSE4.2) (prepared)           | 5.11 ±0.06            | 1.10×    | 195.69 M lookups/s | 1.50% |
| Actix Web (scalar) (prepared)           | 5.32 ±0.03            | 1.15×    | 187.97 M lookups/s | 0.88% |
| Actix Web (native) (prepared)           | 5.97 ±0.03            | 1.29×    | 167.50 M lookups/s | 0.74% |
| hwire + hwire_table (native) (string)   | 7.99 ±0.22            | 1.72×    | 125.16 M lookups/s | 1.87% |
| hwire + hwire_table (SSE2) (string)     | 14.56 ±0.04           | 3.14×    | 68.68 M lookups/s  | 0.42% |
| hwire + hwire_table (SSE4.2) (string)   | 14.57 ±0.06           | 3.14×    | 68.63 M lookups/s  | 0.55% |
| hwire + hwire_table (scalar) (string)   | 14.62 ±0.09           | 3.15×    | 68.40 M lookups/s  | 0.85% |
| H2O (scalar) (prepared)                 | 14.67 ±0.31           | 3.16×    | 68.17 M lookups/s  | 1.95% |
| H2O (native) (prepared)                 | 14.96 ±0.54 †         | 3.22×    | 66.84 M lookups/s  | 2.03% |
| H2O (SSE4.2) (prepared)                 | 15.02 ±0.82 †         | 3.24×    | 66.58 M lookups/s  | 3.09% |
| nginx (scalar) (prepared)               | 16.51 ±0.34           | 3.56×    | 60.57 M lookups/s  | 1.90% |
| nginx (native) (prepared)               | 22.21 ±0.14           | 4.79×    | 45.02 M lookups/s  | 0.85% |
| H2O (SSE4.2) (string)                   | 27.79 ±0.37           | 5.99×    | 35.98 M lookups/s  | 1.85% |
| nginx (native) (string)                 | 28.05 ±0.25           | 6.05×    | 35.65 M lookups/s  | 1.26% |
| H2O (scalar) (string)                   | 30.71 ±0.55           | 6.62×    | 32.56 M lookups/s  | 1.65% |
| nginx (scalar) (string)                 | 31.57 ±0.30           | 6.80×    | 31.68 M lookups/s  | 1.35% |
| H2O (native) (string)                   | 33.86 ±0.31           | 7.30×    | 29.53 M lookups/s  | 1.29% |
| Actix Web (native) (string)             | 45.34 ±0.60           | 9.77×    | 22.06 M lookups/s  | 1.85% |
| Actix Web (SSE4.2) (string)             | 45.86 ±0.41           | 9.88×    | 21.81 M lookups/s  | 1.26% |
| Actix Web (scalar) (string)             | 46.28 ±0.19           | 9.97×    | 21.61 M lookups/s  | 0.59% |

Searches Hots, Accpet, Cooxie, User-Agend, Sec-CH-UA-Platforn and Referef, in that order, repeated with equal frequency.


### First Header Lookup Cost and Break-even — Complete input

Estimate the total time to parse and store a request and perform its first header lookup. Each table shows that total, the per-lookup cost, and how many lookups are needed for faster searches to recover a higher parsing and storage cost.

Totals use the displayed means: `Parse + Post-process mean + Q × lookup mean`. Lookup costs are measured on a completed warm context; the first-lookup total is estimated, not timed immediately after parsing. The crossover is the first integer Q that beats the fastest Parse + Post-process + 1 lookup implementation.


### Parse + Post-process + Lookup Hit — Known Headers (calculated)

| Implementation                            | Parse + Post-process + 1 Hit (ns) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ----------------------------------------- | --------------------------------- | -------- | ------------------------- | ------------------------ |
| hwire + hwire_table (native) (prepared)   | 466.01                            | 1.00×    | 11.77 ±0.05               | Baseline                 |
| hwire + hwire_table (native) (string)     | 471.51                            | 1.01×    | 17.27 ±0.21               | No crossover             |
| hwire + hwire_table (SSE4.2) (prepared) † | 681.07                            | 1.46×    | 13.37 ±0.50               | No crossover             |
| hwire + hwire_table (SSE4.2) (string)     | 689.60                            | 1.48×    | 21.90 ±0.12               | No crossover             |
| hwire + hwire_table (SSE2) (prepared)     | 732.71                            | 1.57×    | 11.90 ±0.11               | No crossover             |
| hwire + hwire_table (SSE2) (string)       | 742.70                            | 1.59×    | 21.89 ±0.25               | No crossover             |
| H2O (native) (prepared)                   | 825.39                            | 1.77×    | 4.48 ±0.07                | 51                       |
| H2O (native) (string)                     | 835.72                            | 1.79×    | 14.81 ±0.13               | No crossover             |
| H2O (SSE4.2) (prepared)                   | 845.35                            | 1.81×    | 5.99 ±0.14                | 67                       |
| H2O (SSE4.2) (string)                     | 856.06                            | 1.84×    | 16.70 ±0.23               | No crossover             |
| hwire + hwire_table (scalar) (prepared)   | 918.20                            | 1.97×    | 11.96 ±0.07               | No crossover             |
| hwire + hwire_table (scalar) (string)     | 928.13                            | 1.99×    | 21.89 ±0.15               | No crossover             |
| H2O (scalar) (prepared)                   | 1046.43                           | 2.25×    | 5.45 ±0.05                | 93                       |
| H2O (scalar) (string)                     | 1058.39                           | 2.27×    | 17.41 ±0.57               | No crossover             |
| nginx (scalar) (prepared)                 | 1155.91                           | 2.48×    | 2.67 ±0.02                | 77                       |
| nginx (scalar) (string)                   | 1169.19                           | 2.51×    | 15.95 ±0.09               | No crossover             |
| nginx (native) (prepared)                 | 1268.19                           | 2.72×    | 2.69 ±0.04                | 90                       |
| nginx (native) (string) †                 | 1282.20                           | 2.75×    | 16.70 ±2.27               | No crossover             |
| Actix Web (native) (prepared)             | 1391.21                           | 2.99×    | 6.58 ±0.08                | 180                      |
| Actix Web (native) (string)               | 1405.59                           | 3.02×    | 20.96 ±0.09               | No crossover             |
| Actix Web (scalar) (prepared)             | 1457.41                           | 3.13×    | 6.73 ±0.03                | 198                      |
| Actix Web (scalar) (string)               | 1472.47                           | 3.16×    | 21.79 ±0.06               | No crossover             |
| Actix Web (SSE4.2) (prepared) †           | 1618.92                           | 3.47×    | 6.63 ±0.02                | 226                      |
| Actix Web (SSE4.2) (string) †             | 1634.19                           | 3.51×    | 21.90 ±0.05               | No crossover             |

Parse + Post-process + 1 lookup baseline: hwire + hwire_table (native) (prepared). Each Relative uses the fastest total in its column.
No crossover: it cannot overtake under this model. The crossover is the first integer Q giving a strictly lower total.


### Parse + Post-process + Lookup Hit — Unknown Headers (calculated)

| Implementation                          | Parse + Post-process + 1 Hit (ns) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| --------------------------------------- | --------------------------------- | -------- | ------------------------- | ------------------------ |
| hwire + hwire_table (native) (prepared) | 468.14                            | 1.00×    | 13.90 ±0.07               | Baseline                 |
| hwire + hwire_table (native) (string)   | 474.30                            | 1.01×    | 20.06 ±0.10               | No crossover             |
| hwire + hwire_table (SSE4.2) (prepared) | 683.52                            | 1.46×    | 15.82 ±0.30               | No crossover             |
| hwire + hwire_table (SSE4.2) (string)   | 694.22                            | 1.48×    | 26.52 ±0.10               | No crossover             |
| hwire + hwire_table (SSE2) (prepared) † | 735.52                            | 1.57×    | 14.71 ±1.62               | No crossover             |
| hwire + hwire_table (SSE2) (string)     | 747.22                            | 1.60×    | 26.41 ±0.08               | No crossover             |
| H2O (native) (prepared)                 | 833.69                            | 1.78×    | 12.78 ±0.29               | 328                      |
| H2O (native) (string)                   | 850.38                            | 1.82×    | 29.47 ±0.31               | No crossover             |
| H2O (SSE4.2) (prepared)                 | 852.26                            | 1.82×    | 12.90 ±0.44               | 386                      |
| H2O (SSE4.2) (string)                   | 862.80                            | 1.84×    | 23.44 ±0.19               | No crossover             |
| hwire + hwire_table (scalar) (prepared) | 920.50                            | 1.97×    | 14.26 ±0.30               | No crossover             |
| hwire + hwire_table (scalar) (string)   | 932.72                            | 1.99×    | 26.48 ±0.46               | No crossover             |
| H2O (scalar) (prepared)                 | 1053.46                           | 2.25×    | 12.48 ±0.09               | 414                      |
| H2O (scalar) (string) †                 | 1068.45                           | 2.28×    | 27.47 ±1.23               | No crossover             |
| nginx (scalar) (prepared) †             | 1164.90                           | 2.49×    | 11.66 ±0.44               | 313                      |
| nginx (scalar) (string)                 | 1182.29                           | 2.53×    | 29.05 ±0.62               | No crossover             |
| nginx (native) (prepared)               | 1278.71                           | 2.73×    | 13.21 ±0.09               | 1176                     |
| nginx (native) (string)                 | 1294.49                           | 2.77×    | 28.99 ±0.51               | No crossover             |
| Actix Web (native) (prepared)           | 1394.56                           | 2.98×    | 9.93 ±0.04                | 235                      |
| Actix Web (native) (string)             | 1438.01                           | 3.07×    | 53.38 ±0.71               | No crossover             |
| Actix Web (scalar) (prepared)           | 1460.82                           | 3.12×    | 10.14 ±0.17               | 266                      |
| Actix Web (scalar) (string)             | 1504.70                           | 3.21×    | 54.02 ±0.17               | No crossover             |
| Actix Web (SSE4.2) (prepared) †         | 1622.34                           | 3.47×    | 10.05 ±0.05               | 301                      |
| Actix Web (SSE4.2) (string) †           | 1666.46                           | 3.56×    | 54.17 ±0.31               | No crossover             |

Parse + Post-process + 1 lookup baseline: hwire + hwire_table (native) (prepared). Each Relative uses the fastest total in its column.
No crossover: it cannot overtake under this model. The crossover is the first integer Q giving a strictly lower total.


### Parse + Post-process + Lookup Hit — Mixed Headers (calculated)

| Implementation                          | Parse + Post-process + 1 Hit (ns) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| --------------------------------------- | --------------------------------- | -------- | ------------------------- | ------------------------ |
| hwire + hwire_table (native) (prepared) | 467.18                            | 1.00×    | 12.94 ±0.29               | Baseline                 |
| hwire + hwire_table (native) (string)   | 472.73                            | 1.01×    | 18.49 ±0.12               | No crossover             |
| hwire + hwire_table (SSE4.2) (prepared) | 682.49                            | 1.46×    | 14.79 ±0.35               | No crossover             |
| hwire + hwire_table (SSE4.2) (string)   | 691.95                            | 1.48×    | 24.25 ±0.09               | No crossover             |
| hwire + hwire_table (SSE2) (prepared)   | 733.88                            | 1.57×    | 13.07 ±0.07               | No crossover             |
| hwire + hwire_table (SSE2) (string) †   | 745.49                            | 1.60×    | 24.68 ±0.98               | No crossover             |
| H2O (native) (prepared)                 | 828.29                            | 1.77×    | 7.38 ±0.15                | 66                       |
| H2O (native) (string)                   | 844.06                            | 1.81×    | 23.15 ±0.74               | No crossover             |
| H2O (SSE4.2) (prepared)                 | 847.25                            | 1.81×    | 7.89 ±0.12                | 77                       |
| H2O (SSE4.2) (string)                   | 859.41                            | 1.84×    | 20.05 ±0.34               | No crossover             |
| hwire + hwire_table (scalar) (prepared) | 919.37                            | 1.97×    | 13.13 ±0.31               | No crossover             |
| hwire + hwire_table (scalar) (string)   | 930.56                            | 1.99×    | 24.32 ±0.32               | No crossover             |
| H2O (scalar) (prepared)                 | 1048.39                           | 2.24×    | 7.41 ±0.10                | 107                      |
| H2O (scalar) (string)                   | 1063.51                           | 2.28×    | 22.53 ±0.13               | No crossover             |
| nginx (scalar) (prepared) †             | 1159.19                           | 2.48×    | 5.95 ±0.30                | 101                      |
| nginx (scalar) (string)                 | 1175.58                           | 2.52×    | 22.34 ±0.25               | No crossover             |
| nginx (native) (prepared)               | 1272.55                           | 2.72×    | 7.05 ±0.15                | 138                      |
| nginx (native) (string)                 | 1288.16                           | 2.76×    | 22.66 ±0.65               | No crossover             |
| Actix Web (native) (prepared)           | 1393.22                           | 2.98×    | 8.59 ±0.18                | 214                      |
| Actix Web (native) (string)             | 1421.09                           | 3.04×    | 36.46 ±0.41               | No crossover             |
| Actix Web (scalar) (prepared)           | 1459.35                           | 3.12×    | 8.67 ±0.20                | 234                      |
| Actix Web (scalar) (string)             | 1487.22                           | 3.18×    | 36.54 ±0.18               | No crossover             |
| Actix Web (SSE4.2) (prepared) †         | 1621.49                           | 3.47×    | 9.20 ±0.05                | 310                      |
| Actix Web (SSE4.2) (string) †           | 1648.45                           | 3.53×    | 36.16 ±0.18               | No crossover             |

Parse + Post-process + 1 lookup baseline: hwire + hwire_table (native) (prepared). Each Relative uses the fastest total in its column.
No crossover: it cannot overtake under this model. The crossover is the first integer Q giving a strictly lower total.


### Parse + Post-process + Lookup Miss (calculated)

| Implementation                          | Parse + Post-process + 1 Miss (ns) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| --------------------------------------- | ---------------------------------- | -------- | -------------------------- | ------------------------ |
| hwire + hwire_table (native) (prepared) | 458.90                             | 1.00×    | 4.66 ±0.04                 | Baseline                 |
| hwire + hwire_table (native) (string)   | 462.23                             | 1.01×    | 7.99 ±0.22                 | No crossover             |
| hwire + hwire_table (SSE4.2) (prepared) | 672.34                             | 1.47×    | 4.64 ±0.06                 | 10674                    |
| hwire + hwire_table (SSE4.2) (string)   | 682.27                             | 1.49×    | 14.57 ±0.06                | No crossover             |
| hwire + hwire_table (SSE2) (prepared)   | 725.63                             | 1.58×    | 4.82 ±0.05                 | No crossover             |
| hwire + hwire_table (SSE2) (string)     | 735.37                             | 1.60×    | 14.56 ±0.04                | No crossover             |
| H2O (native) (prepared) †               | 835.87                             | 1.82×    | 14.96 ±0.54                | No crossover             |
| H2O (SSE4.2) (prepared) †               | 854.38                             | 1.86×    | 15.02 ±0.82                | No crossover             |
| H2O (native) (string)                   | 854.77                             | 1.86×    | 33.86 ±0.31                | No crossover             |
| H2O (SSE4.2) (string)                   | 867.15                             | 1.89×    | 27.79 ±0.37                | No crossover             |
| hwire + hwire_table (scalar) (prepared) | 911.02                             | 1.99×    | 4.78 ±0.14                 | No crossover             |
| hwire + hwire_table (scalar) (string)   | 920.86                             | 2.01×    | 14.62 ±0.09                | No crossover             |
| H2O (scalar) (prepared)                 | 1055.65                            | 2.30×    | 14.67 ±0.31                | No crossover             |
| H2O (scalar) (string)                   | 1071.69                            | 2.34×    | 30.71 ±0.55                | No crossover             |
| nginx (scalar) (prepared)               | 1169.75                            | 2.55×    | 16.51 ±0.34                | No crossover             |
| nginx (scalar) (string)                 | 1184.81                            | 2.58×    | 31.57 ±0.30                | No crossover             |
| nginx (native) (prepared)               | 1287.71                            | 2.81×    | 22.21 ±0.14                | No crossover             |
| nginx (native) (string)                 | 1293.55                            | 2.82×    | 28.05 ±0.25                | No crossover             |
| Actix Web (native) (prepared)           | 1390.60                            | 3.03×    | 5.97 ±0.03                 | No crossover             |
| Actix Web (native) (string)             | 1429.97                            | 3.12×    | 45.34 ±0.60                | No crossover             |
| Actix Web (scalar) (prepared)           | 1456.00                            | 3.17×    | 5.32 ±0.03                 | No crossover             |
| Actix Web (scalar) (string)             | 1496.96                            | 3.26×    | 46.28 ±0.19                | No crossover             |
| Actix Web (SSE4.2) (prepared) †         | 1617.40                            | 3.52×    | 5.11 ±0.06                 | No crossover             |
| Actix Web (SSE4.2) (string) †           | 1658.15                            | 3.61×    | 45.86 ±0.41                | No crossover             |

Parse + Post-process + 1 lookup baseline: hwire + hwire_table (native) (prepared). Each Relative uses the fastest total in its column.
No crossover: it cannot overtake under this model. The crossover is the first integer Q giving a strictly lower total.


---


## Browser GET with Authorization and Session Cookie

Synthetic browser/CDN request with a JWT-shaped Authorization value and a large session Cookie. Authentication and signature verification are not measured.

<details>
<summary>Message (4201 bytes)</summary>

```http
GET /search?q=cache%20locality&page=2&sort=recent&lang=ja HTTP/1.1
Host: app.example.com
Connection: keep-alive
Upgrade-Insecure-Requests: 1
User-Agent: Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36
Accept: text/html,application/xhtml+xml,application/xml;q=0.9,image/avif,image/webp,*/*;q=0.8
Accept-Encoding: br, gzip
Accept-Language: ja,en-US;q=0.9,en;q=0.8
Sec-Fetch-Site: same-origin
Sec-Fetch-Mode: navigate
Sec-Fetch-User: ?1
Sec-Fetch-Dest: document
Sec-CH-UA: "Chromium";v="131", "Not_A Brand";v="24"
Sec-CH-UA-Mobile: ?0
Sec-CH-UA-Platform: "macOS"
Referer: https://app.example.com/
Priority: u=0, i
Authorization: Bearer eyJhbGciOiJSUzI1NiIsInR5cCI6IkpXVCJ9.eyJpc3MiOiJodHRwczovL2xvZ2luLmV4YW1wbGUuY29tIiwic3ViIjoidXNlci0xMjMiLCJhdWQiOiJhcHAuZXhhbXBsZS5jb20iLCJleHAiOjIwMDAwMDAwMDAsInJvbGVzIjpbInVzZXIiXSwiY2xhaW1zIjoiYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhYWFhIn0.c3ludGhldGljLXNpZ25hdHVyZXN5bnRoZXRpYy1zaWduYXR1cmVzeW50aGV0aWMtc2lnbmF0dXJlc3ludGhldGljLXNpZ25hdHVyZXN5bnRoZXRpYy1zaWduYXR1cmVzeW50aGV0aWMtc2lnbmF0dXJlc3ludGhldGljLXNpZ25hdHVyZXN5bnRoZXRpYy1zaWduYXR1cmVzeW50aGV0aWMtc2lnbmF0dXJlc3ludGhldGljLXNpZ25hdHVyZXN5bnRoZXRpYy1zaWduYXR1cmVzeW50aGV0aWMtc2lnbmF0dXJlc3ludGhldGljLXNpZ25hdHVyZXN5bnRoZXRpYy1zaWduYXR1cmVzeW50aGV0aWMtc2lnbmF0dXJl
Cookie: session=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef; csrf=abcdef0123456789; locale=ja_JP
CF-Connecting-IP: 192.0.2.1
X-Forwarded-For: 192.0.2.1
X-Forwarded-Proto: https
Cf-Ray: 8a1234567890abcd-NRT

```

</details>

Supported CPU builds; memory preallocated (system allocation excluded); application header limit 128; headers only.

Parse + Post-process includes initialization, HTTP parsing and native header storage, including any growth. Query decomposition, decoding and storage are excluded. Input preparation and context cleanup are outside timing.

† Target RCIW was not reached; calculated totals inherit the marker from either component.


### Parse + Post-process — Complete Input

| Implementation               | Mean ± SD (ns/request) | Relative | Throughput   | RCIW  |
| ---------------------------- | ---------------------- | -------- | ------------ | ----- |
| hwire + hwire_table (native) | 685.76 ±12.37          | 1.00×    | 1.46 M req/s | 1.97% |
| hwire + hwire_table (SSE4.2) | 910.18 ±3.63           | 1.33×    | 1.10 M req/s | 0.56% |
| hwire + hwire_table (SSE2)   | 938.97 ±13.41          | 1.37×    | 1.06 M req/s | 1.56% |
| H2O (native)                 | 1077.74 ±19.22         | 1.57×    | 0.93 M req/s | 1.95% |
| H2O (SSE4.2)                 | 1088.86 ±16.41         | 1.59×    | 0.92 M req/s | 1.65% |
| Actix Web (native)           | 1886.78 ±15.03         | 2.75×    | 0.53 M req/s | 1.11% |
| Actix Web (scalar)           | 1969.60 ±5.80          | 2.87×    | 0.51 M req/s | 0.41% |
| hwire + hwire_table (scalar) | 1971.23 ±28.16         | 2.87×    | 0.51 M req/s | 2.00% |
| H2O (scalar)                 | 1973.17 ±24.74         | 2.88×    | 0.51 M req/s | 1.75% |
| Actix Web (SSE4.2)           | 2462.13 ±14.66         | 3.59×    | 0.41 M req/s | 0.83% |
| nginx (scalar)               | 2770.69 ±13.93         | 4.04×    | 0.36 M req/s | 0.70% |
| nginx (native)               | 2829.14 ±11.10         | 4.13×    | 0.35 M req/s | 0.55% |


### Incomplete-input handling

| Implementation | First call | Second call |
| --- | --- | --- |
| hwire + hwire_table | Parse the prefix and store completed headers through callbacks | Clear the partial table index and reparse accumulated input; callbacks run again |
| nginx | Retain parser state, buffer position and completed headers | Resume from the consumed position and append newly completed headers |
| H2O | Pass the prefix to picohttpparser; leave native header conversion until completion | Pass accumulated input and the previous length (`last_len`), then populate native storage once |
| Actix Web | Parse the prefix into temporary httparse state and stack headers | Recreate temporary parsing state, parse accumulated input and convert to native storage once |

Request initialization occurs once per message. Input copying, arena reset and
context cleanup remain outside timing; partial-index clearing and repeated
parsing are inside timing. The same complete-input baseline isolates the extra
cost of each retry strategy for this fixture. Authentication is not performed.


### Two-call Input Scenarios

The same 4201-byte request is exposed in two calls, first through byte 2100 (50%) or 3780 (90%), then through the end. Both attempts, required partial-storage reset and final post-processing are timed together. No arrival delay, socket I/O or receive-buffer copying is measured. Vs complete input compares each build with its own complete-input result. These controlled scenarios do not imply a real-world fragmentation frequency.


### Split at 50% — Parse + Post-process

| Implementation               | Mean ± SD (ns/request) | Relative | Vs complete input | RCIW  |
| ---------------------------- | ---------------------- | -------- | ----------------- | ----- |
| hwire + hwire_table (native) | 1120.52 ±6.39          | 1.00×    | 1.63×             | 0.80% |
| hwire + hwire_table (SSE4.2) | 1496.01 ±4.14          | 1.34×    | 1.64×             | 0.39% |
| hwire + hwire_table (SSE2)   | 1564.64 ±7.95          | 1.40×    | 1.67×             | 0.71% |
| Actix Web (native)           | 2363.23 ±32.26         | 2.11×    | 1.25×             | 1.91% |
| H2O (native)                 | 2427.43 ±39.00         | 2.17×    | 2.25×             | 1.76% |
| H2O (SSE4.2)                 | 2447.80 ±30.98         | 2.18×    | 2.25×             | 1.77% |
| Actix Web (scalar)           | 2456.20 ±37.88         | 2.19×    | 1.25×             | 1.69% |
| nginx (native)               | 2862.47 ±12.71         | 2.55×    | 1.01×             | 0.62% |
| hwire + hwire_table (scalar) | 3073.43 ±18.68         | 2.74×    | 1.56×             | 0.85% |
| Actix Web (SSE4.2)           | 3276.97 ±165.60 †      | 2.92×    | 1.33×             | 2.87% |
| nginx (scalar)               | 3617.84 ±253.35 †      | 3.23×    | 1.31×             | 3.97% |
| H2O (scalar)                 | 3736.89 ±19.11         | 3.33×    | 1.89×             | 0.72% |


### Split at 90% — Parse + Post-process

| Implementation               | Mean ± SD (ns/request) | Relative | Vs complete input | RCIW  |
| ---------------------------- | ---------------------- | -------- | ----------------- | ----- |
| hwire + hwire_table (native) | 1240.60 ±4.83          | 1.00×    | 1.81×             | 0.54% |
| hwire + hwire_table (SSE4.2) | 1627.34 ±6.38          | 1.31×    | 1.79×             | 0.55% |
| hwire + hwire_table (SSE2)   | 1700.84 ±35.59         | 1.37×    | 1.81×             | 1.72% |
| H2O (native)                 | 1724.23 ±29.50         | 1.39×    | 1.60×             | 1.87% |
| H2O (SSE4.2)                 | 1758.52 ±51.25         | 1.42×    | 1.62×             | 1.99% |
| Actix Web (native)           | 2624.60 ±35.26         | 2.12×    | 1.39×             | 1.47% |
| Actix Web (scalar)           | 2769.35 ±276.11 †      | 2.23×    | 1.41×             | 5.65% |
| nginx (native)               | 2862.81 ±11.34         | 2.31×    | 1.01×             | 0.55% |
| H2O (scalar)                 | 3381.55 ±16.39         | 2.73×    | 1.71×             | 0.68% |
| hwire + hwire_table (scalar) | 3637.57 ±20.10         | 2.93×    | 1.85×             | 0.77% |
| Actix Web (SSE4.2)           | 3654.64 ±17.25         | 2.95×    | 1.48×             | 0.66% |
| nginx (scalar)               | 3715.16 ±40.13         | 2.99×    | 1.34×             | 1.51% |


### First Header Lookup Cost and Break-even — 50% split

Estimate the total time to parse and store a request and perform its first header lookup. Each table shows that total, the per-lookup cost, and how many lookups are needed for faster searches to recover a higher parsing and storage cost.

The parsing component uses the displayed 50% split Parse + Post-process mean: the cumulative time for both attempts, required storage reset and final conversion. Lookup costs reuse the displayed completed-context lookup means for this same input.

Totals use the displayed means: `Parse + Post-process mean + Q × lookup mean`. Lookup costs are measured on a completed warm context; the first-lookup total is estimated, not timed immediately after parsing. The crossover is the first integer Q that beats the fastest Parse + Post-process + 1 lookup implementation.


### 50% split — Parse + Post-process + Lookup Hit — Known Headers (calculated)

| Implementation                            | Parse + Post-process + 1 Hit (ns) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ----------------------------------------- | --------------------------------- | -------- | ------------------------- | ------------------------ |
| hwire + hwire_table (native) (prepared)   | 1132.34                           | 1.00×    | 11.82 ±0.08               | Baseline                 |
| hwire + hwire_table (native) (string)     | 1137.73                           | 1.00×    | 17.21 ±0.08               | No crossover             |
| hwire + hwire_table (SSE4.2) (prepared) † | 1509.33                           | 1.33×    | 13.32 ±0.53               | No crossover             |
| hwire + hwire_table (SSE4.2) (string)     | 1517.89                           | 1.34×    | 21.88 ±0.10               | No crossover             |
| hwire + hwire_table (SSE2) (prepared)     | 1576.66                           | 1.39×    | 12.02 ±0.23               | No crossover             |
| hwire + hwire_table (SSE2) (string)       | 1586.70                           | 1.40×    | 22.06 ±0.55               | No crossover             |
| Actix Web (native) (prepared)             | 2369.75                           | 2.09×    | 6.52 ±0.09                | 235                      |
| Actix Web (native) (string)               | 2384.16                           | 2.11×    | 20.93 ±0.21               | No crossover             |
| H2O (native) (prepared)                   | 2432.49                           | 2.15×    | 5.06 ±0.12                | 194                      |
| H2O (native) (string)                     | 2442.20                           | 2.16×    | 14.77 ±0.46               | No crossover             |
| H2O (SSE4.2) (prepared) †                 | 2454.22                           | 2.17×    | 6.42 ±0.37                | 246                      |
| Actix Web (scalar) (prepared)             | 2462.92                           | 2.18×    | 6.72 ±0.04                | 262                      |
| H2O (SSE4.2) (string)                     | 2464.13                           | 2.18×    | 16.33 ±0.53               | No crossover             |
| Actix Web (scalar) (string)               | 2477.90                           | 2.19×    | 21.70 ±0.12               | No crossover             |
| nginx (native) (prepared)                 | 2865.14                           | 2.53×    | 2.67 ±0.03                | 191                      |
| nginx (native) (string)                   | 2878.37                           | 2.54×    | 15.90 ±0.13               | No crossover             |
| hwire + hwire_table (scalar) (prepared)   | 3085.46                           | 2.72×    | 12.03 ±0.15               | No crossover             |
| hwire + hwire_table (scalar) (string)     | 3095.34                           | 2.73×    | 21.91 ±0.10               | No crossover             |
| Actix Web (SSE4.2) (prepared) †           | 3283.68                           | 2.90×    | 6.71 ±0.16                | 423                      |
| Actix Web (SSE4.2) (string) †             | 3298.98                           | 2.91×    | 22.01 ±0.30               | No crossover             |
| nginx (scalar) (prepared) †               | 3620.52                           | 3.20×    | 2.68 ±0.04                | 274                      |
| nginx (scalar) (string) †                 | 3633.62                           | 3.21×    | 15.78 ±0.17               | No crossover             |
| H2O (scalar) (prepared) †                 | 3741.49                           | 3.30×    | 4.60 ±0.24                | 363                      |
| H2O (scalar) (string) †                   | 3753.78                           | 3.32×    | 16.89 ±0.99               | No crossover             |

Parse + Post-process + 1 lookup baseline: hwire + hwire_table (native) (prepared). Each Relative uses the fastest total in its column.
No crossover: it cannot overtake under this model. The crossover is the first integer Q giving a strictly lower total.


### 50% split — Parse + Post-process + Lookup Hit — Unknown Headers (calculated)

| Implementation                            | Parse + Post-process + 1 Hit (ns) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ----------------------------------------- | --------------------------------- | -------- | ------------------------- | ------------------------ |
| hwire + hwire_table (native) (prepared)   | 1134.48                           | 1.00×    | 13.96 ±0.25               | Baseline                 |
| hwire + hwire_table (native) (string)     | 1140.61                           | 1.01×    | 20.09 ±0.23               | No crossover             |
| hwire + hwire_table (SSE4.2) (prepared) † | 1512.00                           | 1.33×    | 15.99 ±1.01               | No crossover             |
| hwire + hwire_table (SSE4.2) (string)     | 1522.49                           | 1.34×    | 26.48 ±0.13               | No crossover             |
| hwire + hwire_table (SSE2) (prepared)     | 1578.85                           | 1.39×    | 14.21 ±0.10               | No crossover             |
| hwire + hwire_table (SSE2) (string)       | 1591.19                           | 1.40×    | 26.55 ±0.30               | No crossover             |
| Actix Web (native) (prepared)             | 2373.20                           | 2.09×    | 9.97 ±0.21                | 312                      |
| Actix Web (native) (string)               | 2416.15                           | 2.13×    | 52.92 ±0.19               | No crossover             |
| H2O (native) (prepared)                   | 2439.88                           | 2.15×    | 12.45 ±0.17               | 866                      |
| H2O (SSE4.2) (prepared)                   | 2460.90                           | 2.17×    | 13.10 ±0.17               | 1544                     |
| H2O (native) (string) †                   | 2461.25                           | 2.17×    | 33.82 ±2.17               | No crossover             |
| Actix Web (scalar) (prepared)             | 2466.30                           | 2.17×    | 10.10 ±0.08               | 347                      |
| H2O (SSE4.2) (string)                     | 2471.24                           | 2.18×    | 23.44 ±0.41               | No crossover             |
| Actix Web (scalar) (string)               | 2510.22                           | 2.21×    | 54.02 ±0.17               | No crossover             |
| nginx (native) (prepared)                 | 2875.76                           | 2.53×    | 13.29 ±0.16               | 2600                     |
| nginx (native) (string)                   | 2892.20                           | 2.55×    | 29.73 ±0.14               | No crossover             |
| hwire + hwire_table (scalar) (prepared)   | 3087.77                           | 2.72×    | 14.34 ±0.28               | No crossover             |
| hwire + hwire_table (scalar) (string)     | 3100.23                           | 2.73×    | 26.80 ±0.21               | No crossover             |
| Actix Web (SSE4.2) (prepared) †           | 3287.06                           | 2.90×    | 10.09 ±0.07               | 558                      |
| Actix Web (SSE4.2) (string) †             | 3330.93                           | 2.94×    | 53.96 ±0.46               | No crossover             |
| nginx (scalar) (prepared) †               | 3630.02                           | 3.20×    | 12.18 ±0.33               | 1403                     |
| nginx (scalar) (string) †                 | 3646.68                           | 3.21×    | 28.84 ±0.21               | No crossover             |
| H2O (scalar) (prepared)                   | 3749.58                           | 3.31×    | 12.69 ±0.07               | 2061                     |
| H2O (scalar) (string)                     | 3762.89                           | 3.32×    | 26.00 ±0.32               | No crossover             |

Parse + Post-process + 1 lookup baseline: hwire + hwire_table (native) (prepared). Each Relative uses the fastest total in its column.
No crossover: it cannot overtake under this model. The crossover is the first integer Q giving a strictly lower total.


### 50% split — Parse + Post-process + Lookup Hit — Mixed Headers (calculated)

| Implementation                          | Parse + Post-process + 1 Hit (ns) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| --------------------------------------- | --------------------------------- | -------- | ------------------------- | ------------------------ |
| hwire + hwire_table (native) (prepared) | 1133.36                           | 1.00×    | 12.84 ±0.05               | Baseline                 |
| hwire + hwire_table (native) (string)   | 1139.11                           | 1.01×    | 18.59 ±0.47               | No crossover             |
| hwire + hwire_table (SSE4.2) (prepared) | 1510.76                           | 1.33×    | 14.75 ±0.31               | No crossover             |
| hwire + hwire_table (SSE4.2) (string)   | 1520.40                           | 1.34×    | 24.39 ±0.38               | No crossover             |
| hwire + hwire_table (SSE2) (prepared)   | 1577.73                           | 1.39×    | 13.09 ±0.10               | No crossover             |
| hwire + hwire_table (SSE2) (string)     | 1589.05                           | 1.40×    | 24.41 ±0.69               | No crossover             |
| Actix Web (native) (prepared)           | 2371.77                           | 2.09×    | 8.54 ±0.09                | 290                      |
| Actix Web (native) (string)             | 2399.66                           | 2.12×    | 36.43 ±0.10               | No crossover             |
| H2O (native) (prepared)                 | 2434.56                           | 2.15×    | 7.13 ±0.06                | 229                      |
| H2O (native) (string)                   | 2449.55                           | 2.16×    | 22.12 ±0.24               | No crossover             |
| H2O (SSE4.2) (prepared) †               | 2455.84                           | 2.17×    | 8.04 ±0.46                | 277                      |
| Actix Web (scalar) (prepared)           | 2464.76                           | 2.17×    | 8.56 ±0.09                | 313                      |
| H2O (SSE4.2) (string)                   | 2467.35                           | 2.18×    | 19.55 ±0.13               | No crossover             |
| Actix Web (scalar) (string)             | 2492.43                           | 2.20×    | 36.23 ±0.34               | No crossover             |
| nginx (native) (prepared)               | 2869.27                           | 2.53×    | 6.80 ±0.11                | 289                      |
| nginx (native) (string)                 | 2884.88                           | 2.55×    | 22.41 ±0.14               | No crossover             |
| hwire + hwire_table (scalar) (prepared) | 3086.55                           | 2.72×    | 13.12 ±0.11               | No crossover             |
| hwire + hwire_table (scalar) (string)   | 3097.97                           | 2.73×    | 24.54 ±0.53               | No crossover             |
| Actix Web (SSE4.2) (prepared) †         | 3286.21                           | 2.90×    | 9.24 ±0.09                | 600                      |
| Actix Web (SSE4.2) (string) †           | 3313.11                           | 2.92×    | 36.14 ±0.23               | No crossover             |
| nginx (scalar) (prepared) †             | 3623.37                           | 3.20×    | 5.53 ±0.13                | 342                      |
| nginx (scalar) (string) †               | 3640.10                           | 3.21×    | 22.26 ±0.14               | No crossover             |
| H2O (scalar) (prepared) †               | 3744.12                           | 3.30×    | 7.23 ±0.38                | 467                      |
| H2O (scalar) (string)                   | 3758.61                           | 3.32×    | 21.72 ±0.43               | No crossover             |

Parse + Post-process + 1 lookup baseline: hwire + hwire_table (native) (prepared). Each Relative uses the fastest total in its column.
No crossover: it cannot overtake under this model. The crossover is the first integer Q giving a strictly lower total.


### 50% split — Parse + Post-process + Lookup Miss (calculated)

| Implementation                          | Parse + Post-process + 1 Miss (ns) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| --------------------------------------- | ---------------------------------- | -------- | -------------------------- | ------------------------ |
| hwire + hwire_table (native) (prepared) | 1125.16                            | 1.00×    | 4.64 ±0.05                 | Baseline                 |
| hwire + hwire_table (native) (string)   | 1128.45                            | 1.00×    | 7.93 ±0.07                 | No crossover             |
| hwire + hwire_table (SSE4.2) (prepared) | 1500.62                            | 1.33×    | 4.61 ±0.01                 | 12517                    |
| hwire + hwire_table (SSE4.2) (string)   | 1510.63                            | 1.34×    | 14.62 ±0.12                | No crossover             |
| hwire + hwire_table (SSE2) (prepared)   | 1569.37                            | 1.39×    | 4.73 ±0.02                 | No crossover             |
| hwire + hwire_table (SSE2) (string)     | 1579.24                            | 1.40×    | 14.60 ±0.19                | No crossover             |
| Actix Web (native) (prepared)           | 2368.80                            | 2.11×    | 5.57 ±0.05                 | No crossover             |
| Actix Web (native) (string)             | 2408.35                            | 2.14×    | 45.12 ±0.21                | No crossover             |
| H2O (native) (prepared) †               | 2444.22                            | 2.17×    | 16.79 ±1.35                | No crossover             |
| Actix Web (scalar) (prepared)           | 2461.76                            | 2.19×    | 5.56 ±0.07                 | No crossover             |
| H2O (native) (string)                   | 2461.95                            | 2.19×    | 34.52 ±0.42                | No crossover             |
| H2O (SSE4.2) (prepared)                 | 2463.50                            | 2.19×    | 15.70 ±0.25                | No crossover             |
| H2O (SSE4.2) (string)                   | 2475.53                            | 2.20×    | 27.73 ±0.13                | No crossover             |
| Actix Web (scalar) (string) †           | 2503.34                            | 2.22×    | 47.14 ±2.81                | No crossover             |
| nginx (native) (prepared)               | 2884.03                            | 2.56×    | 21.56 ±0.44                | No crossover             |
| nginx (native) (string)                 | 2892.16                            | 2.57×    | 29.69 ±0.32                | No crossover             |
| hwire + hwire_table (scalar) (prepared) | 3078.28                            | 2.74×    | 4.85 ±0.05                 | No crossover             |
| hwire + hwire_table (scalar) (string)   | 3088.25                            | 2.74×    | 14.82 ±0.24                | No crossover             |
| Actix Web (SSE4.2) (prepared) †         | 3282.61                            | 2.92×    | 5.64 ±0.66                 | No crossover             |
| Actix Web (SSE4.2) (string) †           | 3323.14                            | 2.95×    | 46.17 ±0.18                | No crossover             |
| nginx (scalar) (prepared) †             | 3635.81                            | 3.23×    | 17.97 ±0.17                | No crossover             |
| nginx (scalar) (string) †               | 3650.08                            | 3.24×    | 32.24 ±0.38                | No crossover             |
| H2O (scalar) (prepared)                 | 3752.64                            | 3.34×    | 15.75 ±0.31                | No crossover             |
| H2O (scalar) (string)                   | 3768.09                            | 3.35×    | 31.20 ±0.33                | No crossover             |

Parse + Post-process + 1 lookup baseline: hwire + hwire_table (native) (prepared). Each Relative uses the fastest total in its column.
No crossover: it cannot overtake under this model. The crossover is the first integer Q giving a strictly lower total.


### First Header Lookup Cost and Break-even — 90% split

Estimate the total time to parse and store a request and perform its first header lookup. Each table shows that total, the per-lookup cost, and how many lookups are needed for faster searches to recover a higher parsing and storage cost.

The parsing component uses the displayed 90% split Parse + Post-process mean: the cumulative time for both attempts, required storage reset and final conversion. Lookup costs reuse the displayed completed-context lookup means for this same input.

Totals use the displayed means: `Parse + Post-process mean + Q × lookup mean`. Lookup costs are measured on a completed warm context; the first-lookup total is estimated, not timed immediately after parsing. The crossover is the first integer Q that beats the fastest Parse + Post-process + 1 lookup implementation.


### 90% split — Parse + Post-process + Lookup Hit — Known Headers (calculated)

| Implementation                            | Parse + Post-process + 1 Hit (ns) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ----------------------------------------- | --------------------------------- | -------- | ------------------------- | ------------------------ |
| hwire + hwire_table (native) (prepared)   | 1252.42                           | 1.00×    | 11.82 ±0.08               | Baseline                 |
| hwire + hwire_table (native) (string)     | 1257.81                           | 1.00×    | 17.21 ±0.08               | No crossover             |
| hwire + hwire_table (SSE4.2) (prepared) † | 1640.66                           | 1.31×    | 13.32 ±0.53               | No crossover             |
| hwire + hwire_table (SSE4.2) (string)     | 1649.22                           | 1.32×    | 21.88 ±0.10               | No crossover             |
| hwire + hwire_table (SSE2) (prepared)     | 1712.86                           | 1.37×    | 12.02 ±0.23               | No crossover             |
| hwire + hwire_table (SSE2) (string)       | 1722.90                           | 1.38×    | 22.06 ±0.55               | No crossover             |
| H2O (native) (prepared)                   | 1729.29                           | 1.38×    | 5.06 ±0.12                | 72                       |
| H2O (native) (string)                     | 1739.00                           | 1.39×    | 14.77 ±0.46               | No crossover             |
| H2O (SSE4.2) (prepared) †                 | 1764.94                           | 1.41×    | 6.42 ±0.37                | 96                       |
| H2O (SSE4.2) (string)                     | 1774.85                           | 1.42×    | 16.33 ±0.53               | No crossover             |
| Actix Web (native) (prepared)             | 2631.12                           | 2.10×    | 6.52 ±0.09                | 262                      |
| Actix Web (native) (string)               | 2645.53                           | 2.11×    | 20.93 ±0.21               | No crossover             |
| Actix Web (scalar) (prepared) †           | 2776.07                           | 2.22×    | 6.72 ±0.04                | 300                      |
| Actix Web (scalar) (string) †             | 2791.05                           | 2.23×    | 21.70 ±0.12               | No crossover             |
| nginx (native) (prepared)                 | 2865.48                           | 2.29×    | 2.67 ±0.03                | 178                      |
| nginx (native) (string)                   | 2878.71                           | 2.30×    | 15.90 ±0.13               | No crossover             |
| H2O (scalar) (prepared) †                 | 3386.15                           | 2.70×    | 4.60 ±0.24                | 297                      |
| H2O (scalar) (string) †                   | 3398.44                           | 2.71×    | 16.89 ±0.99               | No crossover             |
| hwire + hwire_table (scalar) (prepared)   | 3649.60                           | 2.91×    | 12.03 ±0.15               | No crossover             |
| hwire + hwire_table (scalar) (string)     | 3659.48                           | 2.92×    | 21.91 ±0.10               | No crossover             |
| Actix Web (SSE4.2) (prepared)             | 3661.35                           | 2.92×    | 6.71 ±0.16                | 473                      |
| Actix Web (SSE4.2) (string)               | 3676.65                           | 2.94×    | 22.01 ±0.30               | No crossover             |
| nginx (scalar) (prepared)                 | 3717.84                           | 2.97×    | 2.68 ±0.04                | 271                      |
| nginx (scalar) (string)                   | 3730.94                           | 2.98×    | 15.78 ±0.17               | No crossover             |

Parse + Post-process + 1 lookup baseline: hwire + hwire_table (native) (prepared). Each Relative uses the fastest total in its column.
No crossover: it cannot overtake under this model. The crossover is the first integer Q giving a strictly lower total.


### 90% split — Parse + Post-process + Lookup Hit — Unknown Headers (calculated)

| Implementation                            | Parse + Post-process + 1 Hit (ns) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| ----------------------------------------- | --------------------------------- | -------- | ------------------------- | ------------------------ |
| hwire + hwire_table (native) (prepared)   | 1254.56                           | 1.00×    | 13.96 ±0.25               | Baseline                 |
| hwire + hwire_table (native) (string)     | 1260.69                           | 1.00×    | 20.09 ±0.23               | No crossover             |
| hwire + hwire_table (SSE4.2) (prepared) † | 1643.33                           | 1.31×    | 15.99 ±1.01               | No crossover             |
| hwire + hwire_table (SSE4.2) (string)     | 1653.82                           | 1.32×    | 26.48 ±0.13               | No crossover             |
| hwire + hwire_table (SSE2) (prepared)     | 1715.05                           | 1.37×    | 14.21 ±0.10               | No crossover             |
| hwire + hwire_table (SSE2) (string)       | 1727.39                           | 1.38×    | 26.55 ±0.30               | No crossover             |
| H2O (native) (prepared)                   | 1736.68                           | 1.38×    | 12.45 ±0.17               | 321                      |
| H2O (native) (string) †                   | 1758.05                           | 1.40×    | 33.82 ±2.17               | No crossover             |
| H2O (SSE4.2) (prepared)                   | 1771.62                           | 1.41×    | 13.10 ±0.17               | 603                      |
| H2O (SSE4.2) (string)                     | 1781.96                           | 1.42×    | 23.44 ±0.41               | No crossover             |
| Actix Web (native) (prepared)             | 2634.57                           | 2.10×    | 9.97 ±0.21                | 347                      |
| Actix Web (native) (string)               | 2677.52                           | 2.13×    | 52.92 ±0.19               | No crossover             |
| Actix Web (scalar) (prepared) †           | 2779.45                           | 2.22×    | 10.10 ±0.08               | 397                      |
| Actix Web (scalar) (string) †             | 2823.37                           | 2.25×    | 54.02 ±0.17               | No crossover             |
| nginx (native) (prepared)                 | 2876.10                           | 2.29×    | 13.29 ±0.16               | 2422                     |
| nginx (native) (string)                   | 2892.54                           | 2.31×    | 29.73 ±0.14               | No crossover             |
| H2O (scalar) (prepared)                   | 3394.24                           | 2.71×    | 12.69 ±0.07               | 1686                     |
| H2O (scalar) (string)                     | 3407.55                           | 2.72×    | 26.00 ±0.32               | No crossover             |
| hwire + hwire_table (scalar) (prepared)   | 3651.91                           | 2.91×    | 14.34 ±0.28               | No crossover             |
| hwire + hwire_table (scalar) (string)     | 3664.37                           | 2.92×    | 26.80 ±0.21               | No crossover             |
| Actix Web (SSE4.2) (prepared)             | 3664.73                           | 2.92×    | 10.09 ±0.07               | 624                      |
| Actix Web (SSE4.2) (string)               | 3708.60                           | 2.96×    | 53.96 ±0.46               | No crossover             |
| nginx (scalar) (prepared)                 | 3727.34                           | 2.97×    | 12.18 ±0.33               | 1391                     |
| nginx (scalar) (string)                   | 3744.00                           | 2.98×    | 28.84 ±0.21               | No crossover             |

Parse + Post-process + 1 lookup baseline: hwire + hwire_table (native) (prepared). Each Relative uses the fastest total in its column.
No crossover: it cannot overtake under this model. The crossover is the first integer Q giving a strictly lower total.


### 90% split — Parse + Post-process + Lookup Hit — Mixed Headers (calculated)

| Implementation                          | Parse + Post-process + 1 Hit (ns) | Relative | Hit Mean ± SD (ns/lookup) | Lookups to beat baseline |
| --------------------------------------- | --------------------------------- | -------- | ------------------------- | ------------------------ |
| hwire + hwire_table (native) (prepared) | 1253.44                           | 1.00×    | 12.84 ±0.05               | Baseline                 |
| hwire + hwire_table (native) (string)   | 1259.19                           | 1.00×    | 18.59 ±0.47               | No crossover             |
| hwire + hwire_table (SSE4.2) (prepared) | 1642.09                           | 1.31×    | 14.75 ±0.31               | No crossover             |
| hwire + hwire_table (SSE4.2) (string)   | 1651.73                           | 1.32×    | 24.39 ±0.38               | No crossover             |
| hwire + hwire_table (SSE2) (prepared)   | 1713.93                           | 1.37×    | 13.09 ±0.10               | No crossover             |
| hwire + hwire_table (SSE2) (string)     | 1725.25                           | 1.38×    | 24.41 ±0.69               | No crossover             |
| H2O (native) (prepared)                 | 1731.36                           | 1.38×    | 7.13 ±0.06                | 85                       |
| H2O (native) (string)                   | 1746.35                           | 1.39×    | 22.12 ±0.24               | No crossover             |
| H2O (SSE4.2) (prepared) †               | 1766.56                           | 1.41×    | 8.04 ±0.46                | 108                      |
| H2O (SSE4.2) (string)                   | 1778.07                           | 1.42×    | 19.55 ±0.13               | No crossover             |
| Actix Web (native) (prepared)           | 2633.14                           | 2.10×    | 8.54 ±0.09                | 322                      |
| Actix Web (native) (string)             | 2661.03                           | 2.12×    | 36.43 ±0.10               | No crossover             |
| Actix Web (scalar) (prepared) †         | 2777.91                           | 2.22×    | 8.56 ±0.09                | 358                      |
| Actix Web (scalar) (string) †           | 2805.58                           | 2.24×    | 36.23 ±0.34               | No crossover             |
| nginx (native) (prepared)               | 2869.61                           | 2.29×    | 6.80 ±0.11                | 269                      |
| nginx (native) (string)                 | 2885.22                           | 2.30×    | 22.41 ±0.14               | No crossover             |
| H2O (scalar) (prepared) †               | 3388.78                           | 2.70×    | 7.23 ±0.38                | 382                      |
| H2O (scalar) (string)                   | 3403.27                           | 2.72×    | 21.72 ±0.43               | No crossover             |
| hwire + hwire_table (scalar) (prepared) | 3650.69                           | 2.91×    | 13.12 ±0.11               | No crossover             |
| hwire + hwire_table (scalar) (string)   | 3662.11                           | 2.92×    | 24.54 ±0.53               | No crossover             |
| Actix Web (SSE4.2) (prepared)           | 3663.88                           | 2.92×    | 9.24 ±0.09                | 671                      |
| Actix Web (SSE4.2) (string)             | 3690.78                           | 2.94×    | 36.14 ±0.23               | No crossover             |
| nginx (scalar) (prepared)               | 3720.69                           | 2.97×    | 5.53 ±0.13                | 339                      |
| nginx (scalar) (string)                 | 3737.42                           | 2.98×    | 22.26 ±0.14               | No crossover             |

Parse + Post-process + 1 lookup baseline: hwire + hwire_table (native) (prepared). Each Relative uses the fastest total in its column.
No crossover: it cannot overtake under this model. The crossover is the first integer Q giving a strictly lower total.


### 90% split — Parse + Post-process + Lookup Miss (calculated)

| Implementation                          | Parse + Post-process + 1 Miss (ns) | Relative | Miss Mean ± SD (ns/lookup) | Lookups to beat baseline |
| --------------------------------------- | ---------------------------------- | -------- | -------------------------- | ------------------------ |
| hwire + hwire_table (native) (prepared) | 1245.24                            | 1.00×    | 4.64 ±0.05                 | Baseline                 |
| hwire + hwire_table (native) (string)   | 1248.53                            | 1.00×    | 7.93 ±0.07                 | No crossover             |
| hwire + hwire_table (SSE4.2) (prepared) | 1631.95                            | 1.31×    | 4.61 ±0.01                 | 12892                    |
| hwire + hwire_table (SSE4.2) (string)   | 1641.96                            | 1.32×    | 14.62 ±0.12                | No crossover             |
| hwire + hwire_table (SSE2) (prepared)   | 1705.57                            | 1.37×    | 4.73 ±0.02                 | No crossover             |
| hwire + hwire_table (SSE2) (string)     | 1715.44                            | 1.38×    | 14.60 ±0.19                | No crossover             |
| H2O (native) (prepared) †               | 1741.02                            | 1.40×    | 16.79 ±1.35                | No crossover             |
| H2O (native) (string)                   | 1758.75                            | 1.41×    | 34.52 ±0.42                | No crossover             |
| H2O (SSE4.2) (prepared)                 | 1774.22                            | 1.42×    | 15.70 ±0.25                | No crossover             |
| H2O (SSE4.2) (string)                   | 1786.25                            | 1.43×    | 27.73 ±0.13                | No crossover             |
| Actix Web (native) (prepared)           | 2630.17                            | 2.11×    | 5.57 ±0.05                 | No crossover             |
| Actix Web (native) (string)             | 2669.72                            | 2.14×    | 45.12 ±0.21                | No crossover             |
| Actix Web (scalar) (prepared) †         | 2774.91                            | 2.23×    | 5.56 ±0.07                 | No crossover             |
| Actix Web (scalar) (string) †           | 2816.49                            | 2.26×    | 47.14 ±2.81                | No crossover             |
| nginx (native) (prepared)               | 2884.37                            | 2.32×    | 21.56 ±0.44                | No crossover             |
| nginx (native) (string)                 | 2892.50                            | 2.32×    | 29.69 ±0.32                | No crossover             |
| H2O (scalar) (prepared)                 | 3397.30                            | 2.73×    | 15.75 ±0.31                | No crossover             |
| H2O (scalar) (string)                   | 3412.75                            | 2.74×    | 31.20 ±0.33                | No crossover             |
| hwire + hwire_table (scalar) (prepared) | 3642.42                            | 2.93×    | 4.85 ±0.05                 | No crossover             |
| hwire + hwire_table (scalar) (string)   | 3652.39                            | 2.93×    | 14.82 ±0.24                | No crossover             |
| Actix Web (SSE4.2) (prepared) †         | 3660.28                            | 2.94×    | 5.64 ±0.66                 | No crossover             |
| Actix Web (SSE4.2) (string)             | 3700.81                            | 2.97×    | 46.17 ±0.18                | No crossover             |
| nginx (scalar) (prepared)               | 3733.13                            | 3.00×    | 17.97 ±0.17                | No crossover             |
| nginx (scalar) (string)                 | 3747.40                            | 3.01×    | 32.24 ±0.38                | No crossover             |

Parse + Post-process + 1 lookup baseline: hwire + hwire_table (native) (prepared). Each Relative uses the fastest total in its column.
No crossover: it cannot overtake under this model. The crossover is the first integer Q giving a strictly lower total.
