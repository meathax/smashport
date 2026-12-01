#pragma once
// IPv4 broadcast targets for LAN discovery. Header-only so both the lobby and the
// direct-UDP transport (separate libraries) share one implementation.
//
// Windows sends 255.255.255.255 out of the default-route adapter only, so a PC
// with a VPN, WSL, Docker or Hyper-V adapter can announce a LAN room (or probe for
// one) on the wrong network. Sending to each interface's directed broadcast too
// reaches every attached network.
#include <algorithm>
#include <cstdint>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#ifdef _MSC_VER
#pragma comment(lib, "iphlpapi.lib")
#endif
#endif

namespace stv::net {

// Directed-broadcast address of one interface (host byte order), or 0 when the
// mask cannot carry a broadcast (/0 or /32).
inline std::uint32_t directed_broadcast(std::uint32_t ip, std::uint32_t mask) {
    return mask == 0 || mask == 0xffffffffu ? 0 : (ip | ~mask);
}

// One directed broadcast per active non-loopback IPv4 interface (empty off Windows).
inline std::vector<std::uint32_t> local_broadcast_addresses() {
    std::vector<std::uint32_t> out;
#ifdef _WIN32
    ULONG size = 0;
    GetIpAddrTable(nullptr, &size, FALSE);
    if (!size || size > (1u << 20)) return out;
    std::vector<unsigned char> storage(size);
    auto* table = reinterpret_cast<MIB_IPADDRTABLE*>(storage.data());
    if (GetIpAddrTable(table, &size, FALSE) != NO_ERROR) return out;
    for (DWORD i = 0; i < table->dwNumEntries; ++i) {
        const auto& row = table->table[i];
        if (row.wType & (MIB_IPADDR_DISCONNECTED | MIB_IPADDR_DELETED | MIB_IPADDR_TRANSIENT)) continue;
        const std::uint32_t ip = ntohl(row.dwAddr), mask = ntohl(row.dwMask);
        if (!ip || (ip >> 24) == 127) continue;
        const auto target = directed_broadcast(ip, mask);
        if (target && target != ip && target != 0xffffffffu &&
            std::find(out.begin(), out.end(), target) == out.end()) out.push_back(target);
    }
#endif
    return out;
}

}  // namespace stv::net
