#!/usr/bin/env python3
"""Exercise the driver's actual colourWrite() using a local register recorder."""
from pathlib import Path
import subprocess
import tempfile
import re
import sys

base = Path(sys.argv[1]).resolve() if len(sys.argv)>1 else Path(__file__).resolve().parents[2]
fb = base/'kexts/XeGfxIntelFB'
text = (fb/'intelfb.cpp').read_text()
def between(start, end):
    i = text.index(start)
    return text[i:text.index(end, i)]
defines = '\n'.join(re.findall(r'^#define XIFB_(?:GAMMA_MODE|CSC_MODE|CSC_COEFF|PRE_INDEX|PAL_INDEX|PAL_MAX|P1_SURF)\s+.*$',text,re.M))
assert len(defines.splitlines()) == 7
source = r"""
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include "xefb_colour.h"
#include "xifb_visual.h"
#include "xifb_display.h"

struct Store { unsigned addr, value; };
static uint64_t mach_absolute_time(){return 0;}
static void absolutetime_to_nanoseconds(uint64_t, uint64_t *p){*p=0;}
struct Panel {
  unsigned fVendor=0x8086, fDevice=0, fGmBoot=0x20000000, fCscBoot=0x20000000, gColUs=0;
  bool fAciVisual=true;
  xefb_colour *fCol;
  std::vector<Store> stores;
  unsigned rechecks=0;
  void miscWrite(bool latch=false) {assert(latch);++rechecks;}
  static unsigned rd(unsigned reg) { assert(reg==0x7019c); return 0x120000; }
  void wr(unsigned reg,unsigned data) { stores.push_back({reg,data}); }
""" + defines + '\n' + between('    bool isDisplay12() const','    uint32_t rd(') + between('    void colourWrite()', '\n    }\n    // PIPE_MISC')+'\n    }\n' + r"""
};
static uint32_t word(float v){uint32_t u;memcpy(&u,&v,4);return u;}
int main(){
    unsigned cases=0, checked=0;
    for(unsigned dev: {0x46a3u,0x46a8u,0x46a6u,0xa7a0u,0xa7a1u,0xa78bu,0x4680u,0x9a49u,0x7d55u,0x7d67u,0x46ffu,0xa7ffu}){
        const unsigned n=(dev==0x46a3 || dev==0x46a8 || dev==0x46a6 || dev==0xa7a0 || dev==0xa7a1)?129:33;
        for(unsigned flags=0;flags<8;flags++)for(unsigned count:{2u,3u,17u,33u,129u,1025u}){
            xefb_colour col{};
            col.preN=col.postN=count;
            col.flags=flags;
            for(unsigned i=0;i<count;i++)for(unsigned ch=0;ch<3;ch++){
                col.pre[i][ch]=word(float(i)/(count-1));
                col.post[i][ch]=word(float(i)/(count-1));
            }
            col.m[0]=col.m[5]=col.m[10]=word(1.f);
            Panel panel;panel.fDevice=dev;panel.fCol=&col;
            panel.colourWrite(); assert(panel.rechecks==1);
            std::vector<unsigned> pre,post,indices;
            unsigned csc=0, latches=0, gm=0, cm=0;
            for(auto op: panel.stores){
                if(op.addr==0x4a488) pre.push_back(op.value);
                else if(op.addr==0x4a484) indices.push_back(op.value);
                else if(op.addr==0x4a404) post.push_back(op.value);
                else if(op.addr==0x49028) cm=op.value;
                else if(op.addr>=0x49010 && op.addr<=0x49048) ++csc;
                else if(op.addr==0x4a480) gm=op.value;
                else if(op.addr==0x7019c) {++latches; assert(op.value==0x120000);}
                else assert(op.addr==0x4a400 || (op.addr>=0x4a410 && op.addr<=0x4a438));
            }
            assert(latches==1 && panel.stores.back().addr==0x7019c);
            assert(gm==(0x20000000u|((flags&1)?0x80000000u:0u)|((flags&2)?0x40000001u:0u)));
            assert(cm==(0x20000000u|((flags&4)?0x80000000u:0u)));
            assert(csc==((flags&4)?12u:0u));
            if(flags&1){
                if(pre.size()!=n+2){
                    fprintf(stderr,"FAIL %04x expects %u pre-CSC writes, got %zu\n",dev,n+2,pre.size());return 1;
                }
                assert(indices.size()==3 && indices[0]==0 && indices[1]==1024 && indices[2]==0);
                for(unsigned i=0;i<n;i++) {assert(pre[i]==i*65536/(n-1)); ++checked;}
                assert(pre[n]==65536 && pre[n+1]==65536);
            } else assert(pre.empty() && indices.empty());
            if(flags&2){
                assert(post.size()==1024);
                for(unsigned i=0;i<1024;i++) assert(post[i]==(i<<20 | i<<10 | i));
            } else assert(post.empty());
            ++cases;
        }
    }
    // Non-linear and falling ramps. Independent real-valued interpolation.
    for(unsigned descending=0;descending<2;descending++){
        xefb_colour col{};col.preN=33;col.flags=1;
        for(unsigned i=0;i<=32;i++)for(auto &v:col.pre[i]) v=word(descending?1.f-i*i/1024.f:i*i/1024.f);
        Panel panel;panel.fDevice=0x46a3;panel.fCol=&col;panel.colourWrite(); assert(panel.rechecks==1);
        unsigned i=0;
        for(auto op:panel.stores)if(op.addr==0x4a488){
            unsigned a=i/4,r=i%4;
            unsigned expected=(a*a*(4-r)+(a+1)*(a+1)*r)*16;
            if(descending) expected=65536-expected;
            assert(op.value==(i<129?expected:65536));
            ++i;++checked;
        }
        assert(i==131);++cases;
    }
    // E6 CI591 on this model. Existing selection logic must remain conservative.
    using namespace xifb_visual;
    const auto ref=planPipeMisc(0x01000050,Profile::Reference);
    const auto st1=planPipeMisc(ref.target,Profile::St1);
    assert(ref.target==0x01800150 && st1.target==0x01800154);
    assert(!planPipeMisc(st1.target,Profile::St1).change);
    assert(!planPipeMisc(0xffffffff,Profile::St1).applicable);
    printf("PASS cases=%u pre_values=%u profile=%08x st1=%08x no MMIO\n",cases,checked,ref.target,st1.target);
}
"""
with tempfile.TemporaryDirectory() as folder:
    path = Path(folder)
    (path/'test.cpp').write_text(source)
    subprocess.run(['xcrun','clang++','-std=c++17','-Wall','-Wextra','-Werror','-O1','-g',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all','-I'+str(fb),
                    str(path/'test.cpp'),'-o',str(path/'test')],check=True)
    sys.exit(subprocess.run([str(path/'test')],timeout=30).returncode)
