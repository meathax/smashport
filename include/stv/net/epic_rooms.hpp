#pragma once
#include "stv/net/lobby.hpp"
#include "stv/net/rollback.hpp"
#include <filesystem>

namespace stv::net {
// The directory advertises hosts. The existing room protocol owns the seats,
// compatibility, admission and handoff. EOS product user IDs identify packet senders.
class EpicRooms {
public:
    EpicRooms();
    ~EpicRooms();
    bool open(const std::filesystem::path& config, const std::string& name, bool host, std::string& error);
    void close();
    void finish();
    bool published() const;
    void tick(Lobby* room, std::uint64_t now);
    void flush();   // put queued gameplay packets on the wire now
    const std::string& status() const;
    std::unique_ptr<Transport> transport(const LobbyHandoff& handoff);
    std::unique_ptr<Transport> transport(const Lobby& host, const LobbyHandoff::Guest& guest);
    // Main-menu census: signs in and counts the directory every 15 s while
    // watched and no room is open. Hosts publish SEATS/BUILD attributes so a
    // census can tell live shows from ones with a seat this build can take.
    bool watch(const std::filesystem::path& config, const std::string& name,
               const LobbyIdentity& mine, std::string& error);
    void unwatch();
    OnlineCensus census() const;
    static std::string build_tag(const LobbyIdentity& identity);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
