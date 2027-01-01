#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

#include "app/sync_engine.hpp"
#include "ui/dx11_host.hpp"
#include "vr/openvr_bridge.hpp"
#include "vr/spacecal_ipc.hpp"

namespace {

std::string detect_repo_root() {
    namespace fs = std::filesystem;
    char exe_buf[MAX_PATH]{};
    GetModuleFileNameA(nullptr, exe_buf, MAX_PATH);
    fs::path start = fs::path(exe_buf).parent_path();
    fs::path dir = start;
    for (int i = 0; i < 4; ++i) {
        if (fs::is_directory(dir / "captures")) {
            return dir.string();
        }
        if (!dir.has_parent_path()) break;
        dir = dir.parent_path();
    }
    dir = start;
    for (int i = 0; i < 4; ++i) {
        if (fs::exists(dir / "manifest.vrmanifest") || fs::exists(dir / "assets" / "icon.png")) {
            return dir.string();
        }
        if (!dir.has_parent_path()) break;
        dir = dir.parent_path();
    }
    return fs::current_path().string();
}

void attach_parent_console_if_cli(int argc) {
    if (argc <= 1) return;
    HANDLE h_out = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE h_err = GetStdHandle(STD_ERROR_HANDLE);
    bool out_unknown = (!h_out || h_out == INVALID_HANDLE_VALUE || GetFileType(h_out) == FILE_TYPE_UNKNOWN);
    bool err_unknown = (!h_err || h_err == INVALID_HANDLE_VALUE || GetFileType(h_err) == FILE_TYPE_UNKNOWN);
    if (out_unknown) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            std::freopen("CONOUT$", "w", stdout);
            if (err_unknown) {
                std::freopen("CONOUT$", "w", stderr);
            }
            SetConsoleOutputCP(CP_UTF8);
        }
    } else if (GetFileType(h_out) == FILE_TYPE_CHAR) {
        SetConsoleOutputCP(CP_UTF8);
    }
}

} // namespace

int main(int argc, char** argv) {
    attach_parent_console_if_cli(argc);

    std::string repo_root = detect_repo_root();
    bool overlay_only = false;
    bool headless_check = false;
    bool status_only = false;
    bool install_manifest = false;
    bool uninstall_manifest = false;
    bool install_driver = false;
    bool uninstall_driver = false;
    bool pull_vut_map = false;
    bool pull_quest_adb = false;
    bool install_apk = false;
    std::string adb_target;
    bool autolaunch = false;
    std::string render_preview_dir;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--overlay-only") overlay_only = true;
        else if (a == "--headless-check") headless_check = true;
        else if (a == "--status") status_only = true;
        else if (a == "--install-manifest") install_manifest = true;
        else if (a == "--uninstall-manifest") uninstall_manifest = true;
        else if (a == "--install-driver") install_driver = true;
        else if (a == "--uninstall-driver") uninstall_driver = true;
        else if (a == "--pull-vut-map") pull_vut_map = true;
        else if (a == "--pull-quest-adb") {
            pull_quest_adb = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') adb_target = argv[++i];
        } else if (a == "--install-apk") {
            install_apk = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') adb_target = argv[++i];
        } else if (a == "--autolaunch") autolaunch = true;
        else if (a == "--render-preview" && i + 1 < argc) render_preview_dir = argv[++i];
    }

    std::string manifest_path = repo_root + "/manifest.vrmanifest";
    std::string driver_dir = repo_root + "/driver/trackersync";
    if (install_driver) {
        std::string msg;
        bool ok = ts::register_native_driver(driver_dir, msg);
        std::printf("%s\n", msg.c_str());
        return ok ? 0 : 1;
    }
    if (uninstall_driver) {
        std::string msg;
        bool ok = ts::unregister_native_driver(driver_dir, msg);
        std::printf("%s\n", msg.c_str());
        return ok ? 0 : 1;
    }
    if (install_manifest) {
        std::string msg;
        bool ok = ts::OpenVRBridge::install_manifest(manifest_path, "trackersync.overlay", autolaunch, msg);
        std::printf("%s\n", msg.c_str());
        return ok ? 0 : 1;
    }
    if (uninstall_manifest) {
        std::string msg;
        bool ok = ts::OpenVRBridge::uninstall_manifest(manifest_path, msg);
        std::printf("%s\n", msg.c_str());
        return ok ? 0 : 1;
    }

    if (pull_vut_map) {
        std::string db, msg;
        bool ok = ts::pull_vut_map_via_vive_hub(repo_root, db, msg, ts::detect_system_ui_lang());
        std::printf("%s\n", msg.c_str());
        return ok ? 0 : 1;
    }
    if (pull_quest_adb) {
        std::string msg;
        bool ok = ts::adb_pull_quest_assets(repo_root, adb_target, msg, ts::detect_system_ui_lang());
        std::printf("%s\n", msg.c_str());
        return ok ? 0 : 1;
    }
    if (install_apk) {
        ts::UiLang cli_lang = ts::detect_system_ui_lang();
        namespace fs = std::filesystem;
        std::string apk_path;
        for (const auto& c : {fs::path(repo_root) / "trackersync-qp-agent.apk",
                              fs::path(repo_root) / ".." / "trackersync-quest-agent" / "dist" / "trackersync-qp-agent.apk"}) {
            if (fs::is_regular_file(c)) { apk_path = c.string(); break; }
        }
        if (apk_path.empty()) {
            std::printf("%s\n", ts::pick_lang(cli_lang,
                "trackersync-qp-agent.apk not found. Place it next to TrackerSync.exe.",
                "未找到 trackersync-qp-agent.apk，请先下载并放到程序同目录。",
                "trackersync-qp-agent.apk が見つかりません。本アプリと同フォルダに置いてください。",
                "trackersync-qp-agent.apk를 찾을 수 없습니다. 앱 폴더에 복사하세요."));
            return 1;
        }
        std::string msg;
        if (!adb_target.empty() && adb_target.find(':') != std::string::npos) {
            std::string cmsg;
            ts::adb_connect(adb_target, cmsg);
        }
        if (adb_target.empty()) {
            auto st = ts::adb_probe_status();
            if (!st.devices.empty()) adb_target = st.devices[0];
            else if (!st.unauthorized.empty()) {
                std::printf("%s\n", ts::fmt_lang(cli_lang,
                    "Headset (%s) USB debugging unauthorized. Put on headset and tap Always Allow.",
                    "检测到头显（%s）未授权 USB 调试，请戴上头显点“始终允许”后重试。",
                    "ヘッドセット（%s）の USB デバッグが未許可です。ヘッドセット内で許可してください。",
                    "헤드셋(%s) USB 디버깅 미승인. 헤드셋에서 '항상 허용'을 선택하세요.",
                    st.unauthorized[0].c_str()).c_str());
                return 1;
            }
        }
        bool ok = ts::adb_install_apk(adb_target, apk_path, msg, cli_lang);
        std::printf("%s\n", ok ? ts::pick_lang(cli_lang,
            "Headset app installed and launched. Approve Magisk Root once inside headset.",
            "头显端 App 安装并启动成功。请戴上头显在 Magisk 弹窗点允许一次。",
            "ヘッドセットアプリを導入・起動しました。ヘッドセット内で Magisk を一度許可してください。",
            "헤드셋 앱 설치 및 실행 완료. 헤드셋에서 Magisk Root를 한 번 허용하세요.") : msg.c_str());
        return ok ? 0 : 1;
    }

    // Single-instance guard for interactive Desktop / Overlay runs so SteamVR's --overlay-only
    // never collides with an already-running Desktop window over the same overlay key or driver pipe.
    HANDLE h_single_mutex = nullptr;
    if (!status_only && !headless_check && render_preview_dir.empty()) {
        h_single_mutex = CreateMutexW(nullptr, TRUE, L"Local\\TrackerSyncSingleInstanceV1");
        if (h_single_mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
            if (!overlay_only) {
                HWND existing = FindWindowW(L"TrackerSyncWnd", nullptr);
                if (existing) {
                    if (IsIconic(existing)) ShowWindow(existing, SW_RESTORE);
                    ShowWindow(existing, SW_SHOW);
                    SetForegroundWindow(existing);
                }
            }
            CloseHandle(h_single_mutex);
            return 0;
        }
    }

    ts::SyncEngine engine(repo_root);
    if (status_only) {
        std::printf("%s", engine.format_cli_status().c_str());
        if (h_single_mutex) CloseHandle(h_single_mutex);
        return 0;
    }

    ts::HostOptions opts;
    opts.overlay_only = overlay_only;
    opts.headless_check = headless_check;
    opts.render_preview_dir = render_preview_dir;
    opts.icon_path = repo_root + "/assets/icon.png";
    int rc = ts::run_dx11_host(engine, opts);
    if (h_single_mutex) CloseHandle(h_single_mutex);
    return rc;
}

#ifdef _WIN32
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    return main(__argc, __argv);
}
#endif
