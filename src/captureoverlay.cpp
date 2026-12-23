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
#include <QPushButton>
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

namespace {
// 叠加层强调色：与全局主题同步（选区边框、缩放手柄、选中标注框）
QColor overlayAccent()
{
    return UiStyle::accentColor();
}

QColor iconAccent()
{
    return UiStyle::accentColor().lighter(135);
}

// 颜色混合：t=0 取 a，t=1 取 b（工具栏深底配色按强调色派生）
QColor blendColor(const QColor& a, const QColor& b, qreal t)
{
    t = qBound(0.0, t, 1.0);
    return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t,
                            a.greenF() + (b.greenF() - a.greenF()) * t,
                            a.blueF() + (b.blueF() - a.blueF()) * t);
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
// 设计语言：24×24 网格、1.8px 线宽、圆角端点/拐角、单色线条（ink）
// + 至多一处蓝青点缀；深色底浅色线，选中蓝青底上仍清晰。
// 语义优先：贴图=图钉、OCR=扫描框+文字行、翻译=A/文双气泡、
// 马赛克=像素格、荧光笔=记号笔+色带。多档分辨率输出保证 22px 不糊。
enum IconId {
    IcSelect, IcRect, IcEllipse, IcLine, IcArrow, IcArrowBoth, IcPen, IcHighlight,
    IcMosaic, IcText, IcCopy, IcSave, IcPin, IcOcr, IcTranslate, IcClose, IcUndo, IcRedo,
    IcLongCapture, IcQr, IcDropper, IcNumber, IcEraser, IcRatio, IcPrint, IcRecord,
};

const QColor kIconInk(233, 236, 245);
const QColor kIconFeature(150, 212, 242);
// 点缀色取全局强调色亮色变体（见 iconAccent()）：蓝青主题下接近原亮青色

// 在 24×24 坐标系内绘制单个图标；ink 为主线条色
void paintToolIcon(QPainter& p, IconId id, const QColor& ink)
{
    QPen pen(ink, 1.8);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    // 点缀色：主色已是浅蓝（OCR/翻译）时改用白色，避免同色糊成一片
    const QColor accent = (ink == kIconFeature) ? QColor(255, 255, 255) : iconAccent();
    auto dot = [&](const QPointF& c, qreal r, const QColor& col) {
        p.save();
        p.setPen(Qt::NoPen);
        p.setBrush(col);
        p.drawEllipse(c, r, r);
        p.restore();
    };
    auto accentLine = [&](const QPointF& a, const QPointF& b, qreal w) {
        p.save();
        QPen ap(accent, w);
        ap.setCapStyle(Qt::RoundCap);
        p.setPen(ap);
        p.drawLine(a, b);
        p.restore();
    };

    switch (id) {
    case IcSelect: {
        // 鼠标指针：实心剪影 + 右上点击波纹点缀
        QPainterPath cur;
        cur.moveTo(6.0, 3.4);
        cur.lineTo(6.0, 18.6);
        cur.lineTo(10.0, 15.0);
        cur.lineTo(12.4, 20.4);
        cur.lineTo(15.0, 19.2);
        cur.lineTo(12.5, 13.9);
        cur.lineTo(17.9, 13.6);
        cur.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        p.drawPath(cur);
        dot(QPointF(18.6, 5.6), 1.6, accent);
        break;
    }
    case IcRect:
        // 矩形标注 + 右上角节点（与选区手柄呼应）
        p.drawRoundedRect(QRectF(4.0, 6.0, 16.0, 12.0), 2.0, 2.0);
        dot(QPointF(20.0, 6.0), 2.0, accent);
        break;
    case IcEllipse:
        p.drawEllipse(QRectF(3.8, 5.8, 16.4, 12.4));
        dot(QPointF(18.9, 7.4), 2.0, accent);
        break;
    case IcLine:
        // 直线 + 两端空心端点
        p.drawLine(QPointF(7.0, 17.0), QPointF(17.0, 7.0));
        p.setBrush(QColor(32, 36, 46)); // 与工具栏底色一致，端点呈空心
        p.drawEllipse(QPointF(5.6, 18.4), 2.0, 2.0);
        p.drawEllipse(QPointF(18.4, 5.6), 2.0, 2.0);
        p.setBrush(Qt::NoBrush);
        break;
    case IcArrow: {
        // 箭头：斜杆 + 开放式箭头（与双箭头同语言）
        p.drawLine(QPointF(5.4, 18.6), QPointF(17.4, 6.6));
        QPainterPath head;
        head.moveTo(10.6, 5.2);
        head.lineTo(18.8, 5.2);
        head.lineTo(18.8, 13.4);
        p.drawPath(head);
        break;
    }
    case IcArrowBoth: {
        p.drawLine(QPointF(7.2, 16.8), QPointF(16.8, 7.2));
        QPainterPath h1, h2;
        h1.moveTo(11.4, 4.6);
        h1.lineTo(19.4, 4.6);
        h1.lineTo(19.4, 12.6);
        h2.moveTo(12.6, 19.4);
        h2.lineTo(4.6, 19.4);
        h2.lineTo(4.6, 11.4);
        p.drawPath(h1);
        p.drawPath(h2);
        break;
    }
    case IcPen: {
        // 铅笔：斜置笔身、笔尖点缀、尾端橡皮分隔线
        QPainterPath body;
        body.moveTo(15.0, 3.8);
        body.lineTo(20.2, 9.0);
        body.lineTo(10.2, 19.0);
        body.lineTo(4.6, 20.2);
        body.lineTo(5.8, 14.6);
        body.closeSubpath();
        p.drawPath(body);
        p.drawLine(QPointF(13.2, 5.6), QPointF(18.4, 10.8));
        p.drawLine(QPointF(7.4, 17.4), QPointF(6.2, 13.8));
        dot(QPointF(5.3, 19.5), 1.3, accent);
        break;
    }
    case IcHighlight: {
        // 荧光笔：斜置记号笔（笔身+笔帽线+笔尖）+ 底部高亮色带
        accentLine(QPointF(3.8, 20.6), QPointF(14.2, 20.6), 3.4);
        QPainterPath marker;
        marker.moveTo(15.4, 3.4);
        marker.lineTo(20.6, 8.6);
        marker.lineTo(11.4, 17.8);
        marker.lineTo(6.6, 17.0);
        marker.lineTo(5.8, 12.2);
        marker.closeSubpath();
        p.drawPath(marker);
        p.drawLine(QPointF(13.6, 5.2), QPointF(18.8, 10.4)); // 笔帽线
        p.drawLine(QPointF(8.6, 14.6), QPointF(6.6, 17.0));   // 笔尖
        break;
    }
    case IcMosaic: {
        // 马赛克：3×3 圆角像素格，明暗交错，一格点缀
        p.setPen(Qt::NoPen);
        const qreal cell = 4.9, gap = 0.9, x0 = 3.9, y0 = 3.9;
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 3; ++c) {
                QColor col = ink;
                if (r == 1 && c == 1)
                    col = accent;
                else if ((r + c) % 2 == 1)
                    col.setAlpha(105);
                p.setBrush(col);
                p.drawRoundedRect(QRectF(x0 + c * (cell + gap), y0 + r * (cell + gap),
                                         cell, cell),
                                  1.2, 1.2);
            }
        }
        break;
    }
    case IcText: {
        // 文字：T 字形 + 点缀基线
        QPen tp(ink, 2.1);
        tp.setCapStyle(Qt::RoundCap);
        p.setPen(tp);
        p.drawLine(QPointF(5.0, 5.6), QPointF(19.0, 5.6));
        p.drawLine(QPointF(12.0, 5.6), QPointF(12.0, 17.2));
        accentLine(QPointF(8.2, 20.2), QPointF(15.8, 20.2), 2.4);
        break;
    }
    case IcNumber: {
        // 步骤编号：实心圆底 + 白色数字 + 递增小标
        p.setPen(Qt::NoPen);
        p.setBrush(accent);
        p.drawEllipse(QPointF(10.4, 11.6), 7.0, 7.0);
        p.setBrush(Qt::NoBrush);
        QPen np(ink, 1.9);
        np.setCapStyle(Qt::RoundCap);
        p.setPen(np);
        p.drawLine(QPointF(7.6, 9.2), QPointF(13.2, 9.2));
        p.drawLine(QPointF(10.4, 9.2), QPointF(10.4, 14.6));
        p.setPen(QPen(ink, 1.6));
        p.drawLine(QPointF(15.8, 12.6), QPointF(20.2, 12.6));
        p.drawLine(QPointF(18.0, 12.6), QPointF(18.0, 18.6));
        p.drawLine(QPointF(15.9, 18.6), QPointF(16.8, 17.4));
        p.drawLine(QPointF(16.8, 17.4), QPointF(18.0, 18.6));
        break;
    }
    case IcEraser: {
        // 橡皮擦：斜置方块橡皮 + 底部碎屑
        QPainterPath body;
        body.moveTo(9.2, 4.2);
        body.lineTo(19.4, 10.6);
        body.lineTo(14.2, 18.6);
        body.lineTo(4.2, 12.4);
        body.closeSubpath();
        p.drawPath(body);
        p.drawLine(QPointF(9.8, 13.6), QPointF(16.4, 8.6));
        dot(QPointF(5.2, 19.4), 1.0, accent);
        dot(QPointF(8.4, 20.6), 0.8, ink);
        dot(QPointF(3.4, 16.4), 0.8, ink);
        break;
    }
    case IcRatio: {
        // 比例锁定：矩形 + 对角斜线 + 锁角
        p.drawRoundedRect(QRectF(4.0, 6.2, 16.0, 12.0), 2.0, 2.0);
        p.drawLine(QPointF(4.0, 18.2), QPointF(20.0, 6.2));
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(32, 36, 46));
        p.drawEllipse(QPointF(20.0, 6.2), 2.2, 2.2);
        p.setBrush(accent);
        p.drawEllipse(QPointF(20.0, 6.2), 1.4, 1.4);
        break;
    }
    case IcPrint: {
        // 打印机：纸 + 机身 + 出纸
        p.drawRect(QRectF(6.6, 3.4, 10.8, 5.2));
        QPainterPath body;
        body.moveTo(4.0, 8.6);
        body.lineTo(20.0, 8.6);
        body.lineTo(20.0, 15.8);
        body.lineTo(4.0, 15.8);
        body.closeSubpath();
        p.drawPath(body);
        p.drawLine(QPointF(7.0, 18.8), QPointF(17.0, 18.8));
        accentLine(QPointF(6.0, 12.2), QPointF(10.4, 12.2), 2.0);
        break;
    }
    case IcRecord: {
        // 录制：圆角框 + 居中实心圆（REC）
        p.drawRoundedRect(QRectF(3.4, 5.2, 17.2, 13.6), 2.4, 2.4);
        p.setPen(Qt::NoPen);
        p.setBrush(accent);
        p.drawEllipse(QPointF(12.0, 12.0), 3.6, 3.6);
        break;
    }
    case IcCopy: {
        // 复制：前后两张圆角纸，前纸带点缀文字行
        QPainterPath back, front, cut;
        back.addRoundedRect(QRectF(8.4, 3.8, 11.8, 11.8), 2.4, 2.4);
        front.addRoundedRect(QRectF(3.8, 8.4, 11.8, 11.8), 2.4, 2.4);
        cut.addRoundedRect(QRectF(2.2, 6.8, 15.0, 15.0), 3.4, 3.4);
        p.drawPath(back.subtracted(cut));
        p.drawPath(front);
        accentLine(QPointF(7.0, 13.2), QPointF(12.4, 13.2), 2.0);
        p.drawLine(QPointF(7.0, 16.6), QPointF(10.6, 16.6));
        break;
    }
    case IcSave: {
        // 保存：下载箭头入托盘
        p.drawLine(QPointF(12, 3.8), QPointF(12, 13.4));
        QPainterPath head;
        head.moveTo(7.6, 10.2);
        head.lineTo(12, 14.6);
        head.lineTo(16.4, 10.2);
        p.drawPath(head);
        QPainterPath tray;
        tray.moveTo(4.4, 15.4);
        tray.lineTo(4.4, 17.8);
        tray.quadTo(4.4, 20.2, 6.8, 20.2);
        tray.lineTo(17.2, 20.2);
        tray.quadTo(19.6, 20.2, 19.6, 17.8);
        tray.lineTo(19.6, 15.4);
        p.drawPath(tray);
        break;
    }
    case IcPin: {
        // 图钉：竖置钉头 + 领口 + 针尖（贴到屏幕）
        QPainterPath headPath;
        headPath.moveTo(8.6, 3.4);
        headPath.lineTo(15.4, 3.4);
        headPath.lineTo(14.2, 10.6);
        headPath.lineTo(9.8, 10.6);
        headPath.closeSubpath();
        p.drawPath(headPath);
        p.drawLine(QPointF(6.4, 13.2), QPointF(17.6, 13.2)); // 领口
        p.drawLine(QPointF(12.0, 13.2), QPointF(12.0, 19.6)); // 针
        dot(QPointF(12.0, 20.8), 1.3, accent);
        break;
    }
    case IcOcr: {
        // OCR：扫描取景四角 + 文字行 + 点缀扫描线
        QPainterPath corners;
        corners.moveTo(3.2, 8.0);
        corners.lineTo(3.2, 5.4);
        corners.quadTo(3.2, 3.2, 5.4, 3.2);
        corners.lineTo(8.0, 3.2);
        corners.moveTo(16.0, 3.2);
        corners.lineTo(18.6, 3.2);
        corners.quadTo(20.8, 3.2, 20.8, 5.4);
        corners.lineTo(20.8, 8.0);
        corners.moveTo(3.2, 16.0);
        corners.lineTo(3.2, 18.6);
        corners.quadTo(3.2, 20.8, 5.4, 20.8);
        corners.lineTo(8.0, 20.8);
        corners.moveTo(16.0, 20.8);
        corners.lineTo(18.6, 20.8);
        corners.quadTo(20.8, 20.8, 20.8, 18.6);
        corners.lineTo(20.8, 16.0);
        p.drawPath(corners);
        QPen linePen(ink, 2.0);
        linePen.setCapStyle(Qt::RoundCap);
        p.setPen(linePen);
        p.drawLine(QPointF(7.8, 8.4), QPointF(16.2, 8.4));
        p.drawLine(QPointF(7.8, 15.6), QPointF(13.4, 15.6));
        accentLine(QPointF(7.8, 12.0), QPointF(16.2, 12.0), 2.2);
        break;
    }
    case IcTranslate: {
        // 翻译：A / 文双气泡对角排布
        QPainterPath b1;
        b1.addRoundedRect(QRectF(2.8, 3.0, 11.6, 10.4), 3.0, 3.0);
        p.drawPath(b1);
        QPainterPath tail1;
        tail1.moveTo(6.4, 13.2);
        tail1.lineTo(5.2, 16.4);
        tail1.lineTo(9.6, 13.4);
        p.drawPath(tail1);
        QPainterPath b2;
        b2.addRoundedRect(QRectF(9.6, 10.6, 11.6, 10.4), 3.0, 3.0);
        // 后气泡压住前气泡右下角：先以工具栏底色填充再描边
        p.save();
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(23, 56, 74)); // 与 feature 按钮底色一致
        p.drawPath(b2);
        p.restore();
        p.setPen(pen);
        p.drawPath(b2);
        QPainterPath tail2;
        tail2.moveTo(17.6, 20.8);
        tail2.lineTo(18.8, 23.2);
        tail2.lineTo(14.6, 21.0);
        p.drawPath(tail2);
        QFont fa(QStringLiteral("Segoe UI"));
        fa.setPixelSize(9);
        fa.setBold(true);
        p.setFont(fa);
        p.setPen(ink);
        p.drawText(QRectF(2.8, 3.2, 11.6, 10.0), Qt::AlignCenter, QStringLiteral("A"));
        QFont fw(QStringLiteral("Microsoft YaHei UI"));
        fw.setPixelSize(9);
        fw.setBold(true);
        p.setFont(fw);
        p.drawText(QRectF(9.6, 10.8, 11.6, 10.0), Qt::AlignCenter, QStringLiteral("文"));
        break;
    }
    case IcLongCapture: {
        // 长截图：竖长页面 + 内容行 + 向下滚动箭头点缀
        p.drawRoundedRect(QRectF(7.0, 2.8, 10.0, 18.4), 2.0, 2.0);
        p.drawLine(QPointF(9.8, 6.4), QPointF(14.2, 6.4));
        p.drawLine(QPointF(9.8, 17.6), QPointF(14.2, 17.6));
        accentLine(QPointF(12.0, 9.6), QPointF(12.0, 13.8), 2.2);
        QPainterPath chev;
        chev.moveTo(9.2, 12.2);
        chev.lineTo(12.0, 15.0);
        chev.lineTo(14.8, 12.2);
        p.save();
        QPen ap(accent, 2.0);
        ap.setCapStyle(Qt::RoundCap);
        ap.setJoinStyle(Qt::RoundJoin);
        p.setPen(ap);
        p.drawPath(chev);
        p.restore();
        break;
    }
    case IcQr: {
        // 二维码：三个定位方块 + 右下数据点
        p.drawRoundedRect(QRectF(3.6, 3.6, 7.2, 7.2), 1.6, 1.6);
        p.drawRoundedRect(QRectF(13.2, 3.6, 7.2, 7.2), 1.6, 1.6);
        p.drawRoundedRect(QRectF(3.6, 13.2, 7.2, 7.2), 1.6, 1.6);
        dot(QPointF(7.2, 7.2), 1.7, ink);
        dot(QPointF(16.8, 7.2), 1.7, ink);
        dot(QPointF(7.2, 16.8), 1.7, ink);
        dot(QPointF(14.6, 14.6), 1.5, accent);
        dot(QPointF(19.0, 14.6), 1.5, ink);
        dot(QPointF(14.6, 19.0), 1.5, ink);
        dot(QPointF(19.0, 19.0), 1.5, accent);
        break;
    }
    case IcDropper: {
        // 取色滴管：斜置管身 + 顶部胶头 + 滴落色滴点缀
        p.drawLine(QPointF(15.8, 3.2), QPointF(20.8, 8.2)); // 胶头
        QPainterPath body;
        body.moveTo(16.6, 7.4);
        body.lineTo(10.4, 13.6);
        body.lineTo(5.2, 18.8);
        body.lineTo(6.8, 14.4);
        body.lineTo(13.0, 8.2);
        body.closeSubpath();
        p.drawPath(body);
        p.drawLine(QPointF(13.4, 10.6), QPointF(17.0, 14.2)); // 管身刻度
        QPainterPath drop;
        drop.moveTo(17.6, 15.4);
        drop.quadTo(20.0, 18.2, 20.0, 19.6);
        drop.quadTo(20.0, 21.4, 17.6, 21.4);
        drop.quadTo(15.2, 21.4, 15.2, 19.6);
        drop.quadTo(15.2, 18.2, 17.6, 15.4);
        p.save();
        p.setPen(Qt::NoPen);
        p.setBrush(accent);
        p.drawPath(drop);
        p.restore();
        break;
    }
    case IcClose: {
        QPen cp(ink, 2.0);
        cp.setCapStyle(Qt::RoundCap);
        p.setPen(cp);
        p.drawLine(QPointF(6.6, 6.6), QPointF(17.4, 17.4));
        p.drawLine(QPointF(17.4, 6.6), QPointF(6.6, 17.4));
        break;
    }
    case IcUndo: {
        // 撤销：回弯箭头，开放箭头与整套同语言
        QPainterPath arc;
        arc.moveTo(5.0, 8.6);
        arc.lineTo(13.4, 8.6);
        arc.cubicTo(17.0, 8.6, 19.6, 11.2, 19.6, 14.4);
        arc.cubicTo(19.6, 17.6, 17.0, 20.2, 13.4, 20.2);
        arc.lineTo(10.0, 20.2);
        p.drawPath(arc);
        QPainterPath head;
        head.moveTo(9.0, 4.6);
        head.lineTo(4.8, 8.6);
        head.lineTo(9.0, 12.6);
        p.drawPath(head);
        break;
    }
    case IcRedo: {
        QPainterPath arc;
        arc.moveTo(19.0, 8.6);
        arc.lineTo(10.6, 8.6);
        arc.cubicTo(7.0, 8.6, 4.4, 11.2, 4.4, 14.4);
        arc.cubicTo(4.4, 17.6, 7.0, 20.2, 10.6, 20.2);
        arc.lineTo(14.0, 20.2);
        p.drawPath(arc);
        QPainterPath head;
        head.moveTo(15.0, 4.6);
        head.lineTo(19.2, 8.6);
        head.lineTo(15.0, 12.6);
        p.drawPath(head);
        break;
    }
    }
}

QIcon makeIcon(IconId id, const QColor& ink = kIconInk)
{
    QIcon ic;
    // 普通/选中（On）同图保证蓝青底清晰；禁用态单独降透明度，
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
        ic.addPixmap(pm, QIcon::Normal, QIcon::Off);
        ic.addPixmap(pm, QIcon::Normal, QIcon::On);
        ic.addPixmap(pm, QIcon::Active, QIcon::Off);
        ic.addPixmap(pm, QIcon::Active, QIcon::On);
        ic.addPixmap(pm, QIcon::Selected, QIcon::Off);
        ic.addPixmap(pm, QIcon::Selected, QIcon::On);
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

// 颜色色块：与整套统一的圆角方 + 浅色描边环（深色底/白/黑都可辨）
QPixmap colorSwatch(const QColor& c, int size)
{
    QPixmap pm(size * 2, size * 2);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(2.0, 2.0);
    p.setPen(QPen(QColor(233, 236, 245, 200), 1.4));
    p.setBrush(c);
    p.drawRoundedRect(QRectF(1.6, 1.6, size - 3.2, size - 3.2), 4.5, 4.5);
    p.end();
    return pm;
}

// 笔宽：三档粗细梯度同图陈列，当前档蓝青高亮、其余降透明度
QIcon widthIcon(int w)
{
    QIcon ic;
    for (int scale : {1, 2, 3}) {
        QPixmap pm(30 * scale, 22 * scale);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(scale, scale);
        const int widths[3] = {2, 4, 7};
        const qreal ys[3] = {4.5, 11.0, 17.5};
        for (int i = 0; i < 3; ++i) {
            const bool cur = (w <= 2 && i == 0) || (w >= 3 && w <= 5 && i == 1)
                             || (w >= 6 && i == 2);
            QColor col = cur ? iconAccent() : kIconInk;
            if (!cur)
                col.setAlpha(110);
            QPen pen(col, widths[i] * 0.72);
            pen.setCapStyle(Qt::RoundCap);
            p.setPen(pen);
            p.drawLine(QPointF(4.0, ys[i]), QPointF(26.0, ys[i]));
        }
        p.end();
        ic.addPixmap(pm);
    }
    return ic;
}

// 二级菜单小箭头：与整套同语言自绘，不再用资源位图
QPixmap chevronDown()
{
    QPixmap pm(20, 20);
    pm.setDevicePixelRatio(2.0);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(2.0, 2.0);
    QPen pen(QColor(180, 188, 204), 1.7);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    p.setPen(pen);
    QPainterPath path;
    path.moveTo(2.4, 3.6);
    path.lineTo(5.0, 6.4);
    path.lineTo(7.6, 3.6);
    p.drawPath(path);
    p.end();
    return pm;
}

// 二级菜单与工具栏同风格：深色圆角卡片，样式统一走 UiStyle 公共函数
void styleDarkMenu(QMenu* menu)
{
    UiStyle::styleMenu(menu, true);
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
        QStringLiteral("background:#22242C; color:#E8E8F0; border:1px solid #343744; border-radius:6px;"
                       "padding:4px 10px; font-size:12px;"));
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
    // 深色栏内的选中态 / OCR / 翻译按钮按当前强调色派生，与选区边框同色系
    const QColor tbBase(0x20, 0x24, 0x2E);
    const QColor tbAccent = UiStyle::accentColor();
    const QColor tbCheckedBorder = tbAccent.lighter(130);
    const QColor tbCheckedHover = tbAccent.lighter(112);
    const QColor tbFeatBg = blendColor(tbBase, tbAccent, 0.28);
    const QColor tbFeatBorder = blendColor(tbBase, tbAccent, 0.55);
    const QColor tbFeatHover = blendColor(tbBase, tbAccent, 0.42);
    const QColor tbFeatPressed = blendColor(tbBase, tbAccent, 0.62);
    const QColor tbFeatHoverBorder = blendColor(tbBase, tbAccent, 0.72);
    const QColor tbFeatText = blendColor(Qt::white, tbAccent, 0.22);
    bar->setStyleSheet(QStringLiteral(
        "#capToolbar { background:#20242E; border:1px solid #39404F; border-radius:14px; }"
        "#capToolbar QToolButton { background:transparent; border:1px solid transparent;"
        "  border-radius:10px; color:#E8EDF4; font-size:12px; font-weight:600; }"
        "#capToolbar QToolButton:hover { background:#303644; border-color:#454E60; }"
        "#capToolbar QToolButton:pressed { background:#3B4356; }"
        "#capToolbar QToolButton:checked { background:%1; border-color:%2; }"
        "#capToolbar QToolButton:checked:hover { background:%3; }"
        "#capToolbar QToolButton:disabled { background:transparent; border-color:transparent; }"
        "#capToolbar QToolButton[feature=\"true\"] { background:%4; border-color:%5;"
        "  color:%6; padding:0 10px; }"
        "#capToolbar QToolButton[feature=\"true\"]:hover { background:%7; border-color:%9; }"
        "#capToolbar QToolButton[feature=\"true\"]:pressed { background:%8; }"
        "#capToolbar QToolButton#capClose:hover { background:#B23A3A; border-color:#C94F4F; }"
        "#capToolbar QToolButton#capClose:pressed { background:#932E2E; }"
        "#capToolbar QToolButton[groupBtn=\"true\"] { padding-right:6px; }"
        "#capToolbar QToolButton[groupBtn=\"true\"]::menu-button {"
        "  width:14px; border:none; background:transparent; }"
        "#capToolbar QToolButton[groupBtn=\"true\"]::menu-indicator {"
        "  image:none; width:0px; height:0px; }"
        "#capToolbar QFrame[divider=\"true\"] { background:#3D4454; }")
                            .arg(tbAccent.name(), tbCheckedBorder.name(), tbCheckedHover.name(),
                                 tbFeatBg.name(), tbFeatBorder.name(), tbFeatText.name(),
                                 tbFeatHover.name(), tbFeatPressed.name(),
                                 tbFeatHoverBorder.name()));
    auto* shadow = new QGraphicsDropShadowEffect(bar);
    shadow->setBlurRadius(30);
    shadow->setOffset(0, 6);
    shadow->setColor(QColor(0, 0, 0, 140));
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
    m_ratioBtn->setProperty("groupBtn", true);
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
    row->addWidget(m_ratioBtn);

    divider();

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
            auto* act = menu->addAction(QIcon(colorSwatch(c, 18)), c.name());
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
        m_widthBtn->setIconSize(QSize(30, 22));
    }
    row->addWidget(m_widthBtn);

    divider();

    m_undoBtn = mk(makeIcon(IcUndo), QStringLiteral("撤销 (Ctrl+Z)"), false);
    connect(m_undoBtn, &QToolButton::clicked, this, &CaptureOverlay::undoAnno);
    m_redoBtn = mk(makeIcon(IcRedo), QStringLiteral("重做 (Ctrl+Y)"), false);
    connect(m_redoBtn, &QToolButton::clicked, this, &CaptureOverlay::redoAnno);

    divider();

    // ---- 动作：复制 / 保存 / 打印 / 贴图 | 长截图 / 录制 / 二维码 / 取色 | OCR / 翻译 | 取消 ----
    struct Item {
        IconId ic; const char* tip; void (CaptureOverlay::*slot)();
        bool feature = false; bool close = false; const char* label = nullptr;
    };
    const Item items[] = {
        {IcCopy,      "复制到剪贴板（Enter / 双击）", &CaptureOverlay::onCopy },
        {IcSave,      "保存为文件（Ctrl+S）",         &CaptureOverlay::onSave },
        {IcPrint,     "打印选区",                     &CaptureOverlay::onPrint },
        {IcPin,       "贴图到屏幕（Pin）",            &CaptureOverlay::onPin },
        {IcLongCapture, "长截图（滚动拼接选区内容）",  &CaptureOverlay::onLongCapture },
        {IcRecord,    "录制 GIF（选区屏幕录像）",     &CaptureOverlay::onRecord },
        {IcQr,        "识别选区中的二维码",            &CaptureOverlay::onQrDecode },
        {IcDropper,   "取色（放大镜选像素，复制 HEX）", &CaptureOverlay::onColorPick },
        {IcOcr,       "OCR 文字提取（识别选区文字）",  &CaptureOverlay::onOcr,       true, false, "OCR" },
        {IcTranslate, "截图翻译（识别并翻译）",        &CaptureOverlay::onTranslate, true, false, "翻译" },
        {IcClose,     "取消（Esc）",                  &CaptureOverlay::onCancel,    false, true },
    };
    int itemIdx = 0;
    for (const auto& it : items) {
        if (itemIdx == 3 || itemIdx == 7 || itemIdx == 9)
            divider();   // 基础动作、选区增强、OCR/翻译主操作、关闭各自独立成组
        auto* b = mk(makeIcon(it.ic, it.feature ? kIconFeature : kIconInk),
                     QString::fromUtf8(it.tip), false);
        if (it.label) {
            b->setText(QString::fromUtf8(it.label));
            b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            b->setFixedSize(it.feature && itemIdx == 9 ? 78 : 72, kBtnSize.height());
        }
        if (it.feature)
            b->setProperty("feature", true);
        if (it.close)
            b->setObjectName(QStringLiteral("capClose"));
        connect(b, &QToolButton::clicked, this, it.slot);
        if (it.feature)
            b->style()->unpolish(b), b->style()->polish(b);
        ++itemIdx;
    }

    // 带二级菜单的按钮右下角叠放小箭头（自行绘制，位置稳定可见）
    const QPixmap chevron = chevronDown();
    for (QToolButton* b : bar->findChildren<QToolButton*>()) {
        if (!b->property("groupBtn").toBool())
            continue;
        auto* tip = new QLabel(b);
        tip->setPixmap(chevron);
        tip->setStyleSheet(QStringLiteral("background:transparent;"));
        tip->setAttribute(Qt::WA_TransparentForMouseEvents);
        tip->adjustSize();
        tip->move(b->width() - tip->width() - 2, b->height() - tip->height() - 3);
    }

    bar->adjustSize();
    bar->hide();
    m_toolbar = bar;
    updateColorButton();
    updateUndoButtons();
    syncToolButtons();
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
    m_colorBtn->setIcon(QIcon(colorSwatch(m_annoColor, 20)));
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
        p.setPen(QPen(Qt::white, 1));
        p.setBrush(accent);
        for (const QPoint& pt : handlePoints(r))
            p.drawRect(QRect(pt - QPoint(kHandleSize / 2, kHandleSize / 2),
                             QSize(kHandleSize, kHandleSize)));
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
    canvas.fill(QColor(20, 20, 24));
    {
        QPainter cp(&canvas);
        cp.drawImage(src.topLeft() - srcFull.topLeft(), m_shotImage, src);
    }

    p.save();
    p.setPen(QPen(QColor(0, 0, 0, 180), 1));
    p.setBrush(QColor(20, 20, 24));
    p.drawRect(QRect(anchor, QSize(box, box)));
    p.setRenderHint(QPainter::SmoothPixmapTransform, false);
    p.drawImage(QRect(anchor, QSize(box, box)), canvas);
    p.setPen(QColor(45, 136, 255, 220));
    const int cx = anchor.x() + box / 2;
    const int cy = anchor.y() + box / 2;
    p.drawLine(cx, anchor.y(), cx, anchor.y() + box);
    p.drawLine(anchor.x(), cy, anchor.x() + box, cy);
    p.setPen(Qt::white);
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
    p.setPen(QPen(QColor(0, 0, 0, 180), 1));
    p.setBrush(QColor(20, 20, 24, 225));
    p.drawRect(QRect(ipos, tsz));
    p.setPen(Qt::white);
    p.setFont(f);
    p.drawText(QRect(ipos, tsz), Qt::AlignCenter, info);
    p.restore();
}

void CaptureOverlay::drawHint(QPainter& p) const
{
    const QString hint = QStringLiteral(
        "拖拽选区 · 单击选窗口 · Enter/双击复制 · Esc 取消 · Tab 上次选区 · 方向键微调（Shift 加速 · Ctrl 缩放）");
    QFont f = font();
    f.setPointSizeF(10);
    const QFontMetrics fm(f);
    const QSize tsz(fm.horizontalAdvance(hint) + 24, fm.height() + 12);
    const QPoint pos(qBound(0, 16, qMax(0, width() - tsz.width())),
                     qBound(0, height() - tsz.height() - 16,
                            qMax(0, height() - tsz.height())));
    p.setPen(QPen(QColor(255, 255, 255, 28), 1));
    p.setBrush(QColor(22, 24, 30, 210));
    p.drawRoundedRect(QRectF(QRect(pos, tsz)), 8, 8);
    p.setPen(QColor(232, 232, 240));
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
    }
    update();
    e->accept();
}

void CaptureOverlay::mouseDoubleClickEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton || m_tool != Tool::Select || m_finished)
        return;
    if (m_state == State::Selected && normalizedSel().contains(e->pos())) {
        onCopy();
    } else if (m_state == State::Idle) {
        const QRect wr = m_windowRect.isValid() ? m_windowRect : detectWindowRect();
        if (wr.isValid()) {
            // 双击窗口：直接选中并复制
            setSelected(wr, true);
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
        "background:#FFFFFF; border:1px solid #2D88FF; border-radius:2px; padding:2px 4px;"));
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
            onCopy();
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
    m_toolbar->show();
    m_toolbar->adjustSize();
    m_sizeLabel->show();
    placeToolbar();
    setFocus();
    update();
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
