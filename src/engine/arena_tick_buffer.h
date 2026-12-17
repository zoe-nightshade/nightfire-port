#pragma once

#include "engine/input.h"
#include "engine/solo_arena.h"

namespace nf::solo_arena {

// Guarda os comandos dos participantes da partida. A ordem de chegada não muda a ordem dos ticks.
class ArenaTickBuffer {
public:
    enum class Submit { Accepted, Duplicate, Conflict, OutsideWindow, InactiveSlot };
    static constexpr uint32_t kCapacity = 128;

    void reset(uint32_t first_tick, unsigned human_slots) {
        for (auto& frame : frames_) frame.received = 0;
        next_ = first_tick;
        required_ = human_slots & kHumanMask;
    }

    Submit submit(uint32_t tick, int slot, const PlayerTickInput& input) {
        const unsigned bit = slot_bit(slot);
        if ((required_ & bit) == 0) return Submit::InactiveSlot;
        if (tick - next_ >= kCapacity) return Submit::OutsideWindow;
        auto& frame = frames_[tick % kCapacity];
        if ((frame.received & bit) != 0) {
            return frame.input[slot] == input ? Submit::Duplicate : Submit::Conflict;
        }
        frame.input[slot] = input;
        frame.received |= bit;
        return Submit::Accepted;
    }

    bool ready(uint32_t tick) const {
        return required_ != 0 && tick == next_ && frames_[tick % kCapacity].received == required_;
    }

    const PlayerTickInput* input_at(uint32_t tick, int slot) const {
        if (tick - next_ >= kCapacity) return nullptr;
        const auto& frame = frames_[tick % kCapacity];
        return (frame.received & slot_bit(slot)) ? &frame.input[slot] : nullptr;
    }

    bool take(uint32_t tick, TickInputs& output) {
        if (!ready(tick)) return false;
        auto& frame = frames_[tick % kCapacity];
        output = {};
        for (int slot = 0; slot < kMaxHumans; ++slot) {
            if ((required_ & slot_bit(slot)) != 0) output[slot] = frame.input[slot];
        }
        frame.received = 0;
        ++next_;
        return true;
    }

private:
    struct Frame {
        unsigned received = 0;
        TickInputs input;
    };
    std::array<Frame, kCapacity> frames_;
    uint32_t next_ = 0;
    unsigned required_ = 0;
};

}  // namespace nf::solo_arena
