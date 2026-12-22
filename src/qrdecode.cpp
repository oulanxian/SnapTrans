#include "qrdecode.h"

#include <QByteArray>
#include <QStringConverter>
#include <QStringDecoder>

#include <cstring>
#include <memory>

extern "C" {
#include "quirc.h"
}

namespace {

// quirc 句柄 RAII
struct QuircDeleter {
    void operator()(quirc* q) const { quirc_destroy(q); }
};
using QuircPtr = std::unique_ptr<quirc, QuircDeleter>;

// 按 ECI / 数据类型把 payload 字节解成 QString。
// QR 字节模式默认 ISO-8859-1，但国内生成的码绝大多数是 UTF-8：
// 先按 ECI 指定编码，ECI 缺失时先试 UTF-8（严格校验），失败再回退 Latin-1。
QString payloadToString(const quirc_data& data)
{
    const QByteArray bytes(reinterpret_cast<const char*>(data.payload),
                           static_cast<int>(data.payload_len));
    if (bytes.isEmpty())
        return {};

    auto tryDecode = [&bytes](const char* codec) -> QString {
        QStringDecoder decoder(codec);
        if (!decoder.isValid())
            return {};
        QString out = decoder.decode(bytes);
        return decoder.hasError() ? QString() : out;
    };

    // ECI 明确指定了编码时优先尊重它
    switch (data.eci) {
    case QUIRC_ECI_UTF_8:
        if (QString s = tryDecode("UTF-8"); !s.isEmpty())
            return s;
        break;
    case QUIRC_ECI_SHIFT_JIS:
        if (QString s = tryDecode("Shift-JIS"); !s.isEmpty())
            return s;
        break;
    case QUIRC_ECI_ISO_8859_1:
        return QString::fromLatin1(bytes);
    default:
        break;
    }
    if (data.data_type == QUIRC_DATA_TYPE_KANJI) {
        if (QString s = tryDecode("Shift-JIS"); !s.isEmpty())
            return s;
    }
    if (QString s = tryDecode("UTF-8"); !s.isEmpty())
        return s;
    return QString::fromLatin1(bytes);
}

// 在一张已准备好的灰度图上跑一轮 quirc；scale 为该图相对原图的缩放倍率
// （四角坐标除以 scale 映射回原图）。
QList<QrDecode::Result> runQuirc(const QImage& gray, double scale)
{
    QList<QrDecode::Result> out;
    if (gray.isNull() || gray.width() < 21 || gray.height() < 21)
        return out; // 小于最小 QR（21x21 模块）不可能有码

    QuircPtr q(quirc_new());
    if (!q)
        return out;
    if (quirc_resize(q.get(), gray.width(), gray.height()) != 0)
        return out;
    uint8_t* buf = quirc_begin(q.get(), nullptr, nullptr);
    if (!buf)
        return out;
    for (int y = 0; y < gray.height(); ++y)
        std::memcpy(buf + static_cast<size_t>(y) * gray.width(),
                    gray.constScanLine(y), static_cast<size_t>(gray.width()));
    quirc_end(q.get());

    const int count = quirc_count(q.get());
    for (int i = 0; i < count; ++i) {
        quirc_code code;
        quirc_extract(q.get(), i, &code);
        quirc_data data;
        quirc_decode_error_t err = quirc_decode(&code, &data);
        if (err != QUIRC_SUCCESS) {
            // 镜像二维码：翻转后再解一次
            quirc_flip(&code);
            err = quirc_decode(&code, &data);
            if (err != QUIRC_SUCCESS)
                continue;
        }
        QrDecode::Result r;
        r.text = payloadToString(data);
        if (r.text.isEmpty())
            continue;
        r.version = data.version;
        r.eccLevel = data.ecc_level;
        r.dataType = data.data_type;
        for (const auto& c : code.corners)
            r.corners << QPoint(qRound(c.x / scale), qRound(c.y / scale));
        out << r;
    }
    return out;
}

} // namespace

namespace QrDecode {

QList<Result> decodeDetailed(const QImage& image)
{
    if (image.isNull())
        return {};
    QImage work = image;
    work.setDevicePixelRatio(1.0); // 按物理像素处理，坐标即原图像素

    // 尺寸归一：太小放大（小码模块像素太少 quirc 定位不稳），
    // 太大缩小（quirc 定位是全图扫描，超大图明显变慢）。
    double scale = 1.0;
    const int longSide = qMax(work.width(), work.height());
    if (longSide < 480) {
        scale = 2.0;
        work = work.scaled(work.width() * 2, work.height() * 2,
                           Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    } else if (longSide > 3200) {
        scale = 3200.0 / longSide;
        work = work.scaled(qRound(work.width() * scale), qRound(work.height() * scale),
                           Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }

    QImage gray = work.convertToFormat(QImage::Format_Grayscale8);
    QList<Result> results = runQuirc(gray, scale);
    if (results.isEmpty()) {
        // 反色重试（白码黑底）
        gray.invertPixels(QImage::InvertRgb);
        results = runQuirc(gray, scale);
    }

    // 按文本去重，保留发现顺序
    QList<Result> deduped;
    QStringList seen;
    for (const Result& r : results) {
        if (!seen.contains(r.text)) {
            seen << r.text;
            deduped << r;
        }
    }
    return deduped;
}

QStringList decode(const QImage& image)
{
    QStringList out;
    for (const Result& r : decodeDetailed(image))
        out << r.text;
    return out;
}

} // namespace QrDecode
