#include "pinwindow.h"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageWriter>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QWheelEvent>
#include <QWindow>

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
} // namespace

QSet<PinWindow*> PinWindow::s_all;

PinWindow::PinWindow(const QImage& image, const QPoint& atGlobal, QWidget* parent)
    : QWidget(parent)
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

    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_DeleteOnClose);
    setCursor(Qt::SizeAllCursor);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus); // 保证 Esc 关闭在获焦时可用

    // 初始 1:1 物理像素显示；大图先等比缩小到完整落入可用区域，
    // m_zoom 记录实际倍率（<1），滚轮/菜单在此基础上继续缩放。
    const QSizeF diSize((qreal)img.width() / m_dpr, (qreal)img.height() / m_dpr);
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

    makeMenu();
    s_all.insert(this);
}

PinWindow::~PinWindow()
{
    // 不依赖 closeEvent：绕过 close 直接销毁时也从注册表移除，避免悬垂指针
    s_all.remove(this);
}

void PinWindow::makeMenu()
{
    m_menu = new QMenu(this);
    auto* zoomMenu = m_menu->addMenu(QStringLiteral("缩放"));
    zoomMenu->addAction(QStringLiteral("100%"), this, &PinWindow::resetZoom);
    // 菜单缩放以窗口中心为锚，避免以光标（菜单位置）为锚导致窗口跳位
    zoomMenu->addAction(QStringLiteral("放大 (滚轮上)"), this, [this] {
        applyZoom(m_zoom * 1.25, geometry().center());
    });
    zoomMenu->addAction(QStringLiteral("缩小 (滚轮下)"), this, [this] {
        applyZoom(m_zoom / 1.25, geometry().center());
    });

    auto* opacityMenu = m_menu->addMenu(QStringLiteral("不透明度"));
    for (int v = 100; v >= 50; v -= 10) {
        const qreal o = v / 100.0;
        opacityMenu->addAction(QStringLiteral("%1%").arg(v), this, [this, o] {
            setWindowOpacity(o);
        });
    }
    m_menu->addSeparator();
    m_menu->addAction(QStringLiteral("点击穿透（穿透后用托盘菜单恢复）"), this, [this] {
        setClickThrough(!m_clickThrough);
    });
    m_menu->addSeparator();
    m_menu->addAction(QStringLiteral("复制图像"), this, &PinWindow::copyImage);
    m_menu->addAction(QStringLiteral("保存图片…"), this, &PinWindow::saveToFile);
    m_menu->addSeparator();
    m_menu->addAction(QStringLiteral("关闭贴图 (Esc/双击)"), this, &QWidget::close);
}

void PinWindow::pinImage(const QImage& image, const QPoint& atGlobal)
{
    if (image.isNull())
        return;
    auto* w = new PinWindow(image, atGlobal);
    w->show();
    w->raise();
    w->activateWindow();
    w->setFocus();
}

void PinWindow::closeAll()
{
    const auto all = s_all;
    for (PinWindow* w : all)
        w->close();
}

void PinWindow::setAllClickThrough(bool on)
{
    const auto all = s_all;
    for (PinWindow* w : all)
        w->setClickThrough(on);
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

// ---------------------------------------------------------------- 缩放
qreal PinWindow::maxZoom() const
{
    // 显示物理尺寸 = 原图像素 × zoom（逻辑尺寸 di×zoom 再乘 DPR 还原）
    const qreal w = qMax(1, m_src.width());
    const qreal h = qMax(1, m_src.height());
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

    const QSizeF di((qreal)m_src.width() / m_dpr, (qreal)m_src.height() / m_dpr);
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
    QPixmap pm = m_src.scaled(phys, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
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
    const QPoint center = geometry().center();
    const QSizeF di((qreal)m_src.width() / m_dpr, (qreal)m_src.height() / m_dpr);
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
            connect(wh, &QWindow::screenChanged, this,
                    [this](QScreen*) { applyDprChange(); },
                    Qt::UniqueConnection);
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
    p.setPen(QPen(QColor(45, 136, 255, 160), 1));
    p.drawRect(rect().adjusted(0, 0, -1, -1));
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
        setWindowOpacity(qBound(0.3, windowOpacity() + opacityDelta, 1.0));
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
    m_menu->exec(e->globalPos());
}

void PinWindow::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape) {
        close();
        return;
    }
    QWidget::keyPressEvent(e);
}

void PinWindow::copyImage()
{
    const QImage img = m_src.toImage();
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
    if (!writer.write(m_src.toImage())) {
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
