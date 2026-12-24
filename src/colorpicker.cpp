#include "colorpicker.h"

#include "appsettings.h"

#include <QClipboard>
#include <QCursor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>

namespace {
// B 浅色现代扁平：白卡发丝线、墨字、蓝点缀（与截图工具栏一致）
const QColor kBarBg(255, 255, 255);     // #FFFFFF
const QColor kBarBorder(0xE6, 0xE9, 0xEF);
const QColor kInk(0x2A, 0x2F, 0x36);
const QColor kMuted(0x8A, 0x91, 0x9C);
const QColor kAccent(0x2F, 0x7C, 0xF6); // B 蓝
constexpr int kMaxHistory = 12;

QString hexOf(const QColor& c)
{
    return QStringLiteral("#%1%2%3")
        .arg(c.red(), 2, 16, QLatin1Char('0'))
        .arg(c.green(), 2, 16, QLatin1Char('0'))
        .arg(c.blue(), 2, 16, QLatin1Char('0'))
        .toUpper();
}

QString historyFilePath()
{
    return QFileInfo(AppSettings().configPath()).absolutePath()
           + QStringLiteral("/colorhistory.json");
}

QList<QColor> loadHistory()
{
    QList<QColor> out;
    QFile f(historyFilePath());
    if (!f.open(QIODevice::ReadOnly))
        return out;
    const QJsonArray arr = QJsonDocument::fromJson(f.readAll()).array();
    for (const QJsonValue& v : arr) {
        const QColor c(v.toString());
        if (c.isValid())
            out.append(c);
    }
    return out;
}

void saveHistory(const QList<QColor>& colors)
{
    QJsonArray arr;
    for (const QColor& c : colors)
        arr.append(c.name());
    QFile f(historyFilePath());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}
} // namespace

ColorPickerOverlay::ColorPickerOverlay(const QImage& shot, QScreen* screen, QWidget* parent)
    : QWidget(parent)
    , m_shot(shot)
{
    m_shot.setDevicePixelRatio(1.0); // 物理像素取色，抹掉 DPR 元数据
    if (!screen)
        screen = QGuiApplication::primaryScreen();

    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    if (screen) {
        setScreen(screen);
        setGeometry(screen->geometry());
    } else {
        setGeometry(QRect(QPoint(0, 0), m_shot.size()));
    }
    setCursor(Qt::CrossCursor);
    setMouseTracking(true);

    // 初始取色点：光标当前所在像素（钳制到图内），无图时为原点
    const QPointF local = mapFromGlobal(QCursor::pos());
    m_cursorPhys = m_shot.isNull() ? QPoint(0, 0) : toPhysical(local);
    m_history = loadHistory();

    show();
    raise();
    activateWindow();
    setFocus();
}

QPoint ColorPickerOverlay::toPhysical(const QPointF& logical) const
{
    if (m_shot.isNull() || width() <= 0 || height() <= 0)
        return {0, 0};
    const qreal sx = static_cast<qreal>(m_shot.width()) / width();
    const qreal sy = static_cast<qreal>(m_shot.height()) / height();
    return {qBound(0, qFloor(logical.x() * sx), m_shot.width() - 1),
            qBound(0, qFloor(logical.y() * sy), m_shot.height() - 1)};
}

QColor ColorPickerOverlay::currentColor() const
{
    if (m_shot.isNull() || !m_shot.rect().contains(m_cursorPhys))
        return {};
    return m_shot.pixelColor(m_cursorPhys);
}

void ColorPickerOverlay::pick(bool rgbFormat)
{
    if (m_done)
        return;
    const QColor c = currentColor();
    if (!c.isValid())
        return;
    m_done = true;
    const QString text = rgbFormat
        ? QStringLiteral("rgb(%1, %2, %3)").arg(c.red()).arg(c.green()).arg(c.blue())
        : hexOf(c);
    if (QClipboard* cb = QGuiApplication::clipboard())
        cb->setText(text);
    // 取色历史：去重后放最前，超出上限丢弃最旧的
    m_history.removeAll(c);
    m_history.prepend(c);
    while (m_history.size() > kMaxHistory)
        m_history.removeLast();
    saveHistory(m_history);
    emit picked(c);
    close();
    deleteLater();
}

void ColorPickerOverlay::cancel()
{
    if (m_done)
        return;
    m_done = true;
    emit cancelled();
    close();
    deleteLater();
}

void ColorPickerOverlay::mouseMoveEvent(QMouseEvent* ev)
{
    if (!m_shot.isNull()) {
        const QPoint p = toPhysical(ev->position());
        if (p != m_cursorPhys) {
            m_cursorPhys = p;
            update();
        }
    }
}

void ColorPickerOverlay::mousePressEvent(QMouseEvent* ev)
{
    if (ev->button() == Qt::LeftButton) {
        // 先看是否点中历史色块：复制该色 HEX 并结束
        const QPoint pos = ev->position().toPoint();
        for (int i = 0; i < m_history.size(); ++i) {
            if (historySwatchRect(i).adjusted(-2, -2, 2, 2).contains(pos)) {
                const QColor c = m_history.at(i);
                if (QClipboard* cb = QGuiApplication::clipboard())
                    cb->setText(hexOf(c));
                emit picked(c);
                m_done = true;
                close();
                deleteLater();
                return;
            }
        }
        m_cursorPhys = toPhysical(ev->position());
        pick(ev->modifiers() & Qt::ShiftModifier);
    } else if (ev->button() == Qt::RightButton) {
        cancel();
    }
}

void ColorPickerOverlay::keyPressEvent(QKeyEvent* ev)
{
    const int step = (ev->modifiers() & Qt::ShiftModifier) ? 10 : 1;
    QPoint d;
    switch (ev->key()) {
    case Qt::Key_Escape: cancel(); return;
    case Qt::Key_Return:
    case Qt::Key_Enter: pick(ev->modifiers() & Qt::ShiftModifier); return;
    case Qt::Key_Left: d = {-step, 0}; break;
    case Qt::Key_Right: d = {step, 0}; break;
    case Qt::Key_Up: d = {0, -step}; break;
    case Qt::Key_Down: d = {0, step}; break;
    default: QWidget::keyPressEvent(ev); return;
    }
    if (!m_shot.isNull()) {
        m_cursorPhys = {qBound(0, m_cursorPhys.x() + d.x(), m_shot.width() - 1),
                        qBound(0, m_cursorPhys.y() + d.y(), m_shot.height() - 1)};
        // 光标跟随微调后的像素中心，避免鼠标一动又跳回去
        const qreal sx = static_cast<qreal>(width()) / m_shot.width();
        const qreal sy = static_cast<qreal>(height()) / m_shot.height();
        QCursor::setPos(mapToGlobal(QPoint(qRound((m_cursorPhys.x() + 0.5) * sx),
                                           qRound((m_cursorPhys.y() + 0.5) * sy))));
        update();
    }
}

void ColorPickerOverlay::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (m_shot.isNull()) {
        p.fillRect(rect(), kBarBg);
        p.setPen(kInk);
        p.drawText(rect(), Qt::AlignCenter, QStringLiteral("无可用截图，Esc 退出"));
        return;
    }
    // 冻结画面原样铺满（不压暗，保证颜色观感真实）
    p.drawImage(rect(), m_shot);

    const QColor cur = currentColor();
    const qreal sx = static_cast<qreal>(width()) / m_shot.width();
    const qreal sy = static_cast<qreal>(height()) / m_shot.height();
    const QPointF cursorLocal((m_cursorPhys.x() + 0.5) * sx, (m_cursorPhys.y() + 0.5) * sy);

    // ---- 放大镜 + 读数面板（B 白卡，避开光标、钳制屏内）----
    const int gridSide = (kGridHalf * 2 + 1) * kCell;
    const int pad = 10;
    const int infoH = 58;
    const int histH = m_history.isEmpty() ? 0 : 30;
    // 卡片宽度按底部提示文案实测加宽，避免右端截断（不同字体度量下都完整）
    QFont hintFont = font();
    hintFont.setPixelSize(12);
    const QString hint = QStringLiteral("单击复制 HEX · Shift+单击复制 RGB · Esc 取消");
    const int hintW = QFontMetrics(hintFont).horizontalAdvance(hint);
    const int cardW = qMax(gridSide, hintW) + pad * 2;
    const QSize cardSize(cardW, gridSide + infoH + histH + pad * 2);
    QPoint cardPos(qRound(cursorLocal.x()) + 24, qRound(cursorLocal.y()) + 24);
    if (cardPos.x() + cardSize.width() > width() - 8)
        cardPos.setX(qRound(cursorLocal.x()) - 24 - cardSize.width());
    if (cardPos.y() + cardSize.height() > height() - 8)
        cardPos.setY(qRound(cursorLocal.y()) - 24 - cardSize.height());
    cardPos.setX(qBound(8, cardPos.x(), qMax(8, width() - cardSize.width() - 8)));
    cardPos.setY(qBound(8, cardPos.y(), qMax(8, height() - cardSize.height() - 8)));
    const QRect card(cardPos, cardSize);
    m_cardRect = card;

    // 自绘大阴影（多层偏移圆角矩形近似柔和投影，卡片无窗口留白可用 effect）
    p.setPen(Qt::NoPen);
    for (int i = 6; i >= 1; --i) {
        p.setBrush(QColor(15, 35, 70, 7));
        p.drawRoundedRect(QRectF(card).adjusted(-i, -i + 4, i, i + 4), 14 + i, 14 + i);
    }
    p.setPen(QPen(kBarBorder, 1));
    p.setBrush(QColor(kBarBg.red(), kBarBg.green(), kBarBg.blue(), 248));
    p.drawRoundedRect(card, 14, 14);

    // 像素网格：逐格填色（最近邻），越界格填棋盘灰
    const QRect grid(card.x() + (card.width() - gridSide) / 2, card.y() + pad, gridSide, gridSide);
    for (int gy = -kGridHalf; gy <= kGridHalf; ++gy) {
        for (int gx = -kGridHalf; gx <= kGridHalf; ++gx) {
            const QPoint src(m_cursorPhys.x() + gx, m_cursorPhys.y() + gy);
            const QRect cell(grid.x() + (gx + kGridHalf) * kCell,
                             grid.y() + (gy + kGridHalf) * kCell, kCell, kCell);
            p.fillRect(cell, m_shot.rect().contains(src)
                                 ? m_shot.pixelColor(src)
                                 : QColor(0xEE, 0xF1, 0xF5)); // 屏外格浅灰
        }
    }
    // 网格线
    p.setPen(QColor(0, 0, 0, 45));
    for (int i = 0; i <= kGridHalf * 2 + 1; ++i) {
        p.drawLine(grid.x() + i * kCell, grid.y(), grid.x() + i * kCell, grid.bottom());
        p.drawLine(grid.x(), grid.y() + i * kCell, grid.right(), grid.y() + i * kCell);
    }
    // 中心十字：高亮当前像素格 + 十字线
    const QRect centerCell(grid.x() + kGridHalf * kCell, grid.y() + kGridHalf * kCell,
                           kCell, kCell);
    p.setPen(QPen(kAccent, 2));
    p.setBrush(Qt::NoBrush);
    p.drawRect(centerCell.adjusted(1, 1, -1, -1));
    p.setPen(QPen(kAccent, 1));
    p.drawLine(grid.x(), centerCell.center().y(), centerCell.left() - 2, centerCell.center().y());
    p.drawLine(centerCell.right() + 2, centerCell.center().y(), grid.right(), centerCell.center().y());
    p.drawLine(centerCell.center().x(), grid.y(), centerCell.center().x(), centerCell.top() - 2);
    p.drawLine(centerCell.center().x(), centerCell.bottom() + 2, centerCell.center().x(), grid.bottom());
    p.setPen(QPen(kBarBorder, 1));
    p.drawRect(grid);

    // 读数：色块 + HEX 大字 + RGB 小字 + 操作提示
    const int infoY = grid.bottom() + 8;
    const QRect swatch(card.x() + pad, infoY, 34, 34);
    p.setPen(QPen(kBarBorder, 1));
    p.setBrush(cur);
    p.drawRoundedRect(swatch, 6, 6);

    QFont hexFont = font();
    hexFont.setPixelSize(17);
    hexFont.setBold(true);
    hexFont.setFamily(QStringLiteral("Consolas, Menlo, monospace"));
    p.setFont(hexFont);
    p.setPen(kInk);
    p.drawText(QRect(swatch.right() + 10, infoY - 2, card.width() - pad * 2 - 44, 22),
               Qt::AlignLeft | Qt::AlignVCenter, hexOf(cur));

    QFont smallFont = font();
    smallFont.setPixelSize(12);
    p.setFont(smallFont);
    p.setPen(kMuted);
    p.drawText(QRect(swatch.right() + 10, infoY + 20, card.width() - pad * 2 - 44, 18),
               Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("RGB %1, %2, %3").arg(cur.red()).arg(cur.green()).arg(cur.blue()));
    p.setFont(hintFont);
    p.drawText(QRect(card.x() + pad, card.bottom() - pad - 16, card.width() - pad * 2, 16),
               Qt::AlignLeft | Qt::AlignVCenter, hint);

    // 历史色块行：最近拾取的颜色，点击即复制
    if (!m_history.isEmpty()) {
        const int sw = 18;
        const int gap = 6;
        const int rowW = m_history.size() * sw + (m_history.size() - 1) * gap;
        int x = card.center().x() - rowW / 2;
        const int y = card.bottom() - pad - 14;
        QFont lbl = font();
        lbl.setPixelSize(10);
        p.setFont(lbl);
        p.setPen(kMuted);
        p.drawText(QRect(card.x() + pad, y - 14, 120, 12), Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("最近"));
        for (int i = 0; i < m_history.size(); ++i) {
            p.setPen(QPen(kBarBorder, 1));
            p.setBrush(m_history.at(i));
            p.drawRoundedRect(QRect(x, y, sw, sw), 4, 4);
            x += sw + gap;
        }
    }
}

QRect ColorPickerOverlay::historySwatchRect(int i) const
{
    if (i < 0 || i >= m_history.size() || !m_cardRect.isValid())
        return {};
    const int sw = 18;
    const int gap = 6;
    const int rowW = m_history.size() * sw + (m_history.size() - 1) * gap;
    const int x = m_cardRect.center().x() - rowW / 2 + i * (sw + gap);
    const int y = m_cardRect.bottom() - 10 - 14;
    return {x, y, sw, sw};
}
