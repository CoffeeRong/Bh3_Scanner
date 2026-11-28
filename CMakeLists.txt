cmake_minimum_required(VERSION 3.20)
project(Bh3_Scanner LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

option(BUILD_QR_DIAGNOSTIC "Build OpenCV WeChat QR diagnostics and vision tests" OFF)
option(BUILD_DESKTOP_APP "Build the Qt Widgets application" ON)
option(BUILD_DESKTOP_DIAGNOSTIC "Deprecated alias for BUILD_DESKTOP_APP" OFF)

set(BH3_WIN_DEFS _WIN32_WINNT=0x0A00 WINVER=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN)

# 源文件全部是 UTF-8 且含中文注释/字面量：统一按 UTF-8 编译。缺这个开关时
# MSVC 按系统代码页（GBK）解析，中文注释的字节会"吃掉"其后的括号/引号，
# 表现为莫名的"xxx 未声明"（2026-11-29 在 dxgi_qr_test 目标上踩过）。
if(MSVC)
  add_compile_options(/utf-8)
endif()

find_package(Qt6 CONFIG REQUIRED COMPONENTS Core Network)

# Protocol, storage and login flow. No OpenCV and no Qt Widgets: reusable from
# tests and from the desktop app.
add_library(scanner_core STATIC
  src/util/random.cpp
  src/net/winhttp.cpp
  src/mihoyo/client.cpp
  src/bilibili/client.cpp
  src/bilibili/rsa.cpp
  src/bilibili/captcha_server.cpp
  src/bilibili/dispatch.cpp
  src/account/store.cpp
  src/flow/login_flow.cpp
  src/flow/add_account.cpp
  src/flow/add_account_bili.cpp
)
target_include_directories(scanner_core PUBLIC src)
# Network：bilibili/captcha_server（QTcpServer）需要；其余模块仍只用 Core。
target_link_libraries(scanner_core PUBLIC Qt6::Core Qt6::Network)
target_link_libraries(scanner_core PRIVATE winhttp crypt32 bcrypt shell32 ole32)
target_compile_definitions(scanner_core PUBLIC ${BH3_WIN_DEFS})
target_compile_options(scanner_core PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)

set(BH3_NEEDS_OPENCV OFF)
if(BUILD_QR_DIAGNOSTIC OR BUILD_DESKTOP_APP OR BUILD_DESKTOP_DIAGNOSTIC)
  set(BH3_NEEDS_OPENCV ON)
endif()
if(WIN32 AND BH3_NEEDS_OPENCV)
  find_package(OpenCV CONFIG REQUIRED COMPONENTS core imgproc imgcodecs objdetect wechat_qrcode)
endif()

if(WIN32 AND BH3_NEEDS_OPENCV)
  add_library(scanner_capture STATIC
    src/capture/display.cpp
    src/capture/scanner.cpp
  )
  target_include_directories(scanner_capture PUBLIC ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(scanner_capture PUBLIC scanner_core ${OpenCV_LIBS} d3d11 dxgi)
  target_compile_definitions(scanner_capture PUBLIC ${BH3_WIN_DEFS})
  target_compile_options(scanner_capture PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
endif()

enable_testing()

function(bh3_test name)
  add_executable(${name} tests/${name}.cpp)
  target_include_directories(${name} PRIVATE src)
  target_compile_definitions(${name} PRIVATE ${BH3_WIN_DEFS})
  # Sources are UTF-8 and may contain Chinese literals (user-facing wording),
  # so the compiler must not guess the system code page.
  target_compile_options(${name} PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
  add_test(NAME ${name} COMMAND ${name})
endfunction()

bh3_test(core_tests)
bh3_test(parser_tests)
bh3_test(decode_age_tests)
bh3_test(data_dir_tests)
bh3_test(qr_zone_tests)
bh3_test(mock_flow_tests)
bh3_test(integration_ports_tests)
bh3_test(ticket_cache_tests)
bh3_test(auto_confirm_tests)
bh3_test(shutdown_tests)
bh3_test(session_auto_tests)
bh3_test(auto_exit_tests)

# CNG（bcrypt）签名底座：header-only 实现，测试目标自行链接 bcrypt。
bh3_test(bilibili_sign_tests)
target_link_libraries(bilibili_sign_tests PRIVATE bcrypt)

add_executable(protocol_tests tests/protocol_tests.cpp)
target_link_libraries(protocol_tests PRIVATE scanner_core)
target_compile_definitions(protocol_tests PRIVATE ${BH3_WIN_DEFS})
target_compile_options(protocol_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
add_test(NAME protocol_tests COMMAND protocol_tests)

add_executable(bilibili_protocol_tests tests/bilibili_protocol_tests.cpp)
target_link_libraries(bilibili_protocol_tests PRIVATE scanner_core)
target_compile_definitions(bilibili_protocol_tests PRIVATE ${BH3_WIN_DEFS})
target_compile_options(bilibili_protocol_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
add_test(NAME bilibili_protocol_tests COMMAND bilibili_protocol_tests)

add_executable(bilibili_rsa_tests tests/bilibili_rsa_tests.cpp)
target_link_libraries(bilibili_rsa_tests PRIVATE scanner_core)
target_compile_definitions(bilibili_rsa_tests PRIVATE ${BH3_WIN_DEFS})
target_compile_options(bilibili_rsa_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
add_test(NAME bilibili_rsa_tests COMMAND bilibili_rsa_tests)

add_executable(bilibili_login_tests tests/bilibili_login_tests.cpp)
target_link_libraries(bilibili_login_tests PRIVATE scanner_core)
target_compile_definitions(bilibili_login_tests PRIVATE ${BH3_WIN_DEFS})
target_compile_options(bilibili_login_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
add_test(NAME bilibili_login_tests COMMAND bilibili_login_tests)

add_executable(captcha_server_tests tests/captcha_server_tests.cpp)
target_link_libraries(captcha_server_tests PRIVATE scanner_core)
target_compile_definitions(captcha_server_tests PRIVATE ${BH3_WIN_DEFS})
target_compile_options(captcha_server_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
add_test(NAME captcha_server_tests COMMAND captcha_server_tests)

add_executable(dispatch_tests tests/dispatch_tests.cpp)
target_link_libraries(dispatch_tests PRIVATE scanner_core)
target_compile_definitions(dispatch_tests PRIVATE ${BH3_WIN_DEFS})
target_compile_options(dispatch_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
add_test(NAME dispatch_tests COMMAND dispatch_tests)

add_executable(bili_login_flow_tests tests/bili_login_flow_tests.cpp)
target_link_libraries(bili_login_flow_tests PRIVATE scanner_core)
target_compile_definitions(bili_login_flow_tests PRIVATE ${BH3_WIN_DEFS})
target_compile_options(bili_login_flow_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
add_test(NAME bili_login_flow_tests COMMAND bili_login_flow_tests)

if(WIN32)
  add_executable(dpapi_tests tests/dpapi_tests.cpp)
  target_include_directories(dpapi_tests PRIVATE src)
  target_compile_definitions(dpapi_tests PRIVATE ${BH3_WIN_DEFS})
  target_link_libraries(dpapi_tests PRIVATE crypt32)
  add_test(NAME dpapi_tests COMMAND dpapi_tests)

  add_executable(vault_tests tests/vault_tests.cpp)
  target_include_directories(vault_tests PRIVATE src)
  target_compile_definitions(vault_tests PRIVATE ${BH3_WIN_DEFS})
  target_link_libraries(vault_tests PRIVATE crypt32 bcrypt)
  add_test(NAME vault_tests COMMAND vault_tests)

  add_executable(store_tests tests/store_tests.cpp)
  target_link_libraries(store_tests PRIVATE scanner_core)
  target_compile_definitions(store_tests PRIVATE ${BH3_WIN_DEFS})
  target_compile_options(store_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
  add_test(NAME store_tests COMMAND store_tests)

add_executable(add_account_bili_tests tests/add_account_bili_tests.cpp)
target_link_libraries(add_account_bili_tests PRIVATE scanner_core)
target_compile_definitions(add_account_bili_tests PRIVATE ${BH3_WIN_DEFS})
target_compile_options(add_account_bili_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
add_test(NAME add_account_bili_tests COMMAND add_account_bili_tests)

  add_executable(capture_test tools/capture_test.cpp)
  target_compile_definitions(capture_test PRIVATE ${BH3_WIN_DEFS})
  target_link_libraries(capture_test PRIVATE user32 gdi32)

  add_executable(watcher_test tools/watcher_test.cpp)
  target_compile_definitions(watcher_test PRIVATE ${BH3_WIN_DEFS})
  target_link_libraries(watcher_test PRIVATE user32)

  add_executable(notifyicon_test tools/notifyicon_test.cpp)
  target_compile_definitions(notifyicon_test PRIVATE ${BH3_WIN_DEFS})
  target_compile_options(notifyicon_test PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
  target_link_libraries(notifyicon_test PRIVATE shell32 user32)

  add_executable(dxgi_capture_test tools/dxgi_capture_test.cpp)
  target_compile_definitions(dxgi_capture_test PRIVATE ${BH3_WIN_DEFS})
  target_link_libraries(dxgi_capture_test PRIVATE d3d11 dxgi user32)

  # 传输层探活（整改 §9.1 #3）：真实网络请求，无凭据，不进 ctest。
  add_executable(dispatch_probe tools/dispatch_probe.cpp)
  target_include_directories(dispatch_probe PRIVATE src)
  target_link_libraries(dispatch_probe PRIVATE scanner_core)
  target_compile_definitions(dispatch_probe PRIVATE ${BH3_WIN_DEFS})
  target_compile_options(dispatch_probe PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
  add_executable(transport_live_check tools/transport_live_check.cpp)
  target_include_directories(transport_live_check PRIVATE src)
  target_link_libraries(transport_live_check PRIVATE scanner_core)
  target_compile_definitions(transport_live_check PRIVATE ${BH3_WIN_DEFS})
  target_compile_options(transport_live_check PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)

  # Renders the drawn application icon to PNGs for the .ico resource; run once
  # after changing app/icon_art.hpp, then pack with tools/pack_icon.mjs.
  add_executable(icon_export tools/icon_export.cpp)
  target_include_directories(icon_export PRIVATE app)
  target_link_libraries(icon_export PRIVATE Qt6::Gui)
endif()

if(WIN32 AND BH3_NEEDS_OPENCV)
  # Network probe for the "add account" QR flow. Not a test: it needs the real
  # network and a phone, so it is never registered with ctest.
  add_executable(qr_probe tools/qr_probe.cpp)
  target_include_directories(qr_probe PRIVATE src ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(qr_probe PRIVATE scanner_core ${OpenCV_LIBS})
  target_compile_definitions(qr_probe PRIVATE ${BH3_WIN_DEFS})
  target_compile_options(qr_probe PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)

  # Renders a real fetched QR exactly like the app does and decodes it back with
  # two engines. Needs the real network and no phone; not registered with ctest.
  add_executable(qr_render_check tools/qr_render_check.cpp)
  target_include_directories(qr_render_check PRIVATE src ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(qr_render_check PRIVATE scanner_core ${OpenCV_LIBS})
  target_compile_definitions(qr_render_check PRIVATE ${BH3_WIN_DEFS})
  target_compile_options(qr_render_check PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
  add_custom_command(TARGET qr_render_check POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/ScanModel" "$<TARGET_FILE_DIR:qr_render_check>/ScanModel")

  # Prints the passport QRLogin server replies verbatim; diagnosis for the
  # add-account flow. Needs the real network; not registered with ctest.
  add_executable(passport_live_check tools/passport_live_check.cpp)
  target_include_directories(passport_live_check PRIVATE src)
  target_link_libraries(passport_live_check PRIVATE scanner_core)
  target_compile_definitions(passport_live_check PRIVATE ${BH3_WIN_DEFS})
  target_compile_options(passport_live_check PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)

  # Shows the real vault path and proves save/load round-trips; diagnosis for
  # "账号重启后丢失". No account data involved.
  add_executable(vault_selfcheck tools/vault_selfcheck.cpp)
  target_include_directories(vault_selfcheck PRIVATE src)
  target_link_libraries(vault_selfcheck PRIVATE scanner_core)
  target_compile_definitions(vault_selfcheck PRIVATE ${BH3_WIN_DEFS})
  target_compile_options(vault_selfcheck PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)

  # Runs the exact capture path of the app (Scanner class + app options) and
  # prints every event; diagnosis for "cannot find the game window".
  add_executable(scanner_live_check tools/scanner_live_check.cpp)
  target_include_directories(scanner_live_check PRIVATE src ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(scanner_live_check PRIVATE scanner_capture ${OpenCV_LIBS})
  target_compile_definitions(scanner_live_check PRIVATE ${BH3_WIN_DEFS})
  target_compile_options(scanner_live_check PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
endif()

if(WIN32 AND BUILD_QR_DIAGNOSTIC)
  add_executable(qr_test tools/qr_test.cpp)
  target_include_directories(qr_test PRIVATE ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(qr_test PRIVATE ${OpenCV_LIBS})
  add_custom_command(TARGET qr_test POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/ScanModel" "$<TARGET_FILE_DIR:qr_test>/ScanModel"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/fixtures" "$<TARGET_FILE_DIR:qr_test>/fixtures")
  add_test(NAME qr_self_test COMMAND qr_test)

  add_executable(live_scan_test tools/live_scan_test.cpp)
  target_compile_definitions(live_scan_test PRIVATE ${BH3_WIN_DEFS})
  target_include_directories(live_scan_test PRIVATE src ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(live_scan_test PRIVATE ${OpenCV_LIBS} user32 gdi32)
  add_custom_command(TARGET live_scan_test POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/ScanModel" "$<TARGET_FILE_DIR:live_scan_test>/ScanModel"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/fixtures" "$<TARGET_FILE_DIR:live_scan_test>/fixtures")

  add_executable(dxgi_qr_test tools/dxgi_qr_test.cpp)
  target_compile_definitions(dxgi_qr_test PRIVATE ${BH3_WIN_DEFS})
  target_include_directories(dxgi_qr_test PRIVATE src ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(dxgi_qr_test PRIVATE ${OpenCV_LIBS} d3d11 dxgi user32)
  add_custom_command(TARGET dxgi_qr_test POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/ScanModel" "$<TARGET_FILE_DIR:dxgi_qr_test>/ScanModel"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/fixtures" "$<TARGET_FILE_DIR:dxgi_qr_test>/fixtures")

  add_executable(vision_tests tests/vision_tests.cpp)
  target_include_directories(vision_tests PRIVATE src ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(vision_tests PRIVATE ${OpenCV_LIBS})
  add_custom_command(TARGET vision_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/ScanModel" "$<TARGET_FILE_DIR:vision_tests>/ScanModel"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/fixtures" "$<TARGET_FILE_DIR:vision_tests>/fixtures")
  add_test(NAME vision_tests COMMAND vision_tests)
endif()

if(WIN32 AND (BUILD_DESKTOP_APP OR BUILD_DESKTOP_DIAGNOSTIC))
  find_package(Qt6 CONFIG REQUIRED COMPONENTS Widgets)
  qt_add_executable(Bh3_Scanner WIN32
    app/main.cpp
    app/main_window.cpp
    app/main_window.hpp
    app/add_account_sheet.cpp
    app/add_account_sheet.hpp
    app/add_account_official_page.cpp
    app/add_account_official_page.hpp
    app/add_account_bili_page.cpp
    app/add_account_bili_page.hpp
    app/captcha_window.cpp
    app/captcha_window.hpp
    app/async.cpp
    app/async.hpp
    app/qr_image.cpp
    app/qr_image.hpp
    app/style.hpp
    app/appicon.rc
  )
  target_link_libraries(Bh3_Scanner PRIVATE scanner_capture Qt6::Widgets Qt6::Network ${OpenCV_LIBS} advapi32)
  # 诊断钩子（--screenshot/--page）只在诊断构建编译（整改 §9.1 #5）。
  if(BUILD_QR_DIAGNOSTIC)
    target_compile_definitions(Bh3_Scanner PRIVATE BH3_DIAGNOSTIC_HOOKS=1)
  endif()

  # WebView2（内嵌极验验证窗口）：可选依赖。装了 vcpkg 的 webview2 端口就启用，
  # 没有则自动退化为"复制链接 + 外部浏览器"（app/captcha_window.cpp 内条件编译）。
  # 安装：vcpkg install webview2:x64-windows
  find_path(BH3_WEBVIEW2_INCLUDE_DIR WebView2.h)
  find_library(BH3_WEBVIEW2_LOADER_LIB NAMES WebView2Loader.dll WebView2Loader)
  if(BH3_WEBVIEW2_INCLUDE_DIR AND BH3_WEBVIEW2_LOADER_LIB)
    message(STATUS "WebView2 found: embedded captcha window enabled")
    target_compile_definitions(Bh3_Scanner PRIVATE BH3_HAS_WEBVIEW2=1)
    target_include_directories(Bh3_Scanner PRIVATE ${BH3_WEBVIEW2_INCLUDE_DIR})
    target_link_libraries(Bh3_Scanner PRIVATE ${BH3_WEBVIEW2_LOADER_LIB})
  else()
    message(STATUS "WebView2 not found: captcha falls back to external browser")
  endif()
  target_compile_definitions(Bh3_Scanner PRIVATE ${BH3_WIN_DEFS})
  target_compile_options(Bh3_Scanner PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
  # appicon.rc references "appicon.ico" relatively; give the resource compiler
  # the app directory so the reference resolves for any build directory.
  target_include_directories(Bh3_Scanner PRIVATE ${CMAKE_SOURCE_DIR}/app)
  add_custom_command(TARGET Bh3_Scanner POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/ScanModel" "$<TARGET_FILE_DIR:Bh3_Scanner>/ScanModel"
    # Qt does not deploy its platform plugins for shared builds here; without one
    # QApplication blocks on a "no platform plugin" dialog.
    COMMAND ${CMAKE_COMMAND} -E copy_directory
      "$<IF:$<CONFIG:Debug>,${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/debug/Qt6/plugins/platforms,${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/Qt6/plugins/platforms>"
      "$<TARGET_FILE_DIR:Bh3_Scanner>/platforms")
endif()
