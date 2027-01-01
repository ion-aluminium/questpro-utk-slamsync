#include "ui/dx11_host.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windowsx.h>
#include <tlhelp32.h>
#include <d3d11.h>
#include <dwmapi.h>

#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

#include "imgui.h"
#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"
#include "ui/app_ui.hpp"
#include "vr/openvr_bridge.hpp"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace ts {
namespace {

constexpr int kWinW = 1040;
constexpr int kWinH = 670;
constexpr int kOvW = 1040;
constexpr int kOvH = 670;
constexpr int kMinWinW = 880;
constexpr int kMinWinH = 580;
constexpr int kResizeBorderPx = 6;
constexpr int kAppIconResId = 101;

ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;
IDXGISwapChain* g_swap = nullptr;
ID3D11RenderTargetView* g_main_rtv = nullptr;
ID3D11Texture2D* g_ov_tex = nullptr;
ID3D11RenderTargetView* g_ov_rtv = nullptr;

void cleanup_main_rtv() {
    if (g_main_rtv) { g_main_rtv->Release(); g_main_rtv = nullptr; }
}

void create_main_rtv() {
    if (!g_swap || !g_device) return;
    ID3D11Texture2D* back = nullptr;
    if (SUCCEEDED(g_swap->GetBuffer(0, IID_PPV_ARGS(&back))) && back) {
        g_device->CreateRenderTargetView(back, nullptr, &g_main_rtv);
        back->Release();
    }
}

bool create_overlay_target() {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = kOvW;
    td.Height = kOvH;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(g_device->CreateTexture2D(&td, nullptr, &g_ov_tex))) return false;
    if (FAILED(g_device->CreateRenderTargetView(g_ov_tex, nullptr, &g_ov_rtv))) return false;
    return true;
}

bool create_device_d3d(HWND hwnd, bool with_swapchain) {
    UINT flags = 0;
    D3D_FEATURE_LEVEL level{};
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};

    if (with_swapchain) {
        DXGI_SWAP_CHAIN_DESC sd{};
        sd.BufferCount = 2;
        sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.BufferDesc.RefreshRate.Numerator = 60;
        sd.BufferDesc.RefreshRate.Denominator = 1;
        sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.OutputWindow = hwnd;
        sd.SampleDesc.Count = 1;
        sd.Windowed = TRUE;
        sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        HRESULT hr = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 2,
            D3D11_SDK_VERSION, &sd, &g_swap, &g_device, &level, &g_ctx);
        if (FAILED(hr)) return false;
        create_main_rtv();
    } else {
        HRESULT hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 2,
            D3D11_SDK_VERSION, &g_device, &level, &g_ctx);
        if (FAILED(hr)) return false;
    }
    return create_overlay_target();
}

void cleanup_d3d() {
    if (g_ov_rtv) { g_ov_rtv->Release(); g_ov_rtv = nullptr; }
    if (g_ov_tex) { g_ov_tex->Release(); g_ov_tex = nullptr; }
    cleanup_main_rtv();
    if (g_swap) { g_swap->Release(); g_swap = nullptr; }
    if (g_ctx) { g_ctx->Release(); g_ctx = nullptr; }
    if (g_device) { g_device->Release(); g_device = nullptr; }
}

bool is_vrserver_running() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    bool found = false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"vrserver.exe") == 0) {
                found = true;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

LRESULT WINAPI wnd_proc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) return true;
    switch (msg) {
        case WM_NCCALCSIZE:
            if (wParam == TRUE) {
                auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
                if (IsZoomed(hWnd)) {
                    HMONITOR mon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
                    MONITORINFO mi{};
                    mi.cbSize = sizeof(mi);
                    if (GetMonitorInfoW(mon, &mi)) {
                        params->rgrc[0] = mi.rcWork;
                    }
                }
                return 0;
            }
            break;
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = kMinWinW;
            mmi->ptMinTrackSize.y = kMinWinH;
            HMONITOR mon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(mon, &mi)) {
                mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
                mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
                mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
                mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
            }
            return 0;
        }
        case WM_NCHITTEST: {
            if (!IsZoomed(hWnd)) {
                RECT rc{};
                GetWindowRect(hWnd, &rc);
                const int x = GET_X_LPARAM(lParam);
                const int y = GET_Y_LPARAM(lParam);
                const bool left   = (x >= rc.left   && x < rc.left   + kResizeBorderPx);
                const bool right  = (x <= rc.right  && x > rc.right  - kResizeBorderPx);
                const bool top    = (y >= rc.top    && y < rc.top    + kResizeBorderPx);
                const bool bottom = (y <= rc.bottom && y > rc.bottom - kResizeBorderPx);
                if (top && left)     return HTTOPLEFT;
                if (top && right)    return HTTOPRIGHT;
                if (bottom && left)  return HTBOTTOMLEFT;
                if (bottom && right) return HTBOTTOMRIGHT;
                if (left)            return HTLEFT;
                if (right)           return HTRIGHT;
                if (top)             return HTTOP;
                if (bottom)          return HTBOTTOM;
            }
            return HTCLIENT;
        }
        case WM_SIZE:
            if (g_device && wParam != SIZE_MINIMIZED) {
                cleanup_main_rtv();
                g_swap->ResizeBuffers(0, LOWORD(lParam), HIWORD(lParam), DXGI_FORMAT_UNKNOWN, 0);
                create_main_rtv();
            }
            return 0;
        case WM_SYSCOMMAND:
            if ((wParam & 0xfff0) == SC_KEYMENU) return 0;
            break;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

void load_ui_fonts(ImGuiIO& io) {
    io.Fonts->TexDesiredWidth = 4096;

    bool base_loaded = false;
    const char* zh_fonts[] = {
        R"(C:\Windows\Fonts\msyh.ttc)",
        R"(C:\Windows\Fonts\msyhbd.ttc)",
        R"(C:\Windows\Fonts\simhei.ttf)",
    };
    for (const char* f : zh_fonts) {
        if (std::filesystem::exists(f)) {
            ImFontConfig cfg;
            cfg.OversampleH = 1;
            cfg.OversampleV = 1;
            io.Fonts->AddFontFromFileTTF(f, 16.5f, &cfg, io.Fonts->GetGlyphRangesChineseFull());
            base_loaded = true;
            break;
        }
    }
    if (!base_loaded && std::filesystem::exists(R"(C:\Windows\Fonts\segoeui.ttf)")) {
        io.Fonts->AddFontFromFileTTF(R"(C:\Windows\Fonts\segoeui.ttf)", 16.0f);
        base_loaded = true;
    }

    if (base_loaded) {
        const char* ja_fonts[] = {
            R"(C:\Windows\Fonts\YuGothR.ttc)",
            R"(C:\Windows\Fonts\meiryo.ttc)",
        };
        for (const char* f : ja_fonts) {
            if (std::filesystem::exists(f)) {
                ImFontConfig ja_cfg;
                ja_cfg.MergeMode = true;
                ja_cfg.OversampleH = 1;
                ja_cfg.OversampleV = 1;
                io.Fonts->AddFontFromFileTTF(f, 16.5f, &ja_cfg, io.Fonts->GetGlyphRangesJapanese());
                break;
            }
        }
        const char* ko_fonts[] = {
            R"(C:\Windows\Fonts\malgun.ttf)",
            R"(C:\Windows\Fonts\gulim.ttc)",
        };
        for (const char* f : ko_fonts) {
            if (std::filesystem::exists(f)) {
                ImFontConfig ko_cfg;
                ko_cfg.MergeMode = true;
                ko_cfg.OversampleH = 1;
                ko_cfg.OversampleV = 1;
                io.Fonts->AddFontFromFileTTF(f, 16.5f, &ko_cfg, io.Fonts->GetGlyphRangesKorean());
                break;
            }
        }
    }
}

bool save_dx11_texture_bmp(ID3D11Texture2D* tex, int w, int h, const std::string& path) {
    if (!g_device || !g_ctx || !tex || w <= 0 || h <= 0) return false;
    D3D11_TEXTURE2D_DESC sd{};
    sd.Width = static_cast<UINT>(w);
    sd.Height = static_cast<UINT>(h);
    sd.MipLevels = 1;
    sd.ArraySize = 1;
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

    ID3D11Texture2D* staging = nullptr;
    if (FAILED(g_device->CreateTexture2D(&sd, nullptr, &staging)) || !staging) return false;
    g_ctx->CopyResource(staging, tex);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(g_ctx->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) {
        staging->Release();
        return false;
    }

    const uint32_t row_stride = static_cast<uint32_t>((w * 3 + 3) & ~3);
    const uint32_t img_bytes = row_stride * static_cast<uint32_t>(h);
    const uint32_t file_bytes = 54u + img_bytes;

    std::vector<uint8_t> bmp(file_bytes, 0);
    bmp[0] = 'B'; bmp[1] = 'M';
    auto wr32 = [&](size_t off, uint32_t v) {
        bmp[off] = static_cast<uint8_t>(v & 0xffu);
        bmp[off + 1] = static_cast<uint8_t>((v >> 8) & 0xffu);
        bmp[off + 2] = static_cast<uint8_t>((v >> 16) & 0xffu);
        bmp[off + 3] = static_cast<uint8_t>((v >> 24) & 0xffu);
    };
    auto wr16 = [&](size_t off, uint16_t v) {
        bmp[off] = static_cast<uint8_t>(v & 0xffu);
        bmp[off + 1] = static_cast<uint8_t>((v >> 8) & 0xffu);
    };
    wr32(2, file_bytes);
    wr32(10, 54u);
    wr32(14, 40u);
    wr32(18, static_cast<uint32_t>(w));
    wr32(22, static_cast<uint32_t>(h));
    wr16(26, 1u);
    wr16(28, 24u);
    wr32(34, img_bytes);

    const auto* src = static_cast<const uint8_t*>(mapped.pData);
    for (int y = 0; y < h; ++y) {
        const uint8_t* srow = src + static_cast<size_t>(h - 1 - y) * mapped.RowPitch;
        uint8_t* drow = bmp.data() + 54u + static_cast<size_t>(y) * row_stride;
        for (int x = 0; x < w; ++x) {
            drow[x * 3 + 0] = srow[x * 4 + 2]; // B
            drow[x * 3 + 1] = srow[x * 4 + 1]; // G
            drow[x * 3 + 2] = srow[x * 4 + 0]; // R
        }
    }

    g_ctx->Unmap(staging, 0);
    staging->Release();

    std::filesystem::path p(path);
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path());
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs.write(reinterpret_cast<const char*>(bmp.data()), static_cast<std::streamsize>(bmp.size()));
    return ofs.good();
}

} // namespace

int run_dx11_host(SyncEngine& engine, const HostOptions& opts) {
    // 1. Register custom frameless borderless Win32 window with embedded application icon
    HINSTANCE hinst = GetModuleHandleW(nullptr);
    HICON h_icon = static_cast<HICON>(LoadImageW(hinst, MAKEINTRESOURCEW(kAppIconResId), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED));
    HICON h_icon_sm = static_cast<HICON>(LoadImageW(hinst, MAKEINTRESOURCEW(kAppIconResId), IMAGE_ICON, 16, 16, LR_SHARED));
    if (!h_icon) h_icon = LoadIconW(nullptr, IDI_APPLICATION);
    if (!h_icon_sm) h_icon_sm = h_icon;

    WNDCLASSEXW wc{
        sizeof(wc), CS_CLASSDC | CS_DBLCLKS, wnd_proc, 0, 0, hinst,
        h_icon, LoadCursorW(nullptr, IDC_ARROW), nullptr, nullptr, L"TrackerSyncWnd", h_icon_sm
    };
    RegisterClassExW(&wc);
    const bool offscreen_only = opts.overlay_only || opts.headless_check || !opts.render_preview_dir.empty();
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    const int wx = wa.left + std::max<int>(0, static_cast<int>((wa.right - wa.left) - kWinW) / 2);
    const int wy = wa.top + std::max<int>(0, static_cast<int>((wa.bottom - wa.top) - kWinH) / 2);
    DWORD style = WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN;
    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, L"TrackerSync", style, wx, wy, kWinW, kWinH, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) return 1;

    // Native DWM drop shadow, dark mode, and Windows 11 rounded corners on frameless window
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
    DWORD corner_pref = 2 /*DWMWCP_ROUND*/;
    DwmSetWindowAttribute(hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner_pref, sizeof(corner_pref));
    const MARGINS shadow_margins{1, 1, 1, 1};
    DwmExtendFrameIntoClientArea(hwnd, &shadow_margins);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);

    if (!create_device_d3d(hwnd, !offscreen_only)) {
        cleanup_d3d();
        DestroyWindow(hwnd);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        std::fprintf(stderr, "Failed to initialize DirectX 11.\n");
        return 2;
    }

    if (!offscreen_only) {
        ShowWindow(hwnd, SW_SHOWDEFAULT);
        UpdateWindow(hwnd);
    }

    // 2. Setup Dear ImGui
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    load_ui_fonts(io);
    const bool init_light = (engine.settings().theme == "light");
    apply_trackersync_theme(init_light);
    BOOL dark_attr = init_light ? FALSE : TRUE;
    DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark_attr, sizeof(dark_attr));

    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_device, g_ctx);

    // 3. Connect SteamVR Dashboard Overlay (graceful fallback to Desktop-only + live auto-reconnect)
    OpenVRBridge vr;
    auto try_connect_vr = [&](std::string& err_out, bool fatal_overlay_err) -> bool {
        if (!vr.init(true, err_out)) return false;
        std::string ov_err;
        if (!vr.create_dashboard_overlay("trackersync.overlay", "TrackerSync", opts.icon_path, 2.2f,
                                         static_cast<float>(kOvW), static_cast<float>(kOvH), ov_err)) {
            std::fprintf(stderr, "[WARN] Overlay creation failed: %s\n", ov_err.c_str());
            if (fatal_overlay_err) {
                vr.shutdown();
                err_out = ov_err;
                return false;
            }
        }
        engine.set_shared_vr(&vr);
        return true;
    };

    std::string vr_err;
    if (!try_connect_vr(vr_err, opts.headless_check) && opts.headless_check) {
        std::fprintf(stderr, "Headless check failed: %s\n", vr_err.c_str());
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        cleanup_d3d();
        DestroyWindow(hwnd);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return 3;
    }

    UiViewState view;
    bool last_dwm_light = init_light;
    auto theme_clear_col = [](bool is_light, float out[4]) {
        if (is_light) {
            out[0] = 0.980f; out[1] = 0.980f; out[2] = 0.980f; out[3] = 1.0f; // #FAFAFA
        } else {
            out[0] = 0.035f; out[1] = 0.035f; out[2] = 0.043f; out[3] = 1.0f; // #09090B
        }
    };
    float clear_col[4] = {};
    theme_clear_col(init_light, clear_col);

    WindowHostCallbacks desktop_host;
    desktop_host.is_desktop = true;
    desktop_host.on_minimize = [hwnd]() { ShowWindow(hwnd, SW_MINIMIZE); };
    desktop_host.on_toggle_maximize = [hwnd]() { ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE); };
    desktop_host.on_close = [hwnd]() { PostMessageW(hwnd, WM_CLOSE, 0, 0); };
    desktop_host.on_begin_drag = [hwnd]() {
        ReleaseCapture();
        SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
    };

    if (!opts.render_preview_dir.empty()) {
        WindowHostCallbacks preview_host;
        preview_host.is_desktop = true;
        preview_host.is_maximized = false;

        const AppSettings orig_settings = engine.settings();
        auto set_preview_cfg = [&](const char* lang_code, const char* theme_code) {
            AppSettings s = engine.settings();
            s.language = lang_code;
            s.theme = theme_code;
            engine.update_settings(s);
            bool is_l = (std::string(theme_code) == "light");
            theme_clear_col(is_l, clear_col);
            view.theme_init = true;
            view.theme_light_t = is_l ? 1.0f : 0.0f;
            view.last_applied_theme = -1;
        };

        auto pump_frame = [&]() {
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            io.DisplaySize = ImVec2(static_cast<float>(kOvW), static_cast<float>(kOvH));
            io.DeltaTime = 1.0f / 60.0f;
            ImGui::NewFrame();
            render_trackersync_ui(engine, view, static_cast<float>(kOvW), static_cast<float>(kOvH), &preview_host);
            ImGui::Render();

            D3D11_VIEWPORT vp{0, 0, static_cast<float>(kOvW), static_cast<float>(kOvH), 0.0f, 1.0f};
            g_ctx->RSSetViewports(1, &vp);
            g_ctx->OMSetRenderTargets(1, &g_ov_rtv, nullptr);
            g_ctx->ClearRenderTargetView(g_ov_rtv, clear_col);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            g_ctx->Flush();
        };

        auto render_view_to_bmp = [&](const char* lang_code, const char* theme_code, int tab_idx, int modal_kind, float forced_snap_t, const std::string& filename) -> bool {
            set_preview_cfg(lang_code, theme_code);
            view.req_close_modals = true;
            pump_frame();
            view.req_close_modals = false;

            view.active_view = tab_idx;
            view.prev_active_view = tab_idx;
            view.user_picked_view = true;
            view.tab_pill_init = true;
            view.tab_pill_t = static_cast<float>(tab_idx);
            view.view_fade_t = 1.0f;
            view.intro_fit_started = true;
            view.req_open_guide = (modal_kind == 1);
            view.req_open_adb_dialog = (modal_kind == 2);
            view.req_open_vut_dialog = (modal_kind == 3);
            view.req_open_diagnostics = (modal_kind == 4);
            for (int f = 0; f < 16; ++f) {
                view.snap_anim_t = forced_snap_t;
                pump_frame();
            }
            return save_dx11_texture_bmp(g_ov_tex, kOvW, kOvH, opts.render_preview_dir + "/" + filename);
        };

        bool ok0 = render_view_to_bmp("en", "dark",  0, 0, 1.0f,  "view_align_dark_en.bmp");
        bool ok1 = render_view_to_bmp("en", "light", 0, 0, 1.0f,  "view_align_light_en.bmp");
        bool ok2 = render_view_to_bmp("zh", "light", 0, 0, 0.44f, "view_align_light_fitting_zh.bmp");
        bool ok3 = render_view_to_bmp("zh", "dark",  0, 0, 0.44f, "view_align_dark_fitting_zh.bmp");
        bool ok4 = render_view_to_bmp("en", "light", 1, 0, 1.0f,  "view_devices_light_en.bmp");
        bool ok5 = render_view_to_bmp("en", "dark",  1, 0, 1.0f,  "view_devices_dark_en.bmp");
        bool ok6 = render_view_to_bmp("en", "light", 0, 4, 1.0f,  "dialog_diag_light.bmp");

        // Restore user's original settings cleanly
        engine.update_settings(orig_settings);

        std::printf("[OK] render-preview: dark_en=%s light_en=%s light_fit_zh=%s dark_fit_zh=%s dev_light=%s dev_dark=%s diag_light=%s (%dx%d DX11)\n",
            ok0 ? "saved" : "FAIL", ok1 ? "saved" : "FAIL", ok2 ? "saved" : "FAIL",
            ok3 ? "saved" : "FAIL", ok4 ? "saved" : "FAIL", ok5 ? "saved" : "FAIL",
            ok6 ? "saved" : "FAIL", kOvW, kOvH);

        engine.set_shared_vr(nullptr);
        vr.shutdown();
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        cleanup_d3d();
        DestroyWindow(hwnd);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return (ok0 && ok1 && ok2 && ok3 && ok4 && ok5 && ok6) ? 0 : 5;
    }

    if (opts.headless_check) {
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        io.DisplaySize = ImVec2(static_cast<float>(kOvW), static_cast<float>(kOvH));
        ImGui::NewFrame();
        render_trackersync_ui(engine, view, static_cast<float>(kOvW), static_cast<float>(kOvH), nullptr);
        ImGui::Render();

        D3D11_VIEWPORT vp{0, 0, static_cast<float>(kOvW), static_cast<float>(kOvH), 0.0f, 1.0f};
        g_ctx->RSSetViewports(1, &vp);
        g_ctx->OMSetRenderTargets(1, &g_ov_rtv, nullptr);
        g_ctx->ClearRenderTargetView(g_ov_rtv, clear_col);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_ctx->Flush();

        bool sub_ok = vr.set_overlay_dx11_texture(g_ov_tex);
        std::printf("[OK] headless-check: DX11 ImGui %dx%d rendered and submitted to SteamVR overlay (ok=%s).\n",
            kOvW, kOvH, sub_ok ? "true" : "false");

        engine.set_shared_vr(nullptr);
        vr.shutdown();
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        cleanup_d3d();
        DestroyWindow(hwnd);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return sub_ok ? 0 : 4;
    }

    engine.start_background();
    bool running = true;
    ULONGLONG next_vr_retry_ms = vr.is_initialized() ? 0 : (GetTickCount64() + 2000);
    while (running) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) running = false;
        }
        if (!running) break;

        // Auto-connect / hot-reconnect only when vrserver.exe is actually running
        if (!vr.is_initialized()) {
            ULONGLONG now_ms = GetTickCount64();
            if (now_ms >= next_vr_retry_ms) {
                if (is_vrserver_running()) {
                    std::string rerr;
                    try_connect_vr(rerr, false);
                }
                next_vr_retry_ms = now_ms + 2500;
            }
        }

        bool ov_vis = vr.is_initialized() && vr.is_overlay_visible();
        bool win_vis = !opts.overlay_only && !IsIconic(hwnd);

        // Poll VR overlay mouse/quit events
        if (vr.is_initialized()) {
            std::vector<OverlayMouseEvent> vevs;
            vr.poll_events(vevs, static_cast<float>(kOvH));
            bool steamvr_quit = false;
            for (const auto& ev : vevs) {
                if (ev.type == OverlayMouseEvent::Type::Quit) {
                    if (opts.overlay_only) {
                        running = false;
                    } else {
                        steamvr_quit = true;
                    }
                    break;
                }
                if (ov_vis) {
                    if (ev.type == OverlayMouseEvent::Type::Move) io.AddMousePosEvent(ev.x, ev.y);
                    else if (ev.type == OverlayMouseEvent::Type::Down) io.AddMouseButtonEvent(0, true);
                    else if (ev.type == OverlayMouseEvent::Type::Up) io.AddMouseButtonEvent(0, false);
                }
            }
            if (steamvr_quit) {
                engine.set_shared_vr(nullptr);
                vr.shutdown();
                ov_vis = false;
                next_vr_retry_ms = GetTickCount64() + 3000;
            }
        }
        if (!running) break;

        // Low-load sleep when both desktop minimized and VR overlay hidden
        if (!ov_vis && !win_vis) {
            Sleep(120);
            continue;
        }

        if (ov_vis) {
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            io.DisplaySize = ImVec2(static_cast<float>(kOvW), static_cast<float>(kOvH));
            ImGui::NewFrame();
            render_trackersync_ui(engine, view, static_cast<float>(kOvW), static_cast<float>(kOvH), nullptr);
            ImGui::Render();

            D3D11_VIEWPORT vp{0, 0, static_cast<float>(kOvW), static_cast<float>(kOvH), 0.0f, 1.0f};
            g_ctx->RSSetViewports(1, &vp);
            g_ctx->OMSetRenderTargets(1, &g_ov_rtv, nullptr);
            g_ctx->ClearRenderTargetView(g_ov_rtv, clear_col);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            vr.set_overlay_dx11_texture(g_ov_tex);
        }

        if (win_vis && g_main_rtv) {
            bool cur_light = (engine.settings().theme == "light");
            if (cur_light != last_dwm_light) {
                last_dwm_light = cur_light;
                BOOL da = cur_light ? FALSE : TRUE;
                DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &da, sizeof(da));
            }
            theme_clear_col(cur_light, clear_col);

            RECT rc{};
            GetClientRect(hwnd, &rc);
            float w = static_cast<float>(std::max<LONG>(1, rc.right - rc.left));
            float h = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top));
            desktop_host.is_maximized = (IsZoomed(hwnd) != 0);
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            io.DisplaySize = ImVec2(w, h);
            ImGui::NewFrame();
            render_trackersync_ui(engine, view, w, h, &desktop_host);
            ImGui::Render();

            D3D11_VIEWPORT vp{0, 0, w, h, 0.0f, 1.0f};
            g_ctx->RSSetViewports(1, &vp);
            g_ctx->OMSetRenderTargets(1, &g_main_rtv, nullptr);
            g_ctx->ClearRenderTargetView(g_main_rtv, clear_col);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            g_swap->Present(1, 0);
        } else {
            Sleep(33);
        }
    }

    engine.stop_background();
    engine.set_shared_vr(nullptr);
    vr.shutdown();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    cleanup_d3d();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return 0;
}

} // namespace ts
