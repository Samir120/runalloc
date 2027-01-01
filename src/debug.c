#include "debug.h"

#include "arena.h"
#include "block.h"
#include "freelist.h"
#include "large.h"

#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

// One line of diagnostics, built on the stack and written with a single write(2).
// Text that does not fit is dropped.
typedef struct ra_line ra_line;
struct ra_line {
    size_t length;
    char text[256];
};

static void put_char(ra_line *line, char c) {
    if (line->length < sizeof line->text) {
        line->text[line->length] = c;
        line->length++;
    }
}

static void put_text(ra_line *line, const char *text) {
    for (; *text != '\0'; text++) {
        put_char(line, *text);
    }
}

// Pre:  base is 10 or 16.
static void put_number(ra_line *line, size_t value, size_t base) {
    char digits[20]; // SIZE_MAX has 20 decimal digits
    size_t count = 0;
    do {
        digits[count] = "0123456789abcdef"[value % base];
        count++;
        value /= base;
    } while (value != 0);

    if (base == 16) {
        put_text(line, "0x");
    }
    while (count > 0) {
        count--;
        put_char(line, digits[count]);
    }
}

static void put_address(ra_line *line, const void *address) {
    put_number(line, (uintptr_t)address, 16);
}

static void write_line(ra_line *line) {
    // Keep room for the newline even when the text was cut off.
    if (line->length == sizeof line->text) {
        line->length--;
    }
    put_char(line, '\n');
    // Nothing useful can be done if stderr is gone.
    [[maybe_unused]] ssize_t written = write(STDERR_FILENO, line->text, line->length);
}

void ra_log(const char *msg, size_t value) {
    ra_line line = {};
    put_text(&line, "runalloc: ");
    put_text(&line, msg);
    put_char(&line, ' ');
    put_number(&line, value, 16);
    write_line(&line);
}

void ra_assert_fail(const char *file, size_t line_number, const char *cond) {
    ra_line line = {};
    put_text(&line, "runalloc: ");
    put_text(&line, file);
    put_char(&line, ':');
    put_number(&line, line_number, 10);
    put_text(&line, ": assertion failed: ");
    put_text(&line, cond);
    write_line(&line);
    abort();
}

// Aborts with the rule and both addresses if ok is false.
static void require(bool ok, const char *rule, const ra_chunk *chunk, const ra_block *block) {
    if (ok) {
        return;
    }
    ra_line line = {};
    put_text(&line, "runalloc: corrupt heap: ");
    put_text(&line, rule);
    put_text(&line, " (chunk ");
    put_address(&line, chunk);
    put_text(&line, ", block ");
    put_address(&line, block);
    put_char(&line, ')');
    write_line(&line);
    abort();
}

// Checks what block's header says about prev, the block before it. prev is
// nullptr for the first block in the chunk.
static void check_prev(const ra_chunk *chunk, const ra_block *block, const ra_block *prev) {
    bool prev_in_use = prev == nullptr || ra_block_in_use(prev);
    require(ra_block_prev_in_use(block) == prev_in_use,
            "PREV_IN_USE disagrees with the previous block", chunk, block);
    if (!prev_in_use) {
        require(block->header.prev_size == ra_block_size(prev),
                "prev_size disagrees with the previous block", chunk, block);
    }
}

// Post: the chunk whose block area contains block, or nullptr if there is none or
//       block is misaligned. Only the address is examined, block is not accessed.
static const ra_chunk *chunk_of(const ra_block *block) {
    uintptr_t address = (uintptr_t)block;
    if (address % RA_ALIGN != 0) {
        return nullptr;
    }
    for (ra_chunk *chunk = ra_arena_chunks(); chunk != nullptr; chunk = chunk->next) {
        if (address >= (uintptr_t)ra_chunk_first(chunk) &&
            address < (uintptr_t)ra_chunk_sentinel(chunk)) {
            return chunk;
        }
    }
    return nullptr;
}

// Pre:  block is free and its size is at least RA_MIN_BLOCK.
// Post: true if a bin leads to block: from its predecessor, or from the head of the bin
//       for its size.
static bool is_listed(const ra_block *block) {
    if (block->bk == nullptr) {
        return ra_freelist_first(ra_bin_index(ra_block_size(block))) == block;
    }
    return chunk_of(block->bk) != nullptr && block->bk->fd == block;
}

// Post: the number of free blocks in chunk.
static size_t check_chunk(ra_chunk *chunk) {
    ra_block *sentinel = ra_chunk_sentinel(chunk);
    ra_block *prev = nullptr;
    ra_block *block = ra_chunk_first(chunk);
    size_t free_blocks = 0;

    // Every step advances by at least RA_MIN_BLOCK and never past the sentinel, so
    // the loop ends exactly on it, and then the sizes add up to the usable size.
    while (block != sentinel) {
        size_t size = ra_block_size(block);
        size_t left = (size_t)((unsigned char *)sentinel - (unsigned char *)block);
        size_t flags = block->header.size_flags & RA_FLAG_MASK;

        require(size >= RA_MIN_BLOCK, "block smaller than RA_MIN_BLOCK", chunk, block);
        require(size <= left, "block runs past the sentinel", chunk, block);
        require((flags & ~(RA_IN_USE | RA_PREV_IN_USE)) == 0, "unexpected flag bits", chunk, block);
        check_prev(chunk, block, prev);

        if (!ra_block_in_use(block)) {
            // check_prev has just confirmed this flag.
            require(ra_block_prev_in_use(block), "two adjacent free blocks", chunk, block);
            require(is_listed(block), "free block is not in its bin", chunk, block);
            free_blocks++;
        }

        prev = block;
        block = ra_block_next(block);
    }

    require(ra_block_size(sentinel) == 0, "sentinel size is not 0", chunk, sentinel);
    require(ra_block_in_use(sentinel), "sentinel is not marked in use", chunk, sentinel);
    check_prev(chunk, sentinel, prev);
    return free_blocks;
}

// Pre:  every chunk has passed check_chunk; free_blocks is the sum of the results.
static void check_bins(size_t free_blocks) {
    size_t listed = 0;

    for (size_t bin = 0; bin < RA_NBINS; bin++) {
        const ra_block *prev = nullptr;

        // Each node has one bk and must match the node we came from, so no node can be
        // reached twice and the loop ends even if the links are corrupt.
        for (const ra_block *block = ra_freelist_first(bin); block != nullptr; block = block->fd) {
            const ra_chunk *chunk = chunk_of(block);
            require(chunk != nullptr, "bin leads outside the heap", chunk, block);
            require(!ra_block_in_use(block), "block in a bin is in use", chunk, block);
            require(block->bk == prev, "bk disagrees with the previous block in the bin", chunk,
                    block);
            require(ra_bin_index(ra_block_size(block)) == bin, "block is in the wrong bin", chunk,
                    block);
            prev = block;
            listed++;
        }
    }
    require(listed == free_blocks, "number of blocks in bins disagrees with the free block count",
            nullptr, nullptr);
}

// A large block belongs to no chunk, so the reports name chunk 0x0.
static void check_large_blocks(void) {
    const ra_large *prev = nullptr;

    // The check of prev ends the loop on corrupt links, as in check_bins.
    for (ra_large *large = ra_large_first(); large != nullptr; large = large->next) {
        const ra_block *block = ra_large_block(large);
        size_t offset = block->header.prev_size;
        size_t flags = block->header.size_flags & RA_FLAG_MASK;

        require(large->prev == prev, "prev disagrees with the previous large block", nullptr,
                block);
        require(flags == (RA_IN_USE | RA_MMAPPED), "wrong flags on a large block", nullptr, block);
        require(((uintptr_t)block - offset) % RA_PAGE_SIZE == 0,
                "mapping of a large block does not start on a page", nullptr, block);
        require((offset + ra_block_size(block)) % RA_PAGE_SIZE == 0,
                "mapping of a large block is not whole pages", nullptr, block);
        prev = large;
    }
}

void ra_debug_check_heap(void) {
    size_t free_blocks = 0;
    for (ra_chunk *chunk = ra_arena_chunks(); chunk != nullptr; chunk = chunk->next) {
        free_blocks += check_chunk(chunk);
    }
    check_bins(free_blocks);
    check_large_blocks();
}
