#include "runalloc.h"

#include "arena.h"
#include "block.h"
#include "debug.h"
#include "freelist.h"

#include <errno.h>
#include <string.h>

void *ra_malloc(size_t size) {
    size_t block_size;
    if (!ra_block_size_for(size, &block_size)) {
        errno = ENOMEM;
        return nullptr;
    }

    ra_block *block = ra_freelist_take(block_size);
    if (block == nullptr) {
        // A new chunk helps only if the block fits in one.
        ra_chunk *chunk = block_size <= RA_CHUNK_USABLE ? ra_arena_grow() : nullptr;
        if (chunk == nullptr) {
            errno = ENOMEM;
            return nullptr;
        }
        ra_freelist_add(ra_chunk_first(chunk));
        block = ra_freelist_take(block_size);
        RA_ASSERT(block != nullptr);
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
    if (ra_freelist_resize(ra_block_from_payload(ptr), block_size)) {
        return ptr;
    }

    // Only growing can fail in place, so everything in the old block fits in the new one.
    void *moved = ra_malloc(size);
    if (moved == nullptr) {
        return nullptr;
    }
    memcpy(moved, ptr, ra_usable_size(ptr));
    ra_free(ptr);
    return moved;
}

void ra_free(void *ptr) {
    if (ptr == nullptr) {
        return;
    }
    ra_block *block = ra_block_from_payload(ptr);
    RA_ASSERT(ra_block_in_use(block));
    ra_freelist_add(block);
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
