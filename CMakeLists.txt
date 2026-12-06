cmake_minimum_required(VERSION 3.16)
project(YuanbaoGUI VERSION 0.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# ── 平台识别 ──
if(ANDROID_ABI OR IOS)
  set(YB_MOBILE ON)
else()
  set(YB_MOBILE OFF)
endif()

# ── Qt 模块 ──
# 界面为原生 Qt Quick（QML）实现：无 WebView2 / QtWebView / HTML 前端。
# Android 交叉编译：NDK 工具链的 FIND_ROOT_PATH_MODE_PACKAGE=ONLY 会干扰 find_package，
# 需显式指定各组件目录。
if(ANDROID_ABI)
  set(Qt6_DIR "${CMAKE_PREFIX_PATH}/lib/cmake/Qt6")
  set(Qt6Core_DIR "${CMAKE_PREFIX_PATH}/lib/cmake/Qt6Core")
  set(Qt6Network_DIR "${CMAKE_PREFIX_PATH}/lib/cmake/Qt6Network")
  set(Qt6Gui_DIR "${CMAKE_PREFIX_PATH}/lib/cmake/Qt6Gui")
  set(Qt6Qml_DIR "${CMAKE_PREFIX_PATH}/lib/cmake/Qt6Qml")
  set(Qt6Quick_DIR "${CMAKE_PREFIX_PATH}/lib/cmake/Qt6Quick")
  set(Qt6QuickControls2_DIR "${CMAKE_PREFIX_PATH}/lib/cmake/Qt6QuickControls2")
  set(Qt6QuickDialogs2_DIR "${CMAKE_PREFIX_PATH}/lib/cmake/Qt6QuickDialogs2")
  list(APPEND CMAKE_FIND_ROOT_PATH "${CMAKE_PREFIX_PATH}")
endif()

# 只依赖跨平台 Qt 模块（不含 QtWidgets —— Android/iOS 官方不提供，
# 用了它就会把程序锁死在桌面端；文件选择改用 QML 的 QtQuick.Dialogs）。
find_package(Qt6 REQUIRED COMPONENTS Core Network Gui Qml Quick QuickControls2 QuickDialogs2)
set(QT_DEPS Qt6::Core Qt6::Network Qt6::Gui
            Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::QuickDialogs2)

# Qt 6 标准项目设置（提供 qt_add_executable 等宏与 finalize 钩子）
qt_standard_project_setup()

# ── OpenSSL（WSS 加密连接必需）──
# Android 系统只提供未导出的 BoringSSL，Qt for Android 也不自带 OpenSSL，
# 因此需自备「目标 ABI 的头文件 + libssl/libcrypto.so」。
# 该依赖**不必放进项目**：与 Windows 的 OPENSSL_ROOT_DIR 同一思路，
# 用 -DANDROID_OPENSSL_DIR=<目录> 指向工具链侧的共享副本即可；
# 若未指定，则依次尝试项目内 android_openssl/、环境变量、D:/android_openssl。
if(ANDROID_ABI)
  set(ANDROID_OPENSSL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android_openssl" CACHE PATH
      "Android 版 OpenSSL 根目录（内含 include/ 与 lib/<ABI>/）")

  if(NOT EXISTS "${ANDROID_OPENSSL_DIR}/include/openssl/ssl.h")
    foreach(cand "$ENV{ANDROID_OPENSSL_DIR}" "D:/android_openssl" "C:/android_openssl")
      if(cand AND EXISTS "${cand}/include/openssl/ssl.h")
        set(ANDROID_OPENSSL_DIR "${cand}")
        break()
      endif()
    endforeach()
  endif()

  if(NOT EXISTS "${ANDROID_OPENSSL_DIR}/include/openssl/ssl.h")
    message(FATAL_ERROR
      "找不到 Android 版 OpenSSL。请用 -DANDROID_OPENSSL_DIR=<目录> 指定；"
      "该目录内需有 include/openssl/ 与 lib/${ANDROID_ABI}/libssl.so、libcrypto.so。"
      "（可用 KDAB/android_openssl 的预编译包）")
  endif()

  set(OPENSSL_INCLUDE_DIR "${ANDROID_OPENSSL_DIR}/include")
  set(OPENSSL_LIB_DIR "${ANDROID_OPENSSL_DIR}/lib/${ANDROID_ABI}")
  message(STATUS "Android OpenSSL: ${ANDROID_OPENSSL_DIR}  (ABI ${ANDROID_ABI})")
else()
  find_package(OpenSSL REQUIRED)
endif()

# ── 资源清单（qrc）──
#  /web : config.json（运行时由 AppRuntime 解包到工作目录）
#  /qml : 原生界面 Main.qml（全部界面与内联组件都在这一个文件里）
# 注意：qrc 生成于 build 目录，文件条目一律使用绝对路径；非 ASCII 文件名不打包。
set(WEB_ENTRIES "")
foreach(f config.json)
  set(WEB_ENTRIES "${WEB_ENTRIES}        <file alias=\"${f}\">${CMAKE_CURRENT_SOURCE_DIR}/${f}</file>\n")
endforeach()
# QML 界面：单文件 Main.qml（MessageBubble / StickerPanel / ChannelsDialog / GroupRow /
# MemberRow 均为其内联 component，无需 qmldir 注册）。qrc 内以 /qml 前缀打包，
# 运行时入口为 qrc:/qml/Main.qml。
set(QML_FILES
  Main.qml)

set(QML_ENTRIES "")
foreach(f ${QML_FILES})
  get_filename_component(base ${f} NAME)
  set(QML_ENTRIES "${QML_ENTRIES}        <file alias=\"${base}\">${CMAKE_CURRENT_SOURCE_DIR}/${f}</file>\n")
endforeach()

# 生成 resources.qrc（用 Python 保证 UTF-8+BOM 编码）
string(CONCAT QRC_CONTENT
  "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
  "<!DOCTYPE RCC>\n"
  "<RCC version=\"1.0\">\n"
  "  <qresource prefix=\"/web\">\n"
  "${WEB_ENTRIES}"
  "  </qresource>\n"
  "  <qresource prefix=\"/qml\">\n"
  "${QML_ENTRIES}"
  "  </qresource>\n"
  "</RCC>\n"
)
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/resources.qrc.tmp ${QRC_CONTENT})
execute_process(
  COMMAND python ${CMAKE_CURRENT_SOURCE_DIR}/.tmp/qrc_utf8.py
          ${CMAKE_CURRENT_BINARY_DIR}/resources.qrc.tmp
          ${CMAKE_CURRENT_BINARY_DIR}/resources.qrc
  RESULT_VARIABLE QRC_PY_RESULT
)
if(NOT QRC_PY_RESULT EQUAL 0)
  string(ASCII 239 187 191 QRC_BOM)
  file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/resources.qrc "${QRC_BOM}${QRC_CONTENT}")
endif()
file(REMOVE ${CMAKE_CURRENT_BINARY_DIR}/resources.qrc.tmp)

# ── Android APK 配置（必须在 add_executable 前设置）──
if(ANDROID_ABI)
  set(ANDROID 1)
  set(ANDROID_PACKAGE_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/android)
  set(QT_ANDROID_MINIMUM_PLATFORM "android-24")
  set(QT_ANDROID_TARGET_SDK_VERSION "android-36")
  set(QT_ANDROID_COMPILE_SDK_VERSION "android-36")
endif()

# ── 源文件 ──
# 后端 + GUI 入口都在 main.cpp（单文件）：
#   - 它作为编译单元参与构建（CMake 只对它定义 YUANBAO_IMPLEMENTATION → 编译实现段）
#   - QtApi.cpp / AppRuntime.cpp 也 #include 它，但只拿到声明
#   - 各 TU 都必须最先包含它（Windows: winsock2.h 先于 windows.h）
set(SOURCES
  main.cpp
  AppRuntime.cpp
  AppRuntime.h
  QtApi.cpp
  QtApi.h
  ${CMAKE_CURRENT_BINARY_DIR}/resources.qrc
)

# main.cpp 既是后端（声明+实现）又是 GUI 入口：只给「这一个翻译单元」
# 定义 YUANBAO_IMPLEMENTATION，让它编译实现段；QtApi.cpp / AppRuntime.cpp
# include 本文件时没有该宏，只拿到声明 → 不会重复定义。
set_source_files_properties(main.cpp PROPERTIES COMPILE_DEFINITIONS "YUANBAO_IMPLEMENTATION")

qt_add_executable(YuanbaoGUI ${SOURCES})

if(WIN32)
  # GUI 子系统：启动时不弹出控制台窗口
  set_target_properties(YuanbaoGUI PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

# GUI 版：屏蔽 main.cpp 里的命令行 main，由本工程提供入口
target_compile_definitions(YuanbaoGUI PRIVATE NOMINMAX)
if(NOT WIN32)
  target_compile_options(YuanbaoGUI PRIVATE -Wall -Wextra)
endif()
if(WIN32)
  # main.cpp 既是主文件又被 include，其 #pragma once 会触发该警告（无害）
  target_compile_options(YuanbaoGUI PRIVATE -Wall -Wno-pragma-once-outside-header)
endif()

target_include_directories(YuanbaoGUI PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

if(WIN32)
  target_link_libraries(YuanbaoGUI PRIVATE
    ${QT_DEPS}
    OpenSSL::SSL OpenSSL::Crypto
    ws2_32 urlmon ole32
  )
  if(MSVC)
    target_compile_options(YuanbaoGUI PRIVATE /utf-8)
  endif()
elseif(ANDROID_ABI)
  target_include_directories(YuanbaoGUI PRIVATE ${OPENSSL_INCLUDE_DIR})
  target_link_libraries(YuanbaoGUI PRIVATE
    ${QT_DEPS}
    ${OPENSSL_LIB_DIR}/libssl.so
    ${OPENSSL_LIB_DIR}/libcrypto.so
  )
  set_target_properties(YuanbaoGUI PROPERTIES
    QT_ANDROID_EXTRA_LIBS "${OPENSSL_LIB_DIR}/libssl.so;${OPENSSL_LIB_DIR}/libcrypto.so"
  )
else()
  target_link_libraries(YuanbaoGUI PRIVATE
    ${QT_DEPS}
    OpenSSL::SSL OpenSSL::Crypto
  )
endif()

if(WIN32)
  set_target_properties(YuanbaoGUI PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_SOURCE_DIR}/build
  )
endif()
