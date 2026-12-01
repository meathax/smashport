#include "stv/host/update_check.hpp"

#include <windows.h>
#include <winhttp.h>

#include <thread>

namespace stv::host {
namespace {

std::string fetch_latest_release() {
    std::string body;
    HINTERNET session = WinHttpOpen(L"smashport-player", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) session = WinHttpOpen(L"smashport-player", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return body;
    WinHttpSetTimeouts(session, 4000, 4000, 6000, 6000);
    HINTERNET connect = WinHttpConnect(session, kUpdateHost, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connect ? WinHttpOpenRequest(connect, L"GET", kUpdatePath, nullptr, WINHTTP_NO_REFERER,
                                                     WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                : nullptr;
    const wchar_t* headers = L"Accept: application/vnd.github+json\r\n";
    if (request && WinHttpSendRequest(request, headers, DWORD(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(request, nullptr)) {
        DWORD status = 0, size = sizeof status;
        if (WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX) &&
            status == 200) {
            DWORD available = 0;
            while (WinHttpQueryDataAvailable(request, &available) && available && body.size() < (1u << 20)) {
                const std::size_t at = body.size();
                body.resize(at + available);
                DWORD read = 0;
                if (!WinHttpReadData(request, body.data() + at, available, &read)) { body.resize(at); break; }
                body.resize(at + read);
                if (!read) break;
            }
        }
    }
    if (request) WinHttpCloseHandle(request);
    if (connect) WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return body;
}

} // namespace

void UpdateCheck::start() {
    if (state_) return;
    state_ = std::make_shared<State>();
    try {
        std::thread([state = state_] {
            const std::string tag = release_tag(fetch_latest_release());
            if (version_newer(tag, kPlayerVersion)) state->available.store(true, std::memory_order_release);
        }).detach();
    } catch (...) {
        // No thread: no notification.
    }
}

} // namespace stv::host
