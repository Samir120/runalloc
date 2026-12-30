#ifndef RA_DEBUG_H
#define RA_DEBUG_H

#include <stddef.h>

// Aborts with one line on stderr if cond is false. Active in every build.
#define RA_ASSERT(cond) ((cond) ? (void)0 : ra_assert_fail(__FILE__, __LINE__, #cond))

// Writes "runalloc: <msg> 0x<value>" and a newline to stderr. Never allocates.
void ra_log(const char *msg, size_t value);

// Reports a failed RA_ASSERT; call it through the macro only.
[[noreturn]] void ra_assert_fail(const char *file, size_t line, const char *cond);

// Walks every chunk from its first block to the sentinel, then every large block.
// Post: returns only if every invariant in DESIGN.md holds; otherwise writes one
//       line to stderr and aborts.
// Lock: held.
void ra_debug_check_heap(void);

#endif
