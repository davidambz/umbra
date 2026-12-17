// Umbra
// Copyright (C) 2026 David Ambrozio
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

#include "download/win_http_transport.h"

#include <windows.h>
#include <winhttp.h>

#include <fstream>
#include <vector>

namespace umbra {

namespace {

constexpr wchar_t kUserAgent[] = L"Umbra/1.0";
// A checksum list is a few KB; anything far bigger isn't one.
constexpr std::uint64_t kMaxTextBytes = 1 << 20;

std::wstring utf8ToWide(const std::string& text) {
    if (text.empty()) return L"";
    const int length =
        MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(length, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), wide.data(),
                        length);
    return wide;
}

// An open GET whose response headers have arrived with a 2xx status.
// Closes its handles innermost first, on every exit path.
struct OpenResponse {
    HINTERNET session = nullptr;
    HINTERNET connection = nullptr;
    HINTERNET request = nullptr;
    std::uint64_t contentLength = 0;  // 0 when not sent

    OpenResponse() = default;
    OpenResponse(const OpenResponse&) = delete;
    OpenResponse& operator=(const OpenResponse&) = delete;
    ~OpenResponse() {
        for (HINTERNET handle : {request, connection, session}) {
            if (handle != nullptr) {
                WinHttpCloseHandle(handle);
            }
        }
    }
};

bool openGet(const std::string& url, OpenResponse& response) {
    const std::wstring wideUrl = utf8ToWide(url);
    URL_COMPONENTS components{};
    components.dwStructSize = sizeof(components);
    // -1 lengths: WinHttpCrackUrl points into wideUrl rather than copying.
    components.dwHostNameLength = static_cast<DWORD>(-1);
    components.dwUrlPathLength = static_cast<DWORD>(-1);
    components.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(wideUrl.c_str(), 0, 0, &components)) {
        return false;
    }
    const std::wstring host(components.lpszHostName, components.dwHostNameLength);
    // Path plus query string: direct media links often carry a token.
    std::wstring path(components.lpszUrlPath, components.dwUrlPathLength);
    path.append(components.lpszExtraInfo, components.dwExtraInfoLength);
    if (path.empty()) {
        path = L"/";
    }
    // The fragment (#...) is client-side only.
    if (const size_t hash = path.find(L'#'); hash != std::wstring::npos) {
        path.resize(hash);
    }

    response.session = WinHttpOpen(kUserAgent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                   WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (response.session == nullptr) return false;
    // Resolve, connect, send, receive: a stalled server fails the
    // download instead of hanging it forever.
    WinHttpSetTimeouts(response.session, 15'000, 15'000, 30'000, 60'000);

    response.connection = WinHttpConnect(response.session, host.c_str(), components.nPort, 0);
    if (response.connection == nullptr) return false;

    const bool isHttps = components.nScheme == INTERNET_SCHEME_HTTPS;
    response.request =
        WinHttpOpenRequest(response.connection, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                           WINHTTP_DEFAULT_ACCEPT_TYPES, isHttps ? WINHTTP_FLAG_SECURE : 0);
    if (response.request == nullptr) return false;

    if (!WinHttpSendRequest(response.request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(response.request, nullptr)) {
        return false;
    }

    DWORD status = 0;
    DWORD size = sizeof(status);
    if (!WinHttpQueryHeaders(
            response.request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX) ||
        status < 200 || status >= 300) {
        return false;
    }

    wchar_t lengthText[32]{};
    DWORD lengthSize = sizeof(lengthText);
    if (WinHttpQueryHeaders(response.request, WINHTTP_QUERY_CONTENT_LENGTH,
                            WINHTTP_HEADER_NAME_BY_INDEX, lengthText, &lengthSize,
                            WINHTTP_NO_HEADER_INDEX)) {
        response.contentLength = _wcstoui64(lengthText, nullptr, 10);
    }
    return true;
}

// Reads the body chunk by chunk, handing each to sink; sink returning
// false aborts.
template <typename Sink>
bool readBody(HINTERNET request, Sink&& sink) {
    std::vector<char> chunk(1 << 16);
    for (;;) {
        DWORD read = 0;
        if (!WinHttpReadData(request, chunk.data(), static_cast<DWORD>(chunk.size()), &read)) {
            return false;
        }
        if (read == 0) {
            return true;
        }
        if (!sink(chunk.data(), read)) {
            return false;
        }
    }
}

}  // namespace

bool WinHttpTransport::downloadToFile(
    const std::string& url, const std::filesystem::path& destination,
    const std::function<bool(std::uint64_t, std::uint64_t)>& onProgress) {
    OpenResponse response;
    if (!openGet(url, response)) {
        return false;
    }
    if (!onProgress(0, response.contentLength)) {
        return false;
    }
    std::ofstream out(destination, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    std::uint64_t received = 0;
    const bool complete = readBody(response.request, [&](const char* data, DWORD size) {
        out.write(data, size);
        received += size;
        return static_cast<bool>(out) && onProgress(received, response.contentLength);
    });
    out.close();
    // A body cut short (connection dropped) is a failure, not a smaller file.
    return complete && static_cast<bool>(out) &&
           (response.contentLength == 0 || received == response.contentLength);
}

std::optional<std::string> WinHttpTransport::fetchText(const std::string& url) {
    OpenResponse response;
    if (!openGet(url, response)) {
        return std::nullopt;
    }
    std::string text;
    const bool complete = readBody(response.request, [&](const char* data, DWORD size) {
        text.append(data, size);
        return text.size() <= kMaxTextBytes;
    });
    if (!complete) {
        return std::nullopt;
    }
    return text;
}

}  // namespace umbra
