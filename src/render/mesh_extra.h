#pragma once

#include "data/map_item.h"

namespace nf {

bool mesh_extra_applies(const float bmin[3], const float bmax[3]);
EntityMesh mesh_extra_build(const EntityMesh& mesh);

}
