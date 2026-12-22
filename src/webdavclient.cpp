#include "webdavclient.h"

#include <QAuthenticator>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QLocale>
#include <QPointer>
#include <QTimeZone>
#include <QTimer>
#include <QXmlStreamReader>

namespace {

// URL 去凭据后转字符串（错误信息/日志专用，密码绝不出现）。
QString safeUrl(const QUrl& url)
{
    QUrl u = url;
    u.setUserName(QString());
    u.setPassword(QString());
    return u.toString(QUrl::FullyEncoded);
}

QString statusHint(int status)
{
    switch (status) {
    case 400: return QStringLiteral("请求被服务端拒绝（地址或路径格式可能不对）");
    case 401: return QStringLiteral("账号或密码不正确（部分网盘需用应用专用密码/授权码，而非登录密码）");
    case 403: return QStringLiteral("无权访问该目录（查账号权限，或地址是否指向了只读共享）");
    case 404: return QStringLiteral("远程路径不存在");
    case 405: return QStringLiteral("方法不被允许（目录可能已存在，或该地址不是 WebDAV 服务）");
    case 409: return QStringLiteral("父目录不存在（需先建目录）");
    case 413: return QStringLiteral("文件超过服务端大小上限");
    case 423: return QStringLiteral("资源被锁定（可能有其他客户端正在同步）");
    case 507: return QStringLiteral("远程空间不足");
    default:
        if (status >= 500)
            return QStringLiteral("服务端内部错误，稍后重试");
        if (status >= 400)
            return QStringLiteral("请求失败");
        return QString();
    }
}


// HTTP 日期（getlastmodified）：RFC1123 "Mon, 22 Dec 2026 10:00:00 GMT"。
// Qt 的 RFC2822Date 不认 GMT 后缀，手动剥星期/时区后按 UTC 解析；
// 带数字时区偏移（+0800）时交给 RFC2822Date。
QDateTime parseHttpDate(const QString& value)
{
    QDateTime t = QDateTime::fromString(value, Qt::RFC2822Date);
    if (t.isValid())
        return t.toLocalTime();
    QString s = value.trimmed();
    const int comma = s.indexOf(QLatin1Char(','));
    if (comma >= 0)
        s = s.mid(comma + 1).trimmed();
    for (const QString& zone : {QStringLiteral(" GMT"), QStringLiteral(" UTC"),
                                QStringLiteral(" UT"), QStringLiteral(" Z")}) {
        if (s.endsWith(zone)) {
            s.chop(zone.size());
            break;
        }
    }
    t = QLocale::c().toDateTime(s.trimmed(),
                                QStringLiteral("d MMM yyyy HH:mm:ss"));
    if (!t.isValid())
        t = QLocale::c().toDateTime(s.trimmed(),
                                    QStringLiteral("d MMM yyyy HH:mm"));
    if (!t.isValid())
        return {};
    t.setTimeZone(QTimeZone::utc());
    return t.toLocalTime();
}

} // namespace

WebDavClient::WebDavClient(const WebDavConfig& config, QObject* parent)
    : QObject(parent)
    , m_config(config)
    , m_nam(new QNetworkAccessManager(this))
{
    m_nam->setProxy(m_config.proxy);
    // 服务端发 401 挑战时用配置的账号密码应答（与预置 Authorization 头互补，
    // 兼容要求先挑战后应答的服务端）。密码只交给 QAuthenticator，不落日志。
    connect(m_nam, &QNetworkAccessManager::authenticationRequired, this,
            [this](QNetworkReply*, QAuthenticator* auth) {
                auth->setUser(m_config.username);
                auth->setPassword(m_config.password);
            });
}

WebDavClient::~WebDavClient() = default;

void WebDavClient::setConfig(const WebDavConfig& config)
{
    m_config = config;
    m_nam->setProxy(m_config.proxy);
}

QString WebDavClient::configError() const
{
    const QUrl& u = m_config.baseUrl;
    if (!u.isValid() || u.host().isEmpty())
        return QStringLiteral("WebDAV 地址无效：请填写完整地址，如 https://dav.example.com/dav 。");
    const QString scheme = u.scheme().toLower();
    if (scheme != QLatin1String("https") && scheme != QLatin1String("http"))
        return QStringLiteral("WebDAV 地址须以 https://（推荐）或 http:// 开头，当前为 %1:// 。")
            .arg(scheme);
    if (m_config.username.trimmed().isEmpty())
        return QStringLiteral("WebDAV 用户名为空：请填写账号（部分网盘填邮箱）。");
    if (m_config.remoteDir.contains(QStringLiteral("..")))
        return QStringLiteral("远程目录不能包含 .. ：请填相对目录名，如 SnapTrans 。");
    return QString();
}

QUrl WebDavClient::joinUrl(const QUrl& baseUrl, const QString& remoteDir,
                           const QString& path)
{
    if (!baseUrl.isValid() || baseUrl.host().isEmpty())
        return QUrl();
    QStringList segments;
    const QString basePath = baseUrl.path();
    for (const QString& seg : basePath.split(QLatin1Char('/'), Qt::SkipEmptyParts))
        segments.append(QUrl::fromPercentEncoding(seg.toUtf8()));
    for (const QString& part : {remoteDir, path}) {
        for (const QString& seg : part.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
            if (seg == QLatin1String("..") || seg == QLatin1String("."))
                return QUrl(); // 防路径穿越：同步文件集不该逃出远程目录
            segments.append(seg);
        }
    }
    QUrl url = baseUrl;
    url.setUserName(QString());
    url.setPassword(QString());
    url.setQuery(QString());
    url.setFragment(QString());
    QString joined;
    for (const QString& seg : segments)
        joined += QLatin1Char('/')
                  + QString::fromLatin1(QUrl::toPercentEncoding(seg));
    url.setPath(joined.isEmpty() ? QStringLiteral("/") : joined,
                QUrl::TolerantMode);
    return url;
}

void WebDavClient::send(const QByteArray& method, const QString& path,
                        const QByteArray& body,
                        const QList<QPair<QByteArray, QByteArray>>& headers,
                        Callback callback, const QString* remoteDirOverride)
{
    const QString cfgErr = configError();
    const QUrl url = cfgErr.isEmpty()
                         ? joinUrl(m_config.baseUrl,
                                   remoteDirOverride ? *remoteDirOverride
                                                     : m_config.remoteDir,
                                   path)
                         : QUrl();
    if (!cfgErr.isEmpty() || !url.isValid()) {
        const QString err = !cfgErr.isEmpty()
                                ? cfgErr
                                : QStringLiteral("WebDAV 路径无效（%1）：不能包含 .. 。")
                                      .arg(path);
        // 恒异步回调，调用方无需区分同步/异步失败路径。
        QTimer::singleShot(0, this, [callback, err]() {
            WebDavResult r;
            r.error = err;
            callback(r);
        });
        return;
    }

    QNetworkRequest req(url);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);
    if (m_config.timeoutMs > 0)
        req.setTransferTimeout(m_config.timeoutMs);
    req.setHeader(QNetworkRequest::UserAgentHeader,
                  QStringLiteral("SnapTrans WebDAV Sync"));
    // 预置 Basic Auth 头：不少 WebDAV 服务端不发挑战、直接要求带头。
    const QByteArray cred = (m_config.username + QLatin1Char(':')
                             + m_config.password)
                                .toUtf8()
                                .toBase64();
    req.setRawHeader("Authorization", "Basic " + cred);
    for (const auto& h : headers)
        req.setRawHeader(h.first, h.second);

    QNetworkReply* reply = nullptr;
    if (method == "GET")
        reply = m_nam->get(req);
    else if (method == "PUT")
        reply = m_nam->put(req, body);
    else
        reply = m_nam->sendCustomRequest(req, method, body);

    const QString operation = QString::fromLatin1(method)
                              + QLatin1Char(' ')
                              + (path.isEmpty() ? QStringLiteral("(远程目录)") : path);
    const QString secret = m_config.password;
    QPointer<WebDavClient> self(this);
    connect(reply, &QNetworkReply::finished, this,
            [self, reply, callback, operation, url, secret, method]() {
                reply->deleteLater();
                if (!self)
                    return; // 对象已销毁：回调不再触发（见头文件约定）
                WebDavResult r;
                r.statusCode =
                    reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                r.data = reply->readAll();
                const bool httpOk = r.statusCode >= 200 && r.statusCode < 300;
                if (httpOk && reply->error() == QNetworkReply::NoError) {
                    r.ok = true;
                    if (method == "PROPFIND") {
                        QString parseErr;
                        r.entries = parsePropfind(r.data, &parseErr);
                        if (!parseErr.isEmpty()) {
                            r.ok = false;
                            r.error = QStringLiteral("%1 失败：%2（%3，HTTP %4）")
                                          .arg(operation, parseErr, safeUrl(url))
                                          .arg(r.statusCode);
                        }
                    }
                } else if (r.statusCode != 0) {
                    r.error = summarizeError(operation, url, r.statusCode,
                                             r.data, secret);
                } else {
                    // 网络层失败：DNS/连接拒绝/TLS/超时等，给 Qt 的详细原因。
                    r.error = QStringLiteral("%1 失败：%2（%3）。请检查网络、代理设置与地址是否可达。")
                                  .arg(operation, reply->errorString(), safeUrl(url));
                    if (!secret.isEmpty())
                        r.error.replace(secret, QStringLiteral("***"));
                }
                callback(r);
            });
}

void WebDavClient::propfind(const QString& path, int depth, Callback callback)
{
    static const QByteArray kBody =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
        "<propfind xmlns=\"DAV:\"><prop>"
        "<displayname/><resourcetype/><getcontentlength/>"
        "<getlastmodified/><getetag/>"
        "</prop></propfind>";
    send("PROPFIND", path, kBody,
         {{"Depth", QByteArray::number(depth)},
          {"Content-Type", "application/xml; charset=utf-8"}},
         std::move(callback));
}

void WebDavClient::get(const QString& path, Callback callback)
{
    send("GET", path, QByteArray(), {}, std::move(callback));
}

void WebDavClient::put(const QString& path, const QByteArray& data,
                       Callback callback)
{
    send("PUT", path, data,
         {{"Content-Type", "application/octet-stream"}},
         std::move(callback));
}

void WebDavClient::mkcol(const QString& path, Callback callback)
{
    send("MKCOL", path, QByteArray(), {}, std::move(callback));
}

void WebDavClient::ensureRemoteDir(Callback callback)
{
    const QStringList segments =
        m_config.remoteDir.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (segments.isEmpty()) {
        QTimer::singleShot(0, this, [callback]() {
            WebDavResult r;
            r.ok = true;
            r.statusCode = 207;
            callback(r);
        });
        return;
    }
    // 先整体探测：目录已存在则一次请求搞定；404 再逐级建。
    propfind(QString(), 0,
             [this, segments, callback](const WebDavResult& r) {
                 if (r.ok) {
                     callback(r);
                     return;
                 }
                 if (r.statusCode != 404) {
                     callback(r); // 401/403/网络错误：建目录也救不了，原样上报
                     return;
                 }
                 ensureDirLevel(segments, 0, callback);
             });
}

void WebDavClient::ensureDirLevel(const QStringList& segments, int index,
                                  Callback callback)
{
    if (index >= segments.size()) {
        WebDavResult r;
        r.ok = true;
        r.statusCode = 201;
        callback(r);
        return;
    }
    // 第 index 级目录相对 baseUrl 的路径：remoteDir 传空串拼 baseUrl + 前缀段。
    const QString prefix = segments.mid(0, index + 1).join(QLatin1Char('/'));
    const QString noRemoteDir;
    send("MKCOL", prefix, QByteArray(), {},
         [this, segments, index, callback](const WebDavResult& r) {
             // 201 建成；405 多为该级已存在（并发/探测竞态），继续下一级。
             if (r.ok || r.statusCode == 405)
                 ensureDirLevel(segments, index + 1, callback);
             else
                 callback(r);
         },
         &noRemoteDir);
}

void WebDavClient::testConnection(Callback callback)
{
    ensureRemoteDir([this, callback](const WebDavResult& r) {
        if (!r.ok) {
            callback(r);
            return;
        }
        propfind(QString(), 1, callback);
    });
}

QList<WebDavEntry> WebDavClient::parsePropfind(const QByteArray& xml,
                                               QString* error)
{
    if (error)
        error->clear();
    QList<WebDavEntry> entries;
    QXmlStreamReader reader(xml);
    WebDavEntry current;
    bool inResponse = false;
    bool inProp = false;
    QString text;
    while (!reader.atEnd()) {
        const auto token = reader.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const QString name = reader.name().toString();
            text.clear();
            if (name == QLatin1String("response")) {
                inResponse = true;
                current = WebDavEntry();
            } else if (name == QLatin1String("prop")) {
                inProp = true;
            } else if (inProp && name == QLatin1String("collection")) {
                current.isCollection = true;
            }
        } else if (token == QXmlStreamReader::Characters) {
            text += reader.text().toString();
        } else if (token == QXmlStreamReader::EndElement) {
            const QString name = reader.name().toString();
            const QString value = text.trimmed();
            if (name == QLatin1String("response") && inResponse) {
                if (current.name.isEmpty() && !current.href.isEmpty()) {
                    QString href = current.href;
                    while (href.endsWith(QLatin1Char('/')))
                        href.chop(1);
                    current.name = href.section(QLatin1Char('/'), -1);
                }
                entries.append(current);
                inResponse = false;
            } else if (name == QLatin1String("prop")) {
                inProp = false;
            } else if (inResponse && name == QLatin1String("href")) {
                current.href = QUrl::fromPercentEncoding(value.toUtf8());
            } else if (inProp && name == QLatin1String("displayname")) {
                current.name = value;
            } else if (inProp && name == QLatin1String("getcontentlength")) {
                bool okNum = false;
                const qint64 n = value.toLongLong(&okNum);
                current.size = okNum ? n : -1;
            } else if (inProp && name == QLatin1String("getlastmodified")) {
                current.lastModified = parseHttpDate(value);
            } else if (inProp && name == QLatin1String("getetag")) {
                current.etag = value;
            }
            text.clear();
        }
    }
    if (reader.hasError()) {
        if (error)
            *error = QStringLiteral("PROPFIND 响应解析失败：%1（该地址可能不是 WebDAV 服务）")
                         .arg(reader.errorString());
        return {};
    }
    if (entries.isEmpty() && error)
        *error = QStringLiteral("PROPFIND 响应里没有任何条目（该地址可能不是 WebDAV 服务）");
    return entries;
}

QString WebDavClient::summarizeError(const QString& operation, const QUrl& url,
                                     int statusCode, const QByteArray& body,
                                     const QString& secret)
{
    QString summary = QString::fromUtf8(body).simplified();
    if (summary.size() > 300)
        summary = summary.left(300) + QStringLiteral("…");
    if (!secret.isEmpty())
        summary.replace(secret, QStringLiteral("***"));
    QString err = QStringLiteral("%1 失败：HTTP %2").arg(operation).arg(statusCode);
    const QString hint = statusHint(statusCode);
    if (!hint.isEmpty())
        err += QStringLiteral("（%1）").arg(hint);
    err += QStringLiteral("，地址 %1").arg(safeUrl(url));
    if (!summary.isEmpty())
        err += QStringLiteral("，服务端响应：%1").arg(summary);
    err += QStringLiteral("。");
    return err;
}
