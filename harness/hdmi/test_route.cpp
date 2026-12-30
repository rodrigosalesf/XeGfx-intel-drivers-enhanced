// SPDX-License-Identifier: BSD-2-Clause
#include "sinks.h"
#include "xefb_hdmi_route.h"
using namespace XeHDMI;
using namespace XeHDMI::Audio;

// Realistic small HDA tree. Group 1 owns NIDs 2..9. HDMI pin 6 selects
// converter 4 from the short range [2,3,4]. No live codec transport.
struct Reader {
    Ticket key;
    unsigned calls=0, fail=0, revoke=0, invalid=0, selectReads=0, pcmOwner=0;
    unsigned vendor=0x8086281c, root=0x10001, type=1, children=0x20008;
    unsigned pinCaps=0x90, pinWidget=0x400300, converter=0x201;
    unsigned length=2, words[2]={0x8402,0}, selected=2, pcm=0x20040, formats=1;
    bool lost=false, move=false;
    bool owns(const Pin &p) const { return !lost && key==p.key; }
    bool get(const Pin &p, unsigned node, unsigned verb, unsigned arg, uint32_t &out) {
        check(owns(p) && p.controller==71 && p.address==2 && p.pin==6,"query bound to endpoint");
        if (++calls==fail) return false;
        if (calls==revoke) lost=true;
        if (calls==invalid) { out=~0u; return true; }
        if (verb==0xf02 && node==6 && (arg==0 || arg==4 || arg==2)) out=words[arg?1:0];
        else if (verb==0xf01 && node==6 && !arg) out=selected+(++selectReads>1 && move);
        else if (verb!=0xf00) return false;
        else if (node==0 && !arg) out=vendor;
        else if (node==0 && arg==4) out=root;
        else if (node==1 && arg==5) out=type;
        else if (node==1 && arg==4) out=children;
        else if (node==6 && arg==9) out=pinWidget;
        else if (node==6 && arg==12) out=pinCaps;
        else if (node==6 && arg==14) out=length;
        else if (node==4 && arg==9) out=converter;
        else if ((node==1 || node==4) && (arg==10 || arg==11)) {
            pcmOwner=node;
            out=arg==10?pcm:formats;
        } else return false;
        return true;
    }
};

int main() {
    Session session(51);
    Sink a;
    uhd(a);
    const auto key=session.change(Event::Plug);
    const Pin pin{key,71,0x8086281c,2,1,1,6,Layout::Full14,32};
    Reader r{key};
    Bus link{key};
    auto scan=[&]{ return discover(session,pin,r); };
    check(!scan().live && !r.calls,"no HDA access until link and audio evidence");
    check(session.accept(key,source(),a.b,256) && success(session.configure(key,link)) &&
          success(session.confirm(key,link,signalFor(97))),"selected display");
    auto w=scan();
    const auto total=r.calls;
    check(w.live && w.id.converter==4 && w.selected==4 && r.pcmOwner==1 &&
          prepare(session,w.id,&w,1).ready(),"inherited format reaches audio preparation");
    check(total>=13 && total<=20,"bounded query count");
    for(unsigned i=1;i<=total;++i) {
        r=Reader{key}; r.fail=i;
        check(!scan().live && r.calls==i,"failed evidence stops discovery");
        r=Reader{key}; r.revoke=i;
        check(!scan().owned && r.calls==i,"no query on stale generation");
        r=Reader{key}; r.invalid=i;
        check(!scan().live && r.calls==i,"all-ones read is never evidence");
    }
    r=Reader{key}; r.length=0x82; r.words[0]=0x80040002; r.converter|=0x10;
    check(scan().id.converter==4 && r.pcmOwner==4,"long range and explicit widget override");
    r=Reader{key}; r.length=5; r.words[0]=0x07050302; r.words[1]=4; r.selected=4;
    check(scan().live,"fifth short entry uses next response");
    r=Reader{key}; r.length=0x83; r.words[0]=0x00030002; r.words[1]=4;
    check(scan().live,"third long entry uses next response");
    r=Reader{key}; r.length=1; r.words[0]=4;
    check(scan().live && !r.selectReads,"sole converter requires no selector");
    r=Reader{key};
    auto reject=[&](const char *what) {
        auto bad=scan();
        check(!bad.live && !bad.owned && !bad.id.key.valid() && !bad.pcm && !bad.selected,what);
        r=Reader{key};
    };
    r.vendor++; reject("different codec");
    r.root=0x7f0002; reject("invalid group range");
    r.type=2; reject("modem group");
    r.children=0x30003; reject("group does not own the pin");
    r.children=0x30006; reject("unselected converter outside the group");
    r.pinWidget=0x400100; reject("analog pin");
    r.pinWidget=0x400200; reject("pin without connection list");
    r.pinCaps=0x1000010; reject("DP-only pin");
    r.length=0; reject("empty list");
    r.length=0x102; reject("invalid length");
    r.words[0]=0x0482; reject("range without start");
    r.words[0]=0x8204; reject("descending range");
    r.words[0]=0x0404; reject("duplicated node");
    r.words[0]=0x8401; reject("group is not a widget");
    r.words[0]=0x8602; reject("pin points to itself");
    r.words[0]=0x04; reject("node zero in list");
    r.length=0x82; r.words[0]=0x01040002; reject("long entry outside HDA node space");
    r.selected=3; reject("unresolved selector");
    r.move=true; reject("selection changed during the read");
    r.converter=0x200; reject("mono converter");
    r.converter=0x100201; reject("input converter");
    r.converter=1; reject("analog converter");
    r.formats=2; reject("PCM unavailable");
    r.pcm=0x20020; reject("48 kHz unavailable");
    r.pcm=0x40040; reject("16 bits unavailable");
    auto other=pin;
    other.transcoder=2;
    check(!discover(session,other,r).live && !r.calls,"no codec traffic on another display pipe");
    other=pin;
    other.address=15;
    check(!discover(session,other,r).live && !r.calls,"never scan a broadcast address");
    session.change(Event::Suspend);
    check(!scan().live && !r.calls,"suspended connection cannot be queried");
    std::printf("HDMI route: %u checks, %u failures\n",checks,failures);
    return failures?1:0;
}
