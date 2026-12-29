// SPDX-License-Identifier: BSD-2-Clause
// Replay the actual d_decodeFrame in video/vt/xevt.c. No decoder registration,
// Metal, Vulkan, IOSurface, codec parser or real VideoToolbox session is used.
// Compile on macOS with the same Vulkan-Headers as video/build.sh.
#include <CoreVideo/CoreVideo.h>
#include <CoreMedia/CoreMedia.h>
#include <VideoToolbox/VideoToolbox.h>
#include <mach-o/dyld.h>
#include <os/log.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

typedef enum {
    Normal, NoSurface, LockError, UnlockError, NoLuma, NoChroma, BadFormat,
    OnePlane, NarrowLuma, NarrowChroma, ShortLuma, ShortChroma,
    NarrowChromaWidth, ReadError, BrokenSample, NoBuffer, Count
} Case;
static const char *cases[Count] = {
    "valid", "no-surface", "lock-error", "unlock-error", "null-Y", "null-UV", "format",
    "one-plane", "Y-pitch", "UV-pitch", "Y-height", "UV-height",
    "UV-width", "read-error", "partial-decode-error", "no-buffer"
};
static struct {
    Case fault;
    OSType pf;
    unsigned w, h, bps;
    unsigned locks, unlocks, reads, bases, invalid, emissions, delivered;
    unsigned popped, returned, allocated, released, attachments;
    bool locked;
    OSStatus emitted;
    uint8_t bytes[32768];
} t;
static unsigned total, failures;
static const char sample[2] = {1, 0x65};
static CVPixelBufferRef buffer(void) { return (CVPixelBufferRef)&t; }
static IOSurfaceRef surface(void) { return t.fault == NoSurface ? NULL : (IOSurfaceRef)t.bytes; }
static size_t pitch(size_t p) {
    size_t need = (p ? (t.w + 1u) & ~1u : t.w) * t.bps;
    if (t.fault == (p ? NarrowChroma : NarrowLuma)) return need - 1;
    return ((need + 63u) & ~63u) + (p ? 64 : 0);
}
static uint8_t *addr(size_t p) { return t.bytes + (p ? 16384 : 0); }
static CVReturn acquire(CVPixelBufferRef *out) {
    *out = NULL;
    if (t.fault == NoBuffer) return kCVReturnError;
    t.allocated++;
    *out = buffer();
    return kCVReturnSuccess;
}
static CVReturn lock_buffer(CVPixelBufferRef b, CVPixelBufferLockFlags flags) {
    if (b != buffer() || flags || t.locked) t.invalid++;
    t.locks++;
    if (t.fault == LockError) return kCVReturnError;
    t.locked = true;
    return kCVReturnSuccess;
}
static CVReturn unlock_buffer(CVPixelBufferRef b, CVPixelBufferLockFlags flags) {
    if (b != buffer() || flags || !t.locked) t.invalid++;
    t.locked = false;
    t.unlocks++;
    return t.fault == UnlockError ? kCVReturnError : kCVReturnSuccess;
}
static void *base(size_t p) {
    t.bases++;
    if (!t.locked || p > 1 || (p && t.fault == OnePlane)) t.invalid++;
    return (t.fault == (p ? NoChroma : NoLuma)) ? NULL : addr(p);
}
static OSStatus data_pointer(size_t *len, char **p) {
    *len = sizeof(sample);
    *p = (char *)sample;
    return noErr;
}
static void release_buffer(CVPixelBufferRef b) {
    if (b != buffer() || t.locked) t.invalid++;
    t.released++;
}
// Substitute only the infrastructure. Keep the actual sample dispatcher,
// plane selection, error propagation, and frame/slot ownership logic.
#define CMSampleBufferGetDataBuffer(sb) ((CMBlockBufferRef)(sb))
#define CMBlockBufferGetDataLength(bb) (sizeof sample)
#define CMBlockBufferGetDataPointer(b,o,l,a,p) data_pointer(l,p)
#define CMBlockBufferCopyDataBytes(...) (abort(), -1)
#define CVPixelBufferPoolCreatePixelBuffer(a,p,b) acquire(b)
#define CVPixelBufferLockBaseAddress lock_buffer
#define CVPixelBufferUnlockBaseAddress unlock_buffer
#define CVPixelBufferGetIOSurface(pb) surface()
#define CVPixelBufferGetWidth(pb) t.w
#define CVPixelBufferGetHeight(pb) t.h
#define CVPixelBufferGetPixelFormatType(pb) (t.fault == BadFormat ? kCVPixelFormatType_32BGRA : t.pf)
#define CVPixelBufferGetPlaneCount(pb) (t.fault == OnePlane ? 1u : 2u)
#define CVPixelBufferIsPlanar(pb) true
#define CVPixelBufferGetWidthOfPlane(pb,p) ((p) ? (t.w+1)/2 - (t.fault == NarrowChromaWidth) : t.w)
#define CVPixelBufferGetHeightOfPlane(pb,p) ((p) ? (t.h+1)/2 - (t.fault == ShortChroma) : t.h - (t.fault == ShortLuma))
#define CVPixelBufferGetBaseAddressOfPlane(pb,p) base(p)
#define CVPixelBufferGetBytesPerRowOfPlane(pb,p) pitch(p)
#define CVPixelBufferRelease release_buffer
#define CVBufferSetAttachments(pb,dict,m) ((void)++t.attachments)
#define getenv(name) ((char *)NULL)
#undef os_log
#define os_log(...) ((void)0)
#include "video/vt/xevt.c"
#undef getenv

_Thread_local const void *xehost_surface;
_Atomic unsigned xehost_copies;
void *CMBaseObjectGetDerivedStorage(CMBaseObjectRef obj) { return (void *)obj; }
CVPixelBufferPoolRef VTDecoderSessionGetPixelBufferPool(VTVideoDecoderSession s) {
    return (CVPixelBufferPoolRef)s;
}
OSStatus VTDecoderSessionEmitDecodedFrame(VTVideoDecoderSession s, VTVideoDecoderFrame frame,
                                           OSStatus status, VTDecodeInfoFlags flags, CVImageBufferRef b) {
    if (t.locked || xehost_surface || (b && b != buffer())) t.invalid++;
    t.emissions++;
    t.emitted = status;
    t.delivered += b != NULL;
    return noErr;
}
static int do_read(int slot, uint8_t *y, size_t ys, uint8_t *uv, size_t us, unsigned w, unsigned h) {
    t.reads++;
    if (!t.locked || slot != 1 || xehost_surface != surface() ||
        y != addr(0) || uv != addr(1) || ys != pitch(0) || us != pitch(1) || w != t.w || h != t.h)
        t.invalid++;
    return t.fault == ReadError ? -1 : 0;
}
#define MOCK_DEC(prefix,T,read,submit) \
    int prefix##_##submit(T *d, const uint8_t *p, size_t len) {return t.fault == BrokenSample ? -1 : 0;} \
    bool prefix##_pop(T *d) { \
        if (t.popped) return false; \
        t.popped++; d->cur_surf=1; d->cur_w=(int)t.w; d->cur_h=(int)t.h; return true; \
    } \
    void prefix##_release(T *d, int slot) { if (slot!=1) t.invalid++; t.returned++; } \
    int prefix##_##read(T *d, int slot, uint8_t *y, size_t ys, uint8_t *uv, size_t us, unsigned w, unsigned h) \
        {return do_read(slot,y,ys,uv,us,w,h);}
MOCK_DEC(xeh264dec,XeH264Dec,read_nv12,nal)
MOCK_DEC(xehevcdec,XeHevcDec,read,nal)
MOCK_DEC(xevp9dec,XeVp9Dec,read,sample)
MOCK_DEC(xeav1dec,XeAv1Dec,read,tu)
int xeh264dec_flush(XeH264Dec *d) {return 0;}
int xehevcdec_flush(XeHevcDec *d) {return 0;}

static void run(FourCharCode codec, OSType pf, Case fault) {
    memset(&t, 0, sizeof t);
    t.fault = fault;
    t.pf = pf;
    t.bps = pf == 'x420' || pf == 'xf20' ? 2u : 1u;
    bool odd = codec == 'vp09' || codec == 'av01';
    t.w = odd ? 65 : 64;
    t.h = odd ? 33 : 32;
    DState *s = calloc(1, sizeof *s);
    assert(s);
    s->codec = codec; s->opened=true; s->nalLen=1; s->pf=pf; s->w=t.w; s->h=t.h;
    s->session=&t; s->colour=(CFDictionaryRef)&t;
    assert(!pthread_mutex_init(&s->lock, NULL));
    if (codec == 'hvc1') {s->hv=calloc(1,sizeof *s->hv); assert(s->hv); s->hv->bit_depth=t.bps*8==8 ? 8:10;}
    if (codec == 'av01') {s->av=calloc(1,sizeof *s->av); assert(s->av); s->av->bit_depth=t.bps*8==8 ? 8:10;}
    s->v9.bit_depth = t.bps == 1 ? 8 : 10;
    OSStatus status = d_decodeFrame((VTVideoDecoderRef)&s, &t, (CMSampleBufferRef)&t, 0, NULL);
    bool valid = fault == Normal || fault == NoSurface;
    unsigned expected_reads = valid || fault == UnlockError || fault == ReadError;
    bool ok = !t.invalid && !xehost_surface && !t.locked && t.emissions == 1 &&
        (status == noErr) == valid && t.emitted == status && t.delivered == valid &&
        t.reads == expected_reads && t.popped == 1 && t.returned == t.popped &&
        t.released == t.allocated && t.allocated == (fault != BrokenSample && fault != NoBuffer) &&
        t.locks == t.unlocks + (fault == LockError) &&
        (fault != LockError || (!t.bases && !t.unlocks)) && (!valid || t.attachments == 1);
    total++;
    if (!ok) {
        failures++;
        fprintf(stderr, "FAIL %c%c%c%c %c%c%c%c %-18s status=%d delivered=%u read=%u lock/unlock=%u/%u "
                "bases=%u slots=%u/%u buffers=%u/%u invalid=%u\n",
                (int)(codec>>24), (int)(codec>>16)&255, (int)(codec>>8)&255, (int)codec&255,
                (int)(pf>>24), (int)(pf>>16)&255, (int)(pf>>8)&255, (int)pf&255, cases[fault],
                (int)status, t.delivered, t.reads, t.locks, t.unlocks, t.bases,
                t.popped, t.returned, t.allocated, t.released, t.invalid);
    }
    pthread_mutex_destroy(&s->lock);
    free(s->tmp); free(s->hv); free(s->av); free(s);
}
int main(void) {
    FourCharCode codecs[] = {'avc1','hvc1','vp09','av01'};
    OSType formats[] = {'420v','420f','x420','xf20'};
    for (unsigned c=0;c<4;c++)
        for (unsigned f=0;f<(c ? 4u:2u);f++)
            for (Case fault=Normal;fault<Count;fault++) run(codecs[c], formats[f], fault);
    for (uint32_t i=0;i<_dyld_image_count();i++) {
        const char *name = _dyld_get_image_name(i);
        if (name && (strstr(name, "NVMTLDriverXe") || strstr(name, "/nvmtl-xe/"))) {
            fprintf(stderr,"Test must be isolated from the graphics runtime\n"); return 2;
        }
    }
    printf("VT output: %u cases, %u failures, no XeGfx runtime mapped\n",total,failures);
    return failures != 0;
}
