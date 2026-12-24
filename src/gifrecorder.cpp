#include "gifrecorder.h"

#include "appsettings.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QTimer>
#include <QtConcurrent>
#include <QFutureWatcher>

#include <cmath>

// ================================================================ GIF 编码
// 自含 GIF89a 编码器：全局 216 色 Web 安全调色板 + LZW 压缩。
// UI 截图内容色彩有限，截断量化（每通道 6 级）已足够；速度快到可以
// 在后台线程一次性编码几百帧。
namespace {

inline int webSafeIndex(quint8 r, quint8 g, quint8 b)
{
    // 每通道映射到 0..5（最近级），组成 216 色索引
    return (r * 6 / 256) * 36 + (g * 6 / 256) * 6 + (b * 6 / 256);
}

void fillWebSafePalette(QRgb* pal)
{
    static const int levels[6] = {0, 51, 102, 153, 204, 255};
    int i = 0;
    for (int r = 0; r < 6; ++r)
        for (int g = 0; g < 6; ++g)
            for (int b = 0; b < 6; ++b)
                pal[i++] = qRgb(levels[r], levels[g], levels[b]);
    while (i < 256) // 剩余槽位填黑
        pal[i++] = qRgb(0, 0, 0);
}

// LZW 位写入器
struct BitWriter {
    QByteArray* out;
    quint32 buf = 0;
    int bits = 0;

    void put(quint32 code, int width)
    {
        buf |= code << bits;
        bits += width;
        while (bits >= 8) {
            out->append(char(quint8(buf & 0xFF)));
            buf >>= 8;
            bits -= 8;
        }
    }

    void flush()
    {
        if (bits > 0) {
            out->append(char(quint8(buf & 0xFF)));
            buf = 0;
            bits = 0;
        }
    }
};

// 一帧的 LZW 编码（min code size = 8，初始码宽 9）
void lzwEncodeFrame(const QVector<quint8>& pixels, QByteArray* out)
{
    static constexpr int kClear = 256;
    static constexpr int kEnd = 257;

    // 字典：前缀码 -> 后续像素 -> 新码。用 QHash<quint32, int>（key = prefix<<8|pixel）
    QHash<quint32, int> dict;
    int nextCode = 258;
    int codeWidth = 9;

    BitWriter bw{out};
    bw.put(kClear, codeWidth);

    int prefix = int(pixels.isEmpty() ? 0 : pixels[0]);
    for (int i = 1; i < pixels.size(); ++i) {
        const quint8 c = pixels[i];
        const quint32 key = (quint32(quint16(prefix)) << 8) | c;
        const auto it = dict.constFind(key);
        if (it != dict.constEnd()) {
            prefix = it.value();
            continue;
        }
        bw.put(quint32(prefix), codeWidth);
        if (nextCode < 4096) {
            dict.insert(key, nextCode);
            if (nextCode == (1 << codeWidth) && codeWidth < 12)
                ++codeWidth;
            ++nextCode;
        } else {
            // 字典满：发 clear 重置
            bw.put(kClear, codeWidth);
            dict.clear();
            nextCode = 258;
            codeWidth = 9;
        }
        prefix = c;
    }
    bw.put(quint32(prefix), codeWidth);
    bw.put(kEnd, codeWidth);
    bw.flush();
}

QByteArray subBlocks(const QByteArray& data)
{
    QByteArray out;
    for (int i = 0; i < data.size(); i += 255) {
        const int n = qMin(255, data.size() - i);
        out.append(char(quint8(n)));
        out.append(data.constData() + i, n);
    }
    out.append(char(0));
    return out;
}

void put16(QByteArray* a, int v)
{
    a->append(char(quint8(v & 0xFF)));
    a->append(char(quint8((v >> 8) & 0xFF)));
}

} // namespace

namespace GifWriter {

bool writeGif(const QString& path, const QList<QImage>& frames, int delayMs, QString* err)
{
    if (frames.isEmpty()) {
        if (err)
            *err = QStringLiteral("没有可编码的帧");
        return false;
    }
    const int w = frames.first().width();
    const int h = frames.first().height();
    for (const QImage& f : frames) {
        if (f.width() != w || f.height() != h) {
            if (err)
                *err = QStringLiteral("帧尺寸不一致");
            return false;
        }
    }

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (err)
            *err = QStringLiteral("无法写入文件");
        return false;
    }

    QByteArray gif;
    // ---- 头 + 逻辑屏幕描述符（全局 256 色调色板）----
    gif.append("GIF89a");
    put16(&gif, w);
    put16(&gif, h);
    gif.append(char(0xF7)); // 全局色表标志 + 尺寸 2^8=256
    gif.append(char(0x00)); // 背景色索引 0
    gif.append(char(0x00)); // 像素宽高比
    QRgb pal[256];
    fillWebSafePalette(pal);
    for (int i = 0; i < 256; ++i) {
        gif.append(char(quint8(qRed(pal[i]))));
        gif.append(char(quint8(qGreen(pal[i]))));
        gif.append(char(quint8(qBlue(pal[i]))));
    }
    // ---- 循环扩展（无限循环）----
    const char loopExt[] = "\x0BNETSCAPE2.0\x03\x01\x00\x00\x00";
    gif.append("\x21\xFF\x0B", 3);
    gif.append(loopExt, 19);

    const int delay = qBound(1, qRound(delayMs / 10.0), 600); // 单位 1/100s

    for (const QImage& raw : frames) {
        QImage f = raw.convertToFormat(QImage::Format_RGB32);
        if (f.width() != w || f.height() != h)
            f = f.scaled(w, h);
        QVector<quint8> pixels;
        pixels.reserve(w * h);
        for (int y = 0; y < h; ++y) {
            const QRgb* line = reinterpret_cast<const QRgb*>(f.scanLine(y));
            for (int x = 0; x < w; ++x)
                pixels.append(quint8(webSafeIndex(quint8(qRed(line[x])),
                                                  quint8(qGreen(line[x])),
                                                  quint8(qBlue(line[x])))));
        }
        // 图形控制扩展（帧延迟）
        gif.append("\x21\xF9\x04\x00", 4);
        gif.append(char(quint8(delay & 0xFF)));
        gif.append(char(quint8((delay >> 8) & 0xFF)));
        gif.append(char(0));
        // 图像描述符
        gif.append(char(0x2C));
        put16(&gif, 0);
        put16(&gif, 0);
        put16(&gif, w);
        put16(&gif, h);
        gif.append(char(0x00)); // 无局部色表、非交错
        // LZW 数据
        QByteArray lzw;
        lzwEncodeFrame(pixels, &lzw);
        gif.append(char(8)); // LZW min code size
        gif.append(subBlocks(lzw));
    }
    gif.append(char(0x3B)); // 结束

    if (file.write(gif) != gif.size()) {
        if (err)
            *err = QStringLiteral("写入中断");
        return false;
    }
    if (!file.commit()) {
        if (err)
            *err = QStringLiteral("保存失败");
        return false;
    }
    return true;
}

} // namespace GifWriter

// ================================================================ 录制 UI

namespace {
constexpr int kFrameIntervalMs = 100; // 10fps
}

GifRecorderUi::GifRecorderUi(const QRect& selGlobal, QScreen* screen, QWidget* parent)
    : QWidget(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint)
    , m_selGlobal(selGlobal)
    , m_screen(screen)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setWindowTitle(QStringLiteral("SnapTrans GIF 录制"));
    setGeometry(selGlobal);
    setCursor(Qt::PointingHandCursor);

    // 控制条：小窗独立于红框（不遮录制内容），默认放选区下方
    m_ctrl = new QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint
                                       | Qt::WindowStaysOnTopHint);
    m_ctrl->setWindowTitle(QStringLiteral("GIF 录制控制"));
    auto* lay = new QHBoxLayout(m_ctrl);
    lay->setContentsMargins(10, 6, 10, 6);
    lay->setSpacing(8);
    auto* dot = new QLabel(m_ctrl);
    dot->setFixedSize(10, 10);
    dot->setStyleSheet(QStringLiteral("background:#E5484D; border-radius:5px;"));
    m_timeLabel = new QLabel(QStringLiteral("00:00"), m_ctrl);
    m_timeLabel->setStyleSheet(QStringLiteral("color:#2A2F36; background:transparent; font-family:'SF Mono',Consolas,monospace; font-size:13px; font-weight:600;"));
    m_stopBtn = new QPushButton(QStringLiteral("停止并保存"), m_ctrl);
    m_stopBtn->setObjectName(QStringLiteral("gifStop"));
    m_cancelBtn = new QPushButton(QStringLiteral("取消"), m_ctrl);
    m_cancelBtn->setObjectName(QStringLiteral("gifCancel"));
    m_stopBtn->setCursor(Qt::PointingHandCursor);
    m_cancelBtn->setCursor(Qt::PointingHandCursor);
    lay->addWidget(dot);
    lay->addWidget(m_timeLabel);
    lay->addWidget(m_stopBtn);
    lay->addWidget(m_cancelBtn);
    // B 白卡控制条：发丝线圆角 14、墨字计时、停止蓝钮、取消浅灰钮
    m_ctrl->setObjectName(QStringLiteral("gifCtrl"));
    m_ctrl->setAttribute(Qt::WA_TranslucentBackground); // 圆角外透明
    m_ctrl->setAttribute(Qt::WA_StyledBackground); // QSS 白卡背景/圆角生效
    m_ctrl->setStyleSheet(QStringLiteral(
        "#gifCtrl { background:#FFFFFF; border:1px solid #E6E9EF; border-radius:14px; }"
        "#gifCtrl QPushButton { background:#F1F3F6; color:#2A2F36; border:none;"
        "  border-radius:9px; padding:5px 12px; font-weight:600; }"
        "#gifCtrl QPushButton:hover { background:#E8ECF1; }"
        "#gifCtrl QPushButton:pressed { background:#DEE4EC; }"
        "#gifCtrl QPushButton#gifStop { background:#2F7CF6; color:#FFFFFF; }"
        "#gifCtrl QPushButton#gifStop:hover { background:#4A8DF7; }"
        "#gifCtrl QPushButton#gifStop:pressed { background:#1F6BE0; }"
        "#gifCtrl QPushButton#gifCancel:hover { background:#FDECEC; color:#D64545; }"));

    // 控制条可拖动（按住空白处）
    m_ctrl->installEventFilter(this);

    connect(m_stopBtn, &QPushButton::clicked, this, [this] { stopAndEncode(); });
    connect(m_cancelBtn, &QPushButton::clicked, this, [this] { cancel(); });

    m_elapsed = new QElapsedTimer;
    m_frameTimer = new QTimer(this);
    m_frameTimer->setInterval(kFrameIntervalMs);
    connect(m_frameTimer, &QTimer::timeout, this, [this] {
        if (m_screen && !m_encoding) {
            // 选区物理矩形（grabWindow 传全局物理坐标）
            const qreal d = m_screen->devicePixelRatio();
            const int px = qRound(m_selGlobal.x() * d);
            const int py = qRound(m_selGlobal.y() * d);
            const int pw = qRound(m_selGlobal.width() * d);
            const int ph = qRound(m_selGlobal.height() * d);
            QImage img = m_screen->grabWindow(0, px, py, pw, ph).toImage();
            if (!img.isNull())
                m_frames.append(img);
        }
    });
    m_clockTimer = new QTimer(this);
    m_clockTimer->setInterval(500);
    connect(m_clockTimer, &QTimer::timeout, this, &GifRecorderUi::tickTime);
}

GifRecorderUi::~GifRecorderUi()
{
    delete m_elapsed;
    delete m_ctrl;
}

void GifRecorderUi::startFraming()
{
    show();
    raise();
    // 控制条初始放选区下方（贴不到就放上方）
    QScreen* sc = m_screen ? m_screen.data() : QGuiApplication::primaryScreen();
    const QRect avail = sc ? sc->availableGeometry() : QRect(0, 0, 1920, 1080);
    m_ctrl->adjustSize();
    QPoint pos(m_selGlobal.center().x() - m_ctrl->width() / 2,
               m_selGlobal.bottom() + 8);
    if (pos.y() + m_ctrl->height() > avail.bottom())
        pos.setY(m_selGlobal.top() - m_ctrl->height() - 8);
    pos.setX(qBound(avail.left() + 4, pos.x(), qMax(avail.left() + 4, avail.right() - m_ctrl->width() - 4)));
    m_ctrl->move(pos);
    m_ctrl->show();
    m_ctrl->raise();

    m_elapsed->start();
    m_frameTimer->start();
    m_clockTimer->start();
    tickTime();
}

void GifRecorderUi::stopAndEncode()
{
    if (m_encoding)
        return;
    m_encoding = true;
    m_frameTimer->stop();
    m_clockTimer->stop();
    const QList<QImage> frames = m_frames;
    const int elapsedMs = m_elapsed->elapsed();
    const qreal realDelay = frames.size() > 1
                                ? qBound(20, qRound(qreal(elapsedMs) / (frames.size() - 1)), 1000)
                                : kFrameIntervalMs;

    m_timeLabel->setText(QStringLiteral("编码中…"));
    hide();

    auto* watcher = new QFutureWatcher<bool>(this);
    connect(watcher, &QFutureWatcher<bool>::finished, this, [this, watcher, frames, realDelay] {
        watcher->deleteLater();
        const bool ok = watcher->result();
        QString path;
        if (ok) {
            const QString defDir = AppSettings().resolvedSaveDir();
            const QString defName = QStringLiteral("Gif_%1.gif").arg(
                QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
            path = QFileDialog::getSaveFileName(nullptr, QStringLiteral("保存 GIF"),
                                                defDir + QStringLiteral("/") + defName,
                                                QStringLiteral("GIF (*.gif)"));
            QString err;
            if (!path.isEmpty()) {
                if (!path.endsWith(QLatin1String(".gif"), Qt::CaseInsensitive))
                    path += QStringLiteral(".gif");
                if (!GifWriter::writeGif(path, frames, qRound(realDelay), &err)) {
                    QMessageBox::warning(nullptr, QStringLiteral("保存 GIF"),
                                         QStringLiteral("保存失败：%1").arg(err));
                    path.clear();
                }
            }
        } else {
            QMessageBox::warning(nullptr, QStringLiteral("保存 GIF"),
                                 QStringLiteral("编码失败：帧数据异常"));
        }
        emit finished();
        deleteLater();
    });
    // 预编码验证（写临时文件）：后台线程完成
    const QString tmp = QDir::temp().filePath(QStringLiteral("snaptrans-gif-preview-%1.gif")
                                                  .arg(QDateTime::currentMSecsSinceEpoch()));
    watcher->setFuture(QtConcurrent::run([frames, realDelay, tmp] {
        return GifWriter::writeGif(tmp, frames, qRound(realDelay), nullptr);
    }));
}

void GifRecorderUi::cancel()
{
    m_frameTimer->stop();
    m_clockTimer->stop();
    m_ctrl->hide();
    hide();
    emit finished();
    deleteLater();
}

void GifRecorderUi::tickTime()
{
    const qint64 s = m_elapsed->elapsed() / 1000;
    m_timeLabel->setText(QStringLiteral("%1:%2")
                             .arg(s / 60, 2, 10, QChar('0'))
                             .arg(s % 60, 2, 10, QChar('0')));
}

void GifRecorderUi::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    // 录制边框：2px 红框（会入镜，与多数录屏工具一致）
    QPen pen(QColor(229, 72, 77), 2);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.drawRect(rect().adjusted(1, 1, -1, -1));
    // 左上角 REC 徽标（小，不入镜影响小；仍尽量克制）
    QFont f = font();
    f.setPointSizeF(8);
    f.setBold(true);
    p.setFont(f);
    const QString tag = QStringLiteral("REC %1×%2").arg(width()).arg(height());
    const QFontMetrics fm(f);
    const QRect badge(6, 6, fm.horizontalAdvance(tag) + 14, fm.height() + 8);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(229, 72, 77, 220));
    p.drawRoundedRect(badge, 6, 6);
    p.setPen(Qt::white);
    p.drawText(badge, Qt::AlignCenter, tag);
}

void GifRecorderUi::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape) {
        stopAndEncode();
        return;
    }
    QWidget::keyPressEvent(e);
}

bool GifRecorderUi::eventFilter(QObject* obj, QEvent* ev)
{
    if (obj == m_ctrl && ev->type() == QEvent::MouseButtonPress) {
        auto* me = static_cast<QMouseEvent*>(ev);
        if (me->button() == Qt::LeftButton) {
            m_draggingCtrl = true;
            m_ctrlDragOffset = me->globalPosition().toPoint() - m_ctrl->frameGeometry().topLeft();
            return true;
        }
    } else if (obj == m_ctrl && ev->type() == QEvent::MouseMove && m_draggingCtrl) {
        auto* me = static_cast<QMouseEvent*>(ev);
        m_ctrl->move(me->globalPosition().toPoint() - m_ctrlDragOffset);
        return true;
    } else if (obj == m_ctrl && ev->type() == QEvent::MouseButtonRelease) {
        m_draggingCtrl = false;
        return true;
    }
    return QWidget::eventFilter(obj, ev);
}
