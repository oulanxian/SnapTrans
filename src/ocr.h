#pragma once
#include <QImage>
#include <QList>
#include <QRect>
#include <QString>
#include <QStringList>

struct OcrLine
{
    QString text;
    QRect rect;   // 原图（传入图像）像素坐标
};

struct OcrResult
{
    bool ok = false;
    QString error;
    QString lang;               // 根据识别结果推测的 BCP-47 语言，如 zh-Hans-CN / en / ja / ko / ru
    QList<OcrLine> lines;
    QString joined() const;     // 按行拼接
};

// 本地 PP-OCRv6 推理（Tiny / Small / Medium 模型，离线）：
// 三端统一静态链接 vendor 的 lw.PPOCR.C，全平台直接调用 lw C API。
// 模型目录：<exe>/models/ppocrv6-<tier>（也支持上级目录，便于在 build 目录直接运行；
// 兼容旧目录 models/ppocrv6 作为 Small 模型；不查找当前工作目录，除非设置
// 环境变量 SNAPTRANS_ALLOW_CWD_MODELS=1）
class OcrEngine
{
public:
    static OcrResult recognize(const QImage& image);

    // 当前 OCR 引擎标识（如 "PP-OCRv6 Small"）
    static QStringList availableLanguages();
    // PP-OCRv6 中英文共用同一模型，恒为 true
    static bool hasEnglishRecognizer();
    // 模型缺失时的提示文案；正常运行时返回空串
    static QString accuracyTip();

    // 模型等级："tiny" | "small" | "medium"（默认 "small"，无效值回退 small）
    // 切换不阻塞调用线程：识别进行中时在本次识别结束后释放旧模型，
    // 下一次识别加载新模型；线程安全
    static void setModelVariant(const QString& variant);
    static QString modelVariant();          // 当前配置的等级（已规范化）
    static QString modelDisplayName();      // 如 "PP-OCRv6 Small"

    // 实际使用的模型目录（找不到时为空）；不被正在进行的识别阻塞
    static QString modelDir();
};
