// SPDX-License-Identifier: BSD-2-Clause
// Probe CoreVideo's allocator, including the last partially occupied page.
// No decoder session and no GPU commands.
#include <CoreVideo/CoreVideo.h>
#include <IOSurface/IOSurface.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <assert.h>
#include "video/vt/xe_planes.h"

static int check(int w, int h, int bytes, bool direct)
{
    OSType pf = bytes==2 ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    CFDictionaryRef props = xe_vt_surface_properties(w, h, pf, direct);
    assert(props && (CFDictionaryContainsKey(props, kIOSurfaceAllocSize) == direct));
    CFNumberRef width = CFNumberCreate(NULL,kCFNumberIntType,&w);
    CFNumberRef height = CFNumberCreate(NULL,kCFNumberIntType,&h);
    CFNumberRef format = CFNumberCreate(NULL,kCFNumberSInt32Type,&pf);
    const void *keys[] = {kCVPixelBufferIOSurfacePropertiesKey, kCVPixelBufferMetalCompatibilityKey,
                          kCVPixelBufferWidthKey, kCVPixelBufferHeightKey, kCVPixelBufferPixelFormatTypeKey};
    const void *values[] = {props,kCFBooleanTrue,width,height,format};
    CFDictionaryRef attrs = CFDictionaryCreate(NULL,keys,values,5,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks);
    CVPixelBufferPoolRef pool = NULL;
    assert(attrs && CVPixelBufferPoolCreate(NULL,NULL,attrs,&pool)==kCVReturnSuccess && pool);
    CVPixelBufferRef pb = NULL;
    assert(CVPixelBufferPoolCreatePixelBuffer(NULL,pool,&pb)==kCVReturnSuccess && pb);
    assert(CVPixelBufferLockBaseAddress(pb,0)==kCVReturnSuccess);
    IOSurfaceRef s = CVPixelBufferGetIOSurface(pb);
    assert(s && CVPixelBufferGetPlaneCount(pb)==2);
    uintptr_t base=(uintptr_t)IOSurfaceGetBaseAddress(s);
    size_t uv=(uintptr_t)CVPixelBufferGetBaseAddressOfPlane(pb,1)-base;
    size_t end = uv + ((h+1)/2-1)*CVPixelBufferGetBytesPerRowOfPlane(pb,1) + ((w+1)/2)*2*bytes;
    size_t align=(size_t)getpagesize(), required=(end+align-1)&~(align-1);
    bool ok=!direct || (!(base % align) && IOSurfaceGetAllocSize(s) >= required);
    if (!ok) fprintf(stderr,"%dx%d b%d allocated %zu required %zu\n",w,h,bytes,IOSurfaceGetAllocSize(s),required);
    assert(CVPixelBufferUnlockBaseAddress(pb,0)==kCVReturnSuccess);
    CFRelease(pb); CFRelease(pool); CFRelease(attrs); CFRelease(props);
    CFRelease(width); CFRelease(height); CFRelease(format);
    return !ok;
}

int main(void)
{
    int dims[][2] = {{640,360},{854,480},{720,480},{1280,720},{1920,1080},{3840,2160},{1920,1088},{4096,2160}};
    int fail = 0;
    for (int d=0; d<=1; d++)
        for (int b=1; b<=2; b++)
            for (size_t i=0; i<sizeof dims/sizeof *dims; ++i)
                fail+=check(dims[i][0],dims[i][1],b,d);
    printf("CoreVideo pools: 32 layouts, %d violations\n",fail);
    return fail!=0;
}
