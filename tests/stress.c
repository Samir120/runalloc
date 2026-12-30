#include "arena.h"
#include "check.h"
#include "runalloc.h"

#include <errno.h>
#include <inttypes.h>
#include <stdint.h>
#include <string.h>

constexpr size_t SLOTS = 4096;
constexpr size_t CHECK_INTERVAL = 1000;
constexpr size_t MAX_SIZE = 512 * 1024;

typedef struct slot slot;
struct slot {
    unsigned char *ptr; // nullptr if the slot is empty
    size_t size;
};

static slot slots[SLOTS];
static unsigned char counting[MAX_SIZE + 256]; // counting[i] == i % 256
static const unsigned char zeros[MAX_SIZE];
static uint64_t rng_state;

// xorshift64*: rng_state must never be 0, and never becomes 0 on its own.
static uint64_t rng_next(void) {
    rng_state ^= rng_state >> 12;
    rng_state ^= rng_state << 25;
    rng_state ^= rng_state >> 27;
    return rng_state * 0x2545F4914F6CDD1D;
}

// Post: a number in [0, limit). The high bits of xorshift64* are the good ones.
static size_t rng_below(size_t limit) {
    return (rng_next() >> 32) % limit;
}

// 80 % up to 256 bytes, 15 % up to 8 KiB, 5 % up to 512 KiB.
static size_t random_size(void) {
    size_t percent = rng_below(100);
    if (percent < 80) {
        return rng_below(256 + 1);
    }
    return percent < 95 ? rng_below(8 * 1024 + 1) : rng_below(MAX_SIZE + 1);
}

// Post: MAX_SIZE bytes, the contents of slot index. Every slot starts at its own
//       point in the count, so a neighbour's data and shifted data are both noticed.
static const unsigned char *pattern(size_t index) {
    return &counting[index * 31 % 256];
}

// 1 in 32 goes through ra_aligned_alloc, 1 in 16 through ra_calloc.
static void slot_alloc(size_t index) {
    slot *s = &slots[index];
    s->size = random_size();
    size_t choice = rng_below(32);
    size_t alignment = 16;
    if (choice == 0) {
        alignment = (size_t)32 << rng_below(8); // 32 to 4096
        s->ptr = ra_aligned_alloc(alignment, s->size);
    } else if (choice <= 2) {
        s->ptr = ra_calloc(1, s->size);
        CHECK(s->ptr != nullptr);
        CHECK(memcmp(s->ptr, zeros, s->size) == 0);
    } else {
        s->ptr = ra_malloc(s->size);
    }
    CHECK(s->ptr != nullptr);
    CHECK((uintptr_t)s->ptr % alignment == 0);
    memcpy(s->ptr, pattern(index), s->size);
}

static void slot_realloc(size_t index) {
    slot *s = &slots[index];
    CHECK(memcmp(s->ptr, pattern(index), s->size) == 0);
    size_t size = random_size();
    size_t kept = size < s->size ? size : s->size;
    s->ptr = ra_realloc(s->ptr, size);
    s->size = size;
    if (size == 0) {
        CHECK(s->ptr == nullptr);
        return;
    }
    CHECK(s->ptr != nullptr);
    CHECK((uintptr_t)s->ptr % 16 == 0);
    CHECK(memcmp(s->ptr, pattern(index), kept) == 0);
    memcpy(s->ptr, pattern(index), size);
}

static void slot_free(size_t index) {
    slot *s = &slots[index];
    CHECK(memcmp(s->ptr, pattern(index), s->size) == 0);
    ra_free(s->ptr);
    *s = (slot){};
}

// Post: the decimal number in text; ends the program if it is not one.
static uint64_t parse_number(const char *text) {
    char *end;
    errno = 0;
    uint64_t value = strtoull(text, &end, 10);
    CHECK(errno == 0 && end != text && *end == '\0');
    return value;
}

// Usage: stress SEED OPS
int main(int argc, char *argv[]) {
    CHECK(argc == 3);
    rng_state = parse_number(argv[1]);
    CHECK(rng_state != 0);
    uint64_t ops = parse_number(argv[2]);

    for (size_t i = 0; i < sizeof counting; i++) {
        counting[i] = i & 0xff;
    }

    uint64_t allocs = 0;
    uint64_t reallocs = 0;
    for (uint64_t op = 1; op <= ops; op++) {
        size_t index = rng_below(SLOTS);
        if (slots[index].ptr == nullptr) {
            slot_alloc(index);
            allocs++;
        } else if (rng_below(100) < 70) {
            slot_free(index);
        } else {
            slot_realloc(index);
            reallocs++;
        }
        if (op % CHECK_INTERVAL == 0) {
            ra_check_heap();
        }
    }

    for (size_t index = 0; index < SLOTS; index++) {
        if (slots[index].ptr != nullptr) {
            slot_free(index);
        }
    }
    ra_check_heap();

    size_t chunks = 0;
    for (const ra_chunk *chunk = ra_arena_chunks(); chunk != nullptr; chunk = chunk->next) {
        chunks++;
    }
    printf("stress: %" PRIu64 " allocations, %" PRIu64 " reallocations, %zu chunks\n", allocs,
           reallocs, chunks);
    return EXIT_SUCCESS;
}
