#include "check.h"
#include "runalloc.h"

#include <errno.h>
#include <inttypes.h>
#include <stdint.h>

constexpr size_t SLOTS = 4096;
constexpr size_t CHECK_INTERVAL = 1000;

typedef struct slot slot;
struct slot {
    unsigned char *ptr; // nullptr if the slot is empty
    size_t size;
};

static slot slots[SLOTS];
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

// 80 % up to 256 bytes, 20 % up to 1 KiB: the live set fits in one chunk.
static size_t random_size(void) {
    return rng_below(100) < 80 ? rng_below(257) : rng_below(1025);
}

// The byte at offset i of slot index. Depends on both, so a neighbour's data and
// shifted data are both noticed.
static unsigned char pattern(size_t index, size_t i) {
    return (index * 31 + i) & 0xff;
}

static bool slot_alloc(size_t index) {
    slot *s = &slots[index];
    size_t size = random_size();
    errno = 0;
    s->ptr = ra_malloc(size);
    if (s->ptr == nullptr) {
        CHECK(errno == ENOMEM);
        return false;
    }
    CHECK((uintptr_t)s->ptr % 16 == 0);
    s->size = size;
    for (size_t i = 0; i < size; i++) {
        s->ptr[i] = pattern(index, i);
    }
    return true;
}

static void slot_free(size_t index) {
    slot *s = &slots[index];
    for (size_t i = 0; i < s->size; i++) {
        CHECK(s->ptr[i] == pattern(index, i));
    }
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

    uint64_t served = 0;
    uint64_t refused = 0;
    for (uint64_t op = 1; op <= ops; op++) {
        size_t index = rng_below(SLOTS);
        if (slots[index].ptr != nullptr) {
            slot_free(index);
        } else if (slot_alloc(index)) {
            served++;
        } else {
            refused++;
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
    printf("stress: %" PRIu64 " allocations served, %" PRIu64 " refused\n", served, refused);
    return EXIT_SUCCESS;
}
