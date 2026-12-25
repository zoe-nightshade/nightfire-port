#pragma once

#include <cstdint>

struct _VECTOR;
struct HITDATA_tag;
struct obj_tag;

namespace nf::arena_extra {

constexpr float kMinY = 26.5f;
constexpr float kMaxY = 31.9f;

bool enabled();
bool covers(const _VECTOR& p);

void reset();
void setup();
bool activate(obj_tag* player);
void update(obj_tag* player);
bool flag(int slot);
bool touches(obj_tag* from, float dist, const HITDATA_tag* hits);

constexpr float kLinkRange = 15.0f;
void link(obj_tag* source, const _VECTOR& at);

struct Step {
    float time = 0.0f;
    bool used = false;
    bool soft = false;
};
const Step& step(int slot);
bool advance(obj_tag* player, const _VECTOR& gravity);
bool settle(obj_tag* player, bool now);
bool shift(obj_tag* player);

bool loose(const obj_tag* obj);
bool relink(obj_tag* obj);
void gather(obj_tag* obj);
bool wide(int viewer);

}
