// ⚠️ 必须最先包含 main.cpp（单文件后端）：
//  1) Windows 上 winsock2.h 必须先于 windows.h（Qt 头会引入 windows.h），否则 socket 类型冲突
//  2) 其中的兼容宏（mkdir/opendir/localtime_r 等）需在包含 Qt 头前取消，避免污染
#include "main.cpp"   // 单文件后端（声明部分）

#ifdef mkdir
#undef mkdir
#endif
#ifdef unlink
#undef unlink
#endif
#ifdef opendir
#undef opendir
#endif
#ifdef readdir
#undef readdir
#endif
#ifdef closedir
#undef closedir
#endif
#ifdef dirent
#undef dirent
#endif
#ifdef DIR
#undef DIR
#endif
#ifdef localtime_r
#undef localtime_r
#endif
#ifdef chdir
#undef chdir
#endif

#include "AppRuntime.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QDebug>

#if defined(_WIN32)
#include <direct.h>
#else
#include <unistd.h>
#endif

AppRuntime::AppRuntime() = default;

AppRuntime::~AppRuntime() {
    stopServer();
}

/**
 * 把 qrc:/web 下的内置资源递归复制到 destDir。
 *
 * 说明：界面已改为原生 QML，不再有 index.html/style.css/app.js 等 Web 前端文件，
 * 因此 /web 内只打包 config.json。
 * 策略：一律「缺失才复制」，不覆盖用户已修改的内容。
 */
static bool deployDir(const QString& srcQrc, const QString& dstDir, QString* errMsg) {
    QDir::root().mkpath(dstDir);
    QDir src(srcQrc);
    if (!src.exists()) {
        if (errMsg) *errMsg = "内置资源缺失: " + srcQrc;
        return false;
    }
    // 已无需要随版本强制覆盖的 Web 前端文件（保留该机制以便将来加入其他内置文件）
    static const QStringList alwaysOverwrite = {};
    const auto entries = src.entryInfoList(QDir::Files | QDir::AllDirs | QDir::NoDotAndDotDot);
    for (const QFileInfo& fi : entries) {
        QString dstPath = dstDir + "/" + fi.fileName();
        if (fi.isDir()) {
            if (!deployDir(fi.absoluteFilePath(), dstPath, errMsg)) return false;
            continue;
        }
        bool overwrite = alwaysOverwrite.contains(fi.fileName());
        if (overwrite) {
            // 旧部署文件可能被标记只读（ReadOnly），直接 remove/copy 会失败。
            // 先清除只读属性再覆盖。
            QFile::setPermissions(dstPath, QFile::permissions(dstPath) | QFileDevice::WriteOwner);
            QFile::remove(dstPath);
            if (!QFile::copy(fi.absoluteFilePath(), dstPath)) {
                if (errMsg) *errMsg = "复制资源失败: " + fi.absoluteFilePath();
                return false;
            }
        } else if (!QFile::exists(dstPath)) {
            if (!QFile::copy(fi.absoluteFilePath(), dstPath)) {
                if (errMsg) *errMsg = "复制资源失败: " + fi.absoluteFilePath();
                return false;
            }
        }
    }
    return true;
}

bool AppRuntime::deployTo(const QString& destDir, QString* errMsg) {
    return deployDir(":/web", destDir, errMsg);
}

bool AppRuntime::chdirTo(const QString& dir) {
#if defined(_WIN32)
    return _chdir(QDir::toNativeSeparators(dir).toLocal8Bit().constData()) == 0;
#else
    return ::chdir(dir.toUtf8().constData()) == 0;
#endif
}

bool AppRuntime::prepare(QString* errMsg) {
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    // 移动端：部署到应用私有数据目录
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QString www  = base + "/www";
    if (!deployTo(www, errMsg)) return false;
    m_workDir = www;
#else
    // 可移植模式：优先使用 exe 所在目录（exe 旁放 config.json），
    // 使整个目录可拷贝到任何电脑直接运行。
    const QString exeDir = QCoreApplication::applicationDirPath();
    if (QFile::exists(exeDir + "/config.json")) {
        // exe 旁已有 config.json（可移植交付）：直接以 exe 目录为工作目录。
        m_workDir = exeDir;
        // 界面为原生 QML（打包进 qrc），exe 旁只需 config.json；缺失时从 qrc 解包补齐。
        if (!QFile::exists(m_workDir + "/config.json")) {
            if (!deployTo(m_workDir, errMsg)) return false;
        }
    } else {
        // 无外部 config.json：回退到应用数据目录，从 qrc 解包整套前端资源。
        QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        QString www  = base + "/www";
        if (!deployTo(www, errMsg)) return false;
        m_workDir = www;
    }
#endif

    if (!chdirTo(m_workDir)) {
        if (errMsg) *errMsg = "切换工作目录失败: " + m_workDir;
        return false;
    }
    return true;
}

bool AppRuntime::startEmbedded() {
    if (m_server) return true;

    m_server = new YuanbaoServer();
    if (!m_server->load_config("config.json")) {
        qWarning("[AppRuntime] 加载 config.json 失败");
        delete m_server;
        m_server = nullptr;
        return false;
    }
    if (!m_server->start_no_http()) {
        qWarning("[AppRuntime] 纯内嵌后端初始化失败");
        delete m_server;
        m_server = nullptr;
        return false;
    }
    return true;
}

void AppRuntime::stopServer() {
    if (m_server) {
        m_server->stop();
        delete m_server;
        m_server = nullptr;
    }
}
