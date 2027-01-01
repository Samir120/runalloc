#include "arena.h"
#include "check.h"
#include "large.h"
#include "runalloc.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>

constexpr size_t MAX_ALIGNMENT = 1024 * 1024;

static void check_malloc(size_t size) {
    void *p = ra_malloc(size);
    CHECK(p != nullptr);
    CHECK((uintptr_t)p % RA_ALIGN == 0);
    ra_free(p);
}

static void test_malloc(void) {
    for (size_t size = 0; size <= 256; size++) {
        check_malloc(size);
    }
    for (size_t size = 512; size <= 32768; size *= 2) {
        check_malloc(size - 1);
        check_malloc(size);
        check_malloc(size + 1);
    }
}

// Post: true if the only chunk is one free block again and no large block is left.
static bool is_heap_empty(void) {
    ra_chunk *chunk = ra_arena_chunks();
    const ra_block *first = ra_chunk_first(chunk);
    return chunk->next == nullptr && !ra_block_in_use(first) &&
           ra_block_size(first) == RA_CHUNK_USABLE && ra_large_first() == nullptr;
}

// Every alignment, on both sides of the large threshold.
static void test_alignments(void) {
    static const size_t sizes[] = {0, 1, 100, 4096, 100'000, 200'000};
    for (size_t alignment = 1; alignment <= MAX_ALIGNMENT; alignment *= 2) {
        for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
            unsigned char *p = ra_aligned_alloc(alignment, sizes[i]);
            CHECK(p != nullptr);
            CHECK((uintptr_t)p % alignment == 0);
            CHECK((uintptr_t)p % RA_ALIGN == 0);
            CHECK(ra_usable_size(p) >= sizes[i]);
            memset(p, 0xff, ra_usable_size(p));
            ra_check_heap();
            ra_free(p);
            ra_check_heap();
            CHECK(is_heap_empty());
        }
    }
}

// The spacer moves the start of the free space on by 16 bytes a round. That covers a
// payload that is aligned already, one that is 16 bytes short of it, where the front
// would be too small for a block, and everything in between.
static void test_every_offset(void) {
    constexpr size_t alignment = 256;
    for (size_t spacer = 16; spacer <= 16 + 2 * alignment; spacer += 16) {
        void *before = ra_malloc(spacer);
        unsigned char *p = ra_aligned_alloc(alignment, 100);
        void *after = ra_malloc(1);
        CHECK(before != nullptr && p != nullptr && after != nullptr);
        CHECK((uintptr_t)p % alignment == 0);

        // The padding went back: what is left cannot hold another block.
        CHECK(ra_usable_size(p) < 100 + RA_ALIGN + RA_MIN_BLOCK);
        memset(p, 0xff, ra_usable_size(p));
        ra_check_heap();

        ra_free(before);
        ra_free(p);
        ra_free(after);
        ra_check_heap();
        CHECK(is_heap_empty());
    }
}

// An aligned block is an ordinary block to ra_realloc, whichever path it came from.
static void test_realloc(void) {
    static const size_t alignments[] = {64, 4096, MAX_ALIGNMENT};
    static const size_t sizes[] = {50, 5000, 500'000, 200'000, 100};
    for (size_t i = 0; i < sizeof alignments / sizeof alignments[0]; i++) {
        unsigned char *p = ra_aligned_alloc(alignments[i], 1000);
        CHECK(p != nullptr);
        memset(p, 0xab, 1000);
        for (size_t j = 0; j < sizeof sizes / sizeof sizes[0]; j++) {
            p = ra_realloc(p, sizes[j]);
            CHECK(p != nullptr);
            CHECK(p[0] == 0xab && p[49] == 0xab);
            ra_check_heap();
        }
        ra_free(p);
        CHECK(is_heap_empty());
    }
}

static void test_errors(void) {
    static const size_t bad[] = {0, 3, 24, SIZE_MAX};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        errno = 0;
        CHECK(ra_aligned_alloc(bad[i], 100) == nullptr);
        CHECK(errno == EINVAL);
    }

    // Too much for ra_block_size_for, for the padding, and for the kernel.
    static const size_t alignments[] = {64, 4096, SIZE_MAX / 2 + 1};
    static const size_t sizes[] = {SIZE_MAX, SIZE_MAX - 100, 100};
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        errno = 0;
        CHECK(ra_aligned_alloc(alignments[i], sizes[i]) == nullptr);
        CHECK(errno == ENOMEM);
    }
    CHECK(is_heap_empty());
}

int main(void) {
    test_malloc();
    test_alignments();
    test_every_offset();
    test_realloc();
    test_errors();
    return EXIT_SUCCESS;
}
