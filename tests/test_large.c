#include "arena.h"
#include "block.h"
#include "check.h"
#include "large.h"
#include "runalloc.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>

constexpr size_t KIB = 1024;
constexpr size_t MIB = 1024 * KIB;

// The smallest request whose block reaches RA_LARGE_THRESHOLD.
constexpr size_t FIRST_LARGE = RA_LARGE_THRESHOLD - RA_HEADER_SIZE - RA_ALIGN + 1;

static size_t large_count(void) {
    size_t count = 0;
    for (const ra_large *large = ra_large_first(); large != nullptr; large = large->next) {
        count++;
    }
    return count;
}

// Post: whether the page that contains address is mapped.
static bool is_mapped(uintptr_t address) {
    unsigned char resident;
    void *page = (void *)(address & ~(RA_PAGE_SIZE - 1));
    return mincore(page, 1, &resident) == 0;
}

// Checks everything large.h promises about a block's header.
static void check_layout(ra_block *block, size_t size, size_t alignment) {
    uintptr_t address = (uintptr_t)block;
    size_t offset = block->header.prev_size;
    CHECK(ra_block_is_large(block));
    CHECK(ra_block_in_use(block));
    CHECK(ra_block_size(block) >= size);
    CHECK(offset >= sizeof(ra_large));
    CHECK((address - offset) % RA_PAGE_SIZE == 0);
    CHECK((offset + ra_block_size(block)) % RA_PAGE_SIZE == 0);
    CHECK((uintptr_t)ra_block_payload(block) % alignment == 0);
}

static void test_alloc_free(void) {
    size_t size = 200 * KIB;
    ra_block *block = ra_large_alloc(size, RA_ALIGN);
    CHECK(block != nullptr);
    check_layout(block, size, RA_ALIGN);
    CHECK(block->header.prev_size == sizeof(ra_large));
    CHECK(ra_large_block(ra_large_first()) == block);

    // All of it is writable, and the last byte is on the last page of the mapping.
    memset(ra_block_payload(block), 0xff, ra_block_size(block) - RA_HEADER_SIZE);

    uintptr_t first = (uintptr_t)block;
    uintptr_t last = first + ra_block_size(block) - 1;
    CHECK(is_mapped(first) && is_mapped(last));
    ra_large_free(block);
    CHECK(!is_mapped(first) && !is_mapped(last));
    CHECK(ra_large_first() == nullptr);
}

// Frees the middle, the first and the last node of the list.
static void test_list(void) {
    ra_block *a = ra_large_alloc(MIB, RA_ALIGN);
    ra_block *b = ra_large_alloc(MIB, RA_ALIGN);
    ra_block *c = ra_large_alloc(MIB, RA_ALIGN);
    ra_block *d = ra_large_alloc(MIB, RA_ALIGN);
    CHECK(a != nullptr && b != nullptr && c != nullptr && d != nullptr);
    CHECK(large_count() == 4);
    ra_large_free(b);
    CHECK(large_count() == 3);
    ra_large_free(d);
    CHECK(large_count() == 2);
    ra_large_free(a);
    CHECK(large_count() == 1);
    CHECK(ra_large_block(ra_large_first()) == c);
    ra_large_free(c);
    CHECK(large_count() == 0);
}

static void test_alignment(void) {
    size_t size = 200 * KIB;
    for (size_t alignment = RA_ALIGN; alignment <= 4 * MIB; alignment *= 2) {
        ra_block *block = ra_large_alloc(size, alignment);
        CHECK(block != nullptr);
        check_layout(block, size, alignment);
        memset(ra_block_payload(block), 0xff, ra_block_size(block) - RA_HEADER_SIZE);

        // The offset has to survive a resize for the mapping to be found again.
        block = ra_large_resize(block, 2 * size);
        CHECK(block != nullptr);
        check_layout(block, 2 * size, RA_ALIGN);
        uintptr_t mapping = (uintptr_t)block - block->header.prev_size;
        ra_large_free(block);
        CHECK(!is_mapped(mapping));
    }
    CHECK(large_count() == 0);
}

static void test_resize(void) {
    static const size_t sizes[] = {300 * KIB, 64 * MIB, 5 * MIB, 128 * KIB, 128 * KIB + 16};
    ra_block *before = ra_large_alloc(MIB, RA_ALIGN);
    ra_block *block = ra_large_alloc(MIB, RA_ALIGN);
    ra_block *after = ra_large_alloc(MIB, RA_ALIGN);
    CHECK(before != nullptr && block != nullptr && after != nullptr);
    unsigned char *p = ra_block_payload(block);
    memset(p, 0xab, 100 * KIB);

    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        block = ra_large_resize(block, sizes[i]);
        CHECK(block != nullptr);
        check_layout(block, sizes[i], RA_ALIGN);
        CHECK(ra_block_size(block) < sizes[i] + RA_PAGE_SIZE);
        CHECK(large_count() == 3);
        p = ra_block_payload(block);
        for (size_t j = 0; j < 100 * KIB; j++) {
            CHECK(p[j] == 0xab);
        }
        p[sizes[i] - RA_HEADER_SIZE - 1] = 1;
    }
    ra_large_free(before);
    ra_large_free(block);
    ra_large_free(after);
    CHECK(large_count() == 0);
}

// The last size overflows in mapping_length; the kernel refuses the other one.
static void test_failure(void) {
    static const size_t sizes[] = {SIZE_MAX / 2 + 1, SIZE_MAX - 15};
    ra_block *block = ra_large_alloc(MIB, RA_ALIGN);
    CHECK(block != nullptr);
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        CHECK(ra_large_alloc(sizes[i], RA_ALIGN) == nullptr);
        CHECK(ra_large_alloc(MIB, SIZE_MAX / 2 + 1) == nullptr);
        CHECK(ra_large_resize(block, sizes[i]) == nullptr);
        check_layout(block, MIB, RA_ALIGN);
        CHECK(large_count() == 1);
    }
    ra_large_free(block);
}

static bool all_bytes(const unsigned char *p, unsigned char value, size_t size) {
    for (size_t i = 0; i < size; i++) {
        if (p[i] != value) {
            return false;
        }
    }
    return true;
}

// From here on through the public functions. The threshold decides who serves a
// request, and ra_free finds the way back.
static void test_routing(void) {
    void *small = ra_malloc(FIRST_LARGE - 1);
    CHECK(small != nullptr);
    CHECK(large_count() == 0);
    CHECK(ra_arena_chunks() != nullptr && ra_arena_chunks()->next == nullptr);

    unsigned char *p = ra_malloc(FIRST_LARGE);
    CHECK(p != nullptr);
    CHECK(large_count() == 1);
    CHECK(ra_usable_size(p) >= FIRST_LARGE);
    memset(p, 0xff, ra_usable_size(p));
    ra_check_heap();
    ra_free(p);
    CHECK(!is_mapped((uintptr_t)p));

    p = ra_calloc(1000, 1000);
    CHECK(p != nullptr);
    CHECK(large_count() == 1);
    CHECK(all_bytes(p, 0, 1000 * 1000));
    ra_free(p);

    // Far more than a chunk holds, and still no new chunk.
    p = ra_malloc(100 * MIB);
    CHECK(p != nullptr);
    ra_free(p);
    CHECK(large_count() == 0);
    CHECK(ra_arena_chunks()->next == nullptr);
    ra_free(small);
    ra_check_heap();
}

static void test_realloc_across_threshold(void) {
    unsigned char *p = ra_malloc(100 * KIB);
    CHECK(p != nullptr);
    CHECK(large_count() == 0);
    memset(p, 0xab, 100 * KIB);

    // The rest of the chunk is free, so there is room to grow in place.
    CHECK(!ra_block_in_use(ra_block_next(ra_block_from_payload(p))));
    unsigned char *grown = ra_realloc(p, 200 * KIB);
    CHECK(grown != nullptr);
    CHECK(large_count() == 1);
    CHECK(all_bytes(grown, 0xab, 100 * KIB));
    ra_check_heap();

    // The old block is free again.
    unsigned char *q = ra_malloc(100 * KIB);
    CHECK(q == p);
    ra_free(q);

    memset(grown, 0xcd, 200 * KIB);
    grown = ra_realloc(grown, 10 * MIB);
    CHECK(grown != nullptr);
    CHECK(large_count() == 1);
    CHECK(all_bytes(grown, 0xcd, 200 * KIB));
    ra_check_heap();

    unsigned char *shrunk = ra_realloc(grown, 1000);
    CHECK(shrunk != nullptr);
    CHECK(large_count() == 0);
    CHECK(!is_mapped((uintptr_t)grown));
    CHECK(all_bytes(shrunk, 0xcd, 1000));
    ra_check_heap();
    ra_free(shrunk);
}

static void test_realloc_failure(void) {
    static const size_t sizes[] = {SIZE_MAX / 2, SIZE_MAX - 100, SIZE_MAX};
    unsigned char *p = ra_malloc(MIB);
    CHECK(p != nullptr);
    memset(p, 0xab, MIB);
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        errno = 0;
        CHECK(ra_realloc(p, sizes[i]) == nullptr);
        CHECK(errno == ENOMEM);
        CHECK(all_bytes(p, 0xab, MIB));
        ra_check_heap();
    }
    CHECK(ra_realloc(p, 0) == nullptr);
    CHECK(large_count() == 0);
}

int main(void) {
    test_alloc_free();
    test_list();
    test_alignment();
    test_resize();
    test_failure();

    test_routing();
    test_realloc_across_threshold();
    test_realloc_failure();
    return EXIT_SUCCESS;
}
