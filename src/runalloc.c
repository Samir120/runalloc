#include "runalloc.h"

#include "arena.h"
#include "block.h"
#include "debug.h"
#include "freelist.h"

#include <errno.h>

void *ra_malloc(size_t size) {
    size_t block_size;
    if (!ra_block_size_for(size, &block_size)) {
        errno = ENOMEM;
        return nullptr;
    }

    // One chunk only, for now: a second one is never mapped.
    if (ra_arena_chunks() == nullptr) {
        ra_chunk *chunk = ra_arena_grow();
        if (chunk == nullptr) {
            errno = ENOMEM;
            return nullptr;
        }
        ra_freelist_add(ra_chunk_first(chunk));
    }

    ra_block *block = ra_freelist_take(block_size);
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
    ra_freelist_add(block);
}

void ra_check_heap(void) {
    ra_debug_check_heap();
}
