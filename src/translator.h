#pragma once
#include <QByteArray>
#include <QHash>
#include <QList>
#include <QObject>
#include <QPair>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <functional>

class QNetworkAccessManager;
class QNetworkReply;

// 文本翻译：local（本地 Hy-MT3，llama-server）| ai（AI 模型，OpenAI 兼容 /
// Anthropic / Gemini 三协议）| google_free | mymemory，
// 异步，结果通过信号返回。新请求会中止旧请求；长文本按引擎上限分片顺序翻译后拼接。
class Translator : public QObject
{
    Q_OBJECT
public:
    // provider：local | ai | google_free | mymemory
    // aiProtocol：openai | anthropic | gemini（provider=ai 时生效）
    // aiBaseUrl：接口地址，末尾斜杠、带不带 /v1（gemini 为 /v1beta）均容错
    Translator(const QString& provider,
               const QString& aiProtocol,
               const QString& aiBaseUrl,
               const QString& aiApiKey,
               const QString& aiModel,
               const QString& localModelPath = QString(),
               int localThreads = 0,
               QObject* parent = nullptr);

    // sourceLang 为空或 "auto" 时自动检测；targetLang/fallbackLang 为统一代码 zh en ja ko fr de ru es
    // 当源语言与目标语言相同时会自动改用 fallbackLang；同一文本会命中内存缓存
    // glossaryHint：术语清单文本（Glossary::applyBefore 生成），非空时注入
    // AI 系统提示 / 本地模型提示；google/mymemory 无提示通道，靠调用方译后替换。
    void translate(const QString& text, const QString& sourceLang,
                   const QString& targetLang, const QString& fallbackLang,
                   const QString& glossaryHint = QString());
    // 取消正在进行的翻译请求：丢弃尚未返回的结果并中止网络请求
    // （不影响 fetchModels / testConnection，它们独立跟踪）
    void cancel();

    // 应用代理设置：mode = none | socks5 | http（system 由主进程全局处理）
    void setProxy(const QString& mode, const QString& host, int port);

    // ---- AI 模型：静态请求构造 / 响应解析（纯函数，可单测，不联网）----
    // body 非空 = POST 该 body；body 为空 = GET。headers 含 Content-Type（POST 时）
    // 与鉴权头；Gemini 的密钥按其接口规范放在 URL 查询串 key= 中，
    // 调用方不得把完整 URL 写进日志/错误信息。
    struct AiHttpRequest {
        QUrl url;
        QList<QPair<QByteArray, QByteArray>> headers;
        QByteArray body;
    };
    // 构造一次 AI 翻译请求；targetLangCode 为统一代码（zh/en/ja/...）。
    // 协议未知时返回空请求（url 无效）。
    static AiHttpRequest buildAiTranslateRequest(const QString& protocol,
                                                 const QString& baseUrl,
                                                 const QString& apiKey,
                                                 const QString& model,
                                                 const QString& text,
                                                 const QString& targetLangCode,
                                                 const QString& glossaryHint = QString());
    // 构造模型列表请求（GET，body 为空）；协议未知时返回空请求。
    static AiHttpRequest buildAiModelsRequest(const QString& protocol,
                                              const QString& baseUrl,
                                              const QString& apiKey);
    // 解析模型列表响应；失败/无模型时返回空表并在 error 给出中文原因。
    static QStringList parseAiModels(const QString& protocol, const QByteArray& json,
                                     QString* error = nullptr);
    // 解析翻译响应，返回译文；失败/空译文时返回空串并在 error 给出中文原因。
    static QString parseAiTranslation(const QString& protocol, const QByteArray& json,
                                      QString* error = nullptr);

    // ---- AI 模型：实例方法（走 m_nam + 已设置的代理，独立于 translate 的 seq/取消）----
    using ModelsFn = std::function<void(bool ok, const QStringList& models,
                                        const QString& error)>;
    // 拉取可用模型列表（只需协议/地址/密钥，不要求已填模型名）；回调恒异步触发。
    void fetchModels(ModelsFn callback);
    // 测试连接：实际发一次极短翻译请求（"hello" → 中文），同时验证协议/地址/
    // 密钥/模型四项；成功回显模型名与试译结果，失败给 HTTP 状态+响应摘要+检查提示。
    void testConnection(std::function<void(bool ok, const QString& message)> callback);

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
                   const QString& sl, const QString& tl, const QString& cacheKey,
                   const QString& glossaryHint = QString());
    void startChunk(const QString& text, const QString& sl, const QString& tl,
                    quint64 seq, DoneFn done, const QString& glossaryHint = QString());
    void startLocal(const QString& text, const QString& sl, const QString& tl,
                    quint64 seq, DoneFn done, const QString& glossaryHint = QString());
    void startAi(const QString& text, const QString& sl, const QString& tl,
                 quint64 seq, DoneFn done, const QString& glossaryHint = QString());
    void startGoogle(const QString& text, const QString& sl, const QString& tl,
                     quint64 seq, DoneFn done);
    void startMyMemory(const QString& text, const QString& sl, const QString& tl,
                       quint64 seq, DoneFn done);
    // AI 配置校验：requireModel=false 时不要求模型名（fetchModels 用）。
    // 配置可用返回空串，否则返回带填写指引的详细中文错误（不含密钥）。
    QString aiConfigError(bool requireModel) const;
    void remember(const QString& key, const QString& src, const QString& text);
    void trackReply(QNetworkReply* reply);
    void abortInflight();
    bool stale(quint64 seq) const { return seq != m_seq; }

    QString m_provider;
    QString m_aiProtocol;
    QString m_aiBaseUrl;
    QString m_aiApiKey;
    QString m_aiModel;
    QString m_localModelPath;
    int m_localThreads = 0;
    QNetworkAccessManager* m_nam = nullptr;
    QNetworkAccessManager* m_localNam = nullptr; // 本机 llama-server 专用（不走代理）
    quint64 m_seq = 0;                     // 请求序号：只接受最新一次翻译请求的结果
    QList<QPointer<QNetworkReply>> m_inflight;    // 翻译在途请求：新请求/取消时中止
    QList<QPointer<QNetworkReply>> m_auxInflight; // fetchModels/testConnection 在途请求（独立，不被翻译取消误杀）
    QHash<QString, CacheEntry> m_cache;    // 翻译缓存，避免重复请求/触发免费额度限制
};

// 便捷别名：与 Translator::AiHttpRequest 同一类型
using AiHttpRequest = Translator::AiHttpRequest;
