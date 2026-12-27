#include "engine/modifier_script.h"

#include <cmath>
#include <cstdlib>
#include <memory>
#include <stdexcept>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace nf::modifiers {
namespace {
constexpr std::array names{"jump", "land", "action", "teleported", "explosion"};
constexpr size_t kMemoryLimit = 256 * 1024;
constexpr int kInstructionLimit = 20000;

struct Invocation {
    size_t memory = 0;
    const Script* script;
    Event event;
    const Context* context;
    State state{};
    float result = 0;
    uint32_t events = 0;
};

void* allocate(void* user, void* ptr, size_t old_size, size_t size) {
    auto& call = *static_cast<Invocation*>(user);
    if (!ptr) old_size = 0;
    if (!size) {
        std::free(ptr);
        call.memory -= old_size;
        return nullptr;
    }
    if (size > kMemoryLimit - (call.memory - old_size)) return nullptr;
    void* next = std::realloc(ptr, size);
    if (next) call.memory = call.memory - old_size + size;
    return next;
}
void limit(lua_State* lua, lua_Debug*) { luaL_error(lua, "modifier instruction limit exceeded"); }
void field(lua_State* lua, const char* name, float value) {
    lua_pushnumber(lua, value);
    lua_setfield(lua, -2, name);
}
void flag(lua_State* lua, const char* name, bool value) {
    lua_pushboolean(lua, value);
    lua_setfield(lua, -2, name);
}
float finite(lua_State* lua, int index) {
    if (lua_type(lua, index) != LUA_TNUMBER) luaL_error(lua, "modifier result/state must be a number");
    const float value = float(lua_tonumber(lua, index));
    if (!std::isfinite(value)) luaL_error(lua, "modifier result/state must be finite");
    return value;
}

// All allocating Lua API calls are underneath a protected call. No Lua libraries are opened,
// and a fresh environment is created for every event. Scripts cannot retain hidden mutable state.
int run(lua_State* lua) {
    auto& call = **static_cast<Invocation**>(lua_getextraspace(lua));
    lua_sethook(lua, limit, LUA_MASKCOUNT, kInstructionLimit);
    const auto& source = call.script->source;
    if (luaL_loadbufferx(lua, source.data(), source.size(), "@modifier", "t") != LUA_OK) return lua_error(lua);
    lua_call(lua, 0, 1);
    if (lua_type(lua, -1) != LUA_TTABLE) return luaL_error(lua, "modifier must return a table of callbacks");
    if (call.event == Event::Count) {
        for (size_t i = 0; i < names.size(); ++i) {
            lua_getfield(lua, -1, names[i]);
            if (lua_isfunction(lua, -1)) call.events |= 1u << i;
            else if (!lua_isnil(lua, -1)) return luaL_error(lua, "modifier callback must be a function");
            lua_pop(lua, 1);
        }
        if (!call.events) return luaL_error(lua, "modifier has no supported callbacks");
        return 0;
    }
    lua_getfield(lua, -1, names[size_t(call.event)]);
    if (!lua_isfunction(lua, -1)) return luaL_error(lua, "missing modifier callback");
    // Keep the state table on the stack across the callback so its explicit changes can be read back.
    lua_createtable(lua, int(call.state.size()), 0);
    for (size_t i = 0; i < call.state.size(); ++i) {
        lua_pushnumber(lua, call.state[i]);
        lua_rawseti(lua, -2, lua_Integer(i + 1));
    }
    lua_insert(lua, -2);
    lua_createtable(lua, 0, 11);
    const auto& p = *call.context;
    field(lua, "ticks", p.ticks);
    field(lua, "health", p.health);
    field(lua, "vertical_velocity", p.vertical_velocity);
    field(lua, "jump", float(p.jump));
    field(lua, "ground_bits", float(p.ground_bits));
    field(lua, "weapon", float(p.weapon));
    flag(lua, "grounded", p.grounded);
    flag(lua, "pressed", p.pressed);
    flag(lua, "immediate", p.immediate);
    flag(lua, "eligible", p.eligible);
    flag(lua, "initiator", p.initiator);
    lua_pushvalue(lua, -3);  // state table
    lua_call(lua, 2, 1);
    call.result = lua_isnil(lua, -1) ? 0 : finite(lua, -1);
    if (call.result < 0 || call.result > 200) return luaL_error(lua, "modifier result out of range");
    lua_pop(lua, 1);
    for (size_t i = 0; i < call.state.size(); ++i) {
        lua_rawgeti(lua, -1, lua_Integer(i + 1));
        call.state[i] = finite(lua, -1);
        lua_pop(lua, 1);
    }
    return 0;
}

void execute(Invocation& call) {
    std::unique_ptr<lua_State, decltype(&lua_close)> lua(lua_newstate(allocate, &call), lua_close);
    if (!lua) throw std::runtime_error("Cannot create modifier Lua state");
    *static_cast<Invocation**>(lua_getextraspace(lua.get())) = &call;
    lua_pushcfunction(lua.get(), run);
    if (lua_pcall(lua.get(), 0, 0, 0) != LUA_OK) {
        const char* error = lua_tostring(lua.get(), -1);
        throw std::runtime_error(error ? error : "Modifier script failed");
    }
}
}

Script load_script(std::string source) {
    Script script{std::move(source)};
    Invocation call{.script = &script, .event = Event::Count, .context = nullptr};
    execute(call);
    script.events = call.events;
    return script;
}

float invoke(const Script& script, Event event, const Context& context, State& state) {
    if ((script.events & (1u << unsigned(event))) == 0) return 0;
    Invocation call{.script = &script, .event = event, .context = &context, .state = state};
    execute(call);
    state = call.state;
    return call.result;
}
}
