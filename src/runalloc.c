#include "runalloc.h"

#include "arena.h"
#include "block.h"
#include "debug.h"

#include <errno.h>

// Post: block and its successor's header agree that block is in use.
// Lock: held.
static void mark_in_use(ra_block *block) {
    block->header.size_flags |= RA_IN_USE;
    ra_block_next(block)->header.size_flags |= RA_PREV_IN_USE;
}

// Post: block and its successor's header agree that block is free, and the
//       successor's prev_size, which is block's footer, holds its size.
// Lock: held.
static void mark_free(ra_block *block) {
    ra_block *next = ra_block_next(block);
    block->header.size_flags &= ~RA_IN_USE;
    next->header.size_flags &= ~RA_PREV_IN_USE;
    next->header.prev_size = ra_block_size(block);
}

// First fit in address order.
// Post: a free block of at least size bytes, or nullptr.
// Lock: held.
static ra_block *find_free(size_t size) {
    for (ra_chunk *chunk = ra_arena_chunks(); chunk != nullptr; chunk = chunk->next) {
        // Only the sentinel has size 0.
        for (ra_block *block = ra_chunk_first(chunk); ra_block_size(block) != 0;
             block = ra_block_next(block)) {
            if (!ra_block_in_use(block) && ra_block_size(block) >= size) {
                return block;
            }
        }
    }
    return nullptr;
}

// Cuts block down to size bytes and turns the rest into a free block of its own,
// unless the rest is too small to be one.
// Pre:  block is free; size is a block size <= ra_block_size(block).
// Post: block is still free.
// Lock: held.
static void split(ra_block *block, size_t size) {
    RA_ASSERT(!ra_block_in_use(block));
    RA_ASSERT(size <= ra_block_size(block));

    size_t rest = ra_block_size(block) - size;
    if (rest < RA_MIN_BLOCK) {
        return;
    }
    ra_set_header(block, size, block->header.size_flags & RA_PREV_IN_USE);
    ra_block *tail = ra_block_next(block);
    ra_set_header(tail, rest, 0);
    mark_free(tail);
    mark_free(block);
}

void *ra_malloc(size_t size) {
    size_t block_size;
    if (!ra_block_size_for(size, &block_size)) {
        errno = ENOMEM;
        return nullptr;
    }

    // One chunk only, for now: a second one is never mapped.
    if (ra_arena_chunks() == nullptr && ra_arena_grow() == nullptr) {
        errno = ENOMEM;
        return nullptr;
    }

    ra_block *block = find_free(block_size);
    if (block == nullptr) {
        errno = ENOMEM;
        return nullptr;
    }

    split(block, block_size);
    mark_in_use(block);
    return ra_block_payload(block);
}

void ra_free(void *ptr) {
    if (ptr == nullptr) {
        return;
    }
    ra_block *block = ra_block_from_payload(ptr);
    RA_ASSERT(ra_block_in_use(block));
    mark_free(block);
}

void ra_check_heap(void) {
    ra_debug_check_heap();
}
