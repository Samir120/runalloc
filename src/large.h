#ifndef RA_LARGE_H
#define RA_LARGE_H

#include "block.h"

#include <stddef.h>

// A large block has a mapping of its own and never touches a chunk or the free list:
//
//   mapping              block               payload
//   | unused | ra_large | ra_header         | ...            end of mapping |
//
// Its header differs from that of a chunk block in one field: prev_size holds the
// distance from the start of the mapping to the block. size runs to the end of the
// mapping, so mapping = block - prev_size and its length is prev_size + size.
// There is no next header; ra_block_next and ra_block_prev must not be used.

constexpr size_t RA_PAGE_SIZE = 4096;

// Links all large blocks. Sits directly in front of the block's header.
typedef struct ra_large ra_large;
struct ra_large {
    ra_large *next;
    ra_large *prev;
};

static_assert(sizeof(ra_large) % RA_ALIGN == 0);

static inline bool ra_block_is_large(const ra_block *block) {
    return (block->header.size_flags & RA_MMAPPED) != 0;
}

static inline ra_block *ra_large_block(ra_large *large) {
    return (ra_block *)((unsigned char *)large + sizeof(ra_large));
}

// Pre:  size comes from ra_block_size_for; alignment is a power of two >= RA_ALIGN.
// Post: an in-use block of at least size bytes in a new mapping, its payload aligned
//       to alignment and zeroed; or nullptr if the kernel refused or the length
//       overflows, and the caller sets errno.
// Lock: held.
[[nodiscard]] ra_block *ra_large_alloc(size_t size, size_t alignment);

// Pre:  block is large; size comes from ra_block_size_for.
// Post: the block, possibly at a new address, with at least size bytes and its payload
//       intact up to the smaller of the old and new size; or nullptr, and block is
//       still valid and unchanged. Alignment above RA_ALIGN is lost if it moved.
// Lock: held.
[[nodiscard]] ra_block *ra_large_resize(ra_block *block, size_t size);

// Returns the mapping to the kernel.
// Pre:  block is large.
// Post: block is invalid; touching it is a segmentation fault.
// Lock: held.
void ra_large_free(ra_block *block);

// Post: the newest large block's link, or nullptr if there is none; follow next for
//       the rest.
// Lock: held.
ra_large *ra_large_first(void);

#endif
