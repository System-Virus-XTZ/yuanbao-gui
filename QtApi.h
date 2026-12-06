#pragma once

/**
 * QtApi.h — QML ↔ 后端 进程内异步桥
 *
 * 为什么必须异步：
 *   后端 route_api 里有多个耗时接口（/api/groups 会扫描机器人所在所有群、
 *   /api/members 会发起成员查询、上传接口要传输文件），单次可阻塞数秒到数十秒。
 *   若在 QML（GUI）主线程直接同步调用，界面会立刻冻结（“一运行就卡死”）。
 *
 * 方案：
 *   - 专用工作线程 ApiWorker 串行执行所有后端调用（route_api 非线程安全，
 *     必须保证同一时刻只有一个线程访问 → 单工作线程 + 事件循环天然串行）。
 *   - QML 侧调用 api.fetch/send/upload/... 立即返回，结果经 response(key, data)
 *     信号回到主线程。
 */

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QThread>
#include <QTimer>
#include <QVariantMap>

class YuanbaoServer;

// ── 工作线程：串行执行后端调用 ──
class ApiWorker : public QObject {
    Q_OBJECT

public:
    explicit ApiWorker(YuanbaoServer* server) : m_server(server) {}

public slots:
    void run(const QString& key, const QString& method, const QString& url,
             const QByteArray& body, const QString& contentType);
    void runUpload(const QString& key, const QString& url, const QString& filePath,
                   const QString& group, const QString& atUser, const QString& atNick);
    void runDataUrl(const QString& key, const QString& url);

signals:
    void done(const QString& key, const QVariantMap& result);

private:
    YuanbaoServer* m_server = nullptr;
};

// ── QML 门面：主线程对象，方法立即返回 ──
class QtApi : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool connected READ connected NOTIFY statusChanged)
    Q_PROPERTY(bool connecting READ connecting NOTIFY statusChanged)
    Q_PROPERTY(QString botId READ botId NOTIFY statusChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusChanged)

public:
    explicit QtApi(YuanbaoServer* server, QObject* parent = nullptr);
    ~QtApi() override;

    // GET（结果经 response(key, data) 返回）
    Q_INVOKABLE void fetch(const QString& key, const QString& url);
    // POST JSON
    Q_INVOKABLE void send(const QString& key, const QString& url, const QVariantMap& body);
    // multipart 上传（图片/文件/视频）
    Q_INVOKABLE void upload(const QString& key, const QString& url, const QString& filePath,
                            const QString& group, const QString& atUser, const QString& atNick);
    // 二进制资源 → data URL（响应中带 dataUrl 字段）
    Q_INVOKABLE void fetchDataUrl(const QString& key, const QString& url);

    Q_INVOKABLE void connectBot();
    Q_INVOKABLE void disconnectBot();

    // 纯本地计算（不访问后端），主线程安全
    Q_INVOKABLE QString formatTime(const QString& iso);
    // 复制文本到系统剪贴板（右键菜单用）
    Q_INVOKABLE void copyText(const QString& text);

    // 把 QML FileDialog 返回的 URL 转成后端可读的路径（跨平台）：
    //   Windows/macOS/Linux: file:///D:/a.png -> D:/a.png
    //   Android: content://... 原样返回（Qt 的 QFile 支持直接读取 content URI）
    // 文件选择本身由 QML 的 QtQuick.Dialogs.FileDialog 完成，不再依赖 QtWidgets。
    Q_INVOKABLE QString urlToLocalPath(const QString& url);



    bool connected() const { return m_connected; }
    bool connecting() const { return m_connecting; }
    QString botId() const { return m_botId; }
    QString statusText() const { return m_statusText; }

signals:
    void toWorker(const QString& key, const QString& method, const QString& url,
                  const QByteArray& body, const QString& contentType);
    void uploadToWorker(const QString& key, const QString& url, const QString& filePath,
                        const QString& group, const QString& atUser, const QString& atNick);
    void dataUrlToWorker(const QString& key, const QString& url);
    void response(const QString& key, const QVariantMap& data);
    void statusChanged();
    void toast(const QString& text, const QString& type);

private slots:
    void onWorkerDone(const QString& key, const QVariantMap& result);
    void pollStatus();

private:
    void applyStatus(bool connected, bool connecting, const QString& botId, const QString& text);

    QThread m_thread;
    ApiWorker* m_worker = nullptr;
    QTimer* m_poll = nullptr;
    bool m_connected = false;
    bool m_connecting = false;
    QString m_botId;
    QString m_statusText;
};
