#include "large.h"

#include "debug.h"

#include <stdint.h>
#include <sys/mman.h>

// The first payload byte can be no closer to the start of the mapping than this.
constexpr size_t MIN_PAYLOAD_OFFSET = sizeof(ra_large) + RA_HEADER_SIZE;

// Head of the list of large blocks. The first node's prev and the last node's next
// are nullptr. Lock: held.
static ra_large *head = nullptr;

static ra_large *link_of(ra_block *block) {
    return (ra_large *)((unsigned char *)block - sizeof(ra_large));
}

// Pre:  large is not on the list.
// Lock: held.
static void list_push(ra_large *large) {
    large->next = head;
    large->prev = nullptr;
    if (head != nullptr) {
        head->prev = large;
    }
    head = large;
}

// Pre:  large is on the list.
// Lock: held.
static void list_remove(ra_large *large) {
    if (large->prev == nullptr) {
        RA_ASSERT(head == large);
        head = large->next;
    } else {
        RA_ASSERT(large->prev->next == large);
        large->prev->next = large->next;
    }
    if (large->next != nullptr) {
        RA_ASSERT(large->next->prev == large);
        large->next->prev = large->prev;
    }
}

// Post: true, and *out is the length of a mapping that holds a block of size bytes
//       at offset; false on overflow.
static bool mapping_length(size_t offset, size_t size, size_t *out) {
    size_t end;
    size_t worst; // largest intermediate value ra_round_up computes below
    if (__builtin_add_overflow(offset, size, &end) ||
        __builtin_add_overflow(end, RA_PAGE_SIZE - 1, &worst)) {
        return false;
    }
    *out = ra_round_up(end, RA_PAGE_SIZE);
    return true;
}

ra_block *ra_large_alloc(size_t size, size_t alignment) {
    // Where the aligned payload starts depends on the address the kernel picks, but
    // it is never further in than this.
    size_t max_offset = alignment < MIN_PAYLOAD_OFFSET ? MIN_PAYLOAD_OFFSET : alignment;
    size_t length;
    if (!mapping_length(max_offset - RA_HEADER_SIZE, size, &length)) {
        return nullptr;
    }
    void *mapping =
        mmap(nullptr, length, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mapping == MAP_FAILED) {
        return nullptr;
    }

    uintptr_t start = (uintptr_t)mapping;
    uintptr_t payload = ra_round_up(start + MIN_PAYLOAD_OFFSET, alignment);
    size_t offset = payload - start - RA_HEADER_SIZE;

    ra_block *block = (ra_block *)((unsigned char *)mapping + offset);
    block->header.prev_size = offset;
    ra_set_header(block, length - offset, RA_IN_USE | RA_MMAPPED);
    list_push(link_of(block));
    return block;
}

ra_block *ra_large_resize(ra_block *block, size_t size) {
    RA_ASSERT(ra_block_is_large(block));

    size_t offset = block->header.prev_size;
    size_t old_length = offset + ra_block_size(block);
    size_t length;
    if (!mapping_length(offset, size, &length)) {
        return nullptr;
    }
    if (length == old_length) {
        return block;
    }

    // If the mapping moves, pointers to the link inside it go stale. Off the list
    // there are none.
    list_remove(link_of(block));
    void *mapping = mremap((unsigned char *)block - offset, old_length, length, MREMAP_MAYMOVE);
    if (mapping == MAP_FAILED) {
        list_push(link_of(block));
        return nullptr;
    }
    block = (ra_block *)((unsigned char *)mapping + offset);
    ra_set_header(block, length - offset, RA_IN_USE | RA_MMAPPED);
    list_push(link_of(block));
    return block;
}

void ra_large_free(ra_block *block) {
    RA_ASSERT(ra_block_is_large(block));

    size_t offset = block->header.prev_size;
    size_t length = offset + ra_block_size(block);
    list_remove(link_of(block));
    // This fails only if the kernel is out of memory for its own bookkeeping. The
    // mapping then leaks, which is no reason to abort.
    munmap((unsigned char *)block - offset, length);
}

ra_large *ra_large_first(void) {
    return head;
}
