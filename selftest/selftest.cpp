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
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>
#include <QTimer>

#include <cstdio>

#include "src/appsettings.h"
#include "src/ocr.h"
#include "src/translator.h"

namespace {
int g_failures = 0;

void check(bool condition, const char* what)
{
    std::printf("[%s] %s\n", condition ? "PASS" : "FAIL", what);
    if (!condition)
        ++g_failures;
}

// 配置层断言：模板段名、枚举归一化、删键恢复默认、sync 保注释、非法 autoStart 保留
void testSettings(const QString& configPath)
{
    AppSettings s;
    s.load();
    check(QFile::exists(configPath), "default config template created");
    check(s.ocrModel == QStringLiteral("small"), "default ocrModel=small");
    check(s.autoStart == QStringLiteral("off"), "default autoStart=off");

    // 手改：新段名 [System]/[Network] 应生效，枚举大小写归一化
    {
        QFile f(configPath);
        f.open(QIODevice::WriteOnly | QIODevice::Text);
        f.write("[General]\nocrModel=MEDIUM\ntranslator=Google\ntargetLang=zh-CN\n"
                "deeplKey=\"test-key;with#special=chars\"\n"
                "[System]\nlanguage=ZH\ndesktopSprite=false\nautoStart=USER\n"
                "[Network]\nproxyMode=SOCKS\nproxyPort=99999\n");
        f.close();
    }
    s.load();
    check(s.ocrModel == QStringLiteral("medium"), "ocrModel normalized");
    check(s.translator == QStringLiteral("google_free"), "translator alias normalized");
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
        check(content.contains(QStringLiteral("[System]")), "sync writes [System] section");
        check(!content.contains(QStringLiteral("General\\System")),
              "sync writes no legacy section");
    }
    AppSettings reloaded;
    reloaded.load();
    check(reloaded.deeplKey == QStringLiteral("test-key;with#special=chars"),
          "special-char key round-trips");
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
    if (g_failures > 0)
        return 6;

    QImage img(1000, 200, QImage::Format_ARGB32);
    img.fill(Qt::white);
    {
        QPainter pt(&img);
        QFont f;
        f.setPixelSize(44);
        f.setBold(true);
        pt.setFont(f);
        pt.setPen(Qt::black);
        pt.drawText(img.rect(), Qt::AlignCenter, "Hello world! This is SnapTrans selftest.");
        pt.end();
    }
    if (mode == QLatin1String("dark"))
        img.invertPixels(); // 黑底白字

    const OcrResult r = OcrEngine::recognize(img);
    std::printf("OCR ok=%d lang=%s error=%s\n", r.ok,
                r.lang.toStdString().c_str(), r.error.toStdString().c_str());
    std::printf("OCR text: %s\n", r.joined().toStdString().c_str());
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
    AppSettings defaults; // 隔离配置的默认值，仅取本地模型路径/线程
    Translator tr(engine, QString(), QString(), QString(),
                  defaults.localModelPath, defaults.localThreads);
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
