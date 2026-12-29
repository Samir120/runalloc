#include "arena.h"
#include "check.h"
#include "runalloc.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>

constexpr size_t NBIG = 100;
constexpr size_t BIG = 100 * 1024;

static size_t chunk_count(void) {
    size_t count = 0;
    for (const ra_chunk *chunk = ra_arena_chunks(); chunk != nullptr; chunk = chunk->next) {
        count++;
    }
    return count;
}

static void fill(unsigned char *p, size_t size) {
    for (size_t i = 0; i < size; i++) {
        p[i] = (i * 7 + 1) & 0xff;
    }
}

static bool is_filled(const unsigned char *p, size_t size) {
    for (size_t i = 0; i < size; i++) {
        if (p[i] != ((i * 7 + 1) & 0xff)) {
            return false;
        }
    }
    return true;
}

static void test_edge_cases(void) {
    unsigned char *p = ra_realloc(nullptr, 100);
    CHECK(p != nullptr);
    CHECK(ra_usable_size(p) >= 100);

    // Size 0 frees the block, so the next allocation finds it again.
    CHECK(ra_realloc(p, 0) == nullptr);
    ra_check_heap();
    unsigned char *q = ra_malloc(100);
    CHECK(q == p);
    ra_free(q);
}

static void test_in_place(void) {
    unsigned char *p = ra_malloc(1000);
    unsigned char *next = ra_malloc(1000);
    unsigned char *guard = ra_malloc(1);
    CHECK(p != nullptr && next != nullptr && guard != nullptr);
    fill(p, 1000);

    CHECK(ra_realloc(p, 200) == p);
    ra_check_heap();
    CHECK(is_filled(p, 200));

    ra_free(next);
    CHECK(ra_realloc(p, 1800) == p);
    ra_check_heap();
    CHECK(is_filled(p, 200));

    ra_free(p);
    ra_free(guard);
}

static void test_move(void) {
    unsigned char *p = ra_malloc(100);
    unsigned char *guard = ra_malloc(1);
    CHECK(p != nullptr && guard != nullptr);
    fill(p, 100);

    unsigned char *moved = ra_realloc(p, 5000);
    CHECK(moved != nullptr && moved != p);
    ra_check_heap();
    CHECK(is_filled(moved, 100));

    // The old block was freed.
    unsigned char *q = ra_malloc(100);
    CHECK(q == p);

    ra_free(q);
    ra_free(moved);
    ra_free(guard);
}

// Every pair of sizes, with a neighbour in the way or not.
static void test_contents(void) {
    static const size_t sizes[] = {1, 16, 17, 100, 1000, 1009, 8000, 100'000};
    constexpr size_t n = sizeof sizes / sizeof sizes[0];
    for (size_t i = 0; i < n * n * 2; i++) {
        size_t from = sizes[i % n];
        size_t to = sizes[i / n % n];
        unsigned char *p = ra_malloc(from);
        void *guard = i < n * n ? nullptr : ra_malloc(1);
        CHECK(p != nullptr);
        fill(p, from);

        p = ra_realloc(p, to);
        CHECK(p != nullptr);
        CHECK((uintptr_t)p % 16 == 0);
        CHECK(ra_usable_size(p) >= to);
        CHECK(is_filled(p, from < to ? from : to));
        fill(p, to);
        ra_check_heap();
        ra_free(p);
        ra_free(guard);
    }
}

// A failed call reports ENOMEM, maps nothing and leaves the old block alone.
static void test_failure(void) {
    static const size_t sizes[] = {SIZE_MAX, SIZE_MAX - 30, SIZE_MAX / 2};
    unsigned char *p = ra_malloc(100);
    CHECK(p != nullptr);
    fill(p, 100);
    size_t chunks = chunk_count();

    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        errno = 0;
        CHECK(ra_malloc(sizes[i]) == nullptr);
        CHECK(errno == ENOMEM);
        errno = 0;
        CHECK(ra_realloc(p, sizes[i]) == nullptr);
        CHECK(errno == ENOMEM);
    }
    CHECK(chunk_count() == chunks);
    CHECK(is_filled(p, 100));
    ra_check_heap();
    ra_free(p);
}

static void test_calloc(void) {
    // Dirty the memory first: fresh pages are zero already.
    unsigned char *dirty = ra_malloc(1000);
    CHECK(dirty != nullptr);
    memset(dirty, 0xff, 1000);
    ra_free(dirty);
    unsigned char *p = ra_calloc(10, 100);
    CHECK(p == dirty);
    for (size_t i = 0; i < 1000; i++) {
        CHECK(p[i] == 0);
    }
    ra_free(p);

    // The product wraps to 0 and to 16: both would succeed without the check.
    errno = 0;
    CHECK(ra_calloc(SIZE_MAX / 2 + 1, 2) == nullptr);
    CHECK(errno == ENOMEM);
    errno = 0;
    CHECK(ra_calloc(SIZE_MAX / 16 + 2, 16) == nullptr);
    CHECK(errno == ENOMEM);

    void *a = ra_calloc(0, 8);
    void *b = ra_calloc(8, 0);
    CHECK(a != nullptr && b != nullptr && a != b);
    ra_free(a);
    ra_free(b);
}

// All of the usable size belongs to the caller, not only the requested bytes.
static void test_usable_size(void) {
    CHECK(ra_usable_size(nullptr) == 0);
    for (size_t size = 0; size <= 200; size++) {
        unsigned char *p = ra_malloc(size);
        unsigned char *guard = ra_malloc(1);
        CHECK(p != nullptr && guard != nullptr);
        CHECK(ra_usable_size(p) >= size);
        memset(p, 0xff, ra_usable_size(p));
        ra_check_heap();
        ra_free(p);
        ra_free(guard);
    }
}

// Ten blocks of 100 KiB fill a chunk, so these need at least ten chunks.
static void test_arena_growth(void) {
    unsigned char *blocks[NBIG];
    for (size_t i = 0; i < NBIG; i++) {
        blocks[i] = ra_malloc(BIG);
        CHECK(blocks[i] != nullptr);
        memset(blocks[i], (int)i, BIG);
    }
    ra_check_heap();
    size_t chunks = chunk_count();
    CHECK(chunks >= 10);

    for (size_t i = 0; i < NBIG; i++) {
        for (size_t j = 0; j < BIG; j++) {
            CHECK(blocks[i][j] == i);
        }
        ra_free(blocks[i]);
    }
    ra_check_heap();

    // The freed chunks serve the same load again.
    for (size_t i = 0; i < NBIG; i++) {
        blocks[i] = ra_malloc(BIG);
        CHECK(blocks[i] != nullptr);
    }
    CHECK(chunk_count() == chunks);
    for (size_t i = 0; i < NBIG; i++) {
        ra_free(blocks[i]);
    }
    ra_check_heap();
}

int main(void) {
    test_edge_cases();
    test_in_place();
    test_move();
    test_contents();
    test_failure();
    test_calloc();
    test_usable_size();
    test_arena_growth();
    return EXIT_SUCCESS;
}
