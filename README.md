# TrackerSync

English | [简体中文](README.zh-CN.md)

Automatic room-scale calibration for **Meta Quest Pro** and **VIVE Ultimate Trackers** in SteamVR.

Instead of waving a tracker in a figure-8 every session or sticking markers on your wall, TrackerSync aligns the two devices' existing 3D room maps once and saves a room anchor. After that, recentering your headset or restarting SteamVR restores tracker alignment in under a second.

<table>
  <tr>
    <td><img src="docs/images/preview-dark.png" alt="TrackerSync Dark Theme" /></td>
    <td><img src="docs/images/preview-light.png" alt="TrackerSync Light Theme" /></td>
  </tr>
</table>

## What it does

- **One-time room alignment** — Matches the 3D room map from your Quest Pro with the 3D room map from your VIVE Ultimate Trackers, shows an interactive 3D overlap preview, and applies the offset only after you confirm.
- **Instant Head-Pose Sync** — Once a room anchor is saved, TrackerSync automatically re-syncs your trackers when you recenter in VR, or whenever you click **Head-Pose Sync**.
- **Desktop & SteamVR Overlay** — Runs as a standalone Windows app and as a SteamVR Dashboard overlay, with Light / Dark themes and English, 简体中文, 日本語, and 한국어 interfaces.
- **Standalone or SpaceCalibrator compatible** — Includes a built-in SteamVR driver (optional during install), or works directly with OpenVR-SpaceCalibrator if you already have it installed.

## Requirements

- Windows 10 / 11 (64-bit) with SteamVR
- **Meta Quest Pro** with Developer Mode and root access (Magisk) to read its camera calibration and room map
- **VIVE Ultimate Trackers** with room mapping completed in VIVE Hub

## Quick Start

1. Download **`TrackerSync-v0.1.0-alpha-Setup.exe`** from [Releases](https://github.com/ion-aluminium/questpro-utk-slamsync/releases) and run the installer. *(A portable `.zip` is also available.)*
2. Open **TrackerSync** and go to **Devices & Maps** (or click **Guide** in the top bar):
   - **Quest Pro**: Connect via USB-C and open **ADB Setup & Pull** to install the companion app (or pull calibration and room maps directly). Once the companion app is installed, daily sync runs over Wi-Fi with no cable.
   - **VIVE Ultimate Tracker**: Plug any one powered-on tracker into your PC via USB-C and click **Pull Tracker Map** (only needed once per room).
3. Switch to **SLAM Align**, put on your headset, and click **SLAM Room Align**. Look around the room naturally for a few seconds, check the 3D point-cloud overlap, and click **Apply Alignment**.

From then on, **Auto Head-Pose Sync on recenter** keeps your trackers aligned automatically.

## Building from Source

Requires CMake 3.20+, Ninja, and MinGW-w64 or MSVC.

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
.\build\trackersync_tests.exe
```

## License

MIT — see [LICENSE](LICENSE).
Not affiliated with Meta, HTC, or Valve.
