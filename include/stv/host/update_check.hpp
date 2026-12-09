#pragma once
// Main-menu "update available" check. Presentation only: one background HTTPS
// request to the public GitHub releases API at startup; any failure (no
// network, proxy, rate limit, odd reply) leaves available() false and shows
// nothing. Never touches machine state, settings files or replays.
#include <array>
#include <atomic>
#include <memory>
#include <string>
#include <string_view>

namespace stv::host {

// Keep in step with STV_VER_STR in src/host/resources/smash.rc (checked by
// stv_pc_settings_tests).
inline constexpr const char* kPlayerVersion = "1.0.22";
inline constexpr const wchar_t* kUpdateHost = L"api.github.com";
inline constexpr const wchar_t* kUpdatePath = L"/repos/meathax/smashport/releases/latest";

// "v1.2.3", "1.2.3", "1.2.3.0" -> {1,2,3}. Rejects anything else.
inline bool parse_version(std::string_view text, std::array<int, 3>& out) {
    if (!text.empty() && (text.front() == 'v' || text.front() == 'V')) text.remove_prefix(1);
    std::array<int, 4> part{};
    int count = 0;
    std::size_t i = 0;
    while (count < 4) {
        if (i >= text.size() || text[i] < '0' || text[i] > '9') return false;
        int value = 0;
        while (i < text.size() && text[i] >= '0' && text[i] <= '9') {
            value = value * 10 + (text[i++] - '0');
            if (value > 99999) return false;
        }
        part[count++] = value;
        if (i == text.size()) break;
        if (text[i++] != '.') return false;
    }
    if (count < 3 || i != text.size()) return false;
    out = {part[0], part[1], part[2]};
    return true;
}

inline bool version_newer(std::string_view latest, std::string_view current) {
    std::array<int, 3> a{}, b{};
    return parse_version(latest, a) && parse_version(current, b) && a > b;
}

// The "tag_name" string of a GitHub release JSON reply, or empty.
inline std::string release_tag(std::string_view json) {
    const auto key = json.find("\"tag_name\"");
    if (key == std::string_view::npos) return {};
    auto i = json.find(':', key + 10);
    if (i == std::string_view::npos) return {};
    i = json.find_first_not_of(" \t\r\n", i + 1);
    if (i == std::string_view::npos || json[i] != '"') return {};
    const auto end = json.find('"', i + 1);
    if (end == std::string_view::npos || end - i - 1 > 64) return {};
    return std::string(json.substr(i + 1, end - i - 1));
}

class UpdateCheck {
public:
    // Starts the request once on a detached thread (no-op if already started).
    void start();
    bool available() const { return state_ && state_->available.load(std::memory_order_acquire); }
private:
    struct State { std::atomic<bool> available{false}; };
    std::shared_ptr<State> state_;
};

} // namespace stv::host
