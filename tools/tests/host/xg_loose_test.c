/* Loose chunks (shim/include/xg_loose.h) with the table of runs, the lookups and the store of ready pages of shim/src/fbsd/xg_vm.c, all the
 * code itself (real.c is cut by tools/tests/test_xg_loose.sh). The memory is a list of free pages in a random order, as macOS has it. */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include "xg_pgstat.h"
typedef unsigned int u_int; typedef unsigned long u_long; typedef uint64_t vm_paddr_t; typedef uint64_t vm_offset_t; typedef uint64_t vm_size_t; typedef int vm_memattr_t;
#include <sys/cdefs.h>
#undef PAGE_SIZE
#undef PAGE_MASK
#define PAGE_SIZE 4096ul
#define PAGE_MASK 4095ul
#define trunc_page(x) ((x) & ~PAGE_MASK)
#define ptoa(x) ((uint64_t)(x) << 12)
#define atop(x) ((uint64_t)(x) >> 12)
#undef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
enum { XG_RUN_PAGES = 1, XG_RUN_KMEM, XG_RUN_FICT, XG_RUN_USER, XG_RUN_PART, XG_KM_KVA = 3, XG_KM_PAGES = 4, XG_KM_PMAP = 5, PG_ZERO = 2, VM_MEMATTR_DEFAULT = 6, M_NOWAIT = 1, M_WAITOK = 2, M_ZERO = 4, XG_VM_CACHE_DEFAULT = 0 };
#define panic(...) do { fprintf(stderr, "PANIC " __VA_ARGS__); fputc('\n', stderr); _exit(3); } while (0)
#define atomic_fetchadd_int(p, v) __atomic_fetch_add(p, (u_int)(v), __ATOMIC_ACQ_REL)
#define atomic_fetchadd_long(p, v) __atomic_fetch_add(p, (u_long)(v), __ATOMIC_ACQ_REL)
#define atomic_add_long(p, v) ((void)atomic_fetchadd_long(p, v))
#define atomic_subtract_long(p, v) ((void)__atomic_fetch_sub(p, (u_long)(v), __ATOMIC_ACQ_REL))
#define atomic_load_int(p) __atomic_load_n(p, __ATOMIC_RELAXED)
#define atomic_load_long(p) __atomic_load_n(p, __ATOMIC_RELAXED)
#define atomic_load_acq_int(p) __atomic_load_n(p, __ATOMIC_ACQUIRE)
#define atomic_store_rel_int(p, v) __atomic_store_n(p, v, __ATOMIC_RELEASE)
#define atomic_store_rel_long(p, v) __atomic_store_n(p, v, __ATOMIC_RELEASE)
#define cpu_spinwait() sched_yield()
static struct { int td_critnest; } td0;
#define curthread (&td0)
struct mtx { pthread_mutex_t m; };
#define mtx_lock(x) pthread_mutex_lock(&(x)->m)
#define mtx_unlock(x) pthread_mutex_unlock(&(x)->m)
static struct mtx xg_vm_mtx = { PTHREAD_MUTEX_INITIALIZER };
typedef struct vm_page { vm_paddr_t phys_addr; int flags; char rest[92]; } *vm_page_t;
struct task { int d; }; struct taskqueue { pthread_mutex_t m; pthread_cond_t c; int n; }; static struct taskqueue tq = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 };
static void taskqueue_enqueue(struct taskqueue *q, struct task *t) { (void)t; pthread_mutex_lock(&q->m); q->n = 1; pthread_cond_signal(&q->c); pthread_mutex_unlock(&q->m); }
typedef void callout_func_t(void *); struct callout { callout_func_t *f; };
#define SBT_1S (1ll << 32)
#define callout_reset_sbt(c, s, p, fn, arg, fl) ((c)->f = (fn))
struct xg_pgstat xg_pgstat[XG_PG_N]; unsigned long long xg_pgstat_now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
int xg_vm_chunk = 16, xg_vm_guard = 1, xg_vm_loose;
struct xg_vm_run; static bool xg_tr_put(struct xg_vm_run *r) { (void)r; return false; }	/* xg_vmtrace.h has its own test */

/* the memory. Every page has one owner at a time; near = how often the next free page is the neighbour of the last one */
enum { NP = 8192, NV = 4 * NP };
static pthread_mutex_t mm = PTHREAD_MUTEX_INITIALIZER; static uint8_t used[NP]; static long inuse, buffers, contig, live; static int near_ = 3, no_iokit, no_malloc = -1; static char *va; static const u_long *force;	/* force: the pages macOS gives, whoever has them */
/* sets of bits, to find the last one at or below a place quickly */
static void put1(uint64_t *b, u_long i) { b[i / 64] |= 1ull << i % 64; } static void del1(uint64_t *b, u_long i) { b[i / 64] &= ~(1ull << i % 64); }
static long low1(const uint64_t *b, long i) { if (i < 0) return -1; uint64_t v = b[i / 64] & (~0ull >> (63 - i % 64)); for (i /= 64;; v = b[i]) { if (v) return i * 64 + 63 - __builtin_clzll(v); if (--i < 0) return -1; } }
struct xmem { u_long n; char *kva; u_long page[512]; int map; }; typedef struct xmem *xg_vm_xmem_t;
static bool in_table(u_long page);
static uint8_t vused[NV];	/* the kernel's addresses, under mm; never two mappings side by side */
static char *space(u_long n) { static u_long at; for (u_long t = 0; t < 2 * NV; t++) { if (at + n + 1 > NV) at = 0; u_long i = 0; while (i <= n && !vused[at + i]) i++; if (i <= n) { at += i + 1; continue; } char *p = va + ptoa(at); memset(vused + at, 1, n); at += n + 1; return p; } panic("no addresses"); }
static void unspace(char *p, u_long n) { memset(vused + atop((uint64_t)(p - va)), 0, n); }
static bool took(u_long p) { if (p < 1 || p >= NP || used[p]) return false; used[p] = 1; inuse++; return true; }
static xg_vm_xmem_t get(u_long n, bool stretch) { static unsigned s = 5; xg_vm_xmem_t x = calloc(1, sizeof *x); x->n = n; pthread_mutex_lock(&mm); u_long at = 0;
	if (no_iokit || inuse + (long)n > NP / 2) { pthread_mutex_unlock(&mm); free(x); return NULL; }
	if (force) { for (u_long i = 0; i < n; i++) { x->page[i] = force[i]; used[force[i]] = 1; inuse++; } }
	else if (stretch) { for (at = n; at + n < NP; at += n) { u_long i = 0; while (i < n && !used[at + i]) i++; if (i == n) break; } for (u_long i = 0; i < n; i++) if (!took(x->page[i] = at + i)) panic("no stretch"); __atomic_fetch_add(&contig, 1, 0); }
	else for (u_long i = 0; i < n; i++) { if (i && (int)(rand_r(&s) % 10) < near_ && took(at + 1)) at++; else do at = rand_r(&s) % NP; while (!took(at)); x->page[i] = at; }
	buffers++; x->kva = space(n); pthread_mutex_unlock(&mm); memset(x->kva, 0xa5, ptoa(n)); return x; }
static xg_vm_xmem_t xg_vm_x_alloc_loose(unsigned int n, void **kva, unsigned long long *pa) { xg_vm_xmem_t x = get(n, false); if (!x) return NULL; for (u_long i = 0; i < n; i++) pa[i] = ptoa(x->page[i]); *kva = x->kva; return x; }
static long maps;
static xg_vm_xmem_t xg_vm_x_map_phys(uint64_t pa, uint64_t n, int c, void **kva) { (void)pa; (void)n; (void)c; xg_vm_xmem_t x = calloc(1, sizeof *x); x->map = 1; pthread_mutex_lock(&mm); *kva = x->kva = space(1); pthread_mutex_unlock(&mm); __atomic_fetch_add(&maps, 1, 0); return x; }
static void xg_vm_x_release(xg_vm_xmem_t x) { if (!x) return; if (x->map) { __atomic_fetch_sub(&maps, 1, 0); pthread_mutex_lock(&mm); unspace(x->kva, 1); pthread_mutex_unlock(&mm); free(x); return; }
	for (u_long i = 0; i < x->n; i++) if (!force && in_table(x->page[i])) panic("page %lu goes back to macOS and is still in the table", x->page[i]);
	pthread_mutex_lock(&mm); for (u_long i = 0; i < x->n; i++) { if (!used[x->page[i]]) panic("page given back twice"); used[x->page[i]] = 0; inuse--; } buffers--; unspace(x->kva, x->n); pthread_mutex_unlock(&mm); free(x); }
static unsigned long long xg_vm_x_kextract(const void *a) { (void)a; return 0; }
static void *xmalloc(size_t n) { if (__atomic_load_n(&no_malloc, 0) >= 0 && __atomic_fetch_sub(&no_malloc, 1, 0) == 0) return NULL; __atomic_fetch_add(&live, 1, 0); return calloc(1, n); }
static void xfree(void *p) { if (p) __atomic_fetch_sub(&live, 1, 0); free(p); }

/* the tables: arrays in place of the tries; an insert that finds no memory for its node when left runs out */
struct xg_vm_hold { int d; }; struct xg_vm_slab { int d; };
#define malloc(n, t, f) xmalloc(n)
#define free(p, t) xfree(p)
#include "run.h"
struct xg_vm_kmap { uint64_t kva; vm_size_t size; int kind; vm_paddr_t pa; xg_vm_xmem_t xm; struct xg_vm_run *run; vm_paddr_t *pas; void *subs; };
struct xg_vm_pmap { uint64_t pa; void *kva; xg_vm_xmem_t xm; struct xg_vm_kmap *km; struct xg_vm_pmap *next; };
static struct xg_vm_run *tab[NP], *xg_vm_runs; static struct xg_vm_kmap *kt[NV], *xg_vm_kmaps; static struct xg_vm_pmap *pt[NP], *xg_vm_pmaps; static int left = -1; static long nodes;
static bool room(void) { if (left == 0) return false; if (left > 0) left--; nodes++; return true; }
static uint64_t tb[NP / 64], kb[NV / 64]; static struct xg_vm_run *le(uint64_t pa) { long i = low1(tb, (long)MIN(atop(pa), NP - 1)); return i < 0 ? NULL : tab[i]; }
static bool in_table(u_long page) { mtx_lock(&xg_vm_mtx); struct xg_vm_run *r = le(ptoa(page)); bool b = r && page < atop(r->pa) + r->npages; mtx_unlock(&xg_vm_mtx); return b; }
static int rins(struct xg_vm_run *r) { if (!room()) return ENOMEM; if (tab[atop(r->pa)]) panic("two runs at one page"); tab[atop(r->pa)] = r; put1(tb, atop(r->pa)); return 0; }
static void rrem(uint64_t pa) { if (!tab[atop(pa)]) panic("page %llu taken out and was not in", (unsigned long long)atop(pa)); tab[atop(pa)] = NULL; del1(tb, atop(pa)); nodes--; }
#define XG_VM_RUN_PCTRIE_LOOKUP_LE(t, a) ((void)(t), le(a))
#define XG_VM_RUN_PCTRIE_INSERT(t, r) ((void)(t), rins(r))
#define XG_VM_RUN_PCTRIE_REMOVE(t, a) ((void)(t), rrem(a))
static struct xg_vm_pmap *pge(uint64_t pa) { for (u_long i = atop(pa); i < NP; i++) if (pt[i]) return pt[i]; return NULL; }
#define XG_VM_PMAP_PCTRIE_LOOKUP(t, a) ((void)(t), pt[atop(a)])
#define XG_VM_PMAP_PCTRIE_LOOKUP_GE(t, a) ((void)(t), pge(a))
#define XG_VM_PMAP_PCTRIE_INSERT(t, p) ((void)(t), pt[atop((p)->pa)] = (p), 0)
#define XG_VM_PMAP_PCTRIE_REMOVE(t, a) (pt[atop(a)] = NULL)
static u_long ki(uint64_t a) { return atop(a - (uint64_t)va); }
static int kins(struct xg_vm_kmap *k) { if (!room()) return ENOMEM; if (kt[ki(k->kva)]) panic("two mappings at one address"); kt[ki(k->kva)] = k; put1(kb, ki(k->kva)); return 0; }
#define XG_VM_KMAP_PCTRIE_INSERT(t, k) ((void)(t), kins(k))
#define XG_VM_KMAP_PCTRIE_REMOVE(t, a) (nodes--, del1(kb, ki(a)), kt[ki(a)] = NULL)
static struct xg_vm_kmap *xg_vm_kmap_find_locked(vm_offset_t a) { long i = low1(kb, (long)ki(a)); return i >= 0 && a < kt[i]->kva + kt[i]->size ? kt[i] : NULL; }
static int xg_vm_kmap_insert(struct xg_vm_kmap *k) { mtx_lock(&xg_vm_mtx); int e = kins(k); mtx_unlock(&xg_vm_mtx); return e; }
static struct xg_vm_kmap *xg_vm_kmap_take(vm_offset_t a, int kind) { mtx_lock(&xg_vm_mtx); struct xg_vm_kmap *k = kt[ki(a)]; if (k && k->kind == kind) { kt[ki(a)] = NULL; del1(kb, ki(a)); nodes--; } else k = NULL; mtx_unlock(&xg_vm_mtx); return k; }
static void xg_vm_page_init(vm_page_t m, uint64_t pa, int ma) { (void)ma; m->phys_addr = pa; }
static volatile u_long xg_vm_npages; static void xg_vm_init(void) {} static void xg_vm_hold_put(struct xg_vm_hold *h) { (void)h; }
static struct xg_vm_run *xg_vm_run_alloc(u_long n, vm_paddr_t lo, vm_paddr_t hi, u_long al, vm_paddr_t bd, int ma, int kind, void **k);
#include "real.c"
/* a contiguous chunk, as xg_vm_run_alloc makes it */
static struct xg_vm_run *xg_vm_run_alloc(u_long n, vm_paddr_t lo, vm_paddr_t hi, u_long al, vm_paddr_t bd, int ma, int kind, void **kv) { (void)lo; (void)hi; (void)al; (void)bd; (void)ma; (void)kv;
	xg_vm_xmem_t x = get(n, true); if (!x) return NULL; struct xg_vm_run *r = malloc(sizeof *r + n * sizeof(struct vm_page), 0, 0); struct xg_vm_kmap *k = malloc(sizeof *k, 0, 0); r->pa = ptoa(x->page[0]); r->npages = r->nlive = n; r->kind = kind; r->xm = x; r->kva = x->kva;
	for (u_long i = 0; i < n; i++) r->pages[i].phys_addr = r->pa + ptoa(i); k->kva = (uint64_t)r->kva; k->size = ptoa(n); k->kind = XG_KM_PAGES; k->pa = r->pa; k->run = r; if (xg_vm_run_insert(r) || xg_vm_kmap_insert(k)) panic("contiguous"); atomic_add_long(&xg_vm_npages, n); return r; }

static int bad, checks; static void is(const char *w, long long got, int ok) { __atomic_fetch_add(&checks, 1, 0); if (!ok) { bad++; printf("WRONG %s: %lld\n", w, got); } }
static void clean(const char *w) { long t = 0; for (int i = 0; i < NP; i++) t += tab[i] != NULL; for (int i = 0; i < NV; i++) t += kt[i] != NULL;
	is(w, t, t == 0 && inuse == 0 && buffers == 0 && live == 0 && nodes == 0 && xg_vm_npages == 0 && maps == 0); if (t || inuse || live || nodes) printf("  in the tables %ld, pages %ld, buffers %ld, memory %ld, nodes %ld, counted %lu\n", t, inuse, buffers, live, nodes, xg_vm_npages); }
/* every way to a page of the chunk m[0..n) gives that page and nothing else */
static void lookups(vm_page_t m, u_long n) { char *base = xg_vm_phys_to_kva(m[0].phys_addr); long wrong = 0;
	for (u_long i = 0; i < n; i++) { vm_paddr_t pa = m[i].phys_addr; struct xg_vm_run *e = xg_vm_run_find(pa); u_long k = i;
		wrong += PHYS_TO_VM_PAGE(pa) != &m[i]; wrong += PHYS_TO_VM_PAGE(pa + 4095) != &m[i]; wrong += (char *)xg_vm_phys_to_kva(pa + 40) != base + ptoa(i) + 40; wrong += pmap_kextract((vm_offset_t)base + ptoa(i) + 40) != pa + 40;
		if (!e) { wrong++; continue; } wrong += xg_vm_run_whole(e)->pages != m;
		for (vm_paddr_t a = pa; a < e->pa + ptoa(e->npages); a += PAGE_SIZE, k++) wrong += k >= n || m[k].phys_addr != a;	/* the rest of the stretch: next in memory and next in the chunk */ }
	is("a page of the chunk is found by its address, and only it", wrong, wrong == 0); }
static int zeroed(vm_page_t m, u_long n) { const uint64_t *p = xg_vm_phys_to_kva(m[0].phys_addr); for (size_t i = 0; i < ptoa(n) / 8; i++) if (p[i]) return 0; for (u_long i = 0; i < n; i++) if (m[i].flags != PG_ZERO) return 0; return 1; }
static void giveback(vm_page_t m, u_long n, unsigned *s) { u_long o[512]; for (u_long i = 0; i < n; i++) o[i] = i; for (u_long i = n - 1; i > 0; i--) { u_long j = rand_r(s) % (i + 1), t = o[i]; o[i] = o[j]; o[j] = t; } for (u_long i = 0; i < n; i++) xg_vm_page_release(&m[o[i]]); }
static void *worker(void *x) { for (;;) { pthread_mutex_lock(&tq.m); while (!tq.n) pthread_cond_wait(&tq.c, &tq.m); int q = tq.n; tq.n = 0; pthread_mutex_unlock(&tq.m); if (q == 2) return x; xg_vm_pool_work(NULL, 0); } }
static vm_page_t ask(void) { vm_page_t m = xg_vm_pool_take(16, VM_MEMATTR_DEFAULT); return m != NULL || !atomic_load_int(&xg_vm_loose) ? m : xg_vm_loose_pages(16, VM_MEMATTR_DEFAULT); }
static long old, got, wrongpage; static int flip;
static void *app(void *x) { unsigned s = (unsigned)(uintptr_t)x * 7919 + 3; vm_page_t m[6] = {0}; for (int k = 0; k < 2500; k++) { int i = rand_r(&s) % 6; if (flip && rand_r(&s) % 100 == 0) (void)xg_vm_loose_set(rand_r(&s) % 2);
		if (m[i]) { giveback(m[i], 16, &s); m[i] = NULL; continue; } if (!(m[i] = ask())) continue; __atomic_fetch_add(&got, 1, 0); if (!zeroed(m[i], 16)) __atomic_fetch_add(&old, 1, 0);
		u_long p = rand_r(&s) % 16; vm_page_t q = &m[i][p]; if (PHYS_TO_VM_PAGE(q->phys_addr) != q || pmap_kextract((vm_offset_t)xg_vm_phys_to_kva(q->phys_addr)) != q->phys_addr) __atomic_fetch_add(&wrongpage, 1, 0); memset(xg_vm_phys_to_kva(m[i][0].phys_addr), 0x5a, ptoa(16)); }
	for (int i = 0; i < 6; i++) if (m[i]) giveback(m[i], 16, &s); return NULL; }
int main(void) { unsigned s = 9; va = mmap(NULL, ptoa(NV), PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0); if (va == MAP_FAILED) return 2; pthread_mutex_init(&xg_pool_mtx.m, NULL);
	/* spread out, partly side by side, and all side by side */
	for (near_ = 0; near_ <= 10; near_ += 5) for (u_long n = 1; n <= 512; n *= 2) for (int k = 0; k < 3; k++) { u_long parts = xg_vm_loose_parts; struct xg_vm_run *r = xg_vm_loose_alloc(n), *r2 = xg_vm_loose_alloc(n); if (!r || !r2) panic("no chunk"); parts = xg_vm_loose_parts - parts;
		is("stretches", (long long)parts, near_ == 0 ? parts > n / 2 : parts <= 2 * n && parts >= 2); lookups(r->pages, n); lookups(r2->pages, n); vm_page_t keep = &r->pages[n / 2]; for (u_long i = 0; i < n; i++) if (&r->pages[i] != keep) xg_vm_page_release(&r->pages[i]);
		is("stays for its last page", buffers, buffers == 2 && PHYS_TO_VM_PAGE(keep->phys_addr) == keep); xg_vm_page_release(keep); is("gone with it", buffers, buffers == 1); giveback(r2->pages, n, &s); clean("both gone"); }
	/* each thing that can fail, in turn */
	near_ = 4; for (int k = 0; k < 20; k++) { left = k; u_long b = xg_vm_loose_made; struct xg_vm_run *r = xg_vm_loose_alloc(16); left = -1; if (r) { lookups(r->pages, 16); giveback(r->pages, 16, &s); } else is("not counted", 0, xg_vm_loose_made == b); clean("no memory for a node of the table"); }
	for (int k = 0; k < 3; k++) { no_malloc = k; is("no memory for its own records", k, xg_vm_loose_alloc(16) == NULL); no_malloc = -1; clean("nothing left"); }
	no_iokit = 1; is("macOS has no memory", 0, xg_vm_loose_alloc(16) == NULL && xg_vm_loose_pages(16, VM_MEMATTR_DEFAULT) == NULL); no_iokit = 0; clean("nothing left");
	is("another kind of memory", 0, xg_vm_loose_pages(16, 1) == NULL);
	/* a page of the chunk is in the table already, held for a process: refused whole, the other stays */
	{ u_long p[16]; for (u_long i = 0; i < 16; i++) p[i] = 100 + 7 * i + (i == 3) * 6; struct xg_vm_run *u = malloc(sizeof *u + sizeof(struct vm_page), 0, 0); u->pa = ptoa(p[9]); u->npages = u->nlive = 1; u->kind = XG_RUN_USER; if (xg_vm_run_insert(u)) panic("user");
		force = p; is("refused", 0, xg_vm_loose_alloc(16) == NULL); force = NULL; long t = 0; for (int i = 0; i < NP; i++) t += tab[i] != NULL; is("only the other is there", t, t == 1 && xg_vm_run_find(u->pa) == u); mtx_lock(&xg_vm_mtx); rrem(u->pa); mtx_unlock(&xg_vm_mtx); free(u, 0); clean("nothing left"); }
	/* pages the kernel had mapped for somebody else before: gone when the chunk has them */
	{ for (u_long i = 1; i < 3000; i++) (void)xg_vm_phys_to_kva(ptoa(i)); is("mapped", maps, maps == 2999); struct xg_vm_run *r = xg_vm_loose_alloc(256); u_long in = 0; for (int i = 0; i < 256; i++) in += atop(r->pages[i].phys_addr) < 3000; is("those of the chunk are gone", maps, in > 0 && maps == 2999 - (long)in && xg_vm_kept_over == in); lookups(r->pages, 256);
		giveback(r->pages, 256, &s); mtx_lock(&xg_vm_mtx); struct xg_vm_pmap *l = xg_vm_kept_take(0, NP); mtx_unlock(&xg_vm_mtx); xg_vm_kept_release(l); clean("nothing left"); }
	/* the store */
	xg_pool_tq = &tq; xg_pool_mb = 1; xg_pool_state = 2; xg_vm_loose = 1; pthread_t w, a[5]; xg_vm_pool_work(NULL, 0); is("made ahead", (long long)xg_pool_nclean, xg_pool_loose && xg_pool_c == 16 && xg_pool_nclean > 0 && __atomic_load_n(&contig, 0) == 0);
	vm_page_t m = ask(), first = m; is("zeroed", 0, m && zeroed(m, 16)); lookups(m, 16); memset(xg_vm_phys_to_kva(m[0].phys_addr), 0x5a, ptoa(16)); giveback(m, 16, &s); is("kept to be zeroed", (long long)xg_pool_ndirty, xg_pool_ndirty == 1);
	xg_vm_pool_work(NULL, 0); m = ask(); is("the same one again, zeroed", 0, m == first && zeroed(m, 16)); lookups(m, 16);
	for (int k = 0; k < 40; k++) { vm_page_t q = ask(); is("empty store: still a whole chunk", k, q != NULL && zeroed(q, 16)); lookups(q, 16); giveback(q, 16, &s); if (k == 20) { xg_pool_nclean = 0; for (struct xg_vm_run *r = xg_pool_clean, *n; r; r = n) { n = r->pnext; xg_vm_run_destroy_now(r); } xg_pool_clean = NULL; } }
	/* Pressure may drain only unused chunks. m is still held by a client. */
	xg_vm_pool_work(NULL, 0);
	u_long kept = xg_pool_nclean + xg_pool_ndirty, hold = xg_vm_npages;
	u_long returned = xg_vm_pool_reclaimed();
	xg_vm_pool_pressure(1); xg_vm_pool_work(NULL, 0);
	is("warning reduces cap without changing requested MB", xg_pool_nclean, xg_pool_mb == 1 && xg_pool_nclean <= 4);
	xg_vm_pool_pressure(3); xg_vm_pool_work(NULL, 0);
	is("critical drains unused chunks only", xg_vm_npages, kept > 0 && !xg_pool_nclean && !xg_pool_ndirty &&
	    xg_vm_npages == hold - kept * 16 && xg_vm_pool_reclaimed() - returned == kept * 16);
	lookups(m, 16);
	xg_vm_pool_work(NULL, 0);
	is("no refill during pressure", xg_pool_nclean, !xg_pool_nclean && !xg_pool_ndirty);
	xg_vm_pool_pressure(0); xg_vm_pool_work(NULL, 0);
	is("normal restores requested pool", xg_pool_nclean, xg_pool_nclean && xg_pool_mb == 1);
	/* the switch: none of the other kind is handed out, and what comes back late goes to macOS */
	(void)xg_vm_loose_set(0); is("not a loose one any more", 0, xg_vm_pool_take(16, VM_MEMATTR_DEFAULT) == NULL); xg_vm_pool_work(NULL, 0); is("contiguous again", contig, contig > 0 && !xg_pool_loose); long n0 = buffers; giveback(m, 16, &s); is("the late one is not kept", buffers, buffers == n0 - 1);
	m = xg_vm_pool_take(16, VM_MEMATTR_DEFAULT); is("side by side", 0, m && m[15].phys_addr == m[0].phys_addr + ptoa(15)); lookups(m, 16); long c0 = contig; (void)xg_vm_loose_set(1); xg_vm_pool_work(NULL, 0); giveback(m, 16, &s); is("no contiguous one asked for", contig, contig == c0); is("a wrong value", 0, xg_vm_loose_set(2) == EINVAL);
	/* threads, with the thread of the store, and then with the switch changing all the time */
	pthread_create(&w, 0, worker, NULL); for (flip = 0; flip < 2; flip++) { (void)xg_vm_loose_set(1); usleep(20000); c0 = contig; got = 0; for (uintptr_t i = 0; i < 5; i++) pthread_create(&a[i], 0, app, (void *)(i + 1)); for (int i = 0; i < 5; i++) pthread_join(a[i], NULL);
		is("chunks with old data", old, old == 0); is("pages not found", wrongpage, wrongpage == 0); is("chunks", got, got > 1000); if (!flip) is("none contiguous", contig - c0, contig == c0); }
	pthread_mutex_lock(&tq.m); tq.n = 2; pthread_cond_signal(&tq.c); pthread_mutex_unlock(&tq.m); pthread_join(w, NULL); xg_vm_chunk = 0; xg_vm_pool_work(NULL, 0); clean("everything back at the end");
	printf("%s: %d checks, %lu loose chunks in %lu stretches, %ld contiguous\n", bad ? "FAILED" : "ok", checks, xg_vm_loose_made, xg_vm_loose_parts, contig); return bad != 0; }
