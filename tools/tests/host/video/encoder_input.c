// SPDX-License-Identifier: BSD-2-Clause
// Exercise the encoder's input contract without a VT session or driver.
#include <CoreVideo/CoreVideo.h>
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
static unsigned state, locks, unlocks, bases;
static const void *address(size_t i) {
    assert(locks == 1 && !unlocks);
    ++bases;
    return (state == 2 && !i) || (state == 3 && i) ? NULL : &state;
}
static CVReturn lock(CVPixelBufferLockFlags f) {
    assert(f == kCVPixelBufferLock_ReadOnly);
    ++locks;
    return state == 1 ? kCVReturnError : kCVReturnSuccess;
}
static CVReturn unlock(CVPixelBufferLockFlags f) {
    assert(f == kCVPixelBufferLock_ReadOnly && locks == 1 && !unlocks);
    ++unlocks;
    return state == 8 ? kCVReturnError : kCVReturnSuccess;
}
#define CVPixelBufferLockBaseAddress(pb,f) lock(f)
#define CVPixelBufferUnlockBaseAddress(pb,f) unlock(f)
#define CVPixelBufferGetBaseAddress(pb) address(0)
#define CVPixelBufferGetBaseAddressOfPlane(pb,i) address(i)
#define CVPixelBufferGetWidth(pb) 64
#define CVPixelBufferGetHeight(pb) 32
#define CVPixelBufferGetBytesPerRow(pb) (state == 4 ? 255u : 256u)
#define CVPixelBufferGetBytesPerRowOfPlane(pb,i) (state == 4+(i) ? bps*64-1 : bps*64)
#define CVPixelBufferIsPlanar(pb) (state!=9)
#define CVPixelBufferGetPlaneCount(pb) (state == 7 ? 1 : 2)
#define CVPixelBufferGetWidthOfPlane(pb,i) ((64 >> (i)) - (state==10))
#define CVPixelBufferGetHeightOfPlane(pb,i) ((32 >> (i)) - (state==6))
#include "video/vt/xe_input.h"
int main(void) {
    unsigned n=0;
    for (int mode=0; mode<3; ++mode) {
        for (state=0; state<=10; ++state) {
            locks=unlocks=bases=0;
            const bool packed=mode==2;
            bool ok=xe_input_lock((CVPixelBufferRef)&state, 64, 32, packed, mode==1);
            if (ok) ok=xe_input_unlock((CVPixelBufferRef)&state);
            assert(ok==(!state || (packed && state!=1 && state!=2 && state!=4 && state!=8)));
            assert(state==1 ? (!unlocks && !bases) : (locks==unlocks));
            ++n;
        }
    }
    printf("Encoder: %u input contracts passed\n",n);
}
