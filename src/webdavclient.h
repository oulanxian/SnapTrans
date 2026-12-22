#pragma once
#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QNetworkProxy>
#include <QObject>
#include <QString>
#include <QUrl>

#include <functional>

class QNetworkAccessManager;

// WebDAV 客户端（模块F）：PROPFIND / GET / PUT / MKCOL，Basic Auth。
//
// 集成说明：
//   - 代理由调用方以 QNetworkProxy 传入（与 Translator::setProxy 同一
//     语义：socks5/http 显式代理，其余传默认构造的 QNetworkProxy 走
//     全局设置；SyncEngine::proxyFromSettings 可直接把 AppSettings 的
//     proxyMode/proxyHost/proxyPort 转成 QNetworkProxy）。
//   - 所有操作异步、回调恒在 GUI 线程触发（内部 QNetworkAccessManager
//     所在线程）；回调只触发一次。对象销毁时在途请求被中止、回调不再触发，
//     调用方不要在回调里 delete 本对象（可用 deleteLater）。
//   - 密码只进 Authorization 头：不写日志、不进错误信息；错误信息含
//     HTTP 状态码 + 响应体摘要（截断、且把可能被服务端回显的密码抹掉），
//     URL 一律以去凭据形式出现。
//   - 路径参数 path 均为“相对远程目录”的文件名/子路径（如 "vocab.json"、
//     "history/index.json"），内部拼 baseUrl + remoteDir + path 并做
//     百分号编码；不要传绝对 URL。

struct WebDavConfig {
    QUrl baseUrl;                 // 如 https://dav.example.com/dav（末尾斜杠可有可无）
    QString username;
    QString password;             // 只用于 Basic Auth 头，见类注释
    QString remoteDir = QStringLiteral("SnapTrans"); // baseUrl 下的同步目录，可多级 "a/b"，空 = 直接用 baseUrl
    QNetworkProxy proxy;          // 默认构造 = 跟随全局代理设置
    int timeoutMs = 30000;        // 单请求传输超时；<=0 不设超时
};

struct WebDavEntry {
    QString name;          // displayname（缺失时取 href 最后一段解码后）
    QString href;          // 服务端返回的原始 href（已解码路径）
    bool isCollection = false;
    qint64 size = -1;      // getcontentlength；未知为 -1
    QDateTime lastModified; // getlastmodified（UTC 转本地）；未知为无效
    QString etag;
};

struct WebDavResult {
    bool ok = false;
    int statusCode = 0;    // HTTP 状态码；网络层失败（DNS/连接/超时）为 0
    QString error;         // ok=false 时的详细中文原因（状态码+响应摘要，不含密码）
    QByteArray data;       // GET 的响应体
    QList<WebDavEntry> entries; // PROPFIND 解析结果（含目录自身，depth 语义见 propfind）
};

class WebDavClient : public QObject
{
    Q_OBJECT
public:
    using Callback = std::function<void(const WebDavResult&)>;

    explicit WebDavClient(const WebDavConfig& config, QObject* parent = nullptr);
    ~WebDavClient() override;

    void setConfig(const WebDavConfig& config); // 含代理更新；不影响已发出的请求
    WebDavConfig config() const { return m_config; }

    // 配置可用性校验（地址协议/主机、用户名）：可用返回空串，
    // 否则返回带填写指引的中文原因（不含密码）。各操作发出前也会先校验，
    // 不可用时异步回调失败结果，不发网络请求。
    QString configError() const;

    // PROPFIND：path 相对远程目录（空串 = 远程目录本身）。
    // depth=0 只查自身，depth=1 含直接子项。目录不存在时 ok=false、statusCode=404，
    // 调用方可据此走 mkcol 建目录（ensureRemoteDir 已封装）。
    void propfind(const QString& path, int depth, Callback callback);
    // GET 文件内容；不存在 ok=false、statusCode=404（同步引擎据此判定远程缺失）。
    void get(const QString& path, Callback callback);
    // PUT 上传（覆盖写）；父目录必须已存在（ensureRemoteDir 先行），
    // 多数服务端对父目录不存在返回 409。
    void put(const QString& path, const QByteArray& data, Callback callback);
    // MKCOL 建一层目录；已存在时多数服务端返回 405，此时 ok=false、
    // statusCode=405，ensureRemoteDir 会把 405 视为已存在。
    void mkcol(const QString& path, Callback callback);
    // 逐级确保 remoteDir 存在（PROPFIND 探测 -> 缺哪级 MKCOL 哪级）。
    void ensureRemoteDir(Callback callback);
    // 测试连接：PROPFIND 远程目录（不存在则逐级建目录后重试一次），
    // 成功即证明地址/账号/密码/写权限基本可用；失败 error 给详细原因
    // （401 提示查账号密码或应用专用密码，403 提示查目录权限等）。
    void testConnection(Callback callback);

    // ---- 纯函数（可单测，不联网）----
    // 拼完整 URL：baseUrl + remoteDir + path，逐段百分号编码，
    // 保留 baseUrl 自身路径。任一段含 ".." 时返回无效 QUrl（防路径穿越）。
    static QUrl joinUrl(const QUrl& baseUrl, const QString& remoteDir,
                        const QString& path);
    // 解析 PROPFIND 的 207 multistatus XML（命名空间无关，按本地名匹配）。
    // 解析失败返回空表并在 error 给原因。
    static QList<WebDavEntry> parsePropfind(const QByteArray& xml,
                                            QString* error = nullptr);
    // 组装详细错误：操作 + 去凭据 URL + 状态码 + 状态含义提示 + 响应摘要。
    // secret 非空时把摘要中出现的该串抹成 ***（防服务端回显密码）。
    static QString summarizeError(const QString& operation, const QUrl& url,
                                  int statusCode, const QByteArray& body,
                                  const QString& secret = QString());

private:
    // remoteDirOverride 非空指针时用它代替 config.remoteDir 拼路径
    // （ensureDirLevel 逐级建目录时传空串，避免改动 m_config 影响并发请求）。
    void send(const QByteArray& method, const QString& path,
              const QByteArray& body, const QList<QPair<QByteArray, QByteArray>>& headers,
              Callback callback, const QString* remoteDirOverride = nullptr);
    void ensureDirLevel(const QStringList& segments, int index, Callback callback);

    WebDavConfig m_config;
    QNetworkAccessManager* m_nam = nullptr;
};
