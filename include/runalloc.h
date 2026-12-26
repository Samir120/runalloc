#ifndef RA_RUNALLOC_H
#define RA_RUNALLOC_H

#include <stddef.h>

// Every pointer returned below is 16-byte aligned. Functions that return memory
// return nullptr and set errno on failure, and leave the heap unchanged.
// All functions are thread-safe. Lock: takes, unless noted otherwise.

// Post: at least `size` usable bytes, uninitialised. size == 0 yields a unique,
//       freeable pointer. Fails with ENOMEM.
[[nodiscard]] void *ra_malloc(size_t size);

// Post: count * size zeroed bytes. Fails with ENOMEM, also when the product overflows.
[[nodiscard]] void *ra_calloc(size_t count, size_t size);

// Pre:  ptr is nullptr or a live pointer from this allocator.
// Post: contents preserved up to the smaller of the old and new size. On failure
//       ptr is still valid. ptr == nullptr acts as ra_malloc(size); size == 0
//       frees ptr and returns nullptr.
[[nodiscard]] void *ra_realloc(void *ptr, size_t size);

// Pre:  alignment is a power of two; otherwise fails with EINVAL.
// Post: as ra_malloc, aligned to max(alignment, 16). size need not be a multiple
//       of alignment.
[[nodiscard]] void *ra_aligned_alloc(size_t alignment, size_t size);

// Pre:  ptr is nullptr (no-op) or a live pointer from this allocator.
// Post: ptr is invalid.
void ra_free(void *ptr);

// Pre:  ptr is nullptr or a live pointer from this allocator.
// Post: bytes usable from ptr, >= the requested size; 0 for nullptr.
size_t ra_usable_size(const void *ptr);

typedef struct ra_stats ra_stats;
struct ra_stats {
    size_t mapped_bytes; // all live mappings: chunks + large blocks
    size_t in_use_bytes; // sum of in-use block sizes, headers included
    size_t free_bytes;   // sum of free block sizes
    size_t chunk_count;
    size_t large_count;
    size_t malloc_calls;
    size_t free_calls;
    size_t realloc_calls;
};

// Pre:  out is not nullptr.
// Post: *out is a consistent snapshot.
void ra_get_stats(ra_stats *out);

// Walks every chunk and large block. Post: returns only if every heap invariant
// holds; otherwise writes one line to stderr and aborts.
void ra_check_heap(void);

#endif
