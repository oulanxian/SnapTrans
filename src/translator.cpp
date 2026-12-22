#include "translator.h"

#include "localserver.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRandomGenerator>
#include <QTextDocumentFragment>
#include <QTimer>
#include <QUrlQuery>

namespace {
constexpr int kTimeoutMs = 15000;
constexpr int kLocalTimeoutMs = 180000; // 本地大模型生成较慢，给足时间

// Hy-MT3 提示词使用完整语言名（中文提示用中文名）
QString localLangName(const QString& code)
{
    static const QHash<QString, QString> map{
        {QStringLiteral("zh"), QStringLiteral("中文")},
        {QStringLiteral("en"), QStringLiteral("英语")},
        {QStringLiteral("ja"), QStringLiteral("日语")},
        {QStringLiteral("ko"), QStringLiteral("韩语")},
        {QStringLiteral("fr"), QStringLiteral("法语")},
        {QStringLiteral("de"), QStringLiteral("德语")},
        {QStringLiteral("ru"), QStringLiteral("俄语")},
        {QStringLiteral("es"), QStringLiteral("西班牙语")},
    };
    return map.value(code, code);
}

QString localPrompt(const QString& text, const QString& targetCode)
{
    return QStringLiteral("将以下文本翻译为%1，注意只需要输出翻译后的结果，不要额外解释：\n\n%2")
        .arg(localLangName(targetCode), text);
}

QString providerLang(const QString& provider, const QString& code)
{
    if (code.isEmpty())
        return {};
    if (provider == QLatin1String("baidu")) {
        static const QHash<QString, QString> map{
            {QStringLiteral("zh"), QStringLiteral("zh")},
            {QStringLiteral("en"), QStringLiteral("en")},
            {QStringLiteral("ja"), QStringLiteral("jp")},
            {QStringLiteral("ko"), QStringLiteral("kor")},
            {QStringLiteral("fr"), QStringLiteral("fra")},
            {QStringLiteral("de"), QStringLiteral("de")},
            {QStringLiteral("ru"), QStringLiteral("ru")},
            {QStringLiteral("es"), QStringLiteral("spa")},
        };
        return map.value(code, code);
    }
    if (provider == QLatin1String("deepl"))
        return code.toUpper(); // ZH EN JA KO FR DE RU ES
    // google / mymemory
    return code == QLatin1String("zh") ? QStringLiteral("zh-CN") : code;
}

bool looksLikeQuotaMessage(const QString& s)
{
    return s.contains(QLatin1String("MYMEMORY WARNING"), Qt::CaseInsensitive)
        || s.contains(QLatin1String("USED ALL AVAILABLE FREE TRANSLATIONS"), Qt::CaseInsensitive)
        || s.contains(QLatin1String("QUOTA"), Qt::CaseInsensitive);
}
} // namespace

Translator::Translator(const QString& provider,
                       const QString& deeplKey,
                       const QString& baiduAppId,
                       const QString& baiduKey,
                       const QString& localModelPath,
                       int localThreads,
                       QObject* parent)
    : QObject(parent)
    , m_provider(provider)
    , m_deeplKey(deeplKey)
    , m_baiduAppId(baiduAppId)
    , m_baiduKey(baiduKey)
    , m_localModelPath(localModelPath)
    , m_localThreads(localThreads)
{
    m_nam = new QNetworkAccessManager(this);
    m_nam->setTransferTimeout(kTimeoutMs);

    // 本地推理服务在本机回环地址上，必须绕过系统/全局代理
    m_localNam = new QNetworkAccessManager(this);
    m_localNam->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
    m_localNam->setTransferTimeout(kLocalTimeoutMs);
}

QString Translator::normalizeLang(const QString& code)
{
    return code.left(2).toLower();
}

QString Translator::detectLang(const QString& text)
{
    int kana = 0, hangul = 0, han = 0, cyr = 0, latin = 0;
    int latinWords = 0;
    bool inLatinWord = false;
    for (const QChar c : text) {
        const ushort u = c.unicode();
        const bool isLatin = (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z')
                             || (u >= 0x00C0 && u <= 0x024F);
        if (isLatin) {
            ++latin;
            if (!inLatinWord)
                ++latinWords;
        }
        inLatinWord = isLatin;
        if (u >= 0x3040 && u <= 0x30FF)
            ++kana;
        else if ((u >= 0xAC00 && u <= 0xD7AF) || (u >= 0x1100 && u <= 0x11FF)
                 || (u >= 0x3130 && u <= 0x318F))
            ++hangul;
        else if ((u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF))
            ++han;
        else if (u >= 0x0400 && u <= 0x04FF)
            ++cyr;
    }
    if (kana > 0)
        return QStringLiteral("ja");
    if (hangul > 0 && hangul * 2 >= han)
        return QStringLiteral("ko");
    // 一个汉字 ≈ 一个词：中英混排（如“翻译 Ctrl+Enter”）按词数比较，避免被英文单词字母数压倒而误判为英语
    if (han > 0 && han >= latinWords)
        return QStringLiteral("zh");
    if (cyr > 0 && cyr >= latin)
        return QStringLiteral("ru");
    if (latin > 0)
        return QStringLiteral("en");
    if (han > 0)
        return QStringLiteral("zh");
    return {};
}

QString Translator::displayName(const QString& provider)
{
    if (provider == QLatin1String("local"))
        return QStringLiteral("本地混元 Hy-MT3");
    if (provider == QLatin1String("google_free"))
        return QStringLiteral("Google 翻译");
    if (provider == QLatin1String("deepl"))
        return QStringLiteral("DeepL");
    if (provider == QLatin1String("baidu"))
        return QStringLiteral("百度翻译");
    if (provider == QLatin1String("mymemory"))
        return QStringLiteral("MyMemory");
    return provider;
}

QString Translator::langDisplayName(const QString& code)
{
    const QString c = normalizeLang(code);
    if (c == QLatin1String("zh")) return QStringLiteral("中文");
    if (c == QLatin1String("en")) return QStringLiteral("英语");
    if (c == QLatin1String("ja")) return QStringLiteral("日语");
    if (c == QLatin1String("ko")) return QStringLiteral("韩语");
    if (c == QLatin1String("fr")) return QStringLiteral("法语");
    if (c == QLatin1String("de")) return QStringLiteral("德语");
    if (c == QLatin1String("ru")) return QStringLiteral("俄语");
    if (c == QLatin1String("es")) return QStringLiteral("西班牙语");
    return c.isEmpty() ? QStringLiteral("未知") : code;
}

QList<QPair<QString, QString>> Translator::languages()
{
    return {
        {QStringLiteral("中文（简体）"), QStringLiteral("zh")},
        {QStringLiteral("English"), QStringLiteral("en")},
        {QStringLiteral("日本語"), QStringLiteral("ja")},
        {QStringLiteral("한국어"), QStringLiteral("ko")},
        {QStringLiteral("Français"), QStringLiteral("fr")},
        {QStringLiteral("Deutsch"), QStringLiteral("de")},
        {QStringLiteral("Русский"), QStringLiteral("ru")},
        {QStringLiteral("Español"), QStringLiteral("es")},
    };
}

void Translator::setProxy(const QString& mode, const QString& host, int port)
{
    if (mode == QLatin1String("socks5"))
        m_nam->setProxy(QNetworkProxy(QNetworkProxy::Socks5Proxy, host, quint16(port)));
    else if (mode == QLatin1String("http"))
        m_nam->setProxy(QNetworkProxy(QNetworkProxy::HttpProxy, host, quint16(port)));
    else
        m_nam->setProxy(QNetworkProxy());
}

void Translator::remember(const QString& key, const QString& src, const QString& text)
{
    if (m_cache.size() >= 300)
        m_cache.clear();
    m_cache.insert(key, CacheEntry{src, text});
}

void Translator::translate(const QString& textIn, const QString& sourceLang,
                           const QString& targetLang, const QString& fallbackLang)
{
    const quint64 seq = ++m_seq; // 使之前未返回的请求结果失效
    const QString text = textIn.trimmed();
    if (text.isEmpty()) {
        emit failed(QStringLiteral("没有可翻译的文本"));
        return;
    }

    const QString srcRaw = sourceLang.trimmed().toLower();
    const bool autoSrc = srcRaw.isEmpty() || srcRaw == QLatin1String("auto");
    QString src = autoSrc ? detectLang(text) : normalizeLang(srcRaw);
    // MyMemory 必须显式指定源语言；检测不出时退回英语
    if (src.isEmpty() && m_provider == QLatin1String("mymemory"))
        src = QStringLiteral("en");
    QString dst = normalizeLang(targetLang);
    if (dst.isEmpty())
        dst = QStringLiteral("zh");

    // 自动检测结果与目标语言相同：若文本混有汉字且目标不是中文，按中文源语言处理
    if (autoSrc && src == dst && dst != QLatin1String("zh")) {
        for (const QChar c : text) {
            const ushort u = c.unicode();
            if ((u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF)) {
                src = QStringLiteral("zh");
                break;
            }
        }
    }

    const QString fb = normalizeLang(fallbackLang);
    if (!src.isEmpty() && src == dst)
        dst = fb.isEmpty() ? (src == QLatin1String("zh") ? QStringLiteral("en") : QStringLiteral("zh")) : fb;
    if (!src.isEmpty() && src == dst) {
        emit failed(QStringLiteral("源语言与目标语言相同，请切换目标语言（或修改“备用目标语言”）"));
        return;
    }

    const QString cacheKey = m_provider + QChar(0x1f) + src + QChar(0x1f) + dst
                             + QChar(0x1f) + text;
    const auto it = m_cache.constFind(cacheKey);
    if (it != m_cache.constEnd()) {
        const CacheEntry e = it.value();
        QTimer::singleShot(0, this, [this, seq, e] {
            if (!stale(seq))
                emit translated(e.src, e.text);
        });
        return;
    }

    if (m_provider == QLatin1String("local")) {
        startLocal(text, src, dst, seq);
    } else if (m_provider == QLatin1String("deepl")) {
        if (m_deeplKey.trimmed().isEmpty()) {
            emit failed(QStringLiteral("未配置 DeepL 密钥（设置 → 翻译 → DeepL 密钥）"));
            return;
        }
        startDeepl(text, src, dst, seq);
    } else if (m_provider == QLatin1String("baidu")) {
        if (m_baiduAppId.trimmed().isEmpty() || m_baiduKey.trimmed().isEmpty()) {
            emit failed(QStringLiteral("未配置百度翻译 APP ID / 密钥（设置 → 翻译）"));
            return;
        }
        startBaidu(text, src, dst, seq);
    } else if (m_provider == QLatin1String("google_free")) {
        startGoogle(text, src, dst, seq);
    } else {
        // 默认：MyMemory（免密钥、国内可达）；需要显式源语言
        startMyMemory(text, src, dst, seq);
    }
}

void Translator::cancel()
{
    ++m_seq; // 让所有未返回的请求结果失效
    for (QNetworkAccessManager* nam : {m_nam, m_localNam}) {
        if (!nam)
            continue;
        const QList<QNetworkReply*> replies = nam->findChildren<QNetworkReply*>();
        for (QNetworkReply* r : replies) {
            if (r && r->isRunning())
                r->abort();
        }
    }
}

void Translator::startLocal(const QString& text, const QString& sl, const QString& tl, quint64 seq)
{
    const QString cacheKey = m_provider + QChar(0x1f) + sl + QChar(0x1f) + tl
                             + QChar(0x1f) + text;
    const QString modelPath = m_localModelPath;
    const int threads = m_localThreads;

    QPointer<Translator> self(this);
    LocalServer::instance()->acquire(modelPath, threads,
                                     [self, text, sl, tl, seq, cacheKey](int port, const QString& err) {
        if (!self || self->stale(seq))
            return;
        if (!err.isEmpty()) {
            emit self->failed(err);
            return;
        }
        QJsonObject body{
            {QStringLiteral("model"), QStringLiteral("local")},
            {QStringLiteral("messages"),
             QJsonArray{QJsonObject{
                 {QStringLiteral("role"), QStringLiteral("user")},
                 {QStringLiteral("content"), localPrompt(text, tl)},
             }}},
            {QStringLiteral("temperature"), 0.7},
            {QStringLiteral("top_p"), 0.6},
            {QStringLiteral("top_k"), 20},
            {QStringLiteral("repeat_penalty"), 1.05},
            {QStringLiteral("max_tokens"), 4096},
            {QStringLiteral("stream"), false},
        };
        QNetworkRequest req(QUrl(QStringLiteral("http://127.0.0.1:%1/v1/chat/completions").arg(port)));
        req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        QNetworkReply* reply =
            self->m_localNam->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
        QObject::connect(reply, &QNetworkReply::finished, self.data(), [self, reply, seq, cacheKey, sl] {
            reply->deleteLater();
            if (!self || self->stale(seq))
                return;
            const QByteArray raw = reply->readAll();
            if (reply->error() != QNetworkReply::NoError) {
                QString detail = reply->errorString();
                const QString apiMsg = QJsonDocument::fromJson(raw).object()
                                           .value(QStringLiteral("error")).toObject()
                                           .value(QStringLiteral("message")).toString();
                if (!apiMsg.isEmpty())
                    detail = apiMsg;
                emit self->failed(QStringLiteral("本地翻译失败：%1").arg(detail));
                return;
            }
            const auto obj = QJsonDocument::fromJson(raw).object();
            const auto choices = obj.value(QStringLiteral("choices")).toArray();
            if (choices.isEmpty()) {
                emit self->failed(QStringLiteral("本地翻译返回异常（无 choices）"));
                return;
            }
            const QString out = choices.at(0).toObject()
                                    .value(QStringLiteral("message")).toObject()
                                    .value(QStringLiteral("content")).toString().trimmed();
            if (out.isEmpty()) {
                emit self->failed(QStringLiteral("本地翻译结果为空"));
                return;
            }
            self->remember(cacheKey, sl, out);
            emit self->translated(sl, out);
        });
    });
}

void Translator::startGoogle(const QString& text, const QString& sl, const QString& tl, quint64 seq)
{
    QUrl url(QStringLiteral("https://translate.googleapis.com/translate_a/single"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("client"), QStringLiteral("gtx"));
    q.addQueryItem(QStringLiteral("sl"), sl.isEmpty() ? QStringLiteral("auto")
                                                      : providerLang(QStringLiteral("google_free"), sl));
    q.addQueryItem(QStringLiteral("tl"), providerLang(QStringLiteral("google_free"), tl));
    q.addQueryItem(QStringLiteral("dt"), QStringLiteral("t"));
    q.addQueryItem(QStringLiteral("q"), text);
    url.setQuery(q);
    const QString cacheKey = m_provider + QChar(0x1f) + sl + QChar(0x1f) + tl
                             + QChar(0x1f) + text;

    QNetworkReply* reply = m_nam->get(QNetworkRequest(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply, seq, cacheKey, sl] {
        reply->deleteLater();
        if (stale(seq))
            return;
        if (reply->error() != QNetworkReply::NoError) {
            emit failed(reply->errorString());
            return;
        }
        const auto doc = QJsonDocument::fromJson(reply->readAll());
        const auto arr = doc.array();
        if (arr.isEmpty() || !arr.at(0).isArray()) {
            emit failed(QStringLiteral("Google 免费接口返回异常（可能被限制或网络不通）"));
            return;
        }
        QString out;
        const auto segs = arr.at(0).toArray();
        for (const auto& v : segs) {
            const auto seg = v.toArray();
            if (!seg.isEmpty())
                out += seg.at(0).toString();
        }
        if (out.isEmpty()) {
            emit failed(QStringLiteral("翻译结果为空"));
            return;
        }
        QString srcOut = arr.size() > 2 ? normalizeLang(arr.at(2).toString()) : sl;
        if (srcOut.isEmpty())
            srcOut = sl;
        remember(cacheKey, srcOut, out);
        emit translated(srcOut, out);
    });
}

void Translator::startDeepl(const QString& text, const QString& sl, const QString& tl, quint64 seq)
{
    const QString host = m_deeplKey.endsWith(QLatin1String(":fx"))
        ? QStringLiteral("https://api-free.deepl.com")
        : QStringLiteral("https://api.deepl.com");

    QNetworkRequest req(QUrl(host + QStringLiteral("/v2/translate")));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setRawHeader(QByteArrayLiteral("Authorization"),
                     ("DeepL-Auth-Key " + m_deeplKey).toUtf8());

    QJsonObject body{
        {QStringLiteral("text"), QJsonArray{text}},
        {QStringLiteral("target_lang"), providerLang(QStringLiteral("deepl"), tl)},
    };
    if (!sl.isEmpty())
        body.insert(QStringLiteral("source_lang"), providerLang(QStringLiteral("deepl"), sl));

    const QString cacheKey = m_provider + QChar(0x1f) + sl + QChar(0x1f) + tl
                             + QChar(0x1f) + text;
    QNetworkReply* reply = m_nam->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, seq, cacheKey, sl] {
        reply->deleteLater();
        if (stale(seq))
            return;
        if (reply->error() != QNetworkReply::NoError) {
            emit failed(reply->errorString());
            return;
        }
        const auto obj = QJsonDocument::fromJson(reply->readAll()).object();
        const auto trs = obj.value(QStringLiteral("translations")).toArray();
        if (trs.isEmpty()) {
            emit failed(QStringLiteral("DeepL 返回异常"));
            return;
        }
        const auto t0 = trs.at(0).toObject();
        QString srcOut = normalizeLang(t0.value(QStringLiteral("detected_source_language")).toString());
        if (srcOut.isEmpty())
            srcOut = sl;
        const QString out = t0.value(QStringLiteral("text")).toString();
        remember(cacheKey, srcOut, out);
        emit translated(srcOut, out);
    });
}

void Translator::startMyMemory(const QString& text, const QString& sl, const QString& tl, quint64 seq)
{
    // MyMemory 需要显式源语言（langpair=源|目标）
    const QString fromCode = providerLang(QStringLiteral("mymemory"), sl);
    const QString toCode = providerLang(QStringLiteral("mymemory"), tl);

    QUrl url(QStringLiteral("https://api.mymemory.translated.net/get"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("q"), text);
    q.addQueryItem(QStringLiteral("langpair"), fromCode + QLatin1Char('|') + toCode);
    url.setQuery(q);

    const QString cacheKey = m_provider + QChar(0x1f) + sl + QChar(0x1f) + tl
                             + QChar(0x1f) + text;
    QNetworkReply* reply = m_nam->get(QNetworkRequest(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply, seq, cacheKey, fromCode, sl] {
        reply->deleteLater();
        if (stale(seq))
            return;
        if (reply->error() != QNetworkReply::NoError) {
            emit failed(reply->errorString());
            return;
        }
        const auto obj = QJsonDocument::fromJson(reply->readAll()).object();
        const auto rd = obj.value(QStringLiteral("responseData")).toObject();
        const int status = obj.value(QStringLiteral("responseStatus")).toInt(-1);
        const QString details = obj.value(QStringLiteral("responseDetails")).toString();
        QString out = rd.value(QStringLiteral("translatedText")).toString();
        if (status == 429 || looksLikeQuotaMessage(details) || looksLikeQuotaMessage(out)) {
            emit failed(QStringLiteral("MyMemory 免费额度已用完，请稍后再试；"
                                       "或在设置 → 网络中配置代理后改用 Google / 百度翻译"));
            return;
        }
        if (status != 200) {
            emit failed(QStringLiteral("MyMemory 错误：%1").arg(details));
            return;
        }
        if (out.isEmpty()) {
            emit failed(QStringLiteral("翻译结果为空"));
            return;
        }
        if (out.contains(QLatin1Char('&'))) // 解码 &#39; &quot; 等 HTML 实体
            out = QTextDocumentFragment::fromHtml(out).toPlainText();
        remember(cacheKey, fromCode, out);
        emit translated(fromCode, out);
    });
}

void Translator::startBaidu(const QString& text, const QString& sl, const QString& tl, quint64 seq)
{
    const QString salt = QString::number(QRandomGenerator::global()->generate() & 0x7fffffff);
    const QString raw = m_baiduAppId + text + salt + m_baiduKey;
    const QString sign = QString::fromLatin1(
        QCryptographicHash::hash(raw.toUtf8(), QCryptographicHash::Md5).toHex());

    QUrlQuery q;
    q.addQueryItem(QStringLiteral("q"), text);
    q.addQueryItem(QStringLiteral("from"),
                   sl.isEmpty() ? QStringLiteral("auto")
                                : providerLang(QStringLiteral("baidu"), sl));
    q.addQueryItem(QStringLiteral("to"), providerLang(QStringLiteral("baidu"), tl));
    q.addQueryItem(QStringLiteral("appid"), m_baiduAppId);
    q.addQueryItem(QStringLiteral("salt"), salt);
    q.addQueryItem(QStringLiteral("sign"), sign);

    QNetworkRequest req(QUrl(QStringLiteral("https://fanyi-api.baidu.com/api/trans/vip/translate")));
    req.setHeader(QNetworkRequest::ContentTypeHeader,
                  QStringLiteral("application/x-www-form-urlencoded"));

    const QString cacheKey = m_provider + QChar(0x1f) + sl + QChar(0x1f) + tl
                             + QChar(0x1f) + text;
    QNetworkReply* reply = m_nam->post(req, q.toString(QUrl::FullyEncoded).toUtf8());
    connect(reply, &QNetworkReply::finished, this, [this, reply, seq, cacheKey, sl] {
        reply->deleteLater();
        if (stale(seq))
            return;
        if (reply->error() != QNetworkReply::NoError) {
            emit failed(reply->errorString());
            return;
        }
        const auto obj = QJsonDocument::fromJson(reply->readAll()).object();
        if (obj.contains(QStringLiteral("error_code"))) {
            emit failed(QStringLiteral("百度翻译错误 %1: %2")
                            .arg(obj.value(QStringLiteral("error_code")).toString(),
                                 obj.value(QStringLiteral("error_msg")).toString()));
            return;
        }
        const auto trs = obj.value(QStringLiteral("trans_result")).toArray();
        QString out;
        for (const auto& v : trs) {
            const auto t = v.toObject();
            out += t.value(QStringLiteral("dst")).toString();
            out += QLatin1Char('\n');
        }
        if (out.isEmpty()) {
            emit failed(QStringLiteral("百度翻译返回为空"));
            return;
        }
        QString srcOut = normalizeLang(obj.value(QStringLiteral("from")).toString());
        if (srcOut.isEmpty())
            srcOut = sl;
        out = out.trimmed();
        remember(cacheKey, srcOut, out);
        emit translated(srcOut, out);
    });
}
