// SPDX-License-Identifier: BSD-2-Clause
// Model the south-display DDC wire independently of the driver's constants.
// Keep the panel AUX device and this HDMI sink in different address spaces.
#pragma once
#include "kernel.h"

struct HdmiWire {
    bool admitted=false, connected=true, edge=false, masked=true, busy=false;
    bool owned=false, segmentPending=false, nack=false, stuck=false;
    unsigned pin=0, segment=0, pos=0, left=0, starts=0, stops=0, locks=0, releases=0;
    unsigned accesses=0, writes=0, fail=0, irqReads=0, selected=0, segments=0;
    std::vector<uint8_t> data;
    std::vector<unsigned> blocks;

    void checksum(unsigned b) {
        uint8_t *p=&data[b*128];
        p[127]=0;
        for (unsigned i=0;i<127;++i) p[127]-=p[i];
    }
    void reset(unsigned kind) {
        *this=HdmiWire{};
        admitted=true;
        fail=kind;
        // Four blocks. Only the last one advertises 60 Hz FHD, UHD and PCM.
        data.resize(512);
        for(unsigned i=1;i<7;++i) data[i]=255;
        data[18]=1; data[19]=4; data[20]=0x80; data[126]=3;
        data[128]=2; data[129]=3; data[130]=4;
        data[256]=2; data[257]=3; data[258]=4;
        const uint8_t c[]={2,3,28,0, 0x43,97,95,16, 0x67,3,12,0,0x10,0,0,60,
                           0x67,0xd8,0x5d,0xc4,1,120,0x80,0, 0x23,9,4,1};
        memcpy(data.data()+384,c,sizeof c);
        if (kind==1) connected=false;
        if (kind==2) busy=true;
        if (kind==3) masked=false;
        if (kind==4) edge=true;
        if (kind==5) data[126]=8;
        if (kind==20) { data.resize(1024); data[126]=7; }
        if (kind==21) { data[126]=1; memcpy(data.data()+128,data.data()+384,128); }
        if (kind==6) data[384+7]=4;       // No 1080p60
        if (kind==7) data[384+27]=0;      // No 16-bit PCM
        for (unsigned i=0;i<4;++i) checksum(i);
        if (kind==8) ++data[409];
    }

    static bool handles(uint32_t o) {
        return o==0xc4030 || (o>=0xc4000 && o<0xc4010) || (o>=0xc5100 && o<=0xc5120);
    }
    uint32_t read(uint32_t o) {
        if (!admitted) fault("HDMI MMIO outside the explicit command");
        if (o<0xc5100) ++irqReads;
        else ++accesses;
        switch(o) {
        case 0xc4000: return connected ? 0x30000 : 0x10000;
        case 0xc4004: return masked ? 0x3f873f07 : 0;
        case 0xc4008: return edge ? 0x20000 : 0;
        case 0xc400c: return masked ? 0 : 0x820000;
        case 0xc4030: return fail==17 ? 8 : fail==19 ? 0xe8 : fail==18 && starts>1 ? 0xb8 : 0xa8;
        case 0xc5100: return pin;
        case 0xc5104: case 0xc5120: return 0;
        case 0xc5110: return fail==9 ? 1 : 0;
        case 0xc5108: {
            if (busy) return 0x8000;
            if (!owned) { ++locks; owned=true; return 0; }
            if (nack) return 0x8400;
            if (stuck) return 0x8200;
            if (segmentPending || (!left && pos)) return 0xc200;
            return left ? 0x8a00 : 0x8000;
        }
        case 0xc510c: {
            if (!owned || !left || pos+4>data.size()) { fault("unexpected GMBUS data read"); return 0; }
            uint32_t word=0;
            memcpy(&word,&data[pos],4);
            pos+=4; left-=4;
            if (fail==10 && starts==2 && !left) connected=false;
            if (fail==11 && starts==3 && !left) edge=true; // HPD high again before next read
            return word;
        }
        default: fault("unexpected DDC register"); return 0;
        }
    }
    void write(uint32_t o,uint32_t v) {
        ++writes;
        if (!admitted || !owned || busy) fault("unowned GMBUS write");
        switch(o) {
        case 0xc5100:
            if (v && v!=2) fault("wrong DDC pin");
            if (v) ++selected;
            pin=v;
            break;
        case 0xc5108:
            if (v!=0x8000 || pin || segmentPending || left || pos) fault("bad GMBUS release");
            owned=false; ++releases;
            break;
        case 0xc510c:
            if (!pin || !v || v>3 || pos || segment) fault("unexpected segment pointer");
            segment=v;
            break;
        case 0xc5104:
            if (!pin) fault("command without pin");
            if (v==0x48000000) {
                ++stops;
                if (!pos && !left && !segmentPending) fault("STOP without active transfer");
                pos=left=segment=0; segmentPending=stuck=false;
            } else if (v==0x80000000 && nack) { nack=false; segment=0; }
            else if (!v && !nack) break;
            else if (v==0x42010060 && segment && !segmentPending) {
                ++segments; segmentPending=true;
                if (fail==12) connected=false;
            } else if ((v & ~0x8000u)==0x468000a1 && !left && !pos && segmentPending==bool(segment)) {
                pos=segment*256+((v>>8)&128);
                blocks.push_back(pos/128);
                ++starts; segmentPending=false;
                if (fail==13 && starts==2) { nack=true; pos=0; break; }
                if (fail==14 && starts==1) stuck=true;
                if (fail==15 && starts>4 && !pos) { ++data[9]; checksum(0); }
                if (fail==16 && starts>4 && pos==384) { ++data[390]; checksum(3); }
                left=128;
            } else fault(str("unsafe GMBUS command %08x",v));
            break;
        default: fault("write outside GMBUS including global IRQ state");
        }
    }
};
