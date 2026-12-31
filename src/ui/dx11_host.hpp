#pragma once
// DirectX 11 dual-target host for Dear ImGui: Desktop Window + SteamVR Dashboard Overlay texture.
// Adaptive idle sleep ensures near-0% CPU/GPU overhead when minimized or overlay hidden.

#include <string>

#include "app/sync_engine.hpp"

namespace ts {

struct HostOptions {
    bool overlay_only = false;
    bool headless_check = false;
    std::string render_preview_dir;
    std::string icon_path;
};

int run_dx11_host(SyncEngine& engine, const HostOptions& opts);

} // namespace ts
