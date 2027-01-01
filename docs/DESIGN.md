# runalloc — Design

A general-purpose memory allocator in C23 for Linux x86-64: `malloc`, `free`, `calloc`, `realloc` and `aligned_alloc` with the same contracts as libc, usable through its own `ra_*` API or dropped under any program with `LD_PRELOAD`. libc and pthreads only; no other dependencies.

This document is the v1 contract. If a feature isn't listed under "v1 scope", it isn't in v1.

## v1 scope

### Public API (`include/runalloc.h`)

```c
[[nodiscard]] void *ra_malloc(size_t size);
[[nodiscard]] void *ra_calloc(size_t count, size_t size);
[[nodiscard]] void *ra_realloc(void *ptr, size_t size);
[[nodiscard]] void *ra_aligned_alloc(size_t alignment, size_t size);
void   ra_free(void *ptr);
size_t ra_usable_size(const void *ptr);

typedef struct ra_stats ra_stats;
struct ra_stats {
    size_t mapped_bytes;     // all live mappings: chunks + large blocks
    size_t in_use_bytes;     // sum of in-use block sizes, headers included
    size_t free_bytes;       // sum of free block sizes
    size_t chunk_count;
    size_t large_count;
    size_t malloc_calls, free_calls, realloc_calls;
};
void ra_get_stats(ra_stats *out);

// Walks every chunk and large block; aborts with a message on the first
// broken invariant. Returns normally if the heap is consistent.
void ra_check_heap(void);
```

Semantics match glibc so the shim behaves identically to what programs expect:

| Call | Behaviour |
|---|---|
| `ra_malloc(0)` | returns a unique, freeable pointer to a minimum block |
| `ra_free(nullptr)` | no-op |
| `ra_realloc(nullptr, n)` | same as `ra_malloc(n)` |
| `ra_realloc(p, 0)` | frees `p`, returns `nullptr` (glibc behaviour; C23 leaves it undefined) |
| `ra_calloc(a, b)` with `a*b` overflow | returns `nullptr`, `errno = ENOMEM` |
| `ra_aligned_alloc(align, n)` | `align` must be a power of two; otherwise `nullptr`, `errno = EINVAL`. `n` need not be a multiple of `align`. `align ≤ 16` takes the ordinary path. |
| any failure to obtain memory | returns `nullptr`, `errno = ENOMEM`; the heap is unchanged |
| `ra_usable_size(p)` | bytes usable from `p`, ≥ the requested size; `0` for `nullptr` |
| `ra_free`/`ra_realloc` on a pointer not from runalloc, or freed twice | undefined, like libc; `RUNALLOC_CHECK=1` catches most cases |

Every returned pointer is aligned to 16 bytes (`alignof(max_align_t)`). All public functions are thread-safe. Nothing in the allocator ever calls `abort` on out-of-memory; `abort` is reserved for a detected corrupt heap.

### Shim (`shim/shim.c` → `libruna.so`)

Exports, each a one-line wrapper over the `ra_*` function: `malloc`, `free`, `calloc`, `realloc`, `aligned_alloc`, `posix_memalign`, `memalign`, `malloc_usable_size`. `posix_memalign` returns `EINVAL`/`ENOMEM` as a value and does not touch `errno`. Nothing else is exported (`-fvisibility=hidden` plus explicit default visibility on these eight).

Target programs for v1: `ls -la`, `git status`, `python3 -c 'print(sum(range(10**6)))'`, `gcc -O2 -c` on a C file. Anything beyond that is best-effort within day 10.

### Environment variables

| Variable | Effect |
|---|---|
| `RUNALLOC_CHECK=1` | run `ra_check_heap` after every public call (slow; for debugging) |
| `RUNALLOC_STATS=1` | print `ra_stats` to stderr at process exit via `write(2)` |

Read once, lazily, on the first public call.

### Non-goals for v1

Per-thread arenas or caches, lock-free paths, returning empty chunks to the OS by default, `malloc_trim`, `mallinfo`/`malloc_info`, `sbrk`, hugepages, non-Linux, non-x86-64, C++ `operator new` overrides. These are a parking lot, not a roadmap.

## Architecture

```
include/runalloc.h   public API
src/block.h          header layout, flag helpers, size rounding, static_asserts   (inline only)
src/arena.c/.h       chunk mapping, chunk list, sentinel blocks
src/freelist.c/.h    bins, insert/remove, split, coalesce, ra_bin_index
src/large.c/.h       dedicated-mapping path (mmap / munmap / mremap)
src/runalloc.c       public functions: argument checks, locking, dispatch
src/debug.c/.h       ra_debug_check_heap, ra_get_stats, ra_log, RA_ASSERT, env flags
shim/shim.c          libc-named exports → ra_*
tests/               check.h, test_basic, test_align, test_heap, test_bins, test_freelist, test_realloc, test_large, test_threads, stress
bench/bench.c        workloads; built once against ra_* and once against glibc (-DRA_BENCH_GLIBC)
```

Dependency direction is strictly downward: `shim` → `runalloc` → {`freelist`, `large`, `debug`} → `arena` → `block`. `freelist`, `large` and `debug` are on the same level: `freelist.c` and `large.c` need `RA_ASSERT`, and the checker in `debug.c` reads the bins and the large list. Only the `.c` files do this; none of the three headers includes another. `src/` never includes anything from `shim/`, `tests/` or `bench/`. Only `runalloc.c` takes the lock; everything below it documents `Lock: held` and never locks.

## Memory layout

### Constants

| Name | Value | Meaning |
|---|---:|---|
| `RA_ALIGN` | 16 | payload alignment and block-size granularity |
| `RA_HEADER_SIZE` | 16 | `sizeof(ra_header)` |
| `RA_MIN_BLOCK` | 32 | header + room for two list pointers |
| `RA_CHUNK_SIZE` | 1 MiB | size of each `mmap`ed chunk |
| `RA_LARGE_THRESHOLD` | 128 KiB | block sizes ≥ this get a dedicated mapping |
| `RA_PAGE_SIZE` | 4096 | granularity of dedicated mappings (in `large.h`) |
| `RA_NBINS` | 70 | 63 exact + 7 geometric |

All are `constexpr size_t`. `static_assert`s pin: `RA_HEADER_SIZE == 16`, `RA_MIN_BLOCK % RA_ALIGN == 0`, `RA_CHUNK_SIZE % 4096 == 0`, `RA_LARGE_THRESHOLD < RA_CHUNK_SIZE`, `alignof(max_align_t) <= RA_ALIGN`.

### Block

Every block, free or in use, starts with a 16-byte header. The payload follows immediately and is 16-aligned because chunks are page-aligned and all block sizes are multiples of 16.

```
                 ┌──────────────────────┬──────────────────────┐
  header (16 B)  │ prev_size  (size_t)  │ size | flags (size_t)│
                 ├──────────────────────┴──────────────────────┤
  payload        │ user data        ...                        │
                 │ (free block: fd, bk pointers live here)     │
                 └─────────────────────────────────────────────┘
                   ↑ next block's prev_size == this block's size,
                     valid only when this block is free
```

- `size` is the whole block (header + payload), a multiple of 16, so the low 4 bits are free for flags.
- Flags: `RA_IN_USE` (bit 0), `RA_PREV_IN_USE` (bit 1), `RA_MMAPPED` (bit 2).
- `prev_size` is meaningful only when `RA_PREV_IN_USE` is clear; it holds the size of the previous (free) block and serves as that block's footer. The field lives in *this* header, outside the previous block's payload, so an in-use previous block can never overwrite it and no separate footer is needed. This is glibc's layout; the cost is one flag check before any backward coalesce.
- A free block's payload begins with `fd` and `bk` pointers for its bin's doubly-linked list; `RA_MIN_BLOCK = 32` guarantees room.
- Request → block size: `ra_round_up(size + RA_HEADER_SIZE, RA_ALIGN)`, clamped up to `RA_MIN_BLOCK`, with overflow checked by `__builtin_add_overflow`.

`typedef struct ra_header ra_header;` holds the two fields; `ra_block` is the same address viewed as a block. Inline helpers in `block.h`: `ra_block_size`, `ra_block_in_use`, `ra_block_prev_in_use`, `ra_block_next`, `ra_block_prev` (valid only when prev is free), `ra_block_payload`, `ra_block_from_payload`, `ra_set_header`.

### Chunk

```
  page-aligned mmap(RA_CHUNK_SIZE)
  ┌────────────────┬──────────────────────────────────────┬──────────┐
  │ ra_chunk (32 B)│ blocks ...                           │ sentinel │
  │ next, size     │ initially one free block in bin 69   │ size 0,  │
  │                │                                      │ IN_USE   │
  └────────────────┴──────────────────────────────────────┴──────────┘
```

- `ra_chunk` sits at the start: `next` (singly-linked list of all chunks, for the heap walker), `size`, and 16 reserved bytes, 32 bytes in total. Any multiple of 16 keeps the first block header 16-aligned.
- The sentinel is a 16-byte header with `size == 0` and `RA_IN_USE` set. Forward coalescing stops at it; the walker stops at it. No block is ever allocated from it.
- A fresh chunk contains exactly one free block spanning everything between `ra_chunk` and the sentinel. It goes into the last bin like any other free block; there is no separate "top" or "wilderness" concept.
- Chunks are never unmapped in v1 (parking lot). `RA_CHUNK_SIZE` is a `constexpr`; a request whose block size exceeds what an empty chunk can hold is by construction a large request (`RA_LARGE_THRESHOLD < RA_CHUNK_SIZE`).

### Large blocks

A block size ≥ `RA_LARGE_THRESHOLD` gets its own mapping of `ra_round_up(block_size + sizeof(ra_large), 4096)` bytes:

```
  page-aligned mmap
  ┌──────────────────┬────────────────────┬─────────────────────────┐
  │ ra_large (16 B)  │ header (16 B)      │ payload ...             │
  │ next, prev       │ MMAPPED | IN_USE   │                         │
  └──────────────────┴────────────────────┴─────────────────────────┘
```

`ra_large` links all live large blocks into a doubly-linked list so the walker and `ra_stats` can reach them. It always sits directly in front of the header, so the walker finds the header without knowing the offset. For large blocks `prev_size` is reused as the header's offset from the mapping start, and `size` is the mapping length minus that offset, so `mapping = header − prev_size` and `mapping_len = prev_size + size`. In the ordinary case shown above the offset is 16 and the payload is at offset 32, therefore 16-aligned. For aligned requests the offset can be larger; the unused gap is then at the start of the mapping, in front of `ra_large`. `ra_free` unlinks and `munmap`s; `ra_realloc` unlinks, calls `mremap(MREMAP_MAYMOVE)` and links the block again at its new address. Large blocks are never in a chunk or a bin.

### Bins

| Bin | Block sizes | Rule |
|---:|---|---|
| 0–62 | 32, 48, …, 1024 (step 16) | exact: `idx = (size − 32) / 16` |
| 63–68 | (1 KiB, 2 KiB], (2, 4], (4, 8], (8, 16], (16, 32], (32, 64] KiB | geometric: `idx = 63 + (floor(log2(size − 1)) − 10)` using `stdc_bit_width` from `<stdbit.h>` |
| 69 | > 64 KiB | everything larger, including fresh chunk blocks |

Each bin is a doubly-linked list through `fd`/`bk`, unsorted, LIFO insert. `ra_bin_index(size)` is pure and has its own test.

## Algorithms

Lock is held throughout each of these.

**Allocate (`ra_malloc`)**
1. Compute block size; overflow → `ENOMEM`. If ≥ `RA_LARGE_THRESHOLD` → large path.
2. From `ra_bin_index(size)` upward, scan each bin first-fit for a block with `block_size ≥ size`.
3. None found → map a new chunk, insert its block into bin 69, retry step 2 (it will succeed; `RA_ASSERT`).
4. Remove the block from its bin. If `block_size − size ≥ RA_MIN_BLOCK`, split: the tail becomes a free block, gets its header and footer written, and is inserted into its bin. Otherwise the whole block is used (internal fragmentation ≤ 31 bytes).
5. Set `RA_IN_USE`; set `RA_PREV_IN_USE` on the next header. Return the payload.

**Free (`ra_free`)**
1. `nullptr` → return. Recover the header. `RA_MMAPPED` → unlink from the large list, `munmap`, return. Otherwise clear `RA_IN_USE` before anything is merged, so that a double free finds the flag cleared even when this header ends up inside a larger block.
2. If the next block is free: remove it from its bin, merge (`size += next.size`).
3. If `RA_PREV_IN_USE` is clear: locate the previous block via `prev_size`, remove it from its bin, merge into it (the merged block starts at prev).
4. Write the footer (next header's `prev_size`) and clear the next header's `RA_PREV_IN_USE`. Insert into its bin.

After step 4 no two adjacent blocks are free. That is an invariant the checker enforces.

**Reallocate (`ra_realloc`)**
1. `nullptr` → `ra_malloc`. `size == 0` → `ra_free`, return `nullptr`. If the block is large and the new block size is ≥ `RA_LARGE_THRESHOLD` → `mremap` to the new rounded size. If only one of the two holds, the block crosses the threshold → step 4, even if a chunk block had room to grow in place: once it has a mapping of its own, later growth is an `mremap` instead of a copy.
2. New block size ≤ current: split off the tail if ≥ `RA_MIN_BLOCK` (the tail is freed through the normal coalescing path so it merges with a free neighbour); return the same pointer.
3. Next block free and `current + next ≥ new`: remove next from its bin, merge, then split as in step 2; return the same pointer.
4. Otherwise `ra_malloc(new)`, `memcpy` the smaller of the old usable size and the new size, `ra_free(old)`. If the allocation fails, the old block is untouched and `nullptr` is returned.

**Zeroed (`ra_calloc`)**: `__builtin_mul_overflow` → `ENOMEM`; `ra_malloc`; `memset` to zero. (Day 12 may skip the `memset` for a fresh large mapping, which the kernel already zeroed.)

**Aligned (`ra_aligned_alloc`)**: validate; `align ≤ 16` → `ra_malloc`. Otherwise compute `padded = block_size + align + RA_MIN_BLOCK`; overflow → `ENOMEM`.
- `padded < RA_LARGE_THRESHOLD`: take a block of `padded` bytes from a chunk. If its payload is not `align`-aligned already, move the start of the block to the first position whose payload is `align`-aligned and which is at least `RA_MIN_BLOCK` further on; the part in front becomes a block of its own and is freed through the normal path. Then trim the tail as in realloc step 2.
- Otherwise, which includes a small size with a huge alignment: map `block_size + align − RA_HEADER_SIZE` bytes, rounded up to whole pages, and place the payload at the first `align`-aligned address at least 32 bytes into the mapping. `prev_size` records the header's offset so `ra_free` can recover the mapping start. The leading gap is wasted, never split.

`ra_realloc` does not preserve an alignment above 16.

**Chunk growth**: `mmap(nullptr, RA_CHUNK_SIZE, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0)`; on `MAP_FAILED` return `nullptr` and let the caller report `ENOMEM`. The new chunk is pushed onto the chunk list head and returned.

## Invariants (`ra_check_heap`)

The checker is `ra_debug_check_heap` in `debug.c`, which expects the lock to be held. The public `ra_check_heap` in `runalloc.c` takes the lock and calls it; `RUNALLOC_CHECK=1` calls it directly from inside a public function that already holds the lock.

For every chunk, walking from the first header to the sentinel:

1. Every header is 16-aligned and `size` is a non-zero multiple of 16 (except the sentinel).
2. `size ≥ RA_MIN_BLOCK` and the block lies inside its chunk.
3. `next.PREV_IN_USE == this.IN_USE`.
4. If this block is free, `next.prev_size == this.size`.
5. No two adjacent blocks are both free.
6. A free block is in exactly the bin `ra_bin_index(size)`; its `fd->bk == it` and `bk->fd == it`.
7. Every node reachable from every bin head is a free block inside some chunk (so there are no dangling list nodes).
8. The sum of block sizes equals the chunk's usable size.
9. `RA_MMAPPED` is never set on a block inside a chunk.

For every node on the large list: the mapping (`header − prev_size`) is page-aligned, `RA_MMAPPED | RA_IN_USE` are both set and no other flag is, `prev_size + size` is a multiple of 4096, and `next->prev == it`.

On the first violation: message with chunk address, block address and which rule, via `write(2)`, then `abort()`. Walking is O(heap) and takes the lock; it is for tests and `RUNALLOC_CHECK=1`, never the hot path.

## Threading

One `static pthread_mutex_t ra_lock = PTHREAD_MUTEX_INITIALIZER;` in `runalloc.c`. Every public function takes it for its whole duration, including the `memcpy`/`memset` in `realloc`/`calloc` (correctness first; the hot-path cost is measured on day 11 and listed under Limitations). `pthread_atfork` handlers lock in `prepare` and unlock in `parent` and `child`, registered on first use, so a child of a multithreaded parent never inherits a held lock.

No thread-local state, no spinning, no `fork`-time re-initialisation beyond the handlers.

## Errors and diagnostics

- Out-of-memory and invalid arguments: `nullptr` + `errno`. Never `abort`, never a message.
- Corrupt heap detected by `RA_ASSERT` or `ra_check_heap`: one line to stderr via `write(2)`, then `abort()`.
- `ra_log(const char *msg, size_t value)` formats a message and one hexadecimal number into a stack buffer and `write(2)`s it. It is the only output primitive in `src/`; `printf`-family functions are banned there because they can call `malloc`, which under `LD_PRELOAD` recurses into the lock.
- `RA_ASSERT(cond)` is active in every build (it is cheap and guards invariants, not performance), unlike `assert`, which is both disabled by `NDEBUG` and unsafe inside the allocator.

## Quality gates

`make check` is the definition of done for every commit and runs in CI (`ubuntu-latest`, `gcc-14` installed by apt, `clang-format` pinned to the development machine's version). Everything is compiled with `-D_GNU_SOURCE`, because `-std=c23` hides non-ISO names such as `MAP_ANONYMOUS` and `mremap`.

| Target | What |
|---|---|
| `make fmt` | `clang-format --dry-run --Werror` over all `.c`/`.h` |
| `make build` | `-std=c23 -O2 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Wvla -Wstrict-prototypes -Wmissing-prototypes -Wcast-align -Wnull-dereference -Wdouble-promotion -Werror` |
| `make lint` | the same build with `-fanalyzer` |
| `make test` | every `tests/test_*.c` built with `-O0 -g -fsanitize=undefined -fno-sanitize-recover=all -fno-omit-frame-pointer`, run, exit codes checked. Without `-fno-sanitize-recover=all`, UBSan reports and still exits 0. `SAN=address` adds ASan for the `ra_*`-API tests only. |
| `make stress` | `tests/stress.c`, 1 M ops, `SEED` and `OPS` overridable |
| `make shim` | `libruna.so`: `-fPIC -shared -fvisibility=hidden -fno-builtin -O2`, same warnings |
| `make bench` | both benchmark binaries, release flags |

Every `src/*.c` file has at least one test that exercises it directly. The stress test runs `ra_check_heap` every 1 000 operations; a corrupt heap fails the build.

### Stress test

`tests/stress.c` keeps `SLOTS = 4096` pointers. Each op picks a random slot: empty → allocate a random size (80 % ≤ 256 B, 15 % ≤ 8 KiB, 5 % ≤ 512 KiB so the large path is hit) and fill it with a pattern derived from the slot index; full → verify the pattern, then free (70 %) or realloc to a new size and verify the preserved prefix (30 %). 1 in 16 allocations goes through `ra_calloc` and is verified zero; 1 in 32 through `ra_aligned_alloc` with alignment 32–4096 and is verified aligned. PRNG is a seeded `xorshift64*` so failures reproduce from `SEED`.

## Benchmarks

`bench/bench.c` is compiled twice: against `ra_*`, and with `-DRA_BENCH_GLIBC`, which maps `ra_*` to libc names via `#define`. Each workload reports wall time (`clock_gettime(CLOCK_MONOTONIC)`) and peak RSS (`getrusage` `ru_maxrss`), median of 5 runs.

| Workload | Definition |
|---|---|
| `small` | 10 M `malloc`/`free` of 16–256 B, LIFO in batches of 1 000 |
| `mixed` | 1 M random ops over 4 096 slots, sizes 16 B–64 KiB, 70/30 free/realloc, no checking |
| `grow` | 100 × realloc a buffer from 16 B to 64 MiB by doubling |
| `threads` | `mixed` on 4 threads concurrently |

Plus one real-program number: wall time of `gcc -O2 -c bench/bench.c` with and without `LD_PRELOAD=./libruna.so`, median of 5.

The README reports the table with the exact commands, machine, kernel and gcc version. The goal is honest numbers, not winning; the `threads` row is expected to lose to glibc badly and the Limitations section says why.

## Limitations (for the README)

- One global lock: multithreaded throughput scales inversely with thread count.
- Chunks are never returned to the OS; RSS is monotonic for the chunk-backed heap. Large blocks are returned immediately.
- First-fit within unsorted bins: fragmentation is bounded but not minimal; no best-fit, no splitting heuristics beyond `RA_MIN_BLOCK`.
- No detection of double free or foreign pointers unless `RUNALLOC_CHECK=1`.
- Linux x86-64 only; assumes 4 KiB pages and 16-byte `max_align_t`.
