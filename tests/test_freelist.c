#include "arena.h"
#include "block.h"
#include "check.h"
#include "freelist.h"
#include "runalloc.h"

constexpr size_t NBLOCKS = 64;

// Post: true if the heap is back to one free block that fills the chunk.
static bool heap_is_whole(void) {
    const ra_block *first = ra_freelist_first();
    return first != nullptr && first->fd == nullptr && ra_block_size(first) == RA_CHUNK_USABLE;
}

static ra_block *take(size_t size) {
    ra_block *block = ra_freelist_take(size);
    CHECK(block != nullptr);
    CHECK(ra_block_in_use(block));
    CHECK(ra_block_size(block) == size);
    ra_check_heap();
    return block;
}

static void add(ra_block *block) {
    ra_freelist_add(block);
    ra_check_heap();
}

// Frees three neighbours in every order. Together the orders cover a merge with no
// neighbour, the next one, the previous one and both.
static void test_merge_orders(void) {
    static const size_t orders[][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2},
                                       {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
    for (size_t i = 0; i < sizeof orders / sizeof orders[0]; i++) {
        ra_block *blocks[3];
        blocks[0] = take(32);
        blocks[1] = take(64);
        blocks[2] = take(128);
        ra_block *guard = take(32); // keeps the three apart from the rest of the chunk
        CHECK(ra_block_next(blocks[0]) == blocks[1]);
        CHECK(ra_block_next(blocks[1]) == blocks[2]);
        CHECK(ra_block_next(blocks[2]) == guard);

        for (size_t j = 0; j < 3; j++) {
            add(blocks[orders[i][j]]);
        }
        CHECK(!ra_block_in_use(blocks[0]));
        CHECK(ra_block_size(blocks[0]) == 32 + 64 + 128);
        CHECK(ra_block_next(blocks[0]) == guard);

        add(guard);
        CHECK(heap_is_whole());
    }
}

// Free every other block, which merges nothing, then the ones in between, each of
// which merges on both sides.
static void test_merge_checkerboard(void) {
    ra_block *blocks[NBLOCKS];
    for (size_t i = 0; i < NBLOCKS; i++) {
        blocks[i] = take(RA_MIN_BLOCK + i * RA_ALIGN);
    }
    for (size_t i = 0; i < NBLOCKS; i += 2) {
        add(blocks[i]);
    }
    for (size_t i = 1; i < NBLOCKS; i += 2) {
        add(blocks[i]);
    }
    CHECK(heap_is_whole());
}

// A block that fills the chunk exactly leaves the list empty.
static void test_exhaust(void) {
    ra_block *all = take(RA_CHUNK_USABLE);
    CHECK(ra_freelist_first() == nullptr);
    CHECK(ra_freelist_take(RA_MIN_BLOCK) == nullptr);
    add(all);
    CHECK(heap_is_whole());
}

int main(void) {
    CHECK(ra_freelist_first() == nullptr);
    CHECK(ra_freelist_take(RA_MIN_BLOCK) == nullptr);

    ra_chunk *chunk = ra_arena_grow();
    CHECK(chunk != nullptr);
    add(ra_chunk_first(chunk));
    CHECK(heap_is_whole());

    test_merge_orders();
    test_merge_checkerboard();
    test_exhaust();
    return EXIT_SUCCESS;
}
