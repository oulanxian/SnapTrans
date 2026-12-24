// 控制台自测：配置往返断言 + 渲染文字图片 → OCR →（可选）翻译。
//
// 隔离：使用临时目录的独立 config.ini 与空密钥，绝不读/写用户真实配置与密钥。
// 退出码：0 全部通过；2 OCR 失败；3 图片加载失败；4 翻译超时；
//         5 翻译失败；6 断言失败。
//
// 用法：
//   selftest                配置断言 + OCR 断言（不联网）
//   selftest dark           深底白字 OCR
//   selftest translate      额外跑翻译（引擎由 SNAPTRANS_SELFTEST_ENGINE 指定，
//                           默认 mymemory 免密钥；local 需本地模型就绪）
//   selftest auto|mixed     翻译 + 自动检测源语言（同 translate，样本不同）
//   selftest file <图片> [tiny|small|medium]
#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetrics>
#include <QPainter>
#include <QTemporaryDir>
#include <QHostAddress>
#include <QNetworkProxy>
#include <QSet>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <cstdio>

#include "src/appsettings.h"
#include "src/capturehistory.h"
#include "src/cloudsync.h"
#include "src/glossary.h"
#include "src/longcapture.h"
#include "src/ocr.h"
#include "src/ocrlayout.h"
#include "src/qrdecode.h"
#include "src/translator.h"
#include "src/vocabstore.h"

namespace {
int g_failures = 0;

void check(bool condition, const char* what)
{
    std::printf("[%s] %s\n", condition ? "PASS" : "FAIL", what);
    if (!condition) {
        ++g_failures;
        // GitHub Actions annotation: surfaces the failing check in the
        // run summary even when job logs are not accessible.
        std::printf("::error title=selftest FAIL::%s\n", what);
        std::fflush(stdout);
    }
}

// 配置层断言：模板段名、枚举归一化、删键恢复默认、sync 保注释、非法 autoStart 保留
void testSettings(const QString& configPath)
{
    AppSettings s;
    s.load();
    check(QFile::exists(configPath), "default config template created");
    check(s.ocrModel == QStringLiteral("small"), "default ocrModel=small");
    check(s.autoStart == QStringLiteral("off"), "default autoStart=off");
    check(s.translator == QStringLiteral("local"), "default translator=local");
    check(s.aiProtocol == QStringLiteral("openai"), "default aiProtocol=openai");
    check(s.aiBaseUrl == QStringLiteral("https://api.openai.com"),
          "default aiBaseUrl=openai");
    check(s.legacyEngineMigrated.isEmpty(), "no legacy migration by default");
    {
        QFile f(configPath);
        f.open(QIODevice::ReadOnly | QIODevice::Text);
        const QString tmpl = QString::fromUtf8(f.readAll());
        check(tmpl.contains(QStringLiteral("aiProtocol=openai"))
                  && tmpl.contains(QStringLiteral("aiBaseUrl="))
                  && tmpl.contains(QStringLiteral("aiApiKey="))
                  && tmpl.contains(QStringLiteral("aiModel=")),
              "template has ai keys");
        check(!tmpl.contains(QStringLiteral("deeplKey="))
                  && !tmpl.contains(QStringLiteral("baiduAppId="))
                  && !tmpl.contains(QStringLiteral("baiduKey=")),
              "template has no legacy deepl/baidu keys");
    }

    // 手改：新段名 [System]/[Network] 应生效，枚举大小写归一化
    {
        QFile f(configPath);
        f.open(QIODevice::WriteOnly | QIODevice::Text);
        f.write("[General]\nocrModel=MEDIUM\ntranslator=Google\ntargetLang=zh-CN\n"
                "aiProtocol=Gemini\naiBaseUrl=https://generativelanguage.googleapis.com\n"
                "aiApiKey=\"test-key;with#special=chars\"\naiModel=gemini-test\n"
                "deeplKey=legacy-keep-me\nbaiduAppId=legacy-app\nbaiduKey=legacy-key\n"
                "[System]\nlanguage=ZH\ndesktopSprite=false\nautoStart=USER\n"
                "[Network]\nproxyMode=SOCKS\nproxyPort=99999\n");
        f.close();
    }
    s.load();
    check(s.ocrModel == QStringLiteral("medium"), "ocrModel normalized");
    check(s.translator == QStringLiteral("google_free"), "translator alias normalized");
    check(s.aiProtocol == QStringLiteral("gemini"), "aiProtocol case normalized");
    check(s.aiModel == QStringLiteral("gemini-test"), "aiModel read");
    check(s.targetLang == QStringLiteral("zh"), "targetLang normalized");
    check(s.language == QStringLiteral("zh"), "[System] section read");
    check(!s.desktopSprite, "[System] desktopSprite read");
    check(s.autoStart == QStringLiteral("user"), "autoStart case normalized");
    check(s.proxyMode == QStringLiteral("socks5"), "[Network] proxyMode normalized");
    check(s.proxyPort == 10808, "invalid proxyPort falls back");

    // sync 往返：特殊字符密钥可读回，注释与未知键保留
    {
        QFile f(configPath);
        f.open(QIODevice::Append | QIODevice::Text);
        f.write("\n; keep-this-comment\n[Custom]\nunknownKey=keep-me\n");
        f.close();
    }
    QString error;
    check(s.sync(&error), "sync returns true");
    if (!error.isEmpty())
        std::printf("sync error: %s\n", error.toStdString().c_str());
    {
        QFile f(configPath);
        f.open(QIODevice::ReadOnly | QIODevice::Text);
        const QString content = QString::fromUtf8(f.readAll());
        check(content.contains(QStringLiteral("keep-this-comment")), "sync keeps comments");
        check(content.contains(QStringLiteral("unknownKey=keep-me")), "sync keeps unknown keys");
        check(content.contains(QStringLiteral("deeplKey=legacy-keep-me"))
                  && content.contains(QStringLiteral("baiduAppId=legacy-app"))
                  && content.contains(QStringLiteral("baiduKey=legacy-key")),
              "sync keeps legacy deepl/baidu key lines as unknown keys");
        check(content.contains(QStringLiteral("[System]")), "sync writes [System] section");
        check(!content.contains(QStringLiteral("General\\System")),
              "sync writes no legacy section");
    }
    AppSettings reloaded;
    reloaded.load();
    check(reloaded.aiApiKey == QStringLiteral("test-key;with#special=chars"),
          "special-char ai key round-trips");
    check(reloaded.aiProtocol == QStringLiteral("gemini")
              && reloaded.aiModel == QStringLiteral("gemini-test"),
          "ai config round-trips");
    check(reloaded.autoStart == QStringLiteral("user"), "autoStart round-trips");

    // 删键恢复默认 + 非法 autoStart 原样保留（不被当 off）
    {
        QFile f(configPath);
        f.open(QIODevice::WriteOnly | QIODevice::Text);
        f.write("[System]\nautoStart=banana\n");
        f.close();
    }
    s.load();
    check(s.ocrModel == QStringLiteral("small"), "deleted key restores default");
    check(s.desktopSprite, "deleted bool key restores default");
    check(s.autoStart == QStringLiteral("banana"), "invalid autoStart preserved");

    // 旧引擎迁移：deepl/baidu -> ai + legacyEngineMigrated 记录原名；未知值 -> local
    const auto writeGeneral = [&configPath](const QByteArray& body) {
        QFile f(configPath);
        f.open(QIODevice::WriteOnly | QIODevice::Text);
        f.write("[General]\n" + body);
        f.close();
    };
    writeGeneral("translator=deepl\ndeeplKey=old-key\n");
    s.load();
    check(s.translator == QStringLiteral("ai"), "deepl migrates to ai");
    check(s.legacyEngineMigrated == QStringLiteral("DeepL"),
          "deepl migration records DeepL");
    writeGeneral("translator=BAIDU\nbaiduAppId=x\nbaiduKey=y\n");
    s.load();
    check(s.translator == QStringLiteral("ai"), "baidu migrates to ai");
    check(s.legacyEngineMigrated == QStringLiteral("百度翻译"),
          "baidu migration records 百度翻译");
    // 迁移后 sync 落盘 translator=ai，旧键行保留；再 load 不再报迁移
    check(s.sync(&error), "sync after migration returns true");
    {
        QFile f(configPath);
        f.open(QIODevice::ReadOnly | QIODevice::Text);
        const QString content = QString::fromUtf8(f.readAll());
        check(content.contains(QStringLiteral("translator=ai")),
              "sync persists migrated translator=ai");
        check(content.contains(QStringLiteral("baiduAppId=x"))
                  && content.contains(QStringLiteral("baiduKey=y")),
              "sync keeps legacy baidu lines after migration");
        check(!content.contains(QStringLiteral("legacyEngineMigrated")),
              "legacyEngineMigrated not persisted");
    }
    s.load();
    check(s.translator == QStringLiteral("ai") && s.legacyEngineMigrated.isEmpty(),
          "no repeated migration after sync");
    writeGeneral("translator=AI\naiProtocol=ANTHROPIC\n");
    s.load();
    check(s.translator == QStringLiteral("ai"), "translator=AI normalized to ai");
    check(s.aiProtocol == QStringLiteral("anthropic"), "aiProtocol=ANTHROPIC normalized");
    check(s.legacyEngineMigrated.isEmpty(), "plain ai is not a migration");
    writeGeneral("translator=banana\naiProtocol=banana\n");
    s.load();
    check(s.translator == QStringLiteral("local"), "unknown translator falls back to local");
    check(s.aiProtocol == QStringLiteral("openai"),
          "unknown aiProtocol falls back to openai");
    check(s.legacyEngineMigrated.isEmpty(), "unknown translator is not a migration");
}

// AI 静态接口断言：三协议请求构造/模型列表解析/译文解析（不联网）
QByteArray headerValue(const Translator::AiHttpRequest& req, const QByteArray& name)
{
    for (const auto& h : req.headers) {
        if (h.first.compare(name, Qt::CaseInsensitive) == 0)
            return h.second;
    }
    return QByteArray();
}

void testAiStatic()
{
    // OpenAI 兼容：base 带不带 /v1、末尾斜杠都归一到同一 URL
    for (const QString& base : {QStringLiteral("https://api.openai.com"),
                                QStringLiteral("https://api.openai.com/"),
                                QStringLiteral("https://api.openai.com/v1"),
                                QStringLiteral("https://api.openai.com/v1/")}) {
        const auto req = Translator::buildAiTranslateRequest(
            QStringLiteral("openai"), base, QStringLiteral("sk-test"),
            QStringLiteral("gpt-test"), QStringLiteral("Hello"), QStringLiteral("zh"));
        check(req.url.toString()
                  == QStringLiteral("https://api.openai.com/v1/chat/completions"),
              "openai translate url normalized");
    }
    {
        const auto req = Translator::buildAiTranslateRequest(
            QStringLiteral("openai"), QStringLiteral("https://gw.example.com/v1"),
            QStringLiteral("sk-test"), QStringLiteral("gpt-test"),
            QStringLiteral("Hello\nworld"), QStringLiteral("zh"));
        check(headerValue(req, "Authorization") == QByteArrayLiteral("Bearer sk-test"),
              "openai Authorization header");
        check(headerValue(req, "Content-Type") == QByteArrayLiteral("application/json"),
              "openai Content-Type header");
        const QJsonObject body = QJsonDocument::fromJson(req.body).object();
        check(body.value(QStringLiteral("model")).toString() == QStringLiteral("gpt-test"),
              "openai body model");
        check(qFuzzyCompare(body.value(QStringLiteral("temperature")).toDouble(), 0.2),
              "openai body temperature 0.2");
        const QJsonArray msgs = body.value(QStringLiteral("messages")).toArray();
        check(msgs.size() == 2
                  && msgs.at(0).toObject().value(QStringLiteral("role")).toString()
                         == QStringLiteral("system")
                  && msgs.at(0).toObject().value(QStringLiteral("content")).toString()
                         .contains(QStringLiteral("中文"))
                  && msgs.at(0).toObject().value(QStringLiteral("content")).toString()
                         .contains(QStringLiteral("只输出译文")),
              "openai system prompt targets zh, translation only");
        check(msgs.at(1).toObject().value(QStringLiteral("content")).toString()
                  == QStringLiteral("Hello\nworld"),
              "openai user message is source text");
    }
    // Anthropic
    {
        const auto req = Translator::buildAiTranslateRequest(
            QStringLiteral("anthropic"), QStringLiteral("https://api.anthropic.com/v1/"),
            QStringLiteral("sk-ant"), QStringLiteral("claude-test"),
            QStringLiteral("Hello"), QStringLiteral("ja"));
        check(req.url.toString() == QStringLiteral("https://api.anthropic.com/v1/messages"),
              "anthropic translate url normalized");
        check(headerValue(req, "x-api-key") == QByteArrayLiteral("sk-ant"),
              "anthropic x-api-key header");
        check(headerValue(req, "anthropic-version") == QByteArrayLiteral("2023-06-01"),
              "anthropic version header");
        const QJsonObject body = QJsonDocument::fromJson(req.body).object();
        check(body.value(QStringLiteral("model")).toString()
                  == QStringLiteral("claude-test")
                  && body.value(QStringLiteral("max_tokens")).toInt() == 4096
                  && body.value(QStringLiteral("system")).toString()
                         .contains(QStringLiteral("日语")),
              "anthropic body model/max_tokens/system");
        const QJsonArray msgs = body.value(QStringLiteral("messages")).toArray();
        check(msgs.size() == 1
                  && msgs.at(0).toObject().value(QStringLiteral("content")).toString()
                         == QStringLiteral("Hello"),
              "anthropic user message");
    }
    // Gemini
    for (const QString& base :
         {QStringLiteral("https://generativelanguage.googleapis.com"),
          QStringLiteral("https://generativelanguage.googleapis.com/v1beta"),
          QStringLiteral("https://generativelanguage.googleapis.com/v1beta/")}) {
        const auto req = Translator::buildAiTranslateRequest(
            QStringLiteral("gemini"), base, QStringLiteral("AIza-test"),
            QStringLiteral("gemini-test"), QStringLiteral("你好"), QStringLiteral("en"));
        check(req.url.toString()
                  == QStringLiteral("https://generativelanguage.googleapis.com/v1beta/"
                                    "models/gemini-test:generateContent?key=AIza-test"),
              "gemini translate url normalized");
        check(headerValue(req, "Authorization").isEmpty()
                  && headerValue(req, "x-api-key").isEmpty(),
              "gemini key only in query, no auth headers");
    }
    {
        const auto req = Translator::buildAiTranslateRequest(
            QStringLiteral("gemini"),
            QStringLiteral("https://generativelanguage.googleapis.com"),
            QStringLiteral("AIza-test"), QStringLiteral("gemini-test"),
            QStringLiteral("你好"), QStringLiteral("en"));
        const QJsonObject body = QJsonDocument::fromJson(req.body).object();
        const QString system = body.value(QStringLiteral("systemInstruction"))
                                   .toObject()
                                   .value(QStringLiteral("parts"))
                                   .toArray()
                                   .at(0)
                                   .toObject()
                                   .value(QStringLiteral("text"))
                                   .toString();
        check(system.contains(QStringLiteral("英语"))
                  && system.contains(QStringLiteral("只输出译文")),
              "gemini systemInstruction targets en");
        const QString user = body.value(QStringLiteral("contents"))
                                 .toArray()
                                 .at(0)
                                 .toObject()
                                 .value(QStringLiteral("parts"))
                                 .toArray()
                                 .at(0)
                                 .toObject()
                                 .value(QStringLiteral("text"))
                                 .toString();
        check(user == QStringLiteral("你好"), "gemini contents text");
    }
    // 未知协议 -> 空请求
    check(!Translator::buildAiTranslateRequest(QStringLiteral("banana"),
                                               QStringLiteral("https://x.example.com"),
                                               QStringLiteral("k"), QStringLiteral("m"),
                                               QStringLiteral("hi"), QStringLiteral("zh"))
               .url.isValid(),
          "unknown protocol builds empty request");

    // 模型列表请求
    {
        const auto req = Translator::buildAiModelsRequest(
            QStringLiteral("openai"), QStringLiteral("https://api.openai.com/v1"),
            QStringLiteral("sk-test"));
        check(req.url.toString() == QStringLiteral("https://api.openai.com/v1/models")
                  && req.body.isEmpty()
                  && headerValue(req, "Authorization")
                         == QByteArrayLiteral("Bearer sk-test"),
              "openai models request");
    }
    {
        const auto req = Translator::buildAiModelsRequest(
            QStringLiteral("anthropic"), QStringLiteral("https://api.anthropic.com"),
            QStringLiteral("sk-ant"));
        check(req.url.toString() == QStringLiteral("https://api.anthropic.com/v1/models")
                  && req.body.isEmpty()
                  && headerValue(req, "x-api-key") == QByteArrayLiteral("sk-ant")
                  && headerValue(req, "anthropic-version")
                         == QByteArrayLiteral("2023-06-01"),
              "anthropic models request");
    }
    {
        const auto req = Translator::buildAiModelsRequest(
            QStringLiteral("gemini"),
            QStringLiteral("https://generativelanguage.googleapis.com/v1beta/"),
            QStringLiteral("AIza-test"));
        check(req.url.toString()
                  == QStringLiteral("https://generativelanguage.googleapis.com/v1beta/"
                                    "models?key=AIza-test")
                  && req.body.isEmpty(),
              "gemini models request");
    }

    // parseAiModels 三种样本
    QString err;
    check(Translator::parseAiModels(
              QStringLiteral("openai"),
              QByteArrayLiteral(
                  R"({"object":"list","data":[{"id":"gpt-a"},{"id":"gpt-b"},{"id":"gpt-a"}]})"),
              &err)
              == QStringList({QStringLiteral("gpt-a"), QStringLiteral("gpt-b")}),
          "parseAiModels openai dedupes");
    check(Translator::parseAiModels(
              QStringLiteral("anthropic"),
              QByteArrayLiteral(
                  R"({"data":[{"type":"model","id":"claude-a"},{"type":"model","id":"claude-b"}],"has_more":false})"),
              &err)
              == QStringList({QStringLiteral("claude-a"), QStringLiteral("claude-b")}),
          "parseAiModels anthropic");
    check(Translator::parseAiModels(
              QStringLiteral("gemini"),
              QByteArrayLiteral(
                  R"({"models":[{"name":"models/gemini-a","supportedGenerationMethods":["generateContent","countTokens"]},{"name":"models/embed-1","supportedGenerationMethods":["embedContent"]},{"name":"models/gemini-b"}]})"),
              &err)
              == QStringList({QStringLiteral("gemini-a"), QStringLiteral("gemini-b")}),
          "parseAiModels gemini strips prefix and filters embed-only");
    err.clear();
    check(Translator::parseAiModels(
              QStringLiteral("openai"),
              QByteArrayLiteral(R"({"error":{"message":"bad key","type":"auth"}})"), &err)
                  .isEmpty()
              && err.contains(QStringLiteral("bad key")),
          "parseAiModels surfaces api error");
    err.clear();
    check(Translator::parseAiModels(QStringLiteral("openai"),
                                    QByteArrayLiteral("not json"), &err)
                  .isEmpty()
              && !err.isEmpty(),
          "parseAiModels rejects invalid json");

    // parseAiTranslation 三种样本
    check(Translator::parseAiTranslation(
              QStringLiteral("openai"),
              QByteArrayLiteral(
                  R"({"choices":[{"message":{"role":"assistant","content":"你好"},"finish_reason":"stop"}]})"),
              &err)
              == QStringLiteral("你好"),
          "parseAiTranslation openai");
    check(Translator::parseAiTranslation(
              QStringLiteral("anthropic"),
              QByteArrayLiteral(
                  R"({"content":[{"type":"thinking","thinking":"..."},{"type":"text","text":"こん"},{"type":"text","text":"にちは"}],"stop_reason":"end_turn"})"),
              &err)
              == QStringLiteral("こんにちは"),
          "parseAiTranslation anthropic joins text blocks only");
    check(Translator::parseAiTranslation(
              QStringLiteral("gemini"),
              QByteArrayLiteral(
                  R"({"candidates":[{"content":{"parts":[{"text":"Hel"},{"text":"lo"}],"role":"model"},"finishReason":"STOP"}]})"),
              &err)
              == QStringLiteral("Hello"),
          "parseAiTranslation gemini joins parts");
    err.clear();
    check(Translator::parseAiTranslation(
              QStringLiteral("gemini"),
              QByteArrayLiteral(R"({"error":{"code":400,"message":"API key not valid","status":"INVALID_ARGUMENT"}})"),
              &err)
                  .isEmpty()
              && err.contains(QStringLiteral("API key not valid")),
          "parseAiTranslation surfaces api error");
    err.clear();
    check(Translator::parseAiTranslation(QStringLiteral("openai"),
                                         QByteArrayLiteral(R"({"choices":[]})"), &err)
                  .isEmpty()
              && !err.isEmpty(),
          "parseAiTranslation empty choices is error");

    check(Translator::displayName(QStringLiteral("ai")) == QStringLiteral("AI 模型"),
          "displayName ai");
}

// ---------------------------------------------------------------------------
// 集成批模块断言：长截图拼接 / 历史 / 二维码 / 表格 / 术语 / 动作链配置 /
// 生词 SM-2 与导出 / WebDAV mock 同步合并墓碑。全部本地临时目录，不联网
// （WebDAV 走 127.0.0.1 的 QTcpServer 模拟）。
// ---------------------------------------------------------------------------

QImage makeSolid(int w, int h, const QColor& c)
{
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(c);
    return img;
}

void testLongStitch()
{
    // 合成长页面：每 10px 一条唯一色带 + 左侧行号块，行签名可区分
    QImage page(240, 900, QImage::Format_RGB32);
    {
        QPainter p(&page);
        for (int y = 0; y < 900; y += 10) {
            const int band = y / 10;
            p.fillRect(0, y, 240, 10,
                       QColor((band * 37) % 256, (band * 91) % 256, (band * 53) % 256));
            p.fillRect(0, y, 20 + (band % 7) * 15, 10, Qt::white);
        }
    }
    LongStitcher st;
    check(st.addFrame(page.copy(0, 0, 240, 300)) == LongStitcher::AddResult::FirstFrame,
          "stitch first frame");
    check(st.addFrame(page.copy(0, 0, 240, 300)) == LongStitcher::AddResult::NoChange,
          "stitch identical frame is NoChange");
    check(st.addFrame(page.copy(0, 180, 240, 300)) == LongStitcher::AddResult::Appended,
          "stitch append frame 2");
    check(st.addFrame(page.copy(0, 360, 240, 300)) == LongStitcher::AddResult::Appended,
          "stitch append frame 3");
    check(st.addFrame(page.copy(0, 540, 240, 300)) == LongStitcher::AddResult::Appended,
          "stitch append frame 4");
    const QImage out = st.stitched();
    check(out.width() == 240 && out.height() == 840, "stitched size 240x840");
    bool pixelsOk = out.height() == 840;
    for (int y : {0, 100, 299, 300, 479, 660, 839}) {
        if (out.pixelColor(200, y) != page.pixelColor(200, y))
            pixelsOk = false;
    }
    check(pixelsOk, "stitched pixels match source page rows");
    // 跳变帧（无重叠的另一页）应被拒绝且不污染长图
    QImage other = makeSolid(240, 300, QColor(12, 200, 90));
    const LongStitcher::AddResult r = st.addFrame(other);
    check(r == LongStitcher::AddResult::RejectedNoOverlap
              || r == LongStitcher::AddResult::NoChange,
          "stitch rejects unrelated frame");
    check(st.stitched().height() == 840, "rejected frame does not pollute canvas");
}

void testCaptureHistory(const QString& baseDir)
{
    const QString dir = baseDir + QStringLiteral("/history-test");
    CaptureHistory hist(dir);
    hist.setLimit(3);
    QStringList ids;
    for (int i = 0; i < 5; ++i) {
        const QString id = hist.add(makeSolid(64, 48, QColor(40 + i * 40, 90, 160)),
                                    QStringLiteral("capture"));
        check(!id.isEmpty(), "history add returns id");
        ids << id;
    }
    check(hist.count() == 3, "history limit prunes to 3");
    check(!hist.contains(ids.at(0)) && hist.contains(ids.at(4)),
          "history prunes oldest first");
    check(!hist.loadImage(ids.at(4)).isNull(), "history loadImage round-trips");
    check(!hist.loadThumbnail(ids.at(4)).isNull(), "history thumbnail exists");

    // 删除写墓碑，索引文件里可查
    check(hist.remove(ids.at(4)), "history remove existing");
    check(hist.count() == 2, "history count after remove");
    QFile idx(dir + QStringLiteral("/index.json"));
    check(idx.open(QIODevice::ReadOnly), "history index readable");
    const QJsonObject root = QJsonDocument::fromJson(idx.readAll()).object();
    bool tombFound = false;
    for (const QJsonValue& v : root.value(QStringLiteral("tombstones")).toArray())
        if (v.toObject().value(QStringLiteral("id")).toString() == ids.at(4))
            tombFound = true;
    check(tombFound, "history remove writes tombstone");
    idx.close(); // Windows 上句柄未关闭会阻塞后续 QSaveFile 对 index.json 的替换

    // 重建实例：条目与墓碑都保留；clear 后墓碑仍在（防同步复活）
    CaptureHistory hist2(dir);
    check(hist2.count() == 2, "history reload keeps entries");
    hist2.clear();
    check(hist2.count() == 0, "history clear empties");
    CaptureHistory hist3(dir);
    const QString id = hist3.add(makeSolid(32, 32, Qt::red), QStringLiteral("pin"));
    check(!id.isEmpty() && hist3.count() == 1, "history add after clear");
    QFile idx2(dir + QStringLiteral("/index.json"));
    idx2.open(QIODevice::ReadOnly);
    const QJsonObject root2 = QJsonDocument::fromJson(idx2.readAll()).object();
    check(root2.value(QStringLiteral("tombstones")).toArray().size() >= 3,
          "history tombstones survive reload+add");
}

void testQrDecode()
{
    // 样本矩阵由 segno 生成（内容 https://example.com/snaptrans，29x29），
    // 在此按模块渲染成图再解码，验证 quirc 链路真实可用。
    static const char* kMatrix[] = {
        "11111110110000100011001111111",
        "10000010110101001101101000001",
        "10111010111011011000101011101",
        "10111010100001010011001011101",
        "10111010100010001111001011101",
        "10000010001100110011001000001",
        "11111110101010101010101111111",
        "00000000110001111101000000000",
        "01101011001101001101101011111",
        "11100101001111010010111000101",
        "11011110100010010000100001011",
        "01110001110111110110011010010",
        "00101010001011101100001100000",
        "00110001000101010110111100011",
        "11010110010000001110001100111",
        "00010000010101101111100100001",
        "10100110110111010010011001001",
        "01010100110000010100101000111",
        "10001010101011000010110101111",
        "01110101110001010101101101000",
        "10001110101100001100111110010",
        "00000000111010100101100010011",
        "11111110111111100011101010111",
        "10000010010111111100100010011",
        "10111010100001101010111111010",
        "10111010000011011000110010100",
        "10111010110101011001000111001",
        "10000010111111101100110100010",
        "11111110011010011101101011011",
    };
    const int n = 29, cell = 10, quiet = 4;
    QImage img((n + quiet * 2) * cell, (n + quiet * 2) * cell, QImage::Format_RGB32);
    img.fill(Qt::white);
    {
        QPainter p(&img);
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::black);
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x)
                if (kMatrix[y][x] == '1')
                    p.fillRect((x + quiet) * cell, (y + quiet) * cell, cell, cell,
                               Qt::black);
    }
    const QStringList texts = QrDecode::decode(img);
    check(texts.contains(QStringLiteral("https://example.com/snaptrans")),
          "qr decode sample url");
    const auto detailed = QrDecode::decodeDetailed(img);
    check(!detailed.isEmpty() && detailed.first().version >= 1
              && detailed.first().corners.size() == 4,
          "qr decodeDetailed has version+corners");
    check(QrDecode::decode(makeSolid(200, 200, Qt::white)).isEmpty(),
          "qr decode blank image is empty");
}

void testOcrLayout()
{
    QList<OcrLine> lines;
    const char* cells[3][3] = {{"Name", "Age", "City"},
                               {"Alice", "30", "Paris"},
                               {"Bob", "25", "Rome"}};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            lines.append({QString::fromLatin1(cells[r][c]),
                          QRect(10 + c * 120, 10 + r * 40, 80, 24)});
    check(OcrLayout::looksLikeTable(lines), "layout looksLikeTable 3x3");
    const OcrLayout::Table table = OcrLayout::detectTable(lines);
    check(table.columnCount == 3 && table.rows.size() == 3
              && table.rows.at(1).at(0) == QStringLiteral("Alice")
              && table.rows.at(2).at(2) == QStringLiteral("Rome"),
          "layout detectTable cells");
    const QString mdTable = OcrLayout::toMarkdownTable(lines);
    check(mdTable.contains(QStringLiteral("| Name | Age | City |"))
              && mdTable.contains(QStringLiteral("---")),
          "layout markdown table header+separator");
    const QString csv = OcrLayout::toCsv(lines);
    check(csv.contains(QStringLiteral("Alice,30,Paris")), "layout csv row");
    const QString md = OcrLayout::toMarkdown(lines);
    check(md.contains(QStringLiteral("Name")) && md.contains(QStringLiteral("Bob")),
          "layout markdown text");

    // 段落：行间大间隙分段
    const QList<OcrLine> paras = {
        {QStringLiteral("First paragraph line"), QRect(10, 10, 300, 24)},
        {QStringLiteral("Second paragraph"), QRect(10, 120, 300, 24)},
    };
    check(OcrLayout::toMarkdown(paras).contains(QStringLiteral("\n\n")),
          "layout paragraph gap inserts blank line");
    check(OcrLayout::toCoordinateText(paras).contains(QStringLiteral("x\ty")),
          "layout coordinate text header");
}

void testGlossary(const QString& baseDir)
{
    Glossary g;
    g.setEntries({
        {QStringLiteral("cat"), QStringLiteral("猫"), QString(), false, true},
        {QStringLiteral("New York"), QStringLiteral("纽约"), QString(), false, true},
        {QStringLiteral("York"), QStringLiteral("约克"), QString(), false, true},
        {QStringLiteral("disabled"), QStringLiteral("禁用"), QString(), false, false},
    });
    const QString hint = g.applyBefore(QStringLiteral("The cat in New York"));
    check(hint.contains(QStringLiteral("cat → 猫"))
              && hint.contains(QStringLiteral("New York → 纽约")),
          "glossary applyBefore lists matched terms");
    check(g.applyBefore(QStringLiteral("nothing here")).isEmpty(),
          "glossary applyBefore empty when no match");
    int replaced = 0;
    const QString fixed = g.applyAfter(
        QStringLiteral("the cat and category in New York, York"), &replaced);
    check(fixed == QStringLiteral("the 猫 and category in 纽约, 约克"),
          "glossary applyAfter word-boundary + longest-first");
    check(replaced == 3, "glossary applyAfter count");

    // hintForText/fixTranslated 开关：关时不读盘、原样返回；开时现读文件
    const QString path = baseDir + QStringLiteral("/glossary-test.json");
    qputenv("SNAPTRANS_GLOSSARY", path.toUtf8());
    QString err;
    check(g.save(QString(), &err), "glossary save to env path");
    check(Glossary::hintForText(QStringLiteral("cat"), false).isEmpty(),
          "glossary hint disabled returns empty");
    check(Glossary::fixTranslated(QStringLiteral("cat"), false)
              == QStringLiteral("cat"),
          "glossary fix disabled is identity");
    int hits = 0;
    check(Glossary::hintForText(QStringLiteral("a cat"), true, &hits)
                  .contains(QStringLiteral("猫"))
              && hits == 1,
          "glossary hint enabled reads file");

    // AI 请求注入：system 提示带术语清单
    const auto req = Translator::buildAiTranslateRequest(
        QStringLiteral("openai"), QStringLiteral("https://api.openai.com"),
        QStringLiteral("sk-test"), QStringLiteral("gpt-test"),
        QStringLiteral("cat"), QStringLiteral("zh"), hint);
    const QJsonArray msgs = QJsonDocument::fromJson(req.body)
                                .object()
                                .value(QStringLiteral("messages"))
                                .toArray();
    check(msgs.at(0).toObject().value(QStringLiteral("content")).toString()
              .contains(QStringLiteral("cat → 猫")),
          "translator AI prompt carries glossary hint");
}

void testCaptureSettings(const QString& configPath)
{
    // 动作链/延时/历史/云同步配置归一化与往返
    {
        QFile f(configPath);
        f.open(QIODevice::WriteOnly | QIODevice::Text);
        f.write("[Capture]\ncaptureDelaySec=7\nsilentCapture=true\n"
                "captureActionCopy=true\ncaptureActionOcr=yes\n"
                "captureActionPin=1\ncaptureActionSave=on\n"
                "historyLimit=9999\nglossaryEnabled=true\n"
                "[CloudSync]\nenabled=true\nserverUrl=https://dav.example.com/dav\n"
                "username=user@example.com\nremoteDir=MyDir\nautoSync=true\n"
                "autoSyncIntervalMin=1\nsyncConfig=true\n");
        f.close();
    }
    AppSettings s;
    s.load();
    check(s.captureDelaySec == 0, "capture delay 7 normalized to 0");
    check(s.silentCapture && s.captureActionCopy && s.captureActionOcr
              && s.captureActionPin && s.captureActionSave,
          "capture action chain booleans parsed");
    check(s.historyLimit == 500, "historyLimit clamped to 500");
    check(s.glossaryEnabled, "glossaryEnabled parsed");
    check(s.cloudSync.enabled
              && s.cloudSync.serverUrl == QStringLiteral("https://dav.example.com/dav")
              && s.cloudSync.remoteDir == QStringLiteral("MyDir")
              && s.cloudSync.autoSync && s.cloudSync.syncConfig,
          "cloud sync settings parsed");
    check(s.cloudSync.autoSyncIntervalMin == 5, "auto sync interval clamped to 5");
    s.cloudSync.lastSyncAt = QDateTime::fromString(
        QStringLiteral("2026-12-22T23:00:00"), Qt::ISODate);
    s.cloudSync.lastSyncStatus = QStringLiteral("同步完成");
    QString err;
    check(s.sync(&err), "capture/cloud settings sync");
    AppSettings re;
    re.load();
    check(re.cloudSync.lastSyncAt == s.cloudSync.lastSyncAt
              && re.cloudSync.lastSyncStatus == QStringLiteral("同步完成")
              && re.captureActionOcr && re.historyLimit == 500,
          "capture/cloud settings round-trip incl lastSync");
    {
        QFile f(configPath);
        f.open(QIODevice::ReadOnly | QIODevice::Text);
        const QString content = QString::fromUtf8(f.readAll());
        check(content.contains(QStringLiteral("[CloudSync]"))
                  && content.contains(QStringLiteral("[Capture]")),
              "sync writes [Capture] and [CloudSync] sections");
    }
}

void testVocab(const QString& baseDir)
{
    const QString path = baseDir + QStringLiteral("/vocab-test.json");
    VocabStore store(path);
    QString err;
    check(store.load(&err), "vocab load empty");
    VocabEntry apple;
    apple.word = QStringLiteral("apple");
    apple.phonetic = QStringLiteral("/ˈæpl/");
    apple.meanings = {QStringLiteral("n. 苹果")};
    apple.example = QStringLiteral("An apple a day.");
    apple.createdAt = QDateTime::fromString(QStringLiteral("2026-12-20T10:00:00"),
                                           Qt::ISODate);
    check(store.add(apple, &err), "vocab add apple");
    check(store.contains(QStringLiteral("APPLE")), "vocab contains case-insensitive");
    check(store.dueCount() == 1, "vocab new word due today");

    const QDate today = QDate::currentDate();
    check(store.grade(QStringLiteral("apple"), VocabGrade::Know, today, &err),
          "vocab grade know 1");
    VocabEntry e = store.find(QStringLiteral("apple"));
    check(e.intervalDays == 1 && e.mastery == 1 && e.dueDate == today.addDays(1),
          "SM-2 first know interval=1");
    check(store.grade(QStringLiteral("apple"), VocabGrade::Know,
                      today.addDays(1), &err),
          "vocab grade know 2");
    e = store.find(QStringLiteral("apple"));
    check(e.intervalDays == 6 && e.repetitions == 2, "SM-2 second know interval=6");
    check(store.grade(QStringLiteral("apple"), VocabGrade::Unknown,
                      today.addDays(7), &err),
          "vocab grade unknown");
    e = store.find(QStringLiteral("apple"));
    check(e.intervalDays == 1 && e.repetitions == 0, "SM-2 unknown resets");
    check(store.todayReviewed(today) == 1, "vocab todayReviewed counts");

    const QString csv = store.csvText();
    check(csv.startsWith(QChar(0xFEFF)) && csv.contains(QStringLiteral("apple")),
          "vocab csv export with BOM");
    const QString anki = store.ankiTsvText();
    check(anki.contains(QStringLiteral("apple")) && anki.contains(QLatin1Char('\t'))
              && anki.contains(QStringLiteral("snaptrans")),
          "vocab anki tsv export");

    // 删除写墓碑且重载保留；同 createdAt 重加移除墓碑
    check(store.remove(QStringLiteral("apple"), &err), "vocab remove apple");
    QFile f(path);
    f.open(QIODevice::ReadOnly);
    QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    f.close();
    const QJsonArray tombs = root.value(QStringLiteral("tombstones")).toArray();
    check(tombs.size() == 1
              && tombs.at(0).toObject().value(QStringLiteral("word")).toString()
                     == QStringLiteral("apple"),
          "vocab remove writes tombstone");
    VocabStore store2(path);
    check(store2.load(&err) && store2.count() == 0, "vocab reload after remove");
    check(store2.add(apple, &err), "vocab re-add same createdAt");
    QFile f2(path);
    f2.open(QIODevice::ReadOnly);
    root = QJsonDocument::fromJson(f2.readAll()).object();
    check(root.value(QStringLiteral("tombstones")).toArray().isEmpty(),
          "vocab re-add clears matching tombstone");
}

// 本地 WebDAV 模拟服务器：内存文件表 + 目录集，记录方法计数
struct MockDav {
    QTcpServer server;
    QMap<QString, QByteArray> files; // 路径 -> 内容
    QSet<QString> dirs;
    QMap<QString, int> methodCount;
    QMap<QString, QString> modified; // 路径 -> getlastmodified (RFC1123)

    bool listen() { return server.listen(QHostAddress::LocalHost, 0); }
    quint16 port() const { return server.serverPort(); }

    void handle(QTcpSocket* sock)
    {
        auto* buf = new QByteArray;
        QObject::connect(sock, &QTcpSocket::readyRead, sock, [this, sock, buf] {
            buf->append(sock->readAll());
            const int headEnd = buf->indexOf("\r\n\r\n");
            if (headEnd < 0)
                return;
            const QString head = QString::fromLatin1(buf->left(headEnd));
            int contentLength = 0;
            for (const QString& line : head.split(QStringLiteral("\r\n"))) {
                if (line.startsWith(QStringLiteral("Content-Length:"),
                                    Qt::CaseInsensitive))
                    contentLength = line.section(QLatin1Char(':'), 1).trimmed().toInt();
            }
            if (buf->size() < headEnd + 4 + contentLength)
                return; // body 未到齐
            const QByteArray body = buf->mid(headEnd + 4, contentLength);
            const QStringList first = head.section(QStringLiteral("\r\n"), 0, 0)
                                          .split(QLatin1Char(' '));
            const QString method = first.value(0);
            QString path = QUrl::fromPercentEncoding(first.value(1).toLatin1());
            if (!path.endsWith(QLatin1Char('/')) && method == QLatin1String("PROPFIND"))
                path += QLatin1Char('/');
            methodCount[method]++;

            auto respond = [sock](int code, const QByteArray& payload,
                                  const QByteArray& type = "text/plain") {
                QByteArray resp = "HTTP/1.1 " + QByteArray::number(code)
                                  + " X\r\nContent-Type: " + type
                                  + "\r\nContent-Length: "
                                  + QByteArray::number(payload.size())
                                  + "\r\nConnection: close\r\n\r\n" + payload;
                sock->write(resp);
                sock->disconnectFromHost();
            };

            if (method == QLatin1String("MKCOL")) {
                const QString dir = path.endsWith(QLatin1Char('/')) ? path : path + '/';
                if (dirs.contains(dir)) {
                    respond(405, "exists");
                } else {
                    dirs.insert(dir);
                    respond(201, "");
                }
            } else if (method == QLatin1String("PUT")) {
                files.insert(path, body);
                respond(201, "");
            } else if (method == QLatin1String("GET")) {
                if (files.contains(path))
                    respond(200, files.value(path), "application/octet-stream");
                else
                    respond(404, "not found");
            } else if (method == QLatin1String("PROPFIND")) {
                if (!dirs.contains(path)) {
                    respond(404, "no dir");
                    return;
                }
                QString xml = QStringLiteral(
                    "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                    "<d:multistatus xmlns:d=\"DAV:\">");
                auto entry = [&xml, this](const QString& href, bool collection) {
                    xml += QStringLiteral("<d:response><d:href>%1</d:href>"
                                          "<d:propstat><d:prop>"
                                          "<d:displayname>%2</d:displayname>")
                               .arg(href,
                                    collection
                                        ? href.section(QLatin1Char('/'), -2, -2)
                                        : href.section(QLatin1Char('/'), -1));
                    if (!collection) {
                        xml += QStringLiteral("<d:getcontentlength>%1</d:getcontentlength>"
                                              "<d:getlastmodified>%2</d:getlastmodified>")
                                   .arg(files.value(href).size())
                                   .arg(modified.value(
                                       href,
                                       QStringLiteral("Tue, 22 Dec 2026 12:00:00 GMT")));
                    }
                    xml += collection
                               ? QStringLiteral("<d:resourcetype><d:collection/>"
                                                "</d:resourcetype>")
                               : QStringLiteral("<d:resourcetype/>");
                    xml += QStringLiteral("</d:prop><d:status>HTTP/1.1 200 OK</d:status>"
                                          "</d:propstat></d:response>");
                };
                entry(path, true);
                for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
                    const QString parent = it.key().section(QLatin1Char('/'), 0, -2)
                                           + QLatin1Char('/');
                    if (parent == path)
                        entry(it.key(), false);
                }
                for (const QString& d : dirs) {
                    if (d != path && d.startsWith(path)
                        && d.count(QLatin1Char('/')) == path.count(QLatin1Char('/')) + 1)
                        entry(d, true);
                }
                xml += QStringLiteral("</d:multistatus>");
                respond(207, xml.toUtf8(), "application/xml");
            } else {
                respond(405, "method");
            }
            delete buf;
        });
    }
};

QByteArray vocabJson(std::initializer_list<QPair<QString, QString>> words,
                     const QJsonArray& tombstones = {})
{
    QJsonArray arr;
    for (const auto& [word, created] : words) {
        arr.append(QJsonObject{
            {QStringLiteral("word"), word},
            {QStringLiteral("meanings"), QJsonArray{QStringLiteral("n. 义")}},
            {QStringLiteral("createdAt"), created},
            {QStringLiteral("updatedAt"), created},
            {QStringLiteral("dueDate"), QStringLiteral("2026-12-22")},
            {QStringLiteral("easeFactor"), 2.5},
        });
    }
    QJsonObject root{{QStringLiteral("version"), 1},
                     {QStringLiteral("entries"), arr},
                     {QStringLiteral("reviewDays"), QJsonObject()}};
    if (!tombstones.isEmpty())
        root.insert(QStringLiteral("tombstones"), tombstones);
    return QJsonDocument(root).toJson();
}

void testWebDavSync(const QString& baseDir)
{
    MockDav dav;
    check(dav.listen(), "mock webdav listens");
    QObject::connect(&dav.server, &QTcpServer::newConnection, &dav.server, [&dav] {
        while (QTcpSocket* sock = dav.server.nextPendingConnection())
            dav.handle(sock);
    });
    // 远程预置：vocab 有 banana(本地已删)+cherry；history 有 h2(本地已删)+h3；
    // glossary 远程旧版（修改时间设旧，本地应胜出并备份冲突）
    dav.dirs.insert(QStringLiteral("/dav/"));
    dav.dirs.insert(QStringLiteral("/dav/SnapTrans/"));
    dav.dirs.insert(QStringLiteral("/dav/SnapTrans/history/"));
    dav.files.insert(QStringLiteral("/dav/SnapTrans/vocab.json"),
                     vocabJson({{QStringLiteral("banana"),
                                 QStringLiteral("2026-12-19T10:00:00")},
                                {QStringLiteral("cherry"),
                                 QStringLiteral("2026-12-21T10:00:00")}}));
    dav.files.insert(QStringLiteral("/dav/SnapTrans/glossary.json"),
                     QByteArrayLiteral(
                         "{\"version\":1,\"entries\":[{\"source\":\"old\","
                         "\"target\":\"旧\",\"enabled\":true}]}"));
    dav.modified.insert(QStringLiteral("/dav/SnapTrans/glossary.json"),
                        QStringLiteral("Mon, 01 Dec 2025 00:00:00 GMT"));
    auto histEntry = [](const QString& id, const QString& created) {
        return QJsonObject{{QStringLiteral("id"), id},
                           {QStringLiteral("createdAt"), created},
                           {QStringLiteral("source"), QStringLiteral("capture")},
                           {QStringLiteral("width"), 100},
                           {QStringLiteral("height"), 80},
                           {QStringLiteral("file"), id + QStringLiteral(".png")},
                           {QStringLiteral("thumb"), id + QStringLiteral("_thumb.png")}};
    };
    dav.files.insert(
        QStringLiteral("/dav/SnapTrans/history/index.json"),
        QJsonDocument(QJsonObject{
                          {QStringLiteral("version"), 1},
                          {QStringLiteral("entries"),
                           QJsonArray{histEntry(QStringLiteral("h2"),
                                                QStringLiteral("2026-12-21T10:00:00.000")),
                                      histEntry(QStringLiteral("h3"),
                                                QStringLiteral("2026-12-20T10:00:00.000"))}}})
            .toJson());

    // 本地：vocab apple + banana 墓碑；glossary 新版；history h1 + h2 墓碑
    const QString localDir = baseDir + QStringLiteral("/sync-local");
    QDir().mkpath(localDir + QStringLiteral("/history"));
    auto writeFile = [](const QString& path, const QByteArray& data) {
        QFile f(path);
        f.open(QIODevice::WriteOnly);
        f.write(data);
    };
    writeFile(localDir + QStringLiteral("/vocab.json"),
              vocabJson({{QStringLiteral("apple"),
                          QStringLiteral("2026-12-20T10:00:00")}},
                        QJsonArray{QJsonObject{
                            {QStringLiteral("word"), QStringLiteral("banana")},
                            {QStringLiteral("createdAt"),
                             QStringLiteral("2026-12-19T10:00:00")},
                            {QStringLiteral("deletedAt"),
                             QStringLiteral("2026-12-22T10:00:00")}}}));
    writeFile(localDir + QStringLiteral("/glossary.json"),
              QByteArrayLiteral(
                  "{\"version\":1,\"entries\":[{\"source\":\"new\","
                  "\"target\":\"新\",\"enabled\":true}]}"));
    writeFile(localDir + QStringLiteral("/history/index.json"),
              QJsonDocument(QJsonObject{
                                {QStringLiteral("version"), 1},
                                {QStringLiteral("entries"),
                                 QJsonArray{histEntry(
                                     QStringLiteral("h1"),
                                     QStringLiteral("2026-12-22T09:00:00.000"))}},
                                {QStringLiteral("tombstones"),
                                 QJsonArray{QJsonObject{
                                     {QStringLiteral("id"), QStringLiteral("h2")},
                                     {QStringLiteral("deletedAt"),
                                      QStringLiteral("2026-12-22T10:00:00.000")}}}}})
                  .toJson());

    CloudSyncSettings settings;
    settings.enabled = true;
    settings.serverUrl = QStringLiteral("http://127.0.0.1:%1/dav").arg(dav.port());
    settings.username = QStringLiteral("tester");
    settings.password = QStringLiteral("secret");
    settings.remoteDir = QStringLiteral("SnapTrans");

    SyncEngine engine;
    SyncReport report;
    bool finished = false;
    QObject::connect(&engine, &SyncEngine::finished,
                     [&](const SyncReport& r) { report = r; finished = true; });
    engine.sync(settings, localDir, QString(), QNetworkProxy());
    QElapsedTimer timer;
    timer.start();
    while (!finished && timer.elapsed() < 20000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    check(finished, "webdav sync finished");
    if (!report.ok())
        std::printf("sync error: %s\n", report.error.toStdString().c_str());
    check(report.ok(), "webdav sync report ok");
    check(dav.methodCount.value(QStringLiteral("PROPFIND")) > 0
              && dav.methodCount.value(QStringLiteral("GET")) >= 3
              && dav.methodCount.value(QStringLiteral("PUT")) >= 2,
          "webdav mock saw PROPFIND/GET/PUT");

    auto readJson = [](const QString& path) {
        QFile f(path);
        f.open(QIODevice::ReadOnly);
        return QJsonDocument::fromJson(f.readAll()).object();
    };
    const QJsonObject localVocab = readJson(localDir + QStringLiteral("/vocab.json"));
    QStringList words;
    for (const QJsonValue& v : localVocab.value(QStringLiteral("entries")).toArray())
        words << v.toObject().value(QStringLiteral("word")).toString();
    check(words.contains(QStringLiteral("apple"))
              && words.contains(QStringLiteral("cherry"))
              && !words.contains(QStringLiteral("banana")),
          "sync vocab merged, tombstone prevents banana revival");
    const QJsonObject remoteVocab = QJsonDocument::fromJson(
                                        dav.files.value(
                                            QStringLiteral("/dav/SnapTrans/vocab.json")))
                                        .object();
    QStringList remoteWords;
    for (const QJsonValue& v : remoteVocab.value(QStringLiteral("entries")).toArray())
        remoteWords << v.toObject().value(QStringLiteral("word")).toString();
    check(remoteWords == words, "sync vocab converged both sides");

    const QJsonObject localHist =
        readJson(localDir + QStringLiteral("/history/index.json"));
    QStringList histIds;
    for (const QJsonValue& v : localHist.value(QStringLiteral("entries")).toArray())
        histIds << v.toObject().value(QStringLiteral("id")).toString();
    check(histIds.contains(QStringLiteral("h1"))
              && histIds.contains(QStringLiteral("h3"))
              && !histIds.contains(QStringLiteral("h2")),
          "sync history merged, tombstone prevents h2 revival");

    check(dav.files.value(QStringLiteral("/dav/SnapTrans/glossary.json"))
              .contains("new"),
          "sync glossary local newer wins uploaded");
    bool backupFound = false;
    for (const QString& name : QDir(localDir).entryList(QDir::Files))
        if (name.contains(QStringLiteral(".conflict-")))
            backupFound = true;
    check(backupFound, "sync glossary conflict loser backed up");
}

} // namespace

int main(int argc, char* argv[])
{
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("SnapTransSelftest"));
    QGuiApplication::setOrganizationName(QStringLiteral("SnapTransSelftest"));

    // 隔离配置：临时目录，进程结束自动清理；不碰真实配置/密钥
    QTemporaryDir tempDir;
    if (!tempDir.isValid()) {
        std::printf("cannot create temp dir\n");
        return 6;
    }
    const QString isolatedConfig = tempDir.path() + QStringLiteral("/config.ini");
    AppSettings::setConfigPathOverride(isolatedConfig);

    const QString mode = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();

    if (mode == QLatin1String("file") && argc > 2) {
        if (argc > 3)
            OcrEngine::setModelVariant(QString::fromLocal8Bit(argv[3]));
        QImage fimg(QString::fromLocal8Bit(argv[2]));
        if (fimg.isNull()) {
            std::printf("cannot load image\n");
            return 3;
        }
        QElapsedTimer timer;
        timer.start();
        const OcrResult fr = OcrEngine::recognize(fimg);
        std::printf("OCR model=%s dir=%s ok=%d lang=%s ms=%lld tip=%s\n",
                    OcrEngine::modelVariant().toStdString().c_str(),
                    OcrEngine::modelDir().toStdString().c_str(), fr.ok,
                    fr.lang.toStdString().c_str(), (long long)timer.elapsed(),
                    OcrEngine::accuracyTip().isEmpty() ? "(none)" : "limited");
        std::printf("%s\n", fr.joined().toStdString().c_str());
        check(fr.ok, "file OCR ok");
        check(!fr.joined().trimmed().isEmpty(), "file OCR text non-empty");
        return g_failures == 0 ? 0 : 2;
    }

    testSettings(isolatedConfig);
    testAiStatic();
    testLongStitch();
    testCaptureHistory(tempDir.path());
    testQrDecode();
    testOcrLayout();
    testGlossary(tempDir.path());
    testCaptureSettings(isolatedConfig);
    testVocab(tempDir.path());
    testWebDavSync(tempDir.path());
    if (g_failures > 0)
        return 6;

    // Two short lines on a roomy canvas: a single 39-char line at 44px
    // overflowed/clipped under some Windows font fallbacks (ink coverage
    // was ~1/3 of Linux and the detector found no text), which made the
    // selftest depend on the platform's default font metrics.
    QImage img(1200, 360, QImage::Format_ARGB32);
    img.fill(Qt::white);
    {
        QPainter pt(&img);
        // Auto-fit: shrink until the longest line fits with wide margins.
        // Windows CI font fallback metrics differ wildly (bbox spanned the
        // full canvas width and glyphs were clipped at both edges).
        const QString line1 = QStringLiteral("Hello world!");
        const QString line2 = QStringLiteral("This is SnapTrans selftest.");
        // The offscreen platform on Windows CI exposes no font database
        // (QFontInfo family is empty, glyphs render as tofu and OCR finds
        // nothing). Load a system font file explicitly so the render is
        // real on every platform; real screenshots never need this.
        QString family = QStringLiteral("Arial");
        const QStringList fontPaths = {
            QStringLiteral("C:/Windows/Fonts/arialbd.ttf"),
            QStringLiteral("C:/Windows/Fonts/arial.ttf"),
            QStringLiteral("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"),
            QStringLiteral("/System/Library/Fonts/Supplemental/Arial Bold.ttf"),
        };
        for (const QString& path : fontPaths) {
            const int id = QFontDatabase::addApplicationFont(path);
            if (id >= 0 && !QFontDatabase::applicationFontFamilies(id).isEmpty()) {
                family = QFontDatabase::applicationFontFamilies(id).first();
                break;
            }
        }
        QFont f(family);
        f.setBold(true);
        int px = 64;
        for (; px > 16; px -= 4) {
            f.setPixelSize(px);
            const QFontMetrics fm(f);
            if (fm.horizontalAdvance(line2) <= img.width() - 240)
                break;
        }
        std::printf("::notice title=selftest font::px=%d advance=%d family=%s\n",
                    px, QFontMetrics(f).horizontalAdvance(line2),
                    QFontInfo(f).family().toStdString().c_str());
        std::fflush(stdout);
        pt.setFont(f);
        pt.setPen(Qt::black);
        pt.drawText(QRect(120, 40, img.width() - 240, 120), Qt::AlignCenter, line1);
        pt.drawText(QRect(120, 190, img.width() - 240, 120), Qt::AlignCenter, line2);
        pt.end();
    }
    if (mode == QLatin1String("dark"))
        img.invertPixels(); // 黑底白字
    {
        // Diagnostic: distinguish blank rendering (font issue) from an
        // OCR backend that detects nothing on this platform.
        long long ink = 0;
        int minX = img.width(), minY = img.height(), maxX = -1, maxY = -1;
        for (int y = 0; y < img.height(); ++y) {
            const QRgb* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < img.width(); ++x)
                if (qGray(row[x]) < 128) {
                    ++ink;
                    minX = qMin(minX, x); maxX = qMax(maxX, x);
                    minY = qMin(minY, y); maxY = qMax(maxY, y);
                }
        }
        std::printf("::notice title=selftest render::ink=%lld bbox=%d,%d-%d,%d font=%s\n",
                    ink, minX, minY, maxX, maxY,
                    QFont().family().toStdString().c_str());
        std::fflush(stdout);
    }

    const OcrResult r = OcrEngine::recognize(img);
    std::printf("OCR ok=%d lang=%s error=%s\n", r.ok,
                r.lang.toStdString().c_str(), r.error.toStdString().c_str());
    std::printf("OCR text: %s\n", r.joined().toStdString().c_str());
    std::printf("::notice title=selftest OCR::ok=%d lang=%s error=%s text=%s\n", r.ok,
                r.lang.toStdString().c_str(), r.error.toStdString().c_str(),
                r.joined().replace(QLatin1Char('\n'), QLatin1Char(' '))
                    .toStdString().c_str());
    std::fflush(stdout);
    check(r.ok, "OCR ok");
    check(r.joined().contains(QStringLiteral("Hello"), Qt::CaseInsensitive)
              || r.joined().contains(QStringLiteral("SnapTrans"), Qt::CaseInsensitive),
          "OCR text contains expected words");
    if (!r.ok)
        return 2;
    if (g_failures > 0)
        return 6;

    const bool wantTranslate = mode == QLatin1String("translate")
        || mode == QLatin1String("auto") || mode == QLatin1String("mixed");
    if (!wantTranslate) {
        std::printf("ALL PASS (translation skipped; run 'selftest translate' to include it)\n");
        return 0;
    }

    // 翻译：空密钥、引擎由环境变量指定（默认免密钥 mymemory）
    QString engine = qEnvironmentVariable("SNAPTRANS_SELFTEST_ENGINE").trimmed().toLower();
    if (engine.isEmpty())
        engine = QStringLiteral("mymemory");
    AppSettings defaults; // 隔离配置的默认值，仅取本地模型路径/线程（AI 密钥保持空）
    Translator tr(engine, defaults.aiProtocol, defaults.aiBaseUrl, QString(),
                  defaults.aiModel, defaults.localModelPath, defaults.localThreads);
    int exitCode = 4; // 超时
    QObject::connect(&tr, &Translator::translated,
                     [&](const QString& src, const QString& text) {
                         std::printf("TRANSLATE src=%s: %s\n",
                                     src.toStdString().c_str(), text.toStdString().c_str());
                         check(!text.trimmed().isEmpty(), "translation non-empty");
                         exitCode = g_failures == 0 ? 0 : 6;
                         app.exit(exitCode);
                     });
    QObject::connect(&tr, &Translator::failed, [&](const QString& err) {
        std::printf("TRANSLATE FAILED: %s\n", err.toStdString().c_str());
        exitCode = 5;
        app.exit(exitCode);
    });
    QTimer::singleShot(30000, &app, [&] {
        std::printf("TRANSLATE TIMEOUT\n");
        app.exit(4);
    });
    if (mode == QLatin1String("auto")) {
        const QString sample = QStringLiteral("Hello! This is an automatic language detection test.");
        const QString detected = Translator::detectLang(sample);
        std::printf("DETECT: %s\n", detected.toStdString().c_str());
        check(detected == QStringLiteral("en"), "detectLang(en sample) == en");
        tr.translate(sample, QString(), QStringLiteral("zh"), QStringLiteral("en"));
    } else if (mode == QLatin1String("mixed")) {
        const QString sample = QStringLiteral("翻译 Ctrl+Enter");
        std::printf("DETECT: %s\n", Translator::detectLang(sample).toStdString().c_str());
        tr.translate(sample, QString(), QStringLiteral("en"), QStringLiteral("en"));
    } else {
        tr.translate(r.joined(), QStringLiteral("en"), QStringLiteral("zh"),
                     QStringLiteral("en"));
    }
    app.exec();
    return exitCode;
}
