#include "check.h"
#include "runalloc.h"

#include <stdint.h>

constexpr size_t ALIGNMENT = 16;

static void check_aligned(size_t size) {
    void *p = ra_malloc(size);
    CHECK(p != nullptr);
    CHECK((uintptr_t)p % ALIGNMENT == 0);
    ra_free(p);
}

int main(void) {
    for (size_t size = 0; size <= 256; size++) {
        check_aligned(size);
    }
    for (size_t size = 512; size <= 32768; size *= 2) {
        check_aligned(size - 1);
        check_aligned(size);
        check_aligned(size + 1);
    }
    return EXIT_SUCCESS;
}
