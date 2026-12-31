// SPDX-License-Identifier: BSD-2-Clause
#include <assert.h>
#include <stdio.h>
#include "nvmtl_mesh_grid.h"

int main(void)
{
    uint64_t grid[3]={1,1,1}, object[3]={1,1,1}, mesh[3]={1,1,1};
    uint32_t axes[3]={1024,1024,64};
    uint32_t layout[9]={3,1,3,32,0,112,128,192,32};
    nvmtl_mesh_plan plan={0};
#define PLAN(cap, limit) nvmtl_mesh_plan_for_grid(grid,object,mesh,axes,1024,cap,layout,limit,&plan)
    assert(PLAN(1,352));
    assert(plan.bytes==352 && plan.objects==1 && plan.vertices==3);
    assert(!PLAN(1,351) && !PLAN(0,UINT64_MAX) && !PLAN(UINT64_MAX,UINT64_MAX));
    grid[0]=2; grid[1]=3; grid[2]=4; object[0]=4; mesh[1]=2;
    assert(PLAN(7,INT32_MAX));
    assert(plan.bytes==192+24*(32+7*128) && plan.objects==24 && plan.vertices==21);
    assert(plan.object_threads[0]==8 && plan.object_threads[1]==3 && plan.object_threads[2]==4);
    assert(plan.mesh_threads[0]==7 && plan.mesh_threads[1]==48 && plan.mesh_threads[2]==1);
    for (unsigned i=0;i<3;i++) {
        uint64_t previous=grid[i];
        grid[i]=0; assert(!PLAN(1,UINT64_MAX));
        grid[i]=UINT64_MAX; assert(!PLAN(1,UINT64_MAX));
        grid[i]=previous;
    }
    grid[0]=grid[1]=grid[2]=1;
    grid[0]=UINT32_MAX; assert(!PLAN(1,UINT64_MAX));
    grid[0]=1; mesh[2]=65; assert(!PLAN(1,INT32_MAX));
    mesh[2]=64; mesh[0]=16; assert(!PLAN(1,INT32_MAX));
    mesh[2]=mesh[0]=1; object[1]=0; assert(!PLAN(1,INT32_MAX));
    object[1]=1; layout[8]=17; assert(!PLAN(1,INT32_MAX));
    layout[8]=32; layout[1]=UINT32_MAX; assert(!PLAN(1,INT32_MAX));
    layout[1]=1; layout[7]=64; assert(!PLAN(1,INT32_MAX));
    layout[7]=192; assert(!PLAN(1u<<24,UINT64_MAX));
    assert(plan.bytes==192+24*(32+7*128)); // refusals leave the caller's plan intact
    puts("bounded mesh grid, thread products, scratch and draw limits passed");
    return 0;
}
