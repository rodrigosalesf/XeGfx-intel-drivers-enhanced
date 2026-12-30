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
    unsigned ddi, clockKHz, vic;
    bool hpd, scrambling, ratio40;
};

// SCDC TMDS_CONFIG, not the source PLL. Keep the other bits untouched.
// If the cable changes, even a compensating write would target a new sink.
template<class Bus> ChangeResult configureSink(Bus &bus, Ticket key, uint8_t bits) {
    if (!key.valid() || (bits != 3 && bits != 0)) return ChangeResult::Rejected;
    constexpr unsigned address = 0x54, reg = 0x20;
    auto read = [&](uint8_t &v) {
        return bus.owns(key) && bus.read(key,address,reg,v) && bus.owns(key);
    };
    auto write = [&](uint8_t v) {
        return bus.owns(key) && bus.write(key,address,reg,v) && bus.owns(key);
    };
    uint8_t before = 0, actual = 0;
    if (!read(before)) return bus.owns(key) ? ChangeResult::Rejected : ChangeResult::Lost;
    const uint8_t desired = uint8_t((before & ~3u) | bits);
    if (before == desired) return ChangeResult::Unchanged;
    if (write(desired) && read(actual) && actual == desired) return ChangeResult::Changed;

    // The write may have reached the sink even on a transport error.
    // Re-read first to avoid clobbering a change to unrelated bits.
    if (read(actual)) {
        if ((actual & 3) == (before & 3)) return ChangeResult::Restored;
        if ((actual & 3) == bits) {
            const uint8_t restore = uint8_t((actual & ~3u) | (before & 3));
            if (write(restore) && read(actual) && actual == restore) return ChangeResult::Restored;
        }
    }
    return bus.owns(key) ? ChangeResult::RestoreFailed : ChangeResult::Lost;
}

class Session {
    enum class State { Absent, Probe, Prepared, AwaitSignal, Active, Sleeping, Failed, Exhausted };
    Ticket current_;
    State state_ = State::Absent;
    LinkPlan plan_;
    XeEld::Data eld_;

    void clear(State next) {
        state_ = next;
        plan_ = {};
        eld_ = {};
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
        if (bus.owns(t)) r = plan_.useScdc ? configureSink(bus,t,plan_.scdc) : ChangeResult::Unchanged;
        if (!in(t,State::Prepared)) return ChangeResult::Lost;
        if (success(r)) state_ = State::AwaitSignal;
        else clear(State::Failed);
        return r;
    }
    // Only the display owner may supply independent source and sink
    // readback. A committed SCDC register is not a live link.
    bool confirm(Ticket t, const Observed &o) {
        if (!in(t,State::AwaitSignal)) return false;
        if (!o.hpd || o.ddi != 1 || o.clockKHz != plan_.mode.khz || o.vic != plan_.mode.vic ||
            o.scrambling != bool(plan_.scdc & 1) || o.ratio40 != bool(plan_.scdc & 2)) {
            clear(State::Failed);
            return false;
        }
        state_ = State::Active;
        return true;
    }
    const LinkPlan *active(Ticket t) const { return in(t,State::Active) ? &plan_ : nullptr; }
    const XeEld::Data *eld(Ticket t) const { return active(t) && eld_.len ? &eld_ : nullptr; }
};
} // namespace XeHDMI
