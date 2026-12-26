#include "check.h"
#include "runalloc.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>

constexpr size_t NBLOCKS = 200;

static void test_zero_size(void) {
    void *a = ra_malloc(0);
    void *b = ra_malloc(0);
    CHECK(a != nullptr);
    CHECK(b != nullptr);
    CHECK(a != b);
    ra_free(a);
    ra_free(b);
}

static void test_free_nullptr(void) {
    ra_free(nullptr);
}

// Fill every block with its own byte, then verify all of them: an overlap
// between any two blocks shows up as a wrong byte.
static void test_no_overlap(void) {
    unsigned char *blocks[NBLOCKS];
    for (size_t i = 0; i < NBLOCKS; i++) {
        blocks[i] = ra_malloc(i + 1);
        CHECK(blocks[i] != nullptr);
        memset(blocks[i], (int)i, i + 1);
    }
    for (size_t i = 0; i < NBLOCKS; i++) {
        for (size_t j = 0; j <= i; j++) {
            CHECK(blocks[i][j] == i);
        }
        ra_free(blocks[i]);
    }
}

// Sizes around the point where adding the header and rounding up wraps.
static void test_overflow(void) {
    static const size_t sizes[] = {SIZE_MAX, SIZE_MAX - 15, SIZE_MAX - 30, SIZE_MAX - 31};
    for (size_t i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        errno = 0;
        CHECK(ra_malloc(sizes[i]) == nullptr);
        CHECK(errno == ENOMEM);
    }

    void *p = ra_malloc(32);
    CHECK(p != nullptr);
    ra_free(p);
}

int main(void) {
    test_zero_size();
    test_free_nullptr();
    test_no_overlap();
    test_overflow();
    return EXIT_SUCCESS;
}
