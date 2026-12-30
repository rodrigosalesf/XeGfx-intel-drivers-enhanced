// SPDX-License-Identifier: BSD-2-Clause
// One externally serialized connector. The backend owns the cable epoch,
// power and DDC serialization. Every operation must check the ticket again
// under that ownership before doing I/O. See licenses/XeGfx-HDMI-references.txt.
#pragma once
#include "xefb_hdmi_link.h"
#include "xefb_hdmi_eld.h"

namespace XeHDMI {
struct Ticket {
    uint64_t connector = 0, generation = 0;
    bool valid() const { return connector && generation; }
    bool operator==(Ticket other) const {
        return connector == other.connector && generation == other.generation;
    }
};
enum class Event { Plug, Unplug, Mode, Suspend, Resume };
enum class ChangeResult { Rejected, Lost, Changed, Unchanged, Restored, RestoreFailed };
inline bool success(ChangeResult r) { return r == ChangeResult::Changed || r == ChangeResult::Unchanged; }
struct Observed {
    unsigned ddi, transcoder, clockKHz, vic, h, ht, v, vt, bpc;
    XePacket::RgbRange rgb;
    bool hpd, scrambling, ratio40;
};

// SCDC TMDS_CONFIG. The adapter validates ownership inside each operation.
// A failed transfer may already have changed the sink. Restore only our
// two bits if they still contain our value, preserving independent changes.
struct SinkChange {
    uint8_t original=0, requested=0;
    bool written=false;

    template<class Bus> static bool read(Bus &bus, Ticket t, uint8_t &v) {
        return bus.owns(t) && bus.read(t,0x54,0x20,v) && bus.owns(t);
    }
    template<class Bus> static bool apply(Bus &bus, Ticket t, uint8_t v) {
        uint8_t actual=0;
        return bus.owns(t) && bus.write(t,0x54,0x20,v) && read(bus,t,actual) && actual==v;
    }
    template<class Bus> ChangeResult restore(Bus &bus, Ticket t) const {
        if (!written) return ChangeResult::Rejected;
        uint8_t actual=0;
        if (read(bus,t,actual)) {
            if ((actual&3)==original) return ChangeResult::Restored;
            if ((actual&3)==requested && apply(bus,t,uint8_t((actual&~3u)|original)))
                return ChangeResult::Restored;
        }
        return bus.owns(t) ? ChangeResult::RestoreFailed : ChangeResult::Lost;
    }
    template<class Bus> ChangeResult configure(Bus &bus, Ticket t, uint8_t bits) {
        if (!t.valid() || (bits!=3 && bits!=0) || written) return ChangeResult::Rejected;
        uint8_t before=0;
        if (!read(bus,t,before)) return bus.owns(t) ? ChangeResult::Rejected : ChangeResult::Lost;
        original=before&3;
        requested=bits;
        if (original==bits) return ChangeResult::Unchanged;
        written=true;
        if (apply(bus,t,uint8_t((before&~3u)|bits))) return ChangeResult::Changed;
        return restore(bus,t);
    }
};

class Session {
    enum class State { Absent, Probe, Prepared, AwaitSignal, Active, Sleeping, Failed, Exhausted };
    Ticket current_;
    State state_ = State::Absent;
    LinkPlan plan_;
    XeEld::Data eld_;
    SinkChange sink_;
    unsigned transcoder_=0;

    void clear(State next) {
        state_ = next;
        plan_ = {};
        eld_ = {};
        sink_ = {};
        transcoder_ = 0;
    }
    bool in(Ticket t, State state) const {
        return t.valid() && t == current_ && state_ == state;
    }
public:
    explicit Session(uint64_t connector) : current_{connector,0} {}
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

    Ticket change(Event e) {
        if (!current_.connector || state_ == State::Exhausted) return {};
        State next;
        switch (e) {
        case Event::Mode:
            if (state_ == State::Absent || state_ == State::Sleeping) return {};
            next = State::Probe;
            break;
        case Event::Plug:
            if (state_ == State::Sleeping) return {};
            next = State::Probe;
            break;
        case Event::Unplug:
            next = state_ == State::Sleeping ? State::Sleeping : State::Absent;
            break;
        case Event::Suspend:
            next = State::Sleeping;
            break;
        case Event::Resume:
            if (state_ != State::Sleeping) return {};
            next = State::Probe;
            break;
        default:
            return {};
        }
        if (++current_.generation == 0) { clear(State::Exhausted); return {}; }
        clear(next);
        return next == State::Probe ? current_ : Ticket{};
    }

    // Consume exactly one complete read for this generation. Do not keep
    // an EDID pointer into another owner's scratch buffer.
    bool accept(Ticket t, const Source &source, const uint8_t *edid, unsigned n) {
        if (!in(t,State::Probe)) return false;
        plan_ = plan(source,edid,n);
        if (!plan_.ready()) { clear(State::Failed); return false; }
        XeEld::forStream(edid,n,eld_);
        state_ = State::Prepared;
        return true;
    }
    const LinkPlan *pending(Ticket t) const {
        return in(t,State::Prepared) || in(t,State::AwaitSignal) ? &plan_ : nullptr;
    }
    template<class Bus> ChangeResult configure(Ticket t, Bus &bus) {
        if (!in(t,State::Prepared)) return ChangeResult::Rejected;
        ChangeResult r = ChangeResult::Lost;
        if (bus.owns(t)) r = plan_.useScdc ? sink_.configure(bus,t,plan_.scdc) : ChangeResult::Unchanged;
        if (!in(t,State::Prepared)) return ChangeResult::Lost;
        if (success(r)) state_ = State::AwaitSignal;
        else clear(State::Failed);
        return r;
    }
    // Only the display owner may supply independent source and sink
    // readback. A committed SCDC register is not a live link.
    template<class Bus> ChangeResult confirm(Ticket t, Bus &bus, const Observed &o) {
        if (!in(t,State::AwaitSignal)) return ChangeResult::Rejected;
        if (!o.hpd || !bus.owns(t)) {
            clear(State::Failed);
            return ChangeResult::Lost;
        }
        const auto &m=plan_.mode;
        if (o.ddi!=1 || o.transcoder>=3 || o.clockKHz!=m.khz || o.vic!=m.vic ||
            o.h!=m.h || o.ht!=m.ht || o.v!=m.v || o.vt!=m.vt ||
            o.bpc!=8 || o.rgb!=plan_.rgb || o.scrambling!=bool(plan_.scdc&1) ||
            o.ratio40!=bool(plan_.scdc&2)) {
            const auto r=sink_.restore(bus,t);
            if (!in(t,State::AwaitSignal)) return ChangeResult::Lost;
            clear(State::Failed);
            return r;
        }
        transcoder_=o.transcoder;
        state_=State::Active;
        return ChangeResult::Changed;
    }
    bool serves(Ticket t, unsigned transcoder) const {
        return in(t,State::Active) && transcoder_==transcoder;
    }
    const LinkPlan *active(Ticket t) const { return in(t,State::Active) ? &plan_ : nullptr; }
    const XeEld::Data *eld(Ticket t) const { return active(t) && eld_.len ? &eld_ : nullptr; }
};
} // namespace XeHDMI
