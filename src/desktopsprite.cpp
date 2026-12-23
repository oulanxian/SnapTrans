#include "desktopsprite.h"

#include "appsettings.h"
#include "glossary.h"
#include "ocr.h"
#include "vocabui.h"
#include "translator.h"
#include "uistyle.h"

#include <QClipboard>
#include <QComboBox>
#include <QConicalGradient>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEnterEvent>
#include <QFont>
#include <QFrame>
#include <QFutureWatcher>
#include <QGraphicsDropShadowEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLinearGradient>
#include <QListWidget>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadialGradient>
#include <QScreen>
#include <QShortcut>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTextCursor>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <cmath>
#include <functional>

namespace {

constexpr int kFaceWidth = 100;
constexpr int kFaceHeight = 128;
constexpr int kPanelWidth = 400;
constexpr int kPanelHeight = 604;
constexpr int kMaxTranslateChars = 5000;

QString lineCharStats(const QString& t)
{
    if (t.isEmpty())
        return QStringLiteral("0 行 · 0 字");
    return QStringLiteral("%1 行 · %2 字").arg(t.count(QLatin1Char('\n')) + 1).arg(t.size());
}

QString charStats(const QString& t)
{
    return QStringLiteral("%1 字").arg(t.size());
}

QString shortModelName()
{
    QString name = OcrEngine::modelDisplayName();
    name.remove(QStringLiteral("PP-OCRv6 "));
    return name;
}

QString oneLine(const QString& t)
{
    QString s = t.simplified();
    if (s.size() > 42)
        s = s.left(42) + QStringLiteral("…");
    return s;
}

QImage imageFromClipboard()
{
    const QMimeData* md = QGuiApplication::clipboard()->mimeData();
    if (!md)
        return {};
    if (md->hasImage()) {
        const QImage img = qvariant_cast<QImage>(md->imageData());
        if (!img.isNull())
            return img;
    }
    if (md->hasUrls()) {
        for (const QUrl& u : md->urls()) {
            const QString lf = u.toLocalFile();
            if (lf.isEmpty())
                continue;
            QImage img;
            if (img.load(lf))
                return img;
        }
    }
    return {};
}

// 定版精灵图：优先内嵌资源；资源未注册时回退到程序目录旁的同名文件（便于本地调试）
QPixmap loadSpritePixmap()
{
    QPixmap pm(QStringLiteral(":/sprite/sprite-idle.png"));
    if (!pm.isNull())
        return pm;
    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        appDir + QStringLiteral("/resources/sprite/sprite-idle.png"),
        appDir + QStringLiteral("/../resources/sprite/sprite-idle.png"),
        QDir::currentPath() + QStringLiteral("/resources/sprite/sprite-idle.png"),
    };
    for (const QString& path : candidates) {
        if (pm.load(path))
            return pm;
    }
    return {};
}

// 小窗顶部头像：同一精灵图裁切头部，圆形遮罩 + 浅蓝底
QPixmap makeAvatar(const QPixmap& sprite, int size)
{
    QPixmap out(size * 2, size * 2);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    QPainterPath clip;
    clip.addEllipse(out.rect());
    p.setClipPath(clip);
    p.fillRect(out.rect(), QColor(0xE3, 0xF1, 0xF8));
    if (!sprite.isNull()) {
        // 头部（含龙角与耳饰）在原图左上区域
        const qreal sx = sprite.width() / 1247.0;
        const qreal sy = sprite.height() / 1598.0;
        const QRect head(qRound(30 * sx), qRound(10 * sy), qRound(880 * sx), qRound(880 * sy));
        p.drawPixmap(out.rect(), sprite, head.intersected(sprite.rect()));
    }
    p.setClipping(false);
    p.setPen(QPen(QColor(0xB9, 0xD9, 0xEA), 2.0));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(out.rect().adjusted(1, 1, -1, -1));
    out.setDevicePixelRatio(2.0);
    return out;
}

// ---------------------------------------------------------------- 线性图标
// 统一线宽、圆角端点的蓝青线性图标（QPainter 绘制，2 倍图保证高 DPI 清晰）
enum class IconKind { Scan, Camera, Clipboard, Copy, Download, Trash, Globe, Gear, ChevronDown, History };

QIcon lineIcon(IconKind kind, const QColor& color = QColor(0x2E, 0x7F, 0xA8))
{
    QPixmap pm(40, 40);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    QPen pen(color, 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    switch (kind) {
    case IconKind::Scan:
        p.drawLine(QPointF(6, 14), QPointF(6, 6));
        p.drawLine(QPointF(6, 6), QPointF(14, 6));
        p.drawLine(QPointF(26, 6), QPointF(34, 6));
        p.drawLine(QPointF(34, 6), QPointF(34, 14));
        p.drawLine(QPointF(34, 26), QPointF(34, 34));
        p.drawLine(QPointF(34, 34), QPointF(26, 34));
        p.drawLine(QPointF(14, 34), QPointF(6, 34));
        p.drawLine(QPointF(6, 34), QPointF(6, 26));
        p.drawLine(QPointF(11, 20), QPointF(29, 20));
        break;
    case IconKind::Camera:
        p.drawRoundedRect(QRectF(5, 12, 30, 20), 4, 4);
        p.drawLine(QPointF(14, 12), QPointF(17, 7));
        p.drawLine(QPointF(17, 7), QPointF(23, 7));
        p.drawLine(QPointF(23, 7), QPointF(26, 12));
        p.drawEllipse(QPointF(20, 22), 5.5, 5.5);
        break;
    case IconKind::Clipboard:
        p.drawRoundedRect(QRectF(9, 7, 22, 28), 4, 4);
        p.drawRoundedRect(QRectF(15, 4, 10, 7), 3, 3);
        p.drawLine(QPointF(15, 19), QPointF(25, 19));
        p.drawLine(QPointF(15, 25), QPointF(22, 25));
        break;
    case IconKind::Copy:
        p.drawRoundedRect(QRectF(13, 13, 20, 22), 4, 4);
        p.drawLine(QPointF(27, 13), QPointF(27, 9));
        p.drawLine(QPointF(27, 5), QPointF(11, 5));
        p.drawLine(QPointF(7, 9), QPointF(7, 27));
        break;
    case IconKind::Download:
        p.drawLine(QPointF(20, 6), QPointF(20, 24));
        p.drawLine(QPointF(12, 17), QPointF(20, 25));
        p.drawLine(QPointF(28, 17), QPointF(20, 25));
        p.drawLine(QPointF(7, 29), QPointF(7, 34));
        p.drawLine(QPointF(7, 34), QPointF(33, 34));
        p.drawLine(QPointF(33, 34), QPointF(33, 29));
        break;
    case IconKind::Trash:
        p.drawLine(QPointF(7, 11), QPointF(33, 11));
        p.drawLine(QPointF(15, 11), QPointF(15, 7));
        p.drawLine(QPointF(15, 7), QPointF(25, 7));
        p.drawLine(QPointF(25, 7), QPointF(25, 11));
        p.drawLine(QPointF(11, 11), QPointF(13, 33));
        p.drawLine(QPointF(13, 33), QPointF(27, 33));
        p.drawLine(QPointF(27, 33), QPointF(29, 11));
        p.drawLine(QPointF(20, 17), QPointF(20, 27));
        break;
    case IconKind::Globe:
        p.drawEllipse(QPointF(20, 20), 14, 14);
        p.drawEllipse(QPointF(20, 20), 6.5, 14);
        p.drawLine(QPointF(6.5, 20), QPointF(33.5, 20));
        break;
    case IconKind::Gear:
        p.drawEllipse(QPointF(20, 20), 6, 6);
        for (int i = 0; i < 8; ++i) {
            const qreal a = i * 3.141592653589793 / 4.0;
            p.drawLine(QPointF(20 + std::cos(a) * 10.5, 20 + std::sin(a) * 10.5),
                       QPointF(20 + std::cos(a) * 14.5, 20 + std::sin(a) * 14.5));
        }
        break;
    case IconKind::ChevronDown:
        p.drawLine(QPointF(10, 15), QPointF(20, 25));
        p.drawLine(QPointF(20, 25), QPointF(30, 15));
        break;
    case IconKind::History:
        p.drawArc(QRectF(7, 7, 26, 26), 60 * 16, 300 * 16);
        p.drawLine(QPointF(7, 8), QPointF(7, 15));
        p.drawLine(QPointF(7, 15), QPointF(14, 15));
        p.drawLine(QPointF(20, 13), QPointF(20, 20));
        p.drawLine(QPointF(20, 20), QPointF(26, 24));
        break;
    }
    pm.setDevicePixelRatio(2.0);
    return QIcon(pm);
}

void withIcon(QPushButton* btn, IconKind kind, bool onPrimary = false)
{
    btn->setIcon(lineIcon(kind, onPrimary ? QColor(Qt::white) : QColor(0x2E, 0x7F, 0xA8)));
    btn->setIconSize(QSize(16, 16));
}

// ---------------------------------------------------------------- 快捷动作轮盘
// 右键 / 长按打开的快捷动作轮盘：截图 / OCR / 翻译 / 历史 / 设置环绕中心，
// 底部保留「隐藏 / 退出」小字入口。中心是精灵头像，点击直接开/收小窗；
// 空白处点击或 Esc 关闭。打开时按钮从中心带过冲地绽放，悬停弹性放大、
// 颜色平滑过渡，头像轻微呼吸。无 Q_OBJECT：选中经 onAction 回调
// （"hide" / "quit" / "panel" 由精灵处理，其余见 DesktopSprite::actionRequested）。
class ActionWheel : public QWidget
{
public:
    explicit ActionWheel(QWidget* parent = nullptr)
        : QWidget(parent, Qt::Popup | Qt::FramelessWindowHint)
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_NoSystemBackground);
        setMouseTracking(true);
        setFixedSize(262, 262);
        setCursor(Qt::PointingHandCursor);
        setToolTip(QStringLiteral("点击空白处或按 Esc 关闭；中间头像可打开小窗"));
        m_avatar = makeAvatar(loadSpritePixmap(), 34);
        m_clock.start();
        m_anim = new QTimer(this);
        m_anim->setInterval(16);
        connect(m_anim, &QTimer::timeout, this, [this] { tick(); });
    }

    std::function<void(const QString&)> onAction;

    void popupAt(const QPoint& centerGlobal, const QRect& avail)
    {
        QPoint pos = centerGlobal - QPoint(width() / 2, height() / 2);
        pos.setX(qBound(avail.left() + 4, pos.x(),
                        qMax(avail.left() + 4, avail.right() - width() - 3)));
        pos.setY(qBound(avail.top() + 4, pos.y(),
                        qMax(avail.top() + 4, avail.bottom() - height() - 3)));
        move(pos);
        m_hover = -1;
        m_openT = 0.0;
        m_centerT = 0.0;
        for (int i = 0; i < kItems.size(); ++i)
            m_hoverT[i] = 0.0;
        show();
        raise();
        activateWindow();
        setFocus(Qt::OtherFocusReason);
        m_anim->start();
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        const QPointF center(wheelCenter());
        const qreal openE = easeOutBack(m_openT);

        // 整体随展开淡入；按钮位置带过冲（先冲出再回弹到位）
        p.setOpacity(m_openT);

        // 五个动作项：绽放 + 悬停弹性放大与颜色过渡
        for (int i = 0; i < kItems.size(); ++i) {
            const QPointF c = itemCenter(i, openE);
            const qreal hp = m_hoverT[i];
            const qreal grow = 0.55 + 0.45 * m_openT;
            const qreal r = 28.0 * grow * (1.0 + 0.08 * hp);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(20, 56, 80, qRound(40 * m_openT)));
            p.drawEllipse(c + QPointF(0, 2.5), r, r); // 柔和投影
            p.setPen(QPen(lerp(QColor(0xE2, 0xEA, 0xEF), QColor(0x21, 0x74, 0x92), hp), 1.0));
            p.setBrush(lerp(QColor(0xF6, 0xFA, 0xFC), QColor(0x21, 0x74, 0x92), hp));
            p.drawEllipse(c, r, r);
            const QColor fg = lerp(QColor(0x2E, 0x7F, 0xA8), QColor(Qt::white), hp);
            const QPixmap icon = lineIcon(kItems.at(i).icon, fg).pixmap(40, 40);
            const qreal ir = 17.0 * grow;
            p.drawPixmap(QRectF(c.x() - ir / 2, c.y() - r * 0.62, ir, ir), icon, icon.rect());
            QFont f = font();
            f.setPointSize(8.5);
            f.setBold(hp > 0.5);
            p.setFont(f);
            p.setPen(lerp(QColor(0x2A, 0x40, 0x4E), QColor(Qt::white), hp));
            p.drawText(QRectF(c.x() - 32, c.y() + 3, 64, 16),
                       Qt::AlignCenter, kItems.at(i).label);
        }

        // 中心：精灵头像（轻微呼吸 + 悬停放大），点击开/收小窗
        {
            const qreal appear = qBound(0.0, (m_openT - 0.30) / 0.70, 1.0);
            if (appear > 0.0) {
                p.setOpacity(appear * m_openT);
                const qreal breathe = 1.0 + 0.02 * std::sin(m_clock.elapsed() * 0.0022);
                const qreal cr = 37.0 * appear * breathe * (1.0 + 0.06 * m_centerT);
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(20, 56, 80, qRound(42 * appear)));
                p.drawEllipse(center + QPointF(0, 2.5), cr, cr);
                if (!m_avatar.isNull()) {
                    p.drawPixmap(QRectF(center.x() - cr, center.y() - cr, cr * 2, cr * 2),
                                 m_avatar, m_avatar.rect());
                } else {
                    p.setPen(QPen(QColor(0xCF, 0xDD, 0xE7), 1.0));
                    p.setBrush(QColor(0xFA, 0xFC, 0xFD));
                    p.drawEllipse(center, cr, cr);
                }
                p.setPen(QPen(lerp(QColor(0xCF, 0xDD, 0xE7), QColor(0x21, 0x74, 0x92), m_centerT), 1.2));
                p.setBrush(Qt::NoBrush);
                p.drawEllipse(center, cr, cr);
            }
        }

        // 底部小字：隐藏 / 退出（最后淡入）
        {
            const qreal appear = qBound(0.0, (m_openT - 0.55) / 0.45, 1.0);
            if (appear > 0.0) {
                p.setOpacity(appear * m_openT);
                const QRectF pill(width() / 2.0 - 84, height() - 25, 168, 21);
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(20, 56, 80, 36));
                p.drawRoundedRect(pill.translated(0, 2), 10.5, 10.5);
                p.setPen(QPen(QColor(0xD8, 0xE2, 0xE9), 1.0));
                p.setBrush(QColor(255, 255, 255, 242));
                p.drawRoundedRect(pill, 10.5, 10.5);
                QFont f = font();
                f.setPointSize(8);
                p.setFont(f);
                p.setPen(m_hover == -2 ? QColor(0x0E, 0x6E, 0x8C) : QColor(0x5E, 0x76, 0x82));
                p.drawText(hideRect(), Qt::AlignCenter, QStringLiteral("隐藏精灵"));
                p.setPen(m_hover == -3 ? QColor(0xC0, 0x39, 0x2B) : QColor(0x5E, 0x76, 0x82));
                p.drawText(quitRect(), Qt::AlignCenter, QStringLiteral("退出"));
            }
        }
        p.setOpacity(1.0);
    }

    void mouseMoveEvent(QMouseEvent* e) override
    {
        const int h = hitTest(e->position());
        if (h != m_hover) {
            m_hover = h;
            if (!m_anim->isActive())
                m_anim->start(); // 呼吸之外，悬停过渡也需要帧驱动
            update();
        }
        QWidget::mouseMoveEvent(e);
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() != Qt::LeftButton) {
            QWidget::mousePressEvent(e);
            return;
        }
        const int h = hitTest(e->position());
        hide();
        if (!onAction)
            return;
        if (h >= 0)
            onAction(kItems.at(h).action);
        else if (h == -2)
            onAction(QStringLiteral("hide"));
        else if (h == -3)
            onAction(QStringLiteral("quit"));
        else if (h == -4)
            onAction(QStringLiteral("panel"));
        // 空白：仅关闭
    }

    void keyPressEvent(QKeyEvent* e) override
    {
        if (e->key() == Qt::Key_Escape) {
            hide();
            return;
        }
        QWidget::keyPressEvent(e);
    }

    void leaveEvent(QEvent* e) override
    {
        m_hover = -1;
        update();
        QWidget::leaveEvent(e);
    }

    void hideEvent(QHideEvent* e) override
    {
        m_anim->stop(); // 不可见时停帧省电
        QWidget::hideEvent(e);
    }

private:
    struct Item {
        const char* action;
        const char* label;
        IconKind icon;
    };
    static inline const QList<Item> kItems = {
        {"capture", "截图", IconKind::Camera},
        {"ocr", "OCR", IconKind::Scan},
        {"translate", "翻译", IconKind::Globe},
        {"history", "历史", IconKind::History},
        {"settings", "设置", IconKind::Gear},
    };

    static qreal easeOutBack(qreal x)
    {
        const qreal c1 = 1.70158;
        const qreal c3 = c1 + 1.0;
        const qreal t = x - 1.0;
        return 1.0 + c3 * t * t * t + c1 * t * t;
    }

    static QColor lerp(const QColor& a, const QColor& b, qreal t)
    {
        t = qBound(0.0, t, 1.0);
        return QColor(a.red() + qRound((b.red() - a.red()) * t),
                      a.green() + qRound((b.green() - a.green()) * t),
                      a.blue() + qRound((b.blue() - a.blue()) * t));
    }

    QPointF wheelCenter() const
    {
        return QPointF(width() / 2.0, height() / 2.0 - 5);
    }

    QPointF itemCenter(int i, qreal openE) const
    {
        const qreal angle = -3.141592653589793 / 2.0
            + i * 2.0 * 3.141592653589793 / kItems.size();
        return wheelCenter() + QPointF(std::cos(angle), std::sin(angle)) * (86.0 * openE);
    }

    QRectF hideRect() const { return QRectF(width() / 2.0 - 82, height() - 24, 80, 18); }
    QRectF quitRect() const { return QRectF(width() / 2.0 + 2, height() - 24, 80, 18); }

    // 返回动作下标 0~4；-2 隐藏；-3 退出；-4 中心头像；-1 无
    int hitTest(const QPointF& pos) const
    {
        for (int i = 0; i < kItems.size(); ++i) {
            const QPointF d = pos - itemCenter(i, 1.0);
            if (d.x() * d.x() + d.y() * d.y() <= 31 * 31)
                return i;
        }
        {
            const QPointF d = pos - wheelCenter();
            if (d.x() * d.x() + d.y() * d.y() <= 39 * 39)
                return -4;
        }
        if (hideRect().contains(pos))
            return -2;
        if (quitRect().contains(pos))
            return -3;
        return -1;
    }

    void tick()
    {
        // 展开：约 260ms 线性推进，绘制端用 easeOutBack 做过冲回弹
        m_openT = qMin(1.0, m_openT + 0.062);
        for (int i = 0; i < kItems.size(); ++i) {
            const qreal target = (m_hover == i) ? 1.0 : 0.0;
            const qreal d = target - m_hoverT[i];
            m_hoverT[i] = qAbs(d) > 0.004 ? m_hoverT[i] + d * 0.30 : target;
        }
        {
            const qreal target = (m_hover == -4) ? 1.0 : 0.0;
            const qreal d = target - m_centerT;
            m_centerT = qAbs(d) > 0.004 ? m_centerT + d * 0.30 : target;
        }
        update(); // 头像呼吸需要持续帧；轮盘是短命 Popup，可见期间常驻可接受
    }

    QTimer* m_anim = nullptr;
    QElapsedTimer m_clock;
    QPixmap m_avatar;
    qreal m_openT = 0.0;                    // 展开进度 0..1
    qreal m_hoverT[5] = {0, 0, 0, 0, 0};    // 各项悬停过渡进度
    qreal m_centerT = 0.0;                  // 中心头像悬停过渡进度
    int m_hover = -1;
};

} // namespace

DesktopSprite::DesktopSprite(const AppSettings* settings, QWidget* parent)
    : QWidget(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint)
    , m_settings(settings)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_NoSystemBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setWindowTitle(QStringLiteral("SnapTrans 桌面精灵"));
    setAccessibleName(QStringLiteral("SnapTrans 桌面精灵"));
    setToolTip(QStringLiteral("SnapTrans 精灵\n左键单击打开 / 收起小窗，拖动可移动位置（拖到边缘自动贴边隐藏）\n右键或长按打开快捷动作轮盘"));
    setCursor(Qt::PointingHandCursor);
    setFixedSize(kFaceWidth, kFaceHeight);

    const QPixmap full = loadSpritePixmap();
    if (!full.isNull())
        m_sprite = full.scaledToHeight(384, Qt::SmoothTransformation);

    m_debounce = new QTimer(this);
    m_debounce->setSingleShot(true);
    m_debounce->setInterval(700);
    connect(m_debounce, &QTimer::timeout, this, [this] {
        if (!m_src->toPlainText().trimmed().isEmpty())
            startTranslate();
    });

    buildPanel();
    refreshSettings();
    updateOcrStats();
    updateTranslateCounts();
    updateBusyUi();
    refreshHistoryLists();
    showMode(Mode::Ocr);

    // 动画定时器只在精灵可见时运行（见 showEvent/hideEvent），隐藏时不费电
    m_animTimer = new QTimer(this);
    m_animTimer->setInterval(50);
    connect(m_animTimer, &QTimer::timeout, this, [this] {
        ++m_frames;
        update();
    });
    m_feedbackTimer = new QTimer(this);
    m_feedbackTimer->setSingleShot(true);
    m_feedbackTimer->setInterval(1900);
    connect(m_feedbackTimer, &QTimer::timeout, this, [this] {
        m_feedbackKind = 0;
        m_feedbackText.clear();
        update();
    });

    // 左键长按打开轮盘（移动/松手即取消，见鼠标事件）
    m_longPressTimer = new QTimer(this);
    m_longPressTimer->setSingleShot(true);
    m_longPressTimer->setInterval(550);
    connect(m_longPressTimer, &QTimer::timeout, this, [this] {
        if (m_pressed && !m_dragging) {
            m_suppressClick = true; // 松手不再切换小窗
            m_pressed = false;      // 轮盘 Popup 接管鼠标，松手事件可能不到精灵
            openActionWheel();
        }
    });
    // 贴边探出/缩回滑动：指数逼近，约 200ms 到位
    m_slideTimer = new QTimer(this);
    m_slideTimer->setInterval(16);
    connect(m_slideTimer, &QTimer::timeout, this, [this] {
        const QPoint cur = frameGeometry().topLeft();
        const QPoint delta = m_slideTarget - cur;
        if (delta.manhattanLength() <= 2) {
            move(m_slideTarget);
            m_slideTimer->stop();
        } else {
            move(cur + QPoint(qRound(delta.x() * 0.35), qRound(delta.y() * 0.35)));
        }
        if (m_panel && m_panel->isVisible())
            positionPanel();
    });
    // 离开精灵后延迟缩回半隐藏（小窗/轮盘打开或悬停时不缩）
    m_dockHideTimer = new QTimer(this);
    m_dockHideTimer->setSingleShot(true);
    m_dockHideTimer->setInterval(650);
    connect(m_dockHideTimer, &QTimer::timeout, this, [this] {
        if (m_dockEdge != DockEdge::None && !m_hover && !m_panelOpen && !m_dragging
            && !(m_wheel && m_wheel->isVisible())) {
            m_dockHidden = true;
            slideTo(dockedPosition(true));
        }
    });

    placeDefault();
}

DesktopSprite::~DesktopSprite()
{
    delete m_wheel; // 轮盘是无父顶层窗，手动释放
    m_wheel = nullptr;
}

// ================================================================ 小窗构建

void DesktopSprite::buildPanel()
{
    m_panel = new QFrame(this, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    m_panel->setAttribute(Qt::WA_TranslucentBackground);
    m_panel->setWindowTitle(QStringLiteral("SnapTrans 精灵小窗"));
    m_panel->setAccessibleName(QStringLiteral("SnapTrans 精灵小窗"));
    m_panel->resize(kPanelWidth, kPanelHeight);

    auto* outer = new QVBoxLayout(m_panel);
    outer->setContentsMargins(10, 8, 10, 12);
    outer->setSpacing(0);

    auto* card = new QFrame(m_panel);
    card->setObjectName(QStringLiteral("spritePanel"));
    // 素色卡片 + 细边框（不用渐变与大圆角，避免塑料感）
    card->setStyleSheet(QStringLiteral(
        "QFrame#spritePanel{background:#F5F9FB;border:1px solid #D0E0E8;border-radius:12px;}"
        "QFrame#spritePanel QPlainTextEdit{background:#FFFFFF;border:1px solid #DCE8F0;"
        "border-radius:7px;padding:8px;}"
        "QFrame#spritePanel QPlainTextEdit:focus{border:1px solid #4FA8C9;}"
        "QFrame#spritePanel QPushButton{background:#FFFFFF;border:1px solid #D3E2EC;"
        "border-radius:6px;padding:4px 11px;color:#2B3A47;}"
        "QFrame#spritePanel QPushButton:hover{background:#EDF6FA;border-color:#9CC8DC;color:#1E6E8C;}"
        "QFrame#spritePanel QPushButton:disabled{background:#F2F6F8;border-color:#E2EBF0;color:#A9B8C2;}"
        "QFrame#spritePanel QPushButton[variant=\"primary\"]{background:#2E8FB5;border-color:#2E8FB5;"
        "color:#FFFFFF;font-weight:600;}"
        "QFrame#spritePanel QPushButton[variant=\"primary\"]:hover{background:#267E9F;color:#FFFFFF;}"
        "QFrame#spritePanel QPushButton[variant=\"primary\"]:disabled{background:#B9D9E8;"
        "border-color:#B9D9E8;color:#FFFFFF;}"
        "QFrame#spritePanel QPushButton[variant=\"ghost\"]{background:transparent;border-color:transparent;"
        "color:#5E7484;}"
        "QFrame#spritePanel QPushButton[variant=\"ghost\"]:hover{background:#E2EFF5;color:#1E6E8C;}"
        "QFrame#spritePanel QPushButton[segment=\"true\"]{background:#E6EFF3;border:1px solid transparent;"
        "color:#5E7484;padding:4px 12px;font-weight:600;}"
        "QFrame#spritePanel QPushButton[segment=\"true\"]:checked{background:#FFFFFF;"
        "border:1px solid #9CC8DC;color:#1E6E8C;}"
        "QFrame#spritePanel QListWidget{background:#FFFFFF;border:1px solid #DCE8F0;border-radius:7px;"
        "padding:3px;outline:0;}"
        "QFrame#spritePanel QListWidget::item{padding:2px 6px;border-radius:5px;color:#3A4A57;}"
        "QFrame#spritePanel QListWidget::item:hover{background:#EDF6FA;}"
        "QFrame#spritePanel QListWidget::item:selected{background:#DDEEF6;color:#1E6E8C;}"
        "QFrame#spritePanel QLabel[role=\"badge\"]{color:#1E6E8C;background:#E0F0F6;"
        "border:1px solid #C4DFEC;}"));
    auto* shadow = new QGraphicsDropShadowEffect(card);
    shadow->setBlurRadius(32);
    shadow->setOffset(0, 8);
    shadow->setColor(QColor(24, 62, 88, 58));
    card->setGraphicsEffect(shadow);
    outer->addWidget(card);

    auto* lay = new QVBoxLayout(card);
    lay->setContentsMargins(12, 10, 12, 10);
    lay->setSpacing(7);

    // ---------------- 标题区：头像 + 名称/状态行 ----------------
    auto* head = new QHBoxLayout;
    head->setSpacing(8);
    auto* avatar = new QLabel(card);
    avatar->setPixmap(makeAvatar(loadSpritePixmap(), 34));
    avatar->setFixedSize(34, 34);
    head->addWidget(avatar, 0, Qt::AlignVCenter);
    auto* titles = new QVBoxLayout;
    titles->setSpacing(1);
    auto* title = new QLabel(QStringLiteral("SnapTrans 精灵"), card);
    title->setProperty("role", "panelTitle");
    titles->addWidget(title);
    m_headerStatus = UiStyle::muted(QString(), card);
    m_headerStatus->setWordWrap(true);
    titles->addWidget(m_headerStatus);
    head->addLayout(titles, 1);
    auto* settingsBtn = UiStyle::ghostButton(QString(), card);
    withIcon(settingsBtn, IconKind::Gear);
    settingsBtn->setFixedWidth(30);
    settingsBtn->setAccessibleName(QStringLiteral("设置"));
    settingsBtn->setToolTip(QStringLiteral("打开 SnapTrans 设置（OCR 模型、翻译引擎、桌面精灵开关等）"));
    auto* collapseBtn = UiStyle::ghostButton(QString(), card);
    withIcon(collapseBtn, IconKind::ChevronDown);
    collapseBtn->setFixedWidth(30);
    collapseBtn->setAccessibleName(QStringLiteral("收起小窗"));
    collapseBtn->setToolTip(QStringLiteral("收起小窗，精灵仍留在桌面（Esc）"));
    head->addWidget(settingsBtn, 0, Qt::AlignVCenter);
    head->addWidget(collapseBtn, 0, Qt::AlignVCenter);
    lay->addLayout(head);

    // ---------------- 模式切换 ----------------
    auto* segRow = new QHBoxLayout;
    segRow->setSpacing(6);
    m_ocrTabBtn = new QPushButton(QStringLiteral("OCR 文字提取"), card);
    withIcon(m_ocrTabBtn, IconKind::Scan);
    m_ocrTabBtn->setProperty("segment", true);
    m_ocrTabBtn->setCheckable(true);
    m_ocrTabBtn->setCursor(Qt::PointingHandCursor);
    m_ocrTabBtn->setToolTip(QStringLiteral("识别图片文字，结果直接显示在精灵小窗里"));
    m_transTabBtn = new QPushButton(QStringLiteral("翻译"), card);
    withIcon(m_transTabBtn, IconKind::Globe);
    m_transTabBtn->setProperty("segment", true);
    m_transTabBtn->setCheckable(true);
    m_transTabBtn->setCursor(Qt::PointingHandCursor);
    m_transTabBtn->setToolTip(QStringLiteral("输入、粘贴或截图识别后翻译"));
    segRow->addWidget(m_ocrTabBtn, 1);
    segRow->addWidget(m_transTabBtn, 1);
    lay->addLayout(segRow);

    // ---------------- 内容页 ----------------
    m_stack = new QStackedWidget(card);
    m_stack->addWidget(buildOcrPage());
    m_stack->addWidget(buildTranslatePage());
    lay->addWidget(m_stack, 1);

    // ---------------- 状态行 ----------------
    m_status = new QLabel(card);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_status->setMinimumHeight(26);
    m_status->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    lay->addWidget(m_status);
    UiStyle::setStatus(m_status, QStringLiteral("点击精灵可收起小窗；拖动精灵可移动位置"));

    // ---------------- 信号 ----------------
    connect(m_ocrTabBtn, &QPushButton::clicked, this, [this] { showMode(Mode::Ocr); });
    connect(m_transTabBtn, &QPushButton::clicked, this, [this] { showMode(Mode::Translate); });
    connect(settingsBtn, &QPushButton::clicked, this, &DesktopSprite::settingsRequested);
    connect(collapseBtn, &QPushButton::clicked, this, &DesktopSprite::collapsePanel);

    auto* scEsc = new QShortcut(QKeySequence(Qt::Key_Escape), m_panel);
    scEsc->setContext(Qt::WidgetWithChildrenShortcut);
    connect(scEsc, &QShortcut::activated, this, &DesktopSprite::collapsePanel);

    const auto translateShortcut = [this](Qt::Key key) {
        auto* sc = new QShortcut(QKeySequence(Qt::CTRL | key), m_panel);
        sc->setContext(Qt::WidgetWithChildrenShortcut);
        connect(sc, &QShortcut::activated, this, [this] {
            if (m_stack->currentIndex() == 1)
                startTranslate();
        });
    };
    translateShortcut(Qt::Key_Return);
    translateShortcut(Qt::Key_Enter); // 小键盘 Enter

    m_panel->hide();
}

QWidget* DesktopSprite::buildOcrPage()
{
    auto* page = new QWidget(m_stack);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 2, 0, 0);
    lay->setSpacing(7);

    auto* actions = new QHBoxLayout;
    actions->setSpacing(7);
    m_ocrPasteBtn = UiStyle::primaryButton(QStringLiteral("识别剪贴板"), page);
    withIcon(m_ocrPasteBtn, IconKind::Clipboard, true);
    m_ocrPasteBtn->setToolTip(QStringLiteral("识别剪贴板中的图片文字（复制图片或截图后点这里）"));
    m_ocrShotBtn = new QPushButton(QStringLiteral("截图 OCR"), page);
    withIcon(m_ocrShotBtn, IconKind::Camera);
    m_ocrShotBtn->setToolTip(QStringLiteral("开始截图；框选后点击工具栏的 OCR，识别结果会显示在这里"));
    m_modelBadge = UiStyle::badge(shortModelName(), page);
    m_modelBadge->setToolTip(QStringLiteral("当前 OCR 模型等级与上次识别耗时；可在「设置 → OCR」切换 Tiny / Small / Medium"));
    actions->addWidget(m_ocrPasteBtn);
    actions->addWidget(m_ocrShotBtn);
    actions->addStretch(1);
    actions->addWidget(m_modelBadge, 0, Qt::AlignVCenter);
    lay->addLayout(actions);

    auto* textHead = new QHBoxLayout;
    textHead->setSpacing(8);
    textHead->addWidget(UiStyle::section(QStringLiteral("识别文字"), page));
    textHead->addStretch(1);
    m_ocrCount = UiStyle::muted(QStringLiteral("0 行 · 0 字"), page);
    textHead->addWidget(m_ocrCount);
    lay->addLayout(textHead);

    m_ocrText = new QPlainTextEdit(page);
    m_ocrText->setPlaceholderText(
        QStringLiteral("还没有识别结果：点「识别剪贴板」，或「截图 OCR」框选图片文字…"));
    m_ocrText->setTabChangesFocus(true);
    m_ocrText->setMinimumHeight(150);
    lay->addWidget(m_ocrText, 1);

    auto* bottom = new QHBoxLayout;
    bottom->setSpacing(7);
    m_ocrCopyBtn = new QPushButton(QStringLiteral("复制文字"), page);
    withIcon(m_ocrCopyBtn, IconKind::Copy);
    m_ocrCopyBtn->setToolTip(QStringLiteral("把识别结果复制到剪贴板"));
    m_ocrExportBtn = new QPushButton(QStringLiteral("导出 TXT"), page);
    withIcon(m_ocrExportBtn, IconKind::Download);
    m_ocrExportBtn->setToolTip(QStringLiteral("把识别结果保存为 UTF-8 文本文件"));
    auto* clearBtn = UiStyle::ghostButton(QStringLiteral("清空"), page);
    withIcon(clearBtn, IconKind::Trash);
    clearBtn->setToolTip(QStringLiteral("清空识别结果（识别进行中会同时取消）"));
    bottom->addWidget(m_ocrCopyBtn);
    bottom->addWidget(m_ocrExportBtn);
    bottom->addStretch(1);
    bottom->addWidget(clearBtn);
    lay->addLayout(bottom);

    auto* histHead = new QHBoxLayout;
    histHead->setSpacing(8);
    histHead->addWidget(UiStyle::section(QStringLiteral("最近识别"), page));
    histHead->addStretch(1);
    histHead->addWidget(UiStyle::muted(QStringLiteral("点击回填"), page));
    lay->addLayout(histHead);
    m_ocrHistory = new QListWidget(page);
    m_ocrHistory->setFixedHeight(64);
    m_ocrHistory->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    lay->addWidget(m_ocrHistory);

    connect(m_ocrPasteBtn, &QPushButton::clicked, this, &DesktopSprite::recognizeClipboard);
    connect(m_ocrShotBtn, &QPushButton::clicked, this, &DesktopSprite::screenshotRequested);
    connect(m_ocrText, &QPlainTextEdit::textChanged, this, &DesktopSprite::updateOcrStats);
    connect(m_ocrCopyBtn, &QPushButton::clicked, this, &DesktopSprite::copyOcrText);
    connect(m_ocrExportBtn, &QPushButton::clicked, this, &DesktopSprite::exportOcrText);
    connect(clearBtn, &QPushButton::clicked, this, &DesktopSprite::clearOcr);
    connect(m_ocrHistory, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        const int idx = item->data(Qt::UserRole).toInt();
        if (idx < 0 || idx >= m_ocrHistoryData.size())
            return;
        if (m_ocrBusy) { // 回填即放弃在途识别，避免结果覆盖
            ++m_ocrSeq;
            m_ocrBusy = false;
            updateBusyUi();
        }
        m_ocrText->setPlainText(m_ocrHistoryData.at(idx));
        setStatus(QStringLiteral("已回填历史识别结果（%1 字）").arg(m_ocrHistoryData.at(idx).size()));
    });
    return page;
}

QWidget* DesktopSprite::buildTranslatePage()
{
    auto* page = new QWidget(m_stack);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 2, 0, 0);
    lay->setSpacing(5);

    auto* top = new QHBoxLayout;
    top->setSpacing(7);
    top->addWidget(UiStyle::section(QStringLiteral("目标语言"), page));
    m_target = new QComboBox(page);
    for (const auto& [name, code] : Translator::languages())
        m_target->addItem(name, code);
    if (m_settings) {
        if (const int idx = m_target->findData(m_settings->targetLang); idx >= 0)
            m_target->setCurrentIndex(idx);
    }
    m_target->setMinimumWidth(104);
    m_target->setToolTip(QStringLiteral("识别语言与目标语言相同时，自动改用备用目标语言（设置 → 翻译）"));
    top->addWidget(m_target);
    top->addStretch(1);
    m_transShotBtn = new QPushButton(QStringLiteral("截图翻译"), page);
    withIcon(m_transShotBtn, IconKind::Camera);
    m_transShotBtn->setToolTip(QStringLiteral("开始截图；框选后点击工具栏的翻译，原文与译文会显示在这里"));
    top->addWidget(m_transShotBtn);
    lay->addLayout(top);

    auto* srcHead = new QHBoxLayout;
    srcHead->setSpacing(8);
    srcHead->addWidget(UiStyle::section(QStringLiteral("原文（可修改，自动重译）"), page));
    srcHead->addStretch(1);
    m_srcCount = UiStyle::muted(QStringLiteral("0 行 · 0 字"), page);
    srcHead->addWidget(m_srcCount);
    lay->addLayout(srcHead);

    m_src = new QPlainTextEdit(page);
    m_src->setPlaceholderText(QStringLiteral("输入或粘贴要翻译的文字，停顿后自动翻译；也可以点「截图翻译」…"));
    m_src->setTabChangesFocus(true);
    m_src->setMinimumHeight(96);
    lay->addWidget(m_src, 1);

    auto* mid = new QHBoxLayout;
    mid->setSpacing(7);
    m_translateBtn = UiStyle::primaryButton(QStringLiteral("翻译"), page);
    withIcon(m_translateBtn, IconKind::Globe, true);
    m_translateBtn->setToolTip(QStringLiteral("立即翻译原文（Ctrl+Enter）"));
    m_pasteBtn = new QPushButton(QStringLiteral("粘贴"), page);
    withIcon(m_pasteBtn, IconKind::Clipboard);
    m_pasteBtn->setToolTip(QStringLiteral("把剪贴板中的文字填入原文并立即翻译"));
    auto* clearBtn = UiStyle::ghostButton(QStringLiteral("清空"), page);
    withIcon(clearBtn, IconKind::Trash);
    clearBtn->setToolTip(QStringLiteral("清空原文与译文（翻译进行中会同时取消）"));
    mid->addWidget(m_translateBtn);
    mid->addWidget(m_pasteBtn);
    mid->addStretch(1);
    mid->addWidget(clearBtn);
    lay->addLayout(mid);

    auto* dstHead = new QHBoxLayout;
    dstHead->setSpacing(8);
    dstHead->addWidget(UiStyle::section(QStringLiteral("译文"), page));
    dstHead->addStretch(1);
    m_dstCount = UiStyle::muted(QStringLiteral("0 字"), page);
    dstHead->addWidget(m_dstCount);
    lay->addLayout(dstHead);

    m_dst = new QPlainTextEdit(page);
    m_dst->setReadOnly(true);
    m_dst->setPlaceholderText(
        QStringLiteral("还没有译文：在上方输入原文，或点「粘贴」/「截图翻译」开始…"));
    m_dst->setMinimumHeight(110);
    lay->addWidget(m_dst, 1);

    auto* bottom = new QHBoxLayout;
    bottom->setSpacing(7);
    m_copySrcBtn = new QPushButton(QStringLiteral("复制原文"), page);
    withIcon(m_copySrcBtn, IconKind::Copy);
    m_copySrcBtn->setToolTip(QStringLiteral("复制原文到剪贴板"));
    m_copyDstBtn = new QPushButton(QStringLiteral("复制译文"), page);
    withIcon(m_copyDstBtn, IconKind::Copy);
    m_copyDstBtn->setToolTip(QStringLiteral("复制译文到剪贴板"));
    bottom->addWidget(m_copySrcBtn);
    bottom->addWidget(m_copyDstBtn);
    bottom->addStretch(1);
    lay->addLayout(bottom);

    auto* histHead = new QHBoxLayout;
    histHead->setSpacing(8);
    histHead->addWidget(UiStyle::section(QStringLiteral("翻译历史"), page));
    histHead->addStretch(1);
    histHead->addWidget(UiStyle::muted(QStringLiteral("点击回填"), page));
    lay->addLayout(histHead);
    m_transHistory = new QListWidget(page);
    m_transHistory->setFixedHeight(56);
    m_transHistory->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    lay->addWidget(m_transHistory);

    connect(m_transShotBtn, &QPushButton::clicked, this, &DesktopSprite::screenshotRequested);
    connect(m_target, &QComboBox::currentIndexChanged, this, [this] {
        updateHeaderStatus();
        if (m_src->toPlainText().trimmed().isEmpty())
            return;
        if (m_transBusy) {
            // 不吞掉切换：当前翻译完成后自动按新目标语言重译
            m_pendingRetranslate = true;
            setStatus(QStringLiteral("目标语言已切换为 %1，当前翻译完成后自动重译")
                          .arg(Translator::langDisplayName(m_target->currentData().toString())));
            return;
        }
        startTranslate();
    });
    connect(m_src, &QPlainTextEdit::textChanged, this, [this] {
        updateTranslateCounts();
        if (m_settingText)
            return;
        m_ocrLang.clear(); // 手动改动后不再沿用 OCR 语言作源语言
        if (m_src->toPlainText().trimmed().isEmpty()) {
            cancelTranslate();
            m_dst->clear();
            updateTranslateCounts();
            return;
        }
        m_debounce->start(); // 改原文防抖自动重译（README 承诺）
    });
    connect(m_translateBtn, &QPushButton::clicked, this, &DesktopSprite::startTranslate);
    connect(m_pasteBtn, &QPushButton::clicked, this, &DesktopSprite::pasteClipboard);
    connect(clearBtn, &QPushButton::clicked, this, &DesktopSprite::clearTranslate);
    connect(m_copySrcBtn, &QPushButton::clicked, this, &DesktopSprite::copyOriginal);
    connect(m_copyDstBtn, &QPushButton::clicked, this, &DesktopSprite::copyTranslated);
    connect(m_transHistory, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        const int idx = item->data(Qt::UserRole).toInt();
        if (idx < 0 || idx >= m_transHistoryData.size())
            return;
        cancelTranslate();
        m_ocrLang.clear();
        m_settingText = true;
        m_src->setPlainText(m_transHistoryData.at(idx).first);
        m_settingText = false;
        m_dst->setPlainText(m_transHistoryData.at(idx).second);
        updateTranslateCounts();
        setStatus(QStringLiteral("已回填历史译文（原文 %1 字 · 译文 %2 字）")
                      .arg(m_transHistoryData.at(idx).first.size())
                      .arg(m_transHistoryData.at(idx).second.size()));
    });
    return page;
}

// ================================================================ 位置与显示

void DesktopSprite::placeDefault()
{
    QScreen* sc = QGuiApplication::primaryScreen();
    if (!sc) {
        move(40, 40);
        return;
    }
    const QRect avail = sc->availableGeometry();
    move(avail.x() + avail.width() - width() - 16,
         avail.y() + avail.height() - height() - 18);
}

void DesktopSprite::ensureOnScreen()
{
    QScreen* sc = QGuiApplication::screenAt(geometry().center());
    if (!sc)
        sc = QGuiApplication::primaryScreen();
    if (!sc)
        return;
    const QRect avail = sc->availableGeometry();
    const QPoint cur = frameGeometry().topLeft();
    // 已贴边半隐藏时不钳制吸附轴（否则会被拉回屏幕内），只钳制沿边方向
    const bool dockH = m_dockEdge == DockEdge::Left || m_dockEdge == DockEdge::Right;
    const bool dockV = m_dockEdge == DockEdge::Top || m_dockEdge == DockEdge::Bottom;
    const int x = (dockH && m_dockHidden)
                      ? cur.x()
                      : qBound(avail.left(), cur.x(),
                               qMax(avail.left(), avail.right() - width() + 1));
    const int y = (dockV && m_dockHidden)
                      ? cur.y()
                      : qBound(avail.top(), cur.y(),
                               qMax(avail.top(), avail.bottom() - height() + 1));
    if (QPoint(x, y) != cur)
        move(x, y);
}

int DesktopSprite::historyLimit() const
{
    return m_settings ? qBound(5, m_settings->historyLimit, 500) : 50;
}

QPoint DesktopSprite::dockedPosition(bool hidden) const
{
    QScreen* sc = QGuiApplication::screenAt(geometry().center());
    if (!sc)
        sc = QGuiApplication::primaryScreen();
    const QRect avail = sc ? sc->availableGeometry() : QRect(0, 0, 1920, 1080);
    QPoint pos = frameGeometry().topLeft();
    // 沿边方向钳制在可用区域内；吸附轴按探出（贴齐）/半隐藏（露出约 45%）定位
    pos.setX(qBound(avail.left(), pos.x(),
                    qMax(avail.left(), avail.right() - width() + 1)));
    pos.setY(qBound(avail.top(), pos.y(),
                    qMax(avail.top(), avail.bottom() - height() + 1)));
    switch (m_dockEdge) {
    case DockEdge::Left:
        pos.setX(hidden ? avail.left() - qRound(width() * 0.55) : avail.left());
        break;
    case DockEdge::Right:
        pos.setX(hidden ? avail.right() - qRound(width() * 0.45) + 1
                        : avail.right() - width() + 1);
        break;
    case DockEdge::Top:
        pos.setY(hidden ? avail.top() - qRound(height() * 0.55) : avail.top());
        break;
    case DockEdge::Bottom:
        pos.setY(hidden ? avail.bottom() - qRound(height() * 0.45) + 1
                        : avail.bottom() - height() + 1);
        break;
    case DockEdge::None:
        break;
    }
    return pos;
}

void DesktopSprite::slideTo(const QPoint& target)
{
    m_slideTarget = target;
    if (frameGeometry().topLeft() == target) {
        if (m_slideTimer)
            m_slideTimer->stop();
        return;
    }
    if (m_slideTimer && !m_slideTimer->isActive())
        m_slideTimer->start();
}

// 拖拽松手时调用：与可用区域任一边缘间距 <= 28px 则吸附该边（取最近边），
// 小窗未打开时随即半隐藏；未吸附则按普通钳制回屏幕内。
void DesktopSprite::tryDockToEdge()
{
    QScreen* sc = QGuiApplication::screenAt(geometry().center());
    if (!sc)
        sc = QGuiApplication::primaryScreen();
    if (!sc) {
        ensureOnScreen();
        return;
    }
    const QRect avail = sc->availableGeometry();
    const QRect geo = frameGeometry();
    const int gaps[4] = {geo.left() - avail.left(), avail.right() - geo.right(),
                         geo.top() - avail.top(), avail.bottom() - geo.bottom()};
    const DockEdge edges[4] = {DockEdge::Left, DockEdge::Right,
                               DockEdge::Top, DockEdge::Bottom};
    int best = 0;
    for (int i = 1; i < 4; ++i)
        if (gaps[i] < gaps[best])
            best = i;
    if (gaps[best] > 28) {
        m_dockEdge = DockEdge::None;
        m_dockHidden = false;
        ensureOnScreen();
        return;
    }
    m_dockEdge = edges[best];
    if (m_panelOpen) {
        m_dockHidden = false;
        slideTo(dockedPosition(false));
    } else if (m_hover) {
        // 松手时指针还在精灵上：先贴齐探出，离开后由 m_dockHideTimer 缩回
        m_dockHidden = false;
        slideTo(dockedPosition(false));
        m_dockHideTimer->start();
    } else {
        m_dockHidden = true;
        slideTo(dockedPosition(true));
    }
}

void DesktopSprite::openActionWheel()
{
    if (!m_wheel) {
        auto* wheel = new ActionWheel;
        wheel->onAction = [this](const QString& action) {
            if (action == QLatin1String("hide"))
                emit hideRequested();
            else if (action == QLatin1String("quit"))
                emit quitRequested();
            else if (action == QLatin1String("panel"))
                setPanelOpen(!isPanelOpen()); // 轮盘中心头像：直接开/收小窗
            else
                emit actionRequested(action);
        };
        m_wheel = wheel;
    }
    // 半隐藏时先探出，轮盘以探出后的中心为圆心
    if (m_dockHidden) {
        m_dockHidden = false;
        slideTo(dockedPosition(false));
    }
    if (m_dockHideTimer)
        m_dockHideTimer->stop();
    QScreen* sc = QGuiApplication::screenAt(geometry().center());
    if (!sc)
        sc = QGuiApplication::primaryScreen();
    const QRect avail = sc ? sc->availableGeometry() : QRect(0, 0, 1920, 1080);
    static_cast<ActionWheel*>(m_wheel)->popupAt(geometry().center(), avail);
}

void DesktopSprite::positionPanel()
{
    if (!m_panel)
        return;
    QScreen* sc = QGuiApplication::screenAt(geometry().center());
    if (!sc)
        sc = QGuiApplication::primaryScreen();
    const QRect avail = sc ? sc->availableGeometry() : QRect(0, 0, 1920, 1080);
    // 小屏/高 DPI 钳制：小窗不超出可用区域（底部按钮不落到任务栏外）
    const int pw = qMax(240, qMin(kPanelWidth, avail.width() - 12));
    const int ph = qMax(300, qMin(kPanelHeight, avail.height() - 12));
    if (m_panel->size() != QSize(pw, ph))
        m_panel->setFixedSize(pw, ph);
    QPoint pos = frameGeometry().topLeft() + m_panelOffset;
    pos.setX(qBound(avail.left() + 6, pos.x(),
                    qMax(avail.left() + 6, avail.right() - pw - 5)));
    pos.setY(qBound(avail.top() + 6, pos.y(),
                    qMax(avail.top() + 6, avail.bottom() - ph - 5)));
    m_panel->move(pos);
}

void DesktopSprite::showSprite()
{
    ensureOnScreen();
    show();
    raise();
    update();
}

void DesktopSprite::openPanel()
{
    if (!m_panel)
        return;
    if (m_dockHideTimer)
        m_dockHideTimer->stop();
    if (m_dockHidden) { // 半隐藏时打开小窗先探出贴齐
        m_dockHidden = false;
        slideTo(dockedPosition(false));
    }
    positionPanel(); // 先按当前屏幕钳制尺寸
    if (!m_panelOpen) {
        // 贴在精灵靠屏幕内侧的一边，底部与精灵大致对齐
        QScreen* sc = QGuiApplication::screenAt(geometry().center());
        if (!sc)
            sc = QGuiApplication::primaryScreen();
        const int centerX = sc ? sc->availableGeometry().center().x() : 960;
        const int dx = geometry().center().x() < centerX
                           ? width() + 6
                           : -m_panel->width() - 6;
        m_panelOffset = QPoint(dx, height() - m_panel->height() + 4);
    }
    m_panelOpen = true;
    positionPanel();
    m_panel->show();
    m_panel->raise();
    m_panel->activateWindow();
    update();
}

void DesktopSprite::collapsePanel()
{
    if (m_panel)
        m_panel->hide();
    m_panelOpen = false;
    // 已贴边且指针不在精灵上：收起小窗后延迟缩回半隐藏
    if (m_dockEdge != DockEdge::None && !m_hover && m_dockHideTimer)
        m_dockHideTimer->start();
    update();
}

bool DesktopSprite::isPanelOpen() const
{
    return m_panelOpen && m_panel && m_panel->isVisible();
}

void DesktopSprite::setPanelOpen(bool open)
{
    if (open)
        openPanel();
    else
        collapsePanel();
}

void DesktopSprite::showMode(Mode mode)
{
    if (!m_stack)
        return;
    const bool ocr = (mode == Mode::Ocr);
    m_stack->setCurrentIndex(ocr ? 0 : 1);
    m_ocrTabBtn->setChecked(ocr);
    m_transTabBtn->setChecked(!ocr);
    if (!ocr && m_src && m_src->toPlainText().trimmed().isEmpty())
        m_src->setFocus(Qt::OtherFocusReason);
}

void DesktopSprite::showEvent(QShowEvent* e)
{
    QWidget::showEvent(e);
    if (m_animTimer && !m_animTimer->isActive())
        m_animTimer->start();
}

void DesktopSprite::hideEvent(QHideEvent* e)
{
    if (m_animTimer)
        m_animTimer->stop(); // 隐藏时停表，不再 20fps 常驻
    if (m_slideTimer)
        m_slideTimer->stop();
    if (m_dockHideTimer)
        m_dockHideTimer->stop();
    if (m_longPressTimer)
        m_longPressTimer->stop();
    if (m_wheel && m_wheel->isVisible())
        m_wheel->hide();
    if (m_panel && m_panel->isVisible())
        collapsePanel();
    QWidget::hideEvent(e);
}

void DesktopSprite::showFeedback(bool ok, const QString& text)
{
    m_feedbackKind = ok ? 1 : 2;
    m_feedbackText = text;
    if (m_feedbackTimer)
        m_feedbackTimer->start();
    update();
}

void DesktopSprite::updateHeaderStatus()
{
    if (!m_headerStatus)
        return;
    const QString engine = m_settings ? Translator::displayName(m_settings->translator)
                                      : QStringLiteral("未配置");
    const QString target = m_target ? Translator::langDisplayName(m_target->currentData().toString())
                                    : QStringLiteral("—");
    m_headerStatus->setText(QStringLiteral("%1 · %2 · → %3")
                                .arg(engine, shortModelName(), target));
}

void DesktopSprite::refreshHistoryLists()
{
    if (m_ocrHistory) {
        m_ocrHistory->clear();
        if (m_ocrHistoryData.isEmpty()) {
            auto* item = new QListWidgetItem(
                QStringLiteral("暂无历史：识别剪贴板或截图 OCR 后会出现在这里"), m_ocrHistory);
            item->setData(Qt::UserRole, -1);
            item->setFlags(Qt::NoItemFlags);
        } else {
            for (int i = 0; i < m_ocrHistoryData.size(); ++i) {
                auto* item = new QListWidgetItem(oneLine(m_ocrHistoryData.at(i)), m_ocrHistory);
                item->setData(Qt::UserRole, i);
                item->setToolTip(m_ocrHistoryData.at(i));
            }
        }
    }
    if (m_transHistory) {
        m_transHistory->clear();
        if (m_transHistoryData.isEmpty()) {
            auto* item = new QListWidgetItem(
                QStringLiteral("暂无历史：输入原文翻译，或点「截图翻译」开始"), m_transHistory);
            item->setData(Qt::UserRole, -1);
            item->setFlags(Qt::NoItemFlags);
        } else {
            for (int i = 0; i < m_transHistoryData.size(); ++i) {
                const auto& pair = m_transHistoryData.at(i);
                auto* item = new QListWidgetItem(
                    QStringLiteral("%1 → %2").arg(oneLine(pair.first), oneLine(pair.second)),
                    m_transHistory);
                item->setData(Qt::UserRole, i);
                item->setToolTip(QStringLiteral("%1\n——\n%2").arg(pair.first, pair.second));
            }
        }
    }
}

void DesktopSprite::setVocabStore(VocabStore* store)
{
    m_vocabStore = store;
    // 小窗三处文本区都可划词查词（OCR 结果 / 原文 / 译文）
    installDictionaryLookup(m_ocrText, m_settings, m_vocabStore);
    installDictionaryLookup(m_src, m_settings, m_vocabStore);
    installDictionaryLookup(m_dst, m_settings, m_vocabStore);
}

// ================================================================ 设置同步

void DesktopSprite::recreateTranslator()
{
    if (m_translator) {
        m_translator->disconnect(this);
        m_translator->deleteLater();
        m_translator = nullptr;
    }
    if (!m_settings)
        return;
    m_translator = new Translator(m_settings->translator, m_settings->aiProtocol,
                                  m_settings->aiBaseUrl, m_settings->aiApiKey,
                                  m_settings->aiModel, m_settings->localModelPath,
                                  m_settings->localThreads, this);
    m_translator->setProxy(m_settings->proxyMode, m_settings->proxyHost, m_settings->proxyPort);

    connect(m_translator, &Translator::translated, this,
            [this](const QString& src, const QString& text) {
                if (!m_transBusy)
                    return; // 已取消的旧请求回调
                if (m_src->toPlainText().trimmed() != m_requestText) {
                    // 输入已变化：丢弃旧结果，按新输入防抖重译
                    m_transBusy = false;
                    m_pendingRetranslate = false;
                    updateBusyUi();
                    if (!m_src->toPlainText().trimmed().isEmpty())
                        m_debounce->start();
                    return;
                }
                m_transBusy = false;
                const QString fixed = Glossary::fixTranslated(
                    text, m_settings && m_settings->glossaryEnabled);
                m_dst->setPlainText(fixed);
                m_transHistoryData.removeIf(
                    [this](const QPair<QString, QString>& p) { return p.first == m_requestText; });
                m_transHistoryData.prepend({m_requestText, fixed});
                while (m_transHistoryData.size() > historyLimit())
                    m_transHistoryData.removeLast();
                refreshHistoryLists();
                updateTranslateCounts();
                updateBusyUi();
                showFeedback(true, QStringLiteral("完成"));
                // 状态行用请求时的目标语言/引擎，不受翻译中切换的影响
                QString dst = m_requestTarget;
                if (Translator::normalizeLang(src) == Translator::normalizeLang(dst))
                    dst = m_requestFallback;
                setStatus(QStringLiteral("已翻译：%1 → %2 · 引擎：%3 · 译文 %4 字")
                              .arg(Translator::langDisplayName(src),
                                   Translator::langDisplayName(dst),
                                   Translator::displayName(m_requestEngine))
                              .arg(fixed.size()));
                if (m_pendingRetranslate) {
                    m_pendingRetranslate = false;
                    if (!m_src->toPlainText().trimmed().isEmpty())
                        startTranslate(); // 按切换后的目标语言重译
                }
            });
    connect(m_translator, &Translator::failed, this, [this](const QString& err) {
        if (!m_transBusy)
            return;
        m_transBusy = false;
        updateBusyUi();
        if (m_pendingRetranslate) {
            m_pendingRetranslate = false;
            if (!m_src->toPlainText().trimmed().isEmpty()) {
                startTranslate();
                return;
            }
        }
        showFeedback(false, QStringLiteral("出错"));
        setStatus(QStringLiteral("翻译失败：%1").arg(err), true);
    });
}

void DesktopSprite::refreshSettings()
{
    if (!m_panel)
        return;
    const bool wasBusy = m_transBusy;
    cancelTranslate(); // 重建 translator 前先取消，避免状态卡在「翻译中」
    recreateTranslator();
    if (m_settings) {
        const QSignalBlocker blocker(m_target);
        if (const int idx = m_target->findData(m_settings->targetLang); idx >= 0)
            m_target->setCurrentIndex(idx);
    }
    if (OcrEngine::accuracyTip().isEmpty()) {
        m_modelBadge->setText(shortModelName());
    } else {
        m_modelBadge->setText(QStringLiteral("模型缺失"));
        m_modelBadge->setToolTip(OcrEngine::accuracyTip());
    }
    m_translateBtn->setToolTip(
        QStringLiteral("立即翻译原文（Ctrl+Enter）· 当前引擎：%1")
            .arg(m_settings ? Translator::displayName(m_settings->translator)
                            : QStringLiteral("未配置")));
    updateHeaderStatus();
    updateBusyUi();
    if (wasBusy && m_src && !m_src->toPlainText().trimmed().isEmpty())
        startTranslate(); // 设置变更后按新配置自动重译，不留陈旧状态
    else if (wasBusy)
        setStatus(QStringLiteral("设置已更新，之前的翻译已取消"));
}

// ================================================================ OCR

void DesktopSprite::recognizeClipboard()
{
    openPanel();
    showMode(Mode::Ocr);
    if (m_ocrBusy) {
        setStatus(QStringLiteral("正在识别中，请稍候…"));
        return;
    }
    const QImage img = imageFromClipboard();
    if (img.isNull()) {
        setStatus(QStringLiteral("剪贴板中没有图片：先截图或复制一张图片，再点「识别剪贴板」"), true);
        showFeedback(false, QStringLiteral("无图片"));
        return;
    }
    recognizeImage(img, false);
}

void DesktopSprite::recognizeImage(const QImage& image, bool thenTranslate)
{
    if (image.isNull())
        return;
    // 新截图先取消在途/排队翻译，旧译文绝不填进新原文（错配修复）
    cancelTranslate();
    ++m_ocrSeq;
    m_ocrBusy = true;
    m_ocrLang.clear();
    m_feedbackKind = 0;

    openPanel();
    showMode(thenTranslate ? Mode::Translate : Mode::Ocr);
    m_settingText = true;
    m_src->clear();
    m_settingText = false;
    m_dst->clear();
    updateTranslateCounts();
    if (!thenTranslate)
        m_ocrText->clear();
    m_modelBadge->setText(QStringLiteral("%1 · 识别中…").arg(shortModelName()));
    updateBusyUi();
    setStatus(QStringLiteral("正在识别文字（%1）…").arg(OcrEngine::modelDisplayName()));

    const int seq = m_ocrSeq;
    const qint64 startMs = QDateTime::currentMSecsSinceEpoch();
    auto* watcher = new QFutureWatcher<OcrResult>(this);
    connect(watcher, &QFutureWatcher<OcrResult>::finished, this,
            [this, watcher, seq, thenTranslate, startMs] {
                watcher->deleteLater();
                if (seq != m_ocrSeq)
                    return; // 已清空或已有更新的一次识别请求
                m_ocrBusy = false;
                updateBusyUi();
                const double secs = (QDateTime::currentMSecsSinceEpoch() - startMs) / 1000.0;
                m_modelBadge->setText(QStringLiteral("%1 · %2 秒")
                                          .arg(shortModelName())
                                          .arg(secs, 0, 'f', 1));
                const OcrResult r = watcher->result();
                if (!r.ok) {
                    showFeedback(false, QStringLiteral("出错"));
                    setStatus(QStringLiteral("OCR 失败：%1").arg(r.error), true);
                    return;
                }
                const QString text = r.joined();
                m_ocrLang = r.lang;
                m_status->setToolTip(OcrEngine::accuracyTip());
                if (r.lines.isEmpty()) {
                    showFeedback(false, QStringLiteral("无文字"));
                    setStatus(QStringLiteral("没有识别到文字（识别语言：%1）").arg(r.lang));
                    return;
                }
                m_ocrHistoryData.removeAll(text);
                m_ocrHistoryData.prepend(text);
                while (m_ocrHistoryData.size() > historyLimit())
                    m_ocrHistoryData.removeLast();
                refreshHistoryLists();
                if (thenTranslate) {
                    m_settingText = true;
                    m_src->setPlainText(text);
                    m_settingText = false;
                    updateTranslateCounts();
                    startTranslate();
                } else {
                    m_ocrText->setPlainText(text);
                    showFeedback(true, QStringLiteral("完成"));
                    setStatus(QStringLiteral("识别完成 · 语言：%1 · %2 行 · %3 字 · 模型：%4 · 耗时 %5 秒")
                                  .arg(r.lang)
                                  .arg(r.lines.size())
                                  .arg(text.size())
                                  .arg(OcrEngine::modelDisplayName())
                                  .arg(secs, 0, 'f', 1));
                }
            });
    watcher->setFuture(QtConcurrent::run(&OcrEngine::recognize, image));
}

void DesktopSprite::clearOcr()
{
    ++m_ocrSeq; // 使在途识别结果失效，清空后不被覆盖
    m_ocrBusy = false;
    m_modelBadge->setText(shortModelName());
    updateBusyUi();
    m_ocrText->clear();
    setStatus(QStringLiteral("已清空识别结果"));
}

void DesktopSprite::copyOcrText()
{
    const QString text = m_ocrText->toPlainText();
    if (text.trimmed().isEmpty()) {
        setStatus(QStringLiteral("没有可复制的文字"), true);
        return;
    }
    QGuiApplication::clipboard()->setText(text);
    setStatus(QStringLiteral("已复制 %1 字到剪贴板").arg(text.size()));
}

void DesktopSprite::exportOcrText()
{
    const QString text = m_ocrText->toPlainText();
    if (text.trimmed().isEmpty()) {
        setStatus(QStringLiteral("没有可导出的文字"), true);
        return;
    }
    const QString name = QStringLiteral("OCR_%1.txt")
                             .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));
    QString err;
    const QString path = UiStyle::exportText(m_panel, text, name, &err);
    if (!path.isEmpty())
        setStatus(QStringLiteral("已导出到：%1").arg(QDir::toNativeSeparators(path)));
    else if (!err.isEmpty())
        setStatus(QStringLiteral("导出失败：%1").arg(err), true);
}

// ================================================================ 翻译

void DesktopSprite::cancelTranslate()
{
    if (m_debounce)
        m_debounce->stop();
    m_pendingRetranslate = false;
    ++m_transSeq;
    if (m_translator)
        m_translator->cancel();
    m_transBusy = false;
    updateBusyUi();
}

void DesktopSprite::startTranslate()
{
    if (!m_panel)
        return;
    if (!m_settings || !m_translator) {
        setStatus(QStringLiteral("翻译引擎未配置，请先打开设置"), true);
        return;
    }
    const QString text = m_src->toPlainText().trimmed();
    if (text.isEmpty()) {
        cancelTranslate();
        m_dst->clear(); // 清空原文时旧译文一并清掉，不留错配
        updateTranslateCounts();
        setStatus(QStringLiteral("请输入或粘贴要翻译的文字，也可以点「截图翻译」"), true);
        return;
    }
    if (text.size() > kMaxTranslateChars) {
        cancelTranslate();
        m_dst->clear(); // 超长时清旧译文，避免与新原文错配仍可复制
        updateTranslateCounts();
        setStatus(QStringLiteral("文字过长（%1 字），单次翻译请控制在 %2 字以内")
                      .arg(text.size())
                      .arg(kMaxTranslateChars),
                  true);
        showFeedback(false, QStringLiteral("过长"));
        return;
    }
    if (m_transBusy)
        cancelTranslate(); // 最新请求优先：先取消在途，再发新请求
    if (m_debounce)
        m_debounce->stop();

    QString target = m_target->currentData().toString();
    if (!m_ocrLang.isEmpty()
        && Translator::normalizeLang(m_ocrLang) == Translator::normalizeLang(target)) {
        target = m_settings->fallbackLang;
    }
    m_requestText = text;
    m_requestTarget = target;
    m_requestEngine = m_settings->translator;
    m_requestFallback = m_settings->fallbackLang;
    ++m_transSeq;
    m_dst->clear();
    m_transBusy = true;
    updateTranslateCounts();
    updateBusyUi();
    setStatus(QStringLiteral("翻译中（引擎：%1）…")
                  .arg(Translator::displayName(m_requestEngine)));
    m_translator->translate(
        text, m_ocrLang, target, m_settings->fallbackLang,
        Glossary::hintForText(text, m_settings->glossaryEnabled));
}

void DesktopSprite::pasteClipboard()
{
    const QString text = QGuiApplication::clipboard()->text();
    if (text.trimmed().isEmpty()) {
        setStatus(QStringLiteral("剪贴板中没有文字"), true);
        return;
    }
    cancelTranslate(); // 粘贴是新请求，先取消在途/排队翻译
    showMode(Mode::Translate);
    m_settingText = true;
    m_src->setPlainText(text);
    m_settingText = false;
    m_ocrLang.clear(); // 手动粘贴的文字按自动检测处理
    m_src->moveCursor(QTextCursor::End);
    startTranslate();
}

void DesktopSprite::clearTranslate()
{
    if (!m_src || !m_dst)
        return;
    cancelTranslate(); // 取消在途 + 防抖排队，结果不会自己回来
    m_settingText = true;
    m_src->clear();
    m_settingText = false;
    m_dst->clear();
    m_ocrLang.clear();
    updateTranslateCounts();
    setStatus(QStringLiteral("已清空原文与译文"));
}

void DesktopSprite::copyOriginal()
{
    const QString text = m_src->toPlainText();
    if (text.trimmed().isEmpty()) {
        setStatus(QStringLiteral("原文为空"), true);
        return;
    }
    QGuiApplication::clipboard()->setText(text);
    setStatus(QStringLiteral("原文已复制到剪贴板（%1 字）").arg(text.size()));
}

void DesktopSprite::copyTranslated()
{
    const QString text = m_dst->toPlainText();
    if (text.trimmed().isEmpty()) {
        setStatus(QStringLiteral("还没有译文可复制"), true);
        return;
    }
    QGuiApplication::clipboard()->setText(text);
    setStatus(QStringLiteral("译文已复制到剪贴板（%1 字）").arg(text.size()));
}

// ================================================================ 状态刷新

void DesktopSprite::updateOcrStats()
{
    if (!m_ocrText)
        return;
    const QString t = m_ocrText->toPlainText();
    const bool has = !t.trimmed().isEmpty();
    m_ocrCount->setText(lineCharStats(t));
    m_ocrCopyBtn->setEnabled(has);
    m_ocrExportBtn->setEnabled(has);
}

void DesktopSprite::updateTranslateCounts()
{
    if (!m_src || !m_dst)
        return;
    const QString src = m_src->toPlainText();
    const QString dst = m_dst->toPlainText();
    m_srcCount->setText(lineCharStats(src));
    m_dstCount->setText(charStats(dst));
    m_copySrcBtn->setEnabled(!src.trimmed().isEmpty());
    m_copyDstBtn->setEnabled(!dst.trimmed().isEmpty() && !m_transBusy);
}

void DesktopSprite::updateBusyUi()
{
    if (!m_panel)
        return;
    if (m_translateBtn) {
        m_translateBtn->setEnabled(!m_transBusy);
        m_translateBtn->setText(m_transBusy ? QStringLiteral("翻译中…") : QStringLiteral("翻译"));
    }
    // OCR 并发入口禁用：识别中不能再从小窗重复触发
    if (m_ocrPasteBtn)
        m_ocrPasteBtn->setEnabled(!m_ocrBusy);
    if (m_ocrShotBtn)
        m_ocrShotBtn->setEnabled(!m_ocrBusy);
    if (m_transShotBtn)
        m_transShotBtn->setEnabled(!m_ocrBusy);
    if (m_ocrTabBtn)
        m_ocrTabBtn->setText(m_ocrBusy ? QStringLiteral("OCR 识别中…") : QStringLiteral("OCR 文字提取"));
    update();
}

void DesktopSprite::setStatus(const QString& text, bool error)
{
    UiStyle::setStatus(m_status, text, error);
}

// ================================================================ 外观与交互

void DesktopSprite::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);

    const qreal phase = m_frames * 0.09;
    // 待机漂浮 + 呼吸缩放；识别中停漂浮保持专注
    const qreal bob = m_ocrBusy ? 0.0 : std::sin(phase) * 2.2;
    const qreal breathe = m_ocrBusy ? 1.0 : 1.0 + std::sin(phase * 0.7) * 0.012;

    // 闲置小动作（仅待机、未拖拽时；复用 20fps 动画帧，纯绘制变换不卡顿）：
    // 眨眼 = 每约 3.7s 一次纵向缩放下压；探头 = 每约 9.5s 一次横移 + 轻倾 + 微放大。
    qreal blinkSquash = 1.0;
    qreal peekOffsetX = 0.0;
    qreal peekTilt = 0.0;
    qreal peekScale = 1.0;
    if (!m_ocrBusy && !m_dragging) {
        const int blinkPhase = m_frames % 74;
        const qreal blink = blinkPhase == 0 ? 0.5 : blinkPhase == 1 ? 1.0
                            : blinkPhase == 2 ? 0.5 : 0.0;
        blinkSquash = 1.0 - 0.04 * blink;
        if (!m_panelOpen) {
            const int peekPhase = m_frames % 190;
            if (peekPhase < 26) {
                const qreal env = std::sin(3.141592653589793 * peekPhase / 26.0);
                const qreal dir = ((m_frames / 190) % 2 == 0) ? 1.0 : -1.0;
                peekOffsetX = env * 5.0 * dir;
                peekTilt = env * 2.4 * dir;
                peekScale = 1.0 + 0.025 * env;
            }
        }
    }

    // 底部柔和投影（随漂浮反向缩放）
    {
        const qreal shScale = 1.0 - bob * 0.03;
        QRadialGradient sh(QPointF(width() / 2.0, height() - 7), 30 * shScale);
        sh.setColorAt(0.0, QColor(30, 90, 120, 70));
        sh.setColorAt(1.0, QColor(30, 90, 120, 0));
        p.setPen(Qt::NoPen);
        p.setBrush(sh);
        p.drawEllipse(QPointF(width() / 2.0, height() - 8), 30 * shScale, 6.5);
    }

    // 状态光环：出错红 / 完成绿 / 识别中青色脉冲 / 悬停或展开浅蓝
    QColor halo;
    if (m_feedbackKind == 2)
        halo = QColor(0xE0, 0x65, 0x5F, 200);
    else if (m_feedbackKind == 1)
        halo = QColor(0x35, 0xB5, 0x8F, 200);
    else if (m_ocrBusy)
        halo = QColor(0x3E, 0xC6, 0xD8, 130 + int(70 * (0.5 + 0.5 * std::sin(m_frames * 0.3))));
    else if (m_hover || m_panelOpen)
        halo = QColor(0x4F, 0xA8, 0xC9, m_panelOpen ? 150 : 100);
    if (halo.isValid()) {
        p.setPen(QPen(halo, 2.2));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(3.5, 3.5, width() - 7, height() - 14), 26, 26);
    }

    // 精灵本体（定版图）
    const QRectF area(7, 4 + bob, width() - 14, height() - 20);
    QRectF spriteRect = area;
    if (!m_sprite.isNull()) {
        QSizeF scaled = QSizeF(m_sprite.size())
                            .scaled(area.size() * breathe, Qt::KeepAspectRatio);
        scaled.setWidth(scaled.width() * peekScale);
        scaled.setHeight(scaled.height() * peekScale * blinkSquash);
        spriteRect = QRectF(QPointF(area.center().x() + peekOffsetX - scaled.width() / 2.0,
                                    area.bottom() - scaled.height()),
                            scaled);
        if (qFuzzyIsNull(peekTilt)) {
            p.drawPixmap(spriteRect, m_sprite, m_sprite.rect());
        } else {
            // 探头轻倾：绕精灵底部中心旋转
            p.save();
            p.translate(spriteRect.center().x(), spriteRect.bottom());
            p.rotate(peekTilt);
            p.drawPixmap(QRectF(-scaled.width() / 2.0, -scaled.height(),
                                scaled.width(), scaled.height()),
                         m_sprite, m_sprite.rect());
            p.restore();
        }
    } else {
        // 资源缺失时的占位（不应发生）：浅蓝圆角块 + 问号
        p.setPen(QPen(QColor(0x9C, 0xC8, 0xDC), 1.6));
        p.setBrush(QColor(0xE3, 0xF1, 0xF8));
        p.drawRoundedRect(area, 24, 24);
        p.setPen(QColor(0x1E, 0x6E, 0x8C));
        QFont f = font();
        f.setPointSize(28);
        f.setBold(true);
        p.setFont(f);
        p.drawText(area, Qt::AlignCenter, QStringLiteral("?"));
    }

    // 识别中扫描光效：半透明光带自上而下扫过精灵
    if (m_ocrBusy && !m_sprite.isNull()) {
        const qreal t = (m_frames % 44) / 44.0;
        const qreal y = spriteRect.top() + t * spriteRect.height();
        QLinearGradient band(spriteRect.left(), 0, spriteRect.right(), 0);
        band.setColorAt(0.0, QColor(0x3E, 0xC6, 0xD8, 0));
        band.setColorAt(0.5, QColor(0x3E, 0xC6, 0xD8, 95));
        band.setColorAt(1.0, QColor(0x3E, 0xC6, 0xD8, 0));
        p.save();
        QPainterPath clip;
        clip.addRoundedRect(spriteRect, 18, 18);
        p.setClipPath(clip);
        p.setPen(Qt::NoPen);
        p.setBrush(band);
        p.drawRect(QRectF(spriteRect.left(), y - 9, spriteRect.width(), 18));
        p.setPen(QPen(QColor(0x3E, 0xC6, 0xD8, 190), 1.8));
        p.drawLine(QPointF(spriteRect.left() + 4, y), QPointF(spriteRect.right() - 4, y));
        p.restore();
    }

    // 贴边半隐藏提示：露出部分朝屏幕内侧画蓝青小箭头，示意悬停可探出
    if (m_dockHidden && m_dockEdge != DockEdge::None) {
        p.setPen(QPen(QColor(0x2E, 0x9F, 0xC9, 220), 2.6, Qt::SolidLine,
                      Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        const qreal cx = width() / 2.0;
        const qreal cy = height() / 2.0;
        switch (m_dockEdge) {
        case DockEdge::Left: // 露出右半，箭头朝右
            p.drawLine(QPointF(width() - 16, cy - 8), QPointF(width() - 8, cy));
            p.drawLine(QPointF(width() - 8, cy), QPointF(width() - 16, cy + 8));
            break;
        case DockEdge::Right:
            p.drawLine(QPointF(16, cy - 8), QPointF(8, cy));
            p.drawLine(QPointF(8, cy), QPointF(16, cy + 8));
            break;
        case DockEdge::Top:
            p.drawLine(QPointF(cx - 8, height() - 24), QPointF(cx, height() - 16));
            p.drawLine(QPointF(cx, height() - 16), QPointF(cx + 8, height() - 24));
            break;
        case DockEdge::Bottom:
            p.drawLine(QPointF(cx - 8, 16), QPointF(cx, 8));
            p.drawLine(QPointF(cx, 8), QPointF(cx + 8, 16));
            break;
        case DockEdge::None:
            break;
        }
    }

    // 完成 / 出错短暂提示气泡
    if (m_feedbackKind != 0 && !m_feedbackText.isEmpty()) {
        QFont f = font();
        f.setPointSize(10);
        f.setBold(true);
        p.setFont(f);
        const int tw = p.fontMetrics().horizontalAdvance(m_feedbackText) + 22;
        const QRectF pill((width() - tw) / 2.0, height() - 25, tw, 20);
        p.setPen(Qt::NoPen);
        p.setBrush(m_feedbackKind == 1 ? QColor(0x2E, 0xA8, 0x7E, 238)
                                       : QColor(0xD9, 0x5A, 0x52, 238));
        p.drawRoundedRect(pill, 10, 10);
        p.setPen(Qt::white);
        p.drawText(pill, Qt::AlignCenter, m_feedbackText);
    }
}

void DesktopSprite::mousePressEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton) {
        m_pressed = true;
        m_dragging = false;
        m_suppressClick = false;
        m_pressGlobal = e->globalPosition().toPoint();
        m_dragOffset = m_pressGlobal - frameGeometry().topLeft();
        if (m_dockHidden) {
            // 半隐藏时首击只探出（触屏无悬停场景），不切换小窗
            m_dockHidden = false;
            m_suppressClick = true;
            slideTo(dockedPosition(false));
        }
        if (m_dockHideTimer)
            m_dockHideTimer->stop();
        if (m_longPressTimer)
            m_longPressTimer->start(); // 长按 550ms 打开轮盘
        e->accept();
        return;
    }
    QWidget::mousePressEvent(e);
}

void DesktopSprite::mouseMoveEvent(QMouseEvent* e)
{
    if (m_pressed && (e->buttons() & Qt::LeftButton)) {
        const QPoint g = e->globalPosition().toPoint();
        if (!m_dragging && (g - m_pressGlobal).manhattanLength() >= 5) {
            m_dragging = true;
            m_suppressClick = false;
            if (m_longPressTimer)
                m_longPressTimer->stop();
            // 开始拖拽即解除吸附与滑动，松手时重新判定贴边
            m_dockEdge = DockEdge::None;
            m_dockHidden = false;
            if (m_slideTimer)
                m_slideTimer->stop();
            if (m_dockHideTimer)
                m_dockHideTimer->stop();
        }
        if (m_dragging) {
            move(g - m_dragOffset);
            if (m_panel && m_panel->isVisible())
                positionPanel(); // 小窗跟随精灵
        }
        e->accept();
        return;
    }
    QWidget::mouseMoveEvent(e);
}

void DesktopSprite::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton && m_pressed) {
        const bool wasDrag = m_dragging;
        const bool suppress = m_suppressClick;
        m_pressed = false;
        m_dragging = false;
        m_suppressClick = false;
        if (m_longPressTimer)
            m_longPressTimer->stop();
        if (wasDrag) {
            tryDockToEdge(); // 靠近边缘吸附半隐藏，否则钳制回屏幕内
            if (m_panel && m_panel->isVisible())
                positionPanel();
        } else if (!suppress) {
            setPanelOpen(!m_panelOpen);
        }
        // suppress：长按已开轮盘或半隐藏首击探出，松手不切换小窗
        e->accept();
        return;
    }
    QWidget::mouseReleaseEvent(e);
}

void DesktopSprite::contextMenuEvent(QContextMenuEvent* e)
{
    // 右键打开快捷动作轮盘（原菜单的隐藏/退出保留在轮盘底部）
    openActionWheel();
    e->accept();
}

void DesktopSprite::enterEvent(QEnterEvent* e)
{
    m_hover = true;
    if (m_dockHideTimer)
        m_dockHideTimer->stop();
    if (m_dockHidden) { // 悬停探出
        m_dockHidden = false;
        slideTo(dockedPosition(false));
    }
    update();
    QWidget::enterEvent(e);
}

void DesktopSprite::leaveEvent(QEvent* e)
{
    m_hover = false;
    // 已贴边且小窗未开：离开后延迟缩回半隐藏
    if (m_dockEdge != DockEdge::None && !m_panelOpen && !m_dragging && m_dockHideTimer)
        m_dockHideTimer->start();
    update();
    QWidget::leaveEvent(e);
}

void DesktopSprite::keyPressEvent(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape && m_panelOpen) {
        collapsePanel();
        return;
    }
    QWidget::keyPressEvent(e);
}
