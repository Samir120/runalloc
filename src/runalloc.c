#include "runalloc.h"

#include "arena.h"
#include "block.h"
#include "debug.h"
#include "freelist.h"
#include "large.h"

#include <errno.h>
#include <stdbit.h>
#include <string.h>

// Maps a new chunk if no free block is large enough.
// Pre:  size comes from ra_block_size_for and is below RA_LARGE_THRESHOLD.
// Post: an in-use block of at least size bytes inside a chunk; or nullptr if the
//       kernel refused, and the caller sets errno.
// Lock: held.
static ra_block *chunk_alloc(size_t size) {
    RA_ASSERT(size < RA_LARGE_THRESHOLD);

    ra_block *block = ra_freelist_take(size);
    if (block == nullptr) {
        ra_chunk *chunk = ra_arena_grow();
        if (chunk == nullptr) {
            return nullptr;
        }
        ra_freelist_add(ra_chunk_first(chunk));
        block = ra_freelist_take(size);
        RA_ASSERT(block != nullptr);
    }
    return block;
}

void *ra_malloc(size_t size) {
    size_t block_size;
    if (!ra_block_size_for(size, &block_size)) {
        errno = ENOMEM;
        return nullptr;
    }
    ra_block *block = block_size < RA_LARGE_THRESHOLD ? chunk_alloc(block_size)
                                                      : ra_large_alloc(block_size, RA_ALIGN);
    if (block == nullptr) {
        errno = ENOMEM;
        return nullptr;
    }
    return ra_block_payload(block);
}

void *ra_calloc(size_t count, size_t size) {
    size_t total;
    if (__builtin_mul_overflow(count, size, &total)) {
        errno = ENOMEM;
        return nullptr;
    }
    void *ptr = ra_malloc(total);
    if (ptr != nullptr) {
        memset(ptr, 0, total);
    }
    return ptr;
}

void *ra_realloc(void *ptr, size_t size) {
    if (ptr == nullptr) {
        return ra_malloc(size);
    }
    if (size == 0) {
        ra_free(ptr);
        return nullptr;
    }

    size_t block_size;
    if (!ra_block_size_for(size, &block_size)) {
        errno = ENOMEM;
        return nullptr;
    }

    // A block whose size crosses the threshold always moves, even if it could grow in
    // place: in a mapping of its own, any later growth is an mremap instead of a copy.
    ra_block *block = ra_block_from_payload(ptr);
    bool was_large = ra_block_is_large(block);
    bool is_large = block_size >= RA_LARGE_THRESHOLD;
    if (was_large && is_large) {
        ra_block *resized = ra_large_resize(block, block_size);
        if (resized == nullptr) {
            errno = ENOMEM;
            return nullptr;
        }
        return ra_block_payload(resized);
    }
    if (!was_large && !is_large && ra_freelist_resize(block, block_size)) {
        return ptr;
    }

    void *moved = ra_malloc(size);
    if (moved == nullptr) {
        return nullptr;
    }
    size_t usable = ra_usable_size(ptr);
    memcpy(moved, ptr, usable < size ? usable : size);
    ra_free(ptr);
    return moved;
}

void *ra_aligned_alloc(size_t alignment, size_t size) {
    if (!stdc_has_single_bit(alignment)) {
        errno = EINVAL;
        return nullptr;
    }
    if (alignment <= RA_ALIGN) {
        return ra_malloc(size);
    }

    size_t block_size;
    size_t padded; // holds an aligned block of block_size bytes wherever it starts
    if (!ra_block_size_for(size, &block_size) ||
        __builtin_add_overflow(block_size, alignment + RA_MIN_BLOCK, &padded)) {
        errno = ENOMEM;
        return nullptr;
    }

    // The padded size decides: a small block with a huge alignment needs a mapping too.
    ra_block *block;
    if (padded < RA_LARGE_THRESHOLD) {
        block = chunk_alloc(padded);
        if (block != nullptr) {
            block = ra_freelist_align(block, block_size, alignment);
        }
    } else {
        block = ra_large_alloc(block_size, alignment);
    }
    if (block == nullptr) {
        errno = ENOMEM;
        return nullptr;
    }
    return ra_block_payload(block);
}

void ra_free(void *ptr) {
    if (ptr == nullptr) {
        return;
    }
    ra_block *block = ra_block_from_payload(ptr);
    RA_ASSERT(ra_block_in_use(block));
    if (ra_block_is_large(block)) {
        ra_large_free(block);
    } else {
        ra_freelist_add(block);
    }
}

size_t ra_usable_size(const void *ptr) {
    if (ptr == nullptr) {
        return 0;
    }
    // The cast drops const, but the block is only read.
    return ra_block_size(ra_block_from_payload((void *)ptr)) - RA_HEADER_SIZE;
}

void ra_check_heap(void) {
    ra_debug_check_heap();
}
