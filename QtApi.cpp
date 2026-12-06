#include "main.cpp"   // 单文件后端（声明部分）；必须最先（Windows: winsock2 先于 windows.h）
#include "QtApi.h"

#include <QByteArray>
#include <QClipboard>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QMimeDatabase>
#include <QStringList>
#include <QUrl>

#include <exception>
#include <map>
#include <string>

namespace {

// 把 "path?k=v&k2=v2" 拆成 path + query_params
void splitUrl(const QString& url, std::string& path, std::map<std::string, std::string>& query)
{
    const std::string u = url.toStdString();
    const size_t q = u.find('?');
    if (q == std::string::npos) { path = u; return; }
    path = u.substr(0, q);
    const std::string qs = u.substr(q + 1);
    size_t pos = 0;
    while (pos < qs.size()) {
        const size_t amp = qs.find('&', pos);
        const std::string pair = qs.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
        const size_t eq = pair.find('=');
        const std::string k = pair.substr(0, eq);
        const std::string v = (eq != std::string::npos) ? pair.substr(eq + 1) : std::string();
        if (!k.empty()) query[k] = util::url_decode(v);
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
}

QVariantMap parseBody(const std::string& body)
{
    QVariantMap out;
    if (body.empty()) {
        out.insert(QStringLiteral("ok"), false);
        out.insert(QStringLiteral("error"), QStringLiteral("empty response"));
        return out;
    }
    QJsonParseError pe{};
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray(body.data(), int(body.size())), &pe);
    if (pe.error != QJsonParseError::NoError) {
        out.insert(QStringLiteral("ok"), false);
        out.insert(QStringLiteral("raw"), QString::fromUtf8(body.data(), int(body.size())));
        return out;
    }
    if (doc.isObject()) return doc.object().toVariantMap();
    if (doc.isArray()) {
        out.insert(QStringLiteral("ok"), true);
        out.insert(QStringLiteral("items"), doc.toVariant());
        return out;
    }
    out.insert(QStringLiteral("ok"), false);
    out.insert(QStringLiteral("error"), QStringLiteral("unexpected json"));
    return out;
}


// 在工作线程中执行一次后端调用
QVariantMap invokeOnServer(YuanbaoServer* srv, const QString& method, const QString& url,
                           const QByteArray& body, const QString& contentType)
{
    QVariantMap err;
    if (!srv) {
        err.insert(QStringLiteral("ok"), false);
        err.insert(QStringLiteral("error"), QStringLiteral("server not ready"));
        return err;
    }
    HttpRequest req;
    req.method = method.toStdString();
    std::string path;
    splitUrl(url, path, req.query_params);
    req.path = path;
    req.body.assign(body.constData(), size_t(body.size()));
    if (!contentType.isEmpty()) req.headers["Content-Type"] = contentType.toStdString();
    try {
        HttpResponse resp = srv->route_api(req);
        if (resp.body.empty() && !resp.body_bytes.empty())
            resp.body.assign(resp.body_bytes.begin(), resp.body_bytes.end());
        return parseBody(resp.body);
    } catch (const std::exception& e) {
        err.insert(QStringLiteral("ok"), false);
        err.insert(QStringLiteral("error"), QString::fromUtf8(e.what()));
        return err;
    } catch (...) {
        err.insert(QStringLiteral("ok"), false);
        err.insert(QStringLiteral("error"), QStringLiteral("unknown error"));
        return err;
    }
}

} // namespace

// ═══════════════════ ApiWorker（工作线程）═══════════════════

void ApiWorker::run(const QString& key, const QString& method, const QString& url,
                    const QByteArray& body, const QString& contentType)
{
    emit done(key, invokeOnServer(m_server, method, url, body, contentType));
}

void ApiWorker::runUpload(const QString& key, const QString& url, const QString& filePath,
                          const QString& group, const QString& atUser, const QString& atNick)
{
    QVariantMap err;
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        err.insert(QStringLiteral("ok"), false);
        err.insert(QStringLiteral("error"), QStringLiteral("无法读取文件: ") + filePath);
        emit done(key, err);
        return;
    }
    const QByteArray data = f.readAll();
    f.close();
    if (data.isEmpty()) {
        err.insert(QStringLiteral("ok"), false);
        err.insert(QStringLiteral("error"), QStringLiteral("文件内容为空"));
        emit done(key, err);
        return;
    }
    const QString filename = QFileInfo(filePath).fileName();

    static const char* BOUNDARY = "----YBNATIVEBOUNDARY2026";
    QByteArray mp;
    auto field = [&mp](const char* name, const QString& value) {
        if (value.isEmpty()) return;
        mp += "--"; mp += BOUNDARY; mp += "\r\n";
        mp += "Content-Disposition: form-data; name=\""; mp += name; mp += "\"\r\n\r\n";
        mp += value.toUtf8(); mp += "\r\n";
    };
    mp += "--"; mp += BOUNDARY; mp += "\r\n";
    mp += "Content-Disposition: form-data; name=\"file\"; filename=\"";
    mp += filename.toUtf8(); mp += "\"\r\n";
    mp += "Content-Type: application/octet-stream\r\n\r\n";
    mp += data;
    mp += "\r\n";
    field("group", group);
    field("group_code", group);
    field("at_user", atUser);
    field("at_nickname", atNick);
    mp += "--"; mp += BOUNDARY; mp += "--\r\n";

    const QString ctype = QStringLiteral("multipart/form-data; boundary=") + QString::fromLatin1(BOUNDARY);
    emit done(key, invokeOnServer(m_server, QStringLiteral("POST"), url, mp, ctype));
}

void ApiWorker::runDataUrl(const QString& key, const QString& url)
{
    QVariantMap out;
    if (!m_server) {
        out.insert(QStringLiteral("ok"), false);
        emit done(key, out);
        return;
    }
    HttpRequest req;
    req.method = "GET";
    std::string path;
    splitUrl(url, path, req.query_params);
    req.path = path;
    try {
        HttpResponse resp = m_server->route_api(req);
        const std::string data = resp.body_bytes.empty()
            ? resp.body
            : std::string(resp.body_bytes.begin(), resp.body_bytes.end());
        if (data.empty()) {
            out.insert(QStringLiteral("ok"), false);
            emit done(key, out);
            return;
        }
        const std::string b64 = proto::base64_encode(
            reinterpret_cast<const unsigned char*>(data.data()), data.size());
        QString mime = QStringLiteral("image/png");
        const auto it = resp.headers.find("Content-Type");
        if (it != resp.headers.end() && !it->second.empty())
            mime = QString::fromStdString(it->second);
        out.insert(QStringLiteral("ok"), true);
        out.insert(QStringLiteral("dataUrl"),
                   QStringLiteral("data:") + mime + QStringLiteral(";base64,")
                       + QString::fromStdString(b64));
    } catch (...) {
        out.insert(QStringLiteral("ok"), false);
    }
    emit done(key, out);
}

// ═══════════════════ QtApi（主线程门面）═══════════════════

QtApi::QtApi(YuanbaoServer* server, QObject* parent)
    : QObject(parent)
{
    m_worker = new ApiWorker(server);
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(this, &QtApi::toWorker, m_worker, &ApiWorker::run);
    connect(this, &QtApi::uploadToWorker, m_worker, &ApiWorker::runUpload);
    connect(this, &QtApi::dataUrlToWorker, m_worker, &ApiWorker::runDataUrl);
    connect(m_worker, &ApiWorker::done, this, &QtApi::onWorkerDone);
    m_thread.start();

    m_poll = new QTimer(this);
    m_poll->setInterval(2000);
    connect(m_poll, &QTimer::timeout, this, &QtApi::pollStatus);
    m_poll->start();
    QTimer::singleShot(0, this, &QtApi::pollStatus);
}

QtApi::~QtApi()
{
    m_thread.quit();
    if (!m_thread.wait(5000)) {
        m_thread.terminate();
        m_thread.wait(1000);
    }
}

void QtApi::fetch(const QString& key, const QString& url)
{
    emit toWorker(key, QStringLiteral("GET"), url, QByteArray(), QString());
}

void QtApi::send(const QString& key, const QString& url, const QVariantMap& body)
{
    const QByteArray json = QJsonDocument::fromVariant(body).toJson(QJsonDocument::Compact);
    emit toWorker(key, QStringLiteral("POST"), url, json, QStringLiteral("application/json"));
}

void QtApi::upload(const QString& key, const QString& url, const QString& filePath,
                   const QString& group, const QString& atUser, const QString& atNick)
{
    emit uploadToWorker(key, url, filePath, group, atUser, atNick);
}

void QtApi::fetchDataUrl(const QString& key, const QString& url)
{
    emit dataUrlToWorker(key, url);
}

void QtApi::connectBot()
{
    m_connecting = true;
    emit statusChanged();
    send(QStringLiteral("__connect"), QStringLiteral("/api/connect"), QVariantMap());
}

void QtApi::disconnectBot()
{
    send(QStringLiteral("__disconnect"), QStringLiteral("/api/disconnect"), QVariantMap());
    m_connecting = false;
    applyStatus(false, false, m_botId, QStringLiteral("未连接"));
}

void QtApi::copyText(const QString& text)
{
    if (QClipboard* cb = QGuiApplication::clipboard())
        cb->setText(text);
}

QString QtApi::formatTime(const QString& iso)
{
    if (iso.isEmpty()) return QString();
    QDateTime dt = QDateTime::fromString(iso, Qt::ISODate);
    if (!dt.isValid())
        dt = QDateTime::fromString(iso, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    if (!dt.isValid()) return iso;
    return dt.toLocalTime().toString(QStringLiteral("HH:mm:ss"));
}



QString QtApi::urlToLocalPath(const QString& url)
{
    const QUrl u(url);
    // Android SAF（存储访问框架）返回的 content:// URI：Qt 的 QFile 可直接读取
    if (u.scheme() == QStringLiteral("content"))
        return url;
    if (u.isLocalFile())
        return u.toLocalFile();
    return url;
}



void QtApi::applyStatus(bool connected, bool connecting, const QString& botId, const QString& text)
{
    if (m_connected == connected && m_connecting == connecting
        && m_botId == botId && m_statusText == text)
        return;
    m_connected = connected;
    m_connecting = connecting;
    m_botId = botId;
    m_statusText = text;
    emit statusChanged();
}

void QtApi::onWorkerDone(const QString& key, const QVariantMap& result)
{
    if (key == QLatin1String("__status")) {
        // 防御：响应非法（解析失败）时保持上一次状态，
        // 否则会把"已连接"误显示成"未连接"。
        if (!result.value(QStringLiteral("ok")).toBool()) {
            qWarning("[QtApi] /api/status 响应异常，保持上一次连接状态");
            return;
        }
        const bool conn = result.value(QStringLiteral("connected")).toBool();
        const QString botId = result.value(QStringLiteral("bot_id")).toString();
        bool connecting = m_connecting && !conn;
        if (conn) {
            m_connecting = false;
            connecting = false;
        }
        applyStatus(conn, connecting, botId,
                    conn ? QStringLiteral("已连接")
                         : (connecting ? QStringLiteral("连接中…") : QStringLiteral("未连接")));
        return;
    }
    emit response(key, result);
}

void QtApi::pollStatus()
{
    emit toWorker(QStringLiteral("__status"), QStringLiteral("GET"),
                  QStringLiteral("/api/status"), QByteArray(), QString());
}
