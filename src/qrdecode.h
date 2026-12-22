#pragma once
#include <QImage>
#include <QList>
#include <QPolygon>
#include <QString>
#include <QStringList>

// 二维码解码：基于 vendor 的 quirc（third_party/quirc，ISC 许可）纯 C 解码器，
// 三端同一实现、无系统依赖。只做解码，不做生成。
//
// 识别策略（decode / decodeDetailed 相同）：
//   1. 原图灰度化后识别；图太小（长边 < 480）先放大 2 倍，太大（长边 > 3200）
//      先等比缩小到 3200，避免 quirc 在超大图上过慢；
//   2. 原图无结果时再试反色图（白码黑底等反转二维码 quirc 本身不处理）；
//   3. 单个码正向解码失败时用 quirc_flip 再试（镜像二维码）。
// 结果按发现顺序去重（同一文本只保留第一条）。
namespace QrDecode {

// 单个二维码的详细结果
struct Result {
    QString text;      // 解码文本（UTF-8 优先；ECI 指定编码时按其解码，
                       // Kanji 类型按 Shift-JIS 尝试，失败回退 UTF-8）
    QPolygon corners;  // 码的四角坐标（原图像素坐标，左上起顺时针；
                       // 经过缩放/反色重试时已映射回原图坐标系）
    int version = 0;   // QR 版本 1..40（0 = 未知）
    int eccLevel = -1; // 纠错等级：0=M 1=L 2=H 3=Q（quirc 原始编码，-1 = 未知）
    int dataType = 0;  // 数据类型：1=数字 2=字母数字 4=字节 8=汉字（quirc 原始编码）
};

// 解码图中全部二维码，只返回文本列表；无码/空图返回空列表。
QStringList decode(const QImage& image);

// 同 decode，但带四角坐标与版本等信息（供 UI 在图上框选高亮）。
QList<Result> decodeDetailed(const QImage& image);

} // namespace QrDecode
