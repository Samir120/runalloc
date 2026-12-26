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
    chunks = chunk;
    return chunk;
}
