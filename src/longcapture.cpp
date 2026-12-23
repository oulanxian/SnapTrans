#include "longcapture.h"

#include "uistyle.h"

#include <QCloseEvent>
#include <QCoreApplication>
#include <QCursor>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QScreen>
#include <QSignalBlocker>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <cstring>

#if defined(Q_OS_WIN)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(Q_OS_MACOS)
#include <ApplicationServices/ApplicationServices.h>
#elif defined(Q_OS_LINUX) && defined(SNAPTRANS_HAVE_XTEST)
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <qguiapplication_platform.h>
#endif

// ===========================================================================
// LongStitcher
// ===========================================================================

namespace {
// 同宽同格式（RGB32）逐行拷贝，src/dst 可为同一图像（调用方保证方向安全）
void blitRows(QImage& dst, int dstY, const QImage& src, int srcY, int rows)
{
    if (rows <= 0)
        return;
    const size_t rowBytes = static_cast<size_t>(dst.width()) * 4;
    for (int i = 0; i < rows; ++i)
        std::memcpy(dst.scanLine(dstY + i), src.constScanLine(srcY + i), rowBytes);
}
} // namespace

std::vector<LongStitcher::RowSig> LongStitcher::signatures(const QImage& img)
{
    std::vector<RowSig> out(static_cast<size_t>(img.height()));
    const int w = img.width();
    for (int y = 0; y < img.height(); ++y) {
        const QRgb* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        RowSig& sig = out[static_cast<size_t>(y)];
        uint64_t hash = 1469598103934665603ull; // FNV-1a offset basis
        for (int s = 0; s < RowSig::kSegs; ++s) {
            const int x0 = w * s / RowSig::kSegs;
            const int x1 = qMax(x0 + 1, w * (s + 1) / RowSig::kSegs);
            const int step = qMax(1, (x1 - x0) / 8);
            int sum = 0, n = 0;
            for (int x = x0; x < x1 && x < w; x += step) {
                const QRgb px = line[x];
                sum += (qRed(px) + qGreen(px) + qBlue(px)) / 3;
                ++n;
            }
            sig.seg[s] = static_cast<uint8_t>(n ? sum / n : 0);
            hash ^= static_cast<uint64_t>(sig.seg[s] >> 3); // 量化后哈希，容忍 ±7 灰度抖动
            hash *= 1099511628211ull;
        }
        sig.hash = hash;
    }
    return out;
}

bool LongStitcher::rowsMatch(const RowSig& a, const RowSig& b)
{
    if (a.hash == b.hash)
        return true;
    int sum = 0, worst = 0;
    for (int s = 0; s < RowSig::kSegs; ++s) {
        const int d = std::abs(static_cast<int>(a.seg[s]) - static_cast<int>(b.seg[s]));
        sum += d;
        worst = qMax(worst, d);
    }
    sum -= worst; // 忽略最差一段：右侧滚动条/光标变化不拖垮整行
    return sum <= (RowSig::kSegs - 1) * 9;
}

bool LongStitcher::findShift(const std::vector<RowSig>& prevSig, int prevTop, int prevBottom,
                             const std::vector<RowSig>& newSig, int newTop, int newBottom,
                             int& shiftOut, double& confidenceOut) const
{
    const int prevH = prevBottom - prevTop;
    const int newH = newBottom - newTop;
    if (prevH < 16 || newH < 16)
        return false;
    const int minOverlap = qBound(16, qMin(prevH, newH) / 8, 96);

    struct Cand { int d; int matches; int overlap; };
    std::vector<Cand> cands;
    // 两趟：先哈希判等快速评分（真实滚屏像素精确，绝大多数情况够用），
    // 最佳命中率不够时再用容忍签名重评（动画/抗锯齿抖动场景）。
    for (int pass = 0; pass < 2; ++pass) {
        cands.clear();
        double bestRatio = 0.0;
        for (int d = -(newH - minOverlap); d <= prevH - minOverlap; ++d) {
            if (d == 0)
                continue; // 内容未动已在 addFrame 里判过 NoChange
            // new 内容行 y（相对内容区）对应 prev 内容行 y + d
            const int y0 = qMax(0, -d);
            const int y1 = qMin(newH, prevH - d);
            const int overlap = y1 - y0;
            if (overlap < minOverlap)
                continue;
            int matches = 0;
            for (int y = y0; y < y1; ++y) {
                const RowSig& a = prevSig[static_cast<size_t>(prevTop + y + d)];
                const RowSig& b = newSig[static_cast<size_t>(newTop + y)];
                if (pass == 0 ? (a.hash == b.hash) : rowsMatch(a, b))
                    ++matches;
            }
            const double ratio = static_cast<double>(matches) / overlap;
            bestRatio = qMax(bestRatio, ratio);
            cands.push_back({d, matches, overlap});
        }
        if (bestRatio >= 0.55 || pass == 1) {
            if (bestRatio < 0.55)
                return false;
            // 多义消解：命中率接近最佳者中，优先与上次偏移最接近的
            // （自动滚动步长稳定）；无历史时取 |d| 最小者（慢滚更常见）。
            const Cand* best = nullptr;
            for (const Cand& c : cands) {
                const double ratio = static_cast<double>(c.matches) / c.overlap;
                if (ratio < bestRatio - 0.03 || c.matches < 16)
                    continue;
                if (!best) { best = &c; continue; }
                const int curDist = (m_frameCount >= 2 && m_lastShift != 0)
                    ? std::abs(c.d - m_lastShift) : std::abs(c.d);
                const int bestDist = (m_frameCount >= 2 && m_lastShift != 0)
                    ? std::abs(best->d - m_lastShift) : std::abs(best->d);
                if (curDist < bestDist)
                    best = &c;
            }
            if (!best)
                return false;
            shiftOut = best->d;
            confidenceOut = static_cast<double>(best->matches) / best->overlap;
            return true;
        }
    }
    return false;
}

void LongStitcher::reset()
{
    m_canvas = QImage();
    m_canvasH = 0;
    m_prevFrame = QImage();
    m_prevSig.clear();
    m_prevContentTop = 0;
    m_headerH = m_footerH = 0;
    m_bandsKnown = false;
    m_frameCount = 0;
    m_lastShift = 0;
    m_lastConfidence = 0.0;
}

QImage LongStitcher::stitched() const
{
    if (m_canvas.isNull() || m_canvasH <= 0)
        return {};
    return m_canvas.copy(0, 0, m_canvas.width(), m_canvasH);
}

void LongStitcher::refreshFooter(const QImage& frame)
{
    if (m_footerH <= 0 || frame.height() < m_footerH || m_canvasH < m_footerH)
        return;
    blitRows(m_canvas, m_canvasH - m_footerH, frame, frame.height() - m_footerH, m_footerH);
}

LongStitcher::AddResult LongStitcher::addFrame(const QImage& frameIn)
{
    if (frameIn.isNull() || frameIn.width() < 8 || frameIn.height() < 16)
        return AddResult::RejectedInvalid;
    QImage frame = frameIn.convertToFormat(QImage::Format_RGB32);
    frame.setDevicePixelRatio(1.0);

    if (m_canvas.isNull()) {
        m_canvas = frame;
        m_canvasH = frame.height();
        m_prevFrame = frame;
        m_prevSig = signatures(frame);
        m_prevContentTop = 0;
        m_frameCount = 1;
        m_lastShift = 0;
        m_lastConfidence = 1.0;
        return AddResult::FirstFrame;
    }

    // 宽度归一（窗口/DPR 变化兜底）
    if (frame.width() != m_canvas.width()) {
        const int h = qMax(16, qRound(static_cast<double>(frame.height())
                                      * m_canvas.width() / frame.width()));
        frame = frame.scaled(m_canvas.width(), h, Qt::IgnoreAspectRatio,
                             Qt::SmoothTransformation);
    }
    const std::vector<RowSig> sig = signatures(frame);
    const int fh = frame.height();
    const int ph = m_prevFrame.height();

    // 整帧未变（同高且逐行哈希相同）-> 没滚动
    if (fh == ph) {
        bool same = true;
        for (int y = 0; y < fh; ++y) {
            if (sig[static_cast<size_t>(y)].hash != m_prevSig[static_cast<size_t>(y)].hash) {
                same = false;
                break;
            }
        }
        if (same)
            return AddResult::NoChange;
    }

    // 固定头尾检测：只在首个有变化的帧对上定版，之后不再变
    // （长图结构已按它建立，中途改判会错位）。
    if (!m_bandsKnown) {
        const int limit = qMin(fh, ph);
        const int cap = limit / 3;
        // 容忍固定带内的少量动态行（时钟/光标）：带内同行占比 >=90% 即算，
        // 取满足条件的最长带；纯连续相同是其特例。
        auto bandLen = [&](bool fromTop) {
            int best = 0, same = 0;
            for (int i = 1; i <= cap; ++i) {
                const int yNew = fromTop ? i - 1 : fh - i;
                const int yPrev = fromTop ? i - 1 : ph - i;
                const bool rowSame = sig[static_cast<size_t>(yNew)].hash
                    == m_prevSig[static_cast<size_t>(yPrev)].hash;
                if (rowSame)
                    ++same;
                // 带的末行本身必须相同，防止容忍度把带延伸进滚动内容区
                if (rowSame && same * 10 >= i * 9)
                    best = i;
                else if (i - same > 12)
                    break; // 差异行太多，已进入滚动内容区
            }
            return best;
        };
        m_headerH = bandLen(true);
        m_footerH = bandLen(false);
        if (m_headerH + m_footerH > limit * 3 / 5) { // 头尾占大半多半是误判
            m_headerH = m_footerH = 0;
        }
        m_bandsKnown = true;
        // 首帧已整图入长图，但它的内容区顶要按 header 重新对齐：
        // 长图 = header + 首帧内容 + footer，结构不变，仅坐标系定义成立。
        m_prevContentTop = 0;
    }

    const int prevTop = m_headerH, prevBottom = ph - m_footerH;
    const int newTop = m_headerH, newBottom = fh - m_footerH;
    if (prevBottom - prevTop < 16 || newBottom - newTop < 16)
        return AddResult::RejectedInvalid;

    // 内容区同位置几乎全同 -> 内容没动（只是 header/footer 在变，如时钟）
    {
        const int n = qMin(prevBottom - prevTop, newBottom - newTop);
        int matches = 0;
        for (int y = 0; y < n; ++y) {
            if (rowsMatch(m_prevSig[static_cast<size_t>(prevTop + y)],
                          sig[static_cast<size_t>(newTop + y)]))
                ++matches;
        }
        if (n > 0 && matches >= n * 0.98)
            return AddResult::NoChange;
    }

    int shift = 0;
    double confidence = 0.0;
    if (!findShift(m_prevSig, prevTop, prevBottom, sig, newTop, newBottom,
                   shift, confidence))
        return AddResult::RejectedNoOverlap;

    const int curContentH = m_canvasH - m_headerH - m_footerH;
    const int newContentTop = m_prevContentTop + shift;
    const int newContentBottom = newContentTop + (newBottom - newTop);
    const int insertTop = qMax(0, -newContentTop);
    const int insertBottom = qMax(0, newContentBottom - curContentH);
    const int newCanvasH = m_canvasH + insertTop + insertBottom;
    if (newCanvasH > m_maxHeight)
        return AddResult::RejectedInvalid;

    if (insertTop + insertBottom > 0) {
        // 容量不足时扩容（1.5 倍增长，免每帧整图拷贝）
        if (m_canvas.height() < newCanvasH) {
            const int cap = qMax(newCanvasH, m_canvasH + m_canvasH / 2);
            QImage bigger(m_canvas.width(), cap, QImage::Format_RGB32);
            blitRows(bigger, 0, m_canvas, 0, m_canvasH);
            m_canvas = bigger;
        }
        if (insertTop > 0) {
            // 内容+footer 整体下移（自下而上逐行搬，防覆盖），header 不动
            const size_t rowBytes = static_cast<size_t>(m_canvas.width()) * 4;
            for (int y = m_canvasH - 1; y >= m_headerH; --y)
                std::memcpy(m_canvas.scanLine(y + insertTop),
                            m_canvas.constScanLine(y), rowBytes);
            blitRows(m_canvas, m_headerH, frame, newTop, insertTop);
        }
        if (insertBottom > 0) {
            // 先把 footer 挪到新底部，再填入新增内容行
            if (m_footerH > 0) {
                const size_t rowBytes = static_cast<size_t>(m_canvas.width()) * 4;
                for (int i = m_footerH - 1; i >= 0; --i)
                    std::memcpy(m_canvas.scanLine(newCanvasH - m_footerH + i),
                                m_canvas.constScanLine(m_canvasH + insertTop - m_footerH + i),
                                rowBytes);
            }
            const int dstY = m_headerH + curContentH + insertTop;
            const int srcY = newTop + (curContentH - newContentTop);
            blitRows(m_canvas, dstY, frame, srcY, insertBottom);
        }
        m_canvasH = newCanvasH;
    }
    refreshFooter(frame);

    m_prevFrame = frame;
    m_prevSig = sig;
    m_prevContentTop = newContentTop + insertTop;
    ++m_frameCount;
    m_lastShift = shift;
    m_lastConfidence = confidence;
    return (insertTop + insertBottom > 0) ? AddResult::Appended : AddResult::Merged;
}

// ===========================================================================
// LongCaptureSession
// ===========================================================================

namespace {

// 选区边框窗：顶层、半透明、鼠标穿透；边框画在选区外侧，不进截图。
class BorderWidget : public QWidget
{
public:
    explicit BorderWidget(const QRect& selectionGlobal)
        : QWidget(nullptr)
    {
        setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                       | Qt::WindowTransparentForInput);
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setGeometry(selectionGlobal.adjusted(-6, -6, 6, 6));
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF sel = QRectF(rect()).adjusted(6, 6, -6, -6); // 选区本体
        // 选区外一圈半透明压暗 + 蓝青边框 + 四角标记
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 70));
        p.drawRect(QRectF(rect()).adjusted(0, 0, 0, -rect().height() + sel.top()));
        p.drawRect(QRectF(0, sel.bottom(), rect().width(), rect().height() - sel.bottom()));
        p.drawRect(QRectF(0, sel.top(), sel.left(), sel.height()));
        p.drawRect(QRectF(sel.right(), sel.top(), rect().width() - sel.right(), sel.height()));
        p.setPen(QPen(QColor(69, 200, 232, 230), 2));
        p.setBrush(Qt::NoBrush);
        p.drawRect(sel.adjusted(-2, -2, 2, 2));
        p.setPen(QPen(QColor(69, 200, 232), 3));
        const qreal arm = 18;
        const QPointF corners[4] = {sel.topLeft(), sel.topRight(),
                                    sel.bottomLeft(), sel.bottomRight()};
        const int sx[4] = {1, -1, 1, -1};
        const int sy[4] = {1, 1, -1, -1};
        for (int i = 0; i < 4; ++i) {
            const QPointF c = corners[i] + QPointF(sx[i] * -2, sy[i] * -2);
            p.drawLine(c, c + QPointF(sx[i] * arm, 0));
            p.drawLine(c, c + QPointF(0, sy[i] * arm));
        }
    }
};

bool isWayland()
{
    return QGuiApplication::platformName().contains(QStringLiteral("wayland"),
                                                    Qt::CaseInsensitive);
}

} // namespace

LongCaptureSession::LongCaptureSession(const QRect& selectionGlobal, QScreen* screen,
                                       QWidget* parent)
    : QWidget(parent)
    , m_selection(selectionGlobal.normalized())
    , m_screen(screen)
{
    if (!m_screen)
        m_screen = QGuiApplication::screenAt(m_selection.center());
    if (!m_screen)
        m_screen = QGuiApplication::primaryScreen();
    m_dpr = m_screen ? m_screen->devicePixelRatio() : 1.0;
    if (m_dpr <= 0)
        m_dpr = 1.0;

#if defined(Q_OS_LINUX) && !defined(SNAPTRANS_HAVE_XTEST)
    m_autoSupported = false; // 无 libXtst 时无法注入滚轮
#endif
    if (isWayland())
        m_autoSupported = false;

    buildUi();
    m_border = new BorderWidget(m_selection);
    m_border->show();
    show();
    raise();
    // 不抢焦点：目标窗口保持激活，用户可直接手动滚动；控制条按钮 NoFocus。
    placeBar();

    m_grabTimer = new QTimer(this);
    m_grabTimer->setInterval(400);
    connect(m_grabTimer, &QTimer::timeout, this, [this] {
        if (!m_autoScroll && !m_done)
            captureOnce();
    });
    // 先抓首帧（稍延迟，让边框/控制条先上屏，避免抓到半成品画面）
    QTimer::singleShot(80, this, [this] {
        if (m_done)
            return;
        captureOnce();
        if (!m_autoScroll)
            m_grabTimer->start();
    });
    if (!m_autoSupported)
        updateStatus(isWayland()
                         ? QStringLiteral("Wayland 下无法自动滚动/抓屏，请手动滚动")
                         : QStringLiteral("当前环境不支持自动滚动，请手动滚动"));
}

LongCaptureSession::~LongCaptureSession()
{
    delete m_border;
}

void LongCaptureSession::buildUi()
{
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_StyledBackground); // QWidget 子类靠它画 QSS 背景/圆角
    setObjectName(QStringLiteral("longCapBar"));
    // 与 CaptureOverlay 深色工具栏一致；选中态/主按钮取全局强调色系
    const QColor lcAccent = UiStyle::accentColor();
    setStyleSheet(QStringLiteral(
        "#longCapBar { background:#20242E; border:1px solid #39404F; border-radius:14px; }"
        "#longCapBar QLabel { color:#E8EDF4; font-size:12px; background:transparent; }"
        "#longCapBar QLabel#status { color:#A8B4C4; }"
        "#longCapBar QToolButton { background:transparent; border:1px solid #454E60;"
        "  border-radius:9px; color:#E8EDF4; font-size:12px; font-weight:600;"
        "  padding:6px 12px; }"
        "#longCapBar QToolButton:hover { background:#303644; }"
        "#longCapBar QToolButton:pressed { background:#3B4356; }"
        "#longCapBar QToolButton:checked { background:%1; border-color:%2; }"
        "#longCapBar QToolButton:disabled { color:#5C6675; border-color:#333A47; }"
        "#longCapBar QToolButton#finishBtn { background:%1; border-color:%2; }"
        "#longCapBar QToolButton#finishBtn:hover { background:%3; }"
        "#longCapBar QToolButton#cancelBtn:hover { background:#B23A3A; border-color:#C94F4F; }")
                      .arg(lcAccent.name(), lcAccent.lighter(130).name(),
                           lcAccent.lighter(112).name()));

    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(10, 10, 10, 10);
    row->setSpacing(10);

    m_preview = new QLabel(this);
    m_preview->setFixedSize(64, 128);
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setStyleSheet(QStringLiteral(
        "background:#171A21; border:1px solid #39404F; border-radius:8px; color:#5C6675;"));
    m_preview->setText(QStringLiteral("预览"));
    row->addWidget(m_preview);

    auto* col = new QVBoxLayout();
    col->setSpacing(8);
    auto* title = new QLabel(QStringLiteral("长截图"), this);
    title->setStyleSheet(QStringLiteral("font-size:14px; font-weight:700;"));
    col->addWidget(title);
    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("status"));
    m_status->setWordWrap(true);
    m_status->setFixedWidth(210);
    col->addWidget(m_status);
    col->addStretch(1);

    auto* btnRow = new QHBoxLayout();
    btnRow->setSpacing(6);
    auto mkBtn = [this](const QString& text, const QString& tip) {
        auto* b = new QToolButton(this);
        b->setText(text);
        b->setToolTip(tip);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        return b;
    };
    m_autoBtn = mkBtn(QStringLiteral("自动滚动"),
                      QStringLiteral("由程序代滚目标窗口并连续拼接；再点一次暂停"));
    m_autoBtn->setCheckable(true);
    m_autoBtn->setEnabled(m_autoSupported);
    if (!m_autoSupported)
        m_autoBtn->setToolTip(isWayland()
            ? QStringLiteral("Wayland 协议不允许注入滚轮，请手动滚动")
            : QStringLiteral("当前环境不支持注入滚轮（缺 libXtst），请手动滚动"));
    connect(m_autoBtn, &QToolButton::toggled, this, &LongCaptureSession::setAutoScrolling);
    auto* finishBtn = mkBtn(QStringLiteral("完成"), QStringLiteral("结束并生成长图"));
    finishBtn->setObjectName(QStringLiteral("finishBtn"));
    connect(finishBtn, &QToolButton::clicked, this, &LongCaptureSession::finish);
    auto* cancelBtn = mkBtn(QStringLiteral("取消"), QStringLiteral("放弃本次长截图"));
    cancelBtn->setObjectName(QStringLiteral("cancelBtn"));
    connect(cancelBtn, &QToolButton::clicked, this, &LongCaptureSession::cancel);
    btnRow->addWidget(m_autoBtn);
    btnRow->addWidget(finishBtn);
    btnRow->addWidget(cancelBtn);
    col->addLayout(btnRow);
    row->addLayout(col);

    adjustSize();
    updateStatus();
}

void LongCaptureSession::placeBar()
{
    if (!m_screen)
        return;
    const QRect avail = m_screen->availableGeometry();
    const QSize sz = size();
    // 优先选区右侧，其次左侧、下方、上方；都不行就贴选区右下角内侧
    const QPoint candidates[] = {
        {m_selection.right() + 14, m_selection.top()},
        {m_selection.left() - sz.width() - 14, m_selection.top()},
        {m_selection.left(), m_selection.bottom() + 14},
        {m_selection.left(), m_selection.top() - sz.height() - 14},
        {m_selection.right() - sz.width() - 10, m_selection.bottom() - sz.height() - 10},
    };
    for (const QPoint& c : candidates) {
        if (avail.contains(QRect(c, sz))) {
            move(c);
            return;
        }
    }
    move(qBound(avail.left(), candidates[4].x(), qMax(avail.left(), avail.right() - sz.width())),
         qBound(avail.top(), candidates[4].y(), qMax(avail.top(), avail.bottom() - sz.height())));
}

QImage LongCaptureSession::grabSelection()
{
    if (!m_screen || m_selection.isEmpty())
        return {};
    // 控制条压住选区时先藏起来再抓（边框画在选区外，不受影响）
    const bool barOverlaps = geometry().intersects(m_selection) && isVisible();
    if (barOverlaps) {
        hide();
        QCoreApplication::processEvents();
    }
    const QPixmap shot = m_screen->grabWindow(0);
    if (barOverlaps)
        show();
    if (shot.isNull())
        return {};
    QImage img = shot.toImage();
    img.setDevicePixelRatio(1.0);
    const QRect rel = m_selection.translated(-m_screen->geometry().topLeft());
    const int x1 = qFloor(rel.x() * m_dpr);
    const int y1 = qFloor(rel.y() * m_dpr);
    const int x2 = qCeil((rel.x() + rel.width()) * m_dpr);
    const int y2 = qCeil((rel.y() + rel.height()) * m_dpr);
    const QRect phys = QRect(x1, y1, x2 - x1, y2 - y1).intersected(img.rect());
    if (phys.isEmpty())
        return {};
    return img.copy(phys);
}

LongStitcher::AddResult LongCaptureSession::captureOnce()
{
    const QImage frame = grabSelection();
    if (frame.isNull()) {
        updateStatus(isWayland() ? QStringLiteral("Wayland 下抓屏被系统限制，无法长截图")
                                 : QStringLiteral("抓屏失败，请重试或取消"));
        return LongStitcher::AddResult::RejectedInvalid;
    }
    const auto result = m_stitcher.addFrame(frame);
    switch (result) {
    case LongStitcher::AddResult::FirstFrame:
        updateStatus(QStringLiteral("已抓首帧，向下滚动目标窗口继续拼接"));
        updatePreview();
        break;
    case LongStitcher::AddResult::Appended:
    case LongStitcher::AddResult::Merged:
        updateStatus();
        updatePreview();
        break;
    case LongStitcher::AddResult::NoChange:
        break; // 手动模式下静默等待用户滚动
    case LongStitcher::AddResult::RejectedNoOverlap:
        updateStatus(QStringLiteral("这一帧没对上（滚太快？），放慢滚动继续"));
        break;
    case LongStitcher::AddResult::RejectedInvalid:
        updateStatus(QStringLiteral("已达长图高度上限，请点完成"));
        break;
    }
    return result;
}

void LongCaptureSession::updateStatus(const QString& extra)
{
    if (!m_status)
        return;
    QString base;
    if (m_stitcher.frameCount() > 0) {
        base = QStringLiteral("已拼 %1 帧 · %2×%3")
                   .arg(m_stitcher.frameCount())
                   .arg(m_stitcher.width())
                   .arg(m_stitcher.totalHeight());
    } else {
        base = QStringLiteral("等待首帧…");
    }
    m_status->setText(extra.isEmpty() ? base : base + QStringLiteral("\n") + extra);
}

void LongCaptureSession::updatePreview()
{
    const QImage img = m_stitcher.stitched();
    if (img.isNull() || !m_preview)
        return;
    // 按预览宽缩放后取底部一段（最新拼入的内容），长图不至于缩成一条线
    QImage scaled = img.scaledToWidth(m_preview->width() - 4, Qt::SmoothTransformation);
    if (scaled.height() > m_preview->height() - 4)
        scaled = scaled.copy(0, scaled.height() - (m_preview->height() - 4),
                             scaled.width(), m_preview->height() - 4);
    m_preview->setPixmap(QPixmap::fromImage(scaled));
}

bool LongCaptureSession::sendScroll()
{
    const QPoint center = m_selection.center();
#if defined(Q_OS_WIN)
    // 滚轮投递给光标下窗口：先把光标移到选区中心（Qt 处理 DPI 坐标换算）
    QCursor::setPos(center);
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dwFlags = MOUSEEVENTF_WHEEL;
    input.mi.mouseData = static_cast<DWORD>(m_scrollDelta);
    return SendInput(1, &input, sizeof(INPUT)) == 1;
#elif defined(Q_OS_MACOS)
    // CGEvent 滚轮：需「辅助功能」授权，未授权时系统静默丢弃事件。
    // delta 符号与 Windows 一致（负 = 向下滚），40 单位 ≈ 1 行。
    CGWarpMouseCursorPosition(CGPointMake(center.x(), center.y()));
    const int lines = qMax(1, std::abs(m_scrollDelta) / 40) * (m_scrollDelta < 0 ? -1 : 1);
    CGEventRef ev = CGEventCreateScrollWheelEvent(nullptr, kCGScrollEventUnitLine, 1, lines);
    if (!ev)
        return false;
    CGEventPost(kCGHIDEventTap, ev);
    CFRelease(ev);
    return true;
#elif defined(Q_OS_LINUX) && defined(SNAPTRANS_HAVE_XTEST)
    auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    Display* display = x11 ? x11->display() : nullptr;
    if (!display)
        return false;
    QCursor::setPos(center);
    const unsigned button = m_scrollDelta < 0 ? 5 : 4; // 5=向下滚 4=向上滚
    const int clicks = qMax(1, std::abs(m_scrollDelta) / 120);
    for (int i = 0; i < clicks; ++i) {
        XTestFakeButtonEvent(display, button, True, CurrentTime);
        XTestFakeButtonEvent(display, button, False, CurrentTime);
    }
    XFlush(display);
    return true;
#else
    Q_UNUSED(center);
    return false; // Wayland / 无 XTest：协议或环境不允许注入
#endif
}

void LongCaptureSession::setAutoScrolling(bool on)
{
    if (m_done)
        return;
    if (on && !m_autoSupported) {
        updateStatus(QStringLiteral("当前环境不支持自动滚动，请手动滚动"));
        if (m_autoBtn) {
            const QSignalBlocker block(m_autoBtn);
            m_autoBtn->setChecked(false);
        }
        return;
    }
    m_autoScroll = on;
    ++m_autoGeneration; // 作废旧的自动滚动链
    if (m_autoBtn && m_autoBtn->isChecked() != on) {
        const QSignalBlocker block(m_autoBtn); // 防 toggled 递归触发双链
        m_autoBtn->setChecked(on);
    }
    m_noChangeStreak = 0;
    if (on) {
        if (m_grabTimer)
            m_grabTimer->stop();
        updateStatus(QStringLiteral("自动滚动中…"));
        scheduleAutoStep();
    } else {
        updateStatus(QStringLiteral("已暂停自动滚动，可手动滚动或点完成"));
        if (m_grabTimer && !m_done)
            m_grabTimer->start();
    }
}

void LongCaptureSession::scheduleAutoStep()
{
    if (!m_autoScroll || m_done)
        return;
    if (!sendScroll()) {
        setAutoScrolling(false);
        updateStatus(QStringLiteral("自动滚动注入失败（权限？），请手动滚动"));
        return;
    }
    // 等滚动动画落定再抓帧；抓完按结果决定继续/到底/出错
    const int gen = m_autoGeneration;
    QTimer::singleShot(450, this, [this, gen] {
        if (!m_autoScroll || m_done || gen != m_autoGeneration)
            return;
        const auto result = captureOnce();
        if (result == LongStitcher::AddResult::NoChange) {
            if (++m_noChangeStreak >= 2) {
                setAutoScrolling(false);
                updateStatus(QStringLiteral("已滚到底部，点完成生成长图"));
                return;
            }
        } else if (result == LongStitcher::AddResult::RejectedNoOverlap
                   || result == LongStitcher::AddResult::RejectedInvalid) {
            setAutoScrolling(false); // 状态文案已由 captureOnce 给出
            return;
        } else {
            m_noChangeStreak = 0;
        }
        scheduleAutoStep();
    });
}

void LongCaptureSession::teardown()
{
    if (m_grabTimer)
        m_grabTimer->stop();
    m_autoScroll = false;
    if (m_border) {
        m_border->hide();
        m_border->deleteLater();
        m_border = nullptr;
    }
}

void LongCaptureSession::finish()
{
    if (m_done)
        return;
    if (m_stitcher.frameCount() == 0)
        captureOnce(); // 还没抓到帧时补抓一帧
    if (m_stitcher.frameCount() == 0) {
        updateStatus(QStringLiteral("还没有抓到画面，无法完成"));
        return;
    }
    m_done = true;
    const QImage img = m_stitcher.stitched();
    teardown();
    emit finished(img);
    close();
    deleteLater();
}

void LongCaptureSession::cancel()
{
    if (m_done)
        return;
    m_done = true;
    teardown();
    emit cancelled();
    close();
    deleteLater();
}

void LongCaptureSession::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(0x39, 0x40, 0x4F), 1));
    p.setBrush(QColor(0x20, 0x24, 0x2E));
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 14, 14);
}

void LongCaptureSession::keyPressEvent(QKeyEvent* ev)
{
    // 控制条不抢焦点，Esc 仅在用户点过控制条后有效；取消按钮始终可用。
    if (ev->key() == Qt::Key_Escape)
        cancel();
    else if (ev->key() == Qt::Key_Return || ev->key() == Qt::Key_Enter)
        finish();
    else
        QWidget::keyPressEvent(ev);
}

void LongCaptureSession::closeEvent(QCloseEvent* ev)
{
    if (!m_done) { // 被系统关闭等同取消
        m_done = true;
        teardown();
        emit cancelled();
        deleteLater();
    }
    QWidget::closeEvent(ev);
}

void LongCaptureSession::mousePressEvent(QMouseEvent* ev)
{
    if (ev->button() == Qt::LeftButton) {
        m_dragging = true;
        m_dragOffset = ev->globalPosition().toPoint() - frameGeometry().topLeft();
    }
}

void LongCaptureSession::mouseMoveEvent(QMouseEvent* ev)
{
    if (m_dragging && (ev->buttons() & Qt::LeftButton))
        move(ev->globalPosition().toPoint() - m_dragOffset);
}
