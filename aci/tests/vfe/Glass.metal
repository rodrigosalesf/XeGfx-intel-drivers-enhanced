#include <metal_stdlib>
using namespace metal;

// A moving edge and two smooth ramps. Use integer rounding before the
// texture store so the CPU can check the entire premultiplied surface.
kernel void ramp(texture2d<float,access::write> layer [[texture(0)]],
                 constant uint4 &cfg [[buffer(0)]], uint2 p [[thread_position_in_grid]]) {
    uint x=p.x*255/(cfg.x-1), a=p.y*255/(cfg.y-1);
    uint tint=(p.x<cfg.z ? 82u : 168u) + cfg.w;
    uint3 color=uint3(24u+x*215u/255u,tint,235u-x*169u/255u);
    uint4 premul=uint4((color*a+127u)/255u,a);
    layer.write(float4(premul)/255.f,p);
}
vertex float4 triangle(uint i [[vertex_id]]) {
    return float4(i==1?3.f:-1.f,i==2?3.f:-1.f,0.f,1.f);
}
fragment float4 soften(float4 pos [[position]],texture2d<float,access::read> layer [[texture(0)]],
                       constant uint &width [[buffer(0)]]) {
    uint2 p=uint2(pos.xy);
    uint l=p.x ? p.x-1u : 0u;
    uint r=min(p.x+1u,width-1u);
    return (layer.read(uint2(l,p.y)) + 2.f*layer.read(p) + layer.read(uint2(r,p.y)))*0.25f;
}
