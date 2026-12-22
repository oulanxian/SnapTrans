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
#include <QPen>
#include <QScreen>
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

// ---- 程序化绘制工具栏图标（无外部资源文件） ----
enum IconId {
    IcSelect, IcRect, IcEllipse, IcLine, IcArrow, IcArrowBoth, IcPen, IcHighlight,
    IcMosaic, IcText, IcCopy, IcSave, IcPin, IcOcr, IcTranslate, IcClose, IcUndo, IcRedo,
};

QIcon makeIcon(IconId id)
{
    QPixmap pm(32, 32);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    QPen pen(QColor(232, 232, 240), 2);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    const qreal s = 1.0 / std::sqrt(2.0);
    const QPointF d(s, -s);
    switch (id) {
    case IcSelect: {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(232, 232, 240));
        p.drawPolygon(QPolygonF{{10, 4}, {10, 26}, {15, 21}, {18, 28}, {21, 27}, {18, 20}, {24, 19}});
        break;
    }
    case IcRect:    p.drawRect(6, 9, 20, 14); break;
    case IcEllipse: p.drawEllipse(6, 9, 20, 14); break;
    case IcLine:    p.drawLine(QPointF(7, 25), QPointF(25, 7)); break;
    case IcArrow:
        p.drawLine(QPointF(8, 24), QPointF(24, 8));
        p.setBrush(QColor(232, 232, 240));
        paintArrowHead(p, QPointF(25, 7), d, 9);
        break;
    case IcArrowBoth:
        p.drawLine(QPointF(9, 23), QPointF(23, 9));
        p.setBrush(QColor(232, 232, 240));
        paintArrowHead(p, QPointF(25, 7), d, 9);
        paintArrowHead(p, QPointF(7, 25), -d, 9);
        break;
    case IcPen:
        p.drawPolyline(QPolygonF{{5, 21}, {11, 26}, {17, 14}, {27, 6}});
        break;
    case IcHighlight: {
        QPen hp(QColor(255, 220, 60, 190), 7);
        hp.setCapStyle(Qt::RoundCap);
        p.setPen(hp);
        p.drawLine(QPointF(6, 22), QPointF(26, 13));
        break;
    }
    case IcMosaic: {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(120, 120, 130));
        for (int gy = 0; gy < 4; ++gy)
            for (int gx = 0; gx < 5; ++gx)
                if ((gx + gy) % 2 == 0)
                    p.drawRect(5 + gx * 5, 8 + gy * 4, 5, 4);
        break;
    }
    case IcText:
        pen.setWidth(3);
        p.setPen(pen);
        p.drawLine(QPointF(8, 7), QPointF(24, 7));
        p.drawLine(QPointF(16, 7), QPointF(16, 25));
        break;
    case IcCopy:
        p.drawRect(10, 5, 15, 15);
        p.drawRect(6, 11, 15, 15);
        break;
    case IcSave:
        p.drawLine(QPointF(16, 5), QPointF(16, 19));
        p.setBrush(QColor(232, 232, 240));
        paintArrowHead(p, QPointF(16, 22), QPointF(0, 1), 8);
        p.setBrush(Qt::NoBrush);
        p.drawLine(QPointF(7, 27), QPointF(25, 27));
        break;
    case IcPin:
        p.drawEllipse(7, 5, 10, 10);
        p.drawLine(QPointF(15, 13), QPointF(25, 24));
        break;
    case IcOcr:
        p.drawEllipse(6, 6, 13, 13);
        p.drawLine(QPointF(17, 17), QPointF(26, 26));
        break;
    case IcTranslate: {
        QFont f;
        f.setPixelSize(15);
        f.setBold(true);
        p.setFont(f);
        p.drawText(pm.rect(), Qt::AlignCenter, QStringLiteral("文A"));
        break;
    }
    case IcClose:
        p.drawLine(QPointF(9, 9), QPointF(23, 23));
        p.drawLine(QPointF(23, 9), QPointF(9, 23));
        break;
    case IcUndo:
        p.drawArc(QRectF(6, 8, 20, 16), 20 * 16, 230 * 16);
        p.setBrush(QColor(232, 232, 240));
        paintArrowHead(p, QPointF(25, 12), QPointF(1, 0), 7);
        break;
    case IcRedo:
        p.drawArc(QRectF(6, 8, 20, 16), -50 * 16, 230 * 16);
        p.setBrush(QColor(232, 232, 240));
        paintArrowHead(p, QPointF(7, 12), QPointF(-1, 0), 7);
        break;
    }
    p.end();
    return QIcon(pm);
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
        "#capToolbar { background:#22242C; border:1px solid #363A47; border-radius:10px; }"
        "#capToolbar QToolButton { background:transparent; border:none; border-radius:6px; }"
        "#capToolbar QToolButton:hover { background:#30333E; }"
        "#capToolbar QToolButton:pressed { background:#3C4150; }"
        "#capToolbar QToolButton:checked { background:#2D88FF; }"
        "#capToolbar QToolButton:disabled { background:transparent; }"
        "#capToolbar QToolButton::menu-indicator { subcontrol-position: right bottom;"
        "  subcontrol-origin: padding; width:6px; height:6px;"
        "  background:#9A9AAB; border-radius:1px; image:none; }"
        "#capToolbar QFrame[divider=\"true\"] { background:#3B3F4C; }"));
    auto* shadow = new QGraphicsDropShadowEffect(bar);
    shadow->setBlurRadius(26);
    shadow->setOffset(0, 5);
    shadow->setColor(QColor(0, 0, 0, 120));
    bar->setGraphicsEffect(shadow);
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(6, 4, 6, 4);
    row->setSpacing(2);

    // 通用按钮工厂（纯图标）
    auto mk = [this, bar, &row](const QIcon& icon, const QString& tip, bool checkable) {
        auto* b = new QToolButton(bar);
        b->setIcon(icon);
        b->setIconSize(QSize(20, 20));
        b->setFixedSize(QSize(32, 32));
        b->setToolTip(tip);
        b->setCursor(Qt::PointingHandCursor);
        b->setCheckable(checkable);
        row->addWidget(b);
        return b;
    };
    auto divider = [bar, &row]() {
        row->addSpacing(3);
        auto* d = new QFrame(bar);
        d->setProperty("divider", true);
        d->setFixedSize(1, 20);
        row->addWidget(d);
        row->addSpacing(3);
    };
    // 分组按钮（主键=上次子工具，右下角标展开二级菜单）
    auto mkGroup = [this, bar, &row](QToolButton** btn, const QString& tip) {
        auto* b = new QToolButton(bar);
        b->setIconSize(QSize(20, 20));
        b->setFixedSize(QSize(32, 32));
        b->setToolTip(tip);
        b->setCursor(Qt::PointingHandCursor);
        b->setCheckable(true);
        b->setPopupMode(QToolButton::MenuButtonPopup);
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
    m_colorBtn->setFixedSize(QSize(32, 32));
    m_colorBtn->setPopupMode(QToolButton::InstantPopup);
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
    m_widthBtn->setFixedSize(QSize(32, 32));
    m_widthBtn->setPopupMode(QToolButton::InstantPopup);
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

    // ---- 动作 ----
    struct Item { IconId ic; const char* tip; void (CaptureOverlay::*slot)(); };
    const Item items[] = {
        {IcCopy,      "复制到剪贴板（Enter/双击）", &CaptureOverlay::onCopy },
        {IcSave,      "保存为文件（Ctrl+S）",      &CaptureOverlay::onSave },
        {IcPin,       "原位贴到屏幕上",            &CaptureOverlay::onPin },
        {IcOcr,       "识别图中文字",              &CaptureOverlay::onOcr },
        {IcTranslate, "识别并翻译（截图翻译）",    &CaptureOverlay::onTranslate },
        {IcClose,     "取消（Esc）",               &CaptureOverlay::onCancel },
    };
    for (const auto& it : items) {
        auto* b = mk(makeIcon(it.ic), QString::fromUtf8(it.tip), false);
        connect(b, &QToolButton::clicked, this, it.slot);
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
