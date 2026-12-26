#include "runalloc.h"

#include "arena.h"
#include "block.h"

#include <errno.h>

// Bump allocator over a single chunk: hand out the next free bytes, never reuse.
// bump_next is nullptr until the first allocation maps the chunk.
static unsigned char *bump_next = nullptr;
static size_t bump_left = 0;

void *ra_malloc(size_t size) {
    size_t block_size;
    if (!ra_block_size_for(size, &block_size)) {
        errno = ENOMEM;
        return nullptr;
    }

    if (bump_next == nullptr) {
        ra_chunk *chunk = ra_arena_grow();
        if (chunk == nullptr) {
            errno = ENOMEM;
            return nullptr;
        }
        bump_next = (unsigned char *)chunk + sizeof(ra_chunk);
        bump_left = chunk->size - sizeof(ra_chunk);
    }

    if (block_size > bump_left) {
        errno = ENOMEM;
        return nullptr;
    }

    unsigned char *block = bump_next;
    bump_next += block_size;
    bump_left -= block_size;
    return block + RA_HEADER_SIZE;
}

void ra_free([[maybe_unused]] void *ptr) {
}
