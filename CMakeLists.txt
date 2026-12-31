cmake_minimum_required(VERSION 3.20)
project(TrackerSync LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(TP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party")

# Core static library (math, camera, headset-image & dual-SLAM aligner, IPC, LAN, OpenVR, engine)
add_library(trackersync_core STATIC
    src/vision/qp_camera.cpp
    src/vision/slam_align.cpp
    src/vr/spacecal_ipc.cpp
    src/vr/openvr_bridge.cpp
    src/vr/qp_lan_client.cpp
    src/app/sync_engine.cpp
)
target_include_directories(trackersync_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${TP_DIR}/json"
    "${TP_DIR}/openvr"
)
target_compile_definitions(trackersync_core PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
if (MINGW)
    target_compile_options(trackersync_core PRIVATE -O2 -Wall -Wextra -Wno-missing-field-initializers)
endif()
target_link_libraries(trackersync_core PUBLIC
    ws2_32
    iphlpapi
    winhttp
)

# MinHook (x64, BSD-2-Clause) for native OpenVR server driver
add_library(minhook_lib STATIC
    "${TP_DIR}/minhook/src/buffer.c"
    "${TP_DIR}/minhook/src/hook.c"
    "${TP_DIR}/minhook/src/trampoline.c"
    "${TP_DIR}/minhook/src/hde/hde64.c"
)
target_include_directories(minhook_lib PUBLIC
    "${TP_DIR}/minhook/include"
)

# Native OpenVR server driver (driver_trackersync.dll)
# Output layout follows SteamVR convention: driver/trackersync/bin/win64/driver_trackersync.dll
add_library(driver_trackersync SHARED
    src/driver/driver_main.cpp
)
target_include_directories(driver_trackersync PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_include_directories(driver_trackersync SYSTEM PRIVATE
    "${TP_DIR}/json"
    "${TP_DIR}/openvr"
)
target_compile_definitions(driver_trackersync PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(driver_trackersync PRIVATE minhook_lib)
set_target_properties(driver_trackersync PROPERTIES
    PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/driver/trackersync/bin/win64"
)
if (MINGW)
    target_compile_options(driver_trackersync PRIVATE -O2 -Wall -Wextra)
    target_link_options(driver_trackersync PRIVATE -static -static-libgcc -static-libstdc++)
elseif (MSVC)
    set_property(TARGET driver_trackersync PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
add_custom_command(TARGET driver_trackersync POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/driver/trackersync/driver.vrdrivermanifest"
        "${CMAKE_BINARY_DIR}/driver/trackersync/driver.vrdrivermanifest"
)

# Dear ImGui static library (Win32 + DX11 backends)
add_library(imgui_lib STATIC
    "${TP_DIR}/imgui/imgui.cpp"
    "${TP_DIR}/imgui/imgui_draw.cpp"
    "${TP_DIR}/imgui/imgui_tables.cpp"
    "${TP_DIR}/imgui/imgui_widgets.cpp"
    "${TP_DIR}/imgui/backends/imgui_impl_win32.cpp"
    "${TP_DIR}/imgui/backends/imgui_impl_dx11.cpp"
)
target_include_directories(imgui_lib PUBLIC
    "${TP_DIR}/imgui"
    "${TP_DIR}/imgui/backends"
)
target_compile_definitions(imgui_lib PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN)

# Main executable (Desktop + SteamVR Dashboard Overlay; GUI subsystem + embedded icon/versioninfo)
add_executable(TrackerSync WIN32
    src/main.cpp
    src/ui/app_ui.cpp
    src/ui/dx11_host.cpp
    assets/trackersync.rc
)
target_link_libraries(TrackerSync PRIVATE
    trackersync_core
    imgui_lib
    d3d11
    d3dcompiler
    dxgi
    dwmapi
    imm32
    gdi32
)
if (MINGW)
    target_link_options(TrackerSync PRIVATE -mwindows -static -static-libgcc -static-libstdc++)
endif()

add_custom_command(TARGET TrackerSync POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${TP_DIR}/openvr/openvr_api.dll"
        "$<TARGET_FILE_DIR:TrackerSync>/openvr_api.dll"
)

# Native unit test suite
add_executable(trackersync_tests
    tests/test_main.cpp
)
target_link_libraries(trackersync_tests PRIVATE trackersync_core)
if (MINGW)
    target_link_options(trackersync_tests PRIVATE -static -static-libgcc -static-libstdc++)
endif()
