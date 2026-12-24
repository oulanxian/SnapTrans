#include "pinwindow.h"

#include "uistyle.h"

#include <QAction>
#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QDrag>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImageWriter>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QSlider>
#include <QTransform>
#include <QWheelEvent>
#include <QWidgetAction>
#include <QWindow>

#include <algorithm>
#include <cmath>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
// 窗口逻辑尺寸下限：1px 图在高 DPR 下 diSize 不足 1，不设下限窗口尺寸为 0
constexpr int kMinWindowSize = 12;
// 显示图物理像素总量上限（约 32MP / 128MB），防止大图放大数倍分配数 GB
constexpr qreal kMaxDisplayPixels = 32.0 * 1024 * 1024;
constexpr qreal kMaxDisplaySide = 16384.0;
// 不透明度下限：再淡就找不回贴图了（菜单 / 滑杆 / Alt+滚轮 / +/- 共用）
constexpr qreal kMinOpacity = 0.3;

qreal normalizeDegrees(qreal degrees)
{
    qreal d = std::fmod(degrees, 360.0);
    if (d < 0)
        d += 360.0;
    // 吸附到整 90°，避免 89.9999 让本应无损的直角旋转走任意角重采样
    const qreal snapped = std::round(d / 90.0) * 90.0;
    if (std::abs(d - snapped) < 0.001)
        d = snapped >= 360.0 ? 0.0 : snapped;
    return d;
}
} // namespace

QSet<PinWindow*> PinWindow::s_all;

PinWindow::PinWindow(const QImage& image, const QPoint& atGlobal,
                     const QString& group, QWidget* parent)
    : QWidget(parent)
    , m_group(group.trimmed())
{
    // 空图不崩：退化为 1×1 透明图（pinImage 已拦截，这里兜底直构路径）
    QImage img = image;
    if (img.isNull()) {
        img = QImage(1, 1, QImage::Format_ARGB32);
        img.fill(Qt::transparent);
    }

    QScreen* screen = QGuiApplication::screenAt(atGlobal);
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    m_dpr = screen ? screen->devicePixelRatio() : 1.0;
    if (m_dpr <= 0)
        m_dpr = 1.0;

    m_src = QPixmap::fromImage(img);
    m_src.setDevicePixelRatio(m_dpr);
    m_rotated = m_src;

    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_DeleteOnClose);
    // 任意角旋转后边角透明，透出桌面而不是一块不透明矩形底
    setAttribute(Qt::WA_TranslucentBackground);
    setCursor(Qt::SizeAllCursor);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus); // 保证 Esc / +/- / R 在获焦时可用

    // 初始 1:1 物理像素显示；大图先等比缩小到完整落入可用区域，
    // m_zoom 记录实际倍率（<1），滚轮/菜单在此基础上继续缩放。
    const QSizeF diSize = baseLogicalSize();
    m_zoom = 1.0;
    if (screen) {
        const QRect avail = screen->availableGeometry();
        if (diSize.width() > avail.width() || diSize.height() > avail.height()) {
            m_zoom = qMin((qreal)avail.width() / diSize.width(),
                          (qreal)avail.height() / diSize.height());
        }
    }
    const QSize winSize(qMax(kMinWindowSize, qRound(diSize.width() * m_zoom)),
                        qMax(kMinWindowSize, qRound(diSize.height() * m_zoom)));
    QRect geo(atGlobal, winSize);
    // 保证完整可见
    if (screen) {
        const QRect avail = screen->availableGeometry();
        if (geo.right() > avail.right())  geo.moveRight(avail.right());
        if (geo.bottom() > avail.bottom()) geo.moveBottom(avail.bottom());
        if (geo.left() < avail.left())    geo.moveLeft(avail.left());
        if (geo.top() < avail.top())      geo.moveTop(avail.top());
    }
    setGeometry(geo);
    updateDisplayPixmap();

    s_all.insert(this);
}

PinWindow::PinWindow(const QImage& image, const QPoint& atGlobal, QWidget* parent)
    : PinWindow(image, atGlobal, QString(), parent)
{
}

PinWindow::~PinWindow()
{
    // 不依赖 closeEvent：绕过 close 直接销毁时也从注册表移除，避免悬垂指针
    s_all.remove(this);
}

// ---------------------------------------------------------------- 注册表 / 分组

PinWindow* PinWindow::pinImage(const QImage& image, const QPoint& atGlobal,
                               const QString& group)
{
    if (image.isNull())
        return nullptr;
    auto* w = new PinWindow(image, atGlobal, group);
    w->show();
    w->raise();
    w->activateWindow();
    w->setFocus();
    return w;
}

QList<PinWindow*> PinWindow::allPins()
{
    return QList<PinWindow*>(s_all.cbegin(), s_all.cend());
}

QStringList PinWindow::groups()
{
    QStringList names;
    for (PinWindow* w : s_all) {
        if (!w->m_group.isEmpty() && !names.contains(w->m_group))
            names.append(w->m_group);
    }
    names.sort();
    return names;
}

QList<PinWindow*> PinWindow::pinsInGroup(const QString& group)
{
    QList<PinWindow*> out;
    const QString name = group.trimmed();
    for (PinWindow* w : s_all) {
        if (w->m_group == name)
            out.append(w);
    }
    return out;
}

void PinWindow::hideAll()
{
    for (PinWindow* w : allPins())
        w->hide();
}

void PinWindow::showAll()
{
    for (PinWindow* w : allPins()) {
        w->show();
        w->raise();
    }
}

void PinWindow::hideGroup(const QString& group)
{
    for (PinWindow* w : pinsInGroup(group))
        w->hide();
}

void PinWindow::showGroup(const QString& group)
{
    for (PinWindow* w : pinsInGroup(group)) {
        w->show();
        w->raise();
    }
}

void PinWindow::closeAll()
{
    for (PinWindow* w : allPins())
        w->close();
}

void PinWindow::setAllVisible(bool visible)
{
    for (PinWindow* w : allPins()) {
        if (visible)
            w->show();
        else
            w->hide();
    }
}

bool PinWindow::textImage(const QString& text, QImage* out)
{
    const QString body = text.trimmed().left(4000);
    if (body.isEmpty())
        return false;
    // 白底黑字卡片：宽 640（长行自动换行），高按行数自适应
    QImage probe(640, 64, QImage::Format_ARGB32);
    {
        QPainter p(&probe);
        QFont f = p.font();
        f.setPointSizeF(10.5);
        f.setFamilies({QStringLiteral("Microsoft YaHei UI"),
                       QStringLiteral("Noto Sans CJK SC"), QStringLiteral("sans-serif")});
        p.setFont(f);
        const QFontMetrics fm(f);
        const QRect bounds = fm.boundingRect(QRect(20, 14, probe.width() - 40, 10),
                                            Qt::TextWordWrap | Qt::TextWrapAnywhere, body);
        const int lines = qMax(1, bounds.height() / fm.lineSpacing());
        const int lh = fm.lineSpacing() + 2;
        const int h = qMin(14 + lines * lh + 14, 4096);
        QImage img(640, h, QImage::Format_ARGB32);
        img.fill(QColor(255, 255, 255)); // B 白卡
        QPainter p2(&img);
        p2.setRenderHint(QPainter::TextAntialiasing);
        p2.setFont(f);
        p2.setPen(QColor(0x2A, 0x2F, 0x36)); // B 墨色
        p2.drawText(QRect(20, 14, img.width() - 40, h - 28),
                    Qt::TextWordWrap | Qt::TextWrapAnywhere, body);
        p2.end();
        if (out)
            *out = img;
        return !img.isNull();
    }
}

void PinWindow::setAllClickThrough(bool on)
{
    for (PinWindow* w : allPins())
        w->setClickThrough(on);
}

void PinWindow::setGroup(const QString& group)
{
    const QString name = group.trimmed();
    if (name == m_group)
        return;
    m_group = name;
    emit groupChanged(m_group);
}

void PinWindow::setClickThrough(bool on)
{
    if (m_clickThrough == on)
        return;
    m_clickThrough = on;
#ifdef Q_OS_WIN
    const HWND hwnd = (HWND)winId();
    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (on)
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_TRANSPARENT | WS_EX_LAYERED);
    else
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~WS_EX_TRANSPARENT);
#else
    // 非 Windows：用 Qt 的输入穿透窗口标志（改标志后需重新 show 才生效）
    setWindowFlag(Qt::WindowTransparentForInput, on);
    if (isVisible())
        show();
#endif
}

// ---------------------------------------------------------------- 透明度 / 旋转

void PinWindow::setOpacity(qreal opacity)
{
    const qreal clamped = qBound(kMinOpacity, opacity, 1.0);
    if (qFuzzyCompare(clamped, windowOpacity()))
        return;
    setWindowOpacity(clamped);
    emit opacityChanged(clamped);
}

void PinWindow::setRotation(qreal degrees)
{
    const qreal normalized = normalizeDegrees(degrees);
    if (qFuzzyCompare(normalized, m_rotation))
        return;
    m_rotation = normalized;
    rebuildRotatedPixmap();

    // 保持窗口中心与缩放倍率，窗口尺寸随旋转后包围盒变化；
    // 旋转后单边变长可能撞显示上限，此时把 zoom 压回上限内。
    m_zoom = qMin(m_zoom, maxZoom());
    const QPoint center = geometry().center();
    const QSizeF di = baseLogicalSize();
    const QSize newSize(qMax(kMinWindowSize, qRound(di.width() * m_zoom)),
                        qMax(kMinWindowSize, qRound(di.height() * m_zoom)));
    setGeometry(QRect(center - QPoint(newSize.width() / 2, newSize.height() / 2),
                      newSize));
    updateDisplayPixmap();
    emit rotationChanged(m_rotation);
}

void PinWindow::rotateBy(qreal deltaDegrees)
{
    setRotation(m_rotation + deltaDegrees);
}

void PinWindow::rebuildRotatedPixmap()
{
    if (qFuzzyIsNull(m_rotation)) {
        m_rotated = m_src;
        return;
    }
    QTransform transform;
    transform.rotate(m_rotation);
    m_rotated = m_src.transformed(transform, Qt::SmoothTransformation);
    m_rotated.setDevicePixelRatio(m_dpr);
}

QSizeF PinWindow::baseLogicalSize() const
{
    return QSizeF((qreal)m_rotated.width() / m_dpr,
                  (qreal)m_rotated.height() / m_dpr);
}

QImage PinWindow::currentImage() const
{
    return m_rotated.toImage();
}

QImage PinWindow::originalImage() const
{
    return m_src.toImage();
}

void PinWindow::promptRotation()
{
    bool ok = false;
    const qreal angle = QInputDialog::getDouble(
        this, QStringLiteral("旋转贴图"),
        QStringLiteral("旋转角度（度，顺时针为正）："), m_rotation,
        -360.0, 360.0, 1, &ok);
    if (ok)
        setRotation(angle);
}

void PinWindow::promptGroup()
{
    bool ok = false;
    const QString name = QInputDialog::getText(
        this, QStringLiteral("贴图分组"),
        QStringLiteral("组名（留空 = 未分组）："),
        QLineEdit::Normal, m_group, &ok);
    if (ok)
        setGroup(name);
}

// ---------------------------------------------------------------- 右键菜单

QMenu* PinWindow::buildMenu()
{
    auto* menu = new QMenu(this);

    menu->addAction(QStringLiteral("OCR 提取文字"), this, [this] {
        emit ocrRequested(currentImage());
    });
    menu->addAction(QStringLiteral("翻译此图"), this, [this] {
        emit translateRequested(currentImage());
    });
    menu->addSeparator();

    auto* zoomMenu = menu->addMenu(QStringLiteral("缩放"));
    zoomMenu->addAction(QStringLiteral("100%"), this, &PinWindow::resetZoom);
    // 菜单缩放以窗口中心为锚，避免以光标（菜单位置）为锚导致窗口跳位
    zoomMenu->addAction(QStringLiteral("放大 (滚轮上)"), this, [this] {
        applyZoom(m_zoom * 1.25, geometry().center());
    });
    zoomMenu->addAction(QStringLiteral("缩小 (滚轮下)"), this, [this] {
        applyZoom(m_zoom / 1.25, geometry().center());
    });

    // 不透明度：滑杆实时调（菜单不关闭）+ +/- 步进，Alt+滚轮同效
    auto* opacityMenu = menu->addMenu(QStringLiteral("不透明度"));
    auto* sliderAction = new QWidgetAction(opacityMenu);
    auto* sliderHost = new QWidget(opacityMenu);
    sliderHost->setStyleSheet(QStringLiteral(
        "background:transparent; color:#2A2F36;")); // B 白菜单内透明底墨字
    auto* sliderLay = new QHBoxLayout(sliderHost);
    sliderLay->setContentsMargins(10, 4, 10, 4);
    sliderLay->setSpacing(8);
    auto* slider = new QSlider(Qt::Horizontal, sliderHost);
    slider->setRange(qRound(kMinOpacity * 100), 100);
    slider->setValue(qRound(windowOpacity() * 100));
    slider->setFixedWidth(130);
    auto* valueLabel = new QLabel(
        QStringLiteral("%1%").arg(slider->value()), sliderHost);
    valueLabel->setFixedWidth(38);
    sliderLay->addWidget(slider);
    sliderLay->addWidget(valueLabel);
    sliderAction->setDefaultWidget(sliderHost);
    opacityMenu->addAction(sliderAction);
    connect(slider, &QSlider::valueChanged, this, [this, valueLabel](int v) {
        valueLabel->setText(QStringLiteral("%1%").arg(v));
        setOpacity(v / 100.0);
    });
    opacityMenu->addSeparator();
    opacityMenu->addAction(QStringLiteral("更不透明 (+10%，快捷键 +)"), this,
                           [this] { setOpacity(windowOpacity() + 0.1); });
    opacityMenu->addAction(QStringLiteral("更透明 (-10%，快捷键 -)"), this,
                           [this] { setOpacity(windowOpacity() - 0.1); });
    opacityMenu->addAction(QStringLiteral("恢复不透明 (100%)"), this,
                           [this] { setOpacity(1.0); });

    // 旋转：90° 步进 + 常用任意角 + 自定义
    auto* rotateMenu = menu->addMenu(
        QStringLiteral("旋转（当前 %1°）").arg(qRound(m_rotation)));
    rotateMenu->addAction(QStringLiteral("顺时针 90° (R)"), this,
                          [this] { rotateBy(90); });
    rotateMenu->addAction(QStringLiteral("逆时针 90° (Shift+R)"), this,
                          [this] { rotateBy(-90); });
    rotateMenu->addSeparator();
    for (const int preset : {0, 15, 30, 45, 60, -15, -30, -45}) {
        auto* act = rotateMenu->addAction(
            QStringLiteral("%1°").arg(preset), this,
            [this, preset] { setRotation(preset); });
        act->setCheckable(true);
        act->setChecked(qFuzzyCompare(normalizeDegrees(preset), m_rotation));
    }
    rotateMenu->addSeparator();
    rotateMenu->addAction(QStringLiteral("自定义角度…"), this,
                          &PinWindow::promptRotation);

    // 分组：设组名 / 加入已有组 / 本组与全部显隐
    const QString groupLabel = m_group.isEmpty()
                                   ? QStringLiteral("分组（未分组）")
                                   : QStringLiteral("分组（%1）").arg(m_group);
    auto* groupMenu = menu->addMenu(groupLabel);
    groupMenu->addAction(QStringLiteral("设置组名…"), this,
                         &PinWindow::promptGroup);
    const QStringList existing = groups();
    if (!existing.isEmpty()) {
        auto* joinMenu = groupMenu->addMenu(QStringLiteral("加入分组"));
        for (const QString& name : existing) {
            auto* act = joinMenu->addAction(name, this,
                                            [this, name] { setGroup(name); });
            act->setCheckable(true);
            act->setChecked(name == m_group);
        }
    }
    if (!m_group.isEmpty()) {
        groupMenu->addAction(QStringLiteral("移出分组"), this,
                             [this] { setGroup(QString()); });
    }
    groupMenu->addSeparator();
    if (!m_group.isEmpty()) {
        const QString name = m_group;
        groupMenu->addAction(QStringLiteral("隐藏本组"), this,
                             [name] { hideGroup(name); });
        groupMenu->addAction(QStringLiteral("显示本组"), this,
                             [name] { showGroup(name); });
    }
    groupMenu->addAction(QStringLiteral("隐藏全部贴图"), this,
                         [] { hideAll(); });
    groupMenu->addAction(QStringLiteral("显示全部贴图"), this,
                         [] { showAll(); });

    menu->addSeparator();
    menu->addAction(QStringLiteral("点击穿透（穿透后用托盘菜单恢复）"), this, [this] {
        setClickThrough(!m_clickThrough);
    });
    menu->addSeparator();
    menu->addAction(QStringLiteral("复制图像"), this, &PinWindow::copyImage);
    menu->addAction(QStringLiteral("保存图片…"), this, &PinWindow::saveToFile);
    menu->addSeparator();
    menu->addAction(QStringLiteral("关闭贴图 (Esc/双击)"), this, &QWidget::close);
    // B 白卡菜单（含全部子菜单）：发丝线圆角、选中浅蓝
    UiStyle::styleMenu(menu, false);
    for (QMenu* sub : menu->findChildren<QMenu*>())
        UiStyle::styleMenu(sub, false);
    return menu;
}

// ---------------------------------------------------------------- 缩放
qreal PinWindow::maxZoom() const
{
    // 显示物理尺寸 = 旋转后图像素 × zoom（逻辑尺寸 di×zoom 再乘 DPR 还原）
    const qreal w = qMax(1, m_rotated.width());
    const qreal h = qMax(1, m_rotated.height());
    qreal cap = 8.0;
    cap = qMin(cap, kMaxDisplaySide / w);
    cap = qMin(cap, kMaxDisplaySide / h);
    cap = qMin(cap, std::sqrt(kMaxDisplayPixels / (w * h)));
    return qMax(cap, 0.01);
}

void PinWindow::applyZoom(qreal newZoom, const QPoint& anchorGlobal)
{
    const qreal cap = maxZoom();
    newZoom = qBound(qMin(0.1, cap), newZoom, cap);
    if (qFuzzyCompare(newZoom, m_zoom))
        return;

    // 锚点跟随：缩放后保持锚点下的图像点不动
    const QPointF rel = (QPointF(anchorGlobal) - QPointF(geometry().topLeft())) / m_zoom;
    m_zoom = newZoom;

    const QSizeF di = baseLogicalSize();
    const QSize newSize(qMax(kMinWindowSize, qRound(di.width() * m_zoom)),
                        qMax(kMinWindowSize, qRound(di.height() * m_zoom)));
    const QPoint newTopLeft = (QPointF(anchorGlobal) - rel * m_zoom).toPoint();

    setGeometry(QRect(newTopLeft, newSize));
    updateDisplayPixmap();
}

void PinWindow::updateDisplayPixmap()
{
    const QSize phys(qMax(1, qRound(width() * m_dpr)),
                     qMax(1, qRound(height() * m_dpr)));
    QPixmap pm = m_rotated.scaled(phys, Qt::IgnoreAspectRatio,
                                  Qt::SmoothTransformation);
    pm.setDevicePixelRatio(m_dpr);
    m_display = pm;
    update();
}

void PinWindow::resetZoom()
{
    applyZoom(1.0, geometry().center());
}

// ---------------------------------------------------------------- 事件
void PinWindow::applyDprChange()
{
    // 拖到不同缩放的屏幕：按新 DPR 重算，使 100% 仍为 1:1 物理像素。
    // 以窗口中心为锚保持位置，逻辑尺寸随 DPR 反比变化。
    const qreal newDpr = devicePixelRatioF();
    if (newDpr <= 0 || qFuzzyCompare(newDpr, m_dpr))
        return;
    m_dpr = newDpr;
    m_src.setDevicePixelRatio(m_dpr);
    m_rotated.setDevicePixelRatio(m_dpr);
    const QPoint center = geometry().center();
    const QSizeF di = baseLogicalSize();
    const QSize newSize(qMax(kMinWindowSize, qRound(di.width() * m_zoom)),
                        qMax(kMinWindowSize, qRound(di.height() * m_zoom)));
    setGeometry(QRect(center - QPoint(newSize.width() / 2, newSize.height() / 2),
                      newSize));
    updateDisplayPixmap();
}

bool PinWindow::event(QEvent* e)
{
    if (e->type() == QEvent::WinIdChange) {
        // 原生窗口建好后监听换屏（跨 Qt 版本可用）；连接去重防重复触发
        if (QWindow* wh = windowHandle()) {
            // Qt::UniqueConnection 不支持 lambda（运行期告警且每次重复连接），
            // 先断开旧的再连，效果等同唯一连接。
            disconnect(wh, &QWindow::screenChanged, this, nullptr);
            connect(wh, &QWindow::screenChanged, this, [this](QScreen*) {
                applyDprChange();
            });
        }
        applyDprChange();
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    // 同一屏幕改缩放比例时 screenChanged 不发，靠此事件（Qt 6.5+）
    if (e->type() == QEvent::DevicePixelRatioChange)
        applyDprChange();
#endif
    return QWidget::event(e);
}

void PinWindow::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.drawPixmap(rect(), m_display);
    // 直角（含 0°）时画包围框边框；任意角时边框是斜图外的大矩形，只会碍眼
    const qreal quarter = std::fmod(m_rotation, 90.0);
    if (qFuzzyIsNull(quarter) || qFuzzyCompare(quarter, 90.0)) {
        p.setPen(QPen(QColor(0x2A, 0x2F, 0x36, 90), 1)); // B 发丝边框
        p.drawRect(rect().adjusted(0, 0, -1, -1));
    }
}

void PinWindow::wheelEvent(QWheelEvent* e)
{
    // 只响应纵向滚动：横向滚轮不再被误当缩小
    const int angleY = e->angleDelta().y();
    const int pixelY = e->pixelDelta().y();
    if (angleY == 0 && pixelY == 0) {
        e->ignore();
        return;
    }
    // 按实际滚动量缩放：鼠标一格 120 单位 = 1.25×，触控板小增量只微调
    qreal factor;
    qreal opacityDelta;
    if (pixelY != 0) {
        factor = std::exp(pixelY * 0.005);
        opacityDelta = pixelY * 0.002;
    } else {
        factor = std::pow(1.25, angleY / 120.0);
        opacityDelta = angleY / 120.0 * 0.1;
    }
    if (e->modifiers() & Qt::AltModifier) {
        setOpacity(windowOpacity() + opacityDelta);
        e->accept();
        return;
    }
    applyZoom(m_zoom * factor, e->globalPosition().toPoint());
    e->accept();
}

void PinWindow::mousePressEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton) {
        setFocus();
        // Ctrl+拖动 = 把贴图拖出保存（拖到资源管理器/聊天窗口即存为 PNG 文件）
        if (e->modifiers() & Qt::ControlModifier) {
            auto* drag = new QDrag(this);
            const QImage img = m_src.toImage();
            const QString tmp = QDir::temp().filePath(
                QStringLiteral("Pin_%1.png")
                    .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss"))));
            if (img.save(tmp, "PNG")) {
                auto* md = new QMimeData;
                md->setImageData(img);
                QList<QUrl> urls;
                urls.append(QUrl::fromLocalFile(tmp));
                md->setUrls(urls);
                drag->setMimeData(md);
                drag->setPixmap(m_src.scaled(qMin(160, m_src.width()),
                                             qMin(160, m_src.height()),
                                             Qt::KeepAspectRatio, Qt::SmoothTransformation));
                drag->exec(Qt::CopyAction);
            } else {
                delete drag;
            }
            e->accept();
            return;
        }
        m_dragging = true;
        m_dragOffset = e->globalPosition().toPoint() - frameGeometry().topLeft();
        e->accept();
    }
}

void PinWindow::mouseMoveEvent(QMouseEvent* e)
{
    if (m_dragging)
        move(e->globalPosition().toPoint() - m_dragOffset);
}

void PinWindow::mouseReleaseEvent(QMouseEvent*)
{
    m_dragging = false;
}

void PinWindow::mouseDoubleClickEvent(QMouseEvent* e)
{
    // 双击 = 关闭贴图（Snipaste 默认行为）
    if (e->button() == Qt::LeftButton)
        close();
}

void PinWindow::contextMenuEvent(QContextMenuEvent* e)
{
    // 现建菜单保证组名 / 透明度 / 旋转角显示的是当前状态；
    // 菜单以本窗口为父，exec 返回后即删，避免每次右键泄漏一个。
    QMenu* menu = buildMenu();
    menu->exec(e->globalPos());
    delete menu;
}

void PinWindow::keyPressEvent(QKeyEvent* e)
{
    switch (e->key()) {
    case Qt::Key_Escape:
        close();
        return;
    case Qt::Key_Plus:
    case Qt::Key_Equal: // 不按 Shift 的 + 键位
        setOpacity(windowOpacity() + 0.1);
        return;
    case Qt::Key_Minus:
        setOpacity(windowOpacity() - 0.1);
        return;
    case Qt::Key_R:
        rotateBy((e->modifiers() & Qt::ShiftModifier) ? -90 : 90);
        return;
    default:
        break;
    }
    QWidget::keyPressEvent(e);
}

void PinWindow::copyImage()
{
    const QImage img = currentImage();
    if (img.isNull())
        return;
    auto* mime = new QMimeData;
    mime->setImageData(img);
    QBuffer buf;
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    mime->setData(QStringLiteral("image/png"), buf.data());
    QGuiApplication::clipboard()->setMimeData(mime);
}

void PinWindow::saveToFile()
{
    const QString name = QStringLiteral("Pin_%1.png")
                             .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
    QString sel = QFileDialog::getSaveFileName(this, QStringLiteral("保存贴图"),
                                               QDir::homePath() + QStringLiteral("/") + name,
                                               QStringLiteral("PNG (*.png);;JPEG (*.jpg *.jpeg)"));
    if (sel.isEmpty())
        return;
    QString suffix = QFileInfo(sel).suffix().toLower();
    if (suffix != QLatin1String("png") && suffix != QLatin1String("jpg")
        && suffix != QLatin1String("jpeg")) {
        sel += QStringLiteral(".png");
        suffix = QStringLiteral("png");
    }
    const QByteArray fmt = (suffix == QLatin1String("jpg")
                            || suffix == QLatin1String("jpeg"))
                               ? QByteArrayLiteral("JPG")
                               : QByteArrayLiteral("PNG");
    QImageWriter writer(sel, fmt);
    if (!writer.write(currentImage())) {
        QMessageBox::warning(this, QStringLiteral("保存贴图失败"),
                             QStringLiteral("无法保存到 %1\n%2")
                                 .arg(sel, writer.errorString()));
    }
}

void PinWindow::closeEvent(QCloseEvent* e)
{
    s_all.remove(this);
    QWidget::closeEvent(e);
}
