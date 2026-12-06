# 元宝 Bot 原生 Qt6 GUI

> 腾讯元宝开放平台 Bot 的桌面 GUI：**原生 Qt Quick (QML) 界面 + 单文件 C++17 后端**。
> 无 WebView、无 HTML/CSS/JS 前端、不监听任何网络端口 —— 界面与后端在**同一进程**内通过 C++ 桥直接调用。

**版本：0.0.1**

---

## ✨ 核心特性

- **原生界面**：Qt 6 Qt Quick + **Material** 风格（跨平台，Windows / Android / Linux / macOS 同一份 QML）。窗口宽时三栏，窄屏（手机/小窗）自动切「单栏 + 抽屉」。
- **两个单文件**：`main.cpp` 是全部后端 + Qt 入口；`Main.qml` 是全部界面（其余组件均为其内联 `component`）。
- **进程内异步桥**：QML 通过 `QtApi` 调后端 `route_api`，**所有调用都在专用工作线程串行执行**，结果经信号回主线程 —— 扫描群、拉成员、上传文件等耗时接口不会冻结界面。
- **三平台通道**：元宝（AppKey/AppSecret → WSS）、QQ Bot（AppID/AppSecret → 官方 Bot API v2）、微信 ClawBot（扫码登录 → HTTP 长轮询）。
- **零网络暴露**：不启动 HTTP 服务器。
- **工作目录 = exe 目录**：后端用相对路径读写 `config.json` / `logs/` / `ico/`，整个目录可拷贝到其他机器运行。

---

## 📁 项目结构

```
yuanbao-gui/
├── main.cpp                    # 唯一编译单元：声明 + 实现（#ifdef YUANBAO_IMPLEMENTATION）+ Qt 入口 main()
├── QtApi.{h,cpp}               # QML ↔ 后端 进程内异步桥（工作线程串行执行 route_api）
├── AppRuntime.{h,cpp}          # 运行环境：工作目录、qrc 资源部署、服务器生命周期
├── Main.qml                    # 全部界面（单文件）：主窗口 + 内联组件
│                               #   component MessageBubble  消息气泡（文本/引用/图片/媒体）
│                               #   component StickerPanel   贴纸面板（异步加载图标）
│                               #   component ChannelsDialog 通道与设置（QQ/微信/元宝凭证）
│                               #   component GroupRow / MemberRow  列表行
├── config.json                 # 配置模板（已去敏，运行时实际读 exe 旁的那份）
├── ico/                        # 贴纸图标（运行时资源）
├── CMakeLists.txt              # 构建配置（qrc 由 Python 脚本生成，保证 UTF-8）
├── android/                    # APK 清单（Android 版 OpenSSL 放在项目外，见下方构建说明）
├── .tmp/qrc_utf8.py            # qrc 编码辅助脚本（构建必需，勿删）
└── README.md / .gitignore
```

---

## 🚀 构建

### Windows

```bat
cmake -S . -B build -G "MinGW Makefiles" ^
  -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_PREFIX_PATH=C:/Qt/6.11.1/mingw_64 ^
  -DCMAKE_CXX_COMPILER=C:/Qt/Tools/mingw1310_64/bin/g++.exe ^
  -DOPENSSL_ROOT_DIR=D:/mingw64
cmake --build build -j 8
windeployqt --qmldir . build/YuanbaoGUI.exe
```

产物：`build\YuanbaoGUI.exe`（双击即可运行）。

> 注意 1：`--qmldir` 指向项目根目录（QML 就在根目录）。
> 注意 2：`CMakeLists.txt` 把 `RUNTIME_OUTPUT_DIRECTORY` 固定为 `${CMAKE_SOURCE_DIR}/build`，
> 因此无论 `-B` 指定哪个构建目录，exe 都会输出到项目的 `build/`。
> 注意 3：构建目录路径**不要含中文**（MinGW Makefiles 会因非 ASCII 路径报 `DependInfo.cmake not found`）。

### Android (arm64 APK)

**前置：Android 版 OpenSSL**（Android 只提供未导出的 BoringSSL，Qt for Android 也不自带，必须自备）
目录结构：`<任意位置>/include/openssl/*.h` + `<任意位置>/lib/arm64-v8a/libssl.so`、`libcrypto.so`。
可用 [KDAB/android_openssl](https://github.com/KDAB/android_openssl) 的预编译包，或用 NDK 自行交叉编译。

查找顺序：`-DANDROID_OPENSSL_DIR` → 环境变量 → 项目内 `android_openssl/` → `D:/android_openssl` → `C:/android_openssl`，都没有则报错提示。
**推荐放在项目外**（与 Windows 的 `D:/mingw64` 同一思路），例如 `D:/android_openssl`。

```bat
set ANDROID_SDK_ROOT=D:/AndroidSdk
set ANDROID_NDK_ROOT=D:/AndroidSdk/ndk/26.3.11579264
set JAVA_HOME=D:/jdk17

cmake -S . -B build-android -G "MinGW Makefiles" ^
  -DCMAKE_TOOLCHAIN_FILE=%ANDROID_NDK_ROOT%/build/cmake/android.toolchain.cmake ^
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24 ^
  -DANDROID_SDK_ROOT=%ANDROID_SDK_ROOT% -DANDROID_NDK_ROOT=%ANDROID_NDK_ROOT% ^
  -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_PREFIX_PATH=C:/Qt/6.11.1/android_arm64_v8a ^
  -DQT_HOST_PATH=C:/Qt/6.11.1/mingw_64 ^
  -DANDROID_OPENSSL_DIR=D:/android_openssl
cmake --build build-android -j 8
```

产物：`build-android/android-build/YuanbaoGUI.apk`（release 未签名，安装前需 `apksigner` 签名，或改 Debug 构建自动签名）。

> 环境提示：NDK 26.x 的工具链与 **CMake 4.x** 不兼容（会在 `find_package(Qt6)` 阶段报 `Threads could not be found`），需用 CMake **3.2x**。

---

## ⚙️ 关键技术点

### 1. 单文件后端与 `YUANBAO_IMPLEMENTATION`

`main.cpp` 里的成员函数都是**类外定义**，而类外定义**不会隐式 inline**，被多个 TU 包含就会重复定义。因此实现段用 `#ifdef YUANBAO_IMPLEMENTATION` 包住，CMake 只对 `main.cpp` 这一个翻译单元定义该宏；`QtApi.cpp` / `AppRuntime.cpp` 也 `#include "main.cpp"`，但只取声明。

各 TU **必须最先** include 它（Windows 上 `winsock2.h` 要先于 `windows.h`）。

### 2. 为什么桥必须异步

后端 `route_api` 里有真正耗时的接口（扫描全部群、拉群成员、上传大文件）。若在 QML 主线程同步调用，界面会立即"未响应"。现在 `ApiWorker` 在专用 `QThread` 里**串行**执行所有调用（后端非线程安全，串行即安全），QML 侧立即返回，结果经 `response(key, data)` 回主线程分发。

### 3. 不要把布局属性绑定成环

消息气泡宽度必须用**纯计算**函数（`estimatedWidth()`），不能写成 `width: contentCol.implicitWidth + 24`：`Text(wrapMode)` 的 `implicitWidth` 又取决于宽度，会形成绑定循环把主线程跑满。

### 4. Qt 运行时 CRT 一致性（Windows）

Qt 官方预编译的 MinGW DLL 链接 `msvcrt`，**必须用同样链接 msvcrt 的工具链**（如 Qt 自带的 `mingw_64`）。用 ucrt 构建的 g++ 会因 CRT 不匹配导致堆损坏崩溃。

### 5. 线程生命周期

- `std::thread` 若仍 `joinable` 就被重新赋值，C++ 会直接 `std::terminate()` —— 所有线程成员重新赋值前都先 `join()`。
- 后台任务不用 `detach()`（线程捕获 `this` 却可能活过对象 → use-after-free），改为 `spawn_bg()` 登记、`stop()` 时统一 join。
- `joinable()` **不能**用来判断线程是否已结束（结束后仍为 true），要用专门的退出标志。

### 6. 内联组件

`Main.qml` 用 Qt 6 的 `component X: Type {}` 把消息气泡、贴纸面板、通道对话框都收在同一文件里。内联组件**访问不到外层 id**，因此这些组件只依赖自身属性与上下文属性 `api`。

---

## 📦 依赖

| 依赖 | 说明 |
|---|---|
| Qt 6.x | 需含 `Core` `Gui` `Qml` `Quick` `QuickControls2` `QuickDialogs2`（**不需要 Widgets、不需要 WebView**） |
| OpenSSL | WSS 加密连接必需 |
| CMake ≥ 3.16 + MinGW-w64 | **编译器 CRT 必须与 Qt 一致**（通常 msvcrt） |
| Python（构建期） | `.tmp/qrc_utf8.py` 生成 UTF-8+BOM 的 qrc |
| Android SDK + NDK + JDK 17 | 仅 APK 构建需要 |
| Android 版 OpenSSL | 仅 APK 构建需要；放在项目外，用 `-DANDROID_OPENSSL_DIR` 指定 |

---

## ✅ 功能状态

**元宝通道**：连接/断开、多 Bot 切换、群列表与切换、消息流（文本/引用/图片/贴纸/文件/视频）、右键消息菜单（引用/复制/删除）、@ 提及、图片/文件/视频发送、贴纸面板、刷屏、清空消息、明暗主题、思考气泡（手动开关）、Qt 日志落盘 `qt_error.log`。

**QQ Bot 通道**：AppID/Secret 连接、收消息、文本（被动回复优先）、本地图片/文件/视频/语音、URL 媒体、高级消息透传（markdown/keyboard/ark，JSON 直发）。

**微信 ClawBot 通道**：扫码登录（含 PIN）、收消息、文本、媒体收发（AES-128-ECB + CDN）、typing、实名绑定/查询。

**界面**：三栏自适应（窄屏转抽屉）、通道切换（元宝/QQ/微信）、右键菜单、提示条。

---

## ⚠️ 安全提示

运行时配置里保存的是**明文凭证**：

| 键 | 用途 |
|---|---|
| `BOTS[].APP_KEY` / `APP_SECRET` | 元宝开放平台 |
| `QQBOT_APP_SECRET` | QQ 开放平台机器人 |
| `WEIXIN_BOT_TOKEN` | 微信 ClawBot（扫码成功后自动写入） |

- 仓库里的 `config.json` 是**已去敏的模板**（打包进 qrc，必须入库）
- 程序运行时读写的是 **exe 同目录的 `config.json`** 或 `%APPDATA%\Yuanbao\YuanbaoGUI\www\config.json`
- 请勿把真实凭证写进仓库里的 `config.json`；一旦泄露，立即在对应平台重置密钥
- 微信 `bot_token` 等同于登录态，泄露后对方可直接以该机器人身份收发消息

---

## 📄 许可证

GPL-3.0
