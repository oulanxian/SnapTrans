#include "captureoverlay.h"

#include "appsettings.h"
#include "colorpicker.h"
#include "qrdecode.h"
#include "uistyle.h"

#include <QBuffer>
#include <QButtonGroup>
#include <QClipboard>
#include <QColorDialog>
#include <QCursor>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QDir>
#include <QGraphicsDropShadowEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImageWriter>
#include <QLabel>
#include <QListWidget>
#include <QLineEdit>
#include <QMargins>
#include <QPrintDialog>
#include <QPrinter>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QScreen>
#include <QStyle>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#include <uiautomation.h>
#endif

#include <cmath>
#include <initializer_list>
#include <utility>

namespace {
// B 浅色现代扁平：选区边框/手柄/图标点缀统一蓝 #2F7CF6
// （与 OCR 胶囊、选中浅蓝胶囊同色系，不随旧强调色主题漂移）
QColor overlayAccent()
{
    return QColor(0x2F, 0x7C, 0xF6);
}

QColor iconAccent()
{
    return QColor(0x2F, 0x7C, 0xF6);
}


// 手柄方位索引：0 左上 1 顶中 2 右上 3 右中 4 右下 5 底中 6 左下 7 左中
QList<QPoint> handlePoints(const QRect& r)
{
    return {
        r.topLeft(), QPoint(r.center().x(), r.top()), r.topRight(),
        QPoint(r.right(), r.center().y()), r.bottomRight(),
        QPoint(r.center().x(), r.bottom()), r.bottomLeft(),
        QPoint(r.left(), r.center().y()),
    };
}

CaptureOverlay::AnnoItem translatedItem(const CaptureOverlay::AnnoItem& a, const QPoint& d)
{
    CaptureOverlay::AnnoItem r = a;
    r.rect.translate(d);
    r.p1 += d;
    r.p2 += d;
    r.textPos += d;
    for (QPoint& pt : r.points)
        pt += d;
    r.mosaicCache = QImage();
    r.mosaicCacheRect = QRect();
    return r;
}

// 点到线段的距离（标注精确命中用）
qreal distToSegment(const QPointF& p, const QPointF& a, const QPointF& b)
{
    const QPointF ab = b - a;
    const qreal len2 = QPointF::dotProduct(ab, ab);
    if (len2 <= 0)
        return QLineF(p, a).length();
    const qreal t = qBound(0.0, QPointF::dotProduct(p - a, ab) / len2, 1.0);
    return QLineF(p, a + ab * t).length();
}

// 上次截图选区记忆（全局逻辑坐标）：Tab 恢复。跨会话保留于进程内。
QRect g_lastSelGlobal;
bool g_hasLastSel = false;

#ifdef Q_OS_WIN
struct EnumWindowCtx {
    POINT pt{};
    DWORD selfPid = 0;
    HWND found = nullptr;
    RECT foundRect{};
};

// EnumWindows 按 Z 序（自上而下）枚举顶层窗口：取第一个包含光标点的
// 可见、未最小化、未 cloaked、非本进程窗口。不能用 WindowFromPoint，
// 全屏 overlay 自己盖在最上面，命中的必然是自己。
BOOL CALLBACK enumWindowProc(HWND hwnd, LPARAM lParam)
{
    auto* ctx = reinterpret_cast<EnumWindowCtx*>(lParam);
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd))
        return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == ctx->selfPid)
        return TRUE;
    // 点击穿透的悬浮窗不遮挡下层窗口，跳过
    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (ex & WS_EX_TRANSPARENT)
        return TRUE;
    RECT r{};
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r)))) {
        if (!GetWindowRect(hwnd, &r))
            return TRUE;
    }
    if (ctx->pt.x < r.left || ctx->pt.x >= r.right
        || ctx->pt.y < r.top || ctx->pt.y >= r.bottom)
        return TRUE;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))
        && cloaked)
        return TRUE; // cloaked（如其他虚拟桌面）继续找下层
    ctx->found = hwnd;
    ctx->foundRect = r;
    return FALSE; // 已找到最上层命中窗口，停止枚举
}
#endif // Q_OS_WIN

// 箭头头部：tip 为尖端，dir 为单位方向向量（指向 tip 外侧）
void paintArrowHead(QPainter& p, const QPointF& tip, const QPointF& dir, qreal size)
{
    const QPointF perp(dir.y(), -dir.x());
    QPolygonF tri{ tip,
                   tip - dir * size + perp * size * 0.45,
                   tip - dir * size - perp * size * 0.45 };
    p.save();
    p.setPen(Qt::NoPen);
    p.drawPolygon(tri);
    p.restore();
}

// ---- 工具栏图标整套重设计（2026-12-22 用户审计后） ----
// 设计语言：24×24 网格、2.0px 线宽、圆角端点/拐角、单色线条（ink）
// + 至多一处蓝点缀；白胶囊墨色线，选中浅蓝胶囊上改蓝线。
// 语义优先：贴图=图钉、OCR=扫描框+文字行、翻译=A/文双气泡、
// 马赛克=像素格、荧光笔=记号笔+色带。多档分辨率输出保证 22px 不糊。
enum IconId {
    IcSelect, IcRect, IcEllipse, IcLine, IcArrow, IcArrowBoth, IcPen, IcHighlight,
    IcMosaic, IcText, IcCopy, IcSave, IcPin, IcOcr, IcTranslate, IcClose, IcUndo, IcRedo,
    IcLongCapture, IcQr, IcDropper, IcNumber, IcEraser, IcRatio, IcPrint, IcRecord,
    IcSprite,
};

const QColor kIconInk(0x2A, 0x2F, 0x36); // B 图标墨色
// 点缀色见 iconAccent()：B 蓝 #2F7CF6

// 在 24×24 坐标系内绘制单个图标；ink 为主线条色。
// 2026-12-24 图标定版：24 网格 / 2.0 线宽 / 圆角端点，字形撑满格子；
// 取色=放大镜+色点、长截图=拉伸选区框、贴图=双卡错叠+图钉、
// 翻译=双语言方块（用户 2323 选定），其余按定版陈列逐枚对应。
void paintToolIcon(QPainter& p, IconId id, const QColor& ink)
{
    // 白图标（OCR/翻译胶囊）点缀同步白，否则蓝点在蓝/绿底上发脏
    const QColor accent = (ink == QColor(Qt::white)) ? ink : iconAccent();
    auto penFor = [](const QColor& c, qreal w) {
        QPen pen(c, w, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        return pen;
    };
    p.setPen(penFor(ink, 2.0));
    p.setBrush(Qt::NoBrush);
    auto line = [&](std::initializer_list<QPointF> pts, const QColor& c = QColor(), qreal w = 2.0) {
        p.save();
        p.setPen(penFor(c.isValid() ? c : ink, w));
        p.setBrush(Qt::NoBrush);
        QPainterPath path;
        bool first = true;
        for (const QPointF& pt : pts) {
            if (first) { path.moveTo(pt); first = false; }
            else path.lineTo(pt);
        }
        p.drawPath(path);
        p.restore();
    };
    auto poly = [&](std::initializer_list<QPointF> pts, bool fill = false, const QColor& c = QColor()) {
        p.save();
        QPainterPath path;
        bool first = true;
        for (const QPointF& pt : pts) {
            if (first) { path.moveTo(pt); first = false; }
            else path.lineTo(pt);
        }
        path.closeSubpath();
        if (fill) {
            p.setPen(Qt::NoPen);
            p.setBrush(c.isValid() ? c : ink);
            p.drawPath(path);
        } else {
            p.setPen(penFor(c.isValid() ? c : ink, 2.0));
            p.setBrush(Qt::NoBrush);
            p.drawPath(path);
        }
        p.restore();
    };
    auto rrect = [&](const QRectF& r, qreal rad, bool fill = false, const QColor& c = QColor()) {
        p.save();
        if (fill) {
            p.setPen(Qt::NoPen);
            p.setBrush(c.isValid() ? c : ink);
        } else {
            p.setPen(penFor(c.isValid() ? c : ink, 2.0));
            p.setBrush(Qt::NoBrush);
        }
        p.drawRoundedRect(r, rad, rad);
        p.restore();
    };
    auto ell = [&](const QRectF& r, bool fill = false, const QColor& c = QColor(), qreal w = 2.0) {
        p.save();
        if (fill) {
            p.setPen(Qt::NoPen);
            p.setBrush(c.isValid() ? c : ink);
        } else {
            p.setPen(penFor(c.isValid() ? c : ink, w));
            p.setBrush(Qt::NoBrush);
        }
        p.drawEllipse(r);
        p.restore();
    };
    auto dot = [&](const QPointF& c, qreal r, const QColor& col = QColor()) {
        ell(QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r), true, col.isValid() ? col : ink);
    };

    switch (id) {
    case IcSelect:
        poly({{6, 3}, {6, 19}, {10.2, 15.2}, {12.6, 20.6}, {15.2, 19.4}, {12.7, 14.2}, {18, 14}}, true);
        break;
    case IcRect:
        rrect(QRectF(3.5, 5.5, 17, 13), 2);
        break;
    case IcEllipse:
        ell(QRectF(3.5, 5, 17, 14));
        break;
    case IcLine:
        line({{5.5, 18.5}, {18.5, 5.5}});
        dot(QPointF(5.5, 18.5), 1.6);
        dot(QPointF(18.5, 5.5), 1.6);
        break;
    case IcArrow:
        line({{5, 19}, {18, 6}});
        line({{10, 5}, {19, 5}, {19, 14}});
        break;
    case IcArrowBoth:
        line({{7, 17}, {17, 7}});
        line({{11, 4.5}, {19.5, 4.5}, {19.5, 13}});
        line({{13, 19.5}, {4.5, 19.5}, {4.5, 11}});
        break;
    case IcPen:
        poly({{15.5, 3.5}, {20.5, 8.5}, {10, 19}, {4.5, 20.5}, {6, 15}});
        line({{13, 6}, {18, 11}});
        break;
    case IcHighlight:
        poly({{14.5, 3.5}, {20.5, 9.5}, {11, 19}, {5.5, 18.5}, {5, 13}});
        line({{12.5, 5.5}, {18.5, 11.5}});
        line({{4, 21.5}, {13, 21.5}}, accent, 3.2);
        break;
    case IcMosaic: {
        const int alpha[9] = {255, 110, 255, 110, 255, 110, 255, 110, 255};
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) {
                QColor col = (r == 1 && c == 1) ? accent : ink;
                if (!(r == 1 && c == 1))
                    col.setAlpha(alpha[r * 3 + c] * ink.alpha() / 255);
                const qreal x = 3.8 + c * 5.9, y = 3.8 + r * 5.9;
                rrect(QRectF(x, y, 4.7, 4.7), 1.1, true, col);
            }
        }
        break;
    }
    case IcText:
        line({{5, 5.5}, {19, 5.5}}, QColor(), 2.3);
        line({{12, 5.5}, {12, 19}}, QColor(), 2.3);
        break;
    case IcNumber:
        ell(QRectF(4, 4, 16, 16), true, accent);
        line({{9.5, 9}, {12, 7.5}, {12, 17}}, QColor(Qt::white), 2.1);
        line({{9, 17}, {15, 17}}, QColor(Qt::white), 2.1);
        break;
    case IcEraser:
        poly({{14, 3.5}, {20.5, 10}, {13, 19.5}, {4, 19.5}, {4, 13}});
        line({{9.5, 9}, {16, 17}});
        line({{3.5, 21.5}, {20.5, 21.5}});
        break;
    case IcRatio:
        rrect(QRectF(4, 4, 16, 16), 2.5);
        line({{4, 20}, {20, 4}}, accent);
        dot(QPointF(20, 4), 1.8, accent);
        break;
    case IcPrint:
        line({{7, 8}, {7, 3.5}, {17, 3.5}, {17, 8}});
        rrect(QRectF(3.5, 8, 17, 8), 2);
        rrect(QRectF(7, 13.5, 10, 7), 1);
        dot(QPointF(17.3, 11), 1.1, accent);
        break;
    case IcRecord:
        rrect(QRectF(3.5, 5.5, 17, 13), 3);
        dot(QPointF(12, 12), 3.6, accent);
        break;
    case IcCopy:
        rrect(QRectF(9, 3.5, 11.5, 11.5), 2.5);
        rrect(QRectF(3.5, 9, 11.5, 11.5), 2.5);
        break;
    case IcSave:
        line({{12, 3.5}, {12, 14}});
        line({{7, 9.5}, {12, 14.5}, {17, 9.5}});
        line({{4, 15.5}, {4, 18.5}, {20, 18.5}, {20, 15.5}});
        break;
    case IcPin:
        // 贴图定版方案2：双卡错叠 + 右上图钉点
        rrect(QRectF(3.5, 8, 13, 12.5), 2.5);
        rrect(QRectF(7.5, 4.5, 13, 12.5), 2.5);
        line({{10.5, 13.5}, {14, 10.5}, {17.5, 13.5}});
        dot(QPointF(18.5, 6), 2.5, accent);
        break;
    case IcOcr:
        line({{8, 3.5}, {5, 3.5}, {3.5, 5}, {3.5, 8}});
        line({{16, 3.5}, {19, 3.5}, {20.5, 5}, {20.5, 8}});
        line({{20.5, 16}, {20.5, 19}, {19, 20.5}, {16, 20.5}});
        line({{8, 20.5}, {5, 20.5}, {3.5, 19}, {3.5, 16}});
        line({{7.5, 8.5}, {16.5, 8.5}});
        line({{7.5, 12}, {16.5, 12}}, accent, 2.2);
        line({{7.5, 15.5}, {13, 15.5}});
        break;
    case IcTranslate: {
        // 翻译定版方案3：双语言方块错叠 A / 文（后块强调色实心、白字）
        rrect(QRectF(3, 3.5, 11, 11), 3);
        line({{6, 11.5}, {8.5, 6.5}, {11, 11.5}});
        line({{6.9, 10}, {10.1, 10}});
        rrect(QRectF(10, 10, 11, 11), 3, true, accent);
        const QColor white(Qt::white);
        line({{13, 13.8}, {18, 13.8}}, white, 1.9);
        line({{15.5, 13.8}, {15.5, 16.6}}, white, 1.9);
        line({{13.3, 19.3}, {15.5, 17}, {17.7, 19.3}}, white, 1.9);
        break;
    }
    case IcLongCapture:
        // 长截图定版方案3：纵向拉伸选区框（虚线侧边）+ 上下箭头
        for (qreal y : {5.0, 9.5, 14.0}) {
            line({{6, y}, {6, y + 2.6}});
            line({{18, y}, {18, y + 2.6}});
        }
        line({{6, 4.2}, {18, 4.2}});
        line({{6, 19.8}, {18, 19.8}});
        line({{12, 8}, {12, 16}}, accent, 2.2);
        line({{9.6, 10.2}, {12, 7.8}, {14.4, 10.2}}, accent, 2.2);
        line({{9.6, 13.8}, {12, 16.2}, {14.4, 13.8}}, accent, 2.2);
        break;
    case IcQr:
        for (const QPointF& o : {QPointF(3.8, 3.8), QPointF(13.4, 3.8), QPointF(3.8, 13.4)}) {
            rrect(QRectF(o.x(), o.y(), 6.8, 6.8), 1.6);
            dot(QPointF(o.x() + 3.4, o.y() + 3.4), 1.7);
        }
        dot(QPointF(14.8, 14.8), 1.5, accent);
        dot(QPointF(19, 14.8), 1.5);
        dot(QPointF(14.8, 19), 1.5);
        dot(QPointF(19, 19), 1.5, accent);
        break;
    case IcDropper:
        // 取色定版方案2：放大镜 + 中心色点
        ell(QRectF(3.5, 3.5, 14, 14), false, QColor(), 2.2);
        line({{15.5, 15.5}, {21, 21}}, QColor(), 2.8);
        dot(QPointF(10.5, 10.5), 3.4, accent);
        break;
    case IcClose:
        line({{6, 6}, {18, 18}}, QColor(), 2.3);
        line({{18, 6}, {6, 18}}, QColor(), 2.3);
        break;
    case IcUndo:
        p.save();
        p.setPen(penFor(ink, 2.0));
        p.setBrush(Qt::NoBrush);
        p.drawArc(QRectF(6, 6.5, 14, 14), -180 * 16, 270 * 16);
        p.restore();
        line({{6, 6.5}, {13, 6.5}});
        line({{9.5, 3}, {5.5, 7}, {9.5, 11}});
        break;
    case IcRedo:
        p.save();
        p.setPen(penFor(ink, 2.0));
        p.setBrush(Qt::NoBrush);
        p.drawArc(QRectF(4, 6.5, 14, 14), 90 * 16, 270 * 16);
        p.restore();
        line({{11, 6.5}, {18, 6.5}});
        line({{14.5, 3}, {18.5, 7}, {14.5, 11}});
        break;
    case IcSprite:
        // 精灵钮：圆脸 + 龙角 + 眼睛，点开迷你轮盘
        ell(QRectF(5, 7, 14, 13));
        line({{7.5, 7.5}, {5.5, 3.5}});
        line({{16.5, 7.5}, {18.5, 3.5}});
        dot(QPointF(9.3, 13), 1.3, accent);
        dot(QPointF(14.7, 13), 1.3, accent);
        line({{10, 16.8}, {12, 18}, {14, 16.8}});
        break;
    }
}

QIcon makeIcon(IconId id, const QColor& ink = kIconInk)
{
    QIcon ic;
    // B：普通墨色、选中（On）蓝图标配浅蓝胶囊；禁用态单独降透明度，
    // 不让 Qt 自动灰化把线条糊掉。
    for (int px : {22, 44, 66, 88}) {
        QPixmap pm(px, px);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        p.scale(px / 24.0, px / 24.0);
        paintToolIcon(p, id, ink);
        p.end();
        // 选中态为浅蓝胶囊 #EAF2FE：On 态图标改 B 蓝重绘
        // （红关闭钮/白胶囊钮不 checkable，On 图不会被用到）
        QPixmap onPm(px, px);
        onPm.fill(Qt::transparent);
        {
            QPainter op(&onPm);
            op.setRenderHint(QPainter::Antialiasing);
            op.setRenderHint(QPainter::TextAntialiasing);
            op.scale(px / 24.0, px / 24.0);
            paintToolIcon(op, id, iconAccent());
        }
        ic.addPixmap(pm, QIcon::Normal, QIcon::Off);
        ic.addPixmap(onPm, QIcon::Normal, QIcon::On);
        ic.addPixmap(pm, QIcon::Active, QIcon::Off);
        ic.addPixmap(onPm, QIcon::Active, QIcon::On);
        ic.addPixmap(pm, QIcon::Selected, QIcon::Off);
        ic.addPixmap(onPm, QIcon::Selected, QIcon::On);
        QPixmap dim = pm;
        QPainter dp(&dim);
        dp.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        dp.fillRect(dim.rect(), QColor(0, 0, 0, 90));
        dp.end();
        ic.addPixmap(dim, QIcon::Disabled, QIcon::Off);
        ic.addPixmap(dim, QIcon::Disabled, QIcon::On);
    }
    return ic;
}

// OCR / 翻译带字胶囊钮：自绘对齐，不用 QToolButton 默认排版。
// 旧排版问题：图标 18px 与 12px 文字按各自盒子居中，拉丁/汉字光学
// 中心不一致，且两钮宽度 72/78 不同、内边距不一，看着没对齐。
// 这里两钮同宽、图标同尺寸、图标与文字同一条垂直中心线：
// 图标中心 = 钮高/2，文字基线 = 钮高/2 + (ascent-descent)/2。
class FeatureCapsuleButton : public QToolButton
{
public:
    FeatureCapsuleButton(const QIcon& icon, const QString& label, const QColor& bg,
                         QWidget* parent)
        : QToolButton(parent), m_label(label), m_bg(bg)
    {
        setIcon(icon);
        setFixedSize(76, 32);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::NoFocus);
        QFont f = font();
        f.setPixelSize(12);
        f.setWeight(QFont::DemiBold);
        setFont(f);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QColor bg = isDown() ? m_bg.darker(115)
                          : underMouse() ? m_bg.lighter(112)
                                         : m_bg;
        p.setPen(Qt::NoPen);
        p.setBrush(bg);
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);

        constexpr int kIconPx = 16;   // 两钮图标同尺寸
        constexpr int kGap = 6;       // 图标与文字间距一致
        const QFontMetrics fm(font());
        const int textW = fm.horizontalAdvance(m_label);
        const int totalW = kIconPx + kGap + textW;
        const qreal startX = (width() - totalW) / 2.0; // 整组居中，左右内边距相等
        const qreal cy = height() / 2.0;
        const QPixmap pm = icon().pixmap(kIconPx, kIconPx);
        p.drawPixmap(QRectF(startX, cy - kIconPx / 2.0, kIconPx, kIconPx),
                     pm, pm.rect());
        p.setFont(font());
        p.setPen(QColor(Qt::white));
        const qreal baseline = cy + (fm.ascent() - fm.descent()) / 2.0;
        p.drawText(QPointF(startX + kIconPx + kGap, baseline), m_label);
    }

private:
    QString m_label;
    QColor m_bg;
};

QIcon iconForTool(CaptureOverlay::Tool t)
{
    switch (t) {
    case CaptureOverlay::Tool::Select:    return makeIcon(IcSelect);
    case CaptureOverlay::Tool::Rect:      return makeIcon(IcRect);
    case CaptureOverlay::Tool::Ellipse:   return makeIcon(IcEllipse);
    case CaptureOverlay::Tool::Line:      return makeIcon(IcLine);
    case CaptureOverlay::Tool::Arrow:     return makeIcon(IcArrow);
    case CaptureOverlay::Tool::ArrowBoth: return makeIcon(IcArrowBoth);
    case CaptureOverlay::Tool::Pen:       return makeIcon(IcPen);
    case CaptureOverlay::Tool::Highlight: return makeIcon(IcHighlight);
    case CaptureOverlay::Tool::Mosaic:    return makeIcon(IcMosaic);
    case CaptureOverlay::Tool::Text:      return makeIcon(IcText);
    case CaptureOverlay::Tool::Number:    return makeIcon(IcNumber);
    case CaptureOverlay::Tool::Eraser:    return makeIcon(IcEraser);
    }
    return QIcon();
}

// 颜色圆点：实心圆显示当前标注颜色（用户定版，不要色轮/方块）。
// 多尺寸 pixmap 与 makeIcon 同一套画法；此前单张 DPR pixmap 在
// QToolButton 里被裁成扇形，与预览原型不一致。浅灰描边环保证
// 白/黑在深浅底上都可辨，圆点颜色随当前选中颜色变。
QIcon colorDotIcon(const QColor& c)
{
    QIcon ic;
    for (int px : {20, 40, 60, 80}) {
        QPixmap pm(px, px);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(px / 24.0, px / 24.0);
        p.setPen(QPen(QColor(0xC9, 0xD2, 0xDE), 1.2)); // 白底发丝环，红点本体保留
        p.setBrush(c);
        p.drawEllipse(QRectF(4.0, 4.0, 16.0, 16.0));
        p.end();
        ic.addPixmap(pm);
    }
    return ic;
}

// 笔宽：三档粗细梯度同图陈列，当前档强调色、其余降透明度。
// 方形多尺寸与 makeIcon 同一套画法；此前 30x22 非方 pixmap 在
// 按钮里被裁切，只剩一根线，与预览不一致。
QIcon widthIcon(int w)
{
    QIcon ic;
    for (int px : {22, 44, 66, 88}) {
        QPixmap pm(px, px);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(px / 24.0, px / 24.0);
        const qreal widths[3] = {1.8, 3.2, 5.0};
        const qreal ys[3] = {6.5, 12.0, 17.5};
        for (int i = 0; i < 3; ++i) {
            const bool cur = (w <= 2 && i == 0) || (w >= 3 && w <= 5 && i == 1)
                             || (w >= 6 && i == 2);
            QColor col = cur ? iconAccent() : kIconInk;
            if (!cur)
                col.setAlpha(120);
            QPen pen(col, widths[i]);
            pen.setCapStyle(Qt::RoundCap);
            p.setPen(pen);
            p.drawLine(QPointF(4.5, ys[i]), QPointF(19.5, ys[i]));
        }
        p.end();
        ic.addPixmap(pm);
    }
    return ic;
}

// 精灵钮头像：预览为精灵圆形头像，不是线条脸图标。
// 资源缺失时回退线条图标，不留空钮。
QIcon spriteAvatarIcon()
{
    const QPixmap src(QStringLiteral(":/sprite/sprite-idle.png"));
    if (src.isNull())
        return makeIcon(IcSprite);
    QIcon ic;
    for (int px : {24, 48, 72, 96}) {
        QPixmap pm(px, px);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        QPainterPath clip;
        clip.addEllipse(QRectF(0.5, 0.5, px - 1.0, px - 1.0));
        p.setClipPath(clip);
        // 取上半身方形区域（头+龙角），等比填满圆钮
        const int side = qMin(src.width(), src.height());
        const QRect crop((src.width() - side) / 2, 0, side, side);
        p.drawPixmap(QRect(0, 0, px, px), src, crop);
        p.setClipping(false);
        p.setPen(QPen(QColor(0xE2, 0xE7, 0xEF), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QRectF(0.5, 0.5, px - 1.0, px - 1.0));
        p.end();
        ic.addPixmap(pm);
    }
    return ic;
}

// 二级菜单与工具栏同风格：B 白卡发丝线、选中浅蓝（UiStyle 浅色菜单）
void styleDarkMenu(QMenu* menu)
{
    UiStyle::styleMenu(menu, false);
}
} // namespace

CaptureOverlay::CaptureOverlay(QScreen* screen, const AppSettings* settings, QWidget* parent)
    : QWidget(parent)
    , m_screen(screen)
    , m_settings(settings)
{
    // 构造判空：screen 为空时退到主屏；连主屏都没有时退化为空 overlay，
    // 不解引用空指针（settings 可空，保存时再判）。
    if (!m_screen)
        m_screen = QGuiApplication::primaryScreen();

    // 多屏支持：覆盖层铺满整个虚拟桌面，逐屏截图后拼接成一张大图。
    // 画布物理像素 = 各屏在虚拟桌面中的逻辑偏移 × 基准 DPR（取所有屏最大值）；
    // 同 DPR 多屏为无损整块拷贝，混合 DPR 时非基准屏做一次平滑重采样。
    // 下游（选区裁剪 / toPhysical / 放大镜 / 标注）统一按「局部逻辑坐标 × m_dpr」
    // 换算画布物理像素，与单屏时代的公式完全一致，无需逐处适配。
    const QList<QScreen*> screens = QGuiApplication::screens();
    const QRect virt = QGuiApplication::primaryScreen()->virtualGeometry();
    m_virtOrigin = virt.topLeft();
    m_dpr = 1.0;
    for (QScreen* s : screens)
        m_dpr = qMax(m_dpr, s ? s->devicePixelRatio() : 1.0);

    QImage stitched(qRound(virt.width() * m_dpr), qRound(virt.height() * m_dpr),
                    QImage::Format_ARGB32);
    {
        QPainter composer(&stitched);
        composer.setRenderHint(QPainter::SmoothPixmapTransform);
        for (QScreen* s : screens) {
            if (!s)
                continue;
            QImage part = s->grabWindow(0).toImage();
            part.setDevicePixelRatio(1.0);
            if (part.isNull())
                continue;
            const QPointF tl = QPointF(s->geometry().topLeft() - virt.topLeft()) * m_dpr;
            composer.drawImage(QRectF(tl, part.size()), part);
        }
    }
    m_shotImage = stitched;
    // QPixmap 背景需要 DPR 元数据，paintEvent 的 drawPixmap(QPoint(0,0))
    // 才能按逻辑尺寸铺满整个虚拟桌面；物理像素源的矩形仍统一取 m_shotImage。
    m_shot = QPixmap::fromImage(m_shotImage);
    m_shot.setDevicePixelRatio(m_dpr);

    if (m_screen)
        setScreen(m_screen);
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setGeometry(virt);
    setCursor(Qt::CrossCursor);
    setMouseTracking(true);

    buildToolbar();

    m_sizeLabel = new QLabel(this);
    m_sizeLabel->setObjectName(QStringLiteral("capSize"));
    m_sizeLabel->setStyleSheet(
        // 尺寸牌按 B 参考图保留黑胶囊白字（压在任意画面上都可读）
        QStringLiteral("background:#171A1F; color:#FFFFFF; border:none; border-radius:8px;"
                       "padding:4px 10px; font-size:12px; font-weight:600;"));
    m_sizeLabel->hide();

    show();
    raise();
    activateWindow();
    setFocus();
}

QRect CaptureOverlay::toPhysical(const QRect& logical) const
{
    // 左/上向下取整、右/下向上取整：覆盖选区触及的全部物理像素，
    // 避免四舍五入在边缘差 1px 把选区内像素裁掉或多带一列。
    const QRect n = logical.normalized();
    const int x1 = qFloor(n.x() * m_dpr);
    const int y1 = qFloor(n.y() * m_dpr);
    const int x2 = qCeil((n.x() + n.width()) * m_dpr);
    const int y2 = qCeil((n.y() + n.height()) * m_dpr);
    return QRect(x1, y1, x2 - x1, y2 - y1).intersected(m_shotImage.rect());
}

QPoint CaptureOverlay::clampToScreen(const QPoint& p) const
{
    return QPoint(qBound(0, p.x(), qMax(0, width() - 1)),
                  qBound(0, p.y(), qMax(0, height() - 1)));
}

QRect CaptureOverlay::clampMoveToScreen(const QRect& r) const
{
    QRect out = r;
    out.moveLeft(qBound(0, out.left(), qMax(0, width() - out.width())));
    out.moveTop(qBound(0, out.top(), qMax(0, height() - out.height())));
    return out;
}

QImage CaptureOverlay::cropSelection() const
{
    if (m_sel.isNull())
        return {};
    return m_shotImage.copy(toPhysical(m_sel));
}

QImage CaptureOverlay::finalImage() const
{
    QImage img = cropSelection();
    if (img.isNull() || m_annos.isEmpty())
        return img;
    QPainter p(&img);
    p.setRenderHint(QPainter::TextAntialiasing);
    const QRect sel = normalizedSel();
    p.scale(m_dpr, m_dpr);
    p.translate(-sel.topLeft());
    p.setClipRect(sel);
    for (const AnnoItem& a : m_annos)
        drawAnno(p, a);
    p.end();
    return img;
}

// ---------------------------------------------------------------- Win32 窗口检测
#ifdef Q_OS_WIN
// UI Automation：光标下最深可达元素的矩形（控件级检测，如按钮/输入框）。
// 静态懒初始化；COM 由 Qt GUI 线程先行初始化（STA），失败也不影响回退路径。
static bool uiaRectAt(POINT pt, RECT* out)
{
    static IUIAutomation* s_uia = [] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        IUIAutomation* uia = nullptr;
        if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER,
                                    __uuidof(IUIAutomation),
                                    reinterpret_cast<void**>(&uia))))
            uia = nullptr;
        return uia;
    }();
    if (!s_uia)
        return false;
    IUIAutomationElement* el = nullptr;
    if (FAILED(s_uia->ElementFromPoint(pt, &el)) || !el)
        return false;
    bool ok = false;
    int pid = 0;
    RECT r{};
    if (SUCCEEDED(el->get_CurrentProcessId(&pid)) && pid != int(GetCurrentProcessId())
        && SUCCEEDED(el->get_CurrentBoundingRectangle(&r))
        && r.right > r.left && r.bottom > r.top) {
        *out = r;
        ok = true;
    }
    el->Release();
    return ok;
}
#endif // Q_OS_WIN

QRect CaptureOverlay::detectWindowRect() const
{
#ifndef Q_OS_WIN
    // 非 Windows 平台暂无窗口探测实现（平台层后续统一），返回空矩形，
    // 单击时退化为不选中窗口，拖拽框选不受影响。
    return {};
#else
    POINT p{};
    if (!GetCursorPos(&p))
        return {};

    // Win32 物理像素 -> 虚拟桌面本地逻辑坐标：屏内物理点 / 该屏 DPR 即得该屏
    // 相对逻辑偏移，加该屏逻辑原点为全局逻辑，再减去虚拟桌面原点（可能为负）。
    const auto toLocal = [this](const RECT& r) -> QRect {
        QScreen* target = nullptr;
        qreal bestArea = 0.0;
        const QRectF winPhys(r.left, r.top, r.right - r.left, r.bottom - r.top);
        for (QScreen* s : QGuiApplication::screens()) {
            if (!s)
                continue;
            const qreal sd = s->devicePixelRatio();
            const QRectF physRect(QPointF(s->geometry().topLeft()) * sd,
                                  QSizeF(s->geometry().size()) * sd);
            const QRectF inter = winPhys.intersected(physRect);
            const qreal area = inter.width() * inter.height();
            if (area > bestArea) {
                bestArea = area;
                target = s;
            }
        }
        if (!target)
            return {};
        const qreal d = target->devicePixelRatio();
        const QPointF tl(r.left / d + target->geometry().left() - m_virtOrigin.x(),
                         r.top / d + target->geometry().top() - m_virtOrigin.y());
        const QPointF br(r.right / d + target->geometry().left() - m_virtOrigin.x(),
                         r.bottom / d + target->geometry().top() - m_virtOrigin.y());
        return QRectF(tl, br).toAlignedRect();
    };

    // 优先 UIA 控件级检测（光标下最深元素，比顶级窗口更贴合控件边界）；
    // 命中近乎全屏的大容器时视为无效，回退顶级窗口枚举。
    RECT uia{};
    if (uiaRectAt(p, &uia)) {
        const QRect local = toLocal(uia).intersected(rect());
        if (local.width() >= 8 && local.height() >= 8
            && local.width() * local.height() < width() * height() * 9 / 10)
            return local;
    }

    EnumWindowCtx ctx;
    ctx.pt = p;
    ctx.selfPid = GetCurrentProcessId();
    EnumWindows(&enumWindowProc, reinterpret_cast<LPARAM>(&ctx));
    if (!ctx.found)
        return {};

    HMONITOR mon = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(MONITORINFO);
    if (!GetMonitorInfo(mon, &mi))
        return {};

    const QRect out = toLocal(ctx.foundRect).intersected(rect());
    if (out.width() < 8 || out.height() < 8)
        return {};
    return out;
#endif
}

// ---------------------------------------------------------------- 工具栏
void CaptureOverlay::buildToolbar()
{
    auto* bar = new QFrame(this);
    bar->setObjectName(QStringLiteral("capToolbar"));
    // B 工具栏：白胶囊大阴影、墨色图标、悬停浅灰、选中浅蓝胶囊蓝图标；
    // OCR 蓝/翻译绿胶囊由 FeatureCapsuleButton 自绘（见下），此处 feature
    // 规则仅作兜底。关闭钮悬停浅红（图标本身红，见 items）。
    bar->setStyleSheet(QStringLiteral(
        "#capToolbar { background:#FFFFFF; border:1px solid #E6E9EF; border-radius:16px; }"
        "#capToolbar QToolButton { background:transparent; border:1px solid transparent;"
        "  border-radius:10px; color:#2A2F36; font-size:12px; font-weight:600; }"
        "#capToolbar QToolButton:hover { background:#F1F3F6; border-color:transparent; }"
        "#capToolbar QToolButton:pressed { background:#E4E9F0; }"
        "#capToolbar QToolButton:checked { background:#EAF2FE; border-color:transparent; color:#2F7CF6; }"
        "#capToolbar QToolButton:checked:hover { background:#DCEBFD; }"
        "#capToolbar QToolButton:disabled { background:transparent; border-color:transparent; }"
        "#capToolbar QToolButton[feature=\"true\"] { background:#2F7CF6; border-color:transparent;"
        "  color:#FFFFFF; padding:0 11px; border-radius:10px; }"
        "#capToolbar QToolButton[feature=\"true\"]:hover { background:#4A8DF7; border-color:transparent; }"
        "#capToolbar QToolButton[feature=\"true\"]:pressed { background:#1F6BE0; }"
        "#capToolbar QToolButton#capClose:hover { background:#FDECEC; border-color:transparent; }"
        "#capToolbar QToolButton#capClose:pressed { background:#FADDDD; }"
        "#capToolbar QToolButton[groupBtn=\"true\"] { padding-right:6px; }"
        "#capToolbar QToolButton[groupBtn=\"true\"]::menu-button {"
        "  width:14px; border:none; background:transparent; }"
        "#capToolbar QToolButton[groupBtn=\"true\"]::menu-indicator {"
        "  image:none; width:0px; height:0px; }"
        "#capToolbar QFrame[divider=\"true\"] { background:#E6E9EF; }"));
    auto* shadow = new QGraphicsDropShadowEffect(bar);
    shadow->setBlurRadius(36); // B 白胶囊大阴影
    shadow->setOffset(0, 8);
    shadow->setColor(QColor(15, 35, 70, 72));
    bar->setGraphicsEffect(shadow);
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(7, 5, 7, 5);
    row->setSpacing(2);
    const QSize kBtnSize(34, 32);
    const QSize kIconSize(18, 18);

    // 通用按钮工厂（纯图标）
    auto mk = [this, bar, &row, kBtnSize, kIconSize](const QIcon& icon, const QString& tip, bool checkable) {
        auto* b = new QToolButton(bar);
        b->setIcon(icon);
        b->setIconSize(kIconSize);
        b->setFixedSize(kBtnSize);
        b->setToolTip(tip);
        b->setCursor(Qt::PointingHandCursor);
        b->setCheckable(checkable);
        b->setFocusPolicy(Qt::NoFocus); // 不抢 overlay 焦点，Esc/快捷键始终有效
        row->addWidget(b);
        return b;
    };
    auto divider = [bar, &row]() {
        row->addSpacing(3);
        auto* d = new QFrame(bar);
        d->setProperty("divider", true);
        d->setFixedSize(1, 22);
        row->addWidget(d);
        row->addSpacing(3);
    };
    // 分组按钮（主键=上次子工具，右侧小箭头展开二级菜单）
    auto mkGroup = [this, bar, &row, kBtnSize, kIconSize](QToolButton** btn, const QString& tip) {
        auto* b = new QToolButton(bar);
        b->setIconSize(kIconSize);
        b->setFixedSize(kBtnSize.width() + 8, kBtnSize.height());
        b->setToolTip(tip);
        b->setCursor(Qt::PointingHandCursor);
        b->setCheckable(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setPopupMode(QToolButton::MenuButtonPopup);
        b->setProperty("groupBtn", true);
        row->addWidget(b);
        *btn = b;
    };

    // ---- 工具 ----
    m_selectBtn = mk(iconForTool(Tool::Select),
                     QStringLiteral("选择：调整选区 / 移动、删除标注 (Del)"), true);
    m_selectBtn->setChecked(true);
    connect(m_selectBtn, &QToolButton::clicked, this, [this] { setTool(Tool::Select); });

    mkGroup(&m_shapeBtn, QStringLiteral("图形：矩形 / 椭圆"));
    {
        auto* menu = new QMenu(m_shapeBtn);
        styleDarkMenu(menu);
        for (const auto& [t, name] : std::initializer_list<std::pair<Tool, const char*>>{
                 {Tool::Rect, "矩形"}, {Tool::Ellipse, "椭圆"}}) {
            auto* act = menu->addAction(iconForTool(t), QString::fromUtf8(name));
            connect(act, &QAction::triggered, this, [this, t] { setGroupTool(t); });
        }
        m_shapeBtn->setMenu(menu);
        connect(menu, &QMenu::aboutToHide, this, [this] { setFocus(); });
        connect(m_shapeBtn, &QToolButton::clicked, this, [this] { setTool(m_groupShape); });
    }

    mkGroup(&m_lineBtn, QStringLiteral("线条：箭头 / 双箭头 / 直线"));
    {
        auto* menu = new QMenu(m_lineBtn);
        styleDarkMenu(menu);
        for (const auto& [t, name] : std::initializer_list<std::pair<Tool, const char*>>{
                 {Tool::Arrow, "箭头"}, {Tool::ArrowBoth, "双箭头"}, {Tool::Line, "直线"}}) {
            auto* act = menu->addAction(iconForTool(t), QString::fromUtf8(name));
            connect(act, &QAction::triggered, this, [this, t] { setGroupTool(t); });
        }
        m_lineBtn->setMenu(menu);
        connect(menu, &QMenu::aboutToHide, this, [this] { setFocus(); });
        connect(m_lineBtn, &QToolButton::clicked, this, [this] { setTool(m_groupLine); });
    }

    mkGroup(&m_penBtn, QStringLiteral("画笔：自由绘制 / 荧光笔"));
    {
        auto* menu = new QMenu(m_penBtn);
        styleDarkMenu(menu);
        for (const auto& [t, name] : std::initializer_list<std::pair<Tool, const char*>>{
                 {Tool::Pen, "画笔"}, {Tool::Highlight, "荧光笔"}}) {
            auto* act = menu->addAction(iconForTool(t), QString::fromUtf8(name));
            connect(act, &QAction::triggered, this, [this, t] { setGroupTool(t); });
        }
        m_penBtn->setMenu(menu);
        connect(menu, &QMenu::aboutToHide, this, [this] { setFocus(); });
        connect(m_penBtn, &QToolButton::clicked, this, [this] { setTool(m_groupPen); });
    }

    m_mosaicBtn = mk(iconForTool(Tool::Mosaic), QStringLiteral("马赛克：拖拽区域打码"), true);
    connect(m_mosaicBtn, &QToolButton::clicked, this, [this] { setTool(Tool::Mosaic); });

    m_textBtn = mk(iconForTool(Tool::Text), QStringLiteral("文字：点击位置输入"), true);
    connect(m_textBtn, &QToolButton::clicked, this, [this] { setTool(Tool::Text); });

    m_numberBtn = mk(iconForTool(Tool::Number),
                     QStringLiteral("步骤编号：点击放置 ①②③…（连续点击自动递增）"), true);
    connect(m_numberBtn, &QToolButton::clicked, this, [this] { setTool(Tool::Number); });

    m_eraserBtn = mk(iconForTool(Tool::Eraser),
                     QStringLiteral("橡皮擦：点击 / 拖过标注即删除"), true);
    connect(m_eraserBtn, &QToolButton::clicked, this, [this] { setTool(Tool::Eraser); });

    // 比例 / 尺寸锁定（分组菜单：自由、常用比例、锁定当前尺寸）
    m_ratioBtn = new QToolButton(bar);
    m_ratioBtn->setIcon(makeIcon(IcRatio));
    m_ratioBtn->setIconSize(kIconSize);
    m_ratioBtn->setFixedSize(kBtnSize.width() + 8, kBtnSize.height());
    m_ratioBtn->setToolTip(QStringLiteral("选区比例：锁定宽高比 / 固定尺寸"));
    m_ratioBtn->setCursor(Qt::PointingHandCursor);
    m_ratioBtn->setFocusPolicy(Qt::NoFocus);
    m_ratioBtn->setPopupMode(QToolButton::InstantPopup);
    // 比例已拆到精灵迷你轮盘（buildMiniWheel 里重新挂载），不在工具栏占位
    {
        auto* menu = new QMenu(m_ratioBtn);
        styleDarkMenu(menu);
        const std::pair<qreal, const char*> ratios[] = {
            {0.0, "自由"}, {1.0, "1:1 正方形"}, {4.0 / 3.0, "4:3"}, {16.0 / 9.0, "16:9"},
            {9.0 / 16.0, "9:16 竖屏"},
        };
        for (const auto& [r, name] : ratios) {
            auto* act = menu->addAction(QString::fromUtf8(name));
            act->setCheckable(true);
            act->setChecked(m_aspect == r && !m_lockSize.isValid());
            connect(act, &QAction::triggered, this, [this, act, r] {
                m_aspect = r;
                m_lockSize = QSize();
                if (QMenu* m = m_ratioBtn->menu())
                    for (QAction* a : m->actions())
                        if (a->isCheckable())
                            a->setChecked(a == act);
            });
        }
        menu->addSeparator();
        auto* lockSize = menu->addAction(QStringLiteral("锁定当前尺寸"));
        lockSize->setCheckable(true);
        connect(lockSize, &QAction::triggered, this, [this, lockSize] {
            const QRect sel = normalizedSel();
            m_lockSize = (sel.width() > 8 && sel.height() > 8)
                             ? QSize(sel.width(), sel.height()) : QSize();
            m_aspect = 0.0;
            if (QMenu* m = m_ratioBtn->menu())
                for (QAction* a : m->actions())
                    if (a->isCheckable())
                        a->setChecked(a == lockSize);
        });
        m_ratioBtn->setMenu(menu);
        connect(menu, &QMenu::aboutToHide, this, [this] { setFocus(); });
    }
    m_ratioBtn->hide(); // 迷你轮盘建成后 reparent 过去再显示

    // ---- 颜色 ----
    m_colorBtn = new QToolButton(bar);
    m_colorBtn->setToolTip(QStringLiteral("颜色（含自定义）"));
    m_colorBtn->setCursor(Qt::PointingHandCursor);
    m_colorBtn->setFixedSize(kBtnSize.width() + 8, kBtnSize.height());
    m_colorBtn->setFocusPolicy(Qt::NoFocus);
    m_colorBtn->setPopupMode(QToolButton::InstantPopup);
    m_colorBtn->setProperty("groupBtn", true);
    {
        auto* menu = new QMenu(m_colorBtn);
        styleDarkMenu(menu);
        const QColor colors[] = {
            {255, 59, 48}, {255, 149, 0}, {255, 204, 0}, {52, 199, 89},
            {0, 122, 255}, {88, 86, 214}, {255, 255, 255}, {0, 0, 0},
        };
        for (const QColor& c : colors) {
            auto* act = menu->addAction(colorDotIcon(c), c.name());
            act->setCheckable(true);
            act->setChecked(c == m_annoColor);
            connect(act, &QAction::triggered, this, [this, act, c] {
                m_annoColor = c;
                if (QMenu* m = m_colorBtn->menu()) {
                    for (QAction* a : m->actions())
                        if (a->isCheckable())
                            a->setChecked(a == act);
                }
                updateColorButton();
            });
        }
        menu->addSeparator();
        auto* custom = menu->addAction(QStringLiteral("自定义颜色…"));
        connect(custom, &QAction::triggered, this, [this] {
            const QColor c = QColorDialog::getColor(m_annoColor, this, QStringLiteral("自定义颜色"));
            if (c.isValid()) {
                m_annoColor = c;
                if (QMenu* m = m_colorBtn->menu()) {
                    for (QAction* a : m->actions())
                        if (a->isCheckable())
                            a->setChecked(false);
                }
                updateColorButton();
            }
            setFocus();
        });
        m_colorBtn->setMenu(menu);
        connect(menu, &QMenu::aboutToHide, this, [this] { setFocus(); });
    }
    row->addWidget(m_colorBtn);

    // ---- 粗细 ----
    m_widthBtn = new QToolButton(bar);
    m_widthBtn->setToolTip(QStringLiteral("笔宽 / 字号"));
    m_widthBtn->setCursor(Qt::PointingHandCursor);
    m_widthBtn->setFixedSize(kBtnSize.width() + 8, kBtnSize.height());
    m_widthBtn->setFocusPolicy(Qt::NoFocus);
    m_widthBtn->setPopupMode(QToolButton::InstantPopup);
    m_widthBtn->setProperty("groupBtn", true);
    {
        auto* menu = new QMenu(m_widthBtn);
        styleDarkMenu(menu);
        const std::pair<int, const char*> ws[] = {
            {2, "细 (2px)"}, {4, "中 (4px)"}, {6, "粗 (6px)"}, {8, "特粗 (8px)"},
        };
        for (const auto& [w, name] : ws) {
            auto* act = menu->addAction(widthIcon(w), QString::fromUtf8(name));
            act->setCheckable(true);
            act->setChecked(w == m_annoWidth);
            connect(act, &QAction::triggered, this, [this, act, w] {
                m_annoWidth = w;
                m_widthBtn->setIcon(widthIcon(w));
                // 普通菜单项 act->menu() 恒为 nullptr（子菜单才有），
                // 必须经按钮取菜单，否则选笔宽必崩（P0）。
                if (QMenu* m = m_widthBtn->menu()) {
                    for (QAction* a : m->actions())
                        if (a->isCheckable())
                            a->setChecked(a == act);
                }
            });
        }
        m_widthBtn->setMenu(menu);
        connect(menu, &QMenu::aboutToHide, this, [this] { setFocus(); });
        m_widthBtn->setIcon(widthIcon(m_annoWidth));
        m_widthBtn->setIconSize(QSize(22, 22));
    }
    row->addWidget(m_widthBtn);

    divider();

    m_undoBtn = mk(makeIcon(IcUndo), QStringLiteral("撤销 (Ctrl+Z)"), false);
    connect(m_undoBtn, &QToolButton::clicked, this, &CaptureOverlay::undoAnno);
    m_redoBtn = mk(makeIcon(IcRedo), QStringLiteral("重做 (Ctrl+Y)"), false);
    connect(m_redoBtn, &QToolButton::clicked, this, &CaptureOverlay::redoAnno);

    divider();

    // ---- 动作（瘦身后 19 钮）：复制 / 保存 / 贴图 | 精灵钮 | OCR / 翻译 | 取消 ----
    // 比例/打印/长截图/GIF/二维码/取色已拆到精灵轮盘（桌面双环外环 +
    // 截图中精灵钮迷你轮盘），功能不丢、快捷键与入口保留。
    struct Item {
        IconId ic; const char* tip; void (CaptureOverlay::*slot)();
        bool feature = false; bool close = false; const char* label = nullptr;
    };
    const Item items[] = {
        {IcCopy,      "复制到剪贴板（Enter / 双击）", &CaptureOverlay::onCopy },
        {IcSave,      "保存为文件（Ctrl+S）",         &CaptureOverlay::onSave },
        {IcPin,       "贴图到屏幕（Pin）",            &CaptureOverlay::onPin },
        {IcSprite,    "更多：比例 / 打印 / 长截图 / GIF / 二维码 / 取色", nullptr },
        {IcOcr,       "OCR 文字提取（识别选区文字）",  &CaptureOverlay::onOcr,       true, false, "OCR" },
        {IcTranslate, "截图翻译（识别并翻译）",        &CaptureOverlay::onTranslate, true, false, "翻译" },
        {IcClose,     "取消（Esc）",                  &CaptureOverlay::onCancel,    false, true },
    };
    int itemIdx = 0;
    for (const auto& it : items) {
        if (itemIdx == 3 || itemIdx == 4 || itemIdx == 6)
            divider();   // 基础动作、精灵钮、OCR/翻译主操作、关闭各自独立成组
        QToolButton* b = nullptr;
        if (it.feature) {
            // 带字胶囊自绘对齐（图标/文字同中心线、两钮同宽同内边距）
            // OCR 蓝胶囊 / 翻译绿胶囊，白图标白字（与审计预览一致）
            const QColor capBg = it.ic == IcOcr ? QColor(0x2F, 0x7C, 0xF6)  // OCR 蓝
                                                : QColor(0x22, 0xB5, 0x73); // 翻译绿
            b = new FeatureCapsuleButton(makeIcon(it.ic, QColor(Qt::white)),
                                         QString::fromUtf8(it.label), capBg, bar);
            b->setToolTip(QString::fromUtf8(it.tip));
            row->addWidget(b);
        } else if (it.ic == IcSprite) {
            b = mk(spriteAvatarIcon(), QString::fromUtf8(it.tip), false);
            b->setIconSize(QSize(24, 24)); // 头像圆钮（预览为精灵头像）
        } else if (it.close) {
            b = mk(makeIcon(it.ic, QColor(0xF0, 0x44, 0x38)),
                   QString::fromUtf8(it.tip), false); // 关闭钮红色（预览）
        } else {
            b = mk(makeIcon(it.ic), QString::fromUtf8(it.tip), false);
        }
        if (it.ic == IcSprite) {
            m_spriteBtn = b;
            b->setCheckable(true);
            connect(b, &QToolButton::clicked, this, &CaptureOverlay::toggleMiniWheel);
        } else if (it.slot) {
            connect(b, &QToolButton::clicked, this, it.slot);
        }
        if (it.close)
            b->setObjectName(QStringLiteral("capClose"));
        ++itemIdx;
    }

    bar->adjustSize();
    bar->hide();
    m_toolbar = bar;
    buildMiniWheel();
    updateColorButton();
    updateUndoButtons();
    syncToolButtons();
}

// 迷你轮盘：截图中点精灵钮，在工具栏上方弹出弧形六钮
// （比例/打印/长截图/GIF/二维码/取色），作用于当前选区、标注不丢。
void CaptureOverlay::buildMiniWheel()
{
    auto* panel = new QFrame(this);
    panel->setObjectName(QStringLiteral("capMiniWheel"));
    // B 迷你轮盘：白底大阴影、墨色图标+文字、悬停浅灰、选中浅蓝
    panel->setStyleSheet(QStringLiteral(
        "#capMiniWheel { background:#FFFFFF; border:1px solid #E6E9EF;"
        "  border-radius:18px; }"
        "#capMiniWheel QToolButton { background:transparent; border:1px solid transparent;"
        "  border-radius:26px; color:#2A2F36; font-size:10px; font-weight:600; }"
        "#capMiniWheel QToolButton:hover { background:#F1F3F6; }"
        "#capMiniWheel QToolButton:pressed { background:#E4E9F0; }"
        "#capMiniWheel QToolButton:checked { background:#EAF2FE; color:#2F7CF6; }"));
    auto* shadow = new QGraphicsDropShadowEffect(panel);
    shadow->setBlurRadius(34);
    shadow->setOffset(0, 8);
    shadow->setColor(QColor(15, 35, 70, 72));
    panel->setGraphicsEffect(shadow);
    panel->setFixedSize(356, 76);
    panel->hide();
    m_miniWheel = panel;

    struct Extra { IconId ic; const char* label; const char* action; };
    const Extra extras[] = {
        {IcRatio, "比例", "ratio"},       {IcPrint, "打印", "print"},
        {IcLongCapture, "长截图", "longcapture"}, {IcRecord, "GIF", "gif"},
        {IcQr, "二维码", "qr"},           {IcDropper, "取色", "dropper"},
    };
    // 弧形排布：中间两钮略高，像轮盘上半弧
    const int xs[] = {8, 64, 120, 176, 232, 288};
    const int ys[] = {16, 8, 4, 4, 8, 16};
    for (int i = 0; i < 6; ++i) {
        QToolButton* b = nullptr;
        if (extras[i].ic == IcRatio && m_ratioBtn) {
            b = m_ratioBtn; // 复用原比例菜单钮，reparent 到迷你轮盘
            b->setParent(panel);
        } else {
            b = new QToolButton(panel);
            b->setIcon(makeIcon(extras[i].ic));
            const QString action = QString::fromLatin1(extras[i].action);
            connect(b, &QToolButton::clicked, this, [this, action] {
                if (m_miniWheel)
                    m_miniWheel->hide();
                if (m_spriteBtn)
                    m_spriteBtn->setChecked(false);
                runExtraAction(action);
            });
        }
        b->setText(QString::fromUtf8(extras[i].label));
        b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        b->setIconSize(QSize(18, 18));
        b->setFixedSize(52, 52);
        b->setCursor(Qt::PointingHandCursor);
        b->setFocusPolicy(Qt::NoFocus);
        b->move(xs[i], ys[i]);
        b->show();
    }
}

void CaptureOverlay::toggleMiniWheel()
{
    if (!m_miniWheel)
        return;
    const bool show = !m_miniWheel->isVisible();
    if (m_spriteBtn)
        m_spriteBtn->setChecked(show);
    if (show) {
        placeMiniWheel();
        m_miniWheel->show();
        m_miniWheel->raise();
    } else {
        m_miniWheel->hide();
    }
    setFocus();
}

void CaptureOverlay::placeMiniWheel()
{
    if (!m_miniWheel || !m_toolbar)
        return;
    // 贴在工具栏上方居中于精灵钮；上方放不下则放工具栏下方
    const QPoint btnGlobal = m_spriteBtn
        ? m_spriteBtn->mapTo(this, QPoint(m_spriteBtn->width() / 2, 0))
        : m_toolbar->pos();
    int x = btnGlobal.x() - m_miniWheel->width() / 2;
    int y = m_toolbar->y() - m_miniWheel->height() - 8;
    if (y < 0)
        y = m_toolbar->y() + m_toolbar->height() + 8;
    x = qBound(0, x, qMax(0, width() - m_miniWheel->width()));
    y = qBound(0, y, qMax(0, height() - m_miniWheel->height()));
    m_miniWheel->move(x, y);
}

void CaptureOverlay::runExtraAction(const QString& action)
{
    if (action == QLatin1String("ratio")) {
        if (m_ratioBtn && m_ratioBtn->menu())
            m_ratioBtn->menu()->popup(
                m_ratioBtn->mapToGlobal(QPoint(0, m_ratioBtn->height())));
    } else if (action == QLatin1String("print")) {
        onPrint();
    } else if (action == QLatin1String("longcapture")) {
        onLongCapture();
    } else if (action == QLatin1String("gif")) {
        onRecord();
    } else if (action == QLatin1String("qr")) {
        onQrDecode();
    } else if (action == QLatin1String("dropper")) {
        onColorPick();
    } else if (action == QLatin1String("ocr")) {
        onOcr();       // 结果经 ocrRequested 进精灵气泡，不可用回退面板
    } else if (action == QLatin1String("translate")) {
        onTranslate();
    }
}

void CaptureOverlay::syncToolButtons()
{
    if (!m_selectBtn)
        return;
    m_shapeBtn->setIcon(iconForTool(m_groupShape));
    m_lineBtn->setIcon(iconForTool(m_groupLine));
    m_penBtn->setIcon(iconForTool(m_groupPen));
    m_selectBtn->setChecked(m_tool == Tool::Select);
    m_shapeBtn->setChecked(m_tool == Tool::Rect || m_tool == Tool::Ellipse);
    m_lineBtn->setChecked(m_tool == Tool::Line || m_tool == Tool::Arrow || m_tool == Tool::ArrowBoth);
    m_penBtn->setChecked(m_tool == Tool::Pen || m_tool == Tool::Highlight);
    m_mosaicBtn->setChecked(m_tool == Tool::Mosaic);
    m_textBtn->setChecked(m_tool == Tool::Text);
    if (m_numberBtn)
        m_numberBtn->setChecked(m_tool == Tool::Number);
    if (m_eraserBtn)
        m_eraserBtn->setChecked(m_tool == Tool::Eraser);
}

void CaptureOverlay::setGroupTool(Tool t)
{
    switch (t) {
    case Tool::Rect: case Tool::Ellipse: m_groupShape = t; break;
    case Tool::Line: case Tool::Arrow: case Tool::ArrowBoth: m_groupLine = t; break;
    case Tool::Pen: case Tool::Highlight: m_groupPen = t; break;
    default: break;
    }
    setTool(t); // setTool 内部调用 syncToolButtons 更新图标/选中态
}

void CaptureOverlay::updateColorButton()
{
    if (!m_colorBtn)
        return;
    m_colorBtn->setIcon(colorDotIcon(m_annoColor));
    m_colorBtn->setIconSize(QSize(20, 20));
}

void CaptureOverlay::updateUndoButtons()
{
    if (!m_undoBtn || !m_redoBtn)
        return;
    m_undoBtn->setEnabled(!m_undoStack.isEmpty());
    m_redoBtn->setEnabled(!m_redoStack.isEmpty());
}

void CaptureOverlay::placeToolbar()
{
    if (!m_toolbar || !m_toolbar->isVisible())
        return;
    const QRect sel = normalizedSel();
    const QSize ts = m_toolbar->size();
    // 优先选区下方，其次上方；选区近全屏上下都放不下时压在选区内底部，
    // 最后整体钳制屏内，保证工具栏永远点得到。
    QPoint pos(sel.left(), sel.bottom() + 10);
    if (pos.y() + ts.height() > height())
        pos.setY(sel.top() - ts.height() - 10);
    if (pos.y() < 0)
        pos.setY(height() - ts.height() - 10);
    pos.setX(qBound(0, pos.x(), qMax(0, width() - ts.width())));
    pos.setY(qBound(0, pos.y(), qMax(0, height() - ts.height())));
    m_toolbar->move(pos);
    if (m_miniWheel && m_miniWheel->isVisible())
        placeMiniWheel();

    const QSize phys = toPhysical(sel).size();
    m_sizeLabel->setText(QStringLiteral("%1 × %2").arg(phys.width()).arg(phys.height()));
    const QSize ls = m_sizeLabel->sizeHint();
    m_sizeLabel->resize(ls);
    QPoint sp(sel.left(), sel.top() - ls.height() - 6);
    if (sp.y() < 0)
        sp.setY(sel.top() + 6);
    sp.setX(qBound(0, sp.x(), qMax(0, width() - ls.width())));
    sp.setY(qBound(0, sp.y(), qMax(0, height() - ls.height())));
    m_sizeLabel->move(sp);
}

// ---------------------------------------------------------------- 绘制
void CaptureOverlay::drawRegion(QPainter& p, const QRect& r) const
{
    p.save();
    p.setClipRect(r);
    p.drawPixmap(QPoint(0, 0), m_shot);
    p.restore();
}

void CaptureOverlay::drawChrome(QPainter& p, const QRect& r, bool dashed) const
{
    const QColor accent = overlayAccent();
    QPen pen(accent, 1);
    pen.setStyle(dashed ? Qt::DashLine : Qt::SolidLine);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.drawRect(r.adjusted(0, 0, -1, -1));

    if (!dashed) {
        // B 参考图手柄：白圆蓝环（命中范围不变，见 handleAt）
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(accent, 1.6));
        p.setBrush(Qt::white);
        for (const QPoint& pt : handlePoints(r))
            p.drawEllipse(QRectF(pt.x() - kHandleSize / 2.0,
                                 pt.y() - kHandleSize / 2.0,
                                 kHandleSize, kHandleSize));
    }
}

void CaptureOverlay::drawMagnifier(QPainter& p) const
{
    // 光标所在物理像素：向下取整（像素索引），不用四舍五入
    const QPoint phys(qFloor(m_cursorLocal.x() * m_dpr),
                      qFloor(m_cursorLocal.y() * m_dpr));
    if (!m_shotImage.rect().contains(phys))
        return;

    const int n = 11;      // 取样像素数（奇数）
    const int zoom = 10;
    const int box = n * zoom;

    QPoint anchor(qRound(m_cursorLocal.x() + 18), qRound(m_cursorLocal.y() + 18));
    if (anchor.x() + box > width())
        anchor.setX(qRound(m_cursorLocal.x()) - 18 - box);
    if (anchor.y() + box > height())
        anchor.setY(qRound(m_cursorLocal.y()) - 18 - box);
    anchor.setX(qBound(0, anchor.x(), qMax(0, width() - box)));
    anchor.setY(qBound(0, anchor.y(), qMax(0, height() - box)));

    // 边缘处不把截断的取样区拉伸填满（会失真且十字线对不准中心像素）：
    // 先拼到 n×n 画布的正确偏移处，屏外部分留深色底，再整体放大。
    const QRect srcFull(phys.x() - n / 2, phys.y() - n / 2, n, n);
    const QRect src = srcFull.intersected(m_shotImage.rect());
    if (src.isEmpty())
        return;
    QImage canvas(n, n, QImage::Format_ARGB32);
    canvas.fill(QColor(0xEE, 0xF1, 0xF5)); // 屏外取样格浅灰
    {
        QPainter cp(&canvas);
        cp.drawImage(src.topLeft() - srcFull.topLeft(), m_shotImage, src);
    }

    p.save();
    p.setPen(QPen(QColor(0xD9, 0xDE, 0xE6), 1));
    p.setBrush(Qt::white);
    p.drawRect(QRect(anchor, QSize(box, box)));
    p.setRenderHint(QPainter::SmoothPixmapTransform, false);
    p.drawImage(QRect(anchor, QSize(box, box)), canvas);
    p.setPen(QColor(0x2F, 0x7C, 0xF6, 220));
    const int cx = anchor.x() + box / 2;
    const int cy = anchor.y() + box / 2;
    p.drawLine(cx, anchor.y(), cx, anchor.y() + box);
    p.drawLine(anchor.x(), cy, anchor.x() + box, cy);
    p.setPen(QColor(0xD9, 0xDE, 0xE6));
    p.drawRect(QRect(anchor, QSize(box, box)));
    p.restore();

    const QColor c = m_shotImage.pixelColor(phys);
    const QString info = QStringLiteral("%1,%2   RGB(%3,%4,%5)   #%6")
                             .arg(phys.x()).arg(phys.y())
                             .arg(c.red()).arg(c.green()).arg(c.blue())
                             .arg(QString::number(c.rgb() & 0xFFFFFF, 16).rightJustified(6, '0').toUpper());
    QFont f = font();
    f.setPointSizeF(9);
    const QFontMetrics fm(f);
    const QSize tsz(fm.horizontalAdvance(info) + 16, fm.height() + 8);
    QPoint ipos(anchor.x(), anchor.y() + box + 4);
    if (ipos.y() + tsz.height() > height())
        ipos.setY(anchor.y() - tsz.height() - 4);
    ipos.setX(qBound(0, ipos.x(), qMax(0, width() - tsz.width())));
    ipos.setY(qBound(0, ipos.y(), qMax(0, height() - tsz.height())));
    p.save();
    // 读数牌 B 白卡发丝线圆角
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(0xE6, 0xE9, 0xEF), 1));
    p.setBrush(QColor(255, 255, 255, 242));
    p.drawRoundedRect(QRectF(QRect(ipos, tsz)), 8, 8);
    p.setPen(QColor(0x2A, 0x2F, 0x36));
    p.setFont(f);
    p.drawText(QRect(ipos, tsz), Qt::AlignCenter, info);
    p.restore();
}

void CaptureOverlay::drawHint(QPainter& p) const
{
    const QString hint =
        m_pendingAction == QLatin1String("ocr")
            ? QStringLiteral("拖拽框选文字 · 松手直接识别 · 单击选窗口识别 · Esc 取消")
        : m_pendingAction == QLatin1String("translate")
            ? QStringLiteral("拖拽框选文字 · 松手直接翻译 · 单击选窗口翻译 · Esc 取消")
            : QStringLiteral(
                  "拖拽选区 · 单击选窗口 · Enter/双击复制 · Esc 取消 · Tab 上次选区 · 方向键微调（Shift 加速 · Ctrl 缩放）");
    QFont f = font();
    f.setPointSizeF(10);
    const QFontMetrics fm(f);
    const QSize tsz(fm.horizontalAdvance(hint) + 24, fm.height() + 12);
    const QPoint pos(qBound(0, 16, qMax(0, width() - tsz.width())),
                     qBound(0, height() - tsz.height() - 16,
                            qMax(0, height() - tsz.height())));
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(0xE6, 0xE9, 0xEF), 1));
    p.setBrush(QColor(255, 255, 255, 238)); // B 白胶囊提示
    p.drawRoundedRect(QRectF(QRect(pos, tsz)), 14, 14);
    p.setPen(QColor(0x2A, 0x2F, 0x36));
    p.setFont(f);
    p.drawText(QRect(pos, tsz), Qt::AlignCenter, hint);
}

int CaptureOverlay::fontPxFor(int w)
{
    switch (w) {
    case 2: return 14;
    case 6: return 24;
    case 8: return 32;
    default: return 18;
    }
}

void CaptureOverlay::drawAnno(QPainter& p, const AnnoItem& a) const
{
    QPen pen(a.color, a.width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    switch (a.kind) {
    case AnnoItem::Number: {
        // 步骤编号：实心圆底 + 白色数字（textPos 为圆心）
        const int d = qMax(22, a.width * 6);
        const QRectF circle(a.textPos.x() - d / 2.0, a.textPos.y() - d / 2.0, d, d);
        p.setPen(QPen(QColor(255, 255, 255, 190), 1.4));
        p.setBrush(a.color);
        p.drawEllipse(circle);
        QFont f = font();
        f.setPixelSize(qMax(11, qRound(d * 0.5)));
        f.setBold(true);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(circle.toRect(), Qt::AlignCenter, a.text);
        break;
    }
    case AnnoItem::Rect:
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawRect(a.rect.normalized());
        break;
    case AnnoItem::Ellipse:
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(a.rect.normalized());
        break;
    case AnnoItem::Line: {
        const QLineF ln(a.p1, a.p2);
        if (ln.length() < 2)
            break;
        p.setPen(pen);
        p.drawLine(ln);
        break;
    }
    case AnnoItem::Arrow:      // 单箭头：头在 p2（松开点）
    case AnnoItem::ArrowBoth: { // 双箭头：两端都有头
        const QLineF ln(a.p1, a.p2);
        if (ln.length() < 2)
            break;
        p.setPen(pen);
        p.setBrush(a.color);
        p.drawLine(ln);
        const QPointF dir = (ln.p2() - ln.p1()) / ln.length();
        const qreal head = a.width * 3.0 + 10.0;
        paintArrowHead(p, ln.p2(), dir, head);
        if (a.kind == AnnoItem::ArrowBoth)
            paintArrowHead(p, ln.p1(), -dir, head);
        break;
    }
    case AnnoItem::Pen: {
        p.setPen(pen);
        p.drawPolyline(a.points);
        break;
    }
    case AnnoItem::Highlight: {
        QColor c = a.color;
        c.setAlpha(90);
        QPen hp(c, a.width * 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(hp);
        p.drawPolyline(a.points);
        break;
    }
    case AnnoItem::Mosaic: {
        const QRect lr = a.rect.normalized();
        const QRect phys = toPhysical(lr);
        if (phys.width() < 4 || phys.height() < 4)
            break;
        // 缓存马赛克成品图：静态标注每帧重绘不再全量 copy+两次缩放。
        // 矩形变化（绘制中/移动后）时缓存键不匹配才重算。
        if (a.mosaicCache.isNull() || a.mosaicCacheRect != phys) {
            const int block = qMax(8, qRound(10 * m_dpr));
            const int bw = qMax(1, (phys.width() + block - 1) / block);
            const int bh = qMax(1, (phys.height() + block - 1) / block);
            const QImage coarse = m_shotImage.copy(phys)
                                      .scaled(bw, bh, Qt::IgnoreAspectRatio,
                                              Qt::FastTransformation);
            a.mosaicCache = coarse.scaled(phys.width(), phys.height(),
                                          Qt::IgnoreAspectRatio,
                                          Qt::FastTransformation);
            a.mosaicCacheRect = phys;
        }
        p.drawImage(lr, a.mosaicCache);
        break;
    }
    case AnnoItem::Text: {
        QFont f = font();
        f.setPixelSize(fontPxFor(a.width));
        p.setFont(f);
        p.setPen(a.color);
        // textPos 是可见包围盒左上角；drawText 的点是基线，
        // 按 boundingRect 偏移换算，落点与包围盒/命中框一致不再跳一个字高。
        const QFontMetrics fm(f);
        const QRect br = fm.boundingRect(a.text);
        p.drawText(a.textPos - br.topLeft(), a.text);
        break;
    }
    }
}

QRect CaptureOverlay::annoBounding(const AnnoItem& a) const
{
    const int pad = a.width + 4;
    switch (a.kind) {
    case AnnoItem::Rect:
    case AnnoItem::Ellipse:
    case AnnoItem::Mosaic:
        return a.rect.normalized().adjusted(-pad, -pad, pad, pad);
    case AnnoItem::Line:
    case AnnoItem::Arrow:
    case AnnoItem::ArrowBoth:
        return QRect(a.p1, a.p2).normalized().adjusted(-pad * 2, -pad * 2, pad * 2, pad * 2);
    case AnnoItem::Pen:
    case AnnoItem::Highlight: {
        if (a.points.isEmpty())
            return {};
        QRect r = QPolygon(a.points).boundingRect();
        return r.adjusted(-pad * 2, -pad * 2, pad * 2, pad * 2);
    }
    case AnnoItem::Text: {
        QFont f = font();
        f.setPixelSize(fontPxFor(a.width));
        const QFontMetrics fm(f);
        QRect r(a.textPos, fm.boundingRect(a.text).size());
        return r.adjusted(-3, -3, 3, 3);
    }
    case AnnoItem::Number: {
        const int d = qMax(22, a.width * 6);
        return QRect(a.textPos.x() - d / 2, a.textPos.y() - d / 2, d, d).adjusted(-3, -3, 3, 3);
    }
    }
    return {};
}

bool CaptureOverlay::annoHit(const AnnoItem& a, const QPoint& p) const
{
    // 精确命中：线条类按到轨迹的距离，图形类按描边位置，
    // 不再用包围盒（框内空白处点击会误命中、挡住选区移动）。
    const qreal tol = a.width / 2.0 + 4;
    switch (a.kind) {
    case AnnoItem::Rect: {
        const QRect r = a.rect.normalized();
        if (r.width() <= tol * 2 || r.height() <= tol * 2)
            return r.adjusted(-int(tol), -int(tol), int(tol), int(tol)).contains(p);
        const bool inOuter = r.adjusted(-int(tol), -int(tol), int(tol), int(tol)).contains(p);
        const bool inInner = r.adjusted(int(tol), int(tol), -int(tol), -int(tol)).contains(p);
        return inOuter && !inInner;
    }
    case AnnoItem::Ellipse: {
        const QRectF r = QRectF(a.rect.normalized());
        if (r.width() < 2 || r.height() < 2)
            return annoBounding(a).contains(p);
        const QPointF c = r.center();
        const qreal rx = r.width() / 2.0;
        const qreal ry = r.height() / 2.0;
        const qreal nx = (p.x() - c.x()) / rx;
        const qreal ny = (p.y() - c.y()) / ry;
        const qreal d = std::abs(std::sqrt(nx * nx + ny * ny) - 1.0) * qMin(rx, ry);
        return d <= tol;
    }
    case AnnoItem::Line:
        return distToSegment(p, a.p1, a.p2) <= tol;
    case AnnoItem::Arrow:
    case AnnoItem::ArrowBoth: {
        if (distToSegment(p, a.p1, a.p2) <= tol)
            return true;
        const qreal head = a.width * 3.0 + 10.0; // 箭头头部区域
        if (QLineF(p, a.p2).length() <= head)
            return true;
        return a.kind == AnnoItem::ArrowBoth && QLineF(p, a.p1).length() <= head;
    }
    case AnnoItem::Pen:
    case AnnoItem::Highlight: {
        const qreal t = (a.kind == AnnoItem::Highlight) ? a.width * 2.0 + 4 : tol;
        if (a.points.size() == 1)
            return QLineF(p, a.points.first()).length() <= t;
        for (int i = 1; i < a.points.size(); ++i)
            if (distToSegment(p, a.points[i - 1], a.points[i]) <= t)
                return true;
        return false;
    }
    case AnnoItem::Mosaic:
    case AnnoItem::Text:
    case AnnoItem::Number:
        return annoBounding(a).contains(p);
    }
    return false;
}

int CaptureOverlay::hitAnno(const QPoint& p) const
{
    for (int i = m_annos.size() - 1; i >= 0; --i)
        if (annoHit(m_annos[i], p))
            return i;
    return -1;
}

void CaptureOverlay::keyReleaseEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Space && m_spaceHeld) {
        m_spaceHeld = false;
        update();
        return;
    }
    QWidget::keyReleaseEvent(e);
}

void CaptureOverlay::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.drawPixmap(QPoint(0, 0), m_shot);          // 冻结的屏幕
    p.fillRect(rect(), QColor(0, 0, 0, 120));    // 全屏压暗

    switch (m_state) {
    case State::Idle:
        if (m_windowRect.isValid()) {
            drawRegion(p, m_windowRect);
            drawChrome(p, m_windowRect, true);
        }
        drawMagnifier(p);
        drawHint(p);
        break;
    case State::Dragging: {
        const QRect sel = normalizedSel();
        if (sel.width() > 2 || sel.height() > 2) {
            drawRegion(p, sel);
            drawChrome(p, sel, false);
        }
        drawMagnifier(p);
        break;
    }
    case State::Selected:
    case State::Moving:
    case State::Resizing: {
        const QRect sel = normalizedSel();
        drawRegion(p, sel);
        // 标注内容（限制在选区内；按住空格临时隐藏预览原图）
        p.save();
        p.setClipRect(sel);
        if (!m_spaceHeld) {
            for (const AnnoItem& a : m_annos)
                drawAnno(p, a);
            if (m_drawingAnno)
                drawAnno(p, m_activeItem);
        }
        p.restore();
        // 边框与手柄（非选择工具/绘制中不显示手柄）
        const bool handles = (m_tool == Tool::Select) && !m_drawingAnno && !m_movingAnno;
        drawChrome(p, sel, !handles);
        // 选中标注的虚线框
        if (m_tool == Tool::Select && m_hitAnnoIndex >= 0 && m_hitAnnoIndex < m_annos.size()) {
            QPen dp(overlayAccent(), 1, Qt::DashLine);
            p.setPen(dp);
            p.setBrush(Qt::NoBrush);
            p.drawRect(annoBounding(m_annos[m_hitAnnoIndex]));
        }
        break;
    }
    }
}

// ---------------------------------------------------------------- 交互
int CaptureOverlay::handleAt(const QPoint& p) const
{
    const QRect r = normalizedSel();
    const int hs = kHandleSize + 4; // 命中范围稍大
    const QList<QPoint> pts = handlePoints(r);
    for (int i = 0; i < pts.size(); ++i)
        if (QRect(pts[i] - QPoint(hs / 2, hs / 2), QSize(hs, hs)).contains(p))
            return i;
    return -1;
}

// 手柄方位 → 双箭头光标：0左上/4右下 主对角，2右上/6左下 副对角，
// 1上/5下 垂直，3右/7左 水平
static Qt::CursorShape cursorForHandle(int handle)
{
    switch (handle) {
    case 0: case 4: return Qt::SizeFDiagCursor;
    case 2: case 6: return Qt::SizeBDiagCursor;
    case 1: case 5: return Qt::SizeVerCursor;
    case 3: case 7: return Qt::SizeHorCursor;
    default:        return Qt::CrossCursor;
    }
}

void CaptureOverlay::updateHoverCursor(const QPoint& pos)
{
    // 拖拽进行中保持对应形状，不随位置抖动
    if (m_state == State::Resizing) {
        setCursor(cursorForHandle(m_handle));
        return;
    }
    if (m_state == State::Moving || m_movingAnno) {
        setCursor(Qt::SizeAllCursor);
        return;
    }
    if (m_drawingAnno || m_state != State::Selected) {
        setCursor(Qt::CrossCursor); // 绘制中 / Idle / Dragging
        return;
    }
    if (m_tool == Tool::Select) {
        const int h = handleAt(pos);
        if (h >= 0) {
            setCursor(cursorForHandle(h));
            return;
        }
        // 命中标注或选区内：可拖动
        setCursor((hitAnno(pos) >= 0 || normalizedSel().contains(pos))
                      ? Qt::SizeAllCursor
                      : Qt::CrossCursor);
        return;
    }
    // 标注工具：选区内十字（绘制），选区外同样十字（重新框选）
    setCursor(Qt::CrossCursor);
}

void CaptureOverlay::updateActiveAnno(const QPoint& pos)
{
    // 标注绘制钳制在选区内：拖出选区的部分不记录、不进撤销栈
    const QRect sel = normalizedSel();
    const QPoint p(qBound(sel.left(), pos.x(), sel.right()),
                   qBound(sel.top(), pos.y(), sel.bottom()));
    switch (m_activeItem.kind) {
    case AnnoItem::Rect:
    case AnnoItem::Ellipse:
    case AnnoItem::Mosaic:
        m_activeItem.rect = QRect(m_annoStart, p);
        break;
    case AnnoItem::Line:
    case AnnoItem::Arrow:
    case AnnoItem::ArrowBoth:
        m_activeItem.p2 = p;
        break;
    case AnnoItem::Pen:
    case AnnoItem::Highlight:
        if (m_activeItem.points.isEmpty()
            || (m_activeItem.points.last() - p).manhattanLength() >= 2)
            m_activeItem.points << p;
        break;
    default:
        break;
    }
}

void CaptureOverlay::moveSelectionTo(const QPoint& pos)
{
    // 整框钳制屏内（保尺寸），标注随选区同步平移（以按下时快照为基准）
    const QRect moved = clampMoveToScreen(m_startSel.translated(pos - m_pressPt));
    const QPoint delta = moved.topLeft() - m_startSel.topLeft();
    m_sel = moved;
    m_annos.clear();
    for (const AnnoItem& a : m_startAnnos)
        m_annos.append(translatedItem(a, delta));
    placeToolbar();
}

void CaptureOverlay::nudgeSelection(int dx, int dy)
{
    if (m_state != State::Selected)
        return;
    const QRect cur = normalizedSel();
    QRect r = cur.translated(dx, dy);
    // 越界时贴边（保持尺寸，与鼠标移动语义一致）
    r.moveLeft(qBound(0, r.left(), qMax(0, width() - r.width())));
    r.moveTop(qBound(0, r.top(), qMax(0, height() - r.height())));
    if (r == cur)
        return;
    const QPoint d = r.topLeft() - cur.topLeft();
    m_sel = r;
    QList<AnnoItem> moved;
    for (const AnnoItem& a : m_annos)
        moved.append(translatedItem(a, d));
    m_annos = moved;
    translateUndoStacks(d);
    placeToolbar();
}

void CaptureOverlay::growSelection(int dx, int dy)
{
    if (m_state != State::Selected)
        return;
    const QRect cur = normalizedSel();
    QRect r = cur;
    r.setWidth(qMax(1, qMin(cur.width() + dx, width() - cur.x())));
    r.setHeight(qMax(1, qMin(cur.height() + dy, height() - cur.y())));
    if (r == cur)
        return;
    m_sel = r;
    placeToolbar();
}

void CaptureOverlay::applyAspectConstraint()
{
    if (m_lockSize.isValid()) {
        // 固定尺寸：选区随鼠标平移，大小不变
        QRect r(QPoint(0, 0), m_lockSize);
        r.moveCenter(clampToScreen(m_sel.center()));
        m_sel = clampMoveToScreen(r);
        return;
    }
    if (m_aspect <= 0.0)
        return;
    // 宽高比锁定：以按下点为锚，按当前高度推宽度（拖拽主导方向）
    const QRect raw = m_sel.normalized();
    if (raw.height() < 1)
        return;
    int w = qRound(raw.height() * m_aspect);
    const int maxW = raw.x() >= m_pressPt.x() ? width() - raw.x() : raw.right() + 1;
    w = qBound(1, w, maxW);
    QRect r = raw;
    if (raw.x() >= m_pressPt.x())
        r.setWidth(w);
    else
        r.setLeft(r.right() - w + 1);
    m_sel = r;
}

void CaptureOverlay::rememberLastSelection()
{
    const QRect sel = normalizedSel();
    if (sel.width() < 4 || sel.height() < 4)
        return;
    g_lastSelGlobal = QRect(mapToGlobal(sel.topLeft()), sel.size());
    g_hasLastSel = true;
}

void CaptureOverlay::eraseAnnoAt(const QPoint& p)
{
    const int i = hitAnno(p);
    if (i < 0)
        return;
    pushUndo();
    m_annos.removeAt(i);
    m_hitAnnoIndex = -1;
    updateUndoButtons();
    update();
}

void CaptureOverlay::resizeSelectionTo(const QPoint& pos)
{
    const QPoint e2 = clampToScreen(pos);
    QRect r = m_startSel;
    switch (m_handle) {
    case 0: r.setTopLeft(e2); break;
    case 1: r.setTop(e2.y()); break;
    case 2: r.setTopRight(e2); break;
    case 3: r.setRight(e2.x()); break;
    case 4: r.setBottomRight(e2); break;
    case 5: r.setBottom(e2.y()); break;
    case 6: r.setBottomLeft(e2); break;
    case 7: r.setLeft(e2.x()); break;
    default: return;
    }
    // 手柄拖过对边：选区翻转，手柄身份随之换到对侧并以翻转后矩形为新基准，
    // 而不是把选区压塌到对边上。
    static constexpr int kFlipH[8] = {2, 1, 0, 7, 6, 5, 4, 3};
    static constexpr int kFlipV[8] = {6, 5, 4, 3, 2, 1, 0, 7};
    const bool flipH = r.left() > r.right();
    const bool flipV = r.top() > r.bottom();
    if (flipH)
        m_handle = kFlipH[m_handle];
    if (flipV)
        m_handle = kFlipV[m_handle];
    m_sel = r.normalized();
    if (flipH || flipV)
        m_startSel = m_sel;
    placeToolbar();
}

QPoint CaptureOverlay::clampedAnnoDelta(const QPoint& delta) const
{
    const QRect sel = normalizedSel();
    const QRect b = annoBounding(m_activeItem);
    QPoint d = delta;
    if (b.width() <= sel.width())
        d.setX(qBound(sel.left() - b.left(), d.x(), sel.right() - b.right()));
    else
        d.setX(0);
    if (b.height() <= sel.height())
        d.setY(qBound(sel.top() - b.top(), d.y(), sel.bottom() - b.bottom()));
    else
        d.setY(0);
    return d;
}

void CaptureOverlay::mousePressEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton || m_finished)
        return;
    if (m_drawingAnno || m_movingAnno || m_state == State::Dragging
        || m_state == State::Moving || m_state == State::Resizing)
        return; // 拖拽进行中忽略新的按下，避免覆盖 m_pressPt 打乱当前拖拽
    const QPoint pos = clampToScreen(e->pos());
    m_pressPt = pos;
    m_pressGlobal = e->globalPosition().toPoint();
    setFocus();

    // 文字输入中：单击任意处先提交文字
    if (m_textEdit) {
        commitTextEdit();
        e->accept();
        return;
    }

    bool reframing = false;
    if (m_state == State::Selected) {
        const QRect sel = normalizedSel();

        // 标注工具且在选区内：开始绘制（选区外不绘制，改为重新框选）
        if (m_tool != Tool::Select && sel.contains(pos)) {
            m_annoStart = pos;
            m_activeItem = AnnoItem();
            m_activeItem.color = m_annoColor;
            m_activeItem.width = m_annoWidth;
            switch (m_tool) {
            case Tool::Rect:      m_activeItem.kind = AnnoItem::Rect;      m_activeItem.rect = QRect(pos, QSize(0, 0)); break;
            case Tool::Ellipse:   m_activeItem.kind = AnnoItem::Ellipse;   m_activeItem.rect = QRect(pos, QSize(0, 0)); break;
            case Tool::Line:      m_activeItem.kind = AnnoItem::Line;      m_activeItem.p1 = m_activeItem.p2 = pos; break;
            case Tool::Arrow:     m_activeItem.kind = AnnoItem::Arrow;     m_activeItem.p1 = m_activeItem.p2 = pos; break;
            case Tool::ArrowBoth: m_activeItem.kind = AnnoItem::ArrowBoth; m_activeItem.p1 = m_activeItem.p2 = pos; break;
            case Tool::Mosaic:    m_activeItem.kind = AnnoItem::Mosaic;    m_activeItem.rect = QRect(pos, QSize(0, 0)); break;
            case Tool::Pen:       m_activeItem.kind = AnnoItem::Pen;       m_activeItem.points << pos; break;
            case Tool::Highlight: m_activeItem.kind = AnnoItem::Highlight; m_activeItem.points << pos; break;
            case Tool::Text:      startTextEdit(pos); break;
            case Tool::Number: {
                // 步骤编号：点击即放置（无拖拽），序号自动递增
                AnnoItem it;
                it.kind = AnnoItem::Number;
                it.color = m_annoColor;
                it.width = qMax(3, m_annoWidth);
                it.text = QString::number(m_nextNumber++);
                it.textPos = pos;
                pushUndo();
                m_annos.append(it);
                updateUndoButtons();
                update();
                break;
            }
            case Tool::Eraser:
                // 橡皮擦：按下即删除命中标注，拖动持续擦除
                eraseAnnoAt(pos);
                m_erasing = true;
                break;
            default: break;
            }
            m_drawingAnno = (m_tool != Tool::Text && m_tool != Tool::Number
                             && m_tool != Tool::Eraser);
            update();
            e->accept();
            return;
        }

        if (m_tool == Tool::Select) {
            // 选择工具：手柄 > 标注 > 移动选区
            const int h = handleAt(pos);
            if (h >= 0) {
                m_state = State::Resizing;
                m_handle = h;
                m_startSel = sel;
                e->accept();
                update();
                return;
            }
            const int ia = hitAnno(pos);
            if (ia >= 0) {
                m_hitAnnoIndex = ia;
                m_activeItem = m_annos[ia]; // 原始快照
                m_movingAnno = true;
                e->accept();
                update();
                return;
            }
            if (sel.contains(pos)) {
                m_state = State::Moving;
                m_startSel = sel;
                m_startAnnos = m_annos;
                e->accept();
                update();
                return;
            }
        }
        // 选区外：重新开始框选。旧选区/标注先保留，
        // 新框选确认时才清标注；Esc 或单击落空可恢复旧选区。
        reframing = true;
        m_prevSel = sel;
        m_hasPrevSel = true;
        m_toolbar->hide();
        m_sizeLabel->hide();
        m_hitAnnoIndex = -1;
    }

    if (!reframing)
        m_hasPrevSel = false;
    m_state = State::Dragging;
    m_sel = QRect(pos, QSize(0, 0));
    update();
    e->accept();
}

void CaptureOverlay::mouseMoveEvent(QMouseEvent* e)
{
    m_cursorLocal = e->position();

    if (m_erasing) {
        eraseAnnoAt(clampToScreen(e->pos()));
        updateHoverCursor(e->pos());
        update();
        e->accept();
        return;
    }

    if (m_drawingAnno) {
        updateActiveAnno(e->pos());
        updateHoverCursor(e->pos());
        update();
        e->accept();
        return;
    }
    if (m_movingAnno && m_hitAnnoIndex >= 0 && m_hitAnnoIndex < m_annos.size()) {
        m_annos[m_hitAnnoIndex] = translatedItem(
            m_activeItem, clampedAnnoDelta(e->pos() - m_pressPt));
        updateHoverCursor(e->pos());
        update();
        e->accept();
        return;
    }

    switch (m_state) {
    case State::Idle:
        m_windowRect = detectWindowRect();
        break;
    case State::Dragging:
        m_sel = QRect(m_pressPt, clampToScreen(e->pos()));
        applyAspectConstraint();
        break;
    case State::Moving:
        moveSelectionTo(e->pos());
        break;
    case State::Resizing:
        resizeSelectionTo(e->pos());
        break;
    case State::Selected:
        break;
    }
    updateHoverCursor(e->pos());
    update();
    e->accept();
}

void CaptureOverlay::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton || m_finished)
        return;

    if (m_erasing) {
        m_erasing = false;
        e->accept();
        return;
    }

    if (m_drawingAnno) {
        updateActiveAnno(e->pos()); // 松手终点以释放点为准，不用最后一次 Move
        bool valid = false;
        const QRect nr = m_activeItem.rect.normalized();
        switch (m_activeItem.kind) {
        case AnnoItem::Rect:
        case AnnoItem::Ellipse:
            valid = nr.width() >= 2 && nr.height() >= 2;
            break;
        case AnnoItem::Mosaic:
            valid = nr.width() >= 4 && nr.height() >= 4;
            break;
        case AnnoItem::Line:
        case AnnoItem::Arrow:
        case AnnoItem::ArrowBoth:
            valid = QLineF(m_activeItem.p1, m_activeItem.p2).length() >= 3;
            break;
        case AnnoItem::Pen:
        case AnnoItem::Highlight: {
            // 微拖也记入撤销栈，不再悄悄丢弃
            const QRect bb = m_activeItem.points.isEmpty()
                                 ? QRect()
                                 : QPolygon(m_activeItem.points).boundingRect();
            valid = bb.width() + bb.height() >= 2;
            break;
        }
        default:
            break;
        }
        if (valid) {
            pushUndo();
            m_annos.append(m_activeItem);
            updateUndoButtons();
        }
        m_drawingAnno = false;
        update();
        e->accept();
        return;
    }

    if (m_movingAnno) {
        if (m_hitAnnoIndex >= 0 && m_hitAnnoIndex < m_annos.size()) {
            const QPoint delta = clampedAnnoDelta(e->pos() - m_pressPt);
            if (!delta.isNull()) {
                // 任意实际位移（含微拖）都记撤销；撤销栈记录移动前状态
                QList<AnnoItem> before = m_annos;
                before[m_hitAnnoIndex] = m_activeItem;
                pushUndoSnapshot(before);
                m_redoStack.clear();
                m_annos[m_hitAnnoIndex] = translatedItem(m_activeItem, delta);
                updateUndoButtons();
            } else {
                m_annos[m_hitAnnoIndex] = m_activeItem; // 未移动：恢复原位
            }
        }
        m_movingAnno = false;
        update();
        e->accept();
        return;
    }

    if (m_state == State::Dragging) {
        m_sel = QRect(m_pressPt, clampToScreen(e->pos())); // 以释放点为终点
        const QRect r = normalizedSel();
        const bool hadPrev = m_hasPrevSel;
        m_hasPrevSel = false;
        if (r.width() < 4 && r.height() < 4) {
            // 单击：选中光标处窗口
            const QRect wr = detectWindowRect();
            if (wr.isValid()) {
                setSelected(wr, true); // 换了选区，旧标注清除
            } else if (hadPrev) {
                setSelected(m_prevSel); // 单击落空：恢复旧选区与标注
            } else {
                m_state = State::Idle;
                m_sel = QRect();
            }
        } else {
            setSelected(r, hadPrev); // 重新框选确认后清旧标注
        }
    } else if (m_state == State::Moving) {
        moveSelectionTo(e->pos()); // 以释放点为终点
        const QPoint delta = normalizedSel().topLeft() - m_startSel.topLeft();
        if (!delta.isNull())
            translateUndoStacks(delta); // 撤销/重做栈与标注同步平移
        // 原地单击只是选中确认，不再误复制关闭（复制走 Enter/双击/工具栏）
        m_state = State::Selected;
        placeToolbar();
    } else if (m_state == State::Resizing) {
        resizeSelectionTo(e->pos());
        m_state = State::Selected;
        placeToolbar();
        // 待执行模式下选区起初太薄未触发：调整到可用尺寸松手即执行
        const QRect r = normalizedSel();
        if (!m_pendingAction.isEmpty() && r.width() > 8 && r.height() > 8) {
            const QString action = m_pendingAction;
            m_pendingAction.clear();
            QTimer::singleShot(60, this, [this, action] { runExtraAction(action); });
        }
    }
    update();
    e->accept();
}

void CaptureOverlay::mouseDoubleClickEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton || m_tool != Tool::Select || m_finished)
        return;
    if (m_state == State::Selected && normalizedSel().contains(e->pos())) {
        if (!m_pendingAction.isEmpty()) {
            const QString action = m_pendingAction;
            m_pendingAction.clear();
            runExtraAction(action);
        } else {
            onCopy();
        }
    } else if (m_state == State::Idle) {
        const QRect wr = m_windowRect.isValid() ? m_windowRect : detectWindowRect();
        if (wr.isValid()) {
            // 双击窗口：直接选中并复制（待执行模式下 setSelected 已排程自动
            // 执行，不能再叠加复制；pending 在排程时即被清空，故先记下）
            const bool hadPending = !m_pendingAction.isEmpty();
            setSelected(wr, true);
            if (!hadPending)
                onCopy();
        }
    }
}

// ---------------------------------------------------------------- 文字输入
void CaptureOverlay::startTextEdit(const QPoint& at)
{
    commitTextEdit();
    m_pendingTextPos = at; // 文字包围盒左上角，提交后原样落盘不再跳动
    m_textEdit = new QLineEdit(this);
    m_textEdit->setObjectName(QStringLiteral("annoText"));
    QFont f = font();
    f.setPixelSize(fontPxFor(m_annoWidth));
    m_textEdit->setFont(f);
    m_textEdit->setStyleSheet(QStringLiteral(
        "background:#FFFFFF; color:#2A2F36; border:1px solid #2F7CF6; border-radius:4px; padding:2px 4px;"));
    // 编辑框左移边框+内边距（1+4），使输入文字与提交后文字位置对齐；
    // 宽度钳制屏内，靠右边缘时不再溢出屏幕。
    const int editX = qBound(0, at.x() - 5, qMax(0, width() - 44));
    const int editW = qBound(40, qMax(120, normalizedSel().right() - at.x()),
                             qMax(40, width() - editX - 4));
    m_textEdit->setFixedWidth(editW);
    m_textEdit->move(editX, qBound(0, at.y() - 3, qMax(0, height() - 24)));
    m_textEdit->show();
    m_textEdit->setFocus();
    m_textEdit->installEventFilter(this);
    connect(m_textEdit, &QLineEdit::editingFinished, this, &CaptureOverlay::commitTextEdit);
}

void CaptureOverlay::commitTextEdit()
{
    if (!m_textEdit)
        return;
    auto* ed = m_textEdit;
    m_textEdit = nullptr;
    const QString t = ed->text();
    ed->blockSignals(true);
    ed->hide();
    ed->deleteLater();

    if (!t.trimmed().isEmpty()) {
        pushUndo();
        AnnoItem a;
        a.kind = AnnoItem::Text;
        a.color = m_annoColor;
        a.width = m_annoWidth;
        a.text = t;
        a.textPos = m_pendingTextPos;
        m_annos.append(a);
        updateUndoButtons();
        update();
    }
}

bool CaptureOverlay::eventFilter(QObject* obj, QEvent* ev)
{
    if (obj == m_textEdit && ev->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(ev);
        if (ke->key() == Qt::Key_Escape) {
            auto* ed = m_textEdit;
            m_textEdit = nullptr;
            ed->blockSignals(true);
            ed->hide();
            ed->deleteLater();
            setFocus();
            return true;
        }
    }
    return QWidget::eventFilter(obj, ev);
}

// ---------------------------------------------------------------- 撤销 / 工具
void CaptureOverlay::trimUndoStacks()
{
    // 撤销/重做栈设上限，防止长时间标注内存无界增长（每层是全量快照）
    constexpr int kMaxUndoDepth = 50;
    while (m_undoStack.size() > kMaxUndoDepth)
        m_undoStack.removeFirst();
    while (m_redoStack.size() > kMaxUndoDepth)
        m_redoStack.removeFirst();
}

void CaptureOverlay::pushUndoSnapshot(const QList<AnnoItem>& snapshot)
{
    m_undoStack.append(snapshot);
    trimUndoStacks();
    updateUndoButtons();
}

void CaptureOverlay::pushUndo()
{
    pushUndoSnapshot(m_annos);
    m_redoStack.clear();
    updateUndoButtons();
}

void CaptureOverlay::translateUndoStacks(const QPoint& d)
{
    for (QList<AnnoItem>& layer : m_undoStack)
        for (AnnoItem& a : layer)
            a = translatedItem(a, d);
    for (QList<AnnoItem>& layer : m_redoStack)
        for (AnnoItem& a : layer)
            a = translatedItem(a, d);
}

void CaptureOverlay::undoAnno()
{
    if (m_undoStack.isEmpty())
        return;
    commitTextEdit();
    m_redoStack.append(m_annos);
    trimUndoStacks();
    m_annos = m_undoStack.takeLast();
    m_hitAnnoIndex = -1;
    updateUndoButtons();
    update();
}

void CaptureOverlay::redoAnno()
{
    if (m_redoStack.isEmpty())
        return;
    commitTextEdit();
    m_undoStack.append(m_annos);
    trimUndoStacks();
    m_annos = m_redoStack.takeLast();
    m_hitAnnoIndex = -1;
    updateUndoButtons();
    update();
}

void CaptureOverlay::setTool(Tool t)
{
    commitTextEdit();
    m_tool = t;
    m_hitAnnoIndex = -1;
    syncToolButtons();
    update();
}

// ---------------------------------------------------------------- 键盘
void CaptureOverlay::keyPressEvent(QKeyEvent* e)
{
    if (m_textEdit)
        return; // 焦点在文字输入框，交给 eventFilter

    const bool ctrl = e->modifiers() & Qt::ControlModifier;
    switch (e->key()) {
    case Qt::Key_Escape:
        // Esc 优先取消当前拖拽（标注绘制/移动/缩放/框选），
        // 其次切回选择工具，最后才取消整个截图。
        if (m_drawingAnno) {
            m_drawingAnno = false; // 丢弃绘制中的标注，松手不再落盘
            update();
            return;
        }
        if (m_movingAnno) {
            if (m_hitAnnoIndex >= 0 && m_hitAnnoIndex < m_annos.size())
                m_annos[m_hitAnnoIndex] = m_activeItem;
            m_movingAnno = false;
            update();
            return;
        }
        if (m_state == State::Moving) {
            m_sel = m_startSel;
            m_annos = m_startAnnos;
            m_state = State::Selected;
            placeToolbar();
            update();
            return;
        }
        if (m_state == State::Resizing) {
            m_sel = m_startSel;
            m_state = State::Selected;
            placeToolbar();
            update();
            return;
        }
        if (m_state == State::Dragging) {
            if (m_hasPrevSel) {
                m_hasPrevSel = false;
                m_suppressPendingOnce = true;
                setSelected(m_prevSel); // 恢复重新框选前的选区与标注
            } else {
                m_state = State::Idle;
                m_sel = QRect();
                m_windowRect = detectWindowRect();
                update();
            }
            return;
        }
        if (m_tool != Tool::Select) {
            setTool(Tool::Select);
            return;
        }
        onCancel();
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (m_state == State::Selected) {
            // 待执行模式（截图识别/翻译等选区太薄未自动触发）：Enter 确认执行
            if (!m_pendingAction.isEmpty()) {
                const QString action = m_pendingAction;
                m_pendingAction.clear();
                runExtraAction(action);
            } else {
                onCopy();
            }
            return;
        }
        break;
    case Qt::Key_Tab:
        // Tab：恢复上一次截图的选区（全局坐标记忆，跨屏 clamp）
        if (g_hasLastSel && m_state != State::Dragging) {
            QRect r = g_lastSelGlobal.translated(m_virtOrigin);
            r = r.intersected(rect());
            if (r.width() > 4 && r.height() > 4) {
                setSelected(r);
                update();
            }
        }
        return;
    case Qt::Key_Space:
        if (e->isAutoRepeat())
            return;
        m_spaceHeld = true; // 按住空格：临时隐藏全部标注，预览原图
        update();
        return;
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_Up:
    case Qt::Key_Down:
        if (m_state == State::Selected) {
            const int step = (e->modifiers() & Qt::ShiftModifier) ? 10 : 1;
            int dx = (e->key() == Qt::Key_Left ? -step : e->key() == Qt::Key_Right ? step : 0);
            int dy = (e->key() == Qt::Key_Up ? -step : e->key() == Qt::Key_Down ? step : 0);
            if (ctrl)
                growSelection(dx, dy); // Ctrl+方向：调整选区大小
            else
                nudgeSelection(dx, dy); // 方向键：1px 移动（Shift 加速）
            update();
            return;
        }
        break;
    case Qt::Key_S:
        if (ctrl && m_state == State::Selected) {
            onSave();
            return;
        }
        break;
    case Qt::Key_Z:
        if (ctrl) {
            if (e->modifiers() & Qt::ShiftModifier)
                redoAnno();
            else
                undoAnno();
            return;
        }
        break;
    case Qt::Key_Y:
        if (ctrl) {
            redoAnno();
            return;
        }
        break;
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
        if (m_tool == Tool::Select && m_hitAnnoIndex >= 0 && m_hitAnnoIndex < m_annos.size()) {
            pushUndo();
            m_annos.removeAt(m_hitAnnoIndex);
            m_hitAnnoIndex = -1;
            updateUndoButtons();
            update();
            return;
        }
        break;
    default:
        break;
    }
    QWidget::keyPressEvent(e);
}

void CaptureOverlay::setSelected(const QRect& r, bool clearAnnos)
{
    if (clearAnnos) {
        // 换了选区（重新框选/单击选窗口）：旧标注与撤销栈一并清除，
        // 不混进新成品图。
        m_annos.clear();
        m_undoStack.clear();
        m_redoStack.clear();
        m_hitAnnoIndex = -1;
        updateUndoButtons();
    }
    m_state = State::Selected;
    m_sel = r.normalized().intersected(rect());
    const bool toolbarWasHidden = !m_toolbar->isVisible();
    m_toolbar->show();
    m_toolbar->adjustSize();
    m_sizeLabel->show();
    placeToolbar();
    if (toolbarWasHidden) {
        // 工具栏入场：上浮 8px + 轻微过冲（200ms），只在首次出现时播
        const QPoint target = m_toolbar->pos();
        auto* rise = new QPropertyAnimation(m_toolbar, "pos", m_toolbar);
        rise->setDuration(200);
        rise->setStartValue(target + QPoint(0, 8));
        rise->setEndValue(target);
        rise->setEasingCurve(QEasingCurve::OutBack);
        rise->start(QAbstractAnimation::DeleteWhenStopped);
    }
    setFocus();
    update();
    // 待执行动作：选区成立后自动执行（只跑一次）。Esc 恢复旧选区
    // 不是新确认，抑制一次，避免取消拖拽反而触发识别。
    const bool suppress = m_suppressPendingOnce;
    m_suppressPendingOnce = false;
    if (!suppress && !m_pendingAction.isEmpty()
        && m_sel.width() > 8 && m_sel.height() > 8) {
        const QString action = m_pendingAction;
        m_pendingAction.clear();
        QTimer::singleShot(60, this, [this, action] { runExtraAction(action); });
    }
}

// ---------------------------------------------------------------- 动作
void CaptureOverlay::finish()
{
    if (m_finished)
        return; // 防重入：finished 只发一次，避免主控重复清理/重复开面板
    m_finished = true;
    hide();
    emit finished();
    deleteLater();
}

void CaptureOverlay::onCopy()
{
    if (m_finished)
        return;
    commitTextEdit();
    const QImage img = finalImage();
    if (img.isNull())
        return;
    auto* mime = new QMimeData;
    mime->setImageData(img);
    QBuffer buf;
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    mime->setData(QStringLiteral("image/png"), buf.data());
    QGuiApplication::clipboard()->setMimeData(mime);
    rememberLastSelection();
    emit captureCompleted(img, cropSelection(), QStringLiteral("copy"),
                          mapToGlobal(normalizedSel().topLeft()));
    finish();
}

void CaptureOverlay::onPrint()
{
    if (m_finished || m_state != State::Selected)
        return;
    commitTextEdit();
    const QImage img = finalImage();
    if (img.isNull())
        return;
    QPrinter printer(QPrinter::HighResolution);
    QPrintDialog dlg(&printer, this);
    dlg.setWindowTitle(QStringLiteral("打印截图"));
    if (dlg.exec() != QDialog::Accepted) {
        setFocus();
        return;
    }
    QPainter painter;
    if (!painter.begin(&printer)) // 打印机不可用 / 取消
        return;
    // 等比缩放居中铺满可打印区域
    const QRectF page = painter.viewport();
    QSizeF scaled = QSizeF(img.size());
    scaled.scale(page.size(), Qt::KeepAspectRatio);
    const QPointF offset((page.width() - scaled.width()) / 2.0,
                         (page.height() - scaled.height()) / 2.0);
    painter.setViewport(QRect(offset.toPoint(), scaled.toSize()));
    painter.setWindow(img.rect());
    painter.drawImage(QPoint(0, 0), img);
    painter.end();
    rememberLastSelection();
    emit captureCompleted(img, cropSelection(), QStringLiteral("print"),
                          mapToGlobal(normalizedSel().topLeft()));
    finish();
}

void CaptureOverlay::onRecord()
{
    if (m_finished || m_state != State::Selected)
        return;
    commitTextEdit();
    const QRect sel = normalizedSel();
    if (sel.width() < 16 || sel.height() < 16)
        return;
    rememberLastSelection();
    const QRect global(mapToGlobal(sel.topLeft()), sel.size());
    emit recordRequested(global, m_screen);
    finish();
}

void CaptureOverlay::onSave()
{
    if (m_finished || m_saving)
        return; // 保存对话框防重入
    commitTextEdit();
    const QImage img = finalImage();
    if (img.isNull())
        return;
    const QString defDir = m_settings ? m_settings->resolvedSaveDir()
                                      : QDir::homePath();
    const QString defName = QStringLiteral("Snap_%1.png")
                                .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
    m_saving = true;
    QString sel = QFileDialog::getSaveFileName(
        this, QStringLiteral("保存截图"), defDir + QStringLiteral("/") + defName,
        QStringLiteral("PNG (*.png);;JPEG (*.jpg *.jpeg);;BMP (*.bmp);;WebP (*.webp)"));
    m_saving = false;
    if (sel.isEmpty()) {
        setFocus();
        return;
    }
    QString suffix = QFileInfo(sel).suffix().toLower();
    if (suffix != QLatin1String("png") && suffix != QLatin1String("jpg")
        && suffix != QLatin1String("jpeg") && suffix != QLatin1String("bmp")
        && suffix != QLatin1String("webp")) {
        // 无后缀或未知后缀：补 .png，避免 PNG 数据写进名实不符的文件
        sel += QStringLiteral(".png");
        suffix = QStringLiteral("png");
    }
    const QByteArray fmt = (suffix == QLatin1String("jpg")
                            || suffix == QLatin1String("jpeg"))
                               ? QByteArrayLiteral("JPG")
                           : suffix == QLatin1String("bmp")  ? QByteArrayLiteral("BMP")
                           : suffix == QLatin1String("webp") ? QByteArrayLiteral("WEBP")
                                                             : QByteArrayLiteral("PNG");
    QImageWriter writer(sel, fmt);
    if (writer.write(img)) {
        if (m_settings) {
            AppSettings* st = const_cast<AppSettings*>(m_settings);
            st->saveDir = QFileInfo(sel).absolutePath();
            st->sync();
        }
        rememberLastSelection();
        emit captureCompleted(img, cropSelection(), QStringLiteral("save"),
                              mapToGlobal(normalizedSel().topLeft()));
        finish();
    } else {
        // 保存失败明确提示原因，不再静默停留在 overlay 让用户以为已保存
        QMessageBox::warning(this, QStringLiteral("保存截图失败"),
                             QStringLiteral("无法保存到 %1\n%2")
                                 .arg(sel, writer.errorString()));
        setFocus();
    }
}

void CaptureOverlay::onPin()
{
    if (m_finished)
        return;
    commitTextEdit();
    const QImage img = finalImage();
    if (img.isNull())
        return;
    // 原位贴图：贴在选区所在的位置（Snipaste 习惯）；创建交给主控接信号
    const QPoint at = mapToGlobal(normalizedSel().topLeft());
    rememberLastSelection();
    emit captureCompleted(img, cropSelection(), QStringLiteral("pin"), at);
    emit pinRequested(img, at);
    finish();
}

void CaptureOverlay::onOcr()
{
    if (m_finished)
        return;
    commitTextEdit();
    // OCR 用未标注的选区原图，标注线条/马赛克不干扰识别
    const QImage img = cropSelection();
    if (img.isNull())
        return;
    const QPoint at = mapToGlobal(normalizedSel().topRight()) + QPoint(16, 0);
    rememberLastSelection();
    emit captureCompleted(finalImage(), img, QStringLiteral("ocr"), at);
    emit ocrRequested(img, at);
    finish();
}

void CaptureOverlay::onTranslate()
{
    if (m_finished)
        return;
    commitTextEdit();
    // 截图翻译同 OCR：用未标注的选区原图裁剪
    const QImage img = cropSelection();
    if (img.isNull())
        return;
    const QPoint at = mapToGlobal(normalizedSel().topRight()) + QPoint(16, 0);
    rememberLastSelection();
    emit captureCompleted(finalImage(), img, QStringLiteral("translate"), at);
    emit translateRequested(img, at);
    finish();
}

void CaptureOverlay::onLongCapture()
{
    if (m_finished)
        return;
    commitTextEdit();
    const QRect sel = normalizedSel();
    if (sel.width() < 8 || sel.height() < 8)
        return;
    const QRect global(mapToGlobal(sel.topLeft()), sel.size());
    rememberLastSelection();
    // 先隐藏自身再交主控启动会话：会话首帧抓的是真实画面，不能带 overlay
    hide();
    emit longCaptureRequested(global, m_screen);
    finish();
}

void CaptureOverlay::onQrDecode()
{
    if (m_finished)
        return;
    commitTextEdit();
    const QImage img = cropSelection(); // 未标注原图，标注不干扰解码
    if (img.isNull())
        return;
    const QList<QrDecode::Result> results = QrDecode::decodeDetailed(img);

    // 结果弹窗：关掉后回到选区（可继续标注/复制），不结束截图
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("二维码识别"));
    dlg.setMinimumWidth(420);
    auto* lay = new QVBoxLayout(&dlg);
    if (results.isEmpty()) {
        auto* label = new QLabel(
            QStringLiteral("选区中没有识别到二维码。\n"
                           "请确认二维码完整落在选区内、画面清晰，再重试；"
                           "也可以放大选区把码的白色边框一起框进来。"),
            &dlg);
        label->setWordWrap(true);
        lay->addWidget(label);
    } else {
        auto* label = new QLabel(
            QStringLiteral("识别到 %1 个二维码，选中后可复制或打开链接：")
                .arg(results.size()),
            &dlg);
        lay->addWidget(label);
        auto* list = new QListWidget(&dlg);
        for (const QrDecode::Result& r : results)
            list->addItem(r.text);
        list->setCurrentRow(0);
        lay->addWidget(list);
        auto* row = new QHBoxLayout;
        auto* copyBtn = new QPushButton(QStringLiteral("复制内容"), &dlg);
        auto* openBtn = new QPushButton(QStringLiteral("打开链接"), &dlg);
        auto* closeBtn = new QPushButton(QStringLiteral("关闭"), &dlg);
        row->addWidget(copyBtn);
        row->addWidget(openBtn);
        row->addStretch(1);
        row->addWidget(closeBtn);
        lay->addLayout(row);
        auto currentText = [list] {
            QListWidgetItem* item = list->currentItem();
            return item ? item->text() : QString();
        };
        auto syncOpen = [openBtn, currentText] {
            const QUrl url(currentText());
            openBtn->setEnabled(url.isValid()
                                && (url.scheme() == QLatin1String("http")
                                    || url.scheme() == QLatin1String("https")));
            openBtn->setToolTip(openBtn->isEnabled()
                                    ? QStringLiteral("在浏览器打开该链接")
                                    : QStringLiteral("内容不是 http/https 链接，只能复制"));
        };
        syncOpen();
        connect(list, &QListWidget::currentRowChanged, &dlg,
                [syncOpen](int) { syncOpen(); });
        connect(copyBtn, &QPushButton::clicked, &dlg, [currentText] {
            if (QClipboard* cb = QGuiApplication::clipboard())
                cb->setText(currentText());
        });
        connect(list, &QListWidget::itemDoubleClicked, &dlg,
                [currentText](QListWidgetItem*) {
                    const QUrl url(currentText());
                    if (url.scheme() == QLatin1String("http")
                        || url.scheme() == QLatin1String("https"))
                        QDesktopServices::openUrl(url);
                });
        connect(openBtn, &QPushButton::clicked, &dlg, [currentText] {
            QDesktopServices::openUrl(QUrl(currentText()));
        });
        connect(closeBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
    }
    if (results.isEmpty()) {
        auto* closeBtn = new QPushButton(QStringLiteral("知道了"), &dlg);
        lay->addWidget(closeBtn, 0, Qt::AlignRight);
        connect(closeBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
    }
    dlg.exec();
    setFocus();
    update();
}

void CaptureOverlay::onColorPick()
{
    if (m_finished)
        return;
    commitTextEdit();
    if (m_shotImage.isNull())
        return;
    // 用已抓好的整屏图取色（画面冻结）；先隐藏 overlay，取色器盖满同屏
    hide();
    auto* picker = new ColorPickerOverlay(m_shotImage, m_screen);
    connect(picker, &ColorPickerOverlay::picked, this,
            [this](const QColor&) { finish(); });
    connect(picker, &ColorPickerOverlay::cancelled, this,
            [this] { finish(); });
}

void CaptureOverlay::onCancel()
{
    finish();
}
