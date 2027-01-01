#ifndef RA_FREELIST_H
#define RA_FREELIST_H

#include "block.h"

#include <stddef.h>

// Bins sort free blocks by size. The first RA_EXACT_BINS hold one block size each, from
// RA_MIN_BLOCK to RA_EXACT_MAX. The sizes in each later bin reach up to twice the limit
// of the bin before it, and the last bin has no limit.
constexpr size_t RA_NBINS = 70;
constexpr size_t RA_EXACT_MAX = 1024;
constexpr size_t RA_EXACT_BINS = (RA_EXACT_MAX - RA_MIN_BLOCK) / RA_ALIGN + 1;

static_assert(RA_EXACT_BINS == 63);
static_assert(RA_EXACT_BINS < RA_NBINS);

// Pre:  size is a block size: a multiple of RA_ALIGN, >= RA_MIN_BLOCK.
// Post: the bin for size, below RA_NBINS. A larger size never has a lower bin.
// Lock: not needed, it only computes.
[[nodiscard]] size_t ra_bin_index(size_t size);

// Every free block of every chunk is in exactly one bin, the one for its size, and no
// two free blocks are neighbours. Every function that changes a bin keeps that true.

// Frees block: merges it with its free neighbours and puts the result in its bin.
// Pre:  block lies in a chunk and is not in a bin: either in use, or the single
//       block of a new chunk.
// Post: block may have become part of a larger block; do not use it again.
// Lock: held.
void ra_freelist_add(ra_block *block);

// First fit, from the bin for size upward. Cuts off what the caller does not need, if
// that is enough for a block of its own.
// Pre:  size comes from ra_block_size_for.
// Post: a block of at least size bytes, in use and in no bin; or nullptr if no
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

// Pre:  bin < RA_NBINS.
// Post: the first block in the bin, or nullptr if it is empty; follow fd for the rest.
//       For the heap checker.
// Lock: held.
const ra_block *ra_freelist_first(size_t bin);

#endif
