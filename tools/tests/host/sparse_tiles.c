// SPDX-License-Identifier: BSD-2-Clause
// Inputs are Metal tile coordinates. Only the output blocks use Vulkan texels.
#include "plugin/nvmtl_sparse_map.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    const uint64_t page=65536;
    // Resource strides need not be the stride of the tightly packed heap.
    assert(nvmtl_sparse_tail_pages(2,0,page,3*page,8*page,12*page)==2);
    assert(nvmtl_sparse_tail_pages(2,1,page,3*page,0,4*page)==1);
    assert(nvmtl_sparse_tail_pages(1,0,2*page,3*page,0,5*page)==2);
    assert(nvmtl_sparse_tail_pages(3,0,2*page,0,3*page,8*page)==6);
    assert(!nvmtl_sparse_tail_pages(3,0,2*page,0,page,8*page));
    assert(!nvmtl_sparse_tail_pages(2,0,page,0,page+1,8*page));
    assert(!nvmtl_sparse_tail_pages(2,0,page,1,page,8*page));
    assert(!nvmtl_sparse_tail_pages(2,0,page+1,0,page,8*page));
    assert(!nvmtl_sparse_tail_pages(2,0,page,3*page,8*page,12*page-1));
    assert(!nvmtl_sparse_tail_pages(0,1,page,0,page,page));
    assert(!nvmtl_sparse_tail_pages(2,0,page,UINT64_MAX-page+1,page,UINT64_MAX));
    assert(!nvmtl_sparse_tail_pages(3,0,page,0,1ull<<63,UINT64_MAX));
    assert(!nvmtl_sparse_tail_pages(1,1,(1ull<<48),0,0,UINT64_MAX));
    assert(!nvmtl_sparse_tail_pages(2,0,0,0,page,page));
    const uint32_t gran[] = {128, 128, 1};
    const uint32_t start[] = {1, 0, 0}, size[] = {2, 2, 1};
    nvmtl_sparse_tile blocks[4] = {};
    const char *why = nvmtl_sparse_region_refusal(300, 130, 1, 0, 1, gran, start, size);
    if (why) { fprintf(stderr, "valid 2x2 tile rectangle refused: %s\n", why); return 1; }
    assert(nvmtl_sparse_tiles(300,130,1,0,gran,start,size,blocks,4)==4);
    for (unsigned i=0; i<4; ++i) {
        nvmtl_sparse_tile t=blocks[i];
        assert(t.tx==1+i%2 && t.ty==i/2 && !t.tz);
        assert(t.x==128+128*(i%2) && t.y==128*(i/2) && !t.z);
        assert(t.w==(i%2 ? 44u : 128u) && t.h==(i/2 ? 2u : 128u) && t.d==1);
    }
    assert(nvmtl_sparse_tiles(300,130,1,0,gran,start,size,blocks,3)==-1);
    assert(nvmtl_sparse_region_refusal(300,130,1,1,1,gran,start,size));
    assert(!nvmtl_sparse_region_refusal(601,261,1,1,3,gran,start,size));
    assert(nvmtl_sparse_tiles(601,261,1,1,gran,start,size,blocks,4)==4);
    assert(blocks[3].x==256 && blocks[3].y==128 && blocks[3].w==44 && blocks[3].h==2);
    const uint32_t outside[]={2,0,0}, bad[]={0,1,1}, huge[]={UINT32_MAX,1,1};
    assert(nvmtl_sparse_region_refusal(300,130,1,0,1,gran,outside,size));
    assert(nvmtl_sparse_region_refusal(300,130,1,0,1,gran,start,bad));
    assert(nvmtl_sparse_region_refusal(300,130,1,0,1,bad,start,size));
    assert(nvmtl_sparse_region_refusal(300,130,1,0,1,gran,start,huge));
    const uint32_t end[]={33554431,0,0}, one[]={1,1,1};
    assert(!nvmtl_sparse_region_refusal(UINT32_MAX,128,1,0,1,gran,end,one));
    assert(nvmtl_sparse_tiles(UINT32_MAX,128,1,0,gran,end,one,blocks,1)==1);
    assert(blocks[0].x==UINT32_MAX-127 && blocks[0].w==127);
    nvmtl_sparse_interval v=nvmtl_sparse_pixels_to_tiles(1,384,128,0);
    assert(v.origin==0 && v.length==4);
    v=nvmtl_sparse_pixels_to_tiles(1,384,128,1);
    assert(v.origin==1 && v.length==2);
    v=nvmtl_sparse_pixels_to_tiles(129,63,128,1);
    assert(v.length==0);
    v=nvmtl_sparse_pixels_to_tiles(UINT64_MAX-3,3,7,0);
    assert(v.length!=0);
    assert(!nvmtl_sparse_pixels_to_tiles(UINT64_MAX-3,4,128,0).length);
    assert(!nvmtl_sparse_pixels_to_tiles(1,12,0,0).length);
    assert(!nvmtl_sparse_pixels_to_tiles(1,0,128,0).length);
    v=nvmtl_sparse_tiles_to_pixels(2,3,128);
    assert(v.origin==256 && v.length==384);
    assert(!nvmtl_sparse_tiles_to_pixels(0,UINT64_MAX,3).length);
    assert(!nvmtl_sparse_tiles_to_pixels(UINT64_MAX/4,1,4).length);
    for (uint64_t step=1;step<=12;step++)
        for (uint64_t a=0;a<44;a++) for (uint64_t b=a+1;b<=55;b++) {
            v=nvmtl_sparse_pixels_to_tiles(a,b-a,step,0);
            nvmtl_sparse_interval p=nvmtl_sparse_tiles_to_pixels(v.origin,v.length,step);
            assert(p.origin<=a && p.origin+p.length>=b && a-p.origin<step && (p.origin+p.length)-b<step);
            v=nvmtl_sparse_pixels_to_tiles(a,b-a,step,1);
            if (v.length) {
                p=nvmtl_sparse_tiles_to_pixels(v.origin,v.length,step);
                assert(p.origin>=a && p.origin+p.length<=b && p.origin-a<step && b-(p.origin+p.length)<step);
            } else assert(((a+step-1)/step+1)*step>b);
        }
    puts("PASS tile units, clipped borders, mip levels, capacity and refusal cases");
}
