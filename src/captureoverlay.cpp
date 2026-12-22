#include "captureoverlay.h"

#include "appsettings.h"
#include "pinwindow.h"
#include "resultpanel.h"

#include <QBuffer>
#include <QButtonGroup>
#include <QClipboard>
#include <QColorDialog>
#include <QCursor>
#include <QDateTime>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMargins>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QScreen>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>

#include <windows.h>
#include <dwmapi.h>

#include <cmath>

namespace {
const QColor kAccent(45, 136, 255);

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
    return r;
}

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

// ---- 程序化绘制工具栏图标（24×24 逻辑网格，按多档分辨率输出保证清晰） ----
enum IconId {
    IcSelect, IcRect, IcEllipse, IcLine, IcArrow, IcArrowBoth, IcPen, IcHighlight,
    IcMosaic, IcText, IcCopy, IcSave, IcPin, IcOcr, IcTranslate, IcClose, IcUndo, IcRedo,
};

const QColor kIconInk(232, 234, 242);
const QColor kIconFeature(143, 199, 255);

// 在 24×24 坐标系内绘制单个图标；ink 为线条/填充色
void paintToolIcon(QPainter& p, IconId id, const QColor& ink)
{
    QPen pen(ink, 1.8);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    // 实心箭头头部
    auto head = [&](const QPointF& tip, const QPointF& dir, qreal size) {
        p.save();
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        paintArrowHead(p, tip, dir, size);
        p.restore();
    };
    const qreal s = std::sqrt(0.5);
    const QPointF d(s, -s);

    switch (id) {
    case IcSelect: {
        // 经典鼠标指针（实心，便于与标注工具区分）
        QPainterPath cur;
        cur.moveTo(5.6, 3.0);
        cur.lineTo(5.6, 19.2);
        cur.lineTo(9.7, 15.4);
        cur.lineTo(12.2, 21.0);
        cur.lineTo(14.8, 19.8);
        cur.lineTo(12.2, 14.3);
        cur.lineTo(17.8, 14.0);
        cur.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        p.drawPath(cur);
        break;
    }
    case IcRect:
        p.drawRoundedRect(QRectF(4.2, 6.3, 15.6, 11.4), 1.8, 1.8);
        break;
    case IcEllipse:
        p.drawEllipse(QRectF(4.2, 6.3, 15.6, 11.4));
        break;
    case IcLine:
        p.drawLine(QPointF(5.5, 18.5), QPointF(18.5, 5.5));
        break;
    case IcArrow:
        p.drawLine(QPointF(6.5, 17.5), QPointF(15.6, 8.4));
        head(QPointF(18.6, 5.4), d, 7.0);
        break;
    case IcArrowBoth:
        p.drawLine(QPointF(7.5, 16.5), QPointF(16.5, 7.5));
        head(QPointF(18.8, 5.2), d, 7.0);
        head(QPointF(5.2, 18.8), -d, 7.0);
        break;
    case IcPen: {
        QPainterPath path;
        path.moveTo(4.0, 16.8);
        path.cubicTo(6.8, 9.6, 9.8, 19.6, 12.6, 13.4);
        path.cubicTo(14.0, 10.2, 16.2, 8.2, 20.2, 9.4);
        p.drawPath(path);
        break;
    }
    case IcHighlight: {
        QPen hp(QColor(255, 214, 64, 220), 6.0);
        hp.setCapStyle(Qt::RoundCap);
        p.setPen(hp);
        p.drawLine(QPointF(5.6, 16.8), QPointF(14.8, 13.0));
        p.setPen(pen);
        p.drawLine(QPointF(15.0, 12.9), QPointF(19.6, 11.0));
        break;
    }
    case IcMosaic: {
        p.setPen(Qt::NoPen);
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 4; ++c) {
                const bool on = (r + c) % 2 == 0;
                p.setBrush(on ? ink : QColor(104, 110, 128));
                p.drawRect(QRectF(4.0 + c * 4.0, 6.0 + r * 4.0, 4.0, 4.0));
            }
        }
        break;
    }
    case IcText: {
        QPen tp(ink, 2.2);
        tp.setCapStyle(Qt::RoundCap);
        p.setPen(tp);
        p.drawLine(QPointF(5.2, 6.0), QPointF(18.8, 6.0));
        p.drawLine(QPointF(12.0, 6.0), QPointF(12.0, 18.4));
        p.drawLine(QPointF(8.8, 18.6), QPointF(15.2, 18.6));
        break;
    }
    case IcCopy: {
        QPainterPath back, front, cut;
        back.addRoundedRect(QRectF(7.6, 4.2, 12.2, 12.2), 2.2, 2.2);
        front.addRoundedRect(QRectF(4.2, 7.6, 12.2, 12.2), 2.2, 2.2);
        cut.addRoundedRect(QRectF(2.6, 6.0, 15.4, 15.4), 3.2, 3.2);
        p.drawPath(front);
        p.drawPath(back.subtracted(cut));
        break;
    }
    case IcSave:
        p.drawLine(QPointF(12, 4.2), QPointF(12, 14.6));
        head(QPointF(12, 17.6), QPointF(0, 1), 6.0);
        {
            QPainterPath tray;
            tray.moveTo(4.6, 14.8);
            tray.lineTo(4.6, 17.6);
            tray.quadTo(4.6, 19.8, 6.8, 19.8);
            tray.lineTo(17.2, 19.8);
            tray.quadTo(19.4, 19.8, 19.4, 17.6);
            tray.lineTo(19.4, 14.8);
            p.drawPath(tray);
        }
        break;
    case IcPin: {
        // 地图钉：明确表达“贴到屏幕上”，不再与放大镜混淆
        QPainterPath pin;
        pin.moveTo(12, 21);
        pin.cubicTo(8.6, 17.3, 5.4, 13.8, 5.4, 9.8);
        pin.cubicTo(5.4, 6.0, 8.3, 3.2, 12, 3.2);
        pin.cubicTo(15.7, 3.2, 18.6, 6.0, 18.6, 9.8);
        pin.cubicTo(18.6, 13.8, 15.4, 17.3, 12, 21);
        pin.closeSubpath();
        p.drawPath(pin);
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        p.drawEllipse(QPointF(12, 9.7), 2.1, 2.1);
        break;
    }
    case IcOcr: {
        // 扫描取景框 + 多行文本：一眼识别为“OCR 文字提取”
        QPainterPath corners;
        corners.moveTo(3.0, 7.6);
        corners.lineTo(3.0, 5.0);
        corners.quadTo(3.0, 3.0, 5.0, 3.0);
        corners.lineTo(7.6, 3.0);
        corners.moveTo(16.4, 3.0);
        corners.lineTo(19.0, 3.0);
        corners.quadTo(21.0, 3.0, 21.0, 5.0);
        corners.lineTo(21.0, 7.6);
        corners.moveTo(3.0, 16.4);
        corners.lineTo(3.0, 19.0);
        corners.quadTo(3.0, 21.0, 5.0, 21.0);
        corners.lineTo(7.6, 21.0);
        corners.moveTo(16.4, 21.0);
        corners.lineTo(19.0, 21.0);
        corners.quadTo(21.0, 21.0, 21.0, 19.0);
        corners.lineTo(21.0, 16.4);
        p.drawPath(corners);

        QPen linePen(ink, 2.0);
        linePen.setCapStyle(Qt::RoundCap);
        p.setPen(linePen);
        p.drawLine(QPointF(7.6, 8.6), QPointF(16.4, 8.6));
        p.drawLine(QPointF(7.6, 12.0), QPointF(14.6, 12.0));
        p.drawLine(QPointF(7.6, 15.4), QPointF(12.8, 15.4));
        break;
    }
    case IcTranslate: {
        // 对角线排布的 A / 文：与 OCR 扫描框区分开
        QFont fa(QStringLiteral("Segoe UI"));
        fa.setPixelSize(12);
        fa.setBold(true);
        p.setFont(fa);
        p.setPen(ink);
        p.drawText(QRectF(0.4, 1.0, 12.0, 12.0), Qt::AlignCenter, QStringLiteral("A"));
        QFont fw(QStringLiteral("Microsoft YaHei UI"));
        fw.setPixelSize(11);
        fw.setBold(true);
        p.setFont(fw);
        p.drawText(QRectF(10.0, 9.8, 13.6, 13.0), Qt::AlignCenter, QStringLiteral("文"));
        break;
    }
    case IcClose:
        p.drawLine(QPointF(6.8, 6.8), QPointF(17.2, 17.2));
        p.drawLine(QPointF(17.2, 6.8), QPointF(6.8, 17.2));
        break;
    case IcUndo: {
        QPainterPath arc;
        arc.moveTo(4.2, 9.0);
        arc.lineTo(13.2, 9.0);
        arc.cubicTo(16.6, 9.0, 19.2, 11.5, 19.2, 14.7);
        arc.cubicTo(19.2, 17.9, 16.6, 20.4, 13.2, 20.4);
        arc.lineTo(9.5, 20.4);
        p.drawPath(arc);
        p.drawLine(QPointF(8.2, 5.0), QPointF(4.2, 9.0));
        p.drawLine(QPointF(8.2, 13.0), QPointF(4.2, 9.0));
        break;
    }
    case IcRedo: {
        QPainterPath arc;
        arc.moveTo(19.8, 9.0);
        arc.lineTo(10.8, 9.0);
        arc.cubicTo(7.4, 9.0, 4.8, 11.5, 4.8, 14.7);
        arc.cubicTo(4.8, 17.9, 7.4, 20.4, 10.8, 20.4);
        arc.lineTo(14.5, 20.4);
        p.drawPath(arc);
        p.drawLine(QPointF(15.8, 5.0), QPointF(19.8, 9.0));
        p.drawLine(QPointF(15.8, 13.0), QPointF(19.8, 9.0));
        break;
    }
    }
}

QIcon makeIcon(IconId id, const QColor& ink = kIconInk)
{
    QIcon ic;
    for (int px : {20, 40, 60, 80}) {
        QPixmap pm(px, px);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        p.scale(px / 24.0, px / 24.0);
        paintToolIcon(p, id, ink);
        p.end();
        ic.addPixmap(pm);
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
    }
    return QIcon();
}

QPixmap colorSwatch(const QColor& c, int size)
{
    QPixmap pm(size, size);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(QColor(0, 0, 0, 70), 1));
    p.setBrush(c);
    p.drawRoundedRect(QRectF(0.5, 0.5, size - 1.0, size - 1.0), 3, 3);
    p.end();
    return pm;
}

QIcon widthIcon(int w)
{
    QPixmap pm(32, 10);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    QPen pen(QColor(232, 232, 240), w);
    pen.setCapStyle(Qt::RoundCap);
    p.setPen(pen);
    p.drawLine(3, 5, 29, 5);
    p.end();
    return QIcon(pm);
}
} // namespace

CaptureOverlay::CaptureOverlay(QScreen* screen, const AppSettings* settings, QWidget* parent)
    : QWidget(parent)
    , m_screen(screen)
    , m_settings(settings)
{
    Q_ASSERT(screen);
    m_dpr = screen->devicePixelRatio();

    // 先截图（此时自身窗口尚未显示，不会把自己拍进去）
    m_shot = screen->grabWindow(0);
    m_shotImage = m_shot.toImage();
    // toImage() 会继承 DPR 元数据，导致后续 drawImage 按逻辑坐标解析
    // 物理像素的源矩形（取样越界→放大镜/马赛克全黑）。统一抹掉。
    m_shotImage.setDevicePixelRatio(1.0);

    setScreen(screen);
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setGeometry(screen->geometry());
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
    const QRect n = logical.normalized();
    QRect r(qRound(n.x() * m_dpr), qRound(n.y() * m_dpr),
            qRound(n.width() * m_dpr), qRound(n.height() * m_dpr));
    return r.intersected(m_shotImage.rect());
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
QRect CaptureOverlay::detectWindowRect() const
{
    POINT p{};
    if (!GetCursorPos(&p))
        return {};
    HWND h = WindowFromPoint(p);
    if (!h)
        return {};
    h = (HWND)GetAncestor(h, GA_ROOT);
    if (!h)
        return {};

    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId())
        return {};
    if (!IsWindowVisible(h) || IsIconic(h))
        return {};

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
        return {};

    RECT r{};
    if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r)))) {
        if (!GetWindowRect(h, &r))
            return {};
    }

    HMONITOR mon = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(MONITORINFO);
    if (!GetMonitorInfo(mon, &mi))
        return {};

    // 物理像素 -> 本窗口逻辑坐标
    const QRectF sg = m_screen->geometry();
    const QPointF tl(sg.left() + (r.left - mi.rcMonitor.left) / m_dpr,
                     sg.top() + (r.top - mi.rcMonitor.top) / m_dpr);
    const QPointF br(sg.left() + (r.right - mi.rcMonitor.left) / m_dpr,
                     sg.top() + (r.bottom - mi.rcMonitor.top) / m_dpr);
    const QRect out = QRectF(tl, br).toAlignedRect().intersected(rect());
    if (out.width() < 8 || out.height() < 8)
        return {};
    return out;
}

// ---------------------------------------------------------------- 工具栏
void CaptureOverlay::buildToolbar()
{
    auto* bar = new QFrame(this);
    bar->setObjectName(QStringLiteral("capToolbar"));
    bar->setStyleSheet(QStringLiteral(
        "#capToolbar { background:#1E212A; border:1px solid #363B4A; border-radius:12px; }"
        "#capToolbar QToolButton { background:transparent; border:none; border-radius:8px; }"
        "#capToolbar QToolButton:hover { background:#2C303C; }"
        "#capToolbar QToolButton:pressed { background:#3A3F4E; }"
        "#capToolbar QToolButton:checked { background:#2D88FF; }"
        "#capToolbar QToolButton:checked:hover { background:#3D92FF; }"
        "#capToolbar QToolButton:disabled { background:transparent; }"
        "#capToolbar QToolButton[feature=\"true\"] { background:#22344F; }"
        "#capToolbar QToolButton[feature=\"true\"]:hover { background:#2B4569; }"
        "#capToolbar QToolButton[feature=\"true\"]:pressed { background:#345582; }"
        "#capToolbar QToolButton#capClose:hover { background:#C94141; }"
        "#capToolbar QToolButton#capClose:pressed { background:#A83232; }"
        "#capToolbar QToolButton[groupBtn=\"true\"] { padding-right:5px; }"
        "#capToolbar QToolButton[groupBtn=\"true\"]::menu-button {"
        "  width:13px; border:none; background:transparent; }"
        "#capToolbar QToolButton[groupBtn=\"true\"]::menu-indicator {"
        "  image:none; width:0px; height:0px; }"
        "#capToolbar QFrame[divider=\"true\"] { background:#3B4050; }"));
    auto* shadow = new QGraphicsDropShadowEffect(bar);
    shadow->setBlurRadius(30);
    shadow->setOffset(0, 6);
    shadow->setColor(QColor(0, 0, 0, 140));
    bar->setGraphicsEffect(shadow);
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(7, 5, 7, 5);
    row->setSpacing(2);
    const QSize kBtnSize(34, 34);
    const QSize kIconSize(20, 20);

    // 通用按钮工厂（纯图标）
    auto mk = [this, bar, &row, kBtnSize, kIconSize](const QIcon& icon, const QString& tip, bool checkable) {
        auto* b = new QToolButton(bar);
        b->setIcon(icon);
        b->setIconSize(kIconSize);
        b->setFixedSize(kBtnSize);
        b->setToolTip(tip);
        b->setCursor(Qt::PointingHandCursor);
        b->setCheckable(checkable);
        row->addWidget(b);
        return b;
    };
    auto divider = [bar, &row]() {
        row->addSpacing(4);
        auto* d = new QFrame(bar);
        d->setProperty("divider", true);
        d->setFixedSize(1, 22);
        row->addWidget(d);
        row->addSpacing(4);
    };
    // 分组按钮（主键=上次子工具，右侧小箭头展开二级菜单）
    auto mkGroup = [this, bar, &row, kBtnSize, kIconSize](QToolButton** btn, const QString& tip) {
        auto* b = new QToolButton(bar);
        b->setIconSize(kIconSize);
        b->setFixedSize(kBtnSize);
        b->setToolTip(tip);
        b->setCursor(Qt::PointingHandCursor);
        b->setCheckable(true);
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
        for (const auto& [t, name] : std::initializer_list<std::pair<Tool, const char*>>{
                 {Tool::Rect, "矩形"}, {Tool::Ellipse, "椭圆"}}) {
            auto* act = menu->addAction(iconForTool(t), QString::fromUtf8(name));
            connect(act, &QAction::triggered, this, [this, t] { setGroupTool(t); });
        }
        m_shapeBtn->setMenu(menu);
        connect(m_shapeBtn, &QToolButton::clicked, this, [this] { setTool(m_groupShape); });
    }

    mkGroup(&m_lineBtn, QStringLiteral("线条：箭头 / 双箭头 / 直线"));
    {
        auto* menu = new QMenu(m_lineBtn);
        for (const auto& [t, name] : std::initializer_list<std::pair<Tool, const char*>>{
                 {Tool::Arrow, "箭头"}, {Tool::ArrowBoth, "双箭头"}, {Tool::Line, "直线"}}) {
            auto* act = menu->addAction(iconForTool(t), QString::fromUtf8(name));
            connect(act, &QAction::triggered, this, [this, t] { setGroupTool(t); });
        }
        m_lineBtn->setMenu(menu);
        connect(m_lineBtn, &QToolButton::clicked, this, [this] { setTool(m_groupLine); });
    }

    mkGroup(&m_penBtn, QStringLiteral("画笔：自由绘制 / 荧光笔"));
    {
        auto* menu = new QMenu(m_penBtn);
        for (const auto& [t, name] : std::initializer_list<std::pair<Tool, const char*>>{
                 {Tool::Pen, "画笔"}, {Tool::Highlight, "荧光笔"}}) {
            auto* act = menu->addAction(iconForTool(t), QString::fromUtf8(name));
            connect(act, &QAction::triggered, this, [this, t] { setGroupTool(t); });
        }
        m_penBtn->setMenu(menu);
        connect(m_penBtn, &QToolButton::clicked, this, [this] { setTool(m_groupPen); });
    }

    m_mosaicBtn = mk(iconForTool(Tool::Mosaic), QStringLiteral("马赛克：拖拽区域打码"), true);
    connect(m_mosaicBtn, &QToolButton::clicked, this, [this] { setTool(Tool::Mosaic); });

    m_textBtn = mk(iconForTool(Tool::Text), QStringLiteral("文字：点击位置输入"), true);
    connect(m_textBtn, &QToolButton::clicked, this, [this] { setTool(Tool::Text); });

    divider();

    // ---- 颜色 ----
    m_colorBtn = new QToolButton(bar);
    m_colorBtn->setToolTip(QStringLiteral("颜色（含自定义）"));
    m_colorBtn->setCursor(Qt::PointingHandCursor);
    m_colorBtn->setFixedSize(kBtnSize);
    m_colorBtn->setPopupMode(QToolButton::InstantPopup);
    m_colorBtn->setProperty("groupBtn", true);
    {
        auto* menu = new QMenu(m_colorBtn);
        const QColor colors[] = {
            {255, 59, 48}, {255, 149, 0}, {255, 204, 0}, {52, 199, 89},
            {0, 122, 255}, {88, 86, 214}, {255, 255, 255}, {0, 0, 0},
        };
        for (const QColor& c : colors) {
            auto* act = menu->addAction(QIcon(colorSwatch(c, 14)), c.name());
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
        });
        m_colorBtn->setMenu(menu);
    }
    row->addWidget(m_colorBtn);

    // ---- 粗细 ----
    m_widthBtn = new QToolButton(bar);
    m_widthBtn->setToolTip(QStringLiteral("笔宽 / 字号"));
    m_widthBtn->setCursor(Qt::PointingHandCursor);
    m_widthBtn->setFixedSize(kBtnSize);
    m_widthBtn->setPopupMode(QToolButton::InstantPopup);
    m_widthBtn->setProperty("groupBtn", true);
    {
        auto* menu = new QMenu(m_widthBtn);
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
                for (QAction* a : act->menu()->actions())
                    a->setChecked(a == act);
            });
        }
        m_widthBtn->setMenu(menu);
        m_widthBtn->setIcon(widthIcon(m_annoWidth));
        m_widthBtn->setIconSize(QSize(24, 10));
    }
    row->addWidget(m_widthBtn);

    m_undoBtn = mk(makeIcon(IcUndo), QStringLiteral("撤销 (Ctrl+Z)"), false);
    connect(m_undoBtn, &QToolButton::clicked, this, &CaptureOverlay::undoAnno);
    m_redoBtn = mk(makeIcon(IcRedo), QStringLiteral("重做 (Ctrl+Y)"), false);
    connect(m_redoBtn, &QToolButton::clicked, this, &CaptureOverlay::redoAnno);

    divider();

    // ---- 动作：复制 / 保存 / 贴图 | OCR 文字提取 / 截图翻译 | 取消 ----
    struct Item {
        IconId ic; const char* tip; void (CaptureOverlay::*slot)();
        bool feature = false; bool close = false;
    };
    const Item items[] = {
        {IcCopy,      "复制到剪贴板（Enter / 双击）", &CaptureOverlay::onCopy },
        {IcSave,      "保存为文件（Ctrl+S）",         &CaptureOverlay::onSave },
        {IcPin,       "贴图到屏幕（Pin）",            &CaptureOverlay::onPin },
        {IcOcr,       "OCR 文字提取（识别选区文字）",  &CaptureOverlay::onOcr,       true },
        {IcTranslate, "截图翻译（识别并翻译）",        &CaptureOverlay::onTranslate, true },
        {IcClose,     "取消（Esc）",                  &CaptureOverlay::onCancel,    false, true },
    };
    int itemIdx = 0;
    for (const auto& it : items) {
        if (itemIdx == 3)
            divider();   // 把 OCR / 翻译作为独立功能组突出显示
        auto* b = mk(makeIcon(it.ic, it.feature ? kIconFeature : kIconInk),
                     QString::fromUtf8(it.tip), false);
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
    const QPixmap chevron = QPixmap(QStringLiteral(":/icons/chevron-down.png"))
                                .scaled(8, 8, Qt::KeepAspectRatio, Qt::SmoothTransformation);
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
    m_colorBtn->setIcon(QIcon(colorSwatch(m_annoColor, 16)));
    m_colorBtn->setIconSize(QSize(16, 16));
}

void CaptureOverlay::updateUndoButtons()
{
    m_undoBtn->setEnabled(!m_undoStack.isEmpty());
    m_redoBtn->setEnabled(!m_redoStack.isEmpty());
}

void CaptureOverlay::placeToolbar()
{
    if (!m_toolbar || !m_toolbar->isVisible())
        return;
    const QRect sel = normalizedSel();
    const QSize ts = m_toolbar->size();
    QPoint pos(sel.left(), sel.bottom() + 10);
    if (pos.y() + ts.height() > height())
        pos.setY(sel.top() - ts.height() - 10);
    pos.setX(qBound(0, pos.x(), width() - ts.width()));
    m_toolbar->move(pos);

    m_sizeLabel->setText(QStringLiteral("%1 × %2")
                             .arg(qRound(sel.width() * m_dpr))
                             .arg(qRound(sel.height() * m_dpr)));
    const QSize ls = m_sizeLabel->sizeHint();
    m_sizeLabel->resize(ls);
    QPoint sp(sel.left(), sel.top() - ls.height() - 6);
    if (sp.y() < 0)
        sp.setY(sel.top() + 6);
    sp.setX(qBound(0, sp.x(), width() - ls.width()));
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
    QPen pen(kAccent, 1);
    pen.setStyle(dashed ? Qt::DashLine : Qt::SolidLine);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.drawRect(r.adjusted(0, 0, -1, -1));

    if (!dashed) {
        p.setPen(QPen(Qt::white, 1));
        p.setBrush(kAccent);
        for (const QPoint& pt : handlePoints(r))
            p.drawRect(QRect(pt - QPoint(kHandleSize / 2, kHandleSize / 2),
                             QSize(kHandleSize, kHandleSize)));
    }
}

void CaptureOverlay::drawMagnifier(QPainter& p) const
{
    if (!m_shotImage.rect().contains(QPoint(qRound(m_cursorLocal.x() * m_dpr),
                                            qRound(m_cursorLocal.y() * m_dpr))))
        return;

    const int n = 11;      // 取样像素数（奇数）
    const int zoom = 10;
    const int box = n * zoom;

    QPoint anchor(qRound(m_cursorLocal.x() + 18), qRound(m_cursorLocal.y() + 18));
    if (anchor.x() + box > width())
        anchor.setX(qRound(m_cursorLocal.x()) - 18 - box);
    if (anchor.y() + box > height())
        anchor.setY(qRound(m_cursorLocal.y()) - 18 - box);

    const QPoint phys(qRound(m_cursorLocal.x() * m_dpr), qRound(m_cursorLocal.y() * m_dpr));
    QRect src(phys.x() - n / 2, phys.y() - n / 2, n, n);
    src = src.intersected(m_shotImage.rect());
    if (src.isEmpty())
        return;

    p.save();
    p.setPen(QPen(QColor(0, 0, 0, 180), 1));
    p.setBrush(QColor(20, 20, 24));
    p.drawRect(QRect(anchor, QSize(box, box)));
    p.drawImage(QRect(anchor, QSize(box, box)), m_shotImage, src);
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
        "拖拽选择区域 · 单击选中窗口 · Enter/双击 复制 · Esc 取消");
    QFont f = font();
    f.setPointSizeF(10);
    const QFontMetrics fm(f);
    const QSize tsz(fm.horizontalAdvance(hint) + 24, fm.height() + 12);
    const QPoint pos(16, height() - tsz.height() - 16);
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
        const int bw = qMax(1, lr.width() / 10);
        const int bh = qMax(1, lr.height() / 10);
        const QImage coarse = m_shotImage.copy(phys)
                                  .scaled(bw, bh, Qt::IgnoreAspectRatio, Qt::FastTransformation);
        const QImage big = coarse.scaled(phys.width(), phys.height(),
                                         Qt::IgnoreAspectRatio, Qt::FastTransformation);
        p.drawImage(lr, big);
        break;
    }
    case AnnoItem::Text: {
        QFont f = font();
        f.setPixelSize(fontPxFor(a.width));
        p.setFont(f);
        p.setPen(a.color);
        p.drawText(a.textPos, a.text);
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
        QRect r(a.textPos, fm.size(0, a.text));
        return r.adjusted(-3, -3, 3, 3);
    }
    }
    return {};
}

int CaptureOverlay::hitAnno(const QPoint& p) const
{
    for (int i = m_annos.size() - 1; i >= 0; --i) {
        const QRect b = annoBounding(m_annos[i]);
        if (!b.isNull() && b.adjusted(-3, -3, 3, 3).contains(p))
            return i;
    }
    return -1;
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
        // 标注内容（限制在选区内）
        p.save();
        p.setClipRect(sel);
        for (const AnnoItem& a : m_annos)
            drawAnno(p, a);
        if (m_drawingAnno)
            drawAnno(p, m_activeItem);
        p.restore();
        // 边框与手柄（非选择工具/绘制中不显示手柄）
        const bool handles = (m_tool == Tool::Select) && !m_drawingAnno && !m_movingAnno;
        drawChrome(p, sel, !handles);
        // 选中标注的虚线框
        if (m_tool == Tool::Select && m_hitAnnoIndex >= 0 && m_hitAnnoIndex < m_annos.size()) {
            QPen dp(kAccent, 1, Qt::DashLine);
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

void CaptureOverlay::mousePressEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton)
        return;
    const QPoint pos = e->pos();
    m_pressPt = pos;
    m_pressGlobal = e->globalPosition().toPoint();

    // 文字输入中：单击任意处先提交文字
    if (m_textEdit) {
        commitTextEdit();
        e->accept();
        return;
    }

    if (m_state == State::Selected) {
        const QRect sel = normalizedSel();

        // 标注工具：开始绘制
        if (m_tool != Tool::Select) {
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
            default: break;
            }
            m_drawingAnno = (m_tool != Tool::Text);
            update();
            e->accept();
            return;
        }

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
            e->accept();
            update();
            return;
        }
        // 选区外：重新开始框选
        m_toolbar->hide();
        m_sizeLabel->hide();
        m_hitAnnoIndex = -1;
    }

    m_state = State::Dragging;
    m_sel = QRect(pos, QSize(0, 0));
    update();
    e->accept();
}

void CaptureOverlay::mouseMoveEvent(QMouseEvent* e)
{
    m_cursorLocal = e->position();

    if (m_drawingAnno) {
        const QPoint pos = e->pos();
        switch (m_activeItem.kind) {
        case AnnoItem::Rect:
        case AnnoItem::Ellipse:
        case AnnoItem::Mosaic:
            m_activeItem.rect = QRect(m_annoStart, pos);
            break;
        case AnnoItem::Line:
        case AnnoItem::Arrow:
        case AnnoItem::ArrowBoth:
            m_activeItem.p2 = pos;
            break;
        case AnnoItem::Pen:
        case AnnoItem::Highlight:
            if (m_activeItem.points.isEmpty() || (m_activeItem.points.last() - pos).manhattanLength() >= 2)
                m_activeItem.points << pos;
            break;
        default:
            break;
        }
        update();
        e->accept();
        return;
    }
    if (m_movingAnno && m_hitAnnoIndex >= 0 && m_hitAnnoIndex < m_annos.size()) {
        m_annos[m_hitAnnoIndex] = translatedItem(m_activeItem, e->pos() - m_pressPt);
        update();
        e->accept();
        return;
    }

    switch (m_state) {
    case State::Idle:
        m_windowRect = detectWindowRect();
        break;
    case State::Dragging:
        m_sel = QRect(m_pressPt, e->pos());
        break;
    case State::Moving:
        m_sel = m_startSel.translated(e->pos() - m_pressPt);
        placeToolbar();
        break;
    case State::Resizing: {
        const QPoint e2 = e->pos();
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
        }
        if (r.width() < 0) r.setLeft(r.right());
        if (r.height() < 0) r.setTop(r.bottom());
        m_sel = r.normalized();
        placeToolbar();
        break;
    }
    case State::Selected:
        break;
    }
    update();
    e->accept();
}

void CaptureOverlay::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton)
        return;

    if (m_drawingAnno) {
        bool valid = false;
        const QRect nr = m_activeItem.rect.normalized();
        switch (m_activeItem.kind) {
        case AnnoItem::Rect:
        case AnnoItem::Ellipse:
            valid = nr.width() >= 3 && nr.height() >= 3;
            break;
        case AnnoItem::Mosaic:
            valid = nr.width() >= 6 && nr.height() >= 6;
            break;
        case AnnoItem::Line:
        case AnnoItem::Arrow:
        case AnnoItem::ArrowBoth:
            valid = QLineF(m_activeItem.p1, m_activeItem.p2).length() >= 6;
            break;
        case AnnoItem::Pen:
        case AnnoItem::Highlight:
            valid = !m_activeItem.points.isEmpty()
                    && QPolygon(m_activeItem.points).boundingRect().width() + QPolygon(m_activeItem.points).boundingRect().height() >= 4;
            break;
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
        const bool moved = (e->globalPosition().toPoint() - m_pressGlobal).manhattanLength() >= 3;
        if (moved && m_hitAnnoIndex >= 0 && m_hitAnnoIndex < m_annos.size()) {
            // 撤销栈记录移动前状态
            QList<AnnoItem> before = m_annos;
            before[m_hitAnnoIndex] = m_activeItem;
            m_undoStack.append(before);
            m_redoStack.clear();
            updateUndoButtons();
        }
        m_movingAnno = false;
        update();
        e->accept();
        return;
    }

    if (m_state == State::Dragging) {
        const QRect r = normalizedSel();
        if (r.width() < 4 && r.height() < 4) {
            // 单击：选中光标处窗口
            const QRect wr = m_windowRect.isValid() ? m_windowRect : detectWindowRect();
            if (wr.isValid()) {
                setSelected(wr);
            } else {
                m_state = State::Idle;
                m_sel = QRect();
            }
        } else {
            setSelected(r);
        }
    } else if (m_state == State::Moving || m_state == State::Resizing) {
        if ((e->globalPosition().toPoint() - m_pressGlobal).manhattanLength() < 3) {
            // 原地单击：确认复制
            onCopy();
            return;
        }
        m_state = State::Selected;
        placeToolbar();
    }
    update();
    e->accept();
}

void CaptureOverlay::mouseDoubleClickEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton || m_tool != Tool::Select)
        return;
    if (m_state == State::Selected) {
        onCopy();
    } else if (m_state == State::Idle && m_windowRect.isValid()) {
        // 双击窗口：直接选中并复制
        setSelected(m_windowRect);
        onCopy();
    }
}

// ---------------------------------------------------------------- 文字输入
void CaptureOverlay::startTextEdit(const QPoint& at)
{
    commitTextEdit();
    m_pendingTextPos = at;
    m_textEdit = new QLineEdit(this);
    m_textEdit->setObjectName(QStringLiteral("annoText"));
    QFont f = font();
    f.setPixelSize(fontPxFor(m_annoWidth));
    m_textEdit->setFont(f);
    m_textEdit->setStyleSheet(QStringLiteral(
        "background:#FFFFFF; border:1px solid #2D88FF; border-radius:2px; padding:2px 4px;"));
    m_textEdit->setFixedWidth(qMax(120, width() - at.x() - 8));
    m_textEdit->move(at);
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
            return true;
        }
    }
    return QWidget::eventFilter(obj, ev);
}

// ---------------------------------------------------------------- 撤销 / 工具
void CaptureOverlay::pushUndo()
{
    m_undoStack.append(m_annos);
    m_redoStack.clear();
    updateUndoButtons();
}

void CaptureOverlay::undoAnno()
{
    if (m_undoStack.isEmpty())
        return;
    commitTextEdit();
    m_redoStack.append(m_annos);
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

void CaptureOverlay::setSelected(const QRect& r)
{
    m_state = State::Selected;
    m_sel = r;
    m_toolbar->show();
    m_toolbar->adjustSize();
    m_sizeLabel->show();
    placeToolbar();
    update();
}

// ---------------------------------------------------------------- 动作
void CaptureOverlay::finish()
{
    hide();
    emit finished();
    deleteLater();
}

void CaptureOverlay::onCopy()
{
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
    finish();
}

void CaptureOverlay::onSave()
{
    const QImage img = finalImage();
    if (img.isNull())
        return;
    const QString defDir = m_settings->resolvedSaveDir();
    const QString defName = QStringLiteral("Snap_%1.png")
                                .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
    QString sel = QFileDialog::getSaveFileName(
        this, QStringLiteral("保存截图"), defDir + QStringLiteral("/") + defName,
        QStringLiteral("PNG (*.png);;JPEG (*.jpg);;BMP (*.bmp);;WebP (*.webp)"));
    if (sel.isEmpty())
        return;
    const QString suffix = QFileInfo(sel).suffix().toLower();
    if (suffix.isEmpty()) {
        sel += QStringLiteral(".png");
    }
    const char* fmt = suffix == "jpg" ? "JPG" : suffix == "bmp" ? "BMP"
                   : suffix == "webp" ? "WEBP" : "PNG";
    if (img.save(sel, fmt)) {
        AppSettings* s = const_cast<AppSettings*>(m_settings);
        s->saveDir = QFileInfo(sel).absolutePath();
        s->sync();
        finish();
    }
}

void CaptureOverlay::onPin()
{
    const QImage img = finalImage();
    if (img.isNull())
        return;
    // 原位贴图：贴在选区所在的位置（Snipaste 习惯）
    PinWindow::pinImage(img, mapToGlobal(normalizedSel().topLeft()));
    finish();
}

void CaptureOverlay::onOcr()
{
    const QImage img = finalImage();
    if (img.isNull())
        return;
    const QPoint at = mapToGlobal(normalizedSel().topRight()) + QPoint(16, 0);
    auto* panel = new OcrResultPanel(img, at);
    panel->show();
    panel->raise();
    finish();
}

void CaptureOverlay::onTranslate()
{
    const QImage img = finalImage();
    if (img.isNull())
        return;
    const QPoint at = mapToGlobal(normalizedSel().topRight()) + QPoint(16, 0);
    auto* panel = new TranslateResultPanel(img, m_settings, at);
    panel->show();
    panel->raise();
    finish();
}

void CaptureOverlay::onCancel()
{
    finish();
}
