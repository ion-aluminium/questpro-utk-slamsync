# TrackerSync

[English](README.md) | 简体中文

用于 SteamVR 下 **Meta Quest Pro** 与 **VIVE Ultimate Tracker (VUT)** 的房间级自动校准工具。

不需要每次进游戏画 8 字，也不需要在墙上贴二维码。TrackerSync 会将头显和追踪器各自已有的三维房间地图做一次配准并保存房间锚点；之后重置视角或重启 SteamVR，追踪器都会直接恢复对齐。

<table>
  <tr>
    <td><img src="docs/images/preview-dark.png" alt="TrackerSync 黑夜主题" /></td>
    <td><img src="docs/images/preview-light.png" alt="TrackerSync 白天主题" /></td>
  </tr>
</table>

## 主要功能

- **一次房间对齐** — 匹配 Quest Pro 与 VUT 追踪器的三维房间点阵，在可交互 3D 视图里确认重合效果后再写入，支持一键撤销。
- **重置视角自动恢复** — 保存房间锚点后，游戏内重置视角会自动同步追踪器位置，也可随时点击 **头显位姿同步** 瞬间恢复。
- **桌面端 + SteamVR 面板** — 支持无边框 Windows 桌面端与头显内 SteamVR Dashboard 面板，内置白昼/黑夜双主题，支持简体中文、English、日本語、한국어。
- **开箱即用** — 安装时可选注册内置 SteamVR 驱动，也可直接兼容已安装的 OpenVR-SpaceCalibrator。

## 使用前提

- Windows 10 / 11（64 位）与 SteamVR
- **Meta Quest Pro**（需开启开发者模式并已获取 Magisk Root，用于读取头显相机标定与房间地图）
- **VIVE Ultimate Tracker**（已在 VIVE Hub 完成当前房间建图）

## 快速上手

1. 前往 [Releases](https://github.com/ion-aluminium/questpro-utk-slamsync/releases) 下载 **`TrackerSync-v0.1.0-alpha-Setup.exe`** 安装（也提供免安装 `.zip` 便携包）。
2. 启动 **TrackerSync**，打开 **设备与地图**（或点击顶部 **使用指引**）：
   - **Quest Pro**：用 USB-C 线连接电脑，打开 **ADB 安装与提取** 安装头显端 App（或直接提取标定与地图）。装好头显端 App 后，日常同步与校准全走 Wi-Fi，无需再插线。
   - **VUT 追踪器**：用 USB-C 线将任意 1 个开机状态的追踪器直连电脑，点击 **提取追踪器地图**（每个房间仅需提取一次）。
3. 切到 **SLAM 对齐**，戴上头显点击 **SLAM 房间对齐**，自然环视房间几秒钟，确认左侧三维点阵重合后点击 **应用对齐**。

完成后保持 **重置视角时自动头显位姿同步** 勾选即可，日常使用无需重复校准。

## 从源码编译

需要 CMake 3.20+、Ninja 与 MinGW-w64 或 MSVC：

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
.\build\trackersync_tests.exe
```

## 开源协议

基于 [MIT 协议](LICENSE) 开源。本项目与 Meta、HTC、Valve 无隶属关系。
