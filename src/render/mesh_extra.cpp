#include "render/mesh_extra.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace nf {

namespace {

constexpr float kCenter[3] = {126.5f, 29.3f, -155.5f};
constexpr float kBoxMin[3] = {119.5f, 26.0f, -163.5f}, kBoxMax[3] = {133.0f, 32.5f, -147.5f};
constexpr float kLowY = 28.1f, kHighY = 31.0f;
constexpr float kNormalY = 0.75f;

using Polygon = std::vector<Vertex>;

Vertex blend(const Vertex& a, const Vertex& b, float t) {
    Vertex v{};
    for (int k = 0; k < 3; ++k) {
        v.pos[k] = a.pos[k] + (b.pos[k] - a.pos[k]) * t;
        v.normal[k] = a.normal[k] + (b.normal[k] - a.normal[k]) * t;
    }
    for (int k = 0; k < 2; ++k) v.uv[k] = a.uv[k] + (b.uv[k] - a.uv[k]) * t;
    for (int k = 0; k < 4; ++k) v.color[k] = uint8_t(std::lround(a.color[k] + (float(b.color[k]) - a.color[k]) * t));
    return v;
}

Polygon clip_y(const Polygon& in, float y, float sign) {
    Polygon out;
    for (size_t i = 0; i < in.size(); ++i) {
        const Vertex& a = in[i];
        const Vertex& b = in[(i + 1) % in.size()];
        const float da = (y - a.pos[1]) * sign, db = (y - b.pos[1]) * sign;
        if (da >= 0.0f) out.push_back(a);
        if ((da > 0.0f && db < 0.0f) || (da < 0.0f && db > 0.0f)) out.push_back(blend(a, b, da / (da - db)));
    }
    return out;
}

}

bool mesh_extra_applies(const float bmin[3], const float bmax[3]) {
    for (int k = 0; k < 3; ++k) {
        if (bmin[k] > kBoxMin[k] || bmax[k] < kBoxMax[k]) return false;
    }
    return true;
}

EntityMesh mesh_extra_build(const EntityMesh& mesh) {
    EntityMesh out = mesh;
    out.indices.clear();
    for (SubMesh& sm : out.submeshes) {
        const uint32_t first = sm.first_index, end = sm.first_index + sm.index_count;
        sm.first_index = uint32_t(out.indices.size());
        for (uint32_t i = first; i + 2 < end; i += 3) {
            const uint32_t index[3] = {mesh.indices[i], mesh.indices[i + 1], mesh.indices[i + 2]};
            const Vertex* v[3] = {&mesh.vertices[index[0]], &mesh.vertices[index[1]], &mesh.vertices[index[2]]};
            float e1[3], e2[3], center[3], shade[3];
            for (int k = 0; k < 3; ++k) {
                e1[k] = v[1]->pos[k] - v[0]->pos[k];
                e2[k] = v[2]->pos[k] - v[0]->pos[k];
                center[k] = (v[0]->pos[k] + v[1]->pos[k] + v[2]->pos[k]) / 3.0f;
                shade[k] = v[0]->normal[k] + v[1]->normal[k] + v[2]->normal[k];
            }
            float n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
            const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (length == 0.0f) continue;
            const float side = n[0] * shade[0] + n[1] * shade[1] + n[2] * shade[2] < 0.0f ? -1.0f : 1.0f;
            float facing = 0.0f;
            bool near = true;
            for (int k = 0; k < 3; ++k) {
                n[k] *= side / length;
                facing += n[k] * (v[0]->pos[k] - kCenter[k]);
                near = near && center[k] > kBoxMin[k] && center[k] < kBoxMax[k];
            }
            if (facing <= 0.0f || (near && std::fabs(n[1]) > kNormalY)) {
                out.indices.insert(out.indices.end(), index, index + 3);
                continue;
            }
            if (!near) continue;
            const Polygon poly{*v[0], *v[1], *v[2]};
            for (const Polygon& part : {clip_y(poly, kLowY, 1.0f), clip_y(poly, kHighY, -1.0f)}) {
                if (part.size() < 3) continue;
                const uint32_t base = uint32_t(out.vertices.size());
                out.vertices.insert(out.vertices.end(), part.begin(), part.end());
                for (uint32_t k = 1; k + 1 < part.size(); ++k) {
                    out.indices.insert(out.indices.end(), {base, base + k, base + k + 1});
                }
            }
        }
        sm.index_count = uint32_t(out.indices.size()) - sm.first_index;
    }
    return out;
}

}
