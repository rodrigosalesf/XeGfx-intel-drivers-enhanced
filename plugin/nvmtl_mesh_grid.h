// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
#pragma once
#include <stdint.h>

// The translator stores a fixed header, one dead block, the object records
// and then one block per possible mesh group. No generated argument buffer
// is consumed on this path. Reject before narrowing any Metal NSUInteger.
typedef struct {
    uint32_t objects, bytes, vertices;
    uint32_t object_threads[3], mesh_threads[3];
} nvmtl_mesh_plan;

static inline int nvmtl_mesh_plan_for_grid(const uint64_t grid[3], const uint64_t object[3],
        const uint64_t mesh[3], const uint32_t max_axis[3], uint32_t max_threads,
        uint64_t cap, const uint32_t layout[9], uint64_t storage_limit, nvmtl_mesh_plan *out)
{
    uint64_t count=1, om=1, mm=1;
    uint32_t block=layout[6], records=layout[7], stride=layout[8];
    if (!cap || cap>UINT32_MAX || !layout[1] || !layout[2] || layout[2]>3 ||
        !block || (uint64_t)block+64!=records || stride<16 || (stride & 15)) return 0;
    nvmtl_mesh_plan p={0};
    for (unsigned i=0;i<3;i++) {
        if (!grid[i] || grid[i]>UINT32_MAX/count ||
            !object[i] || object[i]>max_axis[i] || object[i]>max_threads/om ||
            !mesh[i] || mesh[i]>max_axis[i] || mesh[i]>max_threads/mm ||
            grid[i]>UINT32_MAX/object[i]) return 0;
        count*=grid[i]; om*=object[i]; mm*=mesh[i];
        p.object_threads[i]=(uint32_t)(grid[i]*object[i]);
    }
    if (cap>UINT32_MAX/mesh[0] || count>UINT32_MAX/mesh[1]) return 0;
    const uint64_t per_group=(uint64_t)layout[1]*layout[2];
    if (cap>UINT32_MAX/per_group) return 0;
    if (storage_limit>INT32_MAX) storage_limit=INT32_MAX;
    if (records>storage_limit || stride>(storage_limit-records)/count ||
        cap>((storage_limit-records)/count-stride)/block) return 0;
    p.objects=(uint32_t)count;
    p.bytes=(uint32_t)(records+count*(stride+cap*block));
    p.vertices=(uint32_t)(cap*per_group);
    p.mesh_threads[0]=(uint32_t)(cap*mesh[0]);
    p.mesh_threads[1]=(uint32_t)(count*mesh[1]);
    p.mesh_threads[2]=(uint32_t)mesh[2];
    *out=p;
    return 1;
}
