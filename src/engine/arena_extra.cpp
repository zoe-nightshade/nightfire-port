#include "engine/arena_extra.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

#include "engine/anim.h"
#include "engine/build.h"
#include "engine/bullet.h"
#include "engine/collide.h"
#include "engine/gameflow.h"
#include "engine/gamestate.h"
#include "engine/hashtable.h"
#include "engine/input.h"
#include "engine/memory.h"
#include "engine/object.h"
#include "engine/objects.h"
#include "engine/parsemap.h"
#include "engine/pickup.h"
#include "engine/player.h"
#include "engine/player_weapon.h"
#include "engine/resetmap.h"
#include "engine/solo_arena.h"
#include "engine/sound.h"
#include "engine/vecmath.h"
#include "platform/input_bindings.h"

namespace nf::arena_extra {

namespace {

struct Point {
    float x, z;
};
constexpr std::array<Point, 8> kPoints{{{122.4f, -159.3f}, {121.9f, -155.8f}, {122.6f, -151.2f}, {125.5f, -151.0f},
                                         {129.8f, -154.6f}, {130.6f, -156.0f}, {130.0f, -158.0f}, {128.5f, -159.3f}}};
constexpr Point kPointA{129.6f, -156.0f};
constexpr float kReachA = 1.3f;
constexpr float kReachB = 2.0f;
constexpr float kLowA = 32.0f, kHighA = 34.5f;
constexpr _VECTOR kPosA{128.5f, 30.2f, -156.0f, 0.0f};
constexpr _VECTOR kPosB{129.0f, 33.6f, -156.0f, 0.0f};
constexpr _VECTOR kItemAt{124.6f, 29.5f, -155.0f, 0.0f};
constexpr float kLimitY = 30.7f;
constexpr float kMargin = 0.5f;
constexpr float kRange = 3.0f;
constexpr int kItem = 0x2c;
constexpr uint16_t kItemDelay = 3;
constexpr float kClearRange = 25.0f;
constexpr int16_t kLinkClass = 0x2c;
constexpr float kStepWindow = 30.0f;
constexpr float kStepForce = 1.43f;
constexpr float kHip = 1.1f;        // obj_tag::pos acima do chão
constexpr float kFitRadius = 0.4f;
constexpr float kBack = 8.0f;
constexpr uint32_t kSolid = 0x20a;  // o que para uma bala

std::array<bool, solo_arena::kMaxHumans> flags{};
std::array<Step, solo_arena::kMaxHumans> steps{};

float square_distance(const _VECTOR& p, Point q) {
    const float dx = p.x - q.x, dz = p.z - q.z;
    return dx * dx + dz * dz;
}

float project(float& x, float& z) {
    const float x0 = x, z0 = z;
    for (int pass = 0; pass < 2; ++pass) {
        for (size_t i = 0; i < kPoints.size(); ++i) {
            const Point a = kPoints[i], b = kPoints[(i + 1) % kPoints.size()];
            const float ex = b.x - a.x, ez = b.z - a.z;
            const float side = ex * (z - a.z) - ez * (x - a.x);
            if (side <= 0.0f) continue;
            const float k = side / (ex * ex + ez * ez);
            x += ez * k;
            z -= ex * k;
        }
    }
    const float dx = x - x0, dz = z - z0;
    return std::sqrt(dx * dx + dz * dz);
}

int16_t rd_s16(const uint8_t* p) {
    int16_t v;
    std::memcpy(&v, p, 2);
    return v;
}

struct Triangle {
    _VECTOR v[3];
    _VECTOR normal;
    uint8_t surface;
};

std::vector<_VECTOR> clip(std::vector<_VECTOR> poly) {
    for (size_t i = 0; i < kPoints.size() && !poly.empty(); ++i) {
        const Point a = kPoints[i], b = kPoints[(i + 1) % kPoints.size()];
        const float ex = b.x - a.x, ez = b.z - a.z;
        const float limit = kMargin * std::sqrt(ex * ex + ez * ez);
        const auto side = [&](const _VECTOR& p) { return ex * (p.z - a.z) - ez * (p.x - a.x) - limit; };
        std::vector<_VECTOR> kept;
        for (size_t k = 0; k < poly.size(); ++k) {
            const _VECTOR& p = poly[k];
            const _VECTOR& q = poly[(k + 1) % poly.size()];
            const float sp = side(p), sq = side(q);
            if (sp <= 0.0f) kept.push_back(p);
            if ((sp < 0.0f && sq > 0.0f) || (sp > 0.0f && sq < 0.0f)) {
                const float t = sp / (sp - sq);
                kept.push_back({p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t, p.z + (q.z - p.z) * t, 0.0f});
            }
        }
        poly = std::move(kept);
    }
    return poly;
}

std::vector<Triangle> triangles(const colldata_tag& coll) {
    std::vector<Triangle> out;
    const auto* boxes = reinterpret_cast<const COLLBOX_tag*>(nf::raw(coll.boxes));
    const uint8_t* list = coll.list;
    for (int i = 0; i < coll.box_count; ++i) {
        const COLLBOX_tag& box = boxes[i];
        if (box.child_a >= 0) continue;
        const uint8_t* base = coll.head + uint32_t(box.verts) * 0x40;
        for (int t = box.child_b; t < box.tri_end; ++t) {
            uint16_t index[4];
            std::memcpy(index, list + size_t(t) * 8, sizeof(index));
            Triangle tri{};
            bool here = true;
            for (int k = 0; k < 3; ++k) {
                const uint8_t* v = base + uint32_t(index[k]) * 2;
                tri.v[k] = {float(rd_s16(v)) * box.scale + box.offset[0], float(rd_s16(v + 2)) * box.scale + box.offset[1],
                            float(rd_s16(v + 4)) * box.scale + box.offset[2], 0.0f};
                here = here && tri.v[k].x > 118.0f && tri.v[k].x < 134.0f && tri.v[k].z > -170.0f &&
                       tri.v[k].z < -141.0f && tri.v[k].y > 25.0f && tri.v[k].y < 30.6f;
            }
            const uint8_t* n = base + uint32_t(index[3]) * 2;
            const float ny = float(rd_s16(n + 2)) * (1.0f / 16384.0f);
            if (!here || ny > -0.2f) continue;
            tri.normal = {float(rd_s16(n)) * (-1.0f / 16384.0f), -ny, float(rd_s16(n + 4)) * (-1.0f / 16384.0f), 0.0f};
            tri.surface = coll.rest[t];
            const std::vector<_VECTOR> poly = clip({tri.v[0], tri.v[2], tri.v[1]});
            for (size_t k = 2; k < poly.size(); ++k) {
                Triangle piece = tri;
                piece.v[0] = poly[0];
                piece.v[1] = poly[k - 1];
                piece.v[2] = poly[k];
                int first = 0;
                for (int j = 1; j < 3; ++j) {
                    if (piece.v[j].x < piece.v[first].x) first = j;
                }
                std::rotate(piece.v, piece.v + first, piece.v + 3);
                out.push_back(piece);
            }
        }
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const Triangle& a, const Triangle& b) { return a.v[0].x < b.v[0].x; });
    return out;
}

bool build_cell(cel_tag* base) {
    if (base->glist == nullptr || base->glist->coll == nullptr) return false;
    const std::vector<Triangle> tris = triangles(*base->glist->coll);
    if (tris.empty()) return false;
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    for (const Triangle& t : tris) {
        for (const _VECTOR& v : t.v) {
            const float p[3] = {v.x, v.y, v.z};
            for (int k = 0; k < 3; ++k) {
                lo[k] = std::min(lo[k], p[k]);
                hi[k] = std::max(hi[k], p[k]);
            }
        }
    }
    const uint32_t count = uint32_t(tris.size());
    constexpr uint32_t kTriBytes = 3 * 6 + 10;
    const uint32_t head_bytes = (count * kTriBytes + 0x3f) & ~0x3fu;
    const uint32_t bytes = head_bytes + sizeof(COLLBOX_tag) + count * 8 + count;
    auto* data = static_cast<uint8_t*>(Mem_Malloc(bytes, 0x1a04, 0));
    auto* coll = static_cast<colldata_tag*>(Mem_Malloc(sizeof(colldata_tag), 0x1a04, 0));
    auto* glist = static_cast<celglist_tag*>(Mem_Malloc(sizeof(celglist_tag), 0x904, 0));
    if (data == nullptr || coll == nullptr || glist == nullptr) return false;
    std::memset(data, 0, bytes);
    std::memset(coll, 0, sizeof(*coll));
    std::memset(glist, 0, sizeof(*glist));

    COLLBOX_tag box{};
    float extent = 0.0f;
    for (int k = 0; k < 3; ++k) {
        box.min[k] = lo[k] - 0.01f;
        box.max[k] = hi[k] + 0.01f;
        box.offset[k] = (lo[k] + hi[k]) * 0.5f;
        extent = std::max(extent, (hi[k] - lo[k]) * 0.5f);
    }
    box.scale = extent / 32000.0f;
    box.child_a = int16_t(-0x7fff);
    box.tri_end = int16_t(count);
    uint8_t* const boxes = data + head_bytes;
    uint8_t* const list = boxes + sizeof(box);
    uint8_t* const surfaces = list + count * 8;
    std::memcpy(boxes, &box, sizeof(box));
    for (uint32_t t = 0; t < count; ++t) {
        const Triangle& tri = tris[t];
        uint8_t* const at = data + t * kTriBytes;
        uint16_t index[4];
        for (int k = 0; k < 3; ++k) {
            const float p[3] = {tri.v[k].x, tri.v[k].y, tri.v[k].z};
            int16_t q[3];
            for (int j = 0; j < 3; ++j) q[j] = int16_t(std::lround((p[j] - box.offset[j]) / box.scale));
            std::memcpy(at + k * 6, q, sizeof(q));
            index[k] = uint16_t((t * kTriBytes + uint32_t(k) * 6) / 2);
        }
        const int16_t n[3] = {int16_t(std::lround(tri.normal.x * 16384.0f)), int16_t(std::lround(tri.normal.y * 16384.0f)),
                              int16_t(std::lround(tri.normal.z * 16384.0f))};
        const float d = -(tri.normal.x * tri.v[0].x + tri.normal.y * tri.v[0].y + tri.normal.z * tri.v[0].z);
        std::memcpy(at + 18, n, sizeof(n));
        std::memcpy(at + 24, &d, sizeof(d));
        index[3] = uint16_t((t * kTriBytes + 18) / 2);
        std::memcpy(list + t * 8, index, sizeof(index));
        surfaces[t] = tri.surface;
    }
    coll->head = data;
    coll->boxes = boxes;
    coll->list = list;
    coll->rest = surfaces;
    coll->head_bytes = uint16_t(head_bytes);
    coll->box_count = 1;
    coll->list_count = uint16_t(count);

    const float half[3] = {(hi[0] - lo[0]) * 0.5f, (hi[1] - lo[1]) * 0.5f, (hi[2] - lo[2]) * 0.5f};
    glist->coll = coll;
    glist->sphere = {box.offset[0], box.offset[1], box.offset[2],
                     std::sqrt(half[0] * half[0] + half[1] * half[1] + half[2] * half[2])};
    glist->box_min = {box.min[0], box.min[1], box.min[2], 0.0f};
    glist->box_max = {box.max[0], box.max[1], box.max[2], 0.0f};

    cel_tag* cel = build_alloc_cel(glb_world->first);
    glb_world->first = cel;
    cel->glist = glist;
    cel->type = 0x8019 | 0x8000000;
    cel->box_min = glist->box_min;
    cel->box_max = glist->box_max;
    cel->sphere = glist->sphere;
    cel->parent = base;
    cel->children = base->children;
    base->children = cel;
    return true;
}

bool person(const HITDATA_tag* hit) {
    const obj_tag* obj = hit->obj;
    return obj != nullptr && (obj->type == 2 || obj->type == 3 || obj->type == 5 || obj->type == 0x12);
}

bool first_hit(obj_tag* player, const cel_tag* cel, const _VECTOR& from, const _VECTOR& to, HITDATA_tag* out) {
    P32<HITDATA_tag> hits = nullptr;
    Collide_RayIntersect(&from, &to, cel, player, bloke_of(player)->gun, &hits, 0, kSolid, 0);
    bool found = false;
    for (const HITDATA_tag* h = hits; h != nullptr && !found; h = h->next) {
        if (h->dist >= kNoHit || person(h)) continue;
        *out = *h;
        found = true;
    }
    Collide_FreeHitList(&hits);
    return found;
}

bool fits(obj_tag* player, const _VECTOR& pos) {
    cel_tag* cel = build_FindCel(&pos, glb_world);
    if (cel == nullptr) return false;
    for (const float y : {-0.6f, 0.0f, 0.55f}) {
        _VECTOR at{pos.x, pos.y + y, pos.z, 0.0f};
        P32<HITDATA_tag> hits = nullptr;
        Collide_SphereIntersect(&at, kFitRadius, cel, player, bloke_of(player)->gun, &hits, 0, 0, kSolid, 4);
        bool blocked = false;
        for (const HITDATA_tag* h = hits; h != nullptr; h = h->next) blocked = blocked || (h->dist < kNoHit && !person(h));
        Collide_FreeHitList(&hits);
        if (blocked) return false;
    }
    return true;
}

void place(obj_tag* player, const _VECTOR& to) {
    _VECTOR pos = to;
    _VECTOR rot = player->rot;
    Player_StandAtNewPosition(player, &pos, &rot, kPlrWalk);
    AnimScriptAdd(player, 0x60001d4);
}

}

bool enabled() {
    return solo_arena::rules().wobbly_pelican && ResetMap_IsSoloArena() && GameState.level_file == solo_arena::kRavine;
}

bool covers(const _VECTOR& p) {
    if (p.y < kMinY || p.y > kMaxY) return false;
    float x = p.x, z = p.z;
    return project(x, z) < 0.6f;
}

void reset() {
    flags.fill(false);
    steps.fill({});
}

void setup() {
    flags.fill(false);
    if (!enabled() || glb_world == nullptr) return;
    _VECTOR at = kItemAt;
    cel_tag* base = build_FindCel(&at, glb_world);
    if (base == nullptr || !build_cell(base)) return;
    if (!build_PointOnFloor(base, nullptr, &at, 4.0f, nullptr)) return;
    at.y += 0.3f;
    _VECTOR rot{0.0f, 0.0f, 0.0f, 0.0f};
    const weapon_definition_tag* weapon = weapon_def(kItem);
    celglist_tag* model = hashtable_hashcode_to_celglist(weapon->pickup_model);
    if (model == nullptr) return;
    Pickup_Create(&at, &rot, nullptr, model, kPickupWeapon, uint16_t(weapon->id), uint32_t(int32_t(weapon->clip) << 1), 0,
                  0xf5, 1, kItemDelay, 0, 0);
}

bool activate(obj_tag* player) {
    const int slot = solo_arena::agent_slot(player);
    if (!enabled() || !solo_arena::human_slot(slot) || solo_arena::finished()) return false;
    BLData* b = bloke_of(player);
    const int substate = int16_t(player->unknown_f6);
    if (b->health <= 0.0f || b->ride != nullptr || (substate != kPlrWalk && substate != kPlrCrouch)) return false;
    if (flags[slot]) {
        if (square_distance(player->pos, kPointA) > kReachB * kReachB) return false;
        flags[slot] = false;
        place(player, kPosB);
    } else {
        if (player->pos.y < kLowA || player->pos.y > kHighA ||
            square_distance(player->pos, kPointA) > kReachA * kReachA) {
            return false;
        }
        place(player, kPosA);
        flags[slot] = true;
    }
    return true;
}

void update(obj_tag* player) {
    const int slot = solo_arena::agent_slot(player);
    if (!solo_arena::human_slot(slot) || !flags[slot]) return;
    float x = player->pos.x, z = player->pos.z;
    const int substate = int16_t(player->unknown_f6);
    const bool released = substate == kPlrGrapple || substate == kPlrWire || substate == kPlrZipline;
    if (released || project(x, z) > kRange || player->pos.y < kMinY - kRange || player->pos.y > kMaxY + kRange) {
        flags[slot] = false;
        return;
    }
    player->pos.x = x;
    player->pos.z = z;
    player->pos.y = std::min(player->pos.y, kLimitY);
}

bool flag(int slot) { return solo_arena::human_slot(slot) && flags[slot]; }

bool touches(obj_tag* from, float dist, const HITDATA_tag* hits) {
    if (dist >= kClearRange || !flag(solo_arena::agent_slot(from))) return hits != nullptr;
    for (; hits != nullptr; hits = hits->next) {
        const obj_tag* obj = hits->obj;
        if (obj != nullptr && (obj->type == 2 || obj->type == 3 || obj->type == 5 || obj->type == 0x28)) return true;
    }
    return false;
}

const Step& step(int slot) { return steps[slot]; }

bool advance(obj_tag* player, const _VECTOR& gravity) {
    const int slot = solo_arena::agent_slot(player);
    if (!solo_arena::rules().fuzzy_teapot || !ResetMap_IsSoloArena() || !solo_arena::human_slot(slot)) return false;
    BLData* b = bloke_of(player);
    Step& state = steps[slot];
    if (b->jump == 0) state.time = 0.0f;
    if (b->jump == 0 && (!state.used || b->ground_bits != 0)) return false;
    state.time += FRAME_RATE_MUL;
    if (b->health <= 0.0f) return false;
    if (state.used ? (anim_of(player)->flags & 8) != 0 : state.time > kStepWindow) return false;
    if (Input_Action(b->player, kActJump, kActionPressed) == 0) return false;
    state.used = true;
    b->fall = {gravity.x * -kStepForce, gravity.y * -kStepForce, gravity.z * -kStepForce, 0.0f};
    b->fall_time = 0.0f;
    b->jump_wait = 4;
    b->jump = 1;
    anim_of(player)->flags &= 0xfff7;
    Sound_Play3D(0xa3, &player->pos, 100.0f, -1.0f, -1.0f, 0, 0, 0);
    return true;
}

bool settle(obj_tag* player, bool now) {
    const int slot = solo_arena::agent_slot(player);
    if (!solo_arena::human_slot(slot) || (!steps[slot].used && !steps[slot].soft)) return false;
    const BLData* b = bloke_of(player);
    // Four ticks in a row on the floor.
    if (b->fall.y <= 0.0f && (now || (b->jump == 0 && b->ground_bits == 0xf))) steps[slot].used = steps[slot].soft = false;
    return true;
}

bool shift(obj_tag* player) {
    const int slot = solo_arena::agent_slot(player);
    if (!solo_arena::rules().sleepy_cactus || !ResetMap_IsSoloArena() || !solo_arena::human_slot(slot)) return false;
    BLData* b = bloke_of(player);
    if (!Input_PortPressed(b->player, kPortExtra) || solo_arena::finished()) return false;
    const int substate = int16_t(player->unknown_f6);
    if (b->health <= 0.0f || b->ride != nullptr || (substate != kPlrWalk && substate != kPlrCrouch)) return false;

    _VECTOR from{}, to{};
    Player_GetHeadPos(&from, player, nullptr);
    Player_GetAimingPoint(player, &to);
    HITDATA_tag hit;
    if (!first_hit(player, player->cel, from, to, &hit)) return false;
    const float length = Vec_Dist3D(&from, &hit.pos);
    if (length < 0.01f) return false;
    const _VECTOR dir{(hit.pos.x - from.x) / length, (hit.pos.y - from.y) / length, (hit.pos.z - from.z) / length, 0.0f};
    // O primeiro lugar em que o jogador cabe, do ponto de volta para os olhos.
    for (float back = 0.0f; back <= std::min(kBack, length); back += 0.25f) {
        _VECTOR pos{hit.pos.x - dir.x * back + hit.plane.a * 0.45f, hit.pos.y - dir.y * back + hit.plane.b * 0.45f,
                    hit.pos.z - dir.z * back + hit.plane.c * 0.45f, 0.0f};
        const _VECTOR below{pos.x, pos.y - 200.0f, pos.z, 0.0f};
        HITDATA_tag floor;
        if (!first_hit(player, build_FindCel(&pos, glb_world), pos, below, &floor)) continue;
        pos.y = std::max(pos.y, floor.pos.y + kHip);
        if (!fits(player, pos)) continue;
        _VECTOR rot = player->rot;
        const float pitch = b->pitch, pitch_target = b->pitch_target;
        const int8_t look_state = b->look_state;
        Player_StandAtNewPosition(player, &pos, &rot, kPlrWalk);
        b->pitch = pitch;
        b->pitch_target = pitch_target;
        b->look_state = look_state;
        b->ground_bits = 0;
        anim_of(player)->flags &= 0xffd7;  // nem chão nem teto até a próxima colisão
        player->pos = player->old_pos = b->old_pos = pos;
        control_unlink_object(player);
        Control_BuildWorldSph(player);
        build_LinkToRoom(player, 1, glb_world);
        AnimScriptAdd(player, 0x60001d4);
        flags[slot] = flags[slot] && covers(pos);
        steps[slot].time = 0.0f;
        steps[slot].soft = true;
        Sound_Play3D(0xa3, &player->pos, 100.0f, -1.0f, -1.0f, 0, 0, 0);
        return true;
    }
    return false;
}

void link(obj_tag* source, const _VECTOR& at) {
    if (!solo_arena::rules().dizzy_walrus || !ResetMap_IsSoloArena()) return;
    const auto matches = [](obj_tag* obj) { return obj->type == 5 && bullet_of(obj)->weapon->klass == kLinkClass; };
    if (source == nullptr || !matches(source)) return;
    std::vector<obj_tag*> linked;
    for (obj_tag* obj = control_first_object(); obj != nullptr; obj = obj->next) {
        if (obj == source || !matches(obj) || (obj->life & 1) != 0 || obj->state > 1) continue;
        if (Vec_Dist3D(&obj->pos, &at) <= kLinkRange) linked.push_back(obj);
    }
    for (obj_tag* obj : linked) {
        if ((obj->life & 1) == 0) Bullet_handle_object_destruction(obj, bullet_of(source)->from);
    }
}

bool loose(const obj_tag* obj) {
    if (!solo_arena::rules().jolly_pickle || !ResetMap_IsSoloArena() || obj == nullptr || obj->type != 5) return false;
    const BU_tag* b = static_cast<const BU_tag*>(nf::raw(obj->data));
    return b->weapon->klass == kLinkClass && (b->weapon->flags2 & 4) != 0 && b->from != nullptr && b->from->type == 3;
}

bool relink(obj_tag* obj) {
    if (!loose(obj)) return false;
    cel_tag* cel = build_FindCel(&obj->pos, glb_world);
    if (cel == nullptr && obj->cel == nullptr) cel = bullet_of(obj)->from->cel;
    if (cel != nullptr && cel != obj->cel) {
        control_unlink_object(obj);
        control_link_object_to_cel(obj, cel);
    }
    return true;
}

void gather(obj_tag* obj) {
    if (!loose(obj)) return;
    const BU_tag* b = bullet_of(obj);
    float best = b->weapon->blast_radius;
    cel_tag* cel = nullptr;
    for (int slot = 0; slot < int(solo_arena::rules().roster.size()); ++slot) {
        const obj_tag* agent = solo_arena::live_agent(slot);
        if (agent == nullptr || agent == b->from || agent->cel == nullptr) continue;
        const float d = Vec_Dist3D(&agent->sphere, &obj->pos);
        if (d >= best) continue;
        best = d;
        cel = agent->cel;
    }
    if (cel == nullptr || cel == obj->cel) return;
    control_unlink_object(obj);
    control_link_object_to_cel(obj, cel);
}

bool wide(int viewer) {
    if (!solo_arena::rules().jolly_pickle || !ResetMap_IsSoloArena()) return false;
    obj_tag* player = solo_arena::live_agent(viewer);
    return player != nullptr && player->type == 3 && player->unknown_f6 == kPlrRide && loose(bloke_of(player)->ride);
}

}
