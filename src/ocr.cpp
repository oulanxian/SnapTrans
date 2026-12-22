#include "ocr.h"

#include <atomic>
#include <climits>
#include <cmath>
#include <mutex>
#include <vector>

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QPainter>

// ---------------------------------------------------------------------------
// 本地 PP-OCRv6 推理：三端统一使用 vendor 进仓库的 lw.PPOCR.C 源码静态链接，
// 全平台直接调用 lw C API + PP-OCRv6 Tiny / Small / Medium 模型（离线）。
// Backend 接口仅作内部隔离，默认（唯一）后端即 lw。
//
// 并发模型：
// - 当前等级是原子变量，modelVariant/modelDisplayName 不加锁
// - modelDir/accuracyTip 只查文件系统（带缓存），不被正在进行的识别阻塞
// - 推理句柄不可并发调用，load/run/unload 由 g_inferMutex 串行化；
//   setModelVariant 不阻塞：能拿到锁就立即释放旧模型，拿不到则在本次
//   识别结束后由 recognize() 释放，下一次识别加载新等级
// ---------------------------------------------------------------------------

#include "lw_infer.h" // lw.PPOCR.C 静态链接，不定义 LW_PPOCR_C_SHARED

namespace {

constexpr uint32_t kRecTargetWidth = 1920;
// 输出缓冲上限：运行时报出的 required 容量超过上限时明确报错，不无界扩容
constexpr uint32_t kMaxLineCapacity = 10000;
constexpr uint64_t kMaxTextCapacity = 4ULL * 1024 * 1024;

enum class Variant { Tiny = 0, Small = 1, Medium = 2 };

std::atomic<int> g_variant{int(Variant::Small)};

Variant currentVariant()
{
    return Variant(g_variant.load(std::memory_order_relaxed));
}

QString variantName(Variant v)
{
    switch (v) {
    case Variant::Tiny: return QStringLiteral("tiny");
    case Variant::Medium: return QStringLiteral("medium");
    case Variant::Small: break;
    }
    return QStringLiteral("small");
}

Variant variantFromName(const QString& name)
{
    const QString v = name.trimmed().toLower();
    if (v == QLatin1String("tiny"))
        return Variant::Tiny;
    if (v == QLatin1String("medium"))
        return Variant::Medium;
    return Variant::Small;
}

QString displayNameFor(Variant v)
{
    switch (v) {
    case Variant::Tiny: return QStringLiteral("PP-OCRv6 Tiny");
    case Variant::Medium: return QStringLiteral("PP-OCRv6 Medium");
    case Variant::Small: break;
    }
    return QStringLiteral("PP-OCRv6 Small");
}

bool envFlagEnabled(const char* name)
{
    const QString v = qEnvironmentVariable(name).trimmed();
    return !v.isEmpty() && v != QLatin1String("0")
        && v.compare(QLatin1String("false"), Qt::CaseInsensitive) != 0;
}

bool isCompleteModelDir(const QString& dir)
{
    return QFileInfo::exists(dir + QStringLiteral("/det.lwm"))
        && QFileInfo::exists(dir + QStringLiteral("/cls.lwm"))
        && QFileInfo::exists(dir + QStringLiteral("/rec.lwm"))
        && QFileInfo::exists(dir + QStringLiteral("/ppocr_keys.txt"));
}

// 查找模型目录：环境变量指定 > exe 目录及上级（build 目录布局）。
// 不默认查找当前工作目录（从任意目录启动可能加载到意料外的模型），
// 仅当 SNAPTRANS_ALLOW_CWD_MODELS=1 时才包含 cwd（开发调试用）
QString findModelDir(Variant variant)
{
    QStringList names;
    names << QStringLiteral("ppocrv6-") + variantName(variant);
    if (variant == Variant::Small)
        names << QStringLiteral("ppocrv6"); // 兼容旧目录布局

    QStringList dirs;
    const QByteArray env = qgetenv("SNAPTRANS_OCR_MODELS");
    if (!env.isEmpty()) {
        const QString envDir = QString::fromLocal8Bit(env);
        dirs << envDir; // 直接指向模型目录
        for (const QString& name : names)
            dirs << envDir + QLatin1Char('/') + name; // 或指向 models 根目录
    }

    const QString appDir = QCoreApplication::applicationDirPath();
    QStringList roots;
    roots << appDir + QStringLiteral("/models")
          << QDir::cleanPath(appDir + QStringLiteral("/../models"))
          << QDir::cleanPath(appDir + QStringLiteral("/../../models"));
    if (envFlagEnabled("SNAPTRANS_ALLOW_CWD_MODELS")) {
        const QString cwd = QDir::currentPath();
        roots << QDir::cleanPath(cwd + QStringLiteral("/models"))
              << QDir::cleanPath(cwd + QStringLiteral("/../models"));
    }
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

// modelDir 缓存：只缓存命中结果（模型后补齐时下次查询能发现），
// 由独立小锁保护，UI 查询不被推理阻塞
std::mutex g_dirCacheMutex;
QString g_cachedDir;
int g_cachedVariant = -1;

QString cachedModelDir(Variant variant)
{
    {
        std::lock_guard<std::mutex> lock(g_dirCacheMutex);
        if (g_cachedVariant == int(variant) && !g_cachedDir.isEmpty()
            && isCompleteModelDir(g_cachedDir))
            return g_cachedDir;
    }
    const QString dir = findModelDir(variant);
    if (!dir.isEmpty()) {
        std::lock_guard<std::mutex> lock(g_dirCacheMutex);
        g_cachedDir = dir;
        g_cachedVariant = int(variant);
    }
    return dir;
}

void invalidateDirCache()
{
    std::lock_guard<std::mutex> lock(g_dirCacheMutex);
    g_cachedDir.clear();
    g_cachedVariant = -1;
}

QString missingModelError(Variant variant)
{
    QString expected = QStringLiteral("models/ppocrv6-%1").arg(variantName(variant));
    if (variant == Variant::Small)
        expected += QStringLiteral("（或旧目录 models/ppocrv6）");
    return QStringLiteral("未找到 %1 模型：请确认程序目录下存在 %2"
                          "（det.lwm、cls.lwm、rec.lwm、ppocr_keys.txt）")
        .arg(displayNameFor(variant), expected);
}

// ---------------------------------------------------------------------------
// 后端接口：load 一次、recognize 多次、unload 释放；全部在 g_inferMutex 内调用。
// recognize 入参为 Format_BGR888 图像，出参为原图坐标的行列表。
// ---------------------------------------------------------------------------
struct Backend {
    virtual ~Backend() = default;
    virtual bool load(const QString& dir, Variant variant, QString& error) = 0;
    virtual bool recognize(const QImage& bgr, QList<OcrLine>& lines, QString& error) = 0;
    virtual void unload() = 0;
    virtual bool loaded() const = 0;
};

class LwBackend : public Backend
{
public:
    bool load(const QString& dir, Variant variant, QString& error) override
    {
        unload();
        const QString displayName = displayNameFor(variant);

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

        m_ocr = handle;
        // 初始容量钳制在上限内，防运行时报出异常大容量导致巨额分配
        m_lines.assign(qBound<uint32_t>(1, info.max_line_capacity, kMaxLineCapacity),
                       lw_ocr_line{});
        m_text.assign(size_t(qBound<uint64_t>(1024, info.max_text_capacity, kMaxTextCapacity)),
                      '\0');
        return true;
    }

    bool recognize(const QImage& bgr, QList<OcrLine>& lines, QString& error) override
    {
        if (!m_ocr) {
            error = QStringLiteral("OCR 引擎未就绪：模型未加载");
            return false;
        }
        const uint32_t w = uint32_t(bgr.width());
        const uint32_t h = uint32_t(bgr.height());
        const uint32_t stride = uint32_t(bgr.bytesPerLine());
        const uint64_t byteCount = uint64_t(stride) * uint64_t(h);
        const uint8_t* pixels = bgr.constBits();

        lw_error err;
        lw_ocr_result res;
        lw_status st = LW_STATUS_OK;
        for (int attempt = 0; attempt < 2; ++attempt) {
            lw_error_init(&err);
            lw_ocr_result_init(&res);
            st = lw_ocr_run_bgr_u8(m_ocr, pixels, byteCount, w, h, stride,
                                   m_lines.data(), uint32_t(m_lines.size()),
                                   m_text.data(), uint64_t(m_text.size()),
                                   &res, &err);
            if (st != LW_STATUS_OUT_OF_BOUNDS)
                break;
            const uint32_t needLines = res.required_line_capacity;
            const uint64_t needText = res.required_text_capacity;
            if (needLines > kMaxLineCapacity || needText > kMaxTextCapacity) {
                error = QStringLiteral("OCR 结果超出上限（需要 %1 行 / %2 字节文本，"
                                       "上限 %3 行 / %4 字节），请缩小截图区域后重试")
                            .arg(needLines).arg(needText)
                            .arg(kMaxLineCapacity).arg(kMaxTextCapacity);
                return false;
            }
            bool grew = false;
            if (needLines > m_lines.size()) {
                m_lines.resize(needLines);
                grew = true;
            }
            if (needText > m_text.size()) {
                m_text.resize(size_t(needText));
                grew = true;
            }
            if (!grew)
                break; // 容量已够却仍越界，按失败处理，避免死循环
        }

        if (st != LW_STATUS_OK) {
            error = QStringLiteral("OCR 识别失败（%1）：%2")
                        .arg(QString::fromUtf8(lw_status_string(st)),
                             QString::fromUtf8(err.message));
            return false;
        }

        const uint32_t count = qMin(res.line_count, uint32_t(m_lines.size()));
        for (uint32_t i = 0; i < count; ++i) {
            const lw_ocr_line& ln = m_lines[i];
            // 64 位求和防 text_offset+text_length 溢出绕过边界检查
            if (uint64_t(ln.text_offset) + uint64_t(ln.text_length) > m_text.size()
                || ln.text_length > uint32_t(INT_MAX))
                continue;
            const QString text = QString::fromUtf8(m_text.data() + ln.text_offset,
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
            lines.append(line);
        }
        return true;
    }

    void unload() override
    {
        if (m_ocr) {
            lw_ocr_free(m_ocr);
            m_ocr = nullptr;
        }
        m_lines.clear();
        m_lines.shrink_to_fit();
        m_text.clear();
        m_text.shrink_to_fit();
    }

    bool loaded() const override { return m_ocr != nullptr; }

private:
    lw_ocr* m_ocr = nullptr;
    std::vector<lw_ocr_line> m_lines;
    std::vector<char> m_text;
};

Backend& backend()
{
    static LwBackend instance;
    return instance;
}

// 以下状态只在 g_inferMutex 内访问
std::mutex g_inferMutex;
Variant g_loadedVariant = Variant::Small;
bool g_hasLoadedVariant = false;

// 按识别结果文本粗略判断主要语言，供后续翻译选择源语言：
// 假名->ja、谚文->ko、西里尔->ru、汉字->zh、拉丁->en，不再一律判中文/英文
QString guessLangTag(const QString& text)
{
    int kana = 0, hangul = 0, han = 0, cyr = 0, latin = 0;
    for (const QChar c : text) {
        const ushort u = c.unicode();
        if (u >= 0x3040 && u <= 0x30FF)
            ++kana;
        else if ((u >= 0xAC00 && u <= 0xD7AF) || (u >= 0x1100 && u <= 0x11FF)
                 || (u >= 0x3130 && u <= 0x318F))
            ++hangul;
        else if ((u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF)
                 || (u >= 0xF900 && u <= 0xFAFF))
            ++han;
        else if (u >= 0x0400 && u <= 0x04FF)
            ++cyr;
        else if ((u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z')
                 || (u >= 0x00C0 && u <= 0x024F))
            ++latin;
    }
    if (kana > 0 && (kana >= 2 || kana * 2 >= han))
        return QStringLiteral("ja");
    if (hangul > 0 && hangul * 2 >= han && hangul >= cyr)
        return QStringLiteral("ko");
    if (cyr > 0 && cyr >= han && cyr * 2 >= latin)
        return QStringLiteral("ru");
    if (han > 0 && latin <= han * 4)
        return QStringLiteral("zh-Hans-CN");
    if (latin > 0)
        return QStringLiteral("en");
    if (han > 0)
        return QStringLiteral("zh-Hans-CN");
    if (kana > 0)
        return QStringLiteral("ja");
    if (hangul > 0)
        return QStringLiteral("ko");
    if (cyr > 0)
        return QStringLiteral("ru");
    return QStringLiteral("en");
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
    const Variant variant = currentVariant();
    if (cachedModelDir(variant).isEmpty())
        return missingModelError(variant);
    return {};
}

void OcrEngine::setModelVariant(const QString& variant)
{
    const Variant v = variantFromName(variant);
    if (g_variant.exchange(int(v), std::memory_order_relaxed) == int(v))
        return;
    // 不阻塞调用线程（通常是 UI）：识别进行中时只更新原子变量，
    // 本次识别结束后 recognize() 会释放旧模型
    std::unique_lock<std::mutex> lock(g_inferMutex, std::try_to_lock);
    if (lock.owns_lock() && backend().loaded() && g_hasLoadedVariant
        && g_loadedVariant != v) {
        backend().unload();
        g_hasLoadedVariant = false;
    }
}

QString OcrEngine::modelVariant()
{
    return variantName(currentVariant());
}

QString OcrEngine::modelDisplayName()
{
    return displayNameFor(currentVariant());
}

QString OcrEngine::modelDir()
{
    return cachedModelDir(currentVariant());
}

OcrResult OcrEngine::recognize(const QImage& image)
{
    OcrResult r;
    if (image.isNull()) {
        r.error = QStringLiteral("空图像");
        return r;
    }
    // 透明图先铺白底，避免透明区域 RGB 为黑导致笔画丢失（锁外做，不堵其他查询）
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

    const Variant want = currentVariant();
    std::lock_guard<std::mutex> lock(g_inferMutex);

    if (backend().loaded() && g_hasLoadedVariant && g_loadedVariant != want) {
        backend().unload();
        g_hasLoadedVariant = false;
    }
    if (!backend().loaded()) {
        const QString dir = cachedModelDir(want);
        if (dir.isEmpty()) {
            r.error = missingModelError(want);
            return r;
        }
        if (!backend().load(dir, want, r.error)) {
            invalidateDirCache(); // 目录可能已失效，下次重新查找
            return r;
        }
        g_loadedVariant = want;
        g_hasLoadedVariant = true;
    }

    QList<OcrLine> lines;
    const bool ok = backend().recognize(bgr, lines, r.error);

    // 识别期间切换了等级：释放旧模型，下一次识别加载新等级
    if (backend().loaded() && g_hasLoadedVariant && g_loadedVariant != currentVariant()) {
        backend().unload();
        g_hasLoadedVariant = false;
    }

    if (!ok)
        return r;
    r.lines = lines;
    r.lang = guessLangTag(r.joined());
    r.ok = true;
    return r;
}
