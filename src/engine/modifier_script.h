#pragma once
// Stateless Lua callbacks. The only persistent state is four finite float values per participant.
#include <array>
#include <cstdint>
#include <string>

namespace nf::modifiers {
enum class Event { Jump, Land, Action, Teleported, Explosion, Count };
using State = std::array<float, 4>;
struct Context {
    float ticks = 0, health = 0, vertical_velocity = 0;
    int jump = 0, ground_bits = 0, weapon = 0;
    bool grounded = false, pressed = false, immediate = false, eligible = false, initiator = false;
};
struct Script {
    std::string source;
    uint32_t events = 0;
};
Script load_script(std::string source);
// Returns zero if no callback exists. Throws on a bad script or result. State is committed only on success.
float invoke(const Script& script, Event event, const Context& context, State& state);
}
