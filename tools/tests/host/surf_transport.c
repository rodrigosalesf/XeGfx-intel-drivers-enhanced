// SPDX-License-Identifier: BSD-2-Clause
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

enum { KERN_SUCCESS = 0 };
static uint32_t g_xe_mark_conn;
static pthread_once_t g_xe_mark_once = PTHREAD_ONCE_INIT;
static void nvmtl_xe_mark_open(void) { g_xe_mark_conn = 7; }
static int g_dev = 1;
static uint32_t nvmtl_vk_vendor(void) { return 0x8086; }
static uint32_t (*pnvk_surface_dirty)(int, uint32_t, uint32_t);
static unsigned calls[9], corrupt;
static int capable;
static int IOConnectCallScalarMethod(uint32_t conn, uint32_t sel, const uint64_t *in, uint32_t n,
                                     uint64_t *out, uint32_t *m) {
    assert(conn == 7 && n == 2 && *m == 1 && (sel == 1 || sel == 8) && in[1] <= 1);
    ++calls[sel];
    if (sel == 8 && !capable) return -1;
    if (corrupt == 1) *m = 0;
    if (corrupt == 2) return -2;
    *out = corrupt == 3 ? UINT64_C(1) << 32 : (in[0] == 2 && in[1]);
    return KERN_SUCCESS;
}
#include "transport.inc"
int main(int argc, char **argv) {
    assert(argc == 2);
    capable = atoi(argv[1]);
    assert(!nvmtl_vk_surface_gpu_mark(0, 0));
    assert(!nvmtl_vk_surface_gpu_mark(1, 1));
    assert(nvmtl_vk_surface_gpu_mark(2, 1));
    assert(!nvmtl_vk_surface_gpu_mark(1, 0));
    for (corrupt = 1; corrupt <= 3; ++corrupt) assert(nvmtl_vk_surface_gpu_mark(1, 1));
    assert(calls[8] == (capable ? 8 : 1) && calls[1] == (capable ? 0 : 7));
    printf("PASS selector %d with refusal, malformed replies and no protocol switch\n", capable ? 8 : 1);
}
