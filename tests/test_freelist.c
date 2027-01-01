#include "arena.h"
#include "block.h"
#include "check.h"
#include "freelist.h"
#include "runalloc.h"

constexpr size_t NBLOCKS = 64;

// Post: true if the heap is back to one free block that fills the chunk.
static bool heap_is_whole(void) {
    const ra_block *first = ra_chunk_first(ra_arena_chunks());
    return !ra_block_in_use(first) && ra_block_size(first) == RA_CHUNK_USABLE;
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

// Post: the result of the resize; a refused one has left the size alone.
static bool resize(ra_block *block, size_t size) {
    size_t before = ra_block_size(block);
    bool resized = ra_freelist_resize(block, size);
    CHECK(ra_block_in_use(block));
    CHECK(resized || ra_block_size(block) == before);
    ra_check_heap();
    return resized;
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

// A block that fills the chunk exactly leaves nothing to take.
static void test_exhaust(void) {
    ra_block *all = take(RA_CHUNK_USABLE);
    CHECK(ra_freelist_take(RA_MIN_BLOCK) == nullptr);
    add(all);
    CHECK(heap_is_whole());
}

static void test_shrink(void) {
    ra_block *block = take(256);
    ra_block *guard = take(32);

    // 16 bytes are too few for a block of their own, so the block keeps them.
    CHECK(resize(block, 240));
    CHECK(ra_block_size(block) == 256);

    // The next block is in use: the tail becomes a free block between the two.
    CHECK(resize(block, 128));
    CHECK(ra_block_size(block) == 128);
    ra_block *tail = ra_block_next(block);
    CHECK(!ra_block_in_use(tail));
    CHECK(ra_block_next(tail) == guard);

    // The next block is free: the new tail merges with it.
    CHECK(resize(block, 64));
    CHECK(ra_block_size(block) == 64);
    tail = ra_block_next(block);
    CHECK(ra_block_size(tail) == 256 - 64);
    CHECK(ra_block_next(tail) == guard);

    add(block);
    add(guard);
    CHECK(heap_is_whole());
}

static void test_grow(void) {
    ra_block *block = take(64);
    ra_block *next = take(128);
    ra_block *guard = take(32);

    CHECK(!resize(block, 80)); // the next block is in use
    add(next);
    CHECK(!resize(block, 64 + 128 + 16)); // free, but 16 bytes too small

    // Part of the next block: the rest of it stays free.
    CHECK(resize(block, 96));
    CHECK(ra_block_size(block) == 96);
    CHECK(!ra_block_in_use(ra_block_next(block)));
    CHECK(ra_block_next(ra_block_next(block)) == guard);

    // 16 bytes would be left over, so the block takes all of it.
    CHECK(resize(block, 64 + 128 - 16));
    CHECK(ra_block_size(block) == 64 + 128);
    CHECK(ra_block_next(block) == guard);

    add(guard);
    add(block);
    CHECK(heap_is_whole());
}

// Growing stops at the sentinel.
static void test_grow_to_chunk_end(void) {
    ra_block *block = take(32);
    CHECK(!resize(block, RA_CHUNK_USABLE + RA_ALIGN));
    CHECK(resize(block, RA_CHUNK_USABLE));
    CHECK(ra_freelist_take(RA_MIN_BLOCK) == nullptr);
    CHECK(!resize(block, RA_CHUNK_USABLE + RA_ALIGN));
    add(block);
    CHECK(heap_is_whole());
}

// A block of exactly the requested size wins, even though a larger one was freed later.
static void test_exact_fit(void) {
    ra_block *small = take(64);
    ra_block *guard = take(32);
    ra_block *large = take(128);
    ra_block *end = take(32);
    add(small);
    add(large);

    CHECK(take(64) == small);

    add(small);
    add(guard);
    add(end);
    CHECK(heap_is_whole());
}

// With nothing in its own bin, a request goes to the next larger block, and what is left
// of that block goes to the bin for its new size.
static void test_next_bin(void) {
    ra_block *small = take(64);
    ra_block *guard = take(32);
    ra_block *large = take(128);
    ra_block *end = take(32);
    add(small);
    add(large);

    CHECK(take(80) == large);
    ra_block *rest = ra_block_next(large);
    CHECK(!ra_block_in_use(rest));
    CHECK(ra_freelist_first(ra_bin_index(128)) == nullptr);
    CHECK(ra_freelist_first(ra_bin_index(48)) == rest);
    CHECK(take(48) == rest);

    add(large);
    add(rest);
    add(guard);
    add(end);
    CHECK(heap_is_whole());
}

// 1040 and 2048 share a bin, so a block found there can be too small. The smaller one is
// freed last and comes first in the bin.
static void test_first_fit_in_bin(void) {
    CHECK(ra_bin_index(1040) == ra_bin_index(2048));
    ra_block *large = take(2048);
    ra_block *guard = take(32);
    ra_block *small = take(1040);
    ra_block *end = take(32);
    add(large);
    add(small);
    CHECK(ra_freelist_first(ra_bin_index(2048)) == small);

    CHECK(take(2048) == large);
    CHECK(take(1040) == small);

    add(large);
    add(small);
    add(guard);
    add(end);
    CHECK(heap_is_whole());
}

int main(void) {
    CHECK(ra_freelist_take(RA_MIN_BLOCK) == nullptr);

    ra_chunk *chunk = ra_arena_grow();
    CHECK(chunk != nullptr);
    add(ra_chunk_first(chunk));
    CHECK(heap_is_whole());

    test_merge_orders();
    test_merge_checkerboard();
    test_exhaust();
    test_shrink();
    test_grow();
    test_grow_to_chunk_end();
    test_exact_fit();
    test_next_bin();
    test_first_fit_in_bin();
    return EXIT_SUCCESS;
}
