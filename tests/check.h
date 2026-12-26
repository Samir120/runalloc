#ifndef RA_CHECK_H
#define RA_CHECK_H

#include <stdio.h>
#include <stdlib.h>

// Ends the test with a failing exit code if cond is false.
#define CHECK(cond) ((cond) ? (void)0 : check_fail(__FILE__, __LINE__, #cond))

[[noreturn]] static inline void check_fail(const char *file, int line, const char *cond) {
    fprintf(stderr, "%s:%d: CHECK failed: %s\n", file, line, cond);
    exit(EXIT_FAILURE);
}

#endif
