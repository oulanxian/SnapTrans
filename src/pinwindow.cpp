#include "pinwindow.h"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QCursor>
#include <QDateTime>
#include <QFileDialog>
#include <QGuiApplication>
#include <QLabel>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QWheelEvent>

#include <windows.h>

QSet<PinWindow*> PinWindow::s_all;

PinWindow::PinWindow(const QImage& image, const QPoint& atGlobal, QWidget* parent)
    : QWidget(parent)
{
    Q_ASSERT(!image.isNull());

    QScreen* screen = QGuiApplication::screenAt(atGlobal);
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    m_dpr = screen ? screen->devicePixelRatio() : 1.0;

    m_src = QPixmap::fromImage(image);
    m_src.setDevicePixelRatio(m_dpr);

    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_DeleteOnClose);
    setCursor(Qt::SizeAllCursor);
    setMouseTracking(true);

    // 初始 1:1 物理像素显示
    const QSizeF diSize((qreal)image.width() / m_dpr, (qreal)image.height() / m_dpr);
    QPoint pos = atGlobal;
    QRect geo(pos, diSize.toSize());
    // 保证完整可见
    if (screen) {
        const QRect avail = screen->availableGeometry();
        if (geo.right() > avail.right())  geo.moveRight(avail.right());
        if (geo.bottom() > avail.bottom()) geo.moveBottom(avail.bottom());
        if (geo.left() < avail.left())    geo.moveLeft(avail.left());
        if (geo.top() < avail.top())      geo.moveTop(avail.top());
    }
    setGeometry(geo);

    m_display = m_src;
    m_zoom = 1.0;

    makeMenu();
    s_all.insert(this);
}

void PinWindow::makeMenu()
{
    m_menu = new QMenu(this);
    auto* zoomMenu = m_menu->addMenu(QStringLiteral("缩放"));
    zoomMenu->addAction(QStringLiteral("100%"), this, &PinWindow::resetZoom);
    zoomMenu->addAction(QStringLiteral("放大 (滚轮上)"), this, [this] {
        applyZoom(m_zoom * 1.25, QCursor::pos());
    });
    zoomMenu->addAction(QStringLiteral("缩小 (滚轮下)"), this, [this] {
        applyZoom(m_zoom / 1.25, QCursor::pos());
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
}

void PinWindow::closeAll()
{
    const auto all = s_all;
    for (PinWindow* w : all)
        w->close();
}

void PinWindow::setAllClickThrough(bool on)
{
    for (PinWindow* w : s_all)
        w->setClickThrough(on);
}

void PinWindow::setClickThrough(bool on)
{
    if (m_clickThrough == on)
        return;
    m_clickThrough = on;
    const HWND hwnd = (HWND)winId();
    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (on)
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_TRANSPARENT | WS_EX_LAYERED);
    else
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~WS_EX_TRANSPARENT);
}

// ---------------------------------------------------------------- 缩放
void PinWindow::applyZoom(qreal newZoom, const QPoint& anchorGlobal)
{
    newZoom = qBound(0.1, newZoom, 8.0);
    if (qFuzzyCompare(newZoom, m_zoom))
        return;

    // 锚点跟随：缩放后保持鼠标下的图像点不动
    const QPointF rel = (QPointF(anchorGlobal) - QPointF(geometry().topLeft())) / m_zoom;
    m_zoom = newZoom;

    const QSizeF di((qreal)m_src.width() / m_dpr, (qreal)m_src.height() / m_dpr);
    const QSize newSize(qMax(1, int(di.width() * m_zoom)), qMax(1, int(di.height() * m_zoom)));
    const QPoint newTopLeft = (QPointF(anchorGlobal) - rel * m_zoom).toPoint();

    setGeometry(QRect(newTopLeft, newSize));
    updateDisplayPixmap();
}

void PinWindow::updateDisplayPixmap()
{
    const QSize phys(int(width() * m_dpr), int(height() * m_dpr));
    QPixmap pm = m_src.scaled(phys, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    pm.setDevicePixelRatio(m_dpr);
    m_display = pm;
    update();
}

void PinWindow::resetZoom()
{
    applyZoom(1.0, QCursor::pos());
}

// ---------------------------------------------------------------- 事件
void PinWindow::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.drawPixmap(QPoint(0, 0), m_display);
    p.setPen(QPen(QColor(45, 136, 255, 160), 1));
    p.drawRect(rect().adjusted(0, 0, -1, -1));
}

void PinWindow::wheelEvent(QWheelEvent* e)
{
    if (e->modifiers() & Qt::AltModifier) {
        // Alt + 滚轮：透明度
        const qreal d = e->angleDelta().y() > 0 ? 0.1 : -0.1;
        setWindowOpacity(qBound(0.3, windowOpacity() + d, 1.0));
        e->accept();
        return;
    }
    applyZoom(m_zoom * (e->angleDelta().y() > 0 ? 1.25 : 1.0 / 1.25),
              e->globalPosition().toPoint());
    e->accept();
}

void PinWindow::mousePressEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton) {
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
    auto* mime = new QMimeData;
    const QImage img = m_src.toImage();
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
    const QString sel = QFileDialog::getSaveFileName(this, QStringLiteral("保存贴图"),
                                                     QDir::homePath() + QStringLiteral("/") + name,
                                                     QStringLiteral("PNG (*.png);;JPEG (*.jpg)"));
    if (!sel.isEmpty())
        m_src.toImage().save(sel, sel.endsWith(".jpg", Qt::CaseInsensitive) ? "JPG" : "PNG");
}

void PinWindow::closeEvent(QCloseEvent* e)
{
    s_all.remove(this);
    QWidget::closeEvent(e);
}
