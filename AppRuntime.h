#pragma once
#include <QString>
#include <QStringList>

class YuanbaoServer;

/**
 * AppRuntime - 应用运行时环境
 *
 * 职责：
 *  1. 确定并准备"工作目录"：
 *     - 桌面端：exe 所在目录（exe 旁有 config.json 即视为便携运行，可用 exe 目录）
 *     - 移动端：应用私有数据目录（从 qrc 部署一份到可写目录）
 *  2. 切换进程工作目录，使内嵌后端的相对路径读写（config.json / logs / plugins / ico）稳定有效。
 *  3. 内嵌启动 YuanbaoServer（实现位于 main.cpp）。
 *
 * 说明：界面为原生 QML（打包进 qrc 的 /qml），不再需要 exe 旁的 HTML/JS/CSS 资源。
 */
class AppRuntime {
public:
    AppRuntime();
    ~AppRuntime();

    // 纯内嵌模式：不监听任何 HTTP 端口；QML 经进程内桥（QtApi）直调后端。
    void setEmbeddedMode(bool on) { m_embeddedMode = on; }

    // 准备运行环境。返回 false 表示失败，errMsg 给出原因。
    bool prepare(QString* errMsg = nullptr);

    // 纯内嵌模式：加载配置并初始化后端（无 HTTP 监听）。
    bool startEmbedded();

    // 停止后端服务器。
    void stopServer();

    // 后端服务器指针（供 GUI 桥使用）。
    YuanbaoServer* server() const { return m_server; }

private:
    bool deployTo(const QString& destDir, QString* errMsg);
    bool chdirTo(const QString& dir);

    YuanbaoServer* m_server = nullptr;
    QString m_workDir;
    bool    m_embeddedMode = false;   // 纯内嵌（无 HTTP 端口）
};
