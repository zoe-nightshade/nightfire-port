#include "net/arena_assets.h"

#include <stdexcept>
#include <string_view>
#include <vector>

#include "platform/disc_source.h"

namespace nf::arena_net {

std::array<uint64_t, 2> fingerprint_assets(const DiscSource& disc) {
    constexpr std::array<std::string_view, 2> names{"ACTION.ELF", "FILES.BIN"};
    std::array<uint64_t, names.size()> result{};
    std::vector<uint8_t> bytes(128 * 1024);
    for (size_t file = 0; file < names.size(); ++file) {
        auto source = disc.open(names[file]);
        if (!source.is_open() || source.size() == 0) {
            throw std::runtime_error("Cannot fingerprint Arena game data: " + std::string(names[file]));
        }
        uint64_t hash = 14695981039346656037ull;
        while (source.tell() < source.size()) {
            const size_t count = source.read(bytes.data(), bytes.size());
            if (count == 0) throw std::runtime_error("Cannot read Arena game data: " + std::string(names[file]));
            for (size_t i = 0; i < count; ++i) hash = (hash ^ bytes[i]) * 1099511628211ull;
        }
        result[file] = hash;
    }
    return result;
}

}  // namespace nf::arena_net
