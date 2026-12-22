// OCR 实验台：列出系统 OCR 语言，并对同一张图尝试多种预处理/引擎，对比识别结果
// 用法：
//   ocrlab langs
//   ocrlab file <图片路径>
//   ocrlab sample            （内置混合中文/英文/代码的样例图）
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QElapsedTimer>
#include <QFont>
#include <QFile>
#include <cstdio>
#include <cstring>
#include <vector>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>

namespace wgi = winrt::Windows::Graphics::Imaging;
namespace wmo = winrt::Windows::Media::Ocr;
namespace wsr = winrt::Windows::Storage::Streams;

static QStringList runEngine(const wmo::OcrEngine& engine, const QImage& image)
{
    QImage img = image.convertToFormat(QImage::Format_RGBA8888);
    wsr::Buffer buf((uint32_t)img.sizeInBytes());
    memcpy(buf.data(), img.constBits(), (size_t)img.sizeInBytes());
    buf.Length((uint32_t)img.sizeInBytes());
    auto sb = wgi::SoftwareBitmap::CreateCopyFromBuffer(
        buf, wgi::BitmapPixelFormat::Rgba8, (int32_t)img.width(), (int32_t)img.height());
    auto wres = engine.RecognizeAsync(sb).get();
    QStringList out;
    for (const auto& line : wres.Lines())
        out << QString::fromStdString(winrt::to_string(line.Text()));
    return out;
}

static QImage flatten(const QImage& image)
{
    if (!image.hasAlphaChannel())
        return image.convertToFormat(QImage::Format_RGB32);
    QImage flat(image.size(), QImage::Format_RGB32);
    flat.fill(Qt::white);
    QPainter p(&flat);
    p.drawImage(0, 0, image);
    return flat;
}

static bool isDark(const QImage& img)
{
    qint64 sum = 0, n = 0;
    for (int y = 0; y < img.height(); y += qMax(1, img.height() / 64)) {
        for (int x = 0; x < img.width(); x += qMax(1, img.width() / 64)) {
            const QColor c = img.pixelColor(x, y);
            sum += qGray(c.rgb());
            ++n;
        }
    }
    return n > 0 && sum / n < 110;
}

static QImage invert(QImage img)
{
    img.invertPixels(QImage::InvertRgb);
    return img;
}

static QImage grayscaleContrast(const QImage& img)
{
    QImage g = img.convertToFormat(QImage::Format_Grayscale8);
    int hist[256] = {0};
    const int n = g.width() * g.height();
    for (int y = 0; y < g.height(); ++y) {
        const uchar* line = g.constScanLine(y);
        for (int x = 0; x < g.width(); ++x)
            hist[line[x]]++;
    }
    int lo = 0, hi = 255, acc = 0;
    for (int i = 0; i < 256; ++i) { acc += hist[i]; if (acc > n * 0.005) { lo = i; break; } }
    acc = 0;
    for (int i = 255; i >= 0; --i) { acc += hist[i]; if (acc > n * 0.005) { hi = i; break; } }
    if (hi <= lo) return img;
    for (int y = 0; y < g.height(); ++y) {
        uchar* line = g.scanLine(y);
        for (int x = 0; x < g.width(); ++x) {
            int v = (int(line[x]) - lo) * 255 / (hi - lo);
            line[x] = uchar(qBound(0, v, 255));
        }
    }
    return g;
}

static QImage pad(const QImage& img, int p)
{
    QImage out(img.width() + 2 * p, img.height() + 2 * p, QImage::Format_RGB32);
    out.fill(Qt::white);
    QPainter pt(&out);
    pt.drawImage(p, p, img);
    return out;
}

static QImage otsuBinary(const QImage& img)
{
    QImage g = img.convertToFormat(QImage::Format_Grayscale8);
    int hist[256] = {0};
    const int n = g.width() * g.height();
    for (int y = 0; y < g.height(); ++y) {
        const uchar* line = g.constScanLine(y);
        for (int x = 0; x < g.width(); ++x) hist[line[x]]++;
    }
    double sumAll = 0;
    for (int i = 0; i < 256; ++i) sumAll += double(i) * hist[i];
    double sumB = 0, bestVar = -1; int wB = 0, bestT = 127;
    for (int t = 0; t < 256; ++t) {
        wB += hist[t];
        if (!wB) continue;
        const int wF = n - wB;
        if (!wF) break;
        sumB += double(t) * hist[t];
        const double mB = sumB / wB, mF = (sumAll - sumB) / wF;
        const double var = double(wB) * wF * (mB - mF) * (mB - mF);
        if (var > bestVar) { bestVar = var; bestT = t; }
    }
    QImage out(g.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < g.height(); ++y) {
        const uchar* in = g.constScanLine(y);
        uchar* o = out.scanLine(y);
        for (int x = 0; x < g.width(); ++x) o[x] = in[x] > bestT ? 255 : 0;
    }
    return out;
}

// 局部自适应阈值（积分图）：适合背景有图案/渐变的截图
static QImage adaptiveBinary(const QImage& img, int win, int bias)
{
    QImage g = img.convertToFormat(QImage::Format_Grayscale8);
    const int w = g.width(), h = g.height();
    std::vector<qint64> integ((size_t)(w + 1) * (h + 1), 0);
    for (int y = 0; y < h; ++y) {
        const uchar* line = g.constScanLine(y);
        qint64 rowSum = 0;
        for (int x = 0; x < w; ++x) {
            rowSum += line[x];
            integ[(size_t)(y + 1) * (w + 1) + (x + 1)] = integ[(size_t)y * (w + 1) + (x + 1)] + rowSum;
        }
    }
    QImage out(g.size(), QImage::Format_Grayscale8);
    const int r = qMax(1, win / 2);
    for (int y = 0; y < h; ++y) {
        const uchar* in = g.constScanLine(y);
        uchar* o = out.scanLine(y);
        const int y0 = qMax(0, y - r), y1 = qMin(h - 1, y + r);
        for (int x = 0; x < w; ++x) {
            const int x0 = qMax(0, x - r), x1 = qMin(w - 1, x + r);
            const qint64 s = integ[(size_t)(y1 + 1) * (w + 1) + (x1 + 1)]
                           - integ[(size_t)y0 * (w + 1) + (x1 + 1)]
                           - integ[(size_t)(y1 + 1) * (w + 1) + x0]
                           + integ[(size_t)y0 * (w + 1) + x0];
            const int area = (x1 - x0 + 1) * (y1 - y0 + 1);
            const int mean = int(s / area);
            o[x] = int(in[x]) > mean - bias ? 255 : 0;
        }
    }
    return out;
}

static QImage sharpen(const QImage& img)
{
    QImage g = img.convertToFormat(QImage::Format_Grayscale8);
    QImage out = g;
    for (int y = 1; y < g.height() - 1; ++y) {
        const uchar* a = g.constScanLine(y - 1);
        const uchar* b = g.constScanLine(y);
        const uchar* c = g.constScanLine(y + 1);
        uchar* o = out.scanLine(y);
        for (int x = 1; x < g.width() - 1; ++x) {
            const int center = int(b[x]) * 5 - a[x] - c[x] - b[x - 1] - b[x + 1];
            o[x] = uchar(qBound(0, center, 255));
        }
    }
    return out;
}

static QImage upscale(const QImage& img, qreal k)
{
    return img.scaled(int(img.width() * k), int(img.height() * k), Qt::KeepAspectRatio,
                      Qt::SmoothTransformation);
}

static QImage makeSample(int fontPx)
{
    const int lineH = int(fontPx * 2.6);
    QImage img(900, 30 + lineH * 5, QImage::Format_RGB32);
    img.fill(Qt::white);
    QPainter p(&img);
    p.setRenderHint(QPainter::TextAntialiasing);
    const QStringList lines = {
        QStringLiteral("实确认：UltraLytics8.11，如 Model.py:525-551"),
        QStringLiteral("上一次预测的值（custom 默认值重载，imgsz"),
        QStringLiteral("ckpt 真正会残留的是"),
        QStringLiteral("iou, max_dets: 三个不存在"),
        QStringLiteral("kwargs predictor.args"),
    };
    QFont f = QFont(QStringLiteral("Microsoft YaHei UI"));
    f.setPixelSize(fontPx);
    p.setFont(f);
    p.setPen(Qt::black);
    int y = int(fontPx * 1.4);
    for (const QString& l : lines) {
        p.drawText(24, y, l);
        y += lineH;
    }
    p.end();
    return img;
}

// 生产用候选后处理：去掉 CJK 字符/全角标点之间的空格，保留英文单词间空格
static bool isCjkChar(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF)
        || (u >= 0x3040 && u <= 0x30FF) || (u >= 0xAC00 && u <= 0xD7AF);
}

static bool isFullPunct(QChar c)
{
    const ushort u = c.unicode();
    if (u >= 0x3000 && u <= 0x303F) // CJK 标点 、。《》「」等
        return true;
    if (u >= 0xFF01 && u <= 0xFF0F) // ！＂＃＄％＆＇（）＊＋，－．／
        return true;
    if (u >= 0xFF1A && u <= 0xFF20) // ：；＜＝＞？＠
        return true;
    if (u >= 0xFF3B && u <= 0xFF40)
        return true;
    if (u >= 0xFF5B && u <= 0xFF65)
        return true;
    return u == 0x2014 || u == 0x2026 || u == 0x2018 || u == 0x2019
        || u == 0x201C || u == 0x201D || u == 0x00B7;
}

static bool isLatinOrDigit(QChar c)
{
    return (c >= QLatin1Char('A') && c <= QLatin1Char('Z'))
        || (c >= QLatin1Char('a') && c <= QLatin1Char('z'))
        || (c >= QLatin1Char('0') && c <= QLatin1Char('9'));
}

static QString cleanOcrLine(const QString& raw)
{
    const QStringList tokens = raw.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    QString out;
    for (const QString& t : tokens) {
        if (out.isEmpty()) {
            out = t;
            continue;
        }
        const QChar prev = out.at(out.size() - 1);
        const QChar cur = t.at(0);
        bool needSpace = true;
        if (isFullPunct(prev) || isFullPunct(cur))
            needSpace = false;
        else if (isCjkChar(prev) && isCjkChar(cur))
            needSpace = false;
        else if (isCjkChar(prev) && cur.isDigit())
            needSpace = false;
        else if (isCjkChar(prev) && isLatinOrDigit(cur))
            needSpace = true; // "如 Model.py"
        if (needSpace)
            out += QLatin1Char(' ');
        out += t;
    }
    return out;
}

static void printLines(const QString& title, const QStringList& lines, qint64 ms)
{
    std::printf("---- %s (%lld ms) ----\n", title.toUtf8().constData(), (long long)ms);
    for (const QString& l : lines)
        std::printf("  %s\n", l.toUtf8().constData());
    std::printf("  [clean]\n");
    for (const QString& l : lines)
        std::printf("  %s\n", cleanOcrLine(l).toUtf8().constData());
    std::fflush(stdout);
}

int main(int argc, char* argv[])
{
    QGuiApplication app(argc, argv);
    winrt::init_apartment(winrt::apartment_type::single_threaded);

    const QString mode = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral("sample");
    if (mode == QLatin1String("langs")) {
        auto langs = wmo::OcrEngine::AvailableRecognizerLanguages();
        std::printf("available recognizer languages:\n");
        for (const auto& l : langs)
            std::printf("  %s\n", winrt::to_string(l.LanguageTag()).c_str());
        auto prof = wmo::OcrEngine::TryCreateFromUserProfileLanguages();
        std::printf("user profile engine: %s\n",
                    prof ? winrt::to_string(prof.RecognizerLanguage().LanguageTag()).c_str() : "(null)");
        for (const char* tag : {"en-US", "en-GB", "ja-JP", "zh-Hans-CN", "zh-CN"}) {
            try {
                auto e = wmo::OcrEngine::TryCreateFromLanguage(
                    winrt::Windows::Globalization::Language(winrt::to_hstring(tag)));
                std::printf("TryCreateFromLanguage(%s): %s\n", tag, e ? "OK" : "null");
            } catch (const winrt::hresult_error& ex) {
                std::printf("TryCreateFromLanguage(%s): error %s\n", tag,
                            winrt::to_string(ex.message()).c_str());
            }
        }
        return 0;
    }

    QImage src;
    if ((mode == QLatin1String("file") || mode == QLatin1String("words")) && argc > 2)
        src.load(QString::fromLocal8Bit(argv[2]));
    else
        src = makeSample(argc > 2 ? QString::fromLocal8Bit(argv[2]).toInt() : 20);
    if (argc > 3 && QString::fromLocal8Bit(argv[3]) == QLatin1String("dark"))
        src.invertPixels();
    if (src.isNull()) {
        std::printf("cannot load image\n");
        return 1;
    }
    src = flatten(src);
    if (isDark(src))
        src = invert(src);
    std::printf("source: %dx%d\n", src.width(), src.height());

    if (mode == QLatin1String("words")) {
        QImage big = upscale(src, 2.0);
        auto eng = wmo::OcrEngine::TryCreateFromUserProfileLanguages();
        QImage img = big.convertToFormat(QImage::Format_RGBA8888);
        wsr::Buffer buf((uint32_t)img.sizeInBytes());
        memcpy(buf.data(), img.constBits(), (size_t)img.sizeInBytes());
        buf.Length((uint32_t)img.sizeInBytes());
        auto sb = wgi::SoftwareBitmap::CreateCopyFromBuffer(
            buf, wgi::BitmapPixelFormat::Rgba8, (int32_t)img.width(), (int32_t)img.height());
        auto wres = eng.RecognizeAsync(sb).get();
        int li = 0;
        for (const auto& line : wres.Lines()) {
            std::printf("LINE %d text='%s'\n", li++, winrt::to_string(line.Text()).c_str());
            for (const auto& w : line.Words()) {
                auto r = w.BoundingRect();
                std::printf("   word='%s' rect=(%.0f,%.0f,%.0f,%.0f)\n",
                            winrt::to_string(w.Text()).c_str(), r.X, r.Y, r.Width, r.Height);
            }
        }
        return 0;
    }

    // 引擎列表：用户配置 + 系统所有可用语言（winrt 对象重载了 operator new，不能放进 QList）
    struct EngineItem { wmo::OcrEngine engine; QString name; };
    std::vector<EngineItem> engines;
    if (auto prof = wmo::OcrEngine::TryCreateFromUserProfileLanguages()) {
        engines.push_back({prof, QString::fromStdString(winrt::to_string(prof.RecognizerLanguage().LanguageTag()))});
    }
    for (const auto& l : wmo::OcrEngine::AvailableRecognizerLanguages()) {
        auto e = wmo::OcrEngine::TryCreateFromLanguage(l);
        if (!e) continue;
        const QString n = QString::fromStdString(winrt::to_string(l.LanguageTag()));
        bool dup = false;
        for (const auto& item : engines) if (item.name == n) dup = true;
        if (dup) continue;
        engines.push_back({e, n});
    }
    for (const char* tag : {"en-US"}) {
        bool dup = false;
        for (const auto& item : engines) if (item.name == QLatin1String(tag)) dup = true;
        if (dup) continue;
        try {
            auto e = wmo::OcrEngine::TryCreateFromLanguage(
                winrt::Windows::Globalization::Language(winrt::to_hstring(tag)));
            if (e) engines.push_back({e, QString::fromLatin1(tag)});
        } catch (...) {
        }
    }

    struct Variant { QString name; QImage img; };
    Q_UNUSED(pad);
    const QImage up2 = upscale(src, 2.0);
    const QImage up3 = upscale(src, 3.0);
    const QList<Variant> variants = {
        {QStringLiteral("2x gray+contrast"), grayscaleContrast(up2)},
        {QStringLiteral("2x otsu"), otsuBinary(up2)},
        {QStringLiteral("2x adaptive41"), adaptiveBinary(up2, 41, 8)},
        {QStringLiteral("2x sharpen"), sharpen(grayscaleContrast(up2))},
        {QStringLiteral("3x gray+contrast"), grayscaleContrast(up3)},
        {QStringLiteral("3x otsu"), otsuBinary(up3)},
        {QStringLiteral("3x adaptive61"), adaptiveBinary(up3, 61, 10)},
    };
    for (const auto& item : engines) {
        std::printf("==== engine %s ====\n", item.name.toUtf8().constData());
        for (const Variant& v : variants) {
            QElapsedTimer t;
            t.start();
            const QStringList lines = runEngine(item.engine, v.img);
            printLines(QStringLiteral("[%1] %2").arg(item.name, v.name), lines, t.elapsed());
        }
    }
    return 0;
}
