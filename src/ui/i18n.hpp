#pragma once
// Multi-language UI localization (English, Simplified Chinese, Japanese, Korean) for TrackerSync.
// Zero per-frame heap allocations for UI labels; auto-detects Windows UI language when set to "auto".

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <cstdarg>
#include <cstdio>
#include <string>

namespace ts {

enum class UiLang : int {
    En = 0,
    Zh = 1,
    Ja = 2,
    Ko = 3,
};

inline UiLang detect_system_ui_lang() {
#ifdef _WIN32
    LANGID lid = GetUserDefaultUILanguage();
    switch (lid) {
        case 0x0804: // zh-CN
        case 0x0404: // zh-TW
        case 0x0C04: // zh-HK
        case 0x1004: // zh-SG
        case 0x1404: // zh-MO
            return UiLang::Zh;
        case 0x0411: // ja-JP
            return UiLang::Ja;
        case 0x0412: // ko-KR
            return UiLang::Ko;
        default: {
            WORD primary = PRIMARYLANGID(lid);
            if (primary == LANG_CHINESE) return UiLang::Zh;
            if (primary == LANG_JAPANESE) return UiLang::Ja;
            if (primary == LANG_KOREAN) return UiLang::Ko;
            return UiLang::En;
        }
    }
#else
    return UiLang::En;
#endif
}

inline UiLang resolve_ui_lang(const std::string& cfg_lang) {
    if (cfg_lang == "en") return UiLang::En;
    if (cfg_lang == "zh") return UiLang::Zh;
    if (cfg_lang == "ja") return UiLang::Ja;
    if (cfg_lang == "ko") return UiLang::Ko;
    return detect_system_ui_lang();
}

inline const char* ui_lang_code(UiLang lang) {
    switch (lang) {
        case UiLang::En: return "en";
        case UiLang::Zh: return "zh";
        case UiLang::Ja: return "ja";
        case UiLang::Ko: return "ko";
    }
    return "en";
}

inline const char* ui_lang_short_label(UiLang lang) {
    switch (lang) {
        case UiLang::En: return "EN";
        case UiLang::Zh: return "中文";
        case UiLang::Ja: return "日本語";
        case UiLang::Ko: return "한국어";
    }
    return "EN";
}

inline const char* pick_lang(UiLang lang, const char* en, const char* zh, const char* ja, const char* ko) {
    switch (lang) {
        case UiLang::En: return en;
        case UiLang::Zh: return zh;
        case UiLang::Ja: return ja;
        case UiLang::Ko: return ko;
    }
    return en;
}

inline std::string fmt_lang(UiLang lang, const char* en, const char* zh, const char* ja, const char* ko, ...) {
    const char* fmt = pick_lang(lang, en, zh, ja, ko);
    char buf[1024];
    va_list args;
    va_start(args, ko);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    return std::string(buf);
}

struct UiStrings {
    // Top bar
    const char* tab_slam_align;
    const char* tab_devices_maps;
    const char* btn_guide;
    const char* tooltip_lang;
    const char* status_trackers_fmt;

    // Blocker / warning banners
    const char* warn_spacecal_gui;
    const char* warn_map_changed;

    // Spatial canvas
    const char* canvas_empty_hint;
    const char* legend_headset_room;
    const char* legend_tracker_room;
    const char* legend_trackers;
    const char* metric_overlap_lbl;
    const char* metric_overlap_pending;
    const char* metric_lock_lbl;
    const char* lock_pending;
    const char* lock_strong;
    const char* lock_medium;
    const char* lock_weak;
    const char* metric_error_lbl;
    const char* metric_error_pending;

    // Action panel headlines & descriptions
    const char* headline_busy;
    const char* headline_preview;
    const char* desc_preview;
    const char* headline_aligned;
    const char* desc_aligned;
    const char* headline_ready;
    const char* desc_ready;

    // 4-step pipeline
    const char* stage_1;
    const char* stage_2;
    const char* stage_3;
    const char* stage_4;

    // Action panel buttons & concise hints
    const char* btn_apply_align;
    const char* btn_validate_preview;
    const char* btn_discard_preview;
    const char* btn_slam_room_align;
    const char* btn_rerun_slam_align;
    const char* hint_slam_room_align;
    const char* btn_head_pose_sync;
    const char* hint_head_pose_sync;
    const char* btn_drift_check;
    const char* drift_fmt;
    const char* drift_recalib;
    const char* drift_healthy;

    // Runtime & capture controls
    const char* chk_auto_recenter;
    const char* btn_rollback;
    const char* lbl_capture_mode;
    const char* radio_auto;
    const char* radio_manual;
    const char* lbl_look_frames;
    const char* btn_frame_fmt;
    const char* btn_capture_one;
    const char* btn_solve_preview;
    const char* btn_clear_frames;
    const char* lbl_captured_fmt;

    // View 2: Quest Pro card
    const char* chk_qp_connected;
    const char* chk_qp_calib;
    const char* chk_qp_map;
    const char* qp_submaps_fmt;
    const char* lbl_qp_ip;
    const char* hint_qp_ip;
    const char* btn_discover;
    const char* lbl_discovered;
    const char* btn_connect_sync;
    const char* btn_adb_setup;
    const char* hint_qp_first_run;

    // View 2: VUT card
    const char* chk_vut_connected_fmt;
    const char* chk_vut_calib;
    const char* chk_vut_map;
    const char* hint_vut_first_run;
    const char* btn_pull_vut_map;
    const char* btn_rescan;
    const char* btn_go_slam_align;
    const char* lbl_online_devices;
    const char* col_device;
    const char* col_serial;
    const char* col_battery;
    const char* col_status;
    const char* role_hmd;
    const char* role_vut;
    const char* role_left_ctrl;
    const char* role_right_ctrl;
    const char* role_tracker;
    const char* pose_ok;
    const char* pose_lost;

    // Advanced drawer
    const char* hdr_advanced;
    const char* chk_dry_run;
    const char* fmt_active_tf;
    const char* fmt_preview_tf;
    const char* fmt_fingerprint;

    // Shared modal UI
    const char* btn_close;
    const char* toast_copied;

    // Modal 1: Guide
    const char* modal_guide_title;
    const char* guide_intro;
    const char* guide_step1_title;
    const char* guide_step1_desc;
    const char* guide_btn_adb;
    const char* guide_btn_discover;
    const char* guide_step2_title;
    const char* guide_step2_desc;
    const char* guide_btn_vut;
    const char* guide_step3_title;
    const char* guide_step3_desc;
    const char* guide_btn_go_align;

    // Modal 2: ADB
    const char* modal_adb_title;
    const char* adb_step1;
    const char* adb_step2;
    const char* adb_step3;
    const char* adb_ready_ok;
    const char* adb_missing;
    const char* adb_connected_fmt;
    const char* adb_unauth_fmt;
    const char* adb_none;
    const char* btn_refresh_adb;
    const char* hint_adb_addr;
    const char* btn_adb_pull_all;
    const char* btn_adb_install_apk;
    const char* lbl_adb_manual_cmds;
    const char* btn_copy_adb_cmds;

    // Modal 3: VUT
    const char* modal_vut_title;
    const char* vut_step1;
    const char* vut_step2;
    const char* vut_step3;
    const char* chk_vut_tool;
    const char* chk_vut_local_map;
    const char* btn_vut_start_pull;
    const char* btn_vut_rescan_dir;
    const char* lbl_vut_manual_cmds;
    const char* btn_copy_cmds;

    // Modal 4: Prerequisites
    const char* modal_prereq_title;
    const char* prereq_intro;
    const char* prereq_qp;
    const char* prereq_vut;
    const char* prereq_btn_adb;
    const char* prereq_btn_vut;
};

inline const UiStrings& get_ui_strings(UiLang lang) {
    static const UiStrings kEn{
        // Top bar
        "SLAM Align",
        "Devices & Maps",
        "Guide",
        "Interface Language",
        "Trackers (%d)",

        // Blocker / warning banners
        "Close the SpaceCalibrator desktop window first to avoid overwriting alignment.",
        "Room map update detected. Running SLAM Room Align again is recommended.",

        // Spatial canvas
        "Connect headset and load tracker map to view top-down room alignment",
        "Headset Map",
        "Tracker Map",
        "Trackers",
        "Overlap ",
        "Overlap Pending",
        "Visual Lock ",
        "Pending",
        "Strong",
        "Fair",
        "Weak",
        "Error ~",
        "Error Pending",

        // Action panel headlines & descriptions
        "Running SLAM Alignment",
        "Alignment Preview Ready",
        "Verify the room overlap on the left, then click below to apply.",
        "Room Space Aligned",
        "Room anchor saved. Use Head-Pose Sync anytime after recentering or restart.",
        "Ready for SLAM Room Align",
        "Wear the headset and look around naturally to align both SLAM room maps.",

        // 4-step pipeline
        "Load both room SLAM maps",
        "Coarse room structure match",
        "Visual landmark precision lock",
        "Safety bounds validation",

        // Action panel buttons & hints
        "Apply Alignment",
        "Validate Preview",
        "Discard",
        "SLAM Room Align",
        "Re-run SLAM Align",
        "Full room alignment using headset cameras & both SLAM maps",
        "Head-Pose Sync",
        "Instant camera-free sync using saved room anchor",
        "Check Drift",
        "Last drift check: %.1f mm (%s)",
        "Re-run SLAM Align advised",
        "Healthy",

        // Runtime & capture controls
        "Auto Head-Pose Sync on recenter",
        "Undo Align",
        "Capture:",
        "Auto",
        "Manual",
        "Frames:",
        "%d",
        "Capture",
        "Solve",
        "Clear",
        "Captured: %d frame(s)",

        // View 2: Quest Pro card
        "Headset connected",
        "Camera calibration ready",
        "Headset room map synced",
        "(%d submaps)",
        "Headset IP (auto-discover or manual input)",
        "Auto-discover or enter 192.168.x.x",
        "Discover",
        "Discovered (click to fill):",
        "Connect & Sync",
        "ADB Setup & Pull",
        "First time: click \"ADB Setup & Pull\" to install the headset app (Wi-Fi thereafter) or pull calibration & map via USB-C.",

        // View 2: VUT card
        "%d tracker(s) connected",
        "Tracker calibration ready",
        "Tracker room map ready",
        "First time: connect any 1 VUT tracker to PC via USB-C, then click below to extract the room map.",
        "Pull Tracker Map",
        "Rescan",
        "Go to SLAM Align",
        "Tracked Devices",
        "Device",
        "Serial",
        "Battery",
        "Status",
        "Headset",
        "VUT Tracker",
        "Left Ctrl",
        "Right Ctrl",
        "Tracker",
        "OK",
        "Lost",

        // Advanced drawer
        "Advanced / Diagnostics",
        "Preview only (do not write to driver)",
        "Active Yaw: %.3f deg   Offset: (%.3f, %.3f, %.3f) m",
        "Preview Yaw: %.3f deg   Offset: (%.3f, %.3f, %.3f) m",
        "Map Fingerprint  VUT: %s   Quest: %s",

        // Shared modal
        "Close",
        "Commands copied to clipboard.",

        // Modal 1: Guide
        "Setup Guide##modal_guide",
        "Complete these 3 steps once per room. Future sessions restore alignment instantly.",
        "Step 1: Connect Quest Pro & sync calibration and room map",
        "Install the companion app via ADB for automatic Wi-Fi discovery, or pull calibration & map directly over USB-C.",
        "Open ADB Setup & Pull",
        "Discover on LAN",
        "Step 2: Pull VUT tracker room map (once per room)",
        "After mapping the room in VIVE Hub, connect any 1 VUT tracker via USB-C and extract the map.",
        "Open Tracker Map Pull",
        "Step 3: Wear headset and run SLAM Room Align",
        "Switch to SLAM Align, click \"SLAM Room Align\", look around naturally for 2-3 seconds, then apply.",
        "Go to SLAM Align",

        // Modal 2: ADB
        "Quest Pro ADB Setup & Extraction##modal_adb",
        "1. Enable Developer Mode, connect Quest Pro via USB-C (or enter wireless ADB), and allow USB Debugging in-headset.",
        "2. On first extraction or app launch, approve the Magisk prompt once inside the headset.",
        "3. Once the companion app is installed, daily sync and alignment run completely over Wi-Fi.",
        "[OK] ADB Ready",
        "[!] adb.exe not found",
        "Connected: %s",
        "Approve USB debugging (%s)",
        "No ADB device detected",
        "Refresh ADB",
        "Leave empty for USB; or enter wireless IP:port (e.g. 192.168.1.50:5555)",
        "Pull Calib & Map via ADB",
        "Install Headset App via ADB",
        "Manual ADB commands (run in PowerShell / CMD):",
        "Copy ADB Cmds",

        // Modal 3: VUT
        "Extract VUT Tracker Room Map##modal_vut",
        "1. Confirm room mapping is complete in VIVE Hub.",
        "2. Connect any 1 powered-on VIVE Ultimate Tracker directly to PC via USB-C.",
        "3. Click \"Start Pull\" to run the official VIVE Hub retriever and unpack the room map (once per room).",
        "VIVE Hub retriever located",
        "Local tracker room map ready",
        "Start Pull",
        "Rescan Folder",
        "Manual command (or place hdlog_*.tgz into captures/vut_map/ and rescan):",
        "Copy Commands",

        // Modal 4: Prerequisites
        "Prerequisites Required##modal_prereq",
        "Prepare both room datasets before running SLAM Room Align:",
        "Quest Pro camera calibration & room map",
        "VUT tracker room map",
        "Open ADB Setup",
        "Pull Tracker Map",
    };

    static const UiStrings kZh{
        // Top bar
        "SLAM 对齐",
        "设备与地图",
        "使用指引",
        "切换界面语言",
        "追踪器 (%d)",

        // Blocker / warning banners
        "请先关闭 SpaceCalibrator 桌面窗口，以免覆盖对齐结果。",
        "检测到房间地图已更新，建议重新执行一次 SLAM 房间对齐。",

        // Spatial canvas
        "连接头显并扫描追踪器地图后，此处将显示房间俯视重合图",
        "头显房间",
        "追踪器房间",
        "追踪器",
        "空间重合度 ",
        "空间重合度 待计算",
        "画面锁定 ",
        "待锁定",
        "强",
        "中",
        "弱",
        "偏差约 ",
        "偏差 待校验",

        // Action panel headlines & descriptions
        "正在执行 SLAM 对齐",
        "对齐方案就绪",
        "请确认左侧房间重合效果，点击下方按钮写入对齐。",
        "空间已对齐",
        "房间锚点已就绪，重置视角或下次启动可瞬时执行头显位姿同步。",
        "准备 SLAM 房间对齐",
        "佩戴头显自然环视房间，系统将结合头显相机与双方房间地图自动对齐。",

        // 4-step pipeline
        "读取双方房间地图",
        "粗配准房间结构",
        "视觉画面精准锁定",
        "安全边界校验",

        // Action panel buttons & hints
        "应用对齐",
        "校验预览方案",
        "取消预览",
        "SLAM 房间对齐",
        "重新 SLAM 对齐",
        "使用头显相机与双方房间地图进行完整空间配准",
        "头显位姿同步",
        "免相机瞬时同步，基于已保存房间锚点恢复对齐",
        "偏差校验",
        "最近偏差校验：%.1f mm（%s）",
        "建议重新 SLAM 对齐",
        "状态良好",

        // Runtime & capture controls
        "重置视角时自动头显位姿同步",
        "撤销上次对齐",
        "采集方式：",
        "自动",
        "手动逐帧",
        "环视帧数：",
        "%d 帧",
        "采集一帧",
        "生成预览",
        "清空",
        "已采集 %d 帧",

        // View 2: Quest Pro card
        "头显已连接",
        "相机标定已获取",
        "头显房间地图已同步",
        "(%d 个子图文件)",
        "头显 IP（支持自动发现回填或手动输入）",
        "自动发现或输入 192.168.x.x",
        "自动发现",
        "已发现设备（点击填入）：",
        "连接并同步数据",
        "ADB 安装与提取",
        "首次使用可点“ADB 安装与提取”安装头显端 App（装好后全走 Wi-Fi），或直接通过 USB-C 提取头显标定与房间地图。",

        // View 2: VUT card
        "已连接 %d 个追踪器",
        "追踪器标定已获取",
        "追踪器房间地图已获取",
        "首次使用请用 USB 线将任意 1 个 VUT 追踪器直连电脑，点击下方按钮自动提取房间地图。",
        "提取追踪器地图",
        "重新扫描",
        "前往 SLAM 对齐",
        "在线追踪设备",
        "设备",
        "编号",
        "电量",
        "状态",
        "头显",
        "VUT 追踪器",
        "左手柄",
        "右手柄",
        "追踪设备",
        "正常",
        "丢失",

        // Advanced drawer
        "高级 / 诊断",
        "仅预览（不写入驱动）",
        "当前 Yaw: %.3f deg   平移: (%.3f, %.3f, %.3f) m",
        "预览 Yaw: %.3f deg   平移: (%.3f, %.3f, %.3f) m",
        "地图指纹  VUT: %s   Quest: %s",

        // Shared modal
        "关闭",
        "命令已复制到剪贴板。",

        // Modal 1: Guide
        "新手使用指引##modal_guide",
        "首次使用按以下 3 步完成准备，后续同一房间可免重复提取直接恢复对齐。",
        "第 1 步：连接 Quest Pro 并同步相机标定与房间地图",
        "推荐通过 ADB 安装头显端 App（装好后全走 Wi-Fi 自动发现），也可直接插 USB-C 走 ADB 一键提取。",
        "打开 ADB 安装与提取",
        "自动发现局域网头显",
        "第 2 步：提取 VUT 追踪器房间地图（每间房仅需 1 次）",
        "在 VIVE Hub 完成房间建图后，用 USB-C 线将任意 1 个 VUT 直连电脑一键提取。",
        "打开追踪器地图提取",
        "第 3 步：佩戴头显执行 SLAM 房间对齐",
        "切换到“SLAM 对齐”，点击“SLAM 房间对齐”并自然环视房间 2-3 秒，确认重合后点“应用对齐”。",
        "前往 SLAM 对齐",

        // Modal 2: ADB
        "Quest Pro ADB 安装与数据提取##modal_adb",
        "1. 头显开启开发者模式，用 USB-C 线直连电脑（或填无线 ADB 地址），并在头显内点击“允许 USB 调试”。",
        "2. 首次提取标定/地图或启动头显端 App 时，请戴上头显在 Magisk 弹窗点“允许”（仅需授权一次）。",
        "3. 装好头显端 App 后，日常同步与重定位全走局域网 Wi-Fi，无需再插线。",
        "[OK] ADB 工具已就绪",
        "[!] 未检测到 adb.exe",
        "已连接头显：%s",
        "待头显确认 USB 调试（%s）",
        "未检测到已连接的 ADB 设备",
        "刷新 ADB",
        "USB 直连可留空；无线 ADB 请输入 IP:端口（如 192.168.1.50:5555）",
        "一键 ADB 提取标定与地图",
        "一键 ADB 安装头显端 App",
        "手动 ADB 提取命令（可在 PowerShell / CMD 中直接执行）：",
        "复制 ADB 命令",

        // Modal 3: VUT
        "提取 VUT 追踪器房间地图##modal_vut",
        "1. 确认已在 VIVE Hub 完成当前房间的追踪器建图。",
        "2. 用 USB-C 数据线将任意 1 个 VIVE Ultimate Tracker 直连电脑（开机状态）。",
        "3. 点击下方“开始提取”，系统将调用 VIVE Hub 官方导出工具并自动解出房间地图（每间房仅需一次）。",
        "VIVE Hub 导出工具已定位",
        "本地追踪器房间地图已就绪",
        "开始提取",
        "重新扫描目录",
        "手动命令行提取（也可将 hdlog_*.tgz 放入 captures/vut_map/ 后重新扫描）：",
        "复制命令",

        // Modal 4: Prerequisites
        "请先完成前置准备##modal_prereq",
        "开始 SLAM 房间对齐前，需要先准备好以下两项数据：",
        "Quest Pro 相机标定与房间地图",
        "VUT 追踪器房间地图",
        "打开 ADB 提取",
        "提取追踪器地图",
    };

    static const UiStrings kJa{
        // Top bar
        "SLAM 整列",
        "機器・マップ",
        "ガイド",
        "表示言語を切替",
        "トラッカー (%d)",

        // Blocker / warning banners
        "整列結果の上書きを防ぐため、SpaceCalibrator ウィンドウを閉じてください。",
        "ルームマップの更新を検出しました。SLAM ルーム整列の再実行を推奨します。",

        // Spatial canvas
        "HMD接続とトラッカーマップ読込後、部屋の俯瞰重畳図が表示されます",
        "HMD マップ",
        "トラッカーマップ",
        "トラッカー",
        "空間重畳率 ",
        "空間重畳率 未計算",
        "視覚ロック ",
        "未ロック",
        "強",
        "中",
        "弱",
        "誤差 約",
        "誤差 未検証",

        // Action panel headlines & descriptions
        "SLAM ルーム整列を実行中",
        "整列プレビュー完了",
        "左側のマップ重畳を確認し、下のボタンで整列を適用してください。",
        "空間整列済み",
        "ルームアンカー保存済み。視点リセットや次回起動時は HMD 位置同期で即復元できます。",
        "SLAM ルーム整列の準備完了",
        "HMDを装着して部屋を自然に見回すと、カメラと双方のSLAMマップで自動整列します。",

        // 4-step pipeline
        "双方のルームマップ読込",
        "部屋構造の粗整合",
        "カメラ映像で精密ロック",
        "安全範囲チェック",

        // Action panel buttons & hints
        "整列を適用",
        "プレビューを検証",
        "キャンセル",
        "SLAM ルーム整列",
        "SLAM 再整列",
        "HMDカメラと双方のSLAMマップで空間を完全整列",
        "HMD 位置同期",
        "カメラ不要・保存済みアンカーで瞬時に再同期",
        "誤差チェック",
        "直近の誤差確認: %.1f mm（%s）",
        "SLAM 再整列を推奨",
        "良好",

        // Runtime & capture controls
        "視点リセット時に自動で HMD 位置同期",
        "整列を元に戻す",
        "取得方式：",
        "自動",
        "手動フレーム",
        "取得枚数：",
        "%d 枚",
        "1枚取得",
        "プレビュー",
        "クリア",
        "取得済み: %d 枚",

        // View 2: Quest Pro card
        "HMD 接続済み",
        "カメラ校正データ取得済み",
        "HMD ルームマップ同期済み",
        "(%d ファイル)",
        "HMD IP（自動検出または手動入力）",
        "自動検出または 192.168.x.x",
        "自動検出",
        "検出された機器（クリックで入力）：",
        "接続して同期",
        "ADB 導入・取得",
        "初回は「ADB 導入・取得」で HMD アプリを導入（以降は Wi-Fi 運用）するか、USB-C で校正データとマップを取得してください。",

        // View 2: VUT card
        "トラッカー %d 台接続中",
        "トラッカー校正データ取得済み",
        "トラッカーマップ取得済み",
        "初回は任意の VUT 1台を USB-C で PC に直結し、下のボタンからルームマップを取得してください。",
        "マップを取得",
        "再スキャン",
        "SLAM 整列へ",
        "オンライン機器",
        "機器",
        "シリアル",
        "電池",
        "状態",
        "HMD",
        "VUT トラッカー",
        "左コントローラ",
        "右コントローラ",
        "トラッカー",
        "正常",
        "ロスト",

        // Advanced drawer
        "詳細 / 診断",
        "プレビューのみ（ドライバへ書き込まない）",
        "現在 Yaw: %.3f deg   平行移動: (%.3f, %.3f, %.3f) m",
        "プレビュー Yaw: %.3f deg   平行移動: (%.3f, %.3f, %.3f) m",
        "マップ指紋  VUT: %s   Quest: %s",

        // Shared modal
        "閉じる",
        "コマンドをクリップボードにコピーしました。",

        // Modal 1: Guide
        "セットアップガイド##modal_guide",
        "初回は以下の 3 ステップを完了してください。同じ部屋では次回以降すぐに整列を復元できます。",
        "手順 1：Quest Pro を接続して校正データとマップを同期",
        "ADB で HMD アプリを導入すると以降は Wi-Fi で自動検出されます。USB-C 直結での一括取得も可能です。",
        "ADB 導入・取得を開く",
        "LAN 内の HMD を検出",
        "手順 2：VUT トラッカーのルームマップを取得（部屋ごとに1回）",
        "VIVE Hub で部屋スキャン完了後、任意の VUT 1台を USB-C で PC に直結して取得します。",
        "マップ取得を開く",
        "手順 3：HMD を装着して SLAM ルーム整列を実行",
        "「SLAM 整列」へ切替え、「SLAM ルーム整列」を押して 2〜3 秒見回したあと適用してください。",
        "SLAM 整列へ移動",

        // Modal 2: ADB
        "Quest Pro ADB 導入・データ取得##modal_adb",
        "1. 開発者モードを有効にし、USB-C 接続（または無線 ADB 入力）後、HMD 内で USB デバッグを許可してください。",
        "2. 初回のデータ取得またはアプリ起動時、HMD 内の Magisk 確認画面で一度「許可」を押してください。",
        "3. HMD アプリ導入後は日常の同期・再整列がすべて Wi-Fi 完結になります。",
        "[OK] ADB 準備完了",
        "[!] adb.exe が見つかりません",
        "接続済み: %s",
        "HMD 側で USB デバッグ許可待ち (%s)",
        "ADB 機器が検出されません",
        "ADB 更新",
        "USB 直結は空欄可／無線 ADB は IP:ポート を入力 (例: 192.168.1.50:5555)",
        "ADB で校正とマップを一括取得",
        "ADB で HMD アプリを導入",
        "手動 ADB コマンド（PowerShell / CMD で実行可能）：",
        "ADB コマンド複製",

        // Modal 3: VUT
        "VUT トラッカー ルームマップ取得##modal_vut",
        "1. VIVE Hub で現在の部屋のトラッカーマップ作成が完了していることを確認してください。",
        "2. 電源オン状態の VIVE Ultimate Tracker 1台を USB-C ケーブルで PC に直結してください。",
        "3. 「取得開始」を押すと VIVE Hub 公式ツールでマップを自動展開します（部屋ごとに1回のみ）。",
        "VIVE Hub 取得ツール検出済み",
        "ローカルのトラッカーマップ準備完了",
        "取得開始",
        "フォルダ再スキャン",
        "手動コマンド（または hdlog_*.tgz を captures/vut_map/ に配置して再スキャン）：",
        "コマンドをコピー",

        // Modal 4: Prerequisites
        "事前準備が必要です##modal_prereq",
        "SLAM ルーム整列を開始する前に、以下の 2 つのデータを用意してください：",
        "Quest Pro カメラ校正データとルームマップ",
        "VUT トラッカー ルームマップ",
        "ADB 取得を開く",
        "マップを取得",
    };

    static const UiStrings kKo{
        // Top bar
        "SLAM 정렬",
        "기기 및 맵",
        "가이드",
        "표시 언어 변경",
        "트래커 (%d)",

        // Blocker / warning banners
        "정렬 결과가 덮어쓰이지 않도록 SpaceCalibrator 창을 먼저 닫아 주세요.",
        "공간 맵 변경이 감지되었습니다. SLAM 공간 정렬을 다시 실행하는 것을 권장합니다.",

        // Spatial canvas
        "헤드셋 연결 및 트래커 맵 로드 후 공간 평면 정렬도가 표시됩니다",
        "헤드셋 맵",
        "트래커 맵",
        "트래커",
        "공간 일치도 ",
        "공간 일치도 대기",
        "시각 잠금 ",
        "대기",
        "강함",
        "보통",
        "약함",
        "오차 약 ",
        "오차 대기",

        // Action panel headlines & descriptions
        "SLAM 공간 정렬 진행 중",
        "정렬 미리보기 준비됨",
        "왼쪽 공간 일치를 확인한 후 아래 버튼을 눌러 적용하세요.",
        "공간 정렬 완료",
        "공간 앵커가 저장되었습니다. 시점 초기화나 재시작 후 헤드셋 위치 동기화로 즉시 복구하세요.",
        "SLAM 공간 정렬 준비됨",
        "헤드셋을 쓰고 방을 자연스럽게 둘러보면 카메라와 양쪽 SLAM 맵으로 자동 정렬됩니다.",

        // 4-step pipeline
        "양쪽 공간 SLAM 맵 불러오기",
        "공간 구조 1차 정합",
        "카메라 영상 정밀 잠금",
        "안전 범위 검증",

        // Action panel buttons & hints
        "정렬 적용",
        "미리보기 검증",
        "취소",
        "SLAM 공간 정렬",
        "SLAM 재정렬",
        "헤드셋 카메라와 양쪽 SLAM 맵으로 전체 공간 정렬",
        "헤드셋 위치 동기화",
        "카메라 없이 저장된 공간 앵커로 즉시 재동기화",
        "오차 확인",
        "최근 오차 확인: %.1f mm (%s)",
        "SLAM 재정렬 권장",
        "양호",

        // Runtime & capture controls
        "시점 초기화 시 자동 헤드셋 위치 동기화",
        "정렬 되돌리기",
        "캡처 방식:",
        "자동",
        "수동 프레임",
        "프레임 수:",
        "%d장",
        "1장 캡처",
        "미리보기",
        "초기화",
        "캡처됨: %d장",

        // View 2: Quest Pro card
        "헤드셋 연결됨",
        "카메라 보정 데이터 준비됨",
        "헤드셋 공간 맵 동기화됨",
        "(%d개 서브맵)",
        "헤드셋 IP (자동 검색 또는 직접 입력)",
        "자동 검색 또는 192.168.x.x 입력",
        "자동 검색",
        "발견된 기기 (클릭하여 입력):",
        "연결 및 동기화",
        "ADB 설치 및 추출",
        "처음 사용 시 \"ADB 설치 및 추출\"로 헤드셋 앱을 설치(이후 Wi-Fi 사용)하거나 USB-C로 보정 및 맵 데이터를 추출하세요.",

        // View 2: VUT card
        "트래커 %d대 연결됨",
        "트래커 보정 데이터 준비됨",
        "트래커 공간 맵 준비됨",
        "처음 사용 시 임의의 VUT 트래커 1대를 USB-C 케이블로 PC에 연결한 뒤 아래 버튼으로 공간 맵을 추출하세요.",
        "트래커 맵 추출",
        "다시 스캔",
        "SLAM 정렬로 이동",
        "연결된 트래킹 기기",
        "기기",
        "시리얼",
        "배터리",
        "상태",
        "헤드셋",
        "VUT 트래커",
        "왼손 컨트롤러",
        "오른손 컨트롤러",
        "트래커",
        "정상",
        "유실",

        // Advanced drawer
        "고급 / 진단",
        "미리보기 전용 (드라이버에 기록 안 함)",
        "현재 Yaw: %.3f deg   이동: (%.3f, %.3f, %.3f) m",
        "미리보기 Yaw: %.3f deg   이동: (%.3f, %.3f, %.3f) m",
        "맵 지문  VUT: %s   Quest: %s",

        // Shared modal
        "닫기",
        "명령어가 클립보드에 복사되었습니다.",

        // Modal 1: Guide
        "초기 설정 가이드##modal_guide",
        "공간별로 아래 3단계를 한 번만 완료하면 이후에는 즉시 정렬을 복원할 수 있습니다.",
        "1단계: Quest Pro 연결 및 보정·공간 맵 동기화",
        "ADB로 헤드셋 앱을 설치하면 이후 Wi-Fi로 자동 검색됩니다. USB-C로 바로 추출할 수도 있습니다.",
        "ADB 설치 및 추출 열기",
        "LAN 헤드셋 자동 검색",
        "2단계: VUT 트래커 공간 맵 추출 (공간당 1회)",
        "VIVE Hub에서 공간 매핑 완료 후, 임의의 VUT 1대를 USB-C로 PC에 연결해 추출합니다.",
        "트래커 맵 추출 열기",
        "3단계: 헤드셋 착용 후 SLAM 공간 정렬 실행",
        "\"SLAM 정렬\" 탭에서 \"SLAM 공간 정렬\"을 누르고 2~3초간 둘러본 뒤 적용하세요.",
        "SLAM 정렬로 이동",

        // Modal 2: ADB
        "Quest Pro ADB 설치 및 데이터 추출##modal_adb",
        "1. 개발자 모드를 켜고 USB-C 연결(또는 무선 ADB 입력) 후 헤드셋에서 USB 디버깅을 허용하세요.",
        "2. 최초 추출 또는 앱 실행 시 헤드셋 내 Magisk 팝업에서 한 번 허용을 눌러 주세요.",
        "3. 헤드셋 앱 설치 후에는 일상 동기화와 정렬이 모두 Wi-Fi로 동작합니다.",
        "[OK] ADB 도구 준비됨",
        "[!] adb.exe를 찾을 수 없음",
        "연결됨: %s",
        "헤드셋에서 USB 디버깅 승인 대기 (%s)",
        "연결된 ADB 기기 없음",
        "ADB 새로고침",
        "USB 직결 시 비워둠 / 무선 ADB는 IP:포트 입력 (예: 192.168.1.50:5555)",
        "ADB로 보정·맵 일괄 추출",
        "ADB로 헤드셋 앱 설치",
        "수동 ADB 명령어 (PowerShell / CMD에서 실행):",
        "ADB 명령 복사",

        // Modal 3: VUT
        "VUT 트래커 공간 맵 추출##modal_vut",
        "1. VIVE Hub에서 현재 공간의 트래커 매핑이 완료되었는지 확인하세요.",
        "2. 전원이 켜진 VIVE Ultimate Tracker 1대를 USB-C 케이블로 PC에 직결하세요.",
        "3. 아래 \"추출 시작\"을 누르면 VIVE Hub 공식 도구로 공간 맵을 자동 해제합니다 (공간당 1회).",
        "VIVE Hub 추출 도구 확인됨",
        "로컬 트래커 공간 맵 준비됨",
        "추출 시작",
        "폴더 다시 스캔",
        "수동 명령어 (또는 hdlog_*.tgz를 captures/vut_map/에 넣고 다시 스캔):",
        "명령 복사",

        // Modal 4: Prerequisites
        "사전 준비 필요##modal_prereq",
        "SLAM 공간 정렬을 시작하기 전에 다음 두 항목을 준비하세요:",
        "Quest Pro 카메라 보정 및 공간 맵",
        "VUT 트래커 공간 맵",
        "ADB 추출 열기",
        "트래커 맵 추출",
    };

    switch (lang) {
        case UiLang::En: return kEn;
        case UiLang::Zh: return kZh;
        case UiLang::Ja: return kJa;
        case UiLang::Ko: return kKo;
    }
    return kEn;
}

inline std::string build_localized_quest_adb_commands(UiLang lang, const std::string& serial_or_empty = "") {
    std::string s = serial_or_empty.empty() ? "" : ("-s " + serial_or_empty + " ");
    const char* c1 = nullptr;
    const char* c2 = nullptr;
    const char* c3 = nullptr;
    const char* c4 = nullptr;
    switch (lang) {
        case UiLang::Zh:
            c1 = "# 1. 检查头显 ADB 连接（首次请在头显内点击“允许 USB 调试”）\n";
            c2 = "# 2. （可选）安装头显端 App，用于后续 Wi-Fi 自动发现与同步\n";
            c3 = "# 3. 通过 ADB 提取头显相机标定（首次请在头显内 Magisk 弹窗点允许）\n";
            c4 = "# 4. 通过 ADB 提取头显 SLAM 房间地图（仅读取未加密地图子文件，约 3 MB）\n";
            break;
        case UiLang::Ja:
            c1 = "# 1. HMD の ADB 接続を確認（初回は HMD 内で USB デバッグを許可）\n";
            c2 = "# 2. （任意）HMD アプリを導入し、以降は Wi-Fi で自動検出・同期\n";
            c3 = "# 3. ADB でカメラ校正データを取得（初回は HMD 内 Magisk で許可）\n";
            c4 = "# 4. ADB で SLAM ルームマップを取得（未暗号化ファイルのみ・約 3 MB）\n";
            break;
        case UiLang::Ko:
            c1 = "# 1. 헤드셋 ADB 연결 확인 (최초 실행 시 헤드셋에서 USB 디버깅 허용)\n";
            c2 = "# 2. (선택) 헤드셋 앱 설치 - 이후 Wi-Fi 자동 검색 및 동기화 지원\n";
            c3 = "# 3. ADB로 카메라 보정 데이터 추출 (최초 실행 시 Magisk 팝업 허용)\n";
            c4 = "# 4. ADB로 SLAM 공간 맵 추출 (비암호화 맵 파일만 복사, 약 3 MB)\n";
            break;
        case UiLang::En:
        default:
            c1 = "# 1. Verify headset ADB connection (allow USB Debugging in-headset on first use)\n";
            c2 = "# 2. (Optional) Install companion app for automatic Wi-Fi discovery & sync\n";
            c3 = "# 3. Pull headset camera calibration via ADB (approve Magisk once in-headset)\n";
            c4 = "# 4. Pull headset SLAM room map via ADB (unencrypted map files only, ~3 MB)\n";
            break;
    }
    return
        std::string(c1) +
        "adb devices\n\n" +
        c2 +
        "adb " + s + "install -r trackersync-qp-agent.apk\n\n" +
        c3 +
        "mkdir captures\\quest_pro\\mapdb\n"
        "adb " + s + "shell \"su -c 'cp $(ls -t /persist/calibration/online/* | head -n 1) /data/local/tmp/ts_cal.json && chmod 644 /data/local/tmp/ts_cal.json'\"\n"
        "adb " + s + "pull /data/local/tmp/ts_cal.json captures/quest_pro/online_calibration.json\n"
        "adb " + s + "shell rm -f /data/local/tmp/ts_cal.json\n\n" +
        c4 +
        "adb " + s + "shell \"su -c 'rm -rf /data/local/tmp/ts_mapdb && mkdir -p /data/local/tmp/ts_mapdb && cp /data/misc/vision/insideout/mapdb/nd_*_1.mapdata /data/misc/vision/insideout/mapdb/nd_*_3.mapdata /data/misc/vision/insideout/mapdb/nd_*_16.mapdata /data/local/tmp/ts_mapdb/ 2>/dev/null; chmod 644 /data/local/tmp/ts_mapdb/*'\"\n"
        "adb " + s + "pull /data/local/tmp/ts_mapdb/. captures/quest_pro/mapdb/\n"
        "adb " + s + "shell rm -rf /data/local/tmp/ts_mapdb\n";
}

inline std::string build_localized_vut_commands(UiLang lang, const std::string& retriever_path = "") {
    std::string tool = retriever_path.empty()
        ? R"(C:\Program Files (x86)\VIVE\VIVE Hub\VIVE Ultimate Tracker\ViveUTUpdateManager\UTCollectLog\Tools\TrackerLogRetriever\UTLogRetriever.exe)"
        : retriever_path;
    const char* c1 = nullptr;
    const char* c2 = nullptr;
    const char* c3 = nullptr;
    const char* c4 = nullptr;
    switch (lang) {
        case UiLang::Zh:
            c1 = "# 1. 用 USB-C 数据线将任意 1 个 VIVE Ultimate Tracker 直连电脑\n";
            c2 = "# 2. 一键提取（推荐）\n";
            c3 = "# 或手动调用 VIVE Hub 官方工具并仅解包 map_*.db：\n";
            c4 = "# 解包生成的 hdlog_*.tgz 后点击界面“重新扫描”即可\n";
            break;
        case UiLang::Ja:
            c1 = "# 1. 任意の VIVE Ultimate Tracker 1台を USB-C で PC に直結\n";
            c2 = "# 2. ワンクリック取得（推奨）\n";
            c3 = "# または VIVE Hub 公式ツールを手動実行し map_*.db のみ展開：\n";
            c4 = "# 生成された hdlog_*.tgz を展開後、画面の「再スキャン」をクリック\n";
            break;
        case UiLang::Ko:
            c1 = "# 1. 임의의 VIVE Ultimate Tracker 1대를 USB-C로 PC에 직결\n";
            c2 = "# 2. 원클릭 추출 (권장)\n";
            c3 = "# 또는 VIVE Hub 공식 도구 실행 후 map_*.db만 압축 해제:\n";
            c4 = "# 생성된 hdlog_*.tgz를 해제한 뒤 화면의 '다시 스캔' 클릭\n";
            break;
        case UiLang::En:
        default:
            c1 = "# 1. Connect any 1 VIVE Ultimate Tracker directly to PC via USB-C\n";
            c2 = "# 2. One-click extraction (recommended)\n";
            c3 = "# Or invoke the official VIVE Hub retriever manually and unpack map_*.db:\n";
            c4 = "# After unpacking hdlog_*.tgz, click Rescan in the UI\n";
            break;
    }
    return
        std::string(c1) +
        c2 +
        ".\\TrackerSync.exe --pull-vut-map\n\n" +
        c3 +
        "\"" + tool + "\" \"-LogFolder:captures\\vut_map\" -getmap\n" +
        c4;
}

} // namespace ts
