#ifndef RA_BLOCK_H
#define RA_BLOCK_H

#include <stddef.h>

constexpr size_t RA_ALIGN = 16;
constexpr size_t RA_HEADER_SIZE = 16;
constexpr size_t RA_MIN_BLOCK = 32;
constexpr size_t RA_CHUNK_SIZE = 1024 * 1024;
constexpr size_t RA_LARGE_THRESHOLD = 128 * 1024;

// Block sizes are multiples of RA_ALIGN, so the low 4 bits of size_flags are free.
constexpr size_t RA_IN_USE = 1;
constexpr size_t RA_PREV_IN_USE = 2;
constexpr size_t RA_MMAPPED = 4;
constexpr size_t RA_FLAG_MASK = RA_ALIGN - 1;

typedef struct ra_header ra_header;
struct ra_header {
    size_t prev_size;  // size of the previous block; valid only if that block is free
    size_t size_flags; // size of this block, header included, | RA_* flags
};

// A block seen from its first byte. fd and bk overlay the payload and are valid
// only while the block is free.
typedef struct ra_block ra_block;
struct ra_block {
    ra_header header;
    ra_block *fd;
    ra_block *bk;
};

static_assert(sizeof(ra_header) == RA_HEADER_SIZE);
static_assert(offsetof(ra_block, fd) == RA_HEADER_SIZE);
static_assert(sizeof(ra_block) == RA_MIN_BLOCK);
static_assert(alignof(max_align_t) <= RA_ALIGN);
static_assert(RA_HEADER_SIZE % RA_ALIGN == 0);
static_assert(RA_MIN_BLOCK % RA_ALIGN == 0);
static_assert((RA_IN_USE | RA_PREV_IN_USE | RA_MMAPPED) <= RA_FLAG_MASK);
static_assert(RA_CHUNK_SIZE % 4096 == 0);
static_assert(RA_LARGE_THRESHOLD < RA_CHUNK_SIZE);

// Pre:  align is a power of two; n + align - 1 does not overflow.
// Post: the smallest multiple of align that is >= n.
static inline size_t ra_round_up(size_t n, size_t align) {
    return (n + align - 1) & ~(align - 1);
}

// Pre:  out is not nullptr.
// Post: true, and *out is the block size that serves a request of `request` bytes:
//       a multiple of RA_ALIGN, >= RA_MIN_BLOCK. false on overflow, *out untouched.
[[nodiscard]] static inline bool ra_block_size_for(size_t request, size_t *out) {
    size_t worst; // largest intermediate value ra_round_up computes below
    if (__builtin_add_overflow(request, RA_HEADER_SIZE + RA_ALIGN - 1, &worst)) {
        return false;
    }
    size_t size = ra_round_up(request + RA_HEADER_SIZE, RA_ALIGN);
    *out = size < RA_MIN_BLOCK ? RA_MIN_BLOCK : size;
    return true;
}

// The helpers below take any block inside a chunk, the sentinel included, unless
// noted otherwise. The sentinel is a bare header: only its header may be accessed.
// Lock: held.

static inline size_t ra_block_size(const ra_block *block) {
    return block->header.size_flags & ~RA_FLAG_MASK;
}

static inline bool ra_block_in_use(const ra_block *block) {
    return (block->header.size_flags & RA_IN_USE) != 0;
}

static inline bool ra_block_prev_in_use(const ra_block *block) {
    return (block->header.size_flags & RA_PREV_IN_USE) != 0;
}

// Pre:  block is not the sentinel.
static inline ra_block *ra_block_next(ra_block *block) {
    return (ra_block *)((unsigned char *)block + ra_block_size(block));
}

// Pre:  the previous block is free; otherwise prev_size is meaningless.
static inline ra_block *ra_block_prev(ra_block *block) {
    return (ra_block *)((unsigned char *)block - block->header.prev_size);
}

// Pre:  block is not the sentinel.
static inline void *ra_block_payload(ra_block *block) {
    return (unsigned char *)block + RA_HEADER_SIZE;
}

// Pre:  ptr was returned by ra_block_payload.
static inline ra_block *ra_block_from_payload(void *ptr) {
    return (ra_block *)((unsigned char *)ptr - RA_HEADER_SIZE);
}

// Pre:  size is a multiple of RA_ALIGN; flags has no bits outside RA_FLAG_MASK.
// Post: size and flags are replaced; prev_size is untouched.
static inline void ra_set_header(ra_block *block, size_t size, size_t flags) {
    block->header.size_flags = size | flags;
}

#endif
