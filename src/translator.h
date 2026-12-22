#pragma once
#include <QHash>
#include <QList>
#include <QObject>
#include <QPair>
#include <QPointer>
#include <QString>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;

// 文本翻译：local（本地 Hy-MT3，llama-server）| google_free | deepl | baidu | mymemory，
// 异步，结果通过信号返回。新请求会中止旧请求；长文本按引擎上限分片顺序翻译后拼接。
class Translator : public QObject
{
    Q_OBJECT
public:
    Translator(const QString& provider,
               const QString& deeplKey,
               const QString& baiduAppId,
               const QString& baiduKey,
               const QString& localModelPath = QString(),
               int localThreads = 0,
               QObject* parent = nullptr);

    // sourceLang 为空或 "auto" 时自动检测；targetLang/fallbackLang 为统一代码 zh en ja ko fr de ru es
    // 当源语言与目标语言相同时会自动改用 fallbackLang；同一文本会命中内存缓存
    void translate(const QString& text, const QString& sourceLang,
                   const QString& targetLang, const QString& fallbackLang);
    // 取消正在进行的请求：丢弃尚未返回的结果并中止网络请求
    void cancel();

    // 应用代理设置：mode = none | socks5 | http（system 由主进程全局处理）
    void setProxy(const QString& mode, const QString& host, int port);

    static QString normalizeLang(const QString& code);   // "zh-CN" -> "zh"
    // 启发式检测：zh/en/ja/ko/fr/de/es/ru；拉丁语系拿不准时返回空（走引擎 auto，
    // 不把法/德/西强行判成英语）
    static QString detectLang(const QString& text);
    static QString displayName(const QString& provider); // 引擎中文名
    static QString langDisplayName(const QString& code); // 语言中文名
    static QList<QPair<QString, QString>> languages();   // {显示名, 代码}

signals:
    void translated(const QString& sourceLang, const QString& text);
    void failed(const QString& error);

private:
    struct CacheEntry {
        QString src;
        QString text;
    };
    // 单片翻译完成回调：(成功, 源语言, 译文或错误信息)
    using DoneFn = std::function<void(bool ok, const QString& src, const QString& payload)>;

    void runChunks(quint64 seq, const QList<QPair<QString, QString>>& chunks,
                   const QString& sl, const QString& tl, const QString& cacheKey);
    void startChunk(const QString& text, const QString& sl, const QString& tl,
                    quint64 seq, DoneFn done);
    void startLocal(const QString& text, const QString& sl, const QString& tl,
                    quint64 seq, DoneFn done);
    void startGoogle(const QString& text, const QString& sl, const QString& tl,
                     quint64 seq, DoneFn done);
    void startDeepl(const QString& text, const QString& sl, const QString& tl,
                    quint64 seq, DoneFn done);
    void startBaidu(const QString& text, const QString& sl, const QString& tl,
                    quint64 seq, DoneFn done);
    void startMyMemory(const QString& text, const QString& sl, const QString& tl,
                       quint64 seq, DoneFn done);
    void remember(const QString& key, const QString& src, const QString& text);
    void trackReply(QNetworkReply* reply);
    void abortInflight();
    bool stale(quint64 seq) const { return seq != m_seq; }

    QString m_provider;
    QString m_deeplKey;
    QString m_baiduAppId;
    QString m_baiduKey;
    QString m_localModelPath;
    int m_localThreads = 0;
    QNetworkAccessManager* m_nam = nullptr;
    QNetworkAccessManager* m_localNam = nullptr; // 本机 llama-server 专用（不走代理）
    quint64 m_seq = 0;                     // 请求序号：只接受最新一次请求的结果
    QList<QPointer<QNetworkReply>> m_inflight; // 在途请求：新请求/取消时中止
    QHash<QString, CacheEntry> m_cache;    // 翻译缓存，避免重复请求/触发免费额度限制
};
