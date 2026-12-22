#include "ocr.h"

#ifndef LW_PPOCR_C_SHARED
#  define LW_PPOCR_C_SHARED
#endif
#include "lw_infer.h"

#include <cmath>
#include <mutex>
#include <string>
#include <vector>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QPainter>

// ---------------------------------------------------------------------------
// 本地 PP-OCRv6（lw.PPOCR.C C 运行时）
//
// - 模型随程序部署在 <exe>/models/ppocrv6-<tier>（Tiny / Small / Medium）
// - 首次识别时加载一次所选等级的模型并常驻，之后复用同一个 OCR 句柄
// - 切换等级（setModelVariant）会释放旧模型，下次识别加载新模型
// - 句柄不可并发调用，这里用互斥锁串行化（识别在 QtConcurrent 工作线程中执行）
// - 长文本行（整行代码/日志）交给 1920 宽度的 REC，避免被压缩到 960 后糊掉小字
// ---------------------------------------------------------------------------

namespace {

constexpr uint32_t kRecTargetWidth = 1920;

struct OcrHolder
{
    lw_ocr* ocr = nullptr;
    uint32_t maxLines = 0;
    uint64_t maxText = 0;
    QString modelDir;
    std::vector<lw_ocr_line> lines;
    std::vector<char> text;
};

std::mutex g_mutex;
std::string g_variant = "small";   // tiny | small | medium（受 g_mutex 保护）
OcrHolder g_holder;

QString normalizeVariant(const QString& variant)
{
    const QString v = variant.trimmed().toLower();
    if (v == QLatin1String("tiny") || v == QLatin1String("small")
        || v == QLatin1String("medium"))
        return v;
    return QStringLiteral("small");
}

QString displayNameFor(const QString& variant)
{
    if (variant == QLatin1String("tiny"))
        return QStringLiteral("PP-OCRv6 Tiny");
    if (variant == QLatin1String("medium"))
        return QStringLiteral("PP-OCRv6 Medium");
    return QStringLiteral("PP-OCRv6 Small");
}

void releaseLocked()
{
    if (g_holder.ocr) {
        lw_ocr_free(g_holder.ocr);
        g_holder.ocr = nullptr;
    }
    g_holder.maxLines = 0;
    g_holder.maxText = 0;
    g_holder.modelDir.clear();
    g_holder.lines.clear();
    g_holder.text.clear();
}

bool isCompleteModelDir(const QString& dir)
{
    return QFileInfo::exists(dir + QStringLiteral("/det.lwm"))
        && QFileInfo::exists(dir + QStringLiteral("/cls.lwm"))
        && QFileInfo::exists(dir + QStringLiteral("/rec.lwm"))
        && QFileInfo::exists(dir + QStringLiteral("/ppocr_keys.txt"));
}

QString findModelDirLocked()
{
    const QString variant = QString::fromStdString(g_variant);
    QStringList names;
    names << QStringLiteral("ppocrv6-") + variant;
    if (variant == QLatin1String("small"))
        names << QStringLiteral("ppocrv6");   // 兼容旧目录布局

    QStringList dirs;
    const QByteArray env = qgetenv("SNAPTRANS_OCR_MODELS");
    if (!env.isEmpty())
        dirs << QString::fromLocal8Bit(env);

    QStringList roots;
    roots << QCoreApplication::applicationDirPath() + QStringLiteral("/models");
    if (QCoreApplication::instance()) {
        const QString cwd = QDir::currentPath();
        roots << QDir::cleanPath(cwd + QStringLiteral("/models"))
              << QDir::cleanPath(cwd + QStringLiteral("/../models"));
    }
    const QString appDir = QCoreApplication::applicationDirPath();
    roots << QDir::cleanPath(appDir + QStringLiteral("/../models"))
          << QDir::cleanPath(appDir + QStringLiteral("/../../models"));
    roots.removeDuplicates();

    for (const QString& root : roots) {
        for (const QString& name : names)
            dirs << root + QLatin1Char('/') + name;
    }

    for (const QString& d : dirs) {
        const QString clean = QDir::cleanPath(d);
        if (isCompleteModelDir(clean))
            return clean;
    }
    return {};
}

bool ensureLoadedLocked(QString& error)
{
    if (g_holder.ocr)
        return true;

    const QString variant = QString::fromStdString(g_variant);
    const QString displayName = displayNameFor(variant);
    const QString dir = findModelDirLocked();
    if (dir.isEmpty()) {
        QString expected = QStringLiteral("models/ppocrv6-%1").arg(variant);
        if (variant == QLatin1String("small"))
            expected += QStringLiteral("（或旧目录 models/ppocrv6）");
        error = QStringLiteral("未找到 %1 模型：请确认程序目录下存在 %2"
                               "（det.lwm、cls.lwm、rec.lwm、ppocr_keys.txt）")
                    .arg(displayName, expected);
        return false;
    }

    lw_ocr_options opt;
    lw_ocr_options_init(&opt);
    opt.recognizer.target_width = kRecTargetWidth; // 允许 960 以上宽度，长行更清晰
    opt.worker_count = 0;                          // 默认：CPU 线程数（最多 8 个 worker）

    const QByteArray det = (dir + QStringLiteral("/det.lwm")).toUtf8();
    const QByteArray cls = (dir + QStringLiteral("/cls.lwm")).toUtf8();
    const QByteArray rec = (dir + QStringLiteral("/rec.lwm")).toUtf8();
    const QByteArray dict = (dir + QStringLiteral("/ppocr_keys.txt")).toUtf8();

    lw_error err;
    lw_error_init(&err);
    lw_ocr* handle = nullptr;
    const lw_status st = lw_ocr_create(det.constData(), cls.constData(), rec.constData(),
                                       dict.constData(), &opt, &handle, &err);
    if (st != LW_STATUS_OK || !handle) {
        error = QStringLiteral("加载 %1 模型失败（%2）：%3")
                    .arg(displayName,
                         QString::fromUtf8(lw_status_string(st)),
                         QString::fromUtf8(err.message));
        if (handle)
            lw_ocr_free(handle);
        return false;
    }

    lw_ocr_info info;
    lw_ocr_info_init(&info);
    if (lw_ocr_get_info(handle, &info) != LW_STATUS_OK) {
        lw_ocr_free(handle);
        error = QStringLiteral("读取 %1 模型信息失败").arg(displayName);
        return false;
    }

    g_holder.ocr = handle;
    g_holder.maxLines = qMax<uint32_t>(1, info.max_line_capacity);
    g_holder.maxText = qMax<uint64_t>(1024, info.max_text_capacity);
    g_holder.lines.assign(g_holder.maxLines, lw_ocr_line{});
    g_holder.text.assign(size_t(g_holder.maxText), '\0');
    g_holder.modelDir = dir;
    return true;
}

bool isCjkChar(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF)
        || (u >= 0x3040 && u <= 0x30FF) || (u >= 0xAC00 && u <= 0xD7AF)
        || (u >= 0xF900 && u <= 0xFAFF);
}

// PP-OCRv6 是中英混合模型，按结果文本粗略判断主要语言，供后续翻译选择源语言
QString guessLangTag(const QString& text)
{
    int cjk = 0, latin = 0;
    for (const QChar c : text) {
        if (isCjkChar(c)) {
            ++cjk;
        } else if ((c >= QLatin1Char('A') && c <= QLatin1Char('Z'))
                   || (c >= QLatin1Char('a') && c <= QLatin1Char('z'))) {
            ++latin;
        }
    }
    if (cjk == 0)
        return QStringLiteral("en");
    if (latin > cjk * 4)
        return QStringLiteral("en");
    return QStringLiteral("zh-Hans-CN");
}

} // namespace

QString OcrResult::joined() const
{
    QStringList out;
    out.reserve(lines.size());
    for (const OcrLine& l : lines)
        out << l.text;
    return out.join(QLatin1Char('\n'));
}

QStringList OcrEngine::availableLanguages()
{
    return {modelDisplayName()};
}

bool OcrEngine::hasEnglishRecognizer()
{
    return true;
}

QString OcrEngine::accuracyTip()
{
    return {};
}

void OcrEngine::setModelVariant(const QString& variant)
{
    const QString v = normalizeVariant(variant);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (v == QString::fromStdString(g_variant))
        return;
    g_variant = v.toStdString();
    releaseLocked();   // 释放旧等级的模型，下次识别时重新加载
}

QString OcrEngine::modelVariant()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return QString::fromStdString(g_variant);
}

QString OcrEngine::modelDisplayName()
{
    return displayNameFor(modelVariant());
}

QString OcrEngine::modelDir()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    return findModelDirLocked();
}

OcrResult OcrEngine::recognize(const QImage& image)
{
    OcrResult r;
    if (image.isNull()) {
        r.error = QStringLiteral("空图像");
        return r;
    }

    // 透明图先铺白底，避免透明区域 RGB 为黑导致笔画丢失
    QImage flat;
    if (image.hasAlphaChannel()) {
        flat = QImage(image.size(), QImage::Format_RGB32);
        flat.fill(Qt::white);
        QPainter p(&flat);
        p.drawImage(0, 0, image);
        p.end();
    }
    const QImage& src = image.hasAlphaChannel() ? flat : image;

    const QImage bgr = src.convertToFormat(QImage::Format_BGR888);
    if (bgr.isNull() || bgr.width() <= 0 || bgr.height() <= 0) {
        r.error = QStringLiteral("图像格式转换失败");
        return r;
    }

    const uint32_t w = uint32_t(bgr.width());
    const uint32_t h = uint32_t(bgr.height());
    const uint32_t stride = uint32_t(bgr.bytesPerLine());
    const uint64_t byteCount = uint64_t(stride) * uint64_t(h);
    const uint8_t* pixels = bgr.constBits();

    std::lock_guard<std::mutex> lock(g_mutex);
    if (!ensureLoadedLocked(r.error))
        return r;

    lw_error err;
    lw_ocr_result res;
    lw_status st = LW_STATUS_OK;
    for (int attempt = 0; attempt < 2; ++attempt) {
        lw_error_init(&err);
        lw_ocr_result_init(&res);
        st = lw_ocr_run_bgr_u8(g_holder.ocr, pixels, byteCount, w, h, stride,
                               g_holder.lines.data(), uint32_t(g_holder.lines.size()),
                               g_holder.text.data(), uint64_t(g_holder.text.size()),
                               &res, &err);
        if (st != LW_STATUS_OUT_OF_BOUNDS)
            break;
        if (res.required_line_capacity > g_holder.lines.size())
            g_holder.lines.resize(res.required_line_capacity);
        if (res.required_text_capacity > g_holder.text.size())
            g_holder.text.resize(size_t(res.required_text_capacity));
    }

    if (st != LW_STATUS_OK) {
        r.error = QStringLiteral("OCR 识别失败（%1）：%2")
                      .arg(QString::fromUtf8(lw_status_string(st)),
                           QString::fromUtf8(err.message));
        return r;
    }

    const uint32_t count = qMin(res.line_count, uint32_t(g_holder.lines.size()));
    QString all;
    for (uint32_t i = 0; i < count; ++i) {
        const lw_ocr_line& ln = g_holder.lines[i];
        if (ln.text_offset + ln.text_length > g_holder.text.size())
            continue;
        const QString text = QString::fromUtf8(g_holder.text.data() + ln.text_offset,
                                               int(ln.text_length)).trimmed();
        if (text.isEmpty())
            continue;

        const float xs[4] = {ln.box.x1, ln.box.x2, ln.box.x3, ln.box.x4};
        const float ys[4] = {ln.box.y1, ln.box.y2, ln.box.y3, ln.box.y4};
        float minX = xs[0], maxX = xs[0], minY = ys[0], maxY = ys[0];
        for (int k = 1; k < 4; ++k) {
            minX = qMin(minX, xs[k]);
            maxX = qMax(maxX, xs[k]);
            minY = qMin(minY, ys[k]);
            maxY = qMax(maxY, ys[k]);
        }
        const int x0 = qBound(0, int(std::floor(minX)), int(w) - 1);
        const int y0 = qBound(0, int(std::floor(minY)), int(h) - 1);
        const int x1 = qBound(0, int(std::ceil(maxX)), int(w) - 1);
        const int y1 = qBound(0, int(std::ceil(maxY)), int(h) - 1);

        OcrLine line;
        line.text = text;
        line.rect = QRect(x0, y0, qMax(1, x1 - x0 + 1), qMax(1, y1 - y0 + 1));
        r.lines.append(line);

        if (!all.isEmpty())
            all += QLatin1Char('\n');
        all += text;
    }

    r.lang = guessLangTag(all);
    r.ok = true;
    return r;
}
