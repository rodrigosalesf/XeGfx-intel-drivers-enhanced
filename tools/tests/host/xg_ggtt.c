// SPDX-License-Identifier: MIT
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint64_t u64;
enum { I915_GTT_PAGE_SIZE = 4096, PAGES = 4096 };
#define __iomem
#define READ_ONCE(x) (x)
struct drm_mm_node { u64 start, size; struct drm_mm_node *next; };
struct i915_ggtt {
    u64 *gsm;
    struct { int mutex; struct drm_mm_node *mm; u64 total; } vm;
};
#define drm_mm_for_each_node(n, h) for ((n) = *(h); n; (n) = (n)->next)
#define mutex_lock(p) do { assert(!*(p)); *(p) = 1; } while (0)
#define mutex_unlock(p) do { assert(*(p)); *(p) = 0; } while (0)
#define GFP_KERNEL 0
static unsigned calls, fail_at, drift;
static u64 mmio[PAGES], saved[PAGES], reads[PAGES], writes[PAGES];
static struct i915_ggtt g = {mmio, {0, NULL, sizeof(mmio) / sizeof(u64) * I915_GTT_PAGE_SIZE}};
static int xg_ggtt_full;
static struct { u64 checked, rewritten; } xg_pm_st;
static void *kvmalloc_array(u64 n, size_t sz, int flags) {
    assert(!flags && !g.vm.mutex && n <= PAGES);
    if (++calls == fail_at) return NULL;
    if (calls == 2 && drift == 1) g.vm.mm->size += I915_GTT_PAGE_SIZE;
    if (calls == 2 && drift == 2) g.vm.mm->size -= I915_GTT_PAGE_SIZE;
    return calloc(n, sz);
}
#define kvfree free
static u64 readq(const u64 *addr) {
    assert(g.vm.mutex && addr >= mmio && addr < mmio + PAGES);
    ++reads[addr - mmio];
    return *addr;
}
static void writeq(u64 val, u64 *addr) {
    assert(g.vm.mutex && addr >= mmio && addr < mmio + PAGES);
    ++writes[addr - mmio];
    *addr = val;
}
#include "ggtt.inc"
static void empty(void) {
    assert(!g.vm.mutex && !xg_pte_range && !xg_pte && !xg_pte_ranges && !xg_pte_pages);
}
static void clear_counts(void) {
    memset(reads, 0, sizeof(reads));
    memset(writes, 0, sizeof(writes));
}
static void require(bool v, const char *why) {
    if (!v) { fprintf(stderr, "FAIL %s\n", why); exit(1); }
}
int main(void) {
    const unsigned page = I915_GTT_PAGE_SIZE;
    struct drm_mm_node end = {(PAGES - 1) * page, page, NULL};
    struct drm_mm_node b = {64 * page, 101 * page, &end};
    struct drm_mm_node a = {0, 32 * page, &b};
    for (u64 i = 0; i < PAGES; ++i)
        mmio[i] = saved[i] = (i << 37) | (i << 12) | 3;
    assert(!xg_ggtt_save(&g));
    empty();
    g.vm.mm = &a;
    for (fail_at = 1; fail_at <= 2; ++fail_at) {
        calls = 0;
        assert(xg_ggtt_save(&g) == -ENOMEM);
        empty();
    }
    calls = fail_at = 0;
    drift = 1;
    assert(xg_ggtt_save(&g) == -EAGAIN);
    empty();
    a.size = 32 * page;
    calls = 0; drift = 2;
    assert(xg_ggtt_save(&g) == -EAGAIN);
    empty();
    drift = 0;
    a.size = 32 * page;
    assert(!xg_ggtt_save(&g) && xg_pte_ranges == 3 && xg_pte_pages == 134);
    clear_counts();
    xg_ggtt_full = 0;
    assert(!xg_ggtt_restore(&g) && !reads[1] && !writes[0]);
    mmio[64] = 0;
    assert(xg_ggtt_restore(&g) == 1 && !memcmp(mmio, saved, sizeof(mmio)));
    puts("PASS existing sampled mode, empty, allocation refusal and snapshot growth and shrinkage");
    clear_counts();
    xg_ggtt_full = 1;
    mmio[1] = mmio[14] = mmio[67] = mmio[163] = mmio[PAGES - 1] = 0;
    mmio[32] = mmio[63] = mmio[165] = 0; /* unrelated, never touch */
    require(xg_ggtt_restore(&g) == 3, "wake skipped a partial loss between GGTT probes");
    for (unsigned i = 0; i < PAGES; ++i) {
        bool used = i < 32 || (i >= 64 && i < 165) || i == PAGES - 1;
        bool lost = i == 1 || i == 14 || i == 67 || i == 163 || i == PAGES - 1;
        assert(!!reads[i] == used && writes[i] == lost);
        if (used) assert(mmio[i] == saved[i]);
    }
    assert(!mmio[32] && !mmio[63] && !mmio[165]);
    assert(xg_pm_st.checked == 134 && xg_pm_st.rewritten == 5);
    clear_counts();
    assert(!xg_ggtt_restore(&g) && !xg_pm_st.rewritten);
    for (unsigned i = 0; i < PAGES; ++i) assert(!writes[i]);
    puts("PASS 5 partial losses in 3 ranges, 134 checked, holes and unchanged PTEs preserved");
    xg_ggtt_forget();
    empty();
    a.size = page - 1;
    assert(xg_ggtt_save(&g) == -EINVAL);
    empty();
    a.size = 2 * page;
    a.start = UINT64_MAX - page + 1;
    assert(xg_ggtt_save(&g) == -EINVAL);
    empty();
    a.start = (PAGES - 1) * page;
    assert(xg_ggtt_save(&g) == -EINVAL);
    empty();
    puts("PASS misalignment, wraparound and aperture boundary checks");
    return 0;
}
