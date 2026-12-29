// SPDX-License-Identifier: BSD-2-Clause
#include "plugin/nvmtl_spvcache_name.h"
#include <assert.h>
#include <stdlib.h>
int main(void)
{
    char tags[128][NVMTL_SPVCACHE_TAG_MAX];
    for (unsigned n=0;n<128;++n) {
        char *tag=tags[n];
        assert(nvmtl_spvcache_mode_tag(tag,sizeof tags[n],"test-build",1,1,1,0,0));
        assert(nvmtl_spvcache_device_tag(tag,sizeof tags[n],n&31,(n>>5)&1,(n>>6)&1));
        for (unsigned k=0;k<n;k++) assert(strcmp(tag,tags[k]));
    }
    char cutoff[9]="12345678";
    assert(!nvmtl_spvcache_device_tag(cutoff,sizeof cutoff,31,1,1));
    assert(!nvmtl_spvcache_device_tag(NULL,0,0,0,0));
    assert(!nvmtl_spvcache_device_tag(cutoff,1,0,0,0));
    assert(!nvmtl_pixel_filter_on(NULL,NULL));
    assert(!nvmtl_pixel_filter_on("0",NULL));
    assert(!nvmtl_pixel_filter_on("1","1"));
    assert(nvmtl_pixel_filter_on("1",NULL));
    puts("shader cache: 128 independent keys, filter precedence and length guards passed");
}
