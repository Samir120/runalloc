#include "arena.h"

#include <sys/mman.h>

// Head of the list of all chunks, newest first. Lock: held.
static ra_chunk *chunks = nullptr;

ra_chunk *ra_arena_grow(void) {
    void *mapping =
        mmap(nullptr, RA_CHUNK_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mapping == MAP_FAILED) {
        return nullptr;
    }

    ra_chunk *chunk = mapping;
    chunk->next = chunks;
    chunk->size = RA_CHUNK_SIZE;

    // Nothing precedes the first block, so its RA_PREV_IN_USE is set for good.
    ra_set_header(ra_chunk_first(chunk), RA_CHUNK_USABLE, RA_PREV_IN_USE);
    ra_block *sentinel = ra_chunk_sentinel(chunk);
    ra_set_header(sentinel, 0, RA_IN_USE);
    sentinel->header.prev_size = RA_CHUNK_USABLE;

    chunks = chunk;
    return chunk;
}

ra_chunk *ra_arena_chunks(void) {
    return chunks;
}
