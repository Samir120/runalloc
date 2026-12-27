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

// The chunk's payload area holds blocks back to back and ends in the sentinel: a
// bare header with size 0 and RA_IN_USE set, where every forward walk stops.
constexpr size_t RA_CHUNK_USABLE = RA_CHUNK_SIZE - sizeof(ra_chunk) - RA_HEADER_SIZE;

static_assert(RA_CHUNK_USABLE % RA_ALIGN == 0);
static_assert(RA_LARGE_THRESHOLD <= RA_CHUNK_USABLE);

static inline ra_block *ra_chunk_first(ra_chunk *chunk) {
    return (ra_block *)((unsigned char *)chunk + sizeof(ra_chunk));
}

static inline ra_block *ra_chunk_sentinel(ra_chunk *chunk) {
    return (ra_block *)((unsigned char *)chunk + chunk->size - RA_HEADER_SIZE);
}

// Maps one chunk of RA_CHUNK_SIZE bytes and pushes it onto the chunk list.
// Post: the new chunk, page-aligned, holding one free block of RA_CHUNK_USABLE
//       bytes and the sentinel; or nullptr if the kernel refused, and the caller
//       sets errno.
// Lock: held.
[[nodiscard]] ra_chunk *ra_arena_grow(void);

// Post: the newest chunk, or nullptr if none is mapped; follow next for the rest.
// Lock: held.
ra_chunk *ra_arena_chunks(void);

#endif
