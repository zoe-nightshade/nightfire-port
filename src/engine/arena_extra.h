#pragma once

#include <cstdint>

struct _VECTOR;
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

}
