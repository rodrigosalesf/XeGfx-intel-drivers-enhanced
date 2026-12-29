// SPDX-License-Identifier: BSD-2-Clause
#pragma once
#include <CoreVideo/CoreVideo.h>
#include <IOSurface/IOSurface.h>
#include <unistd.h>

// A request to the allocator only. xehost_target must still check the
// resulting addresses, row strides and reported capacity on every import.
static inline CFDictionaryRef xe_vt_surface_properties(int w, int h, OSType pf, bool direct)
{
    const bool ten=pf==kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange ||
                   pf==kCVPixelFormatType_420YpCbCr10BiPlanarFullRange;
    if (direct && w>0 && w<=4096 && h>0 && h<=4096) {
        size_t page=(size_t)getpagesize();
        size_t row=IOSurfaceAlignProperty(kIOSurfacePlaneBytesPerRow, ((w+1u)&~1u)*(ten ? 2u : 1u));
        // CoreVideo can prefix the Y plane with the planar header. Budget
        // one aligned row plus page padding for both the header and UV tail.
        row=(row+63u)&~(size_t)63;
        if (page && !(page & (page-1)) && page<=65536 && row && row<=16384) {
            int64_t bytes=(int64_t)((row*(1u+h+(h+1u)/2u)+page-1)&~(page-1));
            CFNumberRef size=CFNumberCreate(NULL,kCFNumberSInt64Type,&bytes);
            if (!size) return NULL;
            const void *keys[]={kIOSurfaceAllocSize}, *values[]={size};
            CFDictionaryRef props=CFDictionaryCreate(NULL,keys,values,1,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks);
            CFRelease(size);
            return props;
        }
    }
    return CFDictionaryCreate(NULL,NULL,NULL,0,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks);
}
