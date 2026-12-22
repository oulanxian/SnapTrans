// 控制台自测：渲染文字图片 → 系统 OCR → 在线翻译，验证整条链路
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QTimer>

#include <cstdio>

#include "src/appsettings.h"
#include "src/ocr.h"
#include "src/translator.h"

int main(int argc, char* argv[])
{
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("SnapTrans"));
    QGuiApplication::setOrganizationName(QStringLiteral("SnapTrans"));

    // 可选参数：auto = 测试自动检测源语言；dark = 深底白字测试 OCR 自动反色
    const QString mode = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();

    // selftest file <图片路径> [tiny|small|medium]：用生产 OCR 流程识别任意图片并打印耗时/结果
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
        return fr.ok ? 0 : 2;
    }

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
    if (!r.ok)
        return 2;

    AppSettings s;
    s.load();
    Translator tr(s.translator, s.deeplKey, s.baiduAppId, s.baiduKey,
                  s.localModelPath, s.localThreads);
    QObject::connect(&tr, &Translator::translated,
                     [&](const QString& src, const QString& text) {
                         std::printf("TRANSLATE src=%s: %s\n",
                                     src.toStdString().c_str(), text.toStdString().c_str());
                         app.quit();
                     });
    QObject::connect(&tr, &Translator::failed, [&](const QString& err) {
        std::printf("TRANSLATE FAILED: %s\n", err.toStdString().c_str());
        app.quit();
    });
    QTimer::singleShot(20000, &app, &QCoreApplication::quit);
    if (mode == QLatin1String("auto")) {
        const QString sample = QStringLiteral("Hello! This is an automatic language detection test.");
        std::printf("DETECT: %s\n", Translator::detectLang(sample).toStdString().c_str());
        tr.translate(sample, QString(), QStringLiteral("zh"), QStringLiteral("en"));
    } else if (mode == QLatin1String("mixed")) {
        // 回归：中英混排且目标语言为英语时，不应误判为“源语言与目标语言相同”
        const QString sample = QStringLiteral("翻译 Ctrl+Enter");
        std::printf("DETECT: %s\n", Translator::detectLang(sample).toStdString().c_str());
        tr.translate(sample, QString(), QStringLiteral("en"), QStringLiteral("en"));
    } else {
        tr.translate(r.joined(), QStringLiteral("en"), QStringLiteral("zh"), QStringLiteral("en"));
    }
    app.exec();
    return 0;
}
