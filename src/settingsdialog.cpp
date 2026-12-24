#include "settingsdialog.h"

#include "appsettings.h"
#include "localserver.h"
#include "systemoptions.h"
#include "translator.h"
#include "uistyle.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFocusEvent>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QScreen>
#include <QScrollArea>
#include <QSpinBox>
#include <QStyle>
#include <QButtonGroup>
#include <QEasingCurve>
#include <QEnterEvent>
#include <QGraphicsOpacityEffect>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QStackedWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QVariantAnimation>

#include <functional>

namespace {

// 与 hotkeys.cpp 的解析规则保持一致
QString keyToString(int key)
{
    if (key >= Qt::Key_F1 && key <= Qt::Key_F24)
        return QStringLiteral("F") + QString::number(key - Qt::Key_F1 + 1);
    if (key == Qt::Key_Print)
        return QStringLiteral("PrtSc");
    if (key == Qt::Key_Space)
        return QStringLiteral("Space");
    if (key >= Qt::Key_A && key <= Qt::Key_Z)
        return QString(QChar::fromLatin1(char('A' + (key - Qt::Key_A))));
    if (key >= Qt::Key_0 && key <= Qt::Key_9)
        return QString(QChar::fromLatin1(char('0' + (key - Qt::Key_0))));
    return QString();
}

bool isModifierKey(int key)
{
    return key == Qt::Key_Control || key == Qt::Key_Shift
        || key == Qt::Key_Alt || key == Qt::Key_Meta;
}

// 点击进入录制状态，按下组合键即捕获显示
class KeyCaptureButton : public QPushButton
{
public:
    explicit KeyCaptureButton(const QString& initial, QWidget* parent = nullptr)
        : QPushButton(parent)
        , m_value(initial)
    {
        setProperty("capture", true);
        setCursor(Qt::PointingHandCursor);
        setFixedWidth(320);
        setMinimumHeight(40);
        setToolTip(QStringLiteral("点击后按下新的组合键；Backspace 清除（禁用），Esc 取消"));
        refreshText();
        connect(this, &QPushButton::clicked, this, [this] { setListening(true); });
    }

    QString value() const { return m_value; }
    void setValue(const QString& v)
    {
        m_value = v;
        refreshText();
    }
    // 录制开始/结束回调（总控暂停全局热键）
    std::function<void(bool)> onListeningChanged;
    // 校验候选热键，返回空串通过，否则返回拒绝原因（如与其它项重复）
    std::function<QString(const QString&)> validator;

protected:
    void keyPressEvent(QKeyEvent* e) override
    {
        if (!m_listening) {
            QPushButton::keyPressEvent(e);
            return;
        }
        if (e->key() == Qt::Key_Escape) {
            setListening(false);
            return;
        }
        if (e->key() == Qt::Key_Backspace || e->key() == Qt::Key_Delete) {
            m_value.clear();
            refreshText();
            setListening(false);
            return;
        }
        if (isModifierKey(e->key()))
            return;
        const QString k = keyToString(e->key());
        if (k.isEmpty())
            return;
        const bool isFunctionKey = e->key() >= Qt::Key_F1 && e->key() <= Qt::Key_F24;
        const bool hasStrongModifier = e->modifiers()
            & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
        if (!isFunctionKey && !hasStrongModifier) {
            // 无修饰单键（或仅 Shift）注册为全局热键会劫持全系统打字，拒绝并继续录制
            setText(QStringLiteral("需 Ctrl / Alt / Win 组合（F 键可单独使用），请重按…"));
            return;
        }
        QStringList parts;
        if (e->modifiers() & Qt::ControlModifier) parts << QStringLiteral("Ctrl");
        if (e->modifiers() & Qt::ShiftModifier)   parts << QStringLiteral("Shift");
        if (e->modifiers() & Qt::AltModifier)     parts << QStringLiteral("Alt");
        if (e->modifiers() & Qt::MetaModifier)    parts << QStringLiteral("Win");
        parts << k;
        const QString candidate = parts.join(QLatin1Char('+'));
        if (validator) {
            const QString error = validator(candidate);
            if (!error.isEmpty()) {
                setText(error + QStringLiteral("，请重按…"));
                return;
            }
        }
        m_value = candidate;
        refreshText();
        setListening(false);
    }

    void focusOutEvent(QFocusEvent* e) override
    {
        if (m_listening)
            setListening(false);
        QPushButton::focusOutEvent(e);
    }

private:
    void repolish()
    {
        if (QStyle* s = style()) {
            s->unpolish(this);
            s->polish(this);
        }
        update();
    }

    void setListening(bool on)
    {
        if (m_listening == on)
            return;
        m_listening = on;
        setProperty("listening", on);
        if (onListeningChanged)
            onListeningChanged(on);
        if (on) {
            setText(QStringLiteral("请按下快捷键…"));
            setFocus(Qt::OtherFocusReason);
            grabKeyboard();
        } else {
            releaseKeyboard();
            refreshText();
        }
        repolish();
    }

    void refreshText()
    {
        setText(m_value.isEmpty() ? QStringLiteral("未设置（点击录制）") : m_value);
    }

    bool m_listening = false;
    QString m_value;
};

void fillLangCombo(QComboBox* combo)
{
    for (const auto& [name, code] : Translator::languages())
        combo->addItem(name, code);
}

// 统一表单：左标签列固定宽、左对齐，字段列自动伸展，行距/缩进一致
UiStyle::FormGrid* makeForm(QWidget* parent)
{
    auto* form = new UiStyle::FormGrid(parent);
    return form;
}

// 在页面里追加一张白色圆角卡片（带小标题），返回卡片内容布局
QVBoxLayout* addSection(QVBoxLayout* pageLay, QWidget* page, const QString& title)
{
    auto* card = UiStyle::card(page);
    auto* body = new QVBoxLayout(card);
    body->setContentsMargins(16, 14, 16, 16);
    body->setSpacing(10);
    body->addWidget(UiStyle::section(title, card));
    pageLay->addWidget(card);
    return body;
}

// 精灵小头像（与小窗同图裁切头部，圆形遮罩）；资源缺失时回退应用图标
QPixmap spriteAvatar(int size)
{
    QPixmap sprite(QStringLiteral(":/sprite/sprite-idle.png"));
    if (sprite.isNull()) {
        const QString appDir = QCoreApplication::applicationDirPath();
        for (const QString& path : {appDir + QStringLiteral("/resources/sprite/sprite-idle.png"),
                                    appDir + QStringLiteral("/../resources/sprite/sprite-idle.png")})
            if (sprite.load(path))
                break;
    }
    QPixmap out(size * 2, size * 2);
    out.fill(Qt::transparent);
    QPainter painter(&out);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    QPainterPath clip;
    clip.addEllipse(out.rect());
    painter.setClipPath(clip);
    painter.fillRect(out.rect(), QColor(0xEA, 0xF2, 0xFE));
    if (!sprite.isNull()) {
        const qreal sx = sprite.width() / 1247.0;
        const qreal sy = sprite.height() / 1598.0;
        const QRect head(qRound(30 * sx), qRound(10 * sy), qRound(880 * sx), qRound(880 * sy));
        painter.drawPixmap(out.rect(), sprite, head.intersected(sprite.rect()));
    }
    painter.setClipping(false);
    painter.setPen(QPen(QColor(0xC9, 0xDD, 0xFB), 2.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawEllipse(out.rect().adjusted(1, 1, -1, -1));
    out.setDevicePixelRatio(2.0);
    return out;
}

// 只读状态行：左标签右值（与表单用同一标签列宽与字色），值可换行
QLabel* addStatusRow(QVBoxLayout* body, QWidget* page, const QString& label, const QString& value)
{
    auto* row = new QHBoxLayout;
    row->setSpacing(16);
    auto* name = new QLabel(label, page);
    name->setProperty("role", "formLabel");
    name->setFixedWidth(124);
    name->setWordWrap(true);
    auto* val = new QLabel(value, page);
    val->setProperty("role", "formValue");
    val->setWordWrap(true);
    val->setTextInteractionFlags(Qt::TextSelectableByMouse);
    row->addWidget(name, 0, Qt::AlignTop);
    row->addWidget(val, 1);
    body->addLayout(row);
    return val;
}

QString engineDisplayName(const QString& code, const QString& aiModel = QString())
{
    if (code == QLatin1String("local")) return QStringLiteral("本地混元 Hy-MT3（离线）");
    if (code == QLatin1String("ai"))
        return aiModel.trimmed().isEmpty()
                   ? QStringLiteral("AI 模型")
                   : QStringLiteral("AI 模型（%1）").arg(aiModel.trimmed());
    if (code == QLatin1String("google_free")) return QStringLiteral("Google 免费接口");
    if (code == QLatin1String("mymemory")) return QStringLiteral("MyMemory（在线）");
    return code;
}

// AI 状态行：0 普通进度、1 成功（绿）、2 失败（红），样式由全局 role=status 提供
void setAiStatus(QLabel* label, const QString& text, int kind)
{
    if (!label)
        return;
    label->setProperty("saved", kind == 1);
    UiStyle::setStatus(label, text, kind == 2);
}

// AI 协议默认 Base URL（协议切换且输入框仍为旧默认时自动换成新默认）
QString aiDefaultBaseUrl(const QString& protocol)
{
    if (protocol == QLatin1String("anthropic"))
        return QStringLiteral("https://api.anthropic.com");
    if (protocol == QLatin1String("gemini"))
        return QStringLiteral("https://generativelanguage.googleapis.com");
    return QStringLiteral("https://api.openai.com");
}

// OCR 模型目录探测：返回实际存在的目录（空 = 未找到），与 ocr.cpp 查找规则一致
QString ocrModelDir(const QString& tier)
{
    const QString appDir = QCoreApplication::applicationDirPath();
    QStringList names{QStringLiteral("ppocrv6-") + tier};
    if (tier == QLatin1String("small"))
        names << QStringLiteral("ppocrv6"); // 兼容旧目录布局
    for (const QString& base : {appDir + QStringLiteral("/models"),
                                appDir + QStringLiteral("/../models")})
        for (const QString& name : names) {
            const QString dir = QDir::cleanPath(base + QLatin1Char('/') + name);
            if (QFileInfo(dir).isDir())
                return dir;
        }
    return QString();
}

QString ocrTierName(const QString& tier)
{
    if (tier == QLatin1String("tiny")) return QStringLiteral("Tiny（最快）");
    if (tier == QLatin1String("medium")) return QStringLiteral("Medium（精度优先）");
    return QStringLiteral("Small（均衡，默认）");
}

QString pageDescription(const QString& title)
{
    if (title == QStringLiteral("常规"))
        return QStringLiteral("界面、启动与配置备份，所有更改自动保存并立即生效");
    if (title == QStringLiteral("快捷键"))
        return QStringLiteral("点击按键框后直接按下新的组合键，全局热键立即更新");
    if (title == QStringLiteral("OCR 识别"))
        return QStringLiteral("识别模型等级与精度、速度之间的取舍");
    if (title == QStringLiteral("翻译"))
        return QStringLiteral("翻译引擎、目标语言与 AI 模型连接");
    if (title == QStringLiteral("网络"))
        return QStringLiteral("代理设置与局域网共享服务");
    if (title == QStringLiteral("截图保存"))
        return QStringLiteral("保存位置、延时与截图后的自动动作");
    if (title == QStringLiteral("云同步"))
        return QStringLiteral("WebDAV 备份与多端历史、生词同步");
    return QString();
}

// 设置左侧导航条目（B 白导航）：图标 + 文字，激活态浅蓝胶囊蓝字蓝图标，
// 悬停带 160ms 缓动渐变，避免系统按钮的"WinForm"既视感。
class NavButton : public QPushButton
{
public:
    NavButton(const QString& iconName, const QString& text, QWidget* parent)
        : QPushButton(parent), m_iconName(iconName), m_text(text)
    {
        setObjectName(QStringLiteral("navItem"));
        setFixedHeight(44);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::TabFocus);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setAccessibleName(text);
        m_anim = new QVariantAnimation(this);
        m_anim->setDuration(160);
        m_anim->setEasingCurve(QEasingCurve::OutCubic);
        connect(m_anim, &QVariantAnimation::valueChanged, this,
                [this](const QVariant& v) { m_hover = v.toReal(); update(); });
    }

    void setActive(bool on)
    {
        if (m_active == on)
            return;
        m_active = on;
        update();
    }

    QSize sizeHint() const override { return QSize(184, 44); }

protected:
    void enterEvent(QEnterEvent* event) override
    {
        animateTo(1.0);
        QPushButton::enterEvent(event);
    }
    void leaveEvent(QEvent* event) override
    {
        animateTo(0.0);
        QPushButton::leaveEvent(event);
    }
    void paintEvent(QPaintEvent*) override
    {
        // B 白导航：激活为浅蓝胶囊（默认 #EAF2FE）+ 蓝字蓝图标，随强调色预设派生；
        // 悬停中性浅灰，图标裸排不套胶囊
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QColor acc = UiStyle::accentColor();
        const QRectF r = QRectF(rect()).adjusted(0.5, 1.5, -0.5, -1.5);
        if (m_active) {
            p.setPen(Qt::NoPen);
            p.setBrush(mix(QColor(Qt::white), acc, 0.10));
            p.drawRoundedRect(r, 10, 10);
        } else if (m_hover > 0.001) {
            p.setPen(Qt::NoPen);
            p.setBrush(mix(QColor(Qt::white), QColor(0xEE, 0xF0, 0xF3), m_hover));
            p.drawRoundedRect(r, 10, 10);
        }
        if (hasFocus() && !m_active) {
            QColor fc = acc;
            fc.setAlpha(110);
            p.setPen(QPen(fc, 1.0));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(r.adjusted(1, 1, -1, -1), 9, 9);
        }
        const QColor iconColor = m_active ? acc : QColor(0x7A, 0x82, 0x8F);
        const QPixmap pm = UiStyle::lineIcon(m_iconName, iconColor, 18).pixmap(18, 18);
        p.drawPixmap(QPointF(r.left() + 14, r.center().y() - 9), pm);
        QFont f = font();
        f.setPixelSize(13);
        f.setWeight(m_active ? QFont::DemiBold : QFont::Medium);
        p.setFont(f);
        p.setPen(m_active ? acc.darker(112) : QColor(0x3D, 0x45, 0x52));
        p.drawText(QRectF(r.left() + 44, r.top(), r.width() - 56, r.height()),
                   Qt::AlignVCenter | Qt::AlignLeft, m_text);
    }
private:
    static QColor mix(const QColor& a, const QColor& b, qreal t)
    {
        t = qBound(0.0, t, 1.0);
        return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t,
                                a.greenF() + (b.greenF() - a.greenF()) * t,
                                a.blueF() + (b.blueF() - a.blueF()) * t);
    }
    void animateTo(qreal target)
    {
        m_anim->stop();
        m_anim->setStartValue(m_hover);
        m_anim->setEndValue(target);
        m_anim->start();
    }

    QString m_iconName;
    QString m_text;
    qreal m_hover = 0.0;
    bool m_active = false;
    QVariantAnimation* m_anim = nullptr;
};

// 折叠分区标题：左侧强调色竖条 + 标题 + 可选摘要 + 旋转箭头，
// 悬停/展开均带短缓动，替代平铺的说明卡片。
class DisclosureHeader : public QPushButton
{
public:
    DisclosureHeader(const QString& title, bool expanded, QWidget* parent = nullptr)
        : QPushButton(parent), m_title(title), m_expanded(expanded)
        , m_chevron(expanded ? 1.0 : 0.0)
    {
        setCursor(Qt::PointingHandCursor);
        setFixedHeight(46);
        setFocusPolicy(Qt::StrongFocus);
        setAccessibleName(title);
        setToolTip(expanded ? QStringLiteral("点击折叠") : QStringLiteral("点击展开"));
        m_hoverAnim = new QVariantAnimation(this);
        m_hoverAnim->setDuration(140);
        m_hoverAnim->setEasingCurve(QEasingCurve::OutCubic);
        connect(m_hoverAnim, &QVariantAnimation::valueChanged, this,
                [this](const QVariant& v) { m_hover = v.toReal(); update(); });
        m_chevronAnim = new QVariantAnimation(this);
        m_chevronAnim->setDuration(180);
        m_chevronAnim->setEasingCurve(QEasingCurve::OutCubic);
        connect(m_chevronAnim, &QVariantAnimation::valueChanged, this,
                [this](const QVariant& v) { m_chevron = v.toReal(); update(); });
    }

    void setExpanded(bool on, bool animate)
    {
        m_expanded = on;
        setToolTip(on ? QStringLiteral("点击折叠") : QStringLiteral("点击展开"));
        m_chevronAnim->stop();
        if (!animate) {
            m_chevron = on ? 1.0 : 0.0;
            update();
            return;
        }
        m_chevronAnim->setStartValue(m_chevron);
        m_chevronAnim->setEndValue(on ? 1.0 : 0.0);
        m_chevronAnim->start();
    }

    void setSummary(const QString& text)
    {
        m_summary = text;
        update();
    }

protected:
    void enterEvent(QEnterEvent* e) override
    {
        animateHover(1.0);
        QPushButton::enterEvent(e);
    }
    void leaveEvent(QEvent* e) override
    {
        animateHover(0.0);
        QPushButton::leaveEvent(e);
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QColor acc = UiStyle::accentColor();
        const QRectF r = QRectF(rect()).adjusted(6, 5, -6, -5);
        if (m_hover > 0.001) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0xF1, 0xF3, 0xF6));
            p.drawRoundedRect(r, 9, 9);
        }
        if (hasFocus()) {
            QColor fc = acc;
            fc.setAlpha(110);
            p.setPen(QPen(fc, 1.0));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(r, 9, 9);
        }
        // 左侧小圆点：展开为强调色，折叠为浅灰
        p.setPen(Qt::NoPen);
        p.setBrush(m_expanded ? acc : QColor(0xD5, 0xDA, 0xE1));
        p.drawEllipse(QPointF(16, height() / 2.0), 3.0, 3.0);
        // 标题
        QFont f = font();
        f.setPixelSize(14);
        f.setWeight(QFont::DemiBold);
        p.setFont(f);
        p.setPen(QColor(0x1A, 0x1E, 0x28));
        const int titleX = 27;
        const int titleW = QFontMetrics(f).horizontalAdvance(m_title);
        p.drawText(QRectF(titleX, 0, width() - titleX - 40, height()),
                   Qt::AlignVCenter | Qt::AlignLeft, m_title);
        // 摘要（未展开时提示里面有什么）：紧跟标题实际宽度之后，超宽省略不截断标题
        if (!m_summary.isEmpty()) {
            QFont sf = font();
            sf.setPixelSize(11);
            p.setFont(sf);
            p.setPen(QColor(0x98, 0xA1, 0xAD));
            const int sumX = titleX + titleW + 12;
            const int sumW = width() - sumX - 40;
            if (sumW > 40)
                p.drawText(QRectF(sumX, 0, sumW, height()),
                           Qt::AlignVCenter | Qt::AlignRight,
                           QFontMetrics(sf).elidedText(m_summary, Qt::ElideRight, sumW));
        }
        // 箭头：折叠向右，展开向下，绕中心旋转
        p.save();
        p.translate(width() - 20.0, height() / 2.0);
        p.rotate(90.0 * m_chevron);
        QPen pen(QColor(0x98, 0xA1, 0xAD), 1.7);
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        QPainterPath path;
        path.moveTo(-3.0, -4.2);
        path.lineTo(1.0, 0.0);
        path.lineTo(-3.0, 4.2);
        p.drawPath(path);
        p.restore();
    }

private:
    void animateHover(qreal target)
    {
        m_hoverAnim->stop();
        m_hoverAnim->setStartValue(m_hover);
        m_hoverAnim->setEndValue(target);
        m_hoverAnim->start();
    }
    QString m_title;
    QString m_summary;
    bool m_expanded = false;
    qreal m_hover = 0.0;
    qreal m_chevron = 0.0;
    QVariantAnimation* m_hoverAnim = nullptr;
    QVariantAnimation* m_chevronAnim = nullptr;
};

// 可折叠卡片：收起时只显示标题行，展开时高度缓动展开；用于放置高级/辅助信息，
// 让每页先呈现主操作区，不被大段说明与次要选项淹没。
class CollapsibleCard : public QFrame
{
public:
    CollapsibleCard(QWidget* parent, const QString& title, bool expanded = false,
                    const QString& summary = QString())
        : QFrame(parent)
    {
        setObjectName(QStringLiteral("card"));
        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(4, 2, 4, 4);
        root->setSpacing(0);
        m_header = new DisclosureHeader(title, expanded, this);
        if (!summary.isEmpty())
            m_header->setSummary(summary);
        root->addWidget(m_header);
        m_body = new QWidget(this);
        auto* bl = new QVBoxLayout(m_body);
        bl->setContentsMargins(16, 2, 16, 14);
        bl->setSpacing(10);
        root->addWidget(m_body);
        m_expanded = expanded;
        if (!expanded)
            m_body->hide();
        m_anim = new QPropertyAnimation(m_body, "maximumHeight", this);
        m_anim->setDuration(190);
        m_anim->setEasingCurve(QEasingCurve::OutCubic);
        connect(m_anim, &QPropertyAnimation::finished, this, [this] {
            if (m_expanded) {
                m_body->setMaximumHeight(QWIDGETSIZE_MAX);
            } else {
                m_body->setMaximumHeight(0);
                m_body->hide();
            }
        });
        connect(m_header, &QPushButton::clicked, this,
                [this] { setExpanded(!m_expanded, true); });
    }

    QVBoxLayout* body() const { return static_cast<QVBoxLayout*>(m_body->layout()); }
    QWidget* bodyWidget() const { return m_body; }
    bool isExpanded() const { return m_expanded; }
    void setSummary(const QString& text) { m_header->setSummary(text); }

    void setExpanded(bool on, bool animate = true)
    {
        if (m_expanded == on && (m_anim->state() != QAbstractAnimation::Running)) {
            if (on && !m_body->isVisible()) {
                m_body->show();
                m_body->setMaximumHeight(QWIDGETSIZE_MAX);
            }
            return;
        }
        m_expanded = on;
        m_header->setExpanded(on, animate);
        m_anim->stop();
        if (!animate) {
            m_body->setVisible(on);
            m_body->setMaximumHeight(on ? QWIDGETSIZE_MAX : 0);
            return;
        }
        if (on) {
            m_body->show();
            m_body->setMaximumHeight(0);
            if (m_body->layout())
                m_body->layout()->activate();
            int target = m_body->sizeHint().height();
            if (target <= 0)
                target = m_body->minimumSizeHint().height();
            m_anim->setStartValue(0);
            m_anim->setEndValue(qMax(1, target));
        } else {
            m_anim->setStartValue(qMax(0, m_body->height()));
            m_anim->setEndValue(0);
        }
        m_anim->start();
    }

private:
    DisclosureHeader* m_header = nullptr;
    QWidget* m_body = nullptr;
    QPropertyAnimation* m_anim = nullptr;
    bool m_expanded = false;
};

} // namespace

SettingsDialog::SettingsDialog(AppSettings* settings, QWidget* parent)
    : QDialog(parent)
    , m_settings(settings)
    , m_initial(*settings)
{
    setProperty("appWindow", true);
    setWindowTitle(QStringLiteral("SnapTrans 设置"));
    // 小屏/高 DPI 钳制：不超过屏幕可用区域，页面可滚动
    QRect avail(0, 0, 900, 680);
    if (QScreen* screen = QGuiApplication::primaryScreen())
        avail = screen->availableGeometry();
    setMinimumSize(qMin(800, avail.width()), qMin(620, avail.height()));
    resize(qMin(940, avail.width()), qMin(720, avail.height()));

    // 自动保存防抖：连续改动合并为一次落盘
    m_saveTimer = new QTimer(this);
    m_saveTimer->setSingleShot(true);
    m_saveTimer->setInterval(500);
    connect(m_saveTimer, &QTimer::timeout, this, [this] { commitSave(); });
    // 「已保存」小字短暂显示后清除（错误提示不自动清除）
    m_statusTimer = new QTimer(this);
    m_statusTimer->setSingleShot(true);
    m_statusTimer->setInterval(2000);
    connect(m_statusTimer, &QTimer::timeout, this, [this] {
        for (QLabel* label : m_pageStatus)
            if (label->property("transient").toBool())
                label->clear();
    });

    // ---------------- 无边框圆角外壳 + 自定义标题栏 ----------------
    auto* shell = new UiStyle::WindowShell(this, QStringLiteral("SnapTrans 设置"),
                                          QStringLiteral("自动保存 · 更改即时生效"));
    auto* content = new QWidget(shell);
    content->setObjectName(QStringLiteral("settingsContent"));
    shell->body()->addWidget(content);
    auto* root = new QVBoxLayout(content);
    root->setContentsMargins(16, 4, 16, 16);
    root->setSpacing(12);

    // ---------------- 左侧导航 + 内容区 ----------------
    auto* bodyRow = new QHBoxLayout;
    bodyRow->setSpacing(16);

    auto* nav = new QFrame(content);
    nav->setObjectName(QStringLiteral("settingsNav"));
    nav->setFixedWidth(208);
    auto* navLay = new QVBoxLayout(nav);
    navLay->setContentsMargins(12, 14, 12, 12);
    navLay->setSpacing(4);
    const struct { const char* title; const char* icon; } kNavItems[] = {
        {"常规", "settings"}, {"快捷键", "keyboard"}, {"OCR 识别", "scan"},
        {"翻译", "translate"}, {"网络", "network"}, {"截图保存", "camera"},
        {"云同步", "sync"},
    };
    for (int i = 0; i < 7; ++i) {
        auto* btn = new NavButton(QString::fromUtf8(kNavItems[i].icon),
                                  QString::fromUtf8(kNavItems[i].title), nav);
        connect(btn, &QPushButton::clicked, this, [this, i] { showPage(i); });
        navLay->addWidget(btn);
        m_navBtns.append(btn);
    }
    navLay->addStretch(1);
    auto* hintCard = new QFrame(nav);
    hintCard->setObjectName(QStringLiteral("navHintCard"));
    auto* hcl = new QVBoxLayout(hintCard);
    hcl->setContentsMargins(12, 12, 12, 12);
    hcl->setSpacing(8);
    const QString version = QCoreApplication::applicationVersion();
    hcl->addWidget(UiStyle::badge(
                       version.isEmpty() ? QStringLiteral("v1.0.0")
                                         : QStringLiteral("v") + version, hintCard),
                   0, Qt::AlignLeft);
    auto* navHint = UiStyle::hint(
        QStringLiteral("精灵小窗与截图工具栏共用这里的引擎与模型设置。"), hintCard);
    navHint->setWordWrap(true);
    hcl->addWidget(navHint);
    navLay->addWidget(hintCard);
    bodyRow->addWidget(nav);

    m_pages = new QStackedWidget(content);
    m_pages->setObjectName(QStringLiteral("settingsPages"));
    bodyRow->addWidget(m_pages, 1);
    root->addLayout(bodyRow, 1);

    buildGeneralTab();
    buildHotkeyTab();
    buildOcrTab();
    buildTranslateTab();
    buildNetworkTab();
    buildSaveTab();
    buildCloudTab();

    for (QComboBox* combo : findChildren<QComboBox*>())
        combo->setMinimumWidth(300);
    showPage(0);
}

SettingsDialog::~SettingsDialog()
{
    if (m_recording)
        emit hotkeyRecordingChanged(false);
}

void SettingsDialog::addPage(QWidget* page, const QString& title, const QString& iconName)
{
    if (auto* pageLay = qobject_cast<QVBoxLayout*>(page->layout()))
        pageLay->setContentsMargins(0, 0, 0, 0);

    // 页面容器：顶部统一的页头（强调色图标块 + 22px 页题 + 一句说明），下方为页面内容
    auto* host = new QWidget(this);
    host->setObjectName(QStringLiteral("pageHost"));
    auto* hostLay = new QVBoxLayout(host);
    hostLay->setContentsMargins(0, 0, 0, 0);
    hostLay->setSpacing(12);

    auto* hero = new QHBoxLayout;
    hero->setSpacing(12);
    auto* tile = new QLabel(host);
    tile->setObjectName(QStringLiteral("pageIconTile"));
    tile->setFixedSize(44, 44);
    tile->setAlignment(Qt::AlignCenter);
    tile->setPixmap(UiStyle::lineIcon(iconName, QColor(Qt::white), 22).pixmap(22, 22));
    hero->addWidget(tile, 0, Qt::AlignVCenter);
    auto* texts = new QVBoxLayout;
    texts->setSpacing(2);
    auto* t = new QLabel(title, host);
    t->setProperty("role", "pageTitle");
    auto* d = new QLabel(pageDescription(title), host);
    d->setProperty("role", "pageDesc");
    d->setWordWrap(true);
    texts->addWidget(t);
    texts->addWidget(d);
    hero->addLayout(texts, 1);
    hostLay->addLayout(hero);
    hostLay->addWidget(page, 1);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet(QStringLiteral("QScrollArea { background:transparent; border:none; }"));
    // 注意：viewport 上用 ID 选择器只透明它自己，避免无选择器样式把页内卡片/图标底色一并冲掉
    scroll->viewport()->setObjectName(QStringLiteral("settingsViewport"));
    scroll->viewport()->setStyleSheet(
        QStringLiteral("QWidget#settingsViewport { background:transparent; }"));
    scroll->setWidget(host);
    m_pages->addWidget(scroll);
}

void SettingsDialog::showPage(int index)
{
    if (index < 0 || index >= m_pages->count())
        return;
    const bool changed = index != m_pages->currentIndex();
    m_pages->setCurrentIndex(index);
    for (int i = 0; i < m_navBtns.size(); ++i)
        static_cast<NavButton*>(m_navBtns.at(i))->setActive(i == index);
    if (!changed)
        return;
    // 切页淡入（170ms），避免生硬跳变
    QWidget* w = m_pages->currentWidget();
    if (!w)
        return;
    auto* eff = new QGraphicsOpacityEffect(w);
    eff->setOpacity(0.0);
    w->setGraphicsEffect(eff);
    auto* anim = new QPropertyAnimation(eff, "opacity", w);
    anim->setDuration(200);
    anim->setStartValue(0.0);
    anim->setEndValue(1.0);
    anim->setEasingCurve(QEasingCurve::OutCubic);
    connect(anim, &QPropertyAnimation::finished, w, [w, eff] {
        QTimer::singleShot(0, w, [w, eff] {
            if (w->graphicsEffect() == eff)
                w->setGraphicsEffect(nullptr);
        });
    });
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

// 每页顶部状态/错误标签：预留一行高度，成功绿字短暂显示、校验失败红字常驻到下次成功
void SettingsDialog::addPageStatus(QVBoxLayout* pageLay, QWidget* page)
{
    auto* label = new QLabel(page);
    label->setWordWrap(true);
    label->setMinimumHeight(16);
    label->setProperty("role", "status");
    pageLay->addWidget(label);
    m_pageStatus.append(label); // 构建顺序与页面下标一致
}

void SettingsDialog::showStatus(int pageIndex, const QString& text, bool isError)
{
    if (pageIndex < 0 || pageIndex >= m_pageStatus.size())
        return;
    QLabel* label = m_pageStatus.at(pageIndex);
    label->setProperty("saved", !isError);
    UiStyle::setStatus(label, text, isError);
    label->setProperty("transient", !isError);
    if (!isError)
        m_statusTimer->start();
}

void SettingsDialog::scheduleSave()
{
    m_saveTimer->start(); // 防抖 500ms：连续改动只落盘一次
}

bool SettingsDialog::flushSave()
{
    m_saveTimer->stop();
    if (!isDirty())
        return true;
    return commitSave();
}

void SettingsDialog::closeEvent(QCloseEvent* event)
{
    flushSave(); // 已自动保存；关窗前把防抖窗口内的改动也落盘
    // 以 Accepted 关闭，复用总控 finished(Accepted) -> reloadSettings 的全量重载路径
    setResult(QDialog::Accepted);
    QDialog::closeEvent(event);
}

void SettingsDialog::reject()
{
    flushSave();
    accept(); // 同 closeEvent：不丢改动且触发总控重载
}

// ---------------------------------------------------------------- 常规
void SettingsDialog::buildGeneralTab()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(2, 2, 6, 2);
    lay->setSpacing(12);
    addPageStatus(lay, page);

    // 主操作区：界面、启动与精灵显隐
    {
        QVBoxLayout* body = addSection(lay, page, QStringLiteral("界面与启动"));
        auto* grid = new UiStyle::FormGrid(page);
        body->addWidget(grid);

        m_language = new QComboBox(grid);
        m_language->addItem(QStringLiteral("跟随系统"), QStringLiteral("system"));
        m_language->addItem(QStringLiteral("简体中文"), QStringLiteral("zh"));
        m_language->addItem(QStringLiteral("English"), QStringLiteral("en"));
        if (int i = m_language->findData(m_settings->language); i >= 0)
            m_language->setCurrentIndex(i);
        grid->addRow(QStringLiteral("显示语言"), m_language,
                     QStringLiteral("应用界面目前为中文；系统文件对话框语言随此项切换"));

        m_autoStart = new QComboBox(grid);
        m_autoStart->addItem(QStringLiteral("不开机启动"), QStringLiteral("off"));
#if defined(Q_OS_WIN)
        m_autoStart->addItem(QStringLiteral("开机启动（当前用户，注册表）"), QStringLiteral("user"));
        m_autoStart->addItem(QStringLiteral("开机启动（管理员权限，计划任务）"), QStringLiteral("admin"));
#elif defined(Q_OS_MACOS)
        m_autoStart->addItem(QStringLiteral("登录时启动（LaunchAgent）"), QStringLiteral("user"));
#else
        m_autoStart->addItem(QStringLiteral("登录时启动（autostart）"), QStringLiteral("user"));
#endif
        if (int i = m_autoStart->findData(m_settings->autoStart); i >= 0) {
            m_autoStart->setCurrentIndex(i);
        } else {
            // 非法/当前平台不支持的现值：保留为一项，避免保存时被静默改掉并删自启
            m_autoStart->addItem(
                QStringLiteral("当前配置值“%1”（无效或本平台不支持，不改动将保留）")
                    .arg(m_settings->autoStart),
                m_settings->autoStart);
            m_autoStart->setCurrentIndex(m_autoStart->count() - 1);
        }
#if defined(Q_OS_WIN)
        grid->addRow(QStringLiteral("开机自启动"), m_autoStart,
                     QStringLiteral("管理员模式通过计划任务实现，登录时以最高权限运行、不再弹 UAC（创建时可能弹一次）；也才能截取管理员窗口"));
#else
        grid->addRow(QStringLiteral("开机自启动"), m_autoStart);
#endif

        // 强调色主题：与其他下拉框同列对齐，选中后全局即时生效
        m_accentCombo = new QComboBox(grid);
        const std::pair<const char*, const char*> accents[] = {
            {"teal", "蓝色（默认）"}, {"indigo", "靛蓝"}, {"violet", "紫罗兰"},
            {"green", "松绿"}, {"graphite", "石墨"},
        };
        for (const auto& [key, label] : accents)
            m_accentCombo->addItem(QString::fromUtf8(label), QString::fromLatin1(key));
        if (int i = m_accentCombo->findData(m_settings->accent); i >= 0)
            m_accentCombo->setCurrentIndex(i);
        grid->addRow(QStringLiteral("强调色"), m_accentCombo,
                     QStringLiteral("按钮、标签、勾选框与自绘控件的主色，切换后所有窗口立即跟随"));

        body->addSpacing(4);
        m_desktopSprite = new QCheckBox(
            QStringLiteral("显示桌面精灵（右下角悬浮小助手）"), page);
        m_desktopSprite->setChecked(m_settings->desktopSprite);
        m_desktopSprite->setToolTip(QStringLiteral(
            "桌面精灵常驻屏幕右下角，可拖动；左键单击打开小窗，右键可隐藏或退出。\n"
            "关闭后，截图工具栏的 OCR / 截图翻译会改用独立结果窗口。"));
        body->addWidget(m_desktopSprite);
        body->addWidget(UiStyle::hint(
            QStringLiteral("桌面精灵常驻右下角、可拖动；小窗支持 OCR 剪贴板图片、截图 OCR / 翻译结果直接显示，以及文字翻译。"),
            page));

        // 截图时隐藏自有窗口
        m_hideOnCapture = new QCheckBox(
            QStringLiteral("截图时自动隐藏桌面精灵与贴图"), page);
        m_hideOnCapture->setToolTip(QStringLiteral("框选截图期间隐藏精灵与贴图，截完自动恢复"));
        m_hideOnCapture->setChecked(m_settings->hideWindowsOnCapture);
        body->addWidget(m_hideOnCapture);
    }

    // 主操作区：配置备份
    {
        QVBoxLayout* body = addSection(lay, page, QStringLiteral("配置备份"));
        m_autoBackup = new QCheckBox(QStringLiteral("退出时自动备份配置（保留最近 10 份）"), page);
        m_autoBackup->setToolTip(QStringLiteral("备份含 AI 模型 API 密钥（明文），请勿分享 backups/ 里的文件"));
        m_autoBackup->setChecked(m_settings->autoBackupConfig);
        body->addWidget(m_autoBackup);

        auto* btnRow = new QHBoxLayout;
        btnRow->setSpacing(8);
        m_backupNow = new QPushButton(UiStyle::lineIcon(QStringLiteral("backup")),
                                      QStringLiteral("立即备份配置"), page);
        auto* openBackups = new QPushButton(UiStyle::lineIcon(QStringLiteral("folder")),
                                            QStringLiteral("打开备份目录"), page);
        btnRow->addWidget(m_backupNow);
        btnRow->addWidget(openBackups);
#if defined(Q_OS_WIN)
        auto* restartAdmin = new QPushButton(UiStyle::lineIcon(QStringLiteral("shield")),
                                             QStringLiteral("以管理员身份重启"), page);
        restartAdmin->setToolTip(QStringLiteral("以管理员权限重新启动 SnapTrans（当前程序将退出）"));
        btnRow->addWidget(restartAdmin);
        connect(restartAdmin, &QPushButton::clicked, this, [this] {
            if (!flushSave()) {
                QMessageBox::warning(this, QStringLiteral("以管理员身份重启"),
                                     QStringLiteral("设置写入失败，已取消重启（详见页面顶部提示）。"));
                return;
            }
            QString error;
            if (SystemOptions::restartAsAdmin(QCoreApplication::applicationFilePath(), &error)) {
                QApplication::quit(); // 新进程已启动并会等待本进程释放单实例通道
            } else {
                QMessageBox::warning(this, QStringLiteral("以管理员身份重启"), error);
            }
        });
#endif
        btnRow->addStretch(1);
        body->addLayout(btnRow);

        connect(m_backupNow, &QPushButton::clicked, this, [this] {
            flushSave(); // 备份包含最新自动保存的设置
            const QString p = SystemOptions::backupConfig(m_settings->configPath());
            QMessageBox::information(
                this, QStringLiteral("备份"),
                p.isEmpty() ? QStringLiteral("备份失败")
                            : QStringLiteral("已备份到：\n%1\n\n注意：备份含 AI 模型 API 密钥"
                                             "（明文），请勿分享该文件。")
                                  .arg(p));
        });
        connect(openBackups, &QPushButton::clicked, this, [this] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(
                SystemOptions::backupsDir(m_settings->configPath())));
        });
    }

    // 辅助信息：当前状态折叠，避免只读信息占据主要操作区
    {
        auto* statusCard = new CollapsibleCard(page, QStringLiteral("当前状态"), false,
                                               QStringLiteral("版本 · 模型 · 配置文件"));
        QVBoxLayout* sb = statusCard->body();
        const QString version = QCoreApplication::applicationVersion();
        addStatusRow(sb, page, QStringLiteral("版本"),
                     version.isEmpty() ? QStringLiteral("1.0.0") : version);
        m_statusOcr = addStatusRow(sb, page, QStringLiteral("OCR 模型"),
                     m_settings->ocrModel == QLatin1String("tiny") ? QStringLiteral("Tiny（最快）")
                     : m_settings->ocrModel == QLatin1String("medium") ? QStringLiteral("Medium（精度优先）")
                                                                        : QStringLiteral("Small（均衡，默认）"));
        m_statusEngine = addStatusRow(sb, page, QStringLiteral("翻译引擎"),
                                      engineDisplayName(m_settings->translator, m_settings->aiModel));
        addStatusRow(sb, page, QStringLiteral("配置文件"),
                     QDir::toNativeSeparators(m_settings->configPath()));
        lay->addWidget(statusCard);
    }

    connect(m_language, &QComboBox::currentIndexChanged, this,
            [this] { scheduleSave(); });
    connect(m_autoStart, &QComboBox::currentIndexChanged, this,
            [this] { scheduleSave(); });
    connect(m_desktopSprite, &QCheckBox::toggled, this,
            [this] { scheduleSave(); });
    connect(m_accentCombo, &QComboBox::currentIndexChanged, this,
            [this] { scheduleSave(); });
    connect(m_hideOnCapture, &QCheckBox::toggled, this,
            [this] { scheduleSave(); });
    connect(m_autoBackup, &QCheckBox::toggled, this,
            [this] { scheduleSave(); });
    lay->addStretch(1);

    addPage(page, QStringLiteral("常规"), QStringLiteral("settings"));
}

// ---------------------------------------------------------------- 快捷键
void SettingsDialog::buildHotkeyTab()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(2, 2, 6, 2);
    lay->setSpacing(12);
    addPageStatus(lay, page);

    QVBoxLayout* body = addSection(lay, page, QStringLiteral("全局热键"));
    auto* form = makeForm(page);
    m_snipKeyBtn = new KeyCaptureButton(m_settings->hotkeySnip, page);
    m_textKeyBtn = new KeyCaptureButton(m_settings->hotkeyTextTrans, page);
    m_ocrKeyBtn = new KeyCaptureButton(m_settings->hotkeyOcrClipboard, page);
    m_pinKeyBtn = new KeyCaptureButton(m_settings->hotkeyPinClipboard, page);
    form->addRow(QStringLiteral("截图"), m_snipKeyBtn,
                 QStringLiteral("框选截图，工具栏可继续标注、贴图、OCR 或翻译"));
    form->addRow(QStringLiteral("文字翻译窗口"), m_textKeyBtn);
    form->addRow(QStringLiteral("OCR 提取剪贴板图片"), m_ocrKeyBtn);
    form->addRow(QStringLiteral("剪贴板贴图"), m_pinKeyBtn);
    body->addWidget(form);

    const QList<QPair<QString, KeyCaptureButton*>> keyButtons = {
        {QStringLiteral("截图"), static_cast<KeyCaptureButton*>(m_snipKeyBtn)},
        {QStringLiteral("文字翻译窗口"), static_cast<KeyCaptureButton*>(m_textKeyBtn)},
        {QStringLiteral("OCR 提取剪贴板图片"), static_cast<KeyCaptureButton*>(m_ocrKeyBtn)},
        {QStringLiteral("剪贴板贴图"), static_cast<KeyCaptureButton*>(m_pinKeyBtn)},
    };
    for (const auto& [name, btn] : keyButtons) {
        btn->onListeningChanged = [this](bool on) {
            m_recording = on;
            if (!on)
                flushSave(); // 先落盘更新 m_settings，总控恢复热键时注册的才是新组合
            emit hotkeyRecordingChanged(on);
        };
        btn->validator = [keyButtons, btn](const QString& candidate) {
            for (const auto& [otherName, other] : keyButtons) {
                if (other != btn
                    && other->value().compare(candidate, Qt::CaseInsensitive) == 0)
                    return QStringLiteral("与“%1”热键重复").arg(otherName);
            }
            return QString();
        };
    }

    auto* row = new QHBoxLayout;
    auto* resetBtn = UiStyle::ghostButton(QStringLiteral("恢复默认快捷键"), page);
    resetBtn->setToolTip(QStringLiteral("截图 Ctrl+Alt+A · 翻译 Ctrl+Alt+T · OCR Ctrl+Alt+O · 贴图 Ctrl+Alt+P"));
    row->addWidget(resetBtn);
    row->addStretch(1);
    body->addLayout(row);
    connect(resetBtn, &QPushButton::clicked, this, [this] {
        static_cast<KeyCaptureButton*>(m_snipKeyBtn)->setValue(QStringLiteral("Ctrl+Alt+A"));
        static_cast<KeyCaptureButton*>(m_textKeyBtn)->setValue(QStringLiteral("Ctrl+Alt+T"));
        static_cast<KeyCaptureButton*>(m_ocrKeyBtn)->setValue(QStringLiteral("Ctrl+Alt+O"));
        static_cast<KeyCaptureButton*>(m_pinKeyBtn)->setValue(QStringLiteral("Ctrl+Alt+P"));
        flushSave();
        emit hotkeyRecordingChanged(false); // 复用总控的热键恢复路径，立即按新组合重新注册
    });

    {
        // 辅助说明：折叠收起，主区只留热键录制与恢复默认
        auto* tipCard = new CollapsibleCard(page, QStringLiteral("录制说明"), true,
                                            QStringLiteral("按键规则 · 冲突处理"));
        QVBoxLayout* tipBody = tipCard->body();
        QLabel* tip = UiStyle::hint(QStringLiteral(
            "• 点击按钮后按下组合键即完成录制；Backspace 清除（禁用该热键），Esc 取消。\n"
            "• 无修饰单键会被拒绝（F 键除外），避免劫持全系统打字；四项热键不能重复。\n"
            "• 录制期间全局热键自动暂停，录完恢复。\n"
            "• 与 Snipaste 共存时请避开其占用的 F1 / F3。\n"
            "• 录制完成即自动保存并重新注册；某个热键不生效，通常是被其它程序占用，换一组组合即可。"), page);
        tip->setWordWrap(true);
        tipBody->addWidget(tip);
        lay->addWidget(tipCard);
    }
    lay->addStretch(1);
    addPage(page, QStringLiteral("快捷键"), QStringLiteral("keyboard"));
}

// ---------------------------------------------------------------- OCR
void SettingsDialog::buildOcrTab()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(2, 2, 6, 2);
    lay->setSpacing(12);
    addPageStatus(lay, page);

    {
        QVBoxLayout* body = addSection(lay, page, QStringLiteral("OCR 识别模型（PP-OCRv6）"));
        auto* form = makeForm(page);

        m_ocrModel = new QComboBox(form);
        m_ocrModel->addItem(QStringLiteral("Tiny · 最快、体积最小（约 7 MB）"), QStringLiteral("tiny"));
        m_ocrModel->addItem(QStringLiteral("Small · 均衡，默认推荐（约 32 MB）"), QStringLiteral("small"));
        m_ocrModel->addItem(QStringLiteral("Medium · 精度优先、较慢（约 140 MB）"), QStringLiteral("medium"));
        if (int i = m_ocrModel->findData(m_settings->ocrModel); i >= 0)
            m_ocrModel->setCurrentIndex(i);
        m_ocrModel->setToolTip(QStringLiteral("三档均为本地离线模型，中英文共用"));
        form->addRow(QStringLiteral("模型等级"), m_ocrModel,
                     QStringLiteral("修改后自动保存并立即生效，下一次 OCR 自动重新加载，无需重启"));
        body->addWidget(form);
    }

    {
        // 当前状态：真实探测三档模型目录是否就绪，切换等级即时更新当前行
        QVBoxLayout* body = addSection(lay, page, QStringLiteral("当前状态"));
        QLabel* current = addStatusRow(
            body, page, QStringLiteral("当前模型"),
            QStringLiteral("PP-OCRv6 %1 · 本地离线，中英文共用")
                .arg(ocrTierName(m_settings->ocrModel)));
        for (const QString& tier : {QStringLiteral("tiny"), QStringLiteral("small"),
                                    QStringLiteral("medium")}) {
            const QString dir = ocrModelDir(tier);
            addStatusRow(body, page, ocrTierName(tier),
                         dir.isEmpty()
                             ? QStringLiteral("未找到模型目录 models/ppocrv6-%1，选此档将无法识别")
                                   .arg(tier)
                             : QStringLiteral("已就绪 · %1")
                                   .arg(QDir::toNativeSeparators(dir)));
        }
        connect(m_ocrModel, &QComboBox::currentIndexChanged, this,
                [this, current] {
                    current->setText(QStringLiteral("PP-OCRv6 %1 · 本地离线，中英文共用"
                                                    "（下一次识别自动加载）")
                                         .arg(ocrTierName(
                                             m_ocrModel->currentData().toString())));
                    scheduleSave();
                });
        auto* btnRow = new QHBoxLayout;
        btnRow->setSpacing(8);
        auto* openModels = new QPushButton(UiStyle::lineIcon(QStringLiteral("folder")),
                                           QStringLiteral("打开模型目录"), page);
        connect(openModels, &QPushButton::clicked, this, [] {
            const QString appDir = QCoreApplication::applicationDirPath();
            const QString dir = QFileInfo(appDir + QStringLiteral("/models")).isDir()
                                    ? appDir + QStringLiteral("/models")
                                    : appDir;
            QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
        });
        auto* gotoHotkey = UiStyle::ghostButton(QStringLiteral("去设置 OCR 快捷键"), page);
        connect(gotoHotkey, &QPushButton::clicked, this, [this] { showPage(1); });
        btnRow->addWidget(openModels);
        btnRow->addWidget(gotoHotkey);
        btnRow->addStretch(1);
        body->addLayout(btnRow);
    }

    {
        // 三档差异与使用入口：展开填实页面，不再留大片空白
        auto* tipCard = new CollapsibleCard(page, QStringLiteral("三档怎么选"), true,
                                            QStringLiteral("Tiny 7MB · Small 32MB · Medium 140MB"));
        QVBoxLayout* tipBody = tipCard->body();
        addStatusRow(tipBody, page, QStringLiteral("Tiny"),
                     QStringLiteral("约 7 MB · 最快、内存最低，适合配置较低的电脑或清晰截图"));
        addStatusRow(tipBody, page, QStringLiteral("Small"),
                     QStringLiteral("约 32 MB · 默认档，速度与准确率均衡，适合日常提取"));
        addStatusRow(tipBody, page, QStringLiteral("Medium"),
                     QStringLiteral("约 140 MB · 精度优先，复杂排版/小字/低清图更准，识别更慢"));
        addStatusRow(tipBody, page, QStringLiteral("使用入口"),
                     QStringLiteral("截图工具栏 OCR · 剪贴板 OCR 热键 %1 · 精灵小窗 OCR；"
                                    "结果可复制、导出，也可一键送翻译")
                         .arg(m_settings->hotkeyOcrClipboard.isEmpty()
                                  ? QStringLiteral("（未设置）")
                                  : m_settings->hotkeyOcrClipboard));
        QLabel* tip = UiStyle::hint(QStringLiteral(
            "三档模型均随程序放在 models/ppocrv6-tiny、ppocrv6-small、ppocrv6-medium，离线可用；"
            "识别在本机完成，图片不上传。"), page);
        tip->setWordWrap(true);
        tipBody->addWidget(tip);
        lay->addWidget(tipCard);
    }
    lay->addStretch(1);
    addPage(page, QStringLiteral("OCR 识别"), QStringLiteral("scan"));
}

// ---------------------------------------------------------------- 翻译
void SettingsDialog::buildTranslateTab()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(2, 2, 6, 2);
    lay->setSpacing(12);
    addPageStatus(lay, page);

    // 旧 DeepL/百度引擎迁移提示
    if (!m_settings->legacyEngineMigrated.isEmpty()) {
        auto* banner = new QLabel(
            QStringLiteral("原 DeepL/百度翻译已迁移为 AI 模型，请填写协议/地址/密钥并选择模型"),
            page);
        banner->setWordWrap(true);
        banner->setStyleSheet(QStringLiteral(
            "background:#FBF3E2; border:1px solid #E5D3A8; border-radius:12px;"
            "color:#7A5510; font-size:13px; padding:10px 12px;"));
        lay->addWidget(banner);
    }

    // 翻译引擎与语言
    {
        QVBoxLayout* body = addSection(lay, page, QStringLiteral("翻译引擎"));
        auto* form = makeForm(page);

        m_engine = new QComboBox(form);
        m_engine->addItem(QStringLiteral("本地混元 Hy-MT3（离线）"), QStringLiteral("local"));
        m_engine->addItem(QStringLiteral("AI 模型"), QStringLiteral("ai"));
        m_engine->addItem(QStringLiteral("Google 免费"), QStringLiteral("google_free"));
        m_engine->addItem(QStringLiteral("MyMemory"), QStringLiteral("mymemory"));
        if (int i = m_engine->findData(m_settings->translator); i >= 0) {
            m_engine->setCurrentIndex(i);
        } else {
            m_engine->addItem(
                QStringLiteral("当前配置值“%1”（无效，不改动将保留）")
                    .arg(m_settings->translator),
                m_settings->translator);
            m_engine->setCurrentIndex(m_engine->count() - 1);
        }
        form->addRow(QStringLiteral("翻译引擎"), m_engine,
                     QStringLiteral("选中本地混元使用离线翻译；选中 AI 模型后请完善下方 AI 卡片"));

        m_targetLang = new QComboBox(form);
        fillLangCombo(m_targetLang);
        if (int i = m_targetLang->findData(m_settings->targetLang); i >= 0)
            m_targetLang->setCurrentIndex(i);
        form->addRow(QStringLiteral("目标语言"), m_targetLang);

        m_fallbackLang = new QComboBox(form);
        fillLangCombo(m_fallbackLang);
        if (int i = m_fallbackLang->findData(m_settings->fallbackLang); i >= 0)
            m_fallbackLang->setCurrentIndex(i);
        form->addRow(QStringLiteral("源语言相同时改译为"), m_fallbackLang,
                     QStringLiteral("仅当检测到的源语言与目标语言一致（如整段已是中文）时改译为该语言"));
        body->addWidget(form);

        connect(m_engine, &QComboBox::currentIndexChanged, this, [this] {
            applyEngineUi();
            scheduleSave();
        });
        connect(m_targetLang, &QComboBox::currentIndexChanged, this,
                [this] { scheduleSave(); });
        connect(m_fallbackLang, &QComboBox::currentIndexChanged, this,
                [this] { scheduleSave(); });
    }

    // AI 模型配置（引擎未选 AI 时仍可见可预填，选中时卡片高亮）
    {
        QVBoxLayout* body = addSection(lay, page, QStringLiteral("AI 模型"));
        m_aiCard = body->parentWidget();
        auto* form = makeForm(page);

        m_aiProtocol = new QComboBox(form);
        m_aiProtocol->addItem(QStringLiteral("OpenAI 兼容"), QStringLiteral("openai"));
        m_aiProtocol->addItem(QStringLiteral("Anthropic"), QStringLiteral("anthropic"));
        m_aiProtocol->addItem(QStringLiteral("Gemini"), QStringLiteral("gemini"));
        if (int i = m_aiProtocol->findData(m_settings->aiProtocol); i >= 0)
            m_aiProtocol->setCurrentIndex(i);
        m_lastAiProtocol = m_aiProtocol->currentData().toString();
        form->addRow(QStringLiteral("协议"), m_aiProtocol,
                     QStringLiteral("OpenAI 兼容可接官方接口与各类兼容服务；Anthropic / Gemini 填对应官方或中转地址"));

        m_aiBaseUrl = new QLineEdit(m_settings->aiBaseUrl, form);
        m_aiBaseUrl->setMinimumHeight(40);
        m_aiBaseUrl->setPlaceholderText(aiDefaultBaseUrl(m_lastAiProtocol));
        form->addRow(QStringLiteral("Base URL"), m_aiBaseUrl);

        m_aiApiKey = new QLineEdit(m_settings->aiApiKey, form);
        m_aiApiKey->setMinimumHeight(40);
        m_aiApiKey->setEchoMode(QLineEdit::Password);
        m_aiApiKey->setPlaceholderText(QStringLiteral("API Key（本地兼容服务可留空）"));
        form->addRow(QStringLiteral("API Key"), m_aiApiKey,
                     QStringLiteral("密钥只发往上方 Base URL"));

        m_aiModel = new QComboBox(form);
        m_aiModel->setEditable(true);
        m_aiModel->setInsertPolicy(QComboBox::NoInsert);
        if (!m_settings->aiModel.trimmed().isEmpty())
            m_aiModel->addItem(m_settings->aiModel.trimmed());
        m_aiModel->setCurrentText(m_settings->aiModel);
        if (m_aiModel->lineEdit())
            m_aiModel->lineEdit()->setPlaceholderText(
                QStringLiteral("模型名，可手填或点「获取模型列表」选择"));
        form->addRow(QStringLiteral("模型"), m_aiModel);
        body->addWidget(form);

        auto* btnRow = new QHBoxLayout;
        btnRow->setSpacing(8);
        m_aiFetchBtn = new QPushButton(QStringLiteral("获取模型列表"), page);
        m_aiTestBtn = new QPushButton(QStringLiteral("测试连接"), page);
        btnRow->addWidget(m_aiFetchBtn);
        btnRow->addWidget(m_aiTestBtn);
        btnRow->addStretch(1);
        body->addLayout(btnRow);

        m_aiStatus = new QLabel(page);
        m_aiStatus->setWordWrap(true);
        m_aiStatus->setMinimumHeight(16);
        m_aiStatus->setProperty("role", "status");
        body->addWidget(m_aiStatus);

        connect(m_aiProtocol, &QComboBox::currentIndexChanged, this, [this] {
            const QString protocol = m_aiProtocol->currentData().toString();
            const QString url = m_aiBaseUrl->text().trimmed();
            // Base URL 还是上一协议默认值（或为空）时换成新协议默认，手填地址不覆盖
            if (url.isEmpty() || url == aiDefaultBaseUrl(m_lastAiProtocol)) {
                const QSignalBlocker blocker(m_aiBaseUrl);
                m_aiBaseUrl->setText(aiDefaultBaseUrl(protocol));
            }
            m_aiBaseUrl->setPlaceholderText(aiDefaultBaseUrl(protocol));
            m_lastAiProtocol = protocol;
            scheduleSave();
        });
        connect(m_aiBaseUrl, &QLineEdit::editingFinished, this,
                [this] { scheduleSave(); });
        connect(m_aiApiKey, &QLineEdit::textChanged, this,
                [this] { scheduleSave(); });
        // 仅从列表选中时触发；手填打字会把 index 置 -1，靠 editingFinished 保存，
        // 避免输入中间态（清空/半截模型名）被防抖落盘或校验恢复
        connect(m_aiModel, &QComboBox::currentIndexChanged, this,
                [this](int index) { if (index >= 0) scheduleSave(); });
        if (m_aiModel->lineEdit())
            connect(m_aiModel->lineEdit(), &QLineEdit::editingFinished, this,
                    [this] { scheduleSave(); });
        connect(m_aiFetchBtn, &QPushButton::clicked, this,
                &SettingsDialog::fetchAiModels);
        connect(m_aiTestBtn, &QPushButton::clicked, this,
                &SettingsDialog::testAiConnection);
    }

    // 本地混元 Hy-MT3（引擎选本地混元时自动展开，其他引擎时折叠为高级项）
    {
        const bool localActive = m_settings->translator == QLatin1String("local");
        auto* localCard = new CollapsibleCard(page, QStringLiteral("本地混元 Hy-MT3（离线）"),
                                              localActive, QStringLiteral("模型文件 · 推理线程"));
        m_localCard = localCard;
        QVBoxLayout* body = localCard->body();
        auto* form = makeForm(page);

        auto* localRow = new QHBoxLayout;
        localRow->setSpacing(8);
        m_localModel = new QLineEdit(m_settings->localModelPath, localCard);
        m_localModel->setMinimumHeight(40);
        m_localModel->setPlaceholderText(QStringLiteral("models/Hy-MT3-1.8B-Q4_K_M.gguf"));
        m_localBrowseBtn = new QPushButton(QStringLiteral("浏览…"), localCard);
        localRow->addWidget(m_localModel, 1);
        localRow->addWidget(m_localBrowseBtn);
        form->addRow(QStringLiteral("本地模型"), localRow);
        connect(m_localBrowseBtn, &QPushButton::clicked, this, [this] {
            const QString appDir = QCoreApplication::applicationDirPath();
            QString startDir = appDir + QStringLiteral("/models");
            const QString cur = LocalServer::resolveModelPath(m_localModel->text());
            if (QFileInfo::exists(cur))
                startDir = QFileInfo(cur).absolutePath();
            const QString file = QFileDialog::getOpenFileName(
                this, QStringLiteral("选择本地翻译模型（GGUF）"), startDir,
                QStringLiteral("GGUF 模型 (*.gguf);;所有文件 (*)"));
            if (file.isEmpty())
                return;
            const QString rel = QDir(appDir).relativeFilePath(file);
            {
                const QSignalBlocker blocker(m_localModel);
                m_localModel->setText(!rel.startsWith(QLatin1String("..")) ? rel : file);
            }
            flushSave(); // 浏览选路径立即落盘生效
        });
        // 路径类输入以编辑完成为准，避免输入中间态被校验恢复
        connect(m_localModel, &QLineEdit::editingFinished, this,
                [this] { scheduleSave(); });

        m_localThreads = new QSpinBox(localCard);
        m_localThreads->setRange(0, 32);
        m_localThreads->setSpecialValueText(QStringLiteral("自动"));
        m_localThreads->setSuffix(QStringLiteral(" 线程"));
        m_localThreads->setValue(m_settings->localThreads);
        m_localThreads->setToolTip(QStringLiteral("0 = 自动（CPU 逻辑线程的一半，4~12）"));
        form->addRow(QStringLiteral("推理线程数"), m_localThreads,
                     QStringLiteral("0 = 自动（取 CPU 逻辑线程的一半，限制在 4~12）"));
        connect(m_localThreads, &QSpinBox::valueChanged, this,
                [this] { scheduleSave(); });
        body->addWidget(form);

        QLabel* tip = UiStyle::hint(QStringLiteral(
            "离线翻译：文本不上传、无额度限制，首次翻译自动启动本地服务（约 1~5 秒）后常驻；"
            "可换 7B 模型（质量略高、CPU 约慢 3~4 倍）。"), localCard);
        tip->setWordWrap(true);
        body->addWidget(tip);
        lay->addWidget(localCard);
    }

    applyEngineUi();
    lay->addStretch(1);
    addPage(page, QStringLiteral("翻译"), QStringLiteral("translate"));
}

// 引擎切换：本地字段仅 local 时可用；AI 卡片在 ai 时高亮，未选时仍可预填
void SettingsDialog::applyEngineUi()
{
    const QString engine = m_engine->currentData().toString();
    const bool local = engine == QLatin1String("local");
    m_localModel->setEnabled(local);
    m_localBrowseBtn->setEnabled(local);
    m_localThreads->setEnabled(local);
    if (auto* localCard = static_cast<CollapsibleCard*>(m_localCard))
        localCard->setExpanded(local, true); // 切到本地引擎时自动展开，切走时收起
    if (m_aiCard) {
        const bool active = engine == QLatin1String("ai");
        if (m_aiCard->property("highlight").toBool() != active) {
            m_aiCard->setProperty("highlight", active);
            if (QStyle* s = m_aiCard->style()) {
                s->unpolish(m_aiCard);
                s->polish(m_aiCard);
            }
            m_aiCard->update();
        }
    }
}

namespace {
// 用当前表单值（含当前代理设置）构造临时 Translator，供获取模型/测试连接
Translator* makeFormTranslator(SettingsDialog* dialog, const QString& protocol,
                               const QString& baseUrl, const QString& apiKey,
                               const QString& model, const QString& localModelPath,
                               int localThreads, const QString& proxyMode,
                               const QString& proxyHost, int proxyPort)
{
    auto* translator = new Translator(QStringLiteral("ai"), protocol, baseUrl, apiKey,
                                      model, localModelPath, localThreads, dialog);
    translator->setProxy(proxyMode, proxyHost, proxyPort);
    return translator;
}
} // namespace

void SettingsDialog::fetchAiModels()
{
    const QString protocol = m_aiProtocol->currentData().toString();
    QString baseUrl = m_aiBaseUrl->text().trimmed();
    if (baseUrl.isEmpty())
        baseUrl = aiDefaultBaseUrl(protocol);
    const QString currentModel = m_aiModel->currentText().trimmed();

    m_aiFetchBtn->setEnabled(false);
    m_aiTestBtn->setEnabled(false);
    setAiStatus(m_aiStatus, QStringLiteral("正在获取模型列表…"), 0);

    Translator* translator = makeFormTranslator(
        this, protocol, baseUrl, m_aiApiKey->text().trimmed(), currentModel,
        m_localModel->text().trimmed(), m_localThreads->value(),
        m_proxyMode->currentData().toString(), m_proxyHost->text().trimmed(),
        m_proxyPort->value());
    QPointer<SettingsDialog> self(this);
    translator->fetchModels([self, translator, currentModel](
                                bool ok, const QStringList& models, const QString& error) {
        translator->deleteLater();
        if (!self)
            return;
        self->m_aiFetchBtn->setEnabled(true);
        self->m_aiTestBtn->setEnabled(true);
        if (!ok) {
            setAiStatus(self->m_aiStatus,
                        QStringLiteral("获取模型列表失败：%1").arg(error), 2);
            return;
        }
        {
            const QSignalBlocker blocker(self->m_aiModel);
            self->m_aiModel->clear();
            self->m_aiModel->addItems(models);
            self->m_aiModel->setCurrentText(currentModel); // 保留当前选中（不在列表也可手填保留）
        }
        setAiStatus(self->m_aiStatus,
                    QStringLiteral("已获取 %1 个模型，可在上方下拉选择。").arg(models.size()), 1);
        self->scheduleSave();
    });
}

void SettingsDialog::testAiConnection()
{
    const QString protocol = m_aiProtocol->currentData().toString();
    QString baseUrl = m_aiBaseUrl->text().trimmed();
    if (baseUrl.isEmpty())
        baseUrl = aiDefaultBaseUrl(protocol);

    m_aiFetchBtn->setEnabled(false);
    m_aiTestBtn->setEnabled(false);
    setAiStatus(m_aiStatus, QStringLiteral("正在测试连接…"), 0);

    Translator* translator = makeFormTranslator(
        this, protocol, baseUrl, m_aiApiKey->text().trimmed(),
        m_aiModel->currentText().trimmed(), m_localModel->text().trimmed(),
        m_localThreads->value(), m_proxyMode->currentData().toString(),
        m_proxyHost->text().trimmed(), m_proxyPort->value());
    QPointer<SettingsDialog> self(this);
    translator->testConnection([self, translator](bool ok, const QString& message) {
        translator->deleteLater();
        if (!self)
            return;
        self->m_aiFetchBtn->setEnabled(true);
        self->m_aiTestBtn->setEnabled(true);
        setAiStatus(self->m_aiStatus,
                    ok ? (message.isEmpty() ? QStringLiteral("连接成功。")
                                            : QStringLiteral("连接成功：%1").arg(message))
                       : QStringLiteral("连接失败：%1").arg(message),
                    ok ? 1 : 2);
    });
}

// ---------------------------------------------------------------- 网络
void SettingsDialog::buildNetworkTab()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(2, 2, 6, 2);
    lay->setSpacing(12);
    addPageStatus(lay, page);

    QVBoxLayout* body = addSection(lay, page, QStringLiteral("代理"));
    auto* form = makeForm(page);

    m_proxyMode = new QComboBox(form);
    m_proxyMode->addItem(QStringLiteral("不使用代理"), QStringLiteral("none"));
    m_proxyMode->addItem(QStringLiteral("跟随系统代理"), QStringLiteral("system"));
    m_proxyMode->addItem(QStringLiteral("SOCKS5 代理"), QStringLiteral("socks5"));
    m_proxyMode->addItem(QStringLiteral("HTTP 代理"), QStringLiteral("http"));
    if (int i = m_proxyMode->findData(m_settings->proxyMode); i >= 0)
        m_proxyMode->setCurrentIndex(i);
    form->addRow(QStringLiteral("代理模式"), m_proxyMode,
                 QStringLiteral("仅在线翻译引擎（AI 模型 / Google / MyMemory）使用代理；本地混元与 OCR 离线不走代理"));

    m_proxyHost = new QLineEdit(m_settings->proxyHost, form);
    m_proxyHost->setMinimumHeight(40);
    m_proxyHost->setPlaceholderText(QStringLiteral("例如 127.0.0.1"));
    form->addRow(QStringLiteral("主机"), m_proxyHost);
    m_proxyPort = new QSpinBox(form);
    m_proxyPort->setRange(1, 65535);
    m_proxyPort->setValue(m_settings->proxyPort);
    form->addRow(QStringLiteral("端口"), m_proxyPort);
    body->addWidget(form);

    auto applyEnabled = [this] {
        const QString m = m_proxyMode->currentData().toString();
        const bool manual = m == QLatin1String("socks5") || m == QLatin1String("http");
        m_proxyHost->setEnabled(manual);
        m_proxyPort->setEnabled(manual);
    };
    connect(m_proxyMode, &QComboBox::currentIndexChanged, this, [this, applyEnabled] {
        applyEnabled();
        scheduleSave();
    });
    applyEnabled();
    connect(m_proxyHost, &QLineEdit::editingFinished, this,
            [this] { scheduleSave(); });
    connect(m_proxyPort, &QSpinBox::valueChanged, this,
            [this] { scheduleSave(); });

    {
        // 当前状态与说明：展开填实页面（真实模式/地址/引擎 + 常用代理一键填入 + 快捷入口）
        auto* statusCard = new CollapsibleCard(page, QStringLiteral("当前状态与说明"), true,
                                               QStringLiteral("当前模式 · 代理地址"));
        QVBoxLayout* body2 = statusCard->body();
        m_statusProxyMode = addStatusRow(body2, page, QStringLiteral("当前模式"),
                     m_settings->proxyMode == QLatin1String("system") ? QStringLiteral("跟随系统代理")
                     : m_settings->proxyMode == QLatin1String("socks5") ? QStringLiteral("SOCKS5 代理")
                     : m_settings->proxyMode == QLatin1String("http") ? QStringLiteral("HTTP 代理")
                                                                        : QStringLiteral("不使用代理"));
        m_statusProxyAddr = addStatusRow(body2, page, QStringLiteral("代理地址"),
                     QStringLiteral("%1:%2").arg(m_settings->proxyHost).arg(m_settings->proxyPort));
        m_statusNetEngine = addStatusRow(body2, page, QStringLiteral("当前翻译引擎"),
                     engineDisplayName(m_settings->translator, m_settings->aiModel));
        addStatusRow(body2, page, QStringLiteral("生效范围"),
                     QStringLiteral("在线翻译（AI 模型 / Google / MyMemory）与云同步 WebDAV；"
                                    "本地混元与 OCR 离线不走代理"));
        auto* presetRow = new QHBoxLayout;
        presetRow->setSpacing(8);
        auto* clashBtn = new QPushButton(QStringLiteral("填入 Clash 常用值"), page);
        clashBtn->setToolTip(QStringLiteral("HTTP 代理 127.0.0.1:7890"));
        auto* v2rayBtn = new QPushButton(QStringLiteral("填入 v2ray/xray 常用值"), page);
        v2rayBtn->setToolTip(QStringLiteral("SOCKS5 代理 127.0.0.1:10808"));
        auto applyPreset = [this, applyEnabled](const QString& mode, int port) {
            if (int i = m_proxyMode->findData(mode); i >= 0)
                m_proxyMode->setCurrentIndex(i); // 触发启用态与自动保存
            m_proxyHost->setText(QStringLiteral("127.0.0.1"));
            m_proxyPort->setValue(port);
            applyEnabled();
            scheduleSave();
        };
        connect(clashBtn, &QPushButton::clicked, this,
                [applyPreset] { applyPreset(QStringLiteral("http"), 7890); });
        connect(v2rayBtn, &QPushButton::clicked, this,
                [applyPreset] { applyPreset(QStringLiteral("socks5"), 10808); });
        presetRow->addWidget(clashBtn);
        presetRow->addWidget(v2rayBtn);
        presetRow->addStretch(1);
        body2->addLayout(presetRow);
        auto* gotoRow = new QHBoxLayout;
        gotoRow->setSpacing(8);
        auto* gotoTranslate = UiStyle::ghostButton(QStringLiteral("去翻译页设置引擎"), page);
        connect(gotoTranslate, &QPushButton::clicked, this, [this] { showPage(3); });
        auto* gotoCloud = UiStyle::ghostButton(QStringLiteral("去云同步页"), page);
        connect(gotoCloud, &QPushButton::clicked, this, [this] { showPage(6); });
        gotoRow->addWidget(gotoTranslate);
        gotoRow->addWidget(gotoCloud);
        gotoRow->addStretch(1);
        body2->addLayout(gotoRow);
        QLabel* tip = UiStyle::hint(QStringLiteral(
            "配置代理后可将翻译引擎切换为 Google 免费接口；本地混元 Hy-MT3 与 OCR 均为离线，不走代理，"
            "密钥只发往对应引擎的官方接口。"), page);
        tip->setWordWrap(true);
        body2->addWidget(tip);
        lay->addWidget(statusCard);
    }
    lay->addStretch(1);
    addPage(page, QStringLiteral("网络"), QStringLiteral("network"));
}

// ---------------------------------------------------------------- 保存
void SettingsDialog::buildSaveTab()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(2, 2, 6, 2);
    lay->setSpacing(12);
    addPageStatus(lay, page);

    // ---- 截图方式：延时 / 静默 ----
    {
        QVBoxLayout* body = addSection(lay, page, QStringLiteral("截图方式"));
        auto* form = makeForm(page);

        m_captureDelay = new QComboBox(form);
        m_captureDelay->addItem(QStringLiteral("立即截图"), 0);
        m_captureDelay->addItem(QStringLiteral("延时 3 秒"), 3);
        m_captureDelay->addItem(QStringLiteral("延时 5 秒"), 5);
        m_captureDelay->addItem(QStringLiteral("延时 10 秒"), 10);
        if (int i = m_captureDelay->findData(m_settings->captureDelaySec); i >= 0)
            m_captureDelay->setCurrentIndex(i);
        m_captureDelay->setToolTip(QStringLiteral(
            "触发截图后先显示倒计时浮层再进入框选，方便先打开菜单、悬停或切换窗口；"
            "倒计时期间按 Esc 取消。"));
        form->addRow(QStringLiteral("延时截图"), m_captureDelay,
                     QStringLiteral("延时期间可先打开菜单、悬停或切换窗口，倒计时内按 Esc 取消"));
        body->addWidget(form);

        m_silentCapture = new QCheckBox(
            QStringLiteral("静默截图（触发即全屏存文件）"), page);
        m_silentCapture->setChecked(m_settings->silentCapture);
        m_silentCapture->setToolTip(QStringLiteral(
            "开启后截图热键 / 托盘截图直接截取鼠标所在屏幕全屏并保存，"
            "保存位置经托盘提示；与延时截图可叠加（先倒计时再静默保存）。"));
        body->addWidget(m_silentCapture);

        auto* silentForm = makeForm(page);
        auto* silentRow = new QHBoxLayout;
        silentRow->setSpacing(8);
        m_silentDir = new QLineEdit(m_settings->silentCaptureDir, page);
        m_silentDir->setMinimumHeight(40);
        m_silentDir->setPlaceholderText(QStringLiteral("留空跟随下方保存目录"));
        m_silentBrowseBtn = new QPushButton(QStringLiteral("浏览…"), page);
        silentRow->addWidget(m_silentDir, 1);
        silentRow->addWidget(m_silentBrowseBtn);
        silentForm->addRow(QStringLiteral("静默保存目录"), silentRow,
                           QStringLiteral("留空则跟随下方「保存目录」；与延时截图可叠加"));
        body->addWidget(silentForm);
        auto syncSilentEnabled = [this] {
            const bool on = m_silentCapture->isChecked();
            m_silentDir->setEnabled(on);
            m_silentBrowseBtn->setEnabled(on);
        };
        syncSilentEnabled();
        connect(m_silentCapture, &QCheckBox::toggled, this,
                [this, syncSilentEnabled] { syncSilentEnabled(); scheduleSave(); });
        connect(m_silentBrowseBtn, &QPushButton::clicked, this, [this] {
            const QString d = QFileDialog::getExistingDirectory(
                this, QStringLiteral("选择静默截图保存目录"),
                m_silentDir->text().isEmpty() ? m_settings->resolvedSilentCaptureDir()
                                             : m_silentDir->text());
            if (d.isEmpty())
                return;
            {
                const QSignalBlocker blocker(m_silentDir);
                m_silentDir->setText(d);
            }
            flushSave(); // 浏览选路径立即落盘生效
        });
        connect(m_silentDir, &QLineEdit::editingFinished, this,
                [this] { scheduleSave(); });
        connect(m_captureDelay, &QComboBox::currentIndexChanged, this,
                [this] { scheduleSave(); });
    }

    // ---- 截图后动作链（多选）----
    {
        QVBoxLayout* body = addSection(lay, page, QStringLiteral("截图后动作链"));
        m_actionCopy = new QCheckBox(QStringLiteral("自动复制到剪贴板"), page);
        m_actionCopy->setChecked(m_settings->captureActionCopy);
        m_actionOcr = new QCheckBox(QStringLiteral("自动 OCR 识别文字（结果进精灵小窗）"), page);
        m_actionOcr->setChecked(m_settings->captureActionOcr);
        m_actionPin = new QCheckBox(QStringLiteral("自动贴图到桌面"), page);
        m_actionPin->setChecked(m_settings->captureActionPin);
        m_actionSave = new QCheckBox(QStringLiteral("自动存文件到保存目录"), page);
        m_actionSave->setChecked(m_settings->captureActionSave);
        for (QCheckBox* box : {m_actionCopy, m_actionOcr, m_actionPin, m_actionSave}) {
            body->addWidget(box);
            connect(box, &QCheckBox::toggled, this, [this] { scheduleSave(); });
        }
        body->addWidget(UiStyle::hint(QStringLiteral(
            "可多选组合（如复制 + 存文件）；全部关闭时保持原有行为，截图后在工具栏手动选择。"
            "静默截图本身已存文件，不再重复执行动作链中的存文件。"), page));
    }

    // ---- 历史与术语（次级设置，默认折叠）----
    {
        auto* histCard = new CollapsibleCard(page, QStringLiteral("历史与术语"), false,
                                              QStringLiteral("历史上限 · 术语表"));
        QVBoxLayout* body = histCard->body();
        auto* form = makeForm(page);
        m_historyLimit = new QSpinBox(form);
        m_historyLimit->setRange(5, 500);
        m_historyLimit->setSingleStep(5);
        m_historyLimit->setSuffix(QStringLiteral(" 条"));
        m_historyLimit->setValue(m_settings->historyLimit);
        m_historyLimit->setToolTip(QStringLiteral(
            "精灵小窗 OCR / 翻译历史等记录保留条数上限，超出后丢弃最旧的。"));
        form->addRow(QStringLiteral("历史上限"), m_historyLimit,
                     QStringLiteral("精灵小窗 OCR / 翻译历史等记录保留条数上限，超出后丢弃最旧的"));
        body->addWidget(form);
        connect(m_historyLimit, &QSpinBox::valueChanged, this,
                [this] { scheduleSave(); });

        m_glossary = new QCheckBox(QStringLiteral("启用术语表"), page);
        m_glossary->setChecked(m_settings->glossaryEnabled);
        m_glossary->setToolTip(QStringLiteral(
            "开启后翻译按术语表统一专有名词译法：术语清单注入 AI/本地模型提示，"
            "译文后强制替换残留源术语。术语表在文字翻译窗口的「术语表」按钮编辑。"));
        body->addWidget(m_glossary);
        connect(m_glossary, &QCheckBox::toggled, this, [this] { scheduleSave(); });
        lay->addWidget(histCard);
    }

    // ---- 保存目录 ----
    QVBoxLayout* body = addSection(lay, page, QStringLiteral("截图保存目录"));
    auto* form = makeForm(page);
    auto* dirRow = new QHBoxLayout;
    dirRow->setSpacing(8);
    m_saveDir = new QLineEdit(m_settings->saveDir, page);
    m_saveDir->setMinimumHeight(40);
    m_saveDir->setPlaceholderText(QStringLiteral("留空使用 图片/SnapTrans"));
    auto* browse = new QPushButton(QStringLiteral("浏览…"), page);
    dirRow->addWidget(m_saveDir, 1);
    dirRow->addWidget(browse);
    form->addRow(QStringLiteral("保存目录"), dirRow,
                 QStringLiteral("目录留空时使用系统「图片/SnapTrans」，不存在会自动创建"));
    body->addWidget(form);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, QStringLiteral("选择保存目录"),
                                                            m_saveDir->text().isEmpty()
                                                                ? m_settings->resolvedSaveDir()
                                                                : m_saveDir->text());
        if (d.isEmpty())
            return;
        {
            const QSignalBlocker blocker(m_saveDir);
            m_saveDir->setText(d);
        }
        flushSave(); // 浏览选路径立即落盘生效
    });
    connect(m_saveDir, &QLineEdit::editingFinished, this,
            [this] { scheduleSave(); });

    {
        auto* statusCard = new CollapsibleCard(page, QStringLiteral("当前状态与说明"), false,
                                                QStringLiteral("实际目录 · 截图方式 · 支持格式"));
        QVBoxLayout* body2 = statusCard->body();
        m_statusSaveDir = addStatusRow(body2, page, QStringLiteral("实际目录"),
                     QDir::toNativeSeparators(m_settings->resolvedSaveDir()));
        m_statusCapture = addStatusRow(body2, page, QStringLiteral("截图方式"),
                                       QString());
        addStatusRow(body2, page, QStringLiteral("支持格式"), QStringLiteral("PNG / JPG / BMP / WebP"));
        QLabel* tip = UiStyle::hint(QStringLiteral(
            "保存格式按保存对话框中选择的扩展名决定；标注后的成品图与原图裁剪都会存到这里选定的目录。"),
            page);
        tip->setWordWrap(true);
        body2->addWidget(tip);
        lay->addWidget(statusCard);
    }
    refreshStatusCards(); // 填入截图方式摘要（其余状态行控件已建或为空指针安全）
    lay->addStretch(1);
    addPage(page, QStringLiteral("截图保存"), QStringLiteral("camera"));
}

void SettingsDialog::buildCloudTab()
{
    auto* page = new QWidget(this);
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(2, 2, 6, 2);
    lay->setSpacing(12);
    addPageStatus(lay, page);

    m_cloudCard = new CloudSyncCard(page);
    m_cloudCard->setSettings(m_settings->cloudSync);
    m_cloudCard->setProxy(SyncEngine::proxyFromSettings(
        m_settings->proxyMode, m_settings->proxyHost, m_settings->proxyPort));
    lay->addWidget(m_cloudCard);
    {
        auto* tipCard = new CollapsibleCard(page, QStringLiteral("同步范围与冲突处理"), false,
                                            QStringLiteral("生词本 · 历史索引 · 术语表"));
        QLabel* tip = UiStyle::hint(
            QStringLiteral("同步内容：生词本与历史索引按条目合并（删除有墓碑，不会复活），"
                           "术语表与配置文件整文件新者胜、冲突时败方另存备份。"
                           "历史只同步索引，截图图片本身不跨设备。"
                           "修改自动保存；自动同步按间隔在后台执行。"),
            page);
        tip->setWordWrap(true);
        tipCard->body()->addWidget(tip);
        lay->addWidget(tipCard);
    }
    lay->addStretch(1);

    connect(m_cloudCard, &CloudSyncCard::settingsChanged, this,
            [this](const CloudSyncSettings&) { scheduleSave(); });
    connect(m_cloudCard, &CloudSyncCard::syncRequested, this,
            [this](const CloudSyncSettings&) {
                flushSave(); // 先落盘，总控用已保存的设置为准
                emit cloudSyncRequested(m_settings->cloudSync);
            });
    addPage(page, QStringLiteral("云同步"), QStringLiteral("sync"));
}

void SettingsDialog::showCloudSyncPage()
{
    showPage(6);
}

void SettingsDialog::setCloudSyncStatus(const QDateTime& at, const QString& status,
                                        bool syncing)
{
    if (!m_cloudCard)
        return;
    if (at.isValid() || !status.isEmpty())
        m_cloudCard->setLastSync(at, status);
    m_cloudCard->setSyncing(syncing);
    if (!syncing && !status.isEmpty())
        m_cloudCard->setStatus(status, status.contains(QStringLiteral("失败")));
}

// ---------------------------------------------------------------- 自动保存
namespace {
// 标签页下标：常规 0 / 快捷键 1 / OCR 2 / 翻译 3 / 网络 4 / 保存 5
constexpr int kTabGeneral = 0;
constexpr int kTabHotkey = 1;
constexpr int kTabTranslate = 3;
constexpr int kTabNetwork = 4;
constexpr int kTabSave = 5;
constexpr int kTabCloud = 6;
} // namespace

CloudSyncSettings SettingsDialog::cloudSettingsNormalized() const
{
    // lastSync 由同步引擎回写，不算用户改动：比较/合并时以快照为准，
    // 避免对话框打开期间的同步结果被旧卡片值冲掉。
    CloudSyncSettings s = m_cloudCard ? m_cloudCard->settings() : m_initial.cloudSync;
    s.lastSyncAt = m_initial.cloudSync.lastSyncAt;
    s.lastSyncStatus = m_initial.cloudSync.lastSyncStatus;
    return s;
}

bool SettingsDialog::isDirty() const
{
    auto key = [](QPushButton* b) { return static_cast<KeyCaptureButton*>(b)->value(); };
    return m_language->currentData().toString() != m_initial.language
        || m_desktopSprite->isChecked() != m_initial.desktopSprite
        || m_accentCombo->currentData().toString() != m_initial.accent
        || m_hideOnCapture->isChecked() != m_initial.hideWindowsOnCapture
        || m_autoStart->currentData().toString() != m_initial.autoStart
        || m_autoBackup->isChecked() != m_initial.autoBackupConfig
        || key(m_snipKeyBtn) != m_initial.hotkeySnip
        || key(m_pinKeyBtn) != m_initial.hotkeyPinClipboard
        || key(m_textKeyBtn) != m_initial.hotkeyTextTrans
        || key(m_ocrKeyBtn) != m_initial.hotkeyOcrClipboard
        || m_ocrModel->currentData().toString() != m_initial.ocrModel
        || m_engine->currentData().toString() != m_initial.translator
        || m_aiProtocol->currentData().toString() != m_initial.aiProtocol
        || m_aiBaseUrl->text().trimmed() != m_initial.aiBaseUrl
        || m_aiApiKey->text().trimmed() != m_initial.aiApiKey
        || m_aiModel->currentText().trimmed() != m_initial.aiModel
        || m_localModel->text().trimmed() != m_initial.localModelPath
        || m_localThreads->value() != m_initial.localThreads
        || m_targetLang->currentData().toString() != m_initial.targetLang
        || m_fallbackLang->currentData().toString() != m_initial.fallbackLang
        || m_proxyMode->currentData().toString() != m_initial.proxyMode
        || m_proxyHost->text().trimmed() != m_initial.proxyHost
        || m_proxyPort->value() != m_initial.proxyPort
        || m_captureDelay->currentData().toInt() != m_initial.captureDelaySec
        || m_silentCapture->isChecked() != m_initial.silentCapture
        || m_silentDir->text().trimmed() != m_initial.silentCaptureDir
        || m_actionCopy->isChecked() != m_initial.captureActionCopy
        || m_actionOcr->isChecked() != m_initial.captureActionOcr
        || m_actionPin->isChecked() != m_initial.captureActionPin
        || m_actionSave->isChecked() != m_initial.captureActionSave
        || m_historyLimit->value() != m_initial.historyLimit
        || m_glossary->isChecked() != m_initial.glossaryEnabled
        || m_saveDir->text().trimmed() != m_initial.saveDir
        || cloudSettingsNormalized() != m_initial.cloudSync;
}

void SettingsDialog::refreshStatusCards()
{
    if (m_statusOcr)
        m_statusOcr->setText(m_settings->ocrModel == QLatin1String("tiny")
                                 ? QStringLiteral("Tiny（最快）")
                             : m_settings->ocrModel == QLatin1String("medium")
                                 ? QStringLiteral("Medium（精度优先）")
                                 : QStringLiteral("Small（均衡，默认）"));
    if (m_statusEngine)
        m_statusEngine->setText(engineDisplayName(m_settings->translator, m_settings->aiModel));
    if (m_statusProxyMode)
        m_statusProxyMode->setText(m_settings->proxyMode == QLatin1String("system")
                                       ? QStringLiteral("跟随系统代理")
                                   : m_settings->proxyMode == QLatin1String("socks5")
                                       ? QStringLiteral("SOCKS5 代理")
                                   : m_settings->proxyMode == QLatin1String("http")
                                       ? QStringLiteral("HTTP 代理")
                                       : QStringLiteral("不使用代理"));
    if (m_statusProxyAddr)
        m_statusProxyAddr->setText(QStringLiteral("%1:%2")
                                       .arg(m_settings->proxyHost)
                                       .arg(m_settings->proxyPort));
    if (m_statusNetEngine)
        m_statusNetEngine->setText(
            engineDisplayName(m_settings->translator, m_settings->aiModel));
    if (m_statusSaveDir)
        m_statusSaveDir->setText(QDir::toNativeSeparators(m_settings->resolvedSaveDir()));
    if (m_statusCapture) {
        QStringList parts;
        parts << (m_settings->captureDelaySec > 0
                      ? QStringLiteral("延时 %1 秒").arg(m_settings->captureDelaySec)
                      : QStringLiteral("立即截图"));
        if (m_settings->silentCapture)
            parts << QStringLiteral("静默存文件（%1）")
                         .arg(QDir::toNativeSeparators(
                             m_settings->resolvedSilentCaptureDir()));
        QStringList actions;
        if (m_settings->captureActionCopy) actions << QStringLiteral("复制");
        if (m_settings->captureActionOcr) actions << QStringLiteral("OCR");
        if (m_settings->captureActionPin) actions << QStringLiteral("贴图");
        if (m_settings->captureActionSave) actions << QStringLiteral("存文件");
        parts << (actions.isEmpty() ? QStringLiteral("动作链未启用")
                                    : QStringLiteral("动作链：%1")
                                          .arg(actions.join(QStringLiteral(" + "))));
        parts << QStringLiteral("历史上限 %1 条").arg(m_settings->historyLimit);
        m_statusCapture->setText(parts.join(QStringLiteral(" · ")));
    }
}

// 校验 + 合并 + 写入。校验失败的单项不落盘、控件恢复原值、对应页红字提示，
// 其余改动照常保存；与本次改动无关的既存问题（手改配置带入）只提醒不拦截。
// 仅写盘失败返回 false。
bool SettingsDialog::commitSave()
{
    if (!isDirty())
        return true;

    int errorPage = -1;
    QString errorText;
    int warningPage = -1;
    QString warningText;
    auto noteError = [&](int page, const QString& text) {
        if (errorPage < 0) {
            errorPage = page;
            errorText = text;
        }
    };
    auto noteWarning = [&](int page, const QString& text) {
        if (warningPage < 0) {
            warningPage = page;
            warningText = text;
        }
    };
    auto revertCombo = [](QComboBox* combo, const QString& value) {
        const QSignalBlocker blocker(combo);
        if (int i = combo->findData(value); i >= 0)
            combo->setCurrentIndex(i);
    };
    auto revertEdit = [](QLineEdit* edit, const QString& value) {
        const QSignalBlocker blocker(edit);
        edit->setText(value);
    };

    // ---- 校验：热键重复（录制时已查重，这里兜底恢复默认/手改带入）----
    const QList<QPair<QString, QPushButton*>> keyButtons = {
        {QStringLiteral("截图"), m_snipKeyBtn},
        {QStringLiteral("文字翻译窗口"), m_textKeyBtn},
        {QStringLiteral("OCR 提取剪贴板图片"), m_ocrKeyBtn},
        {QStringLiteral("剪贴板贴图"), m_pinKeyBtn},
    };
    const QStringList initialKeys = {m_initial.hotkeySnip, m_initial.hotkeyTextTrans,
                                     m_initial.hotkeyOcrClipboard, m_initial.hotkeyPinClipboard};
    for (int i = 0; i < keyButtons.size(); ++i) {
        for (int j = i + 1; j < keyButtons.size(); ++j) {
            auto* a = static_cast<KeyCaptureButton*>(keyButtons.at(i).second);
            auto* b = static_cast<KeyCaptureButton*>(keyButtons.at(j).second);
            if (a->value().isEmpty()
                || a->value().compare(b->value(), Qt::CaseInsensitive) != 0)
                continue;
            // 恢复本次改动的那一项；两项都是既存值则不拦截无关保存
            if (b->value() != initialKeys.at(j))
                b->setValue(initialKeys.at(j));
            else if (a->value() != initialKeys.at(i))
                a->setValue(initialKeys.at(i));
            else
                continue;
            noteError(kTabHotkey,
                      QStringLiteral("“%1”与“%2”热键重复，已恢复原值，请改其中一个。")
                          .arg(keyButtons.at(i).first, keyButtons.at(j).first));
        }
    }

    // ---- 校验：AI 模型必填 / Base URL 合法 ----
    QString engine = m_engine->currentData().toString();
    const bool engineChanged = engine != m_initial.translator;
    if (engine == QLatin1String("ai") && m_aiModel->currentText().trimmed().isEmpty()) {
        if (engineChanged) {
            revertCombo(m_engine, m_initial.translator);
            engine = m_initial.translator;
            applyEngineUi();
            noteError(kTabTranslate,
                      QStringLiteral("切换到 AI 模型前请先在下方填写或选择模型，引擎已恢复原值。"));
        } else if (!m_initial.aiModel.trimmed().isEmpty()) {
            const QSignalBlocker blocker(m_aiModel);
            m_aiModel->setCurrentText(m_initial.aiModel);
            noteError(kTabTranslate,
                      QStringLiteral("AI 模型不能为空，已恢复原值。"));
        } else {
            noteWarning(kTabTranslate,
                        QStringLiteral("设置已保存，但 AI 模型尚未填写，翻译暂不可用。"));
        }
    }
    {
        const QString baseUrl = m_aiBaseUrl->text().trimmed();
        if (baseUrl != m_initial.aiBaseUrl) {
            if (baseUrl.isEmpty()) {
                revertEdit(m_aiBaseUrl, m_initial.aiBaseUrl);
                noteError(kTabTranslate,
                          QStringLiteral("Base URL 不能为空，已恢复原值。"));
            } else if (!baseUrl.startsWith(QLatin1String("http://"))
                       && !baseUrl.startsWith(QLatin1String("https://"))) {
                revertEdit(m_aiBaseUrl, m_initial.aiBaseUrl);
                noteError(kTabTranslate,
                          QStringLiteral("Base URL 须以 http:// 或 https:// 开头，已恢复原值：%1")
                              .arg(baseUrl));
            }
        }
    }

    // ---- 校验：本地模型路径存在 ----
    if (engine == QLatin1String("local")) {
        const QString configured = m_localModel->text().trimmed();
        const QString resolved = LocalServer::resolveModelPath(
            configured.isEmpty() ? LocalServer::defaultModelName() : configured);
        if (!QFileInfo::exists(resolved)) {
            if (!configured.isEmpty() && configured != m_initial.localModelPath) {
                revertEdit(m_localModel, m_initial.localModelPath);
                noteError(kTabTranslate,
                          QStringLiteral("本地模型文件不存在，已恢复原路径：%1")
                              .arg(QDir::toNativeSeparators(resolved)));
            } else if (!configured.isEmpty() && engineChanged) {
                revertCombo(m_engine, m_initial.translator);
                engine = m_initial.translator;
                applyEngineUi();
                noteError(kTabTranslate,
                          QStringLiteral("本地模型文件不存在，引擎已恢复原值：%1")
                              .arg(QDir::toNativeSeparators(resolved)));
            } else {
                // 默认模型未放置或既存路径失效：保存照常，明确提醒本地翻译暂不可用
                noteWarning(kTabTranslate,
                            QStringLiteral("设置已保存，但本地模型未找到（%1），本地翻译暂不可用。")
                                .arg(QDir::toNativeSeparators(resolved)));
            }
        }
    }

    // ---- 校验：代理主机 / 保存目录 ----
    const QString proxyMode = m_proxyMode->currentData().toString();
    if ((proxyMode == QLatin1String("socks5") || proxyMode == QLatin1String("http"))
        && m_proxyHost->text().trimmed().isEmpty()) {
        if (m_proxyHost->text().trimmed() != m_initial.proxyHost) {
            revertEdit(m_proxyHost, m_initial.proxyHost);
            noteError(kTabNetwork, QStringLiteral("手动代理必须填写主机，已恢复原值。"));
        } else if (proxyMode != m_initial.proxyMode) {
            revertCombo(m_proxyMode, m_initial.proxyMode);
            noteError(kTabNetwork,
                      QStringLiteral("手动代理必须填写主机，代理模式已恢复原值。"));
        }
    }
    const QString saveDir = m_saveDir->text().trimmed();
    if (saveDir != m_initial.saveDir && !saveDir.isEmpty()
        && !QFileInfo(saveDir).isDir() && !QDir().mkpath(saveDir)) {
        revertEdit(m_saveDir, m_initial.saveDir);
        noteError(kTabSave,
                  QStringLiteral("保存目录不存在且无法创建，已恢复原值：%1")
                      .arg(QDir::toNativeSeparators(saveDir)));
    }
    const QString silentDir = m_silentDir->text().trimmed();
    if (silentDir != m_initial.silentCaptureDir && !silentDir.isEmpty()
        && !QFileInfo(silentDir).isDir() && !QDir().mkpath(silentDir)) {
        revertEdit(m_silentDir, m_initial.silentCaptureDir);
        noteError(kTabSave,
                  QStringLiteral("静默截图目录不存在且无法创建，已恢复原值：%1")
                      .arg(QDir::toNativeSeparators(silentDir)));
    }

    // ---- 合并：重读磁盘配置，只覆盖本对话框改动过的字段 ----
    AppSettings merged;
    merged.load();
    auto apply = [](auto& field, const auto& uiValue, const auto& initialValue) {
        if (uiValue != initialValue)
            field = uiValue;
    };
    apply(merged.language, m_language->currentData().toString(), m_initial.language);
    apply(merged.desktopSprite, m_desktopSprite->isChecked(), m_initial.desktopSprite);
    apply(merged.accent, m_accentCombo->currentData().toString(), m_initial.accent);
    apply(merged.hideWindowsOnCapture, m_hideOnCapture->isChecked(),
          m_initial.hideWindowsOnCapture);
    apply(merged.autoStart, m_autoStart->currentData().toString(), m_initial.autoStart);
    apply(merged.autoBackupConfig, m_autoBackup->isChecked(), m_initial.autoBackupConfig);
    apply(merged.hotkeySnip, static_cast<KeyCaptureButton*>(m_snipKeyBtn)->value(),
          m_initial.hotkeySnip);
    apply(merged.hotkeyPinClipboard, static_cast<KeyCaptureButton*>(m_pinKeyBtn)->value(),
          m_initial.hotkeyPinClipboard);
    apply(merged.hotkeyTextTrans, static_cast<KeyCaptureButton*>(m_textKeyBtn)->value(),
          m_initial.hotkeyTextTrans);
    apply(merged.hotkeyOcrClipboard, static_cast<KeyCaptureButton*>(m_ocrKeyBtn)->value(),
          m_initial.hotkeyOcrClipboard);
    apply(merged.ocrModel, m_ocrModel->currentData().toString(), m_initial.ocrModel);
    apply(merged.translator, m_engine->currentData().toString(), m_initial.translator);
    apply(merged.aiProtocol, m_aiProtocol->currentData().toString(), m_initial.aiProtocol);
    apply(merged.aiBaseUrl, m_aiBaseUrl->text().trimmed(), m_initial.aiBaseUrl);
    apply(merged.aiApiKey, m_aiApiKey->text().trimmed(), m_initial.aiApiKey);
    apply(merged.aiModel, m_aiModel->currentText().trimmed(), m_initial.aiModel);
    {
        QString model = m_localModel->text().trimmed();
        if (model.isEmpty()) {
            model = LocalServer::defaultModelName();
            revertEdit(m_localModel, model); // 控件与落盘值一致，避免反复判脏
        }
        apply(merged.localModelPath, model, m_initial.localModelPath);
    }
    apply(merged.localThreads, m_localThreads->value(), m_initial.localThreads);
    apply(merged.targetLang, m_targetLang->currentData().toString(), m_initial.targetLang);
    apply(merged.fallbackLang, m_fallbackLang->currentData().toString(), m_initial.fallbackLang);
    apply(merged.proxyMode, m_proxyMode->currentData().toString(), m_initial.proxyMode);
    apply(merged.proxyHost, m_proxyHost->text().trimmed(), m_initial.proxyHost);
    apply(merged.proxyPort, m_proxyPort->value(), m_initial.proxyPort);
    apply(merged.captureDelaySec, m_captureDelay->currentData().toInt(),
          m_initial.captureDelaySec);
    apply(merged.silentCapture, m_silentCapture->isChecked(), m_initial.silentCapture);
    apply(merged.silentCaptureDir, m_silentDir->text().trimmed(),
          m_initial.silentCaptureDir);
    apply(merged.captureActionCopy, m_actionCopy->isChecked(), m_initial.captureActionCopy);
    apply(merged.captureActionOcr, m_actionOcr->isChecked(), m_initial.captureActionOcr);
    apply(merged.captureActionPin, m_actionPin->isChecked(), m_initial.captureActionPin);
    apply(merged.captureActionSave, m_actionSave->isChecked(), m_initial.captureActionSave);
    apply(merged.historyLimit, m_historyLimit->value(), m_initial.historyLimit);
    apply(merged.glossaryEnabled, m_glossary->isChecked(), m_initial.glossaryEnabled);
    apply(merged.saveDir, m_saveDir->text().trimmed(), m_initial.saveDir);
    {
        CloudSyncSettings cloud = cloudSettingsNormalized();
        if (cloud != m_initial.cloudSync) {
            // 保留磁盘上最新的 lastSync（可能刚被同步引擎回写）
            cloud.lastSyncAt = merged.cloudSync.lastSyncAt;
            cloud.lastSyncStatus = merged.cloudSync.lastSyncStatus;
            merged.cloudSync = cloud;
            if (cloud.enabled && !cloud.validationError().isEmpty())
                noteWarning(kTabCloud,
                            QStringLiteral("云同步设置已保存，但尚不可用：%1")
                                .arg(cloud.validationError()));
        }
    }

    QString error;
    if (!merged.sync(&error)) {
        // 控件保留新值、快照不更新，下一次改动/关窗会重试落盘
        showStatus(m_pages->currentIndex(),
                   QStringLiteral("写入配置失败：%1").arg(error), true);
        return false;
    }
    *m_settings = merged;
    m_initial = merged;
    if (m_cloudCard) {
        m_cloudCard->setProxy(SyncEngine::proxyFromSettings(
            merged.proxyMode, merged.proxyHost, merged.proxyPort));
        m_cloudCard->setLastSync(merged.cloudSync.lastSyncAt,
                                 merged.cloudSync.lastSyncStatus);
    }
    refreshStatusCards();
    emit settingsChanged(); // 总控据此重载热键/OCR/自启/代理/精灵，与原保存生效路径一致

    if (errorPage >= 0)
        showStatus(errorPage, errorText, true);
    else if (warningPage >= 0)
        showStatus(warningPage, warningText, true);
    else
        showStatus(m_pages->currentIndex(), QStringLiteral("已保存"), false);
    Q_UNUSED(kTabGeneral);
    return true;
}
