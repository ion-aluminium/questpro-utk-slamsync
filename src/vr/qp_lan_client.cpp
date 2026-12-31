#include "vr/qp_lan_client.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include <nlohmann/json.hpp>

namespace ts {
namespace {

struct WsaGuard {
    WsaGuard() {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
    }
    ~WsaGuard() { WSACleanup(); }
};

void ensure_wsa() {
    static WsaGuard guard;
    (void)guard;
}

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string narrow(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

struct HttpResp {
    bool ok = false;
    DWORD status = 0;
    std::vector<uint8_t> body;
    std::string meta_header;
    std::string error;
};

HttpResp winhttp_get(const std::string& host, int port, const std::string& path, int timeout_ms, bool read_meta = false) {
    HttpResp r;
    if (host.empty()) {
        r.error = "empty host";
        return r;
    }
    HINTERNET hSession = WinHttpOpen(L"TrackerSync/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        r.error = "WinHttpOpen failed";
        return r;
    }
    WinHttpSetTimeouts(hSession, timeout_ms, timeout_ms, timeout_ms, timeout_ms);

    HINTERNET hConn = WinHttpConnect(hSession, widen(host).c_str(), static_cast<INTERNET_PORT>(port), 0);
    if (!hConn) {
        r.error = "WinHttpConnect failed";
        WinHttpCloseHandle(hSession);
        return r;
    }
    HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", widen(path).c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
    if (!hReq) {
        r.error = "WinHttpOpenRequest failed";
        WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSession);
        return r;
    }

    if (!WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hReq, nullptr)) {
        r.error = "HTTP request failed (err=" + std::to_string(GetLastError()) + ")";
        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hConn);
        WinHttpCloseHandle(hSession);
        return r;
    }

    DWORD status = 0, ssz = sizeof(status);
    WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &ssz, WINHTTP_NO_HEADER_INDEX);
    r.status = status;

    if (read_meta) {
        DWORD msz = 0;
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_CUSTOM, L"X-TrackerSync-Meta", nullptr, &msz, WINHTTP_NO_HEADER_INDEX);
        if (GetLastError() == ERROR_INSUFFICIENT_BUFFER && msz > 0) {
            std::wstring mbuf(msz / sizeof(wchar_t) + 1, L'\0');
            if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_CUSTOM, L"X-TrackerSync-Meta", mbuf.data(), &msz, WINHTTP_NO_HEADER_INDEX)) {
                mbuf.resize(wcslen(mbuf.c_str()));
                r.meta_header = narrow(mbuf);
            }
        }
    }

    DWORD avail = 0;
    while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
        size_t old_sz = r.body.size();
        r.body.resize(old_sz + avail);
        DWORD got = 0;
        if (!WinHttpReadData(hReq, r.body.data() + old_sz, avail, &got)) break;
        r.body.resize(old_sz + got);
        if (r.body.size() > 32u * 1024u * 1024u) break;
    }

    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConn);
    WinHttpCloseHandle(hSession);
    r.ok = (status == 200);
    if (!r.ok && r.error.empty()) r.error = "HTTP " + std::to_string(status);
    return r;
}

bool parse_headpose_json(const std::string& text, const std::string& source, const std::string& transport, QuestHeadPose& out) {
    return parse_headpose_json_text(text, source, transport, out);
}

std::string run_process_capture(const std::string& cmd, int& exit_code_out, DWORD timeout_ms = 25000) {
    exit_code_out = -1;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rpipe = nullptr, wpipe = nullptr;
    if (!CreatePipe(&rpipe, &wpipe, &sa, 0)) return "";
    SetHandleInformation(rpipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wpipe;
    si.hStdError = wpipe;

    PROCESS_INFORMATION pi{};
    std::string mutable_cmd = cmd;
    BOOL ok = CreateProcessA(nullptr, mutable_cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wpipe);
    if (!ok) {
        CloseHandle(rpipe);
        return "";
    }

    std::string out;
    char buf[512];
    DWORD got = 0;
    while (ReadFile(rpipe, buf, sizeof(buf), &got, nullptr) && got > 0) {
        out.append(buf, got);
        if (out.size() > 512u * 1024u) break;
    }
    CloseHandle(rpipe);
    WaitForSingleObject(pi.hProcess, timeout_ms);
    DWORD ec = 0;
    GetExitCodeProcess(pi.hProcess, &ec);
    exit_code_out = static_cast<int>(ec);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return out;
}

} // namespace

namespace {

struct AdapterBcast {
    std::string local_ip;
    std::string bcast_ip;
};

std::vector<AdapterBcast> get_active_ipv4_adapters() {
    ensure_wsa();
    std::vector<AdapterBcast> out;
    std::set<std::string> seen;

    ULONG buf_sz = 16384;
    std::vector<uint8_t> buf(buf_sz);
    auto* addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
    DWORD rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_PREFIX, nullptr, addrs, &buf_sz);
    if (rc == ERROR_BUFFER_OVERFLOW) {
        buf.resize(buf_sz);
        addrs = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data());
        rc = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_PREFIX, nullptr, addrs, &buf_sz);
    }
    if (rc == NO_ERROR) {
        for (auto* a = addrs; a != nullptr; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
            for (auto* u = a->FirstUnicastAddress; u != nullptr; u = u->Next) {
                if (u->Address.lpSockaddr->sa_family != AF_INET) continue;
                auto* sin = reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr);
                uint32_t ip = ntohl(sin->sin_addr.s_addr);
                if ((ip >> 24) == 127) continue;
                uint8_t prefix = u->OnLinkPrefixLength;
                if (prefix == 0 || prefix > 32) prefix = 24;
                uint32_t mask = (prefix == 32) ? 0xFFFFFFFFu : (~0u << (32 - prefix));
                uint32_t bcast = (ip & mask) | (~mask);
                struct in_addr la{}, ba{};
                la.s_addr = htonl(ip);
                ba.s_addr = htonl(bcast);
                char lbuf[64]{}, bbuf[64]{};
                if (inet_ntop(AF_INET, &la, lbuf, sizeof(lbuf)) &&
                    inet_ntop(AF_INET, &ba, bbuf, sizeof(bbuf))) {
                    std::string key = std::string(lbuf) + "->" + bbuf;
                    if (seen.insert(key).second) {
                        out.push_back({lbuf, bbuf});
                    }
                }
            }
        }
    }
    return out;
}

} // namespace

std::vector<std::string> get_local_broadcast_addrs() {
    ensure_wsa();
    std::vector<std::string> targets = {"255.255.255.255"};
    std::set<std::string> seen = {"255.255.255.255"};
    for (const auto& ad : get_active_ipv4_adapters()) {
        if (seen.insert(ad.bcast_ip).second) targets.push_back(ad.bcast_ip);
    }
    return targets;
}

std::vector<DiscoveredQuestDaemon> discover_quest_pro_daemons(int udp_port, int timeout_ms) {
    ensure_wsa();
    std::vector<DiscoveredQuestDaemon> found;
    std::set<std::string> seen;

    auto adapters = get_active_ipv4_adapters();
    std::vector<std::pair<SOCKET, std::string>> sockets;

    auto open_bcast_socket = [&](const std::string& bind_ip, const std::string& target_ip) {
        SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s == INVALID_SOCKET) return;
        BOOL bcast = TRUE;
        setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&bcast), sizeof(bcast));
        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);
        if (!bind_ip.empty()) {
            sockaddr_in loc{};
            loc.sin_family = AF_INET;
            loc.sin_port = 0;
            inet_pton(AF_INET, bind_ip.c_str(), &loc.sin_addr);
            bind(s, reinterpret_cast<sockaddr*>(&loc), sizeof(loc));
        }
        sockets.emplace_back(s, target_ip);
    };

    // Bind one UDP socket per active physical/virtual IPv4 NIC so multi-NIC Windows (Tailscale/WSL/Wi-Fi)
    // broadcasts reliably out every LAN interface, plus a fallback global 255.255.255.255 socket.
    for (const auto& ad : adapters) {
        open_bcast_socket(ad.local_ip, ad.bcast_ip);
    }
    open_bcast_socket("", "255.255.255.255");
    if (sockets.empty()) return found;

    const char* token = "TRACKERSYNC_DISCOVER_V1";
    auto send_burst = [&]() {
        for (const auto& [s, tgt] : sockets) {
            sockaddr_in dst{};
            dst.sin_family = AF_INET;
            dst.sin_port = htons(static_cast<u_short>(udp_port));
            inet_pton(AF_INET, tgt.c_str(), &dst.sin_addr);
            sendto(s, token, static_cast<int>(std::strlen(token)), 0, reinterpret_cast<sockaddr*>(&dst), sizeof(dst));
            if (tgt != "255.255.255.255") {
                inet_pton(AF_INET, "255.255.255.255", &dst.sin_addr);
                sendto(s, token, static_cast<int>(std::strlen(token)), 0, reinterpret_cast<sockaddr*>(&dst), sizeof(dst));
            }
        }
    };

    auto start = std::chrono::steady_clock::now();
    auto deadline = start + std::chrono::milliseconds(std::max(250, timeout_ms));
    bool sent_second_burst = false;
    send_burst();

    char buf[1024];
    while (std::chrono::steady_clock::now() < deadline) {
        auto now = std::chrono::steady_clock::now();
        if (!sent_second_burst && (now - start) >= std::chrono::milliseconds(180)) {
            send_burst();
            sent_second_burst = true;
        }

        fd_set rfds;
        FD_ZERO(&rfds);
        for (const auto& [s, tgt] : sockets) FD_SET(s, &rfds);
        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 60000; // 60 ms poll slice
        int ready = select(0, &rfds, nullptr, nullptr, &tv);
        if (ready <= 0) continue;

        for (const auto& [s, tgt] : sockets) {
            if (!FD_ISSET(s, &rfds)) continue;
            for (;;) {
                sockaddr_in cli{};
                int clen = sizeof(cli);
                int n = recvfrom(s, buf, sizeof(buf) - 1, 0, reinterpret_cast<sockaddr*>(&cli), &clen);
                if (n <= 0) break;
                buf[n] = '\0';
                char ipbuf[64]{};
                inet_ntop(AF_INET, &cli.sin_addr, ipbuf, sizeof(ipbuf));
                std::string ip(ipbuf);
                try {
                    auto j = nlohmann::json::parse(buf);
                    if (j.value("service", "") == "trackersync_qp_daemon") {
                        int port = j.value("tcp_port", 19528);
                        std::string key = ip + ":" + std::to_string(port);
                        if (seen.insert(key).second) {
                            found.push_back({
                                ip,
                                port,
                                j.value("mode", "unknown"),
                                j.value("device", "seacliff"),
                            });
                        }
                    }
                } catch (...) {
                }
            }
        }
    }

    for (const auto& [s, tgt] : sockets) closesocket(s);
    return found;
}

QuestHealthInfo qp_lan_health(const std::string& host, int port, int timeout_ms) {
    QuestHealthInfo info;
    auto r = winhttp_get(host, port, "/health", timeout_ms);
    if (!r.ok) {
        info.error = r.error;
        return info;
    }
    try {
        std::string txt(r.body.begin(), r.body.end());
        auto j = nlohmann::json::parse(txt);
        info.ok = j.value("ok", false);
        info.mode = j.value("mode", "");
        info.uptime_s = j.value("uptime_s", 0LL);
        info.captures_ok = j.value("captures_ok", 0LL);
        info.captures_err = j.value("captures_err", 0LL);
    } catch (const std::exception& e) {
        info.error = e.what();
    }
    return info;
}

QuestHeadPose qp_lan_headpose(const std::string& host, int port, int timeout_ms) {
    QuestHeadPose out;
    out.source = host + ":" + std::to_string(port);
    out.transport = "lan";
    auto r = winhttp_get(host, port, "/headpose", timeout_ms);
    if (!r.ok) {
        out.error = r.error;
        return out;
    }
    parse_headpose_json(std::string(r.body.begin(), r.body.end()), out.source, "lan", out);
    return out;
}

StereoCaptureBundle qp_lan_capture(const std::string& host, int port, int timeout_ms) {
    StereoCaptureBundle b;
    b.transport = "lan";
    auto r = winhttp_get(host, port, "/capture", timeout_ms, true);
    if (!r.ok) {
        b.error = r.error;
        return b;
    }
    try {
        auto meta = nlohmann::json::parse(r.meta_header);
        if (!meta.value("ok", false)) {
            b.error = meta.value("error", "capture failed");
            return b;
        }
        b.width = meta.value("cam0_w", 1280);
        b.height = meta.value("cam0_h", 1024);
        size_t c0 = meta.value("cam0_bytes", static_cast<size_t>(b.width * b.height));
        size_t c1 = meta.value("cam1_bytes", static_cast<size_t>(b.width * b.height));
        if (r.body.size() < c0 + c1) {
            b.error = "truncated stereo frame payload";
            return b;
        }
        b.cam0.assign(r.body.begin(), r.body.begin() + static_cast<ptrdiff_t>(c0));
        b.cam1.assign(r.body.begin() + static_cast<ptrdiff_t>(c0), r.body.begin() + static_cast<ptrdiff_t>(c0 + c1));
        b.pids_unchanged = meta.value("pids_unchanged", false);
        b.capture_ms = meta.value("capture_ms", 0.0);
        if (meta.contains("head_pose")) {
            std::string hp_txt = meta["head_pose"].is_string()
                ? meta["head_pose"].get<std::string>()
                : meta["head_pose"].dump();
            parse_headpose_json(hp_txt, host + ":" + std::to_string(port), "lan", b.head_pose);
        }
        b.ok = true;
    } catch (const std::exception& e) {
        b.error = e.what();
    }
    return b;
}

bool qp_lan_download_calibration(const std::string& host, int port, const std::string& dst_path, std::string& err_out) {
    auto r = winhttp_get(host, port, "/assets/calibration", 4000);
    if (!r.ok) {
        err_out = r.error;
        return false;
    }
    try {
        std::string txt(r.body.begin(), r.body.end());
        auto j = nlohmann::json::parse(txt);
        if (!j.contains("CameraCalibration")) {
            err_out = "downloaded JSON missing CameraCalibration";
            return false;
        }
        namespace fs = std::filesystem;
        fs::path dp(dst_path);
        if (dp.has_parent_path()) fs::create_directories(dp.parent_path());
        std::ofstream ofs(dst_path + ".tmp", std::ios::binary | std::ios::trunc);
        ofs.write(reinterpret_cast<const char*>(r.body.data()), static_cast<std::streamsize>(r.body.size()));
        ofs.close();
        fs::rename(dst_path + ".tmp", dp);
        return true;
    } catch (const std::exception& e) {
        err_out = e.what();
        return false;
    }
}

bool qp_lan_sync_mapdb_summary(const std::string& host, int port, int& file_count_out, int64_t& total_bytes_out, std::string& err_out) {
    file_count_out = 0;
    total_bytes_out = 0;
    auto r = winhttp_get(host, port, "/assets/mapdb-list", 3000);
    if (!r.ok) {
        err_out = r.error;
        return false;
    }
    try {
        auto j = nlohmann::json::parse(std::string(r.body.begin(), r.body.end()));
        for (const auto& f : j.value("files", nlohmann::json::array())) {
            file_count_out++;
            total_bytes_out += f.value("size", 0LL);
        }
        return true;
    } catch (const std::exception& e) {
        err_out = e.what();
        return false;
    }
}

bool qp_lan_sync_mapdb_files(
    const std::string& host,
    int port,
    const std::string& dst_dir,
    int& downloaded_count_out,
    int& total_relevant_out,
    std::string& err_out
) {
    downloaded_count_out = 0;
    total_relevant_out = 0;
    auto r = winhttp_get(host, port, "/assets/mapdb-list", 3000);
    if (!r.ok) {
        err_out = r.error;
        return false;
    }

    auto is_needed_mapdata = [](const std::string& name) -> bool {
        if (name.size() < 12 || name.rfind("nd_", 0) != 0) return false;
        if (name.find('/') != std::string::npos || name.find('\\') != std::string::npos || name.find("..") != std::string::npos) {
            return false;
        }
        for (char c : name) {
            bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
            if (!ok) return false;
        }
        auto ends_with = [&](const char* sfx) {
            size_t n = std::strlen(sfx);
            return name.size() >= n && name.compare(name.size() - n, n, sfx) == 0;
        };
        return ends_with("_1.mapdata") || ends_with("_3.mapdata") || ends_with("_16.mapdata");
    };

    try {
        namespace fs = std::filesystem;
        auto j = nlohmann::json::parse(std::string(r.body.begin(), r.body.end()));
        fs::create_directories(dst_dir);
        for (const auto& f : j.value("files", nlohmann::json::array())) {
            std::string name = f.value("name", std::string{});
            int64_t remote_size = f.value("size", 0LL);
            if (!is_needed_mapdata(name)) continue;
            if (remote_size <= 0 || remote_size > 16LL * 1024LL * 1024LL) continue;
            total_relevant_out++;

            fs::path local_path = fs::path(dst_dir) / name;
            std::error_code ec;
            if (fs::is_regular_file(local_path, ec) &&
                static_cast<int64_t>(fs::file_size(local_path, ec)) == remote_size) {
                continue; // Already up to date
            }

            auto fr = winhttp_get(host, port, "/assets/mapdb-file?name=" + name, 6000);
            if (!fr.ok || fr.body.empty()) continue;

            fs::path tmp_path = local_path;
            tmp_path += ".tmp";
            std::ofstream ofs(tmp_path, std::ios::binary | std::ios::trunc);
            if (!ofs) continue;
            ofs.write(reinterpret_cast<const char*>(fr.body.data()), static_cast<std::streamsize>(fr.body.size()));
            ofs.flush();
            bool good = ofs.good();
            ofs.close();
            if (good) {
                fs::rename(tmp_path, local_path, ec);
                if (!ec) downloaded_count_out++;
            } else {
                fs::remove(tmp_path, ec);
            }
        }
        return total_relevant_out > 0;
    } catch (const std::exception& e) {
        err_out = e.what();
        return false;
    }
}

std::string find_adb_executable() {
    namespace fs = std::filesystem;
    std::vector<fs::path> candidates;
    char exe_buf[MAX_PATH]{};
    if (GetModuleFileNameA(nullptr, exe_buf, MAX_PATH) > 0) {
        fs::path exe_dir = fs::path(exe_buf).parent_path();
        candidates.push_back(exe_dir / "adb.exe");
        candidates.push_back(exe_dir / "tools" / "adb.exe");
        candidates.push_back(exe_dir / "platform-tools" / "adb.exe");
    }

    char path_buf[MAX_PATH]{};
    if (SearchPathA(nullptr, "adb.exe", nullptr, MAX_PATH, path_buf, nullptr) > 0) {
        candidates.emplace_back(path_buf);
    }

    char env_buf[1024]{};
    if (GetEnvironmentVariableA("LOCALAPPDATA", env_buf, sizeof(env_buf)) > 0) {
        candidates.push_back(fs::path(env_buf) / "Android" / "Sdk" / "platform-tools" / "adb.exe");
    }
    if (GetEnvironmentVariableA("APPDATA", env_buf, sizeof(env_buf)) > 0) {
        candidates.push_back(fs::path(env_buf) / "SideQuest" / "platform-tools" / "adb.exe");
    }
    if (GetEnvironmentVariableA("USERPROFILE", env_buf, sizeof(env_buf)) > 0) {
        candidates.push_back(fs::path(env_buf) / "platform-tools" / "adb.exe");
    }
    candidates.emplace_back(R"(C:\platform-tools\adb.exe)");

    for (const auto& c : candidates) {
        std::error_code ec;
        if (fs::is_regular_file(c, ec)) return c.string();
    }
    return "";
}

AdbProbeStatus adb_probe_status() {
    AdbProbeStatus st;
    st.adb_path = find_adb_executable();
    st.adb_found = !st.adb_path.empty();
    if (!st.adb_found) return st;

    int ec = 0;
    std::string out = run_process_capture("\"" + st.adb_path + "\" devices", ec, 8000);
    if (ec != 0) return st;
    std::istringstream iss(out);
    std::string line;
    while (std::getline(iss, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        auto tab = line.find('\t');
        if (tab == std::string::npos) continue;
        std::string serial = line.substr(0, tab);
        std::string state = line.substr(tab + 1);
        if (state.find("unauthorized") != std::string::npos) {
            st.unauthorized.push_back(serial);
        } else if (state.find("device") != std::string::npos) {
            st.devices.push_back(serial);
        }
    }
    return st;
}

std::vector<std::string> adb_list_devices() {
    return adb_probe_status().devices;
}

bool adb_connect(const std::string& addr, std::string& out_msg) {
    std::string adb = find_adb_executable();
    if (adb.empty()) {
        out_msg = "adb.exe not found";
        return false;
    }
    int ec = 0;
    out_msg = run_process_capture("\"" + adb + "\" connect \"" + addr + "\"", ec, 10000);
    return ec == 0 && (out_msg.find("connected to") != std::string::npos || out_msg.find("already connected") != std::string::npos);
}

bool adb_install_apk(const std::string& serial, const std::string& apk_path, std::string& out_msg, UiLang lang) {
    std::string adb = find_adb_executable();
    if (adb.empty()) {
        out_msg = pick_lang(lang,
            "adb.exe not found. Install Android Platform Tools or place adb.exe next to TrackerSync.exe.",
            "未找到 adb.exe，请安装 Android Platform Tools 或将 adb.exe 放到本程序目录。",
            "adb.exe が見つかりません。Android Platform Tools を導入するか、本アプリのフォルダに配置してください。",
            "adb.exe를 찾을 수 없습니다. Android Platform Tools를 설치하거나 앱 폴더에 복사하세요.");
        return false;
    }
    int ec = 0;
    std::string sarg = serial.empty() ? "" : ("-s \"" + serial + "\" ");
    out_msg = run_process_capture("\"" + adb + "\" " + sarg + "install -r \"" + apk_path + "\"", ec, 45000);
    if (ec != 0 || out_msg.find("Success") == std::string::npos) return false;
    int ec2 = 0;
    run_process_capture("\"" + adb + "\" " + sarg + "shell am start -n org.trackersync.agent/.MainActivity", ec2, 10000);
    return true;
}

bool adb_pull_online_calibration(const std::string& serial, const std::string& dst_path, std::string& err_out, UiLang lang) {
    namespace fs = std::filesystem;
    std::string adb = find_adb_executable();
    if (adb.empty()) {
        err_out = pick_lang(lang,
            "adb.exe not found. Please install Android Platform Tools.",
            "未找到 adb.exe，请先安装 Android Platform Tools。",
            "adb.exe が見つかりません。Android Platform Tools を導入してください。",
            "adb.exe를 찾을 수 없습니다. Android Platform Tools를 설치하세요.");
        return false;
    }
    fs::path dp(dst_path);
    if (dp.has_parent_path()) fs::create_directories(dp.parent_path());

    int ec = 0;
    std::string sarg = serial.empty() ? "" : ("-s \"" + serial + "\" ");
    std::string stage_cmd =
        "\"" + adb + "\" " + sarg +
        "shell \"su -c 'f=$(ls -t /persist/calibration/online/* 2>/dev/null | head -n 1); "
        "if [ -n \\\"$f\\\" ]; then cp \\\"$f\\\" /data/local/tmp/ts_cal.json && chmod 644 /data/local/tmp/ts_cal.json && echo OK; "
        "else echo NOFILE; fi'\"";
    std::string stage_out = run_process_capture(stage_cmd, ec, 15000);
    if (stage_out.find("Permission denied") != std::string::npos || stage_out.find("denied") != std::string::npos) {
        err_out = pick_lang(lang,
            "Root permission denied. Put on the headset, approve the Magisk prompt, and retry.",
            "Root 权限被拒绝：请戴上头显在 Magisk 弹窗中点击“允许”后重试。",
            "Root 権限が拒否されました。ヘッドセットを装着して Magisk で許可してから再試行してください。",
            "Root 권한이 거부되었습니다. 헤드셋을 쓰고 Magisk 팝업에서 허용한 뒤 다시 시도하세요.");
        return false;
    }
    if (stage_out.find("OK") == std::string::npos) {
        err_out = pick_lang(lang,
            "Failed to read headset camera calibration. Ensure Root is granted in Magisk.",
            "未能读取头显相机标定文件，请确认头显已 Root 并在 Magisk 中授权。",
            "ヘッドセットのカメラキャリブレーションを読み取れません。Magisk で Root 許可を確認してください。",
            "헤드셋 카메라 캘리브레이션을 읽지 못했습니다. Magisk에서 Root 권한을 확인하세요.");
        return false;
    }

    fs::path tmp_dst = dp;
    tmp_dst += ".tmp";
    int ec_pull = 0;
    run_process_capture("\"" + adb + "\" " + sarg + "pull /data/local/tmp/ts_cal.json \"" + tmp_dst.string() + "\"", ec_pull, 20000);
    int ec_rm = 0;
    run_process_capture("\"" + adb + "\" " + sarg + "shell rm -f /data/local/tmp/ts_cal.json", ec_rm, 8000);

    std::error_code fec;
    if (ec_pull != 0 || !fs::is_regular_file(tmp_dst, fec)) {
        fs::remove(tmp_dst, fec);
        err_out = pick_lang(lang,
            "ADB pull failed for camera calibration file.",
            "ADB 拉取相机标定文件失败。",
            "カメラキャリブレーションの ADB 取得に失敗しました。",
            "카메라 캘리브레이션 파일의 ADB 추출에 실패했습니다.");
        return false;
    }
    try {
        std::ifstream ifs(tmp_dst);
        nlohmann::json j;
        ifs >> j;
        if (!j.contains("CameraCalibration")) {
            fs::remove(tmp_dst, fec);
            err_out = pick_lang(lang,
                "Calibration JSON is incomplete (missing CameraCalibration).",
                "拉取的标定文件内容不完整（缺少 CameraCalibration）。",
                "キャリブレーション JSON が不完全です（CameraCalibration がありません）。",
                "캘리브레이션 JSON이 불완전합니다(CameraCalibration 누락).");
            return false;
        }
    } catch (const std::exception& e) {
        fs::remove(tmp_dst, fec);
        err_out = fmt_lang(lang,
            "Calibration JSON parse error: %s",
            "标定文件解析失败：%s",
            "キャリブレーション解析エラー: %s",
            "캘리브레이션 파싱 실패: %s", e.what());
        return false;
    }
    fs::rename(tmp_dst, dp, fec);
    return !fec;
}

bool adb_pull_mapdb_files(const std::string& serial, const std::string& dst_dir, int& pulled_count_out, std::string& err_out, UiLang lang) {
    namespace fs = std::filesystem;
    pulled_count_out = 0;
    std::string adb = find_adb_executable();
    if (adb.empty()) {
        err_out = pick_lang(lang,
            "adb.exe not found. Please install Android Platform Tools.",
            "未找到 adb.exe，请先安装 Android Platform Tools。",
            "adb.exe が見つかりません。Android Platform Tools を導入してください。",
            "adb.exe를 찾을 수 없습니다. Android Platform Tools를 설치하세요.");
        return false;
    }
    std::error_code fec;
    fs::create_directories(dst_dir, fec);

    int ec = 0;
    std::string sarg = serial.empty() ? "" : ("-s \"" + serial + "\" ");
    std::string stage_cmd =
        "\"" + adb + "\" " + sarg +
        "shell \"su -c 'rm -rf /data/local/tmp/ts_mapdb && mkdir -p /data/local/tmp/ts_mapdb && "
        "cp /data/misc/vision/insideout/mapdb/nd_*_1.mapdata "
        "/data/misc/vision/insideout/mapdb/nd_*_3.mapdata "
        "/data/misc/vision/insideout/mapdb/nd_*_16.mapdata "
        "/data/local/tmp/ts_mapdb/ 2>/dev/null; "
        "chmod 644 /data/local/tmp/ts_mapdb/* 2>/dev/null; "
        "ls /data/local/tmp/ts_mapdb 2>/dev/null | wc -l'\"";
    std::string stage_out = run_process_capture(stage_cmd, ec, 20000);
    if (stage_out.find("Permission denied") != std::string::npos || stage_out.find("denied") != std::string::npos) {
        err_out = pick_lang(lang,
            "Root permission denied. Put on the headset, approve the Magisk prompt, and retry.",
            "Root 权限被拒绝：请戴上头显在 Magisk 弹窗中点击“允许”后重试。",
            "Root 権限が拒否されました。ヘッドセットを装着して Magisk で許可してから再試行してください。",
            "Root 권한이 거부되었습니다. 헤드셋을 쓰고 Magisk 팝업에서 허용한 뒤 다시 시도하세요.");
        return false;
    }

    int staged_n = 0;
    try {
        std::istringstream iss(stage_out);
        std::string tok;
        while (iss >> tok) {
            bool all_digit = !tok.empty() && std::all_of(tok.begin(), tok.end(), [](unsigned char c) { return c >= '0' && c <= '9'; });
            if (all_digit) staged_n = std::stoi(tok);
        }
    } catch (...) {
    }
    if (staged_n <= 0) {
        int ec_rm = 0;
        run_process_capture("\"" + adb + "\" " + sarg + "shell rm -rf /data/local/tmp/ts_mapdb", ec_rm, 8000);
        err_out = pick_lang(lang,
            "No room map files (mapdb) found on headset. Ensure boundary/room scan is enabled and Root is granted.",
            "头显内未找到房间地图文件（mapdb）。请先戴上头显确认边界/空间扫描已启用，并在 Magisk 授权 Root 后重试。",
            "ヘッドセットにルームマップ（mapdb）が見つかりません。境界設定と Root 許可を確認してください。",
            "헤드셋에서 공간 맵(mapdb)을 찾을 수 없습니다. 경계/공간 스캔과 Magisk Root 권한을 확인하세요.");
        return false;
    }

    int ec_pull = 0;
    run_process_capture("\"" + adb + "\" " + sarg + "pull /data/local/tmp/ts_mapdb/. \"" + dst_dir + "\"", ec_pull, 45000);
    int ec_rm = 0;
    run_process_capture("\"" + adb + "\" " + sarg + "shell rm -rf /data/local/tmp/ts_mapdb", ec_rm, 8000);

    for (const auto& ent : fs::directory_iterator(dst_dir, fec)) {
        if (!ent.is_regular_file(fec)) continue;
        std::string name = ent.path().filename().string();
        if (name.rfind("nd_", 0) != 0) continue;
        bool rel = (name.size() >= 11 && name.compare(name.size() - 11, 11, "_16.mapdata") == 0) ||
                   (name.size() >= 10 && name.compare(name.size() - 10, 10, "_3.mapdata") == 0) ||
                   (name.size() >= 10 && name.compare(name.size() - 10, 10, "_1.mapdata") == 0);
        if (rel && ent.file_size(fec) > 0) pulled_count_out++;
    }
    if (ec_pull != 0 || pulled_count_out <= 0) {
        err_out = pick_lang(lang,
            "ADB pull failed for headset room map. Check USB cable connection and retry.",
            "ADB 拉取头显房间地图失败，请保持 USB 连接稳定后重试。",
            "ヘッドセットのルームマップ取得に失敗しました。USB 接続を確認して再試行してください。",
            "헤드셋 공간 맵 ADB 추출에 실패했습니다. USB 연결을 확인하고 다시 시도하세요.");
        return false;
    }
    return true;
}

bool adb_pull_quest_assets(const std::string& repo_root, const std::string& adb_addr_override, std::string& msg_out, UiLang lang) {
    AdbProbeStatus st = adb_probe_status();
    if (!st.adb_found) {
        msg_out = pick_lang(lang,
            "adb.exe not found. Install Android Platform Tools (in PATH or app folder) and retry.",
            "未检测到 adb.exe。请安装 Android Platform Tools（加入 PATH 或放到本程序同目录）后重试。",
            "adb.exe が見つかりません。Android Platform Tools を導入して再試行してください。",
            "adb.exe를 찾을 수 없습니다. Android Platform Tools를 설치한 후 다시 시도하세요.");
        return false;
    }

    std::string serial = adb_addr_override;
    while (!serial.empty() && (serial.front() == ' ' || serial.front() == '\t')) serial.erase(serial.begin());
    while (!serial.empty() && (serial.back() == ' ' || serial.back() == '\t')) serial.pop_back();
    if (!serial.empty() && serial.find(':') != std::string::npos) {
        std::string cmsg;
        adb_connect(serial, cmsg);
        st = adb_probe_status();
    }
    if (serial.empty()) {
        if (!st.devices.empty()) {
            serial = st.devices[0];
        } else if (!st.unauthorized.empty()) {
            msg_out = fmt_lang(lang,
                "Headset detected (%s) but USB debugging is unauthorized. Put on the headset and tap Always Allow.",
                "检测到头显（%s）但尚未授权 USB 调试。请戴上头显勾选“始终允许”并点确定后重试。",
                "ヘッドセット（%s）を検出しましたが USB デバッグが未許可です。ヘッドセット内で許可してください。",
                "헤드셋(%s)이 감지되었으나 USB 디버깅이 승인되지 않았습니다. 헤드셋에서 항상 허용을 누르세요.",
                st.unauthorized[0].c_str());
            return false;
        } else {
            msg_out = pick_lang(lang,
                "No ADB headset detected. Connect Quest Pro via USB-C (Developer Mode on) or enter wireless ADB address.",
                "未检测到已连接的 ADB 头显。请用 USB-C 线直连 Quest Pro（开启开发者模式）或输入无线 ADB 地址。",
                "ADB 接続されたヘッドセットがありません。USB-C 接続またはワイヤレス ADB アドレスを入力してください。",
                "연결된 ADB 헤드셋이 없습니다. USB-C로 연결하거나 무선 ADB 주소를 입력하세요.");
            return false;
        }
    }

    std::string cal_err, map_err;
    bool cal_ok = adb_pull_online_calibration(serial, repo_root + "/captures/quest_pro/online_calibration.json", cal_err, lang);
    int map_n = 0;
    bool map_ok = adb_pull_mapdb_files(serial, repo_root + "/captures/quest_pro/mapdb", map_n, map_err, lang);

    if (cal_ok && map_ok) {
        msg_out = fmt_lang(lang,
            "Pulled headset calibration & room map via ADB (%s, %d submap files).",
            "已通过 ADB（%s）成功提取头显相机标定与房间地图（%d 个子图文件）。",
            "ADB（%s）経由でカメラキャリブレーションとルームマップ（%d ファイル）を取得しました。",
            "ADB(%s)로 카메라 캘리브레이션과 공간 맵(%d개 파일)을 추출했습니다.",
            serial.c_str(), map_n);
        return true;
    }
    if (cal_ok && !map_ok) {
        msg_out = fmt_lang(lang,
            "Calibration pulled, but room map pull failed: %s",
            "已提取相机标定，但房间地图提取失败：%s",
            "キャリブレーションは取得しましたが、ルームマップ取得に失敗しました: %s",
            "캘리브레이션은 추출되었으나 공간 맵 추출 실패: %s",
            map_err.c_str());
        return false;
    }
    if (!cal_ok && map_ok) {
        msg_out = fmt_lang(lang,
            "Room map pulled (%d files), but calibration pull failed: %s",
            "已提取房间地图（%d 个文件），但相机标定提取失败：%s",
            "ルームマップ（%d ファイル）は取得しましたが、キャリブレーション取得に失敗しました: %s",
            "공간 맵(%d개 파일)은 추출되었으나 캘리브레이션 추출 실패: %s",
            map_n, cal_err.c_str());
        return false;
    }
    msg_out = fmt_lang(lang,
        "ADB pull failed: %s",
        "ADB 提取失败：%s",
        "ADB 取得に失敗しました: %s",
        "ADB 추출 실패: %s",
        cal_err.c_str());
    return false;
}

QuestHeadPose adb_headpose(const std::string& serial) {
    QuestHeadPose out;
    out.source = serial;
    out.transport = "adb";
    std::string adb = find_adb_executable();
    if (adb.empty()) {
        out.error = "adb.exe not found";
        return out;
    }
    int ec = 0;
    std::string sarg = serial.empty() ? "" : ("-s \"" + serial + "\" ");
    std::string txt = run_process_capture("\"" + adb + "\" " + sarg + "shell /system_ext/bin/trackinginterface_cli getHeadTrackingData 0 json", ec, 8000);
    if (parse_headpose_json(txt, serial, "adb", out)) return out;
    txt = run_process_capture("\"" + adb + "\" " + sarg + "shell \"su -c '/system_ext/bin/trackinginterface_cli getHeadTrackingData 0 json'\"", ec, 8000);
    parse_headpose_json(txt, serial, "adb", out);
    return out;
}

std::string find_vut_log_retriever() {
    namespace fs = std::filesystem;
    std::vector<fs::path> candidates;
    char env_buf[1024]{};

    // 1. Discover exact VIVE Ultimate Tracker install folder from SteamVR openvrpaths.vrpath (any drive letter)
    if (GetEnvironmentVariableA("LOCALAPPDATA", env_buf, sizeof(env_buf)) > 0) {
        fs::path vp = fs::path(env_buf) / "openvr" / "openvrpaths.vrpath";
        std::error_code ec;
        if (fs::is_regular_file(vp, ec)) {
            try {
                std::ifstream ifs(vp);
                nlohmann::json j;
                ifs >> j;
                for (const auto& drv : j.value("external_drivers", nlohmann::json::array())) {
                    if (!drv.is_string()) continue;
                    std::string s = drv.get<std::string>();
                    std::string sl = s;
                    std::transform(sl.begin(), sl.end(), sl.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                    if (sl.find("vive_ultimate_tracker") != std::string::npos || sl.find("viveutopenvrdriver") != std::string::npos) {
                        fs::path p(s);
                        // Walk up from ...\VIVE Ultimate Tracker\ViveUTOpenVrDriver\vive_ultimate_tracker
                        for (int up = 0; up < 4 && p.has_parent_path(); ++up) {
                            p = p.parent_path();
                            candidates.push_back(p / "ViveUTUpdateManager" / "UTCollectLog" / "Tools" / "TrackerLogRetriever" / "UTLogRetriever.exe");
                            candidates.push_back(p / "VIVE Ultimate Tracker" / "ViveUTUpdateManager" / "UTCollectLog" / "Tools" / "TrackerLogRetriever" / "UTLogRetriever.exe");
                        }
                    }
                }
            } catch (...) {
            }
        }
    }

    // 2. Standard fallback locations
    candidates.emplace_back(R"(C:\Program Files (x86)\VIVE\VIVE Hub\VIVE Ultimate Tracker\ViveUTUpdateManager\UTCollectLog\Tools\TrackerLogRetriever\UTLogRetriever.exe)");
    candidates.emplace_back(R"(C:\Program Files\VIVE\VIVE Hub\VIVE Ultimate Tracker\ViveUTUpdateManager\UTCollectLog\Tools\TrackerLogRetriever\UTLogRetriever.exe)");
    candidates.emplace_back(R"(C:\Program Files\VIVE Hub\VIVE Ultimate Tracker\ViveUTUpdateManager\UTCollectLog\Tools\TrackerLogRetriever\UTLogRetriever.exe)");

    for (const auto& c : candidates) {
        std::error_code ec;
        if (fs::is_regular_file(c, ec)) return c.string();
    }
    return "";
}

bool extract_vut_map_from_tgz(const std::string& tgz_path, const std::string& out_dir, std::string& map_db_out, std::string& err_out, UiLang lang) {
    namespace fs = std::filesystem;
    map_db_out.clear();
    std::error_code ec;
    if (!fs::is_regular_file(tgz_path, ec)) {
        err_out = "VUT archive not found: " + tgz_path;
        return false;
    }

    // 1. List archive entries and select ONLY unencrypted map_*.db (never kf_*.db!)
    int ec_list = 0;
    std::string listing = run_process_capture("tar.exe -tzf \"" + tgz_path + "\"", ec_list, 30000);
    if (ec_list != 0 || listing.empty()) {
        err_out = fmt_lang(lang,
            "Failed to read VUT map archive (tar.exe exit %d).",
            "无法读取 VUT 地图归档内容（tar.exe 退出码 %d）。",
            "VUT マップアーカイブを読み取れません（tar.exe 終了コード %d）。",
            "VUT 맵 아카이브를 읽지 못했습니다(tar.exe 종료 코드 %d).", ec_list);
        return false;
    }

    std::string chosen_entry;
    std::istringstream iss(listing);
    std::string line;
    while (std::getline(iss, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) line.pop_back();
        if (line.empty()) continue;
        // Reject unsafe archive paths
        if (line.find("..") != std::string::npos || line[0] == '/' || line[0] == '\\') continue;
        fs::path ep(line);
        std::string fname = ep.filename().string();
        if (fname.rfind("map_", 0) == 0 && ep.extension() == ".db") {
            chosen_entry = line;
            break;
        }
    }
    if (chosen_entry.empty()) {
        err_out = pick_lang(lang,
            "No unencrypted room map (map_*.db) found in archive. Complete room mapping in VIVE Hub first.",
            "归档中未找到未加密的房间地图（map_*.db），请确认已在 VIVE Hub 完成房间建图。",
            "アーカイブ内にルームマップ（map_*.db）がありません。VIVE Hub でルームスキャンを完了してください。",
            "아카이브에 룸 맵(map_*.db)이 없습니다. 먼저 VIVE Hub에서 공간 매핑을 완료하세요.");
        return false;
    }

    fs::create_directories(out_dir, ec);
    int ec_ext = 0;
    run_process_capture("tar.exe -xzf \"" + tgz_path + "\" -C \"" + out_dir + "\" \"" + chosen_entry + "\"", ec_ext, 30000);
    fs::path extracted = fs::path(out_dir) / chosen_entry;
    if (ec_ext != 0 || !fs::is_regular_file(extracted, ec)) {
        err_out = fmt_lang(lang,
            "Failed to unpack room map (tar.exe exit %d).",
            "解压房间地图失败（tar.exe 退出码 %d）。",
            "ルームマップの展開に失敗しました（tar.exe 終了コード %d）。",
            "룸 맵 압축 해제 실패(tar.exe 종료 코드 %d).", ec_ext);
        return false;
    }

    // Copy flat to <out_dir>/<map_*.db> for clean single-level discovery
    fs::path flat_dst = fs::path(out_dir) / extracted.filename();
    if (flat_dst != extracted) {
        fs::copy_file(extracted, flat_dst, fs::copy_options::overwrite_existing, ec);
        if (!ec && fs::is_regular_file(flat_dst, ec)) {
            map_db_out = flat_dst.string();
            return true;
        }
    }
    map_db_out = extracted.string();
    return true;
}

bool pull_vut_map_via_vive_hub(const std::string& repo_root, std::string& map_db_out, std::string& msg_out, UiLang lang) {
    namespace fs = std::filesystem;
    map_db_out.clear();

    std::string retriever = find_vut_log_retriever();
    if (retriever.empty()) {
        msg_out = pick_lang(lang,
            "VIVE Hub export tool (UTLogRetriever.exe) not found. Please install VIVE Hub.",
            "未找到 VIVE Hub 的追踪器导出工具（UTLogRetriever.exe），请确认已安装 VIVE Hub。",
            "VIVE Hub のエクスポートツール（UTLogRetriever.exe）が見つかりません。VIVE Hub を確認してください。",
            "VIVE Hub 추출 도구(UTLogRetriever.exe)를 찾을 수 없습니다. VIVE Hub 설치를 확인하세요.");
        return false;
    }

    fs::path pull_dir = fs::path(repo_root) / "captures" / "vut_map";
    std::error_code ec;
    fs::create_directories(pull_dir, ec);

    // Invoke official VIVE Hub UTLogRetriever.exe (-LogFolder:<dir> -getmap)
    int rc = 0;
    std::string cmd = "\"" + retriever + "\" \"-LogFolder:" + pull_dir.string() + "\" -getmap";
    std::string out = run_process_capture(cmd, rc, 60000);

    if (out.find("currently not OET connected") != std::string::npos ||
        out.find("Fail to get usb device") != std::string::npos) {
        bool any_tgz = false;
        for (const auto& ent : fs::directory_iterator(pull_dir, ec)) {
            if (ent.is_regular_file(ec) && ent.path().filename().string().rfind("hdlog_", 0) == 0 && ent.path().extension() == ".tgz") {
                any_tgz = true;
                break;
            }
        }
        if (!any_tgz) {
            msg_out = pick_lang(lang,
                "No USB-connected VUT tracker detected. Connect any 1 tracker to PC via USB-C and retry.",
                "未检测到 USB 直连的 VUT 追踪器。请用 USB-C 线将任意 1 个追踪器直连电脑后重试。",
                "USB 接続された VUT トラッカーが見つかりません。1 台を USB-C で PC に直結して再試行してください。",
                "USB로 연결된 VUT 트래커가 없습니다. 트래커 1대를 USB-C로 PC에 직접 연결한 뒤 다시 시도하세요.");
            return false;
        }
    }

    // Locate the newest hdlog_*.tgz pulled by UTLogRetriever
    fs::path newest_tgz;
    fs::file_time_type newest_mt{};
    for (const auto& ent : fs::directory_iterator(pull_dir, ec)) {
        if (!ent.is_regular_file(ec)) continue;
        std::string name = ent.path().filename().string();
        if (name.rfind("hdlog_", 0) == 0 && ent.path().extension() == ".tgz") {
            auto mt = ent.last_write_time(ec);
            if (newest_tgz.empty() || mt > newest_mt) {
                newest_mt = mt;
                newest_tgz = ent.path();
            }
        }
    }
    if (newest_tgz.empty()) {
        msg_out = pick_lang(lang,
            "Failed to pull map archive from tracker. Ensure tracker is powered on via USB-C and mapped in VIVE Hub.",
            "未能从追踪器拉取地图包。请确认追踪器已通过 USB 直连电脑、开机亮灯并已完成 VIVE Hub 房间建图。",
            "トラッカーからマップを取得できませんでした。電源オン・USB-C 直結・VIVE Hub マッピング完了を確認してください。",
            "트래커에서 맵을 가져오지 못했습니다. 전원, USB-C 직결, VIVE Hub 공간 매핑 완료 여부를 확인하세요.");
        return false;
    }

    std::string err;
    fs::path extract_dir = pull_dir / "extracted";
    if (!extract_vut_map_from_tgz(newest_tgz.string(), extract_dir.string(), map_db_out, err, lang)) {
        msg_out = err;
        return false;
    }

    msg_out = fmt_lang(lang,
        "Extracted tracker room map successfully (%s).",
        "已成功从 VUT 追踪器提取房间地图（%s）。",
        "VUT トラッカーのルームマップを抽出しました（%s）。",
        "VUT 트래커 공간 맵 추출 완료(%s).",
        fs::path(map_db_out).filename().string().c_str());
    return true;
}

VutAssetStatus discover_vut_assets(const std::string& repo_root) {
    namespace fs = std::filesystem;
    VutAssetStatus st;
    char env_buf[1024]{};

    std::string retriever = find_vut_log_retriever();
    if (!retriever.empty()) {
        st.retriever_found = true;
        st.retriever_path = retriever;
    }

    std::vector<fs::path> cal_cands;
    cal_cands.emplace_back(R"(C:\ProgramData\HTC\ViveSoftware\ViveUltimateTracker\config\Calibration.json)");
    if (GetEnvironmentVariableA("APPDATA", env_buf, sizeof(env_buf)) > 0) {
        cal_cands.push_back(fs::path(env_buf) / "HTC" / "ViveHub" / "ViveUltimateTracker" / "Calibration.json");
    }
    for (const auto& p : cal_cands) {
        std::error_code ec;
        if (fs::is_regular_file(p, ec)) {
            st.calib_found = true;
            st.calib_path = p.string();
            break;
        }
    }

    std::vector<fs::path> search_dirs;
    search_dirs.push_back(fs::path(repo_root) / "captures");
    if (!retriever.empty()) {
        search_dirs.push_back(fs::path(retriever).parent_path() / "DownloadedLog");
    }
    if (GetEnvironmentVariableA("APPDATA", env_buf, sizeof(env_buf)) > 0) {
        search_dirs.push_back(fs::path(env_buf) / "HTC" / "ViveHub");
    }
    search_dirs.emplace_back(R"(C:\ProgramData\HTC\ViveSoftware\ViveUltimateTracker)");

    fs::file_time_type newest_db_mt{};
    fs::path newest_tgz;
    fs::file_time_type newest_tgz_mt{};
    for (const auto& d : search_dirs) {
        std::error_code ec;
        if (!fs::is_directory(d, ec)) continue;
        for (auto it = fs::recursive_directory_iterator(d, fs::directory_options::skip_permission_denied, ec);
             it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (it.depth() > 3) { it.disable_recursion_pending(); continue; }
            if (!it->is_regular_file(ec)) continue;
            std::string name = it->path().filename().string();
            if (name.rfind("map_", 0) == 0 && it->path().extension() == ".db") {
                auto mt = it->last_write_time(ec);
                if (!st.map_found || mt > newest_db_mt) {
                    newest_db_mt = mt;
                    st.map_found = true;
                    st.map_path = it->path().string();
                }
            } else if (name.rfind("hdlog_", 0) == 0 && it->path().extension() == ".tgz") {
                st.archive_count++;
                auto mt = it->last_write_time(ec);
                if (newest_tgz.empty() || mt > newest_tgz_mt) {
                    newest_tgz_mt = mt;
                    newest_tgz = it->path();
                }
            }
        }
    }

    // Auto-extract map_*.db if user already has an hdlog_*.tgz (e.g. from VIVE Hub or captures/) and no newer .db
    if (!newest_tgz.empty() && (!st.map_found || newest_tgz_mt > newest_db_mt)) {
        std::string extracted_db, err;
        fs::path out_dir = fs::path(repo_root) / "captures" / "vut_map" / "extracted";
        if (extract_vut_map_from_tgz(newest_tgz.string(), out_dir.string(), extracted_db, err)) {
            st.map_found = true;
            st.map_path = extracted_db;
        }
    }
    return st;
}

} // namespace ts
