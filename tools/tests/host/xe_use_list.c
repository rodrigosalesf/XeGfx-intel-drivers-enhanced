// SPDX-License-Identifier: BSD-2-Clause
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
typedef int BOOL;
typedef struct { void *bmem[192]; } nvk_cmdbuf;
enum { NO, YES };
static unsigned calls, fail;
static void *controlled(void *old, size_t n) {
    return ++calls == fail ? NULL : realloc(old, n);
}
#define realloc controlled
#include "list.inc"
#undef realloc

int main(void) {
    unsigned bad = 0;
    for (unsigned when = 0; when <= 8; ++when) {
        nvmtl_use_t list = {0};
        calls = 0;
        fail = when;
        unsigned i;
        for (i = 0; i < 2400; ++i) {
            nvmtl_use_add(&list, (void *)(uintptr_t)(i + 1), (BOOL)(i % 2));
            if (!list.cap) break;
            // Coverage arguments plus all 192 optional binding checks.
            if (list.n != i + 1 || list.cap - list.n < 193) {
                fprintf(stderr, "insufficient reserved tail at %u\n", i + 1);
                ++bad;
                break;
            }
        }
        if (when) {
            if (list.cap || i == 2400) ++bad;
            else {
                unsigned before = calls;
                nvmtl_use_add(&list, (void *)(uintptr_t)42, NO);
                if (list.cap || before != calls) ++bad;
            }
        } else {
            for (unsigned k = 0; k < list.n; ++k)
                if ((uintptr_t)list.m[k] != k + 1 || list.how[k] != k % 2) ++bad;
        }
        free(list.m);
        free(list.how);
    }
    printf("ANV list growth with eight allocation failures: %u contract failures\n", bad);
    return !!bad;
}
