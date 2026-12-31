// SPDX-License-Identifier: BSD-2-Clause
// Verify only the local test page produced by the headless compositor.
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { W=128, H=72, LAST=63 };
static uint8_t data[H][W][4];

static unsigned differences(void)
{
    unsigned bad=0;
    for (unsigned y=0;y<H;y++) for (unsigned x=0;x<W;x++) {
        const unsigned gl_y=H-1-y;
        const uint8_t expected[4]={(x+17u*LAST)&255, (gl_y*5u+3u*LAST)&255, ((x^gl_y)+97u*LAST)&255, 255};
        const uint8_t *p=data[y][x];
        if (memcmp(p,expected,sizeof expected)) bad++;
    }
    return bad;
}

int main(int argc, char **argv)
{
    if (argc!=2) return 1;
    CFURLRef url=CFURLCreateFromFileSystemRepresentation(NULL,(const UInt8*)argv[1],strlen(argv[1]),false);
    if (!url) return 2;
    CGImageSourceRef src=CGImageSourceCreateWithURL(url,NULL);
    CFRelease(url);
    if (!src) return 3;
    CGImageRef img=CGImageSourceCreateImageAtIndex(src,0,NULL);
    CFRelease(src);
    if (!img) return 4;
    if (CGImageGetWidth(img)!=W || CGImageGetHeight(img)!=H) {
        CGImageRelease(img);
        return 4;
    }
    CGColorSpaceRef space=CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (!space) { CGImageRelease(img); return 5; }
    CGContextRef ctx=CGBitmapContextCreate(data,W,H,8,4*W,space,kCGImageAlphaPremultipliedLast|kCGBitmapByteOrder32Big);
    CGColorSpaceRelease(space);
    if (!ctx) { CGImageRelease(img); return 6; }
    CGContextSetBlendMode(ctx,kCGBlendModeCopy);
    CGContextDrawImage(ctx,CGRectMake(0,0,W,H),img);
    CGContextRelease(ctx);
    CGImageRelease(img);
    const unsigned bad=differences();
    if (bad) {
        fprintf(stderr,"mismatches=%u\n",bad);
        return 7;
    }
    data[0][W-1][0]^=1;
    data[H-1][0][3]^=1;
    if (differences()!=2) return 8;
    printf("frame=%d pixels=%d mismatches=%u controls=2\n",LAST,W*H,bad);
    return 0;
}
