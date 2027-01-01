#include "freelist.h"

#include "debug.h"

#include <stdbit.h>
#include <stdint.h>

// The first block in each bin. Its bk and the last block's fd are nullptr.
// Lock: held.
static ra_block *bins[RA_NBINS];

size_t ra_bin_index(size_t size) {
    RA_ASSERT(size >= RA_MIN_BLOCK);

    if (size <= RA_EXACT_MAX) {
        return (size - RA_MIN_BLOCK) / RA_ALIGN;
    }
    // The bit width goes up by one each time size - 1 doubles. Without the - 1, a power
    // of two would end up one bin too high.
    size_t bin = RA_EXACT_BINS + stdc_bit_width(size - 1) - stdc_bit_width(RA_EXACT_MAX);
    return bin < RA_NBINS ? bin : RA_NBINS - 1;
}

// Pre:  block is free, its size is final and it is not in a bin.
// Lock: held.
static void bin_push(ra_block *block) {
    ra_block **head = &bins[ra_bin_index(ra_block_size(block))];
    block->fd = *head;
    block->bk = nullptr;
    if (*head != nullptr) {
        (*head)->bk = block;
    }
    *head = block;
}

// Pre:  block is in a bin and its size has not changed since it was put there.
// Lock: held.
static void bin_remove(ra_block *block) {
    if (block->bk == nullptr) {
        ra_block **head = &bins[ra_bin_index(ra_block_size(block))];
        RA_ASSERT(*head == block);
        *head = block->fd;
    } else {
        RA_ASSERT(block->bk->fd == block);
        block->bk->fd = block->fd;
    }
    if (block->fd != nullptr) {
        RA_ASSERT(block->fd->bk == block);
        block->fd->bk = block->bk;
    }
}

// Cuts an in-use block down to size bytes and frees the rest, unless the rest is
// too small to be a block.
// Pre:  block is in use; size is a block size <= ra_block_size(block).
// Lock: held.
static void split(ra_block *block, size_t size) {
    RA_ASSERT(ra_block_in_use(block));
    RA_ASSERT(size <= ra_block_size(block));

    size_t rest = ra_block_size(block) - size;
    if (rest < RA_MIN_BLOCK) {
        return;
    }
    ra_set_header(block, size, block->header.size_flags & RA_FLAG_MASK);
    ra_block *tail = ra_block_next(block);
    ra_set_header(tail, rest, RA_PREV_IN_USE);
    ra_freelist_add(tail);
}

void ra_freelist_add(ra_block *block) {
    // If block merges into the one before it, this header is left behind inside the
    // merged block. Clearing the flag first lets ra_free recognise a double free for
    // as long as those bytes are not reused.
    block->header.size_flags &= ~RA_IN_USE;

    size_t size = ra_block_size(block);
    ra_block *next = ra_block_next(block);
    if (!ra_block_in_use(next)) {
        bin_remove(next);
        size += ra_block_size(next);
    }
    if (!ra_block_prev_in_use(block)) {
        block = ra_block_prev(block);
        bin_remove(block);
        size += ra_block_size(block);
    }

    // Free blocks are never neighbours, so whatever precedes the merged block is in use.
    RA_ASSERT(ra_block_prev_in_use(block));
    ra_set_header(block, size, RA_PREV_IN_USE);

    next = ra_block_next(block);
    next->header.prev_size = size;
    next->header.size_flags &= ~RA_PREV_IN_USE;
    bin_push(block);
}

ra_block *ra_freelist_take(size_t size) {
    // Only the first bin can hold blocks that are too small.
    for (size_t bin = ra_bin_index(size); bin < RA_NBINS; bin++) {
        for (ra_block *block = bins[bin]; block != nullptr; block = block->fd) {
            if (ra_block_size(block) >= size) {
                bin_remove(block);
                block->header.size_flags |= RA_IN_USE;
                ra_block_next(block)->header.size_flags |= RA_PREV_IN_USE;
                split(block, size);
                return block;
            }
        }
    }
    return nullptr;
}

bool ra_freelist_resize(ra_block *block, size_t size) {
    RA_ASSERT(ra_block_in_use(block));

    size_t available = ra_block_size(block);
    if (available < size) {
        // The sentinel is in use, so this never reaches past the end of the chunk.
        ra_block *next = ra_block_next(block);
        if (ra_block_in_use(next) || available + ra_block_size(next) < size) {
            return false;
        }
        bin_remove(next);
        available += ra_block_size(next);
        ra_set_header(block, available, block->header.size_flags & RA_FLAG_MASK);
        ra_block_next(block)->header.size_flags |= RA_PREV_IN_USE;
    }
    split(block, size);
    return true;
}

ra_block *ra_freelist_align(ra_block *block, size_t size, size_t alignment) {
    RA_ASSERT(ra_block_in_use(block));
    RA_ASSERT(ra_block_size(block) >= size + alignment + RA_MIN_BLOCK);

    uintptr_t payload = (uintptr_t)ra_block_payload(block);
    if (payload % alignment != 0) {
        // The bytes in front become a block of their own, so an aligned address less
        // than RA_MIN_BLOCK away is too close; the next one is taken instead.
        size_t lead = ra_round_up(payload + RA_MIN_BLOCK, alignment) - payload;
        ra_block *front = block;
        block = (ra_block *)((unsigned char *)front + lead);
        ra_set_header(block, ra_block_size(front) - lead, RA_IN_USE | RA_PREV_IN_USE);
        ra_set_header(front, lead, front->header.size_flags & RA_FLAG_MASK);
        ra_freelist_add(front);
    }
    split(block, size);
    return block;
}

const ra_block *ra_freelist_first(size_t bin) {
    RA_ASSERT(bin < RA_NBINS);
    return bins[bin];
}
