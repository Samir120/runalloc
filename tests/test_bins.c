#include "arena.h"
#include "block.h"
#include "check.h"
#include "freelist.h"

#include <stdint.h>

// One bin for every block size up to RA_EXACT_MAX.
static void test_exact(void) {
    for (size_t bin = 0; bin < RA_EXACT_BINS; bin++) {
        CHECK(ra_bin_index(RA_MIN_BLOCK + bin * RA_ALIGN) == bin);
    }
}

// Both ends of every later bin, against the table in DESIGN.md.
static void test_geometric(void) {
    static const size_t last[] = {2048, 4096, 8192, 16384, 32768, 65536};
    size_t first = RA_EXACT_MAX + RA_ALIGN;
    size_t bin = RA_EXACT_BINS;
    for (size_t i = 0; i < sizeof last / sizeof last[0]; i++) {
        CHECK(ra_bin_index(first) == bin);
        CHECK(ra_bin_index(last[i]) == bin);
        first = last[i] + RA_ALIGN;
        bin++;
    }

    // The last bin takes everything else.
    CHECK(bin == RA_NBINS - 1);
    CHECK(ra_bin_index(first) == bin);
    CHECK(ra_bin_index(RA_CHUNK_USABLE) == bin);
    CHECK(ra_bin_index(SIZE_MAX & ~RA_FLAG_MASK) == bin);
}

// From one block size to the next the bin stays the same or goes up by one. This is
// what allows a search for a free block to start at the bin of the requested size.
static void test_order(void) {
    size_t bin = 0;
    for (size_t size = RA_MIN_BLOCK; size <= RA_CHUNK_USABLE; size += RA_ALIGN) {
        size_t next = ra_bin_index(size);
        CHECK(next == bin || next == bin + 1);
        bin = next;
    }
    CHECK(bin == RA_NBINS - 1);
}

int main(void) {
    test_exact();
    test_geometric();
    test_order();
    return EXIT_SUCCESS;
}
