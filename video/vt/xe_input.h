// SPDX-License-Identifier: BSD-2-Clause
#pragma once
#include <CoreVideo/CoreVideo.h>
#include <stdbool.h>
#include <stdint.h>

// e_startSession limits dimensions to even sizes in [128,4096]. A successful
// call transfers exactly one read-only lock to the synchronous encoder.
static inline bool xe_input_unlock(CVPixelBufferRef pb)
{
    return CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly)==kCVReturnSuccess;
}

static inline bool xe_input_lock(CVPixelBufferRef pb, size_t w, size_t h, bool bgra, bool ten)
{
    if (!pb || !w || !h || (w|h)&1 || w>4096 || h>4096 ||
        CVPixelBufferGetWidth(pb)!=w || CVPixelBufferGetHeight(pb)!=h) return false;
    if (bgra) {
        size_t pitch=CVPixelBufferGetBytesPerRow(pb);
        if (pitch<4*w || pitch>SIZE_MAX/h) return false;
    } else {
        if (!CVPixelBufferIsPlanar(pb) || CVPixelBufferGetPlaneCount(pb)!=2) return false;
        const size_t bps=ten ? 2 : 1;
        for (size_t i=0; i<2; ++i) {
            size_t pitch=CVPixelBufferGetBytesPerRowOfPlane(pb,i);
            if (pitch<w*bps || pitch>SIZE_MAX/(h>>i) ||
                CVPixelBufferGetWidthOfPlane(pb,i)<(w>>i) ||
                CVPixelBufferGetHeightOfPlane(pb,i)<(h>>i)) return false;
        }
    }
    if (CVPixelBufferLockBaseAddress(pb,kCVPixelBufferLock_ReadOnly)!=kCVReturnSuccess) return false;
    if (bgra ? CVPixelBufferGetBaseAddress(pb)!=NULL :
               CVPixelBufferGetBaseAddressOfPlane(pb,0) && CVPixelBufferGetBaseAddressOfPlane(pb,1)) return true;
    xe_input_unlock(pb);
    return false;
}
