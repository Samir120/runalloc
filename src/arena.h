#ifndef RA_ARENA_H
#define RA_ARENA_H

#include "block.h"

#include <stddef.h>

// Sits at the start of every mapped chunk. The first block follows it directly.
typedef struct ra_chunk ra_chunk;
struct ra_chunk {
    ra_chunk *next;
    size_t size; // whole mapping, this struct included
    unsigned char reserved[16];
};

static_assert(sizeof(ra_chunk) == 32);
static_assert(sizeof(ra_chunk) % RA_ALIGN == 0);

// Maps one chunk of RA_CHUNK_SIZE zeroed bytes and pushes it onto the chunk list.
// Post: the new chunk, page-aligned, or nullptr if the kernel refused; the caller
//       sets errno.
// Lock: held.
[[nodiscard]] ra_chunk *ra_arena_grow(void);

#endif
