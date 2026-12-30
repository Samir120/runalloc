#ifndef RA_FREELIST_H
#define RA_FREELIST_H

#include "block.h"

#include <stddef.h>

// The free list holds every free block of every chunk exactly once, and no two
// free blocks are neighbours. Every function that changes it keeps that true.

// Frees block: merges it with its free neighbours and puts the result on the list.
// Pre:  block lies in a chunk and is not on the list: either in use, or the single
//       block of a new chunk.
// Post: block may have become part of a larger block; do not use it again.
// Lock: held.
void ra_freelist_add(ra_block *block);

// First fit in list order. Cuts off what the caller does not need, if that is
// enough for a block of its own.
// Pre:  size comes from ra_block_size_for.
// Post: a block of at least size bytes, in use and off the list; or nullptr if no
//       free block is large enough.
// Lock: held.
[[nodiscard]] ra_block *ra_freelist_take(size_t size);

// Resizes block where it stands: shrinking frees the tail, growing takes what is
// missing from the next block if that one is free.
// Pre:  block lies in a chunk and is in use; size comes from ra_block_size_for.
// Post: true, and block has at least size bytes, its payload intact up to the smaller
//       of the old and new size; or false if there is no room, and nothing changed.
// Lock: held.
[[nodiscard]] bool ra_freelist_resize(ra_block *block, size_t size);

// Moves the start of block forward until its payload is aligned, then cuts it down to
// size. What is left over on either side is freed.
// Pre:  block lies in a chunk, is in use and has at least size + alignment + RA_MIN_BLOCK
//       bytes; size comes from ra_block_size_for; alignment is a power of two > RA_ALIGN.
// Post: an in-use block of at least size bytes, its payload aligned to alignment. The
//       old payload's contents are lost; do not use block again.
// Lock: held.
[[nodiscard]] ra_block *ra_freelist_align(ra_block *block, size_t size, size_t alignment);

// Post: the first block on the list, or nullptr if it is empty; follow fd for the
//       rest. For the heap checker.
// Lock: held.
const ra_block *ra_freelist_first(void);

#endif
