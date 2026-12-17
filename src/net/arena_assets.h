#pragma once

#include <array>
#include <cstdint>

namespace nf {
class DiscSource;
namespace arena_net {

// Fingerprint complete game bytes through DiscSource so ISO and extracted
// copies with the same content produce the same result.
std::array<uint64_t, 2> fingerprint_assets(const DiscSource& disc);

}  // namespace arena_net
}  // namespace nf
