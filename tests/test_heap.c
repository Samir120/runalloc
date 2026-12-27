#include "block.h"
#include "check.h"
#include "debug.h"
#include "runalloc.h"

#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

// Runs first, on the untouched chunk, so all of these are carved from one block.
static void test_split_and_reuse(void) {
    unsigned char *a = ra_malloc(1008); // 1024-byte block
    unsigned char *guard = ra_malloc(16);
    CHECK(a != nullptr);
    CHECK(guard == a + 1024);
    ra_check_heap();

    ra_free(a);
    ra_check_heap();

    // First fit takes the freed block again and splits it.
    unsigned char *b = ra_malloc(100); // 128-byte block
    CHECK(b == a);
    ra_check_heap();

    // 1024 - 128 = 896 bytes are left. An 880-byte block leaves 16, too few for a
    // block of their own, so the allocation keeps them.
    unsigned char *c = ra_malloc(864);
    CHECK(c == a + 128);
    CHECK(ra_block_size(ra_block_from_payload(c)) == 896);
    ra_check_heap();

    ra_free(b);
    ra_free(c);
    ra_free(guard);
    ra_check_heap();
}

// Writing every requested byte must not touch a neighbour's header.
static void test_payload_bounds(void) {
    for (size_t size = 1; size <= 256; size++) {
        unsigned char *p = ra_malloc(size);
        CHECK(p != nullptr);
        for (size_t i = 0; i < size; i++) {
            p[i] = 0xff;
        }
        ra_check_heap();
        ra_free(p);
        ra_check_heap();
    }
}

static void break_size(ra_block *block) {
    block->header.size_flags += RA_ALIGN;
}

static void break_size_to_zero(ra_block *block) {
    ra_set_header(block, 0, RA_IN_USE | RA_PREV_IN_USE);
}

static void break_in_use(ra_block *block) {
    block->header.size_flags &= ~RA_IN_USE;
}

static void break_flags(ra_block *block) {
    block->header.size_flags |= RA_MMAPPED;
}

static void break_footer(ra_block *block) {
    ra_free(ra_block_payload(block));
    ra_block_next(block)->header.prev_size += RA_ALIGN;
}

static void double_free(ra_block *block) {
    ra_free(ra_block_payload(block));
    ra_free(ra_block_payload(block));
}

// Applies damage to a live block in a child process and expects the child to die
// from abort(). The parent's heap is unaffected.
static void check_aborts(void (*damage)(ra_block *)) {
    void *p = ra_malloc(100);
    void *guard = ra_malloc(16);
    CHECK(p != nullptr);
    CHECK(guard != nullptr);

    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        prctl(PR_SET_DUMPABLE, 0); // no core dump for an expected abort
        close(STDERR_FILENO);
        damage(ra_block_from_payload(p));
        ra_check_heap();
        _exit(EXIT_SUCCESS);
    }

    int status;
    CHECK(waitpid(pid, &status, 0) == pid);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
    ra_free(p);
    ra_free(guard);
}

int main(void) {
    test_split_and_reuse();
    test_payload_bounds();

    ra_log("test_heap: ra_log prints", 0xabc);
    check_aborts(break_size);
    check_aborts(break_size_to_zero);
    check_aborts(break_in_use);
    check_aborts(break_flags);
    check_aborts(break_footer);
    check_aborts(double_free);

    ra_check_heap();
    return EXIT_SUCCESS;
}
