#include "block.h"
#include "check.h"
#include "debug.h"
#include "large.h"
#include "runalloc.h"

#include <signal.h>
#include <stdint.h>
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

static void break_size_past_end(ra_block *block) {
    block->header.size_flags += RA_CHUNK_SIZE;
}

static void break_in_use(ra_block *block) {
    block->header.size_flags &= ~RA_IN_USE;
}

static void break_prev_in_use(ra_block *block) {
    ra_block_next(block)->header.size_flags &= ~RA_PREV_IN_USE;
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

// The second block merges into the first, so its header no longer starts a block.
static void double_free_merged(ra_block *block) {
    ra_block *guard = ra_block_next(block);
    ra_free(ra_block_payload(block));
    ra_free(ra_block_payload(guard));
    ra_free(ra_block_payload(guard));
}

// Cuts a free block in two and gets everything right except that the halves are
// neighbours.
static void break_coalescing(ra_block *block) {
    ra_free(ra_block_payload(block));
    size_t size = ra_block_size(block);
    size_t half = RA_MIN_BLOCK;
    ra_block *next = ra_block_next(block);

    ra_set_header(block, half, RA_PREV_IN_USE);
    ra_block *tail = ra_block_next(block);
    ra_set_header(tail, size - half, 0);
    tail->header.prev_size = half;
    next->header.prev_size = size - half;

    tail->bk = block;
    tail->fd = block->fd;
    tail->fd->bk = tail;
    block->fd = tail;
}

// Every block after the first one drops off the list.
static void break_fd(ra_block *block) {
    ra_free(ra_block_payload(block));
    block->fd = nullptr;
}

static void break_bk(ra_block *block) {
    ra_free(ra_block_payload(block));
    block->bk = (ra_block *)(uintptr_t)8;
}

// The list goes on after its last block.
static void break_list_end(ra_block *block) {
    ra_free(ra_block_payload(block));
    block->fd->fd = (ra_block *)(uintptr_t)8;
}

// Links a node that lies inside a free block, as if a merge had forgotten to remove
// it. All links are consistent, so only the length of the list gives it away.
static void break_list_length(ra_block *block) {
    ra_free(ra_block_payload(block));
    ra_block *stale = block + 1;
    ra_set_header(stale, RA_MIN_BLOCK, RA_PREV_IN_USE);
    stale->bk = block;
    stale->fd = block->fd;
    stale->fd->bk = stale;
    block->fd = stale;
}

// The headers agree that the block is in use, but it is still on the list.
static void break_membership(ra_block *block) {
    ra_free(ra_block_payload(block));
    block->header.size_flags |= RA_IN_USE;
    ra_block_next(block)->header.size_flags |= RA_PREV_IN_USE;
}

static void break_large_flags(ra_block *block) {
    block->header.size_flags &= ~RA_IN_USE;
}

// The end of the mapping stays where it is, only its start is wrong.
static void break_large_offset(ra_block *block) {
    block->header.prev_size += RA_ALIGN;
    block->header.size_flags -= RA_ALIGN;
}

static void break_large_size(ra_block *block) {
    block->header.size_flags += RA_ALIGN;
}

static void break_large_prev([[maybe_unused]] ra_block *block) {
    ra_large_first()->next->prev = nullptr;
}

// Applies damage to block in a child process and expects the child to die from
// abort(). The parent's heap is unaffected.
static void check_aborts_on(ra_block *block, void (*damage)(ra_block *)) {
    pid_t pid = fork();
    CHECK(pid >= 0);
    if (pid == 0) {
        prctl(PR_SET_DUMPABLE, 0); // no core dump for an expected abort
        close(STDERR_FILENO);
        damage(block);
        ra_check_heap();
        _exit(EXIT_SUCCESS);
    }

    int status;
    CHECK(waitpid(pid, &status, 0) == pid);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}

// Damages a block in a chunk. Once damage frees the block, the list is that block
// followed by the rest of the chunk.
static void check_aborts(void (*damage)(ra_block *)) {
    void *p = ra_malloc(100);
    void *guard = ra_malloc(16);
    CHECK(p != nullptr);
    CHECK(guard != nullptr);
    check_aborts_on(ra_block_from_payload(p), damage);
    ra_free(p);
    ra_free(guard);
}

// Damages one of two large blocks. The heap is in order until then, although the
// second one starts further into its mapping than usual.
static void check_large_aborts(void (*damage)(ra_block *)) {
    ra_block *block = ra_large_alloc(RA_LARGE_THRESHOLD, RA_ALIGN);
    ra_block *aligned = ra_large_alloc(RA_LARGE_THRESHOLD, 1024);
    CHECK(block != nullptr);
    CHECK(aligned != nullptr);
    ra_check_heap();
    check_aborts_on(block, damage);
    ra_large_free(block);
    ra_large_free(aligned);
}

int main(void) {
    test_split_and_reuse();
    test_payload_bounds();

    ra_log("test_heap: ra_log prints", 0xabc);
    check_aborts(break_size);
    check_aborts(break_size_to_zero);
    check_aborts(break_size_past_end);
    check_aborts(break_in_use);
    check_aborts(break_prev_in_use);
    check_aborts(break_flags);
    check_aborts(break_footer);
    check_aborts(double_free);
    check_aborts(double_free_merged);
    check_aborts(break_coalescing);
    check_aborts(break_fd);
    check_aborts(break_bk);
    check_aborts(break_list_end);
    check_aborts(break_list_length);
    check_aborts(break_membership);

    check_large_aborts(break_large_flags);
    check_large_aborts(break_large_offset);
    check_large_aborts(break_large_size);
    check_large_aborts(break_large_prev);

    ra_check_heap();
    return EXIT_SUCCESS;
}
