#pragma once
// Personal-best room splits (host-side, Widescreen): the best total score seen
// when clearing each room, keyed by season, circuit, room and solo/co-op. A
// clear reports how far ahead or behind that best the run is. Stored next to
// the achievements profile; nothing here touches game state.
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <system_error>
#include <utility>

namespace stv::host {

class RoomSplits {
public:
    static std::uint32_t key(int season, std::uint32_t room, bool coop) {   // room = circuit << 16 | wave
        return (std::uint32_t(coop) << 24) | (std::uint32_t(season & 15) << 20) | ((room >> 16 & 15u) << 16) | (room & 0xffffu);
    }
    void load(const std::filesystem::path& path) {
        path_ = path; best_.clear();
        std::ifstream in(path);
        std::string tag;
        if (!in || !std::getline(in, tag) || tag != "smash-room-splits 1") return;
        std::uint32_t k = 0; long long v = 0;
        while (in >> k >> v) best_[k] = v;
    }
    // {score - best, had a best}; a better score becomes the new best.
    std::pair<long long, bool> record(std::uint32_t k, long long score) {
        const auto it = best_.find(k);
        std::pair<long long, bool> out{0, false};
        if (it != best_.end()) { out = {score - it->second, true}; if (score <= it->second) return out; }
        best_[k] = score;
        save();
        return out;
    }

private:
    void save() const {
        if (path_.empty()) return;
        const auto tmp = std::filesystem::path(path_).concat(L".tmp");
        {
            std::ofstream o(tmp, std::ios::trunc);
            if (!o) return;
            o << "smash-room-splits 1\n";
            for (const auto& [k, v] : best_) o << k << ' ' << v << '\n';
            if (!o) return;
        }
        std::error_code ec;
        std::filesystem::rename(tmp, path_, ec);
    }
    std::filesystem::path path_;
    std::map<std::uint32_t, long long> best_;
};

}  // namespace stv::host
