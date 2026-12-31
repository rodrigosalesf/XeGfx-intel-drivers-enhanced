// SPDX-License-Identifier: BSD-2-Clause
#include <assert.h>
#include <stdio.h>
#include "nvmtl_icb_range.h"
#include "nvmtl_icb_record.h"

int main(void) {
    for (size_t n=0; n<=64; ++n)
        for (size_t start=0; start<=65; ++start)
            for (size_t len=0; len<=65; ++len)
                assert(nvmtl_icb_valid_range(n,start,len)==(start+len<=n));
    assert(!nvmtl_icb_valid_range(4,1,SIZE_MAX));
    assert(!nvmtl_icb_valid_range(16,SIZE_MAX-3,8));
    assert(nvmtl_icb_valid_range(SIZE_MAX,SIZE_MAX,0));
    assert(!nvmtl_icb_valid_range(SIZE_MAX,SIZE_MAX,1));
    assert(nvmtl_icb_valid_range(SIZE_MAX,SIZE_MAX-8,8));
    assert(nvmtl_icb_patch_groups(NVMTL_ICB_MAX_PATCH_SLOTS)<=65535);
    assert(!nvmtl_icb_slots(0) && !nvmtl_icb_slots(SIZE_MAX));
    assert(nvmtl_icb_index_cap(0,100)==0);
    uint32_t cap=nvmtl_icb_index_cap(NVMTL_ICB_MAX_PATCH_SLOTS,UINT32_MAX);
    assert(cap && (uint64_t)cap*NVMTL_ICB_MAX_PATCH_SLOTS*4<=NVMTL_ICB_INDEX_BUDGET);
    puts("PASS indirect ranges, group limits and scratch budget");

    const uint16_t stream16[]={65535,2,3};
    const uint32_t stream32[]={131072,8,9};
    uint32_t out[5]={0};
    nvmtl_icb_record r={.flags=NVMTL_ICB_REC_ARMED|NVMTL_ICB_REC_INDEXED,
                        .count=3,.instances=2,.type=3,.pso=9,.index=(uintptr_t)stream16};
    assert(nvmtl_icb_index_copy_ref(&r,1,3,1,1,out)==3 && out[0]==65535);
    r.flags|=NVMTL_ICB_REC_INDEX32;
    r.index=(uintptr_t)stream32;
    assert(!nvmtl_icb_index_copy_ref(&r,1,2,1,1,out));
    assert(!nvmtl_icb_index_copy_ref(&r,1,3,2,1,out));
    assert(nvmtl_icb_index_copy_ref(&r,1,3,1,1,out)==3 && out[0]==131072);
    nvmtl_icb_gather_ref(&r,1,0,9,3,1,1,NULL,1,3,out);
    assert(out[0]==3 && out[1]==2 && out[2]==3);
    nvmtl_icb_gather_ref(&r,1,0,10,3,1,1,NULL,1,3,out);
    assert(!out[0] && !out[1]);
    nvmtl_icb_gather_ref(&r,1,0,9,3,1,1,NULL,1,2,out);
    assert(!out[0] && !out[1]);
    uint64_t t[NVMTL_ICB_TABLE_ENTRIES]={5,6};
    r.buffers[1]=10;
    r.fragment_buffers[0]=20;
    nvmtl_icb_table_patch_ref(t,&r,0);
    assert(t[0]==5 && t[1]==10);
    nvmtl_icb_table_patch_ref(t,&r,1);
    assert(t[0]==20 && t[1]==10);
    puts("PASS command selection, index widths and separate stage tables");
    return 0;
}
