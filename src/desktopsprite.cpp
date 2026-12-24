#include "desktopsprite.h"

#include "appsettings.h"
#include "glossary.h"
#include "ocr.h"
#include "vocabui.h"
#include "translator.h"
#include "uistyle.h"

#include <QAbstractAnimation>
#include <QClipboard>
#include <QComboBox>
#include <QConicalGradient>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QEasingCurve>
#include <QEnterEvent>
#include <QFont>
#include <QFrame>
#include <QFutureWatcher>
#include <QGraphicsDropShadowEffect>
#include <QGraphicsOpacityEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLinearGradient>
#include <QListWidget>
#include <QMetaMethod>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QMoveEvent>
#include <QPointer>
#include <QRegularExpression>
#include <QPropertyAnimation>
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
#include <QVariantAnimation>
#include <QtConcurrent>

#include <cmath>
#include <functional>

namespace {

constexpr int kFaceWidth = 100;
constexpr int kFaceHeight = 128;
// B 浅色现代扁平令牌：底 #F6F7F9 / 白卡发丝线 #E5E8EE / 强调蓝 #2F7CF6 /
// 选中浅蓝 #E8F1FE；圆角输入 8、卡片 14、弹窗 20；间距 4/8/12/16/24。
// 全局 QSS 由 UiStyle 提供，这里自绘（轮盘/分段/精灵光环）用同一组色值。
const QColor kAccent(0x2F, 0x7C, 0xF6);
const QColor kAccentDark(0x1F, 0x66, 0xD6);
const QColor kHairline(0xE5, 0xE8, 0xEE);
const QColor kInkText(0x1F, 0x24, 0x30);
const QColor kMutedText(0x8A, 0x93, 0xA3);
constexpr int kPanelWidth = 440;
constexpr int kPanelHeight = 760;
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
    p.fillRect(out.rect(), QColor(0xEA, 0xF2, 0xFE)); // B 浅蓝头像底
    if (!sprite.isNull()) {
        // 头部（含龙角与耳饰）在原图左上区域
        const qreal sx = sprite.width() / 1247.0;
        const qreal sy = sprite.height() / 1598.0;
        const QRect head(qRound(30 * sx), qRound(10 * sy), qRound(880 * sx), qRound(880 * sy));
        p.drawPixmap(out.rect(), sprite, head.intersected(sprite.rect()));
    }
    p.setClipping(false);
    p.setPen(QPen(QColor(0xDC, 0xE6, 0xF2), 2.0));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(out.rect().adjusted(1, 1, -1, -1));
    out.setDevicePixelRatio(2.0);
    return out;
}

// ---------------------------------------------------------------- 线性图标
// 2026-12-24 图标定版：精灵小窗/轮盘不再自绘一套，统一走
// UiStyle::lineIcon（24 网格 / 2.0 线宽，与工具栏、设置同一字形语言）。
enum class IconKind { Scan, Camera, Clipboard, Copy, Download, Trash, Globe, Gear, ChevronDown, History,
                      Ratio, Print, LongCapture, Record, Qr, Dropper };

QIcon lineIcon(IconKind kind, const QColor& color = QColor())
{
    const QColor ink = color.isValid() ? color : UiStyle::accentColor();
    const char* name = "scan";
    switch (kind) {
    case IconKind::Scan:        name = "scan"; break;
    case IconKind::Camera:      name = "camera"; break;
    case IconKind::Clipboard:   name = "clipboard"; break;
    case IconKind::Copy:        name = "copy"; break;
    case IconKind::Download:    name = "download"; break;
    case IconKind::Trash:       name = "trash"; break;
    case IconKind::Globe:       name = "translate"; break;
    case IconKind::Gear:        name = "settings"; break;
    case IconKind::ChevronDown: name = "chevron-down"; break;
    case IconKind::History:     name = "history"; break;
    case IconKind::Ratio:       name = "ratio"; break;
    case IconKind::Print:       name = "print"; break;
    case IconKind::LongCapture: name = "longcapture"; break;
    case IconKind::Record:      name = "record"; break;
    case IconKind::Qr:          name = "qr"; break;
    case IconKind::Dropper:     name = "dropper"; break;
    }
    return UiStyle::lineIcon(QString::fromLatin1(name), ink, 20);
}

void withIcon(QPushButton* btn, IconKind kind, bool onPrimary = false)
{
    btn->setIcon(lineIcon(kind, onPrimary ? QColor(Qt::white)
                                           : QColor(0x3D, 0x44, 0x52)));
    btn->setIconSize(QSize(16, 16));
}

// ---------------------------------------------------------------- 快捷动作轮盘
// 右键 / 长按打开的快捷动作轮盘：截图 / OCR / 翻译 / 历史 / 设置五个悬浮按钮
// 环绕，底部保留「隐藏 / 退出」小字入口；除按钮外完全透明，中心留空。
// 空白处点击或 Esc 关闭。打开时按钮从中心带过冲地绽放，悬停弹性放大、
// 颜色平滑过渡。无 Q_OBJECT：选中经 onAction 回调
// （"hide" / "quit" 由精灵处理，其余见 DesktopSprite::actionRequested）。
class ActionWheel : public QWidget
{
public:
    explicit ActionWheel(QWidget* parent = nullptr)
        : QWidget(parent, Qt::Popup | Qt::FramelessWindowHint)
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_NoSystemBackground);
        setMouseTracking(true);
        setFixedSize(392, 392); // 给白底圆盘 + 大阴影留边
        m_avatar = makeAvatar(loadSpritePixmap(), 56);
        setCursor(Qt::PointingHandCursor);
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
        const qreal openE = easeOutBack(m_openT);

        // 整体随展开淡入；按钮位置带过冲（先冲出再回弹到位）
        p.setOpacity(m_openT);

        // B 白底大阴影：整轮一块白圆盘（发丝线）+ 多层柔和投影
        {
            const QPointF c = wheelCenter();
            const qreal discR = 168.0 * (0.92 + 0.08 * m_openT);
            for (int i = 4; i >= 1; --i) {
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(31, 41, 64, 10 + (4 - i) * 7));
                p.drawEllipse(c + QPointF(0, 6 + i * 5), discR + i * 4, discR + i * 4);
            }
            p.setPen(QPen(kHairline, 1.0));
            p.setBrush(Qt::white);
            p.drawEllipse(c, discR, discR);
            if (!m_avatar.isNull())
                p.drawPixmap(QRectF(c.x() - 28, c.y() - 28, 56, 56),
                             m_avatar, m_avatar.rect());
        }

        // 五个动作项：绽放 + 悬停弹性放大与颜色过渡
        for (int i = 0; i < kItems.size(); ++i) {
            const QPointF c = itemCenter(i, openE);
            const qreal hp = m_hoverT[i];
            const qreal grow = 0.55 + 0.45 * m_openT;
            const qreal r = (kItems.at(i).outer ? 23.0 : 27.0) * grow * (1.0 + 0.08 * hp);
            const QColor acc = kAccent; // B：浅灰底，悬停强调蓝底白字
            p.setPen(QPen(lerp(kHairline, acc, hp), 1.0));
            p.setBrush(lerp(QColor(0xEE, 0xF0, 0xF4), acc, hp));
            p.drawEllipse(c, r, r);
            const QColor fg = lerp(kInkText, QColor(Qt::white), hp);
            const QPixmap icon = lineIcon(kItems.at(i).icon, fg).pixmap(40, 40);
            const qreal ir = (kItems.at(i).outer ? 15.0 : 17.0) * grow;
            p.drawPixmap(QRectF(c.x() - ir / 2, c.y() - r * 0.62, ir, ir), icon, icon.rect());
            QFont f = font();
            f.setPointSize(kItems.at(i).outer ? 8 : 9);
            f.setBold(hp > 0.5);
            p.setFont(f);
            p.setPen(lerp(kInkText, QColor(Qt::white), hp));
            p.drawText(QRectF(c.x() - 32, c.y() + 3, 64, 16),
                       Qt::AlignCenter, kItems.at(i).label);
        }

        // 底部小字：隐藏 / 退出（绽放后段淡入）
        {
            const qreal appear = qBound(0.0, (m_openT - 0.55) / 0.45, 1.0);
            if (appear > 0.0) {
                p.setOpacity(appear * m_openT);
                const QRectF pill(width() / 2.0 - 84, height() - 54, 168, 21);
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(31, 41, 64, 28));
                p.drawRoundedRect(pill.translated(0, 2), 10.5, 10.5);
                p.setPen(QPen(kHairline, 1.0));
                p.setBrush(QColor(255, 255, 255, 242));
                p.drawRoundedRect(pill, 10.5, 10.5);
                QFont f = font();
                f.setPointSize(8);
                p.setFont(f);
                p.setPen(m_hover == -2 ? kAccentDark : kMutedText);
                p.drawText(hideRect(), Qt::AlignCenter, QStringLiteral("隐藏精灵"));
                p.setPen(m_hover == -3 ? QColor(0xD6, 0x45, 0x45) : kMutedText);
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
                m_anim->start(); // 悬停过渡需要帧驱动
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
        // 空白 / 中心：仅关闭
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
        bool outer; // 外环：工具栏拆出的不常用功能
    };
    // 双环：内环原有五项；外环比例/打印/长截图/GIF/二维码/取色
    // （自截图工具栏拆出，各自先进入框选再执行，见 AppController）。
    static inline const QList<Item> kItems = {
        {"capture", "截图", IconKind::Camera, false},
        {"ocr", "OCR", IconKind::Scan, false},
        {"translate", "翻译", IconKind::Globe, false},
        {"history", "历史", IconKind::History, false},
        {"settings", "设置", IconKind::Gear, false},
        {"ratio", "比例", IconKind::Ratio, true},
        {"print", "打印", IconKind::Print, true},
        {"longcapture", "长截图", IconKind::LongCapture, true},
        {"gif", "GIF", IconKind::Record, true},
        {"qr", "二维码", IconKind::Qr, true},
        {"dropper", "取色", IconKind::Dropper, true},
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
        // 内环 5 项半径 80；外环 6 项半径 134，错开半格避免与内环对齐
        const bool outer = kItems.at(i).outer;
        const int idx = outer ? i - 5 : i;
        const int count = outer ? 6 : 5;
        const qreal angle = -3.141592653589793 / 2.0
            + (outer ? 3.141592653589793 / 6.0 : 0.0)
            + idx * 2.0 * 3.141592653589793 / count;
        const qreal radius = outer ? 134.0 : 80.0;
        return wheelCenter() + QPointF(std::cos(angle), std::sin(angle)) * (radius * openE);
    }

    QRectF hideRect() const { return QRectF(width() / 2.0 - 82, height() - 53, 80, 18); }
    QRectF quitRect() const { return QRectF(width() / 2.0 + 2, height() - 53, 80, 18); }

    // 返回动作下标 0~10；-2 隐藏；-3 退出；-1 无（中心与空白一样仅关闭）
    int hitTest(const QPointF& pos) const
    {
        for (int i = 0; i < kItems.size(); ++i) {
            const QPointF d = pos - itemCenter(i, 1.0);
            const qreal hr = kItems.at(i).outer ? 26.0 : 30.0;
            if (d.x() * d.x() + d.y() * d.y() <= hr * hr)
                return i;
        }
        if (hideRect().contains(pos))
            return -2;
        if (quitRect().contains(pos))
            return -3;
        return -1;
    }

    void tick()
    {
        // 展开：约 180ms 线性推进（B 动效进入 180），绘制端 easeOutBack 过冲回弹
        m_openT = qMin(1.0, m_openT + 0.09);
        for (int i = 0; i < kItems.size(); ++i) {
            const qreal target = (m_hover == i) ? 1.0 : 0.0;
            const qreal d = target - m_hoverT[i];
            m_hoverT[i] = qAbs(d) > 0.004 ? m_hoverT[i] + d * 0.30 : target;
        }
        update();
    }

    QTimer* m_anim = nullptr;
    QPixmap m_avatar;
    qreal m_openT = 0.0;                    // 展开进度 0..1
    qreal m_hoverT[11] = {};    // 各项悬停过渡进度
    int m_hover = -1;
};

// 分段切换轨道：保留 QFrame#segTrack 的浅底槽，自绘选中白胶囊并在两项间滑动
class SegmentedTrack : public QFrame
{
public:
    explicit SegmentedTrack(QWidget* parent = nullptr)
        : QFrame(parent)
    {
        setObjectName(QStringLiteral("segTrack"));
        m_anim = new QVariantAnimation(this);
        m_anim->setDuration(180);
        m_anim->setEasingCurve(QEasingCurve::OutCubic);
        connect(m_anim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            m_pos = v.toReal();
            update();
        });
    }

    void setIndex(int index, bool animate = true)
    {
        const qreal target = index == 0 ? 0.0 : 1.0;
        m_anim->stop();
        if (!animate || qFuzzyCompare(m_pos + 1.0, target + 1.0)) {
            m_pos = target;
            update();
            return;
        }
        m_anim->setStartValue(m_pos);
        m_anim->setEndValue(target);
        m_anim->start();
    }

protected:
    void paintEvent(QPaintEvent* e) override
    {
        QFrame::paintEvent(e); // 槽底由 QSS background/border 绘制
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF track = QRectF(rect()).adjusted(4, 4, -4, -4);
        const qreal half = track.width() / 2.0;
        const QRectF pill(track.left() + m_pos * half, track.top(), half, track.height());
        // 极淡的下沉阴影让胶囊浮起来
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(31, 41, 64, 18));
        p.drawRoundedRect(pill.translated(0, 1.5), 10, 10);
        // B 分段：浅灰轨 + 白滑块（发丝线）+ 蓝字（QSS :checked）
        p.setPen(QPen(kHairline, 1.0));
        p.setBrush(QColor(255, 255, 255, 255));
        p.drawRoundedRect(pill.adjusted(0.5, 0.5, -0.5, -0.5), 9.5, 9.5);
    }

private:
    QVariantAnimation* m_anim = nullptr;
    qreal m_pos = 0.0;
};

// 结果出现/切页时的轻淡入（不改变布局尺寸），动画结束后摘掉效果避免拖慢重绘
void fadeInWidget(QWidget* w, int duration = 180)
{
    if (!w || !w->isVisible())
        return;
    auto* eff = new QGraphicsOpacityEffect(w);
    eff->setOpacity(0.0);
    w->setGraphicsEffect(eff);
    auto* anim = new QPropertyAnimation(eff, "opacity", w);
    anim->setDuration(duration);
    anim->setStartValue(0.0);
    anim->setEndValue(1.0);
    anim->setEasingCurve(QEasingCurve::OutCubic);
    QPointer<QGraphicsOpacityEffect> guard(eff);
    QObject::connect(anim, &QPropertyAnimation::finished, w, [w, guard] {
        QTimer::singleShot(0, w, [w, guard] {
            if (guard && w->graphicsEffect() == guard)
                w->setGraphicsEffect(nullptr);
        });
    });
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

// 退出淡出（B 动效退出 130ms）；onDone 在动画结束时回调，调用方自查状态
void fadeOutWidget(QWidget* w, int duration, std::function<void()> onDone)
{
    if (!w || !w->isVisible()) {
        if (onDone)
            onDone();
        return;
    }
    auto* eff = new QGraphicsOpacityEffect(w);
    eff->setOpacity(1.0);
    w->setGraphicsEffect(eff);
    auto* anim = new QPropertyAnimation(eff, "opacity", w);
    anim->setDuration(duration);
    anim->setStartValue(1.0);
    anim->setEndValue(0.0);
    anim->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(anim, &QPropertyAnimation::finished, w, [onDone] {
        if (onDone)
            onDone();
    });
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

// 聊天气泡卡：白底发丝线圆角 20 + 朝向精灵的小尾巴（贴边翻转时换边）。
// 布局边距随尾巴侧自动让位，内容不压尾巴。
class BubbleCard : public QFrame
{
public:
    explicit BubbleCard(QWidget* parent = nullptr) : QFrame(parent) {}

    void setTail(bool onLeft, qreal tailY)
    {
        m_tailOnLeft = onLeft;
        m_tailY = tailY;
        if (QLayout* lay = layout())
            lay->setContentsMargins(onLeft ? 24 : 16, 12, onLeft ? 16 : 24, 12);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const qreal tail = 8.0;
        QRectF body = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        if (m_tailOnLeft)
            body.setLeft(body.left() + tail);
        else
            body.setRight(body.right() - tail);
        QPainterPath path;
        path.addRoundedRect(body, 20, 20);
        const qreal cy = qBound(30.0, m_tailY, height() - 30.0);
        QPolygonF tri;
        if (m_tailOnLeft)
            tri << QPointF(body.left() + 1, cy - 7) << QPointF(1, cy)
                << QPointF(body.left() + 1, cy + 7);
        else
            tri << QPointF(body.right() - 1, cy - 7) << QPointF(width() - 1, cy)
                << QPointF(body.right() - 1, cy + 7);
        QPainterPath triPath;
        triPath.addPolygon(tri);
        triPath.closeSubpath();
        path = path.united(triPath);
        p.setPen(QPen(kHairline, 1.0));
        p.setBrush(Qt::white);
        p.drawPath(path);
    }

private:
    bool m_tailOnLeft = true;
    qreal m_tailY = 40.0;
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
    outer->setContentsMargins(12, 8, 12, 16); // 给弹窗圆角 20 的柔和阴影留白
    outer->setSpacing(0);

    auto* card = new QFrame(m_panel);
    card->setObjectName(QStringLiteral("spritePanel"));
    // 卡片、输入区、分段控件与列表样式统一由全局 QSS 提供（随强调色主题切换）
    auto* shadow = new QGraphicsDropShadowEffect(card);
    shadow->setBlurRadius(36);
    shadow->setOffset(0, 10);
    shadow->setColor(QColor(31, 41, 64, 40));
    card->setGraphicsEffect(shadow);
    outer->addWidget(card);

    auto* lay = new QVBoxLayout(card);
    lay->setContentsMargins(16, 16, 16, 16);
    lay->setSpacing(12);

    // ---------------- 标题区：头像 + 名称/状态行 ----------------
    auto* head = new QHBoxLayout;
    head->setSpacing(12);
    auto* avatar = new QLabel(card);
    avatar->setPixmap(makeAvatar(loadSpritePixmap(), 44));
    avatar->setFixedSize(44, 44);
    head->addWidget(avatar, 0, Qt::AlignVCenter);
    auto* titles = new QVBoxLayout;
    titles->setSpacing(4);
    auto* title = new QLabel(QStringLiteral("SnapTrans"), card);
    title->setProperty("role", "panelTitle");
    titles->addWidget(title);
    m_headerStatus = UiStyle::muted(QString(), card);
    m_headerStatus->setWordWrap(true);
    titles->addWidget(m_headerStatus);
    head->addLayout(titles, 1);
    auto* settingsBtn = UiStyle::ghostButton(QString(), card);
    withIcon(settingsBtn, IconKind::Gear);
    settingsBtn->setFixedWidth(32);
    settingsBtn->setAccessibleName(QStringLiteral("设置"));
    settingsBtn->setToolTip(QStringLiteral("打开 SnapTrans 设置（OCR 模型、翻译引擎、桌面精灵开关等）"));
    auto* collapseBtn = UiStyle::ghostButton(QString(), card);
    withIcon(collapseBtn, IconKind::ChevronDown);
    collapseBtn->setFixedWidth(32);
    collapseBtn->setAccessibleName(QStringLiteral("收起小窗"));
    collapseBtn->setToolTip(QStringLiteral("收起小窗，精灵仍留在桌面（Esc）"));
    head->addWidget(settingsBtn, 0, Qt::AlignVCenter);
    head->addWidget(collapseBtn, 0, Qt::AlignVCenter);
    lay->addLayout(head);

    // ---------------- 模式切换（自绘分段轨道：白胶囊随选中项滑动） ----------------
    auto* segTrack = new SegmentedTrack(card);
    m_segTrack = segTrack;
    auto* segRow = new QHBoxLayout(segTrack);
    segRow->setContentsMargins(4, 4, 4, 4);
    segRow->setSpacing(0);
    m_ocrTabBtn = new QPushButton(QStringLiteral("文字识别"), segTrack);
    withIcon(m_ocrTabBtn, IconKind::Scan);
    m_ocrTabBtn->setProperty("segment", true);
    m_ocrTabBtn->setCheckable(true);
    m_ocrTabBtn->setCursor(Qt::PointingHandCursor);
    m_ocrTabBtn->setToolTip(QStringLiteral("识别图片文字，结果直接显示在精灵小窗里"));
    m_transTabBtn = new QPushButton(QStringLiteral("翻译"), segTrack);
    withIcon(m_transTabBtn, IconKind::Globe);
    m_transTabBtn->setProperty("segment", true);
    m_transTabBtn->setCheckable(true);
    m_transTabBtn->setCursor(Qt::PointingHandCursor);
    m_transTabBtn->setToolTip(QStringLiteral("输入、粘贴或截图识别后翻译"));
    segRow->addWidget(m_ocrTabBtn, 1);
    segRow->addWidget(m_transTabBtn, 1);
    lay->addWidget(segTrack);

    // ---------------- 内容页 ----------------
    m_stack = new QStackedWidget(card);
    m_stack->addWidget(buildOcrPage());
    m_stack->addWidget(buildTranslatePage());
    lay->addWidget(m_stack, 1);

    // ---------------- 状态条：色点 + 说明，错误时变红 ----------------
    auto* statusBar = new QFrame(card);
    statusBar->setObjectName(QStringLiteral("spriteStatus"));
    auto* statusLay = new QHBoxLayout(statusBar);
    statusLay->setContentsMargins(12, 8, 12, 8);
    statusLay->setSpacing(8);
    m_statusDot = new QLabel(QStringLiteral("●"), statusBar);
    m_statusDot->setObjectName(QStringLiteral("spriteStatusDot"));
    m_statusDot->setProperty("error", false);
    m_statusDot->setAlignment(Qt::AlignTop | Qt::AlignHCenter);
    statusLay->addWidget(m_statusDot, 0, Qt::AlignTop);
    m_status = new QLabel(statusBar);
    m_status->setWordWrap(true);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_status->setMinimumHeight(20);
    m_status->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    statusLay->addWidget(m_status, 1);
    lay->addWidget(statusBar);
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
    lay->setContentsMargins(0, 4, 0, 0);
    lay->setSpacing(12);

    // ---- ① 操作：主按钮蓝实心「识别剪贴板」+ 次级浅灰「截图识别」等宽 ----
    auto* actions = new QHBoxLayout;
    actions->setSpacing(12);
    m_ocrPasteBtn = UiStyle::primaryButton(QStringLiteral("识别剪贴板"), page);
    withIcon(m_ocrPasteBtn, IconKind::Clipboard, true);
    m_ocrPasteBtn->setMinimumHeight(44);
    m_ocrPasteBtn->setToolTip(QStringLiteral("识别剪贴板中的图片文字（复制图片或截图后点这里）"));
    m_ocrShotBtn = new QPushButton(QStringLiteral("截图识别"), page);
    withIcon(m_ocrShotBtn, IconKind::Camera);
    m_ocrShotBtn->setMinimumHeight(44);
    m_ocrShotBtn->setToolTip(QStringLiteral("框选文字区域，松手直接识别，结果出到精灵气泡"));
    actions->addWidget(m_ocrPasteBtn, 1);
    actions->addWidget(m_ocrShotBtn, 1);
    lay->addLayout(actions);

    // ---- ② 结果卡：识别文字 + 字数统计 + 结果工具（复制 / 导出 / 清空） ----
    auto* resultCard = new QFrame(page);
    resultCard->setObjectName(QStringLiteral("spriteResultCard"));
    auto* rc = new QVBoxLayout(resultCard);
    rc->setContentsMargins(16, 12, 16, 16);
    rc->setSpacing(8);

    auto* textHead = new QHBoxLayout;
    textHead->setSpacing(8);
    textHead->addWidget(UiStyle::section(QStringLiteral("识别结果"), resultCard));
    textHead->addStretch(1);
    m_ocrCount = UiStyle::muted(QStringLiteral("0 行 · 0 字"), resultCard);
    textHead->addWidget(m_ocrCount);
    rc->addLayout(textHead);

    m_ocrText = new QPlainTextEdit(resultCard);
    m_ocrText->setPlaceholderText(
        QStringLiteral("还没有识别结果：点「识别剪贴板」，或「截图 OCR」框选图片文字…"));
    m_ocrText->setTabChangesFocus(true);
    m_ocrText->setMinimumHeight(220); // 输出框加大：约 10 行可视
    rc->addWidget(m_ocrText, 1);

    // 模型徽标放结果卡内左下（参考图 PP-OCRv6 · 本地胶囊）
    auto* badgeRow = new QHBoxLayout;
    badgeRow->setSpacing(8);
    m_modelBadge = UiStyle::badge(shortModelName(), resultCard);
    m_modelBadge->setToolTip(QStringLiteral("当前 OCR 模型等级与上次识别耗时；可在「设置 → OCR」切换 Tiny / Small / Medium"));
    badgeRow->addWidget(m_modelBadge, 0, Qt::AlignVCenter);
    badgeRow->addStretch(1);
    rc->addLayout(badgeRow);
    lay->addWidget(resultCard, 1);

    // ---- 底部动作：复制 / 导出 / 清空 等宽浅灰 ----
    auto* bottom = new QHBoxLayout;
    bottom->setSpacing(12);
    m_ocrCopyBtn = new QPushButton(QStringLiteral("复制"), page);
    withIcon(m_ocrCopyBtn, IconKind::Copy);
    m_ocrCopyBtn->setMinimumHeight(40);
    m_ocrCopyBtn->setToolTip(QStringLiteral("把识别结果复制到剪贴板"));
    m_ocrExportBtn = new QPushButton(QStringLiteral("导出"), page);
    withIcon(m_ocrExportBtn, IconKind::Download);
    m_ocrExportBtn->setMinimumHeight(40);
    m_ocrExportBtn->setToolTip(QStringLiteral("把识别结果保存为 UTF-8 文本文件（TXT）"));
    auto* clearBtn = new QPushButton(QStringLiteral("清空"), page);
    withIcon(clearBtn, IconKind::Trash);
    clearBtn->setMinimumHeight(40);
    clearBtn->setToolTip(QStringLiteral("清空识别结果（识别进行中会同时取消）"));
    bottom->addWidget(m_ocrCopyBtn, 1);
    bottom->addWidget(m_ocrExportBtn, 1);
    bottom->addWidget(clearBtn, 1);
    lay->addLayout(bottom);

    // ---- ③ 最近记录：紧凑列表，点击回填 ----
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
    connect(m_ocrShotBtn, &QPushButton::clicked, this,
            [this] { emit actionRequested(QStringLiteral("ocr-shot")); });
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
        fadeInWidget(m_ocrText, 180);
        setStatus(QStringLiteral("已回填历史识别结果（%1 字）").arg(m_ocrHistoryData.at(idx).size()));
    });
    return page;
}

QWidget* DesktopSprite::buildTranslatePage()
{
    auto* page = new QWidget(m_stack);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(0, 4, 0, 0);
    lay->setSpacing(8);

    // ---- 操作：目标语言 + 截图翻译 ----
    auto* top = new QHBoxLayout;
    top->setSpacing(8);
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
    m_transShotBtn->setToolTip(QStringLiteral("框选文字区域，松手直接识别并翻译，结果出到精灵气泡"));
    top->addWidget(m_transShotBtn);
    lay->addLayout(top);

    // ---- 原文卡（可编辑输入）+ 翻译 / 粘贴 / 复制原文 / 清空 ----
    auto* srcCard = new QFrame(page);
    srcCard->setObjectName(QStringLiteral("spriteInputCard"));
    auto* sc = new QVBoxLayout(srcCard);
    sc->setContentsMargins(16, 12, 16, 12);
    sc->setSpacing(8);

    auto* srcHead = new QHBoxLayout;
    srcHead->setSpacing(8);
    srcHead->addWidget(UiStyle::section(QStringLiteral("原文（可修改，自动重译）"), srcCard));
    srcHead->addStretch(1);
    m_srcCount = UiStyle::muted(QStringLiteral("0 行 · 0 字"), srcCard);
    srcHead->addWidget(m_srcCount);
    sc->addLayout(srcHead);

    m_src = new QPlainTextEdit(srcCard);
    m_src->setPlaceholderText(QStringLiteral("输入或粘贴要翻译的文字，停顿后自动翻译；也可以点「截图翻译」…"));
    m_src->setTabChangesFocus(true);
    m_src->setMinimumHeight(96); // 原文框加大：约 5 行可视
    sc->addWidget(m_src, 1);

    auto* mid = new QHBoxLayout;
    mid->setSpacing(8);
    m_translateBtn = UiStyle::primaryButton(QStringLiteral("翻译"), srcCard);
    withIcon(m_translateBtn, IconKind::Globe, true);
    m_translateBtn->setToolTip(QStringLiteral("立即翻译原文（Ctrl+Enter）"));
    m_pasteBtn = new QPushButton(QStringLiteral("粘贴"), srcCard);
    m_pasteBtn->setProperty("compact", true);
    withIcon(m_pasteBtn, IconKind::Clipboard);
    m_pasteBtn->setToolTip(QStringLiteral("把剪贴板中的文字填入原文并立即翻译"));
    m_copySrcBtn = new QPushButton(QStringLiteral("复制原文"), srcCard);
    m_copySrcBtn->setProperty("compact", true);
    withIcon(m_copySrcBtn, IconKind::Copy);
    m_copySrcBtn->setToolTip(QStringLiteral("复制原文到剪贴板"));
    auto* clearBtn = UiStyle::ghostButton(QStringLiteral("清空"), srcCard);
    clearBtn->setProperty("compact", true);
    withIcon(clearBtn, IconKind::Trash);
    clearBtn->setToolTip(QStringLiteral("清空原文与译文（翻译进行中会同时取消）"));
    mid->addWidget(m_translateBtn);
    mid->addWidget(m_pasteBtn);
    mid->addWidget(m_copySrcBtn);
    mid->addStretch(1);
    mid->addWidget(clearBtn);
    sc->addLayout(mid);
    lay->addWidget(srcCard, 1);

    // ---- 译文卡（主结果，强调描边）+ 复制译文 ----
    auto* dstCard = new QFrame(page);
    dstCard->setObjectName(QStringLiteral("spriteResultCard"));
    dstCard->setProperty("accent", true);
    auto* dc = new QVBoxLayout(dstCard);
    dc->setContentsMargins(16, 12, 16, 12);
    dc->setSpacing(8);

    auto* dstHead = new QHBoxLayout;
    dstHead->setSpacing(8);
    dstHead->addWidget(UiStyle::section(QStringLiteral("译文"), dstCard));
    dstHead->addStretch(1);
    m_dstCount = UiStyle::muted(QStringLiteral("0 字"), dstCard);
    dstHead->addWidget(m_dstCount);
    dc->addLayout(dstHead);

    m_dst = new QPlainTextEdit(dstCard);
    m_dst->setReadOnly(true);
    m_dst->setPlaceholderText(
        QStringLiteral("还没有译文：在上方输入原文，或点「粘贴」/「截图翻译」开始…"));
    m_dst->setMinimumHeight(112); // 译文框加大：约 6 行可视
    dc->addWidget(m_dst, 1);

    auto* bottom = new QHBoxLayout;
    bottom->setSpacing(8);
    m_copyDstBtn = new QPushButton(QStringLiteral("复制译文"), dstCard);
    m_copyDstBtn->setProperty("compact", true);
    withIcon(m_copyDstBtn, IconKind::Copy);
    m_copyDstBtn->setToolTip(QStringLiteral("复制译文到剪贴板"));
    bottom->addStretch(1);
    bottom->addWidget(m_copyDstBtn);
    dc->addLayout(bottom);
    lay->addWidget(dstCard, 1);

    // ---- 最近记录 ----
    auto* histHead = new QHBoxLayout;
    histHead->setSpacing(8);
    histHead->addWidget(UiStyle::section(QStringLiteral("翻译历史"), page));
    histHead->addStretch(1);
    histHead->addWidget(UiStyle::muted(QStringLiteral("点击回填"), page));
    lay->addLayout(histHead);
    m_transHistory = new QListWidget(page);
    m_transHistory->setFixedHeight(52);
    m_transHistory->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    lay->addWidget(m_transHistory);

    connect(m_transShotBtn, &QPushButton::clicked, this,
            [this] { emit actionRequested(QStringLiteral("translate-shot")); });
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
        fadeInWidget(m_dst, 180);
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
    const bool wasVisible = m_panel->isVisible() && m_panelOpen;
    m_panelOpen = true;
    positionPanel();
    m_panel->show();
    m_panel->raise();
    m_panel->activateWindow();
    if (!wasVisible)
        fadeInWidget(m_panel, 180); // B 动效进入 180
    update();
}

void DesktopSprite::hidePanelNow()
{
    if (m_panel) {
        m_panel->setGraphicsEffect(nullptr);
        m_panel->hide();
    }
    m_panelOpen = false;
}

void DesktopSprite::collapsePanel()
{
    m_panelOpen = false;
    if (m_panel && m_panel->isVisible()) {
        // B 动效退出 130；淡出途中重开则 openPanel 摘效果并重新淡入
        QPointer<QFrame> panel = m_panel;
        fadeOutWidget(m_panel, 130, [this, panel] {
            if (panel && !m_panelOpen) {
                panel->hide();
                panel->setGraphicsEffect(nullptr);
            }
        });
    }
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


// ================================================================ 聊天气泡结果窗

void DesktopSprite::buildBubble()
{
    if (m_bubble)
        return;
    m_bubble = new QWidget(this, Qt::Tool | Qt::FramelessWindowHint
                                     | Qt::WindowStaysOnTopHint);
    m_bubble->setAttribute(Qt::WA_TranslucentBackground);
    m_bubble->setAttribute(Qt::WA_ShowWithoutActivating);
    m_bubble->setWindowTitle(QStringLiteral("SnapTrans 结果气泡"));
    m_bubble->setAccessibleName(QStringLiteral("SnapTrans 结果气泡"));
    m_bubble->setFixedWidth(384);

    auto* outer = new QVBoxLayout(m_bubble);
    outer->setContentsMargins(12, 8, 12, 16); // 弹窗圆角 20 的阴影留白
    outer->setSpacing(0);
    auto* card = new BubbleCard(m_bubble);
    m_bubbleCard = card;
    auto* shadow = new QGraphicsDropShadowEffect(card);
    shadow->setBlurRadius(36);
    shadow->setOffset(0, 10);
    shadow->setColor(QColor(31, 41, 64, 48));
    card->setGraphicsEffect(shadow);
    // B 浅色：白卡（自绘）+ 浅灰输入面 + 浅灰次级按钮 + 蓝主按钮
    card->setStyleSheet(QStringLiteral(
        "QLabel{background:transparent;}"
        "QLabel#bubbleTitle{font-size:15px;font-weight:700;color:#1F2430;}"
        "QLabel#bubbleBadge{font-size:11px;font-weight:600;padding:2px 8px;"
        "border-radius:8px;background:#E8F1FE;color:#1F66D6;}"
        "QLabel#bubbleBadge[kind=\"error\"]{background:#FDECEC;color:#B42318;}"
        "QLabel#bubbleBadge[kind=\"info\"]{background:#EEF0F4;color:#68707D;}"
        "QLabel#bubbleHint{font-size:11px;color:#8A93A3;}"
        "QPlainTextEdit{background:#F6F7F9;border:1px solid #E5E8EE;"
        "border-radius:8px;padding:8px;color:#1F2430;"
        "selection-background-color:#C7DEFD;selection-color:#1F2430;}"
        "QPushButton{background:#EEF0F4;border:none;border-radius:8px;"
        "padding:6px 8px;color:#1F2430;font-size:12px;}"
        "QPushButton:hover{background:#E4E8EF;}"
        "QPushButton:disabled{background:#F2F4F7;color:#B6BECB;}"
        "QPushButton#bubblePrimary{background:#2F7CF6;color:#FFFFFF;font-weight:600;}"
        "QPushButton#bubblePrimary:hover{background:#1F66D6;}"
        "QPushButton#bubbleClose{background:transparent;color:#8A93A3;"
        "font-size:14px;padding:2px 6px;}"
        "QPushButton#bubbleClose:hover{background:#EEF0F4;color:#1F2430;}"
        "QScrollBar:vertical{background:transparent;width:8px;margin:2px;}"
        "QScrollBar::handle:vertical{background:#D3D9E4;border-radius:4px;min-height:24px;}"
        "QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical{height:0;}"));
    outer->addWidget(card);

    auto* lay = new QVBoxLayout(card);
    lay->setContentsMargins(24, 12, 16, 12); // 尾巴在左时的默认让位
    lay->setSpacing(8);

    auto* head = new QHBoxLayout;
    head->setSpacing(8);
    m_bubbleBadge = new QLabel(card);
    m_bubbleBadge->setObjectName(QStringLiteral("bubbleBadge"));
    m_bubbleTitle = new QLabel(card);
    m_bubbleTitle->setObjectName(QStringLiteral("bubbleTitle"));
    auto* closeBtn = new QPushButton(QStringLiteral("✕"), card);
    closeBtn->setObjectName(QStringLiteral("bubbleClose"));
    closeBtn->setAccessibleName(QStringLiteral("关闭气泡"));
    closeBtn->setToolTip(QStringLiteral("关闭气泡（Esc）"));
    closeBtn->setCursor(Qt::PointingHandCursor);
    head->addWidget(m_bubbleBadge, 0, Qt::AlignVCenter);
    head->addWidget(m_bubbleTitle, 1, Qt::AlignVCenter);
    head->addWidget(closeBtn, 0, Qt::AlignVCenter);
    lay->addLayout(head);

    m_bubbleText = new QPlainTextEdit(card);
    m_bubbleText->setReadOnly(true);
    m_bubbleText->setTabChangesFocus(true);
    m_bubbleText->setMinimumHeight(76);   // 约 4 行；长文本滚动或展开
    m_bubbleText->setMaximumHeight(128);
    m_bubbleText->setToolTip(QStringLiteral("结果文本可选中复制；双击英文单词可查词收藏"));
    lay->addWidget(m_bubbleText);

    auto* actions = new QHBoxLayout;
    actions->setSpacing(8);
    m_bubbleCopyBtn = new QPushButton(QStringLiteral("复制"), card);
    m_bubbleCopyBtn->setObjectName(QStringLiteral("bubblePrimary"));
    m_bubbleCopyBtn->setToolTip(QStringLiteral("复制气泡中的全部结果文本"));
    m_bubbleCollectBtn = new QPushButton(QStringLiteral("收藏生词"), card);
    m_bubbleCollectBtn->setToolTip(
        QStringLiteral("查词并收藏：优先用气泡中选中的英文单词，否则取第一个英文单词"));
    m_bubbleExpandBtn = new QPushButton(QStringLiteral("展开"), card);
    m_bubbleExpandBtn->setToolTip(QStringLiteral("展开气泡查看长文本"));
    auto* panelBtn = new QPushButton(QStringLiteral("完整面板"), card);
    panelBtn->setToolTip(QStringLiteral("打开完整结果面板（原入口保留）"));
    for (QPushButton* b : {m_bubbleCopyBtn, m_bubbleCollectBtn,
                           m_bubbleExpandBtn, panelBtn}) {
        b->setMinimumHeight(34);
        b->setCursor(Qt::PointingHandCursor);
        actions->addWidget(b, 1);
    }
    lay->addLayout(actions);

    m_bubbleHint = new QLabel(card);
    m_bubbleHint->setObjectName(QStringLiteral("bubbleHint"));
    m_bubbleHint->setWordWrap(true);
    m_bubbleHint->hide();
    lay->addWidget(m_bubbleHint);

    connect(closeBtn, &QPushButton::clicked, this, &DesktopSprite::hideBubble);
    connect(m_bubbleCopyBtn, &QPushButton::clicked, this, [this] {
        const QString text = m_bubbleText->toPlainText();
        if (text.trimmed().isEmpty())
            return;
        QGuiApplication::clipboard()->setText(text);
        m_bubbleHint->setText(QStringLiteral("已复制 %1 字到剪贴板").arg(text.size()));
        m_bubbleHint->show();
        positionBubble();
    });
    connect(m_bubbleCollectBtn, &QPushButton::clicked, this, [this] {
        QString word = m_bubbleText->textCursor().selectedText().trimmed();
        if (word.isEmpty()) {
            const auto m = QRegularExpression(
                               QStringLiteral("[A-Za-z][A-Za-z'\\-]*"))
                               .match(m_bubbleText->toPlainText());
            if (m.hasMatch())
                word = m.captured(0);
        }
        // 只取第一个英文单词查词（选中整句时同样收敛到首词）
        const auto wm = QRegularExpression(QStringLiteral("[A-Za-z][A-Za-z'\\-]*"))
                            .match(word);
        if (!wm.hasMatch()) {
            m_bubbleHint->setText(
                QStringLiteral("没有可收藏的英文单词：先在气泡里选中一个英文单词再点收藏。"));
            m_bubbleHint->show();
            positionBubble();
            return;
        }
        showDictionaryPopup(wm.captured(0), m_bubbleText->toPlainText(),
                            m_settings, m_vocabStore,
                            m_bubble->frameGeometry().topLeft());
    });
    connect(m_bubbleExpandBtn, &QPushButton::clicked, this, [this] {
        m_bubbleExpanded = !m_bubbleExpanded;
        m_bubble->setFixedWidth(m_bubbleExpanded ? 448 : 384);
        m_bubbleText->setMinimumHeight(m_bubbleExpanded ? 220 : 76);
        m_bubbleText->setMaximumHeight(m_bubbleExpanded ? 340 : 128);
        m_bubbleExpandBtn->setText(m_bubbleExpanded ? QStringLiteral("收起")
                                                    : QStringLiteral("展开"));
        m_bubble->adjustSize();
        positionBubble();
    });
    connect(panelBtn, &QPushButton::clicked, this, [this] {
        const QImage image = m_bubbleImage;
        const bool thenTranslate = m_bubbleThenTranslate;
        hideBubble();
        if (!image.isNull()
            && isSignalConnected(QMetaMethod::fromSignal(
                   &DesktopSprite::bubblePanelRequested))) {
            emit bubblePanelRequested(image, thenTranslate);
        } else {
            // 无总控连接（演示/直用）：结果已同步小窗，直接打开对应页
            showMode(thenTranslate ? Mode::Translate : Mode::Ocr);
            openPanel();
        }
    });
    auto* scEsc = new QShortcut(QKeySequence(Qt::Key_Escape), m_bubble);
    scEsc->setContext(Qt::WidgetWithChildrenShortcut);
    connect(scEsc, &QShortcut::activated, this, &DesktopSprite::hideBubble);
    if (m_vocabStore)
        installDictionaryLookup(m_bubbleText, m_settings, m_vocabStore);
    m_bubble->hide();
}

void DesktopSprite::positionBubble()
{
    if (!m_bubble)
        return;
    m_bubble->adjustSize();
    QScreen* sc = QGuiApplication::screenAt(geometry().center());
    if (!sc)
        sc = QGuiApplication::primaryScreen();
    const QRect avail = sc ? sc->availableGeometry() : QRect(0, 0, 1920, 1080);
    const QRect sprite = frameGeometry();
    const int bw = m_bubble->width();
    const int bh = m_bubble->height();
    // 优先贴精灵右侧，放不下翻到左侧；两侧都放不下则钳制在屏内
    int x = sprite.right() + 4;
    if (x + bw > avail.right() - 7)
        x = sprite.left() - bw - 4;
    x = qBound(avail.left() + 8, x, qMax(avail.left() + 8, avail.right() - bw - 7));
    int y = sprite.bottom() - bh + 8; // 气泡底部与精灵大致对齐
    y = qBound(avail.top() + 8, y, qMax(avail.top() + 8, avail.bottom() - bh - 7));
    m_bubble->move(x, y);
    if (auto* card = static_cast<BubbleCard*>(m_bubbleCard)) {
        const bool tailOnLeft = sprite.center().x() < x + bw / 2;
        card->setTail(tailOnLeft, sprite.center().y() - y - 8);
    }
}

void DesktopSprite::setBubbleBusy(bool busy)
{
    if (m_bubbleCopyBtn)
        m_bubbleCopyBtn->setEnabled(!busy);
    if (m_bubbleCollectBtn)
        m_bubbleCollectBtn->setEnabled(!busy);
}

void DesktopSprite::updateBubble(const QString& title, const QString& text,
                                 BubbleKind kind)
{
    buildBubble();
    m_bubbleKind = kind;
    QString badge, badgeKind, defaultTitle;
    switch (kind) {
    case BubbleKind::Ocr:
        badge = QStringLiteral("OCR"); badgeKind = QStringLiteral("ocr");
        defaultTitle = QStringLiteral("识别结果"); break;
    case BubbleKind::Translate:
        badge = QStringLiteral("翻译"); badgeKind = QStringLiteral("translate");
        defaultTitle = QStringLiteral("翻译结果"); break;
    case BubbleKind::Error:
        badge = QStringLiteral("出错"); badgeKind = QStringLiteral("error");
        defaultTitle = QStringLiteral("出错了"); break;
    case BubbleKind::Info:
        badge = QStringLiteral("提示"); badgeKind = QStringLiteral("info");
        defaultTitle = QStringLiteral("提示"); break;
    }
    m_bubbleBadge->setText(badge);
    m_bubbleBadge->setProperty("kind", badgeKind);
    if (QStyle* s = m_bubbleBadge->style()) {
        s->unpolish(m_bubbleBadge);
        s->polish(m_bubbleBadge);
    }
    m_bubbleTitle->setText(title.isEmpty() ? defaultTitle : title);
    m_bubbleText->setPlainText(text);
    m_bubbleText->moveCursor(QTextCursor::Start);
    m_bubbleHint->clear();
    m_bubbleHint->hide();
    setBubbleBusy(false);

    const bool wasVisible = m_bubble->isVisible() && m_bubbleOpen;
    m_bubbleOpen = true;
    positionBubble();
    m_bubble->show();
    m_bubble->raise();
    if (!wasVisible) {
        // 入场：180ms 淡入 + 轻微上浮（克制）
        fadeInWidget(m_bubble, 180);
        const QPoint target = m_bubble->pos();
        m_bubble->move(target + QPoint(0, 8));
        m_bubbleAnimating = true;
        auto* anim = new QPropertyAnimation(m_bubble, "pos", m_bubble);
        anim->setDuration(180);
        anim->setStartValue(target + QPoint(0, 8));
        anim->setEndValue(target);
        anim->setEasingCurve(QEasingCurve::OutCubic);
        connect(anim, &QPropertyAnimation::finished, this, [this] {
            m_bubbleAnimating = false;
            if (m_bubbleOpen)
                positionBubble(); // 动画期间精灵动过则重新贴齐
        });
        anim->start(QAbstractAnimation::DeleteWhenStopped);
    }
}

void DesktopSprite::showBubbleResult(const QString& title, const QString& text,
                                     BubbleKind kind)
{
    m_bubbleImage = QImage();
    m_bubbleThenTranslate = (kind == BubbleKind::Translate);
    // 同步填入小窗，「完整面板」打开即见同一结果（原面板入口保留）
    if (kind == BubbleKind::Ocr && m_ocrText) {
        m_ocrText->setPlainText(text);
        updateOcrStats();
    } else if (kind == BubbleKind::Translate && m_dst) {
        m_dst->setPlainText(text);
        updateTranslateCounts();
    }
    updateBubble(title, text, kind);
}

void DesktopSprite::showBubbleResult(const QString& title, const QString& text,
                                     const QString& kind)
{
    const QString k = kind.trimmed().toLower();
    showBubbleResult(title, text,
                     k == QLatin1String("ocr") ? BubbleKind::Ocr
                     : k == QLatin1String("translate") ? BubbleKind::Translate
                     : k == QLatin1String("error") ? BubbleKind::Error
                                                   : BubbleKind::Info);
}

void DesktopSprite::hideBubble()
{
    m_bubbleOpen = false;
    if (m_bubble && m_bubble->isVisible()) {
        QPointer<QWidget> bubble = m_bubble;
        fadeOutWidget(m_bubble, 130, [this, bubble] { // B 动效退出 130
            if (bubble && !m_bubbleOpen) {
                bubble->hide();
                bubble->setGraphicsEffect(nullptr);
            }
        });
    }
}

bool DesktopSprite::isBubbleVisible() const
{
    return m_bubbleOpen && m_bubble && m_bubble->isVisible();
}

bool DesktopSprite::recognizeImageInBubble(const QImage& image, bool thenTranslate)
{
    // 不可用一律在启动识别前返回 false，调用方可回退完整面板
    if (image.isNull() || !isVisible() || m_ocrBusy)
        return false;
    if (thenTranslate && (!m_settings || !m_translator))
        return false;
    if (m_dockHideTimer)
        m_dockHideTimer->stop();
    if (m_dockHidden) { // 半隐藏时先探出，气泡贴探出后的精灵
        m_dockHidden = false;
        slideTo(dockedPosition(false));
    }
    m_bubbleImage = image;
    m_bubbleThenTranslate = thenTranslate;
    recognizeImageInternal(image, thenTranslate, true);
    return true;
}

void DesktopSprite::moveEvent(QMoveEvent* e)
{
    QWidget::moveEvent(e);
    if (m_bubble && m_bubble->isVisible() && !m_bubbleAnimating)
        positionBubble(); // 气泡跟随精灵（含贴边滑动）
}

void DesktopSprite::showMode(Mode mode)
{
    if (!m_stack)
        return;
    const bool ocr = (mode == Mode::Ocr);
    const int idx = ocr ? 0 : 1;
    const bool changed = m_stack->currentIndex() != idx;
    m_stack->setCurrentIndex(idx);
    m_ocrTabBtn->setChecked(ocr);
    m_transTabBtn->setChecked(!ocr);
    m_ocrTabBtn->setIcon(lineIcon(IconKind::Scan, ocr ? kAccent : kMutedText));
    m_transTabBtn->setIcon(lineIcon(IconKind::Globe, ocr ? kMutedText : kAccent));
    // 分段白胶囊滑到选中项；内容页轻淡入
    if (auto* track = static_cast<SegmentedTrack*>(m_segTrack))
        track->setIndex(idx, true);
    if (changed)
        fadeInWidget(m_stack->currentWidget(), 180);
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
        hidePanelNow();
    if (m_bubble && m_bubble->isVisible()) {
        m_bubbleOpen = false;
        m_bubble->setGraphicsEffect(nullptr);
        m_bubble->hide();
    }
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
    const bool busy = m_ocrBusy || m_transBusy;
    const QString dot = busy ? QStringLiteral("#2F7CF6") : QStringLiteral("#22B573");
    const QString state = m_ocrBusy ? QStringLiteral("识别中")
                          : m_transBusy ? QStringLiteral("翻译中")
                                        : QStringLiteral("就绪 · 本地 OCR");
    m_headerStatus->setText(
        QStringLiteral("<font color=\"%1\">●</font> %2 · %3 · %4 → %5")
            .arg(dot, state, shortModelName().toHtmlEscaped(),
                 engine.toHtmlEscaped(), target.toHtmlEscaped()));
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
    if (m_bubbleText)
        installDictionaryLookup(m_bubbleText, m_settings, m_vocabStore);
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
                fadeInWidget(m_dst, 180); // 结果出现轻淡入
                if (m_bubbleAwaitingTranslate) {
                    m_bubbleAwaitingTranslate = false;
                    updateBubble(QStringLiteral("翻译结果"),
                                 QStringLiteral("原文\n%1\n\n译文\n%2")
                                     .arg(m_bubbleOriginal, fixed),
                                 BubbleKind::Translate);
                }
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
        if (m_bubbleAwaitingTranslate) {
            m_bubbleAwaitingTranslate = false;
            updateBubble(QStringLiteral("翻译失败"),
                         QStringLiteral("原文\n%1\n\n翻译失败：%2")
                             .arg(m_bubbleOriginal, err),
                         BubbleKind::Error);
        }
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
    recognizeImageInternal(image, thenTranslate, false);
}

void DesktopSprite::recognizeImageInternal(const QImage& image, bool thenTranslate,
                                           bool inBubble)
{
    if (image.isNull())
        return;
    // 新截图先取消在途/排队翻译，旧译文绝不填进新原文（错配修复）
    m_bubbleAwaitingOcr = false;
    m_bubbleAwaitingTranslate = false;
    cancelTranslate();
    ++m_ocrSeq;
    m_ocrBusy = true;
    m_ocrLang.clear();
    m_feedbackKind = 0;

    if (inBubble) {
        // 气泡模式：不展开小窗，结果直达气泡（小窗字段仍同步填，完整面板可见）
        showMode(thenTranslate ? Mode::Translate : Mode::Ocr);
        m_bubbleAwaitingOcr = true;
        updateBubble(thenTranslate ? QStringLiteral("翻译中…")
                                   : QStringLiteral("识别中…"),
                     QStringLiteral("正在识别选区文字…"),
                     thenTranslate ? BubbleKind::Translate : BubbleKind::Ocr);
        setBubbleBusy(true);
    } else {
        hideBubble();
        openPanel();
        showMode(thenTranslate ? Mode::Translate : Mode::Ocr);
    }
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
            [this, watcher, seq, thenTranslate, inBubble, startMs] {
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
                    if (inBubble) {
                        m_bubbleAwaitingOcr = false;
                        updateBubble(QStringLiteral("识别失败"),
                                     QStringLiteral("OCR 失败：%1").arg(r.error),
                                     BubbleKind::Error);
                    }
                    return;
                }
                const QString text = r.joined();
                m_ocrLang = r.lang;
                m_status->setToolTip(OcrEngine::accuracyTip());
                if (r.lines.isEmpty()) {
                    showFeedback(false, QStringLiteral("无文字"));
                    setStatus(QStringLiteral("没有识别到文字（识别语言：%1）").arg(r.lang));
                    if (inBubble) {
                        m_bubbleAwaitingOcr = false;
                        updateBubble(QStringLiteral("没有识别到文字"),
                                     QStringLiteral("选区里没有识别到文字（识别语言：%1）。"
                                                    "可换个选区重试，或打开完整面板查看。")
                                         .arg(r.lang),
                                     BubbleKind::Info);
                    }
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
                    if (inBubble && text.size() > kMaxTranslateChars) {
                        m_bubbleAwaitingOcr = false;
                        updateBubble(QStringLiteral("原文过长"),
                                     QStringLiteral("原文\n%1\n\n文字过长（%2 字），"
                                                    "单次翻译请控制在 %3 字以内。")
                                         .arg(text).arg(text.size())
                                         .arg(kMaxTranslateChars),
                                     BubbleKind::Error);
                        return;
                    }
                    if (inBubble) {
                        m_bubbleOriginal = text;
                        updateBubble(QStringLiteral("翻译中…"),
                                     QStringLiteral("原文\n%1\n\n译文\n翻译中…").arg(text),
                                     BubbleKind::Translate);
                        setBubbleBusy(true);
                    }
                    startTranslate();
                    if (inBubble) {
                        // startTranslate 内含 cancelTranslate，之后再置等待标记，
                        // 避免被自己的取消钩子误报「已取消」
                        m_bubbleAwaitingOcr = false;
                        m_bubbleAwaitingTranslate = m_transBusy;
                        if (!m_transBusy)
                            updateBubble(QStringLiteral("翻译未启动"),
                                         QStringLiteral("原文\n%1\n\n翻译未能启动，"
                                                        "请打开完整面板查看状态。").arg(text),
                                         BubbleKind::Error);
                    }
                } else {
                    m_ocrText->setPlainText(text);
                    fadeInWidget(m_ocrText, 180); // 识别结果出现轻淡入
                    if (inBubble) {
                        m_bubbleAwaitingOcr = false;
                        updateBubble(QStringLiteral("识别结果"), text,
                                     BubbleKind::Ocr);
                    }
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
    if (m_bubbleAwaitingOcr) {
        m_bubbleAwaitingOcr = false;
        if (isBubbleVisible())
            updateBubble(QStringLiteral("识别已取消"),
                         QStringLiteral("识别已取消。"), BubbleKind::Info);
    }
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
    if (m_bubbleAwaitingTranslate) {
        m_bubbleAwaitingTranslate = false;
        if (isBubbleVisible())
            updateBubble(QStringLiteral("翻译已取消"),
                         QStringLiteral("原文\n%1\n\n翻译已取消。").arg(m_bubbleOriginal),
                         BubbleKind::Info);
    }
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
    updateHeaderStatus(); // 就绪/忙碌状态点同步
    if (m_ocrTabBtn)
        m_ocrTabBtn->setText(m_ocrBusy ? QStringLiteral("识别中…") : QStringLiteral("文字识别"));
    update();
}

void DesktopSprite::setStatus(const QString& text, bool error)
{
    UiStyle::setStatus(m_status, text, error);
    if (m_statusDot) {
        m_statusDot->setProperty("error", error);
        if (QStyle* s = m_statusDot->style()) {
            s->unpolish(m_statusDot);
            s->polish(m_statusDot);
        }
        m_statusDot->update();
    }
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
        sh.setColorAt(0.0, QColor(31, 41, 64, 52));
        sh.setColorAt(1.0, QColor(31, 41, 64, 0));
        p.setPen(Qt::NoPen);
        p.setBrush(sh);
        p.drawEllipse(QPointF(width() / 2.0, height() - 8), 30 * shScale, 6.5);
    }

    // 状态光环：出错红 / 完成绿 / 识别中青色脉冲 / 悬停或展开浅蓝
    QColor halo;
    if (m_feedbackKind == 2)
        halo = QColor(0xD6, 0x45, 0x45, 200);
    else if (m_feedbackKind == 1)
        halo = QColor(0x22, 0xB5, 0x73, 200);
    else if (m_ocrBusy)
        halo = QColor(kAccent.red(), kAccent.green(), kAccent.blue(),
                      130 + int(70 * (0.5 + 0.5 * std::sin(m_frames * 0.3))));
    else if (m_hover || m_panelOpen) {
        halo = QColor(kAccent.red(), kAccent.green(), kAccent.blue(),
                      m_panelOpen ? 150 : 100);
    }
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
        // 资源缺失时的占位（不应发生）：强调色浅底圆角块 + 问号
        const QColor acc = kAccent;
        p.setPen(QPen(acc.lighter(150), 1.6));
        p.setBrush(acc.lighter(190));
        p.drawRoundedRect(area, 24, 24);
        p.setPen(acc.darker(115));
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
        const QColor scan = kAccent.lighter(120);
        QLinearGradient band(spriteRect.left(), 0, spriteRect.right(), 0);
        band.setColorAt(0.0, QColor(scan.red(), scan.green(), scan.blue(), 0));
        band.setColorAt(0.5, QColor(scan.red(), scan.green(), scan.blue(), 95));
        band.setColorAt(1.0, QColor(scan.red(), scan.green(), scan.blue(), 0));
        p.save();
        QPainterPath clip;
        clip.addRoundedRect(spriteRect, 18, 18);
        p.setClipPath(clip);
        p.setPen(Qt::NoPen);
        p.setBrush(band);
        p.drawRect(QRectF(spriteRect.left(), y - 9, spriteRect.width(), 18));
        p.setPen(QPen(QColor(scan.red(), scan.green(), scan.blue(), 190), 1.8));
        p.drawLine(QPointF(spriteRect.left() + 4, y), QPointF(spriteRect.right() - 4, y));
        p.restore();
    }

    // 贴边半隐藏提示：露出部分朝屏幕内侧画蓝青小箭头，示意悬停可探出
    if (m_dockHidden && m_dockEdge != DockEdge::None) {
        p.setPen(QPen(QColor(kAccent.red(), kAccent.green(), kAccent.blue(), 220), 2.6, Qt::SolidLine,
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
        p.setBrush(m_feedbackKind == 1 ? QColor(0x1F, 0xA4, 0x63, 238)
                                       : QColor(0xD6, 0x45, 0x45, 238));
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
