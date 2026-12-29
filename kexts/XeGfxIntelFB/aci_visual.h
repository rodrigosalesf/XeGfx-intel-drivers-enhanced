// ACI-R1, BSD-2-Clause. Serialized by the framebuffer flip lock. No power
// transitions, link negotiation, waits, allocation or I/O outside pipe A.
#pragma once
#include "xifb_visual.h"
namespace xifb_visual {
enum State : uint8_t { Disabled, Unqualified, Pending, Gated, Refused, Applied, Mismatch };
inline const char *stateName(State s) {
    switch (s) {
    case Unqualified: return "unqualified"; case Pending: return "waiting";
    case Gated: return "gate"; case Refused: return "refused";
    case Applied: return "applied"; case Mismatch: return "mismatch";
    default: return "off";
    }
}
struct VisualPolicy {
    State state=Disabled;
    const char *reason="off";
    bool owns=false, blocked=false;
    uint32_t before=0, live=0, planned=0, applied=0, checks=0, changes=0, writes=0, faults=0, reapply=0;
    uint32_t conf=0, func=0, msa=0, restores=0;
    void status(State s, const char *why) { state=s; reason=why; }
    template<class IO> void step(IO &io, Profile p, bool target, bool ready, bool enable, bool colourWillArm) {
        ++checks;
        if (!target) return status(Unqualified,"hardware-or-panel");
        if (p==Profile::Off) return status(Disabled,"profile");
        if (!enable && !owns) { blocked=false; return status(Disabled,"off"); }
        if (enable && blocked) return status(Mismatch,"readback");
        if (!ready) return status(Pending,"power-or-hold");
        conf=io.rd(0x70008);
        if (conf==~0u || (conf&0xc0000000u)!=0xc0000000u) return status(Gated,"pipe");
        func=io.rd(kTransDdiFuncCtl);
        if (!transcoderIsDpSst6bpc(func) || ((func>>27)&15u)!=1u) return status(Gated,"stream");
        msa=io.rd(kTransMsaMisc);
        if (!msaIs6bpc(msa) || (msa&6u)) return status(Gated,"msa");
        live=io.rd(kPipeMisc);
        const Plan plan=planPipeMisc(live,p);
        if (!plan.applicable) return status(Refused,plan.why);
        planned=enable ? plan.target : ((live&~plan.mask)|(before&plan.mask));
        const bool write=planned!=live;
        const uint32_t surf=write&&!colourWillArm ? io.rd(0x7019c) : 0u;
        if (surf==~0u) return status(Gated,"plane");
        if (!owns) { before=live; owns=true; }
        else if (enable) ++reapply;
        if (write) {
            ++changes;
            io.wr(kPipeMisc,planned);
            if (!colourWillArm) io.wr(0x7019c,surf);
            live=io.rd(kPipeMisc);
            if (live!=planned) { ++faults; blocked=true; applied=live; return status(Mismatch,"readback"); }
            ++writes;
        }
        applied=live;
        if (!enable) { owns=false; blocked=false; ++restores; return status(Disabled,"restored"); }
        status(Applied,"ok");
    }
};
}
