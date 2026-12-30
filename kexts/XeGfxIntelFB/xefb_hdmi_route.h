// SPDX-License-Identifier: BSD-2-Clause AND BSD-3-Clause
// Read-only HDA evidence for an independently mapped display pin.
// Based on the WhateverXe-Enhanced E5 route contract. Reference revisions
// and notices are in licenses/XeGfx-HDMI-references.txt.
#pragma once
#include "xefb_hdmi_audio.h"

namespace XeHDMI { namespace Audio {
struct Pin {
    Ticket key;
    uint64_t controller;
    uint32_t codec;
    unsigned address, ddi, transcoder, pin;
    Layout layout;
    unsigned capacity;
};

struct Nodes {
    unsigned first=0, end=0;
    bool contains(unsigned node) const { return node>=first && node<end; }
    bool parse(uint32_t response) {
        first=(response>>16)&255;
        end=first+(response&255);
        return !(response&0xff00ff00u) && first && end>first && end<=128;
    }
};

// Reader is supplied by the owner of an already live connector and codec.
// No scanning other addresses, writing verbs, guessing from ELD or inferring
// the physical pin from the DDI. Reject partial evidence, including a change
// to the converter selection during the query.
template<class Reader> Witness discover(const Session &s, Pin p, Reader &io) {
    auto owns=[&] { return s.serves(p.key,p.transcoder) && s.eld(p.key) && io.owns(p); };
    if (!p.controller || p.address>=15 || p.ddi!=1 || p.transcoder>=3 ||
        (p.codec>>8)!=0x808628 || !uint8_t(p.codec) || !p.pin || p.pin>127 ||
        !owns()) return {};
    auto read=[&](unsigned node, unsigned verb, unsigned arg, uint32_t &value) {
        return owns() && io.get(p,node,verb,arg,value) && owns() && value!=~0u;
    };
    auto param=[&](unsigned node, unsigned index, uint32_t &value) {
        return read(node,0xf00,index,value);
    };

    Nodes groups, widgets;
    uint32_t value=0;
    if (!param(0,0,value) || value!=p.codec || !param(0,4,value) || !groups.parse(value) ||
        groups.contains(p.pin)) return {};
    unsigned parent=0;
    for (unsigned g=groups.first; g<groups.end; ++g) {
        if (!param(g,5,value)) return {};
        if ((value&255)!=1) continue; // only audio function groups
        Nodes range;
        if (!param(g,4,value) || !range.parse(value) || range.first<groups.end) return {};
        if (range.contains(p.pin)) {
            if (parent) return {};
            parent=g;
            widgets=range;
        }
    }
    // Widget 4 = pin complex. Require digital, a connection list and an
    // output capable of HDMI. A DP-only pin is a different transport.
    uint32_t caps=0, length=0;
    if (!parent || !param(p.pin,9,value) || (value&0xf00300)!=0x400300 ||
        !param(p.pin,12,caps) || (caps&0x90)!=0x90 ||
        !param(p.pin,14,length) || length>255 || !(length&127)) return {};

    // Connection list lengths count encoded entries. GET_CONNECT_SEL
    // indexes the expanded list. Long entries carry a 15-bit node field.
    const unsigned width=(length&128)?16:8, perWord=32/width, flag=1u<<(width-1);
    uint8_t nodes[127]={};
    bool seen[128]={};
    unsigned used=0, last=0;
    for (unsigned i=0; i<(length&127); ++i) {
        if (i%perWord==0 && !read(p.pin,0xf02,i,value)) return {};
        const unsigned entry=value>>((i%perWord)*width);
        const unsigned node=entry&(flag-1);
        if (!widgets.contains(node)) return {};
        const bool range=(entry&flag)!=0;
        if (range && (!last || last>=node)) return {};
        for (unsigned id=range?last+1:node; id<=node; ++id) {
            if (used>=sizeof nodes || id==p.pin || seen[id]) return {};
            nodes[used++]=uint8_t(id);
            seen[id]=true;
        }
        last=node;
    }
    uint32_t selection=0;
    if (!used || (used>1 && (!read(p.pin,0xf01,0,selection) || selection>=used))) return {};
    const unsigned converter=nodes[selection];
    // Output converter, digital and stereo. Inherit PCM *and* formats
    // from the verified parent only when FORMAT_OVRD is clear.
    if (!param(converter,9,value) || (value&0xf00201)!=0x201) return {};
    const unsigned formatsNode=(value&0x10)?converter:parent;
    uint32_t pcm=0, formats=0;
    if (!param(formatsNode,10,pcm) || !param(formatsNode,11,formats)) return {};
    if (used>1 && (!read(p.pin,0xf01,0,value) || value!=selection)) return {};

    Endpoint id{p.key,p.controller,p.codec,p.address,p.ddi,p.transcoder,p.pin,converter};
    Witness w{id,true,true,caps,converter,true,true,pcm,formats,p.layout,p.capacity};
    return owns() && admit(id,&w,1) ? w : Witness{};
}
}} // namespace XeHDMI::Audio
