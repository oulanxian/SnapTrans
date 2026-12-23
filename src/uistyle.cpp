#include "uistyle.h"

#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QEvent>
#include <QGraphicsDropShadowEffect>
#include <QListView>
#include <QMenu>
#include <QStyledItemDelegate>
#include <QUrl>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFile>
#include <QFrame>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QPushButton>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStyle>
#include <QStyleFactory>

#include <cmath>

namespace {

const char kStyleSheet[] = R"QSS(
/* ---------- 窗口与文字 ---------- */
QWidget[appWindow="true"] { background: #EDF5F7; }

QLabel[role="title"] { font-size: 17px; font-weight: 700; color: #14232B; background: transparent; }
QLabel[role="panelTitle"] { font-size: 15px; font-weight: 700; color: #14232B; background: transparent; }
QLabel[role="subtitle"] { font-size: 11px; color: #6E828C; background: transparent; }
QLabel[role="section"] { font-size: 12px; font-weight: 600; color: #2E424C; background: transparent; }
QLabel[role="hint"] { font-size: 11px; color: #6E828C; background: transparent; }
QLabel[role="muted"] { font-size: 11px; color: #7E939E; background: transparent; }
QLabel[role="badge"] {
    font-size: 10px; color: __ACC_D__; background: #E0F2F5;
    border: 1px solid #BFE3EA; border-radius: 8px; padding: 1px 8px;
}
QLabel[role="status"] { font-size: 11px; color: #5F7681; background: transparent; }
QLabel[role="status"][error="true"] { color: #D64545; }

/* ---------- 按钮 ---------- */
QPushButton {
    background: #FFFFFF; color: #1C2B33; border: 1px solid #C9DCE2; border-radius: 5px;
    padding: 4px 12px; min-height: 16px;
}
QPushButton:hover { background: #EEF7F9; border-color: #8FC7D4; color: __ACC_D__; }
QPushButton:pressed { background: #DFF0F4; border-color: #5FB0C4; }
QPushButton:focus { border-color: __ACC__; }
QPushButton[capture="true"] { font-weight: 600; color: __ACC_D__; background: #F4FAFB; }
QPushButton[capture="true"]:hover { background: #E8F4F7; }
QPushButton[listening="true"] { background: #E2F1F5; border-color: __ACC__; color: __ACC_D__; }
QPushButton:disabled { background: #F5F7FA; border-color: #DEE9EC; color: #9DB2BA; }
QPushButton[variant="primary"] {
    background: __ACC__; border-color: __ACC__; color: #FFFFFF; font-weight: 600;
}
QPushButton[variant="primary"]:hover { background: __ACC_H__; border-color: __ACC_H__; color: #FFFFFF; }
QPushButton[variant="primary"]:pressed { background: __ACC_P__; border-color: __ACC_P__; color: #FFFFFF; }
QPushButton[variant="primary"]:disabled {
    background: #A9D2DE; border-color: #A9D2DE; color: #FFFFFF;
}
QPushButton[variant="ghost"] { background: transparent; border-color: transparent; color: #546E79; }
QPushButton[variant="ghost"]:hover { background: #E3EEF1; border-color: transparent; color: #1C2B33; }
QPushButton[variant="ghost"]:pressed { background: #D5E6EA; }
QPushButton[variant="ghost"]:disabled { background: transparent; border-color: transparent; color: #A9BCC2; }

/* ---------- 输入控件 ---------- */
QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox, QPlainTextEdit, QTextEdit {
    background: #FFFFFF; color: #1C2B33; border: 1px solid #C9DCE2; border-radius: 6px;
    selection-background-color: __ACC__; selection-color: #FFFFFF;
}
QLineEdit, QSpinBox, QDoubleSpinBox { padding: 3px 10px; min-height: 24px; }
QPlainTextEdit, QTextEdit { padding: 7px; }
QLineEdit:hover, QComboBox:hover, QSpinBox:hover, QDoubleSpinBox:hover,
QPlainTextEdit:hover, QTextEdit:hover { border-color: #A5CBD6; }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus,
QPlainTextEdit:focus, QTextEdit:focus { border: 1px solid __ACC__; }
QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled,
QPlainTextEdit:disabled, QTextEdit:disabled {
    background: #EDF5F7; color: #93A8B0; border-color: #DEE9EC;
}
/* 下拉框本体：与输入框同高同圆角，右侧统一线性小三角 */
QComboBox { padding: 3px 32px 3px 10px; min-height: 24px; border-radius: 6px; }
QComboBox:on { border-color: __ACC__; }
QComboBox::drop-down {
    subcontrol-origin: padding; subcontrol-position: center right;
    width: 28px; border: none; background: transparent;
}
/* 箭头不用 QSS image：::down-arrow 的 image 在 Fusion 下会被画到控件正中
   且不替代原生箭头（实测双箭头）；原生箭头在此关掉，改由 styleComboBox
   覆盖一个线性小三角标签（位置/展开/禁用状态代码可控）。 */
QComboBox::down-arrow { image: none; width: 0; height: 0; }
QComboBox QLineEdit { border: none; background: transparent; padding: 0; min-height: 0; }
/* 下拉弹出层：白底圆角卡片（行渲染由 delegate 负责，此处只定容器） */
QComboBox QAbstractItemView {
    background: #FFFFFF; border: 1px solid #C9DCE2; border-radius: 10px; padding: 5px;
    outline: 0; selection-background-color: transparent; selection-color: #1C2B33;
}
QComboBox QAbstractItemView::item { padding: 0; min-height: 30px; border: none; }
QCheckBox { spacing: 7px; color: #24363F; background: transparent; }

/* ---------- 桌面精灵小窗 ---------- */
QFrame#spritePanel { background: #F4F8FA; border: 1px solid #CBE0E6; border-radius: 12px; }
QFrame#spritePanel QLabel[role="section"] { font-size: 12px; font-weight: 600; }
QFrame#spritePanel QPlainTextEdit {
    background: #FFFFFF; border: 1px solid #DCE9ED; border-radius: 7px; padding: 8px;
}
QFrame#spritePanel QPlainTextEdit:focus { border: 1px solid __ACC__; }
QFrame#spritePanel QPushButton { padding: 4px 11px; }
QFrame#spritePanel QPushButton[variant="primary"] { padding: 4px 13px; }
QFrame#spritePanel QPushButton[variant="ghost"] { padding: 4px 9px; }
QFrame#spritePanel QPushButton[segment="true"] {
    background: #E0EDF0; border: 1px solid transparent; color: #546E79;
    padding: 4px 12px; font-weight: 600;
}
QFrame#spritePanel QPushButton[segment="true"]:hover { background: #D2E5EA; color: #1C2B33; }
QFrame#spritePanel QPushButton[segment="true"]:checked {
    background: #FFFFFF; border: 1px solid #8FC7D4; color: __ACC_D__;
}

/* ---------- 卡片与文本区 ---------- */
QFrame#card { background: #FFFFFF; border: 1px solid #DCE9ED; border-radius: 8px; }
QFrame#card QLabel { background: transparent; }
QFrame#card QPlainTextEdit {
    background: #F8FBFC; border: 1px solid #E2ECEF; border-radius: 7px; padding: 8px;
}
QFrame#card QPlainTextEdit:focus { background: #FFFFFF; border: 1px solid __ACC__; }

/* ---------- 标签页 ---------- */
QTabWidget::pane { border: none; background: transparent; top: 2px; }
QTabBar { background: transparent; }
QTabBar::tab {
    background: transparent; color: #546E79; padding: 6px 16px; margin-right: 4px;
    border: 1px solid transparent; border-radius: 6px; min-width: 48px;
}
QTabBar::tab:hover { background: #E3EEF1; color: #1C2B33; }
QTabBar::tab:selected {
    background: #FFFFFF; color: __ACC__; font-weight: 600; border: 1px solid #CFE2E8;
}

/* ---------- 菜单 / 提示 ---------- */
QMenu {
    background: #FFFFFF; border: 1px solid #CBDEE4; border-radius: 10px;
    padding: 5px; color: #1C2B33;
}
QMenu::item {
    padding: 6px 26px 6px 54px; min-height: 16px; border-radius: 6px;
    background: transparent; color: #1C2B33;
}
QMenu::item:selected { background: #E2F1F5; color: __ACC_D__; }
QMenu::item:checked { background: #D8EEF3; color: __ACC_D__; font-weight: 600; }
QMenu::item:checked:selected { background: #C9E7EF; }
QMenu::item:disabled { color: #9DB2BA; background: transparent; }
QMenu::separator { height: 1px; background: #DFEBEE; margin: 4px 12px; }
QMenu::icon { left: 28px; }
QMenu::indicator { width: 14px; height: 14px; left: 10px; }
QMenu::indicator:checked { border-image: url(__CHECK__) 0 0 0 0 stretch stretch; }
QMenu::right-arrow { image: url(__CHEVRON_RIGHT__); width: 12px; height: 12px; right: 10px; }
QToolTip { background: #1D2E36; color: #EFF6F8; border: none; padding: 5px 8px; }

/* ---------- 滚动条 ---------- */
QScrollBar:vertical { background: transparent; width: 8px; margin: 4px 2px; }
QScrollBar::handle:vertical { background: #B9CED6; border-radius: 3px; min-height: 28px; }
QScrollBar::handle:vertical:hover { background: #8FB4C0; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle:horizontal { background: #B9CED6; border-radius: 4px; min-width: 28px; }
QScrollBar::handle:horizontal:hover { background: #9DBAC4; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }
QPushButton[variant="icon"] {
    background: transparent; border: 1px solid transparent; border-radius: 6px;
    padding: 4px 8px; color: #546E79;
}
QPushButton[variant="icon"]:hover { background: #E3EEF1; color: __ACC_D__; }
QPushButton[variant="icon"]:pressed { background: #D5E6EA; }
QPushButton[variant="icon"]:disabled { color: #A9BCC2; background: transparent; }
)QSS";

} // namespace

namespace UiStyle {
namespace {

// 前置声明：apply() 生成 QSS 箭头/对勾小图时复用线性图标渲染（定义在下方）。
QPixmap renderLineIcon(const QString& name, const QColor& color, int size);
void drawLineGlyph(QPainter& p, const QString& name);

// 下拉列表行渲染：36px 行高、圆角底、图标+文字左对齐、当前项蓝青底+右侧对勾、
// 悬停浅蓝青、禁用灰。QSS 画不出右侧对勾与逐行圆角，故用 delegate。
class ComboItemDelegate : public QStyledItemDelegate
{
public:
    explicit ComboItemDelegate(QComboBox* combo, QObject* parent = nullptr)
        : QStyledItemDelegate(parent), m_combo(combo)
    {
    }

    QSize sizeHint(const QStyleOptionViewItem& option,
                   const QModelIndex& index) const override
    {
        QSize s = QStyledItemDelegate::sizeHint(option, index);
        s.setHeight(30);
        s.setWidth(s.width() + 38); // 左内边距 + 右侧对勾位
        return s;
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QRect r = option.rect.adjusted(2, 1, -2, -1);
        const bool enabled = index.flags() & Qt::ItemIsEnabled;
        const bool current = m_combo && index.row() == m_combo->currentIndex();
        const bool hovered = option.state & QStyle::State_MouseOver;
        const bool selected = option.state & QStyle::State_Selected;

        QColor bg;
        if (current)
            bg = QColor(0xD8, 0xEE, 0xF3);
        else if (hovered || selected)
            bg = QColor(0xE9, 0xF4, 0xF7);
        if (bg.isValid()) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(bg);
            painter->drawRoundedRect(r, 6, 6);
        }

        const QColor textColor = !enabled ? QColor(0x9D, 0xB2, 0xBA)
                                 : current ? QColor(0x0E, 0x6E, 0x8C)
                                           : QColor(0x1C, 0x2B, 0x33);
        int x = r.left() + 11;
        const QIcon icon = index.data(Qt::DecorationRole).value<QIcon>();
        if (!icon.isNull()) {
            const QPixmap pm = icon.pixmap(QSize(16, 16),
                                           enabled ? QIcon::Normal : QIcon::Disabled);
            painter->drawPixmap(QPoint(x, r.center().y() - 8), pm);
            x += 22;
        }
        QFont font = option.font;
        font.setBold(current);
        painter->setFont(font);
        painter->setPen(textColor);
        const QRect textRect(x, r.top(), r.right() - x - 26, r.height());
        painter->drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
                          option.fontMetrics.elidedText(
                              index.data(Qt::DisplayRole).toString(),
                              Qt::ElideRight, textRect.width()));
        if (current) { // 右侧对勾
            painter->translate(r.right() - 22, r.center().y() - 7);
            painter->scale(14.0 / 24.0, 14.0 / 24.0);
            QPen pen(QColor(0x14, 0x88, 0xA6), 2.4, Qt::SolidLine,
                     Qt::RoundCap, Qt::RoundJoin);
            painter->setPen(pen);
            painter->setBrush(Qt::NoBrush);
            drawLineGlyph(*painter, QStringLiteral("check"));
        }
        painter->restore();
    }

private:
    QComboBox* m_combo;
};

// 下拉框右侧线性小三角标签：定位/展开翻转/禁用灰，鼠标穿透不挡点击。
void updateComboArrow(QComboBox* combo, bool open)
{
    if (!combo)
        return;
    auto* arrow = combo->findChild<QLabel*>(QStringLiteral("snapComboArrow"),
                                             Qt::FindDirectChildrenOnly);
    if (!arrow)
        return;
    const QColor color = !combo->isEnabled() ? QColor(0xB9, 0xCE, 0xD6)
                         : open              ? QColor(0x14, 0x88, 0xA6)
                                             : QColor(0x54, 0x6E, 0x79);
    arrow->setPixmap(renderLineIcon(open ? QStringLiteral("chevron-up")
                                         : QStringLiteral("chevron-down"),
                                    color, 14));
    arrow->setFixedSize(14, 14);
    arrow->move(combo->width() - 21, (combo->height() - 14) / 2);
    arrow->raise();
    arrow->show();
}

// 全局下拉抛光：所有 QComboBox / QMenu 首次 Polish 时自动套统一弹出层，
// 覆盖设置、精灵小窗、结果面板、翻译窗、历史、贴图、托盘等全部入口。
class DropdownPolisher : public QObject
{
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* obj, QEvent* event) override
    {
        if (event->type() == QEvent::Polish) {
            if (auto* combo = qobject_cast<QComboBox*>(obj))
                styleComboBox(combo);
            else if (auto* menu = qobject_cast<QMenu*>(obj)) {
                if (!menu->property("snapMenuStyled").toBool())
                    styleMenu(menu, false);
            }
        } else if (event->type() == QEvent::Show
                   || event->type() == QEvent::Hide) {
            // 下拉弹出窗：半透明底让圆角外不露方角；箭头随展开/收起翻转
            if (auto* view = qobject_cast<QListView*>(obj);
                view && view->objectName() == QLatin1String("snapComboView")) {
                if (event->type() == QEvent::Show) {
                    if (QWidget* win = view->window(); win && win != view) {
                        win->setAttribute(Qt::WA_TranslucentBackground);
                        win->setStyleSheet(QStringLiteral("background:transparent;"));
                    }
                }
                if (auto* combo = qobject_cast<QComboBox*>(
                        view->property("snapCombo").value<QObject*>()))
                    updateComboArrow(combo, event->type() == QEvent::Show);
            }
        } else if (event->type() == QEvent::Resize
                   || event->type() == QEvent::EnabledChange) {
            if (auto* combo = qobject_cast<QComboBox*>(obj))
                updateComboArrow(combo, false);
        }
        return QObject::eventFilter(obj, event);
    }
};

} // namespace

void styleComboBox(QComboBox* combo)
{
    if (!combo || combo->property("snapComboStyled").toBool())
        return;
    combo->setProperty("snapComboStyled", true);
    combo->setMaxVisibleItems(8);
    combo->setCursor(Qt::PointingHandCursor);
    auto* arrow = new QLabel(combo);
    arrow->setObjectName(QStringLiteral("snapComboArrow"));
    arrow->setAttribute(Qt::WA_TransparentForMouseEvents);
    arrow->setStyleSheet(QStringLiteral("background:transparent; border:none;"));
    updateComboArrow(combo, false);
    auto* view = new QListView(combo);
    view->setObjectName(QStringLiteral("snapComboView"));
    view->setProperty("snapCombo", QVariant::fromValue<QObject*>(combo));
    view->setItemDelegate(new ComboItemDelegate(combo, view));
    view->setUniformItemSizes(true);
    view->setMouseTracking(true);
    view->setFrameShape(QFrame::NoFrame);
    view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    view->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    view->setSelectionMode(QAbstractItemView::SingleSelection);
    // 弹出后 view 不再是 combo 的子控件，全局 QComboBox QAbstractItemView
    // 选择器匹配不到，必须给 view 本体写显式样式（白底圆角卡片+细滚动条）。
    view->setStyleSheet(QStringLiteral(
        "QListView#snapComboView { background:#FFFFFF; border:1px solid #C9DCE2;"
        "  border-radius:10px; padding:5px; outline:0; }"
        "QListView#snapComboView::item { border:none; padding:0; }"
        "QListView#snapComboView QScrollBar:vertical { background:transparent;"
        "  width:8px; margin:4px 2px; }"
        "QListView#snapComboView QScrollBar::handle:vertical { background:#B9CED6;"
        "  border-radius:3px; min-height:28px; }"
        "QListView#snapComboView QScrollBar::handle:vertical:hover { background:#8FB4C0; }"
        "QListView#snapComboView QScrollBar::add-line:vertical,"
        "QListView#snapComboView QScrollBar::sub-line:vertical { height:0; }"
        "QListView#snapComboView QScrollBar::add-page:vertical,"
        "QListView#snapComboView QScrollBar::sub-page:vertical { background:transparent; }"));
    auto* shadow = new QGraphicsDropShadowEffect(view);
    shadow->setBlurRadius(24);
    shadow->setOffset(0, 6);
    shadow->setColor(QColor(20, 50, 62, 70));
    view->setGraphicsEffect(shadow);
    combo->setView(view);
}

namespace {

// 有图标的 checkable 菜单项 Qt 不画 indicator 对勾（图标占了对勾列），
// 展开时把对勾徽标合成到图标右下角，选中态一眼可见；无图标项走 QSS 对勾。
void refreshMenuCheckBadges(QMenu* menu)
{
    for (QAction* act : menu->actions()) {
        if (QMenu* sub = act->menu()) {
            if (!sub->property("snapBadgeHook").toBool()) {
                sub->setProperty("snapBadgeHook", true);
                QObject::connect(sub, &QMenu::aboutToShow, sub,
                                 [sub] { refreshMenuCheckBadges(sub); });
            }
            continue;
        }
        if (!act->isCheckable() || act->icon().isNull())
            continue;
        if (!act->property("snapOrigIcon").isValid())
            act->setProperty("snapOrigIcon",
                             QVariant::fromValue(act->icon()));
        const QIcon orig = act->property("snapOrigIcon").value<QIcon>();
        if (!act->isChecked()) {
            act->setIcon(orig);
            continue;
        }
        QPixmap pm(40, 40);
        pm.setDevicePixelRatio(2.0);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.drawPixmap(QPoint(0, 0), orig.pixmap(QSize(20, 20)));
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x14, 0x88, 0xA6));
        p.drawEllipse(QPointF(15.5, 15.5), 4.8, 4.8);
        p.translate(11.5, 11.5);
        p.scale(8.0 / 24.0, 8.0 / 24.0);
        QPen pen(Qt::white, 3.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        drawLineGlyph(p, QStringLiteral("check"));
        p.end();
        act->setIcon(QIcon(pm));
    }
}

} // namespace

void styleMenu(QMenu* menu, bool dark)
{
    if (!menu)
        return;
    menu->setProperty("snapMenuStyled", true);
    menu->setAttribute(Qt::WA_TranslucentBackground);
    if (!menu->property("snapBadgeHook").toBool()) {
        menu->setProperty("snapBadgeHook", true);
        QObject::connect(menu, &QMenu::aboutToShow, menu,
                         [menu] { refreshMenuCheckBadges(menu); });
    }
    if (menu->minimumWidth() < 170)
        menu->setMinimumWidth(170);
    auto* shadow = new QGraphicsDropShadowEffect(menu);
    shadow->setBlurRadius(22);
    shadow->setOffset(0, 5);
    shadow->setColor(dark ? QColor(0, 0, 0, 140) : QColor(20, 50, 62, 55));
    menu->setGraphicsEffect(shadow);
    if (dark) {
        // 深色版与截图工具栏同风格；箭头/对勾小图由 apply() 生成的
        // 全局 QSS 占位符同源文件（浅色版），深底上改用亮色变体路径。
        const QString dir = QDir(QStandardPaths::writableLocation(
                                     QStandardPaths::TempLocation))
                                .filePath(QStringLiteral("snaptrans-ui"));
        const QString check = QDir(dir).filePath(QStringLiteral("check-light.png"));
        const QString arrow = QDir(dir).filePath(QStringLiteral("chevron-right-light.png"));
        menu->setStyleSheet(QStringLiteral(
            "QMenu { background:#232833; border:1px solid #3D4454; border-radius:10px;"
            "  padding:5px; color:#E8EDF4; }"
            "QMenu::item { padding:6px 26px 6px 54px; min-height:16px; border-radius:6px;"
            "  background:transparent; color:#E8EDF4; }"
            "QMenu::item:selected { background:#2E3B4A; color:#FFFFFF; }"
            "QMenu::item:checked { background:#1E4457; color:#7FD4F2; font-weight:600; }"
            "QMenu::item:checked:selected { background:#26536B; }"
            "QMenu::item:disabled { color:#7C8896; background:transparent; }"
            "QMenu::separator { height:1px; background:#3D4454; margin:4px 12px; }"
            "QMenu::icon { left:28px; }"
            "QMenu::indicator { width:14px; height:14px; left:10px; }"
            "QMenu::indicator:checked { border-image:url(%1) 0 0 0 0 stretch stretch; }"
            "QMenu::right-arrow { image:url(%2); width:12px; height:12px; right:10px; }")
                                .arg(check, arrow));
    } else {
        // 浅色菜单同样写显式样式：半透明底下全局 QSS 的背景不填充，
        // 只靠全局样式会透出底下窗口（贴图/托盘菜单实测）。
        const QString dir = QDir(QStandardPaths::writableLocation(
                                     QStandardPaths::TempLocation))
                                .filePath(QStringLiteral("snaptrans-ui"));
        const QString check = QDir(dir).filePath(QStringLiteral("check.png"));
        const QString arrow = QDir(dir).filePath(QStringLiteral("chevron-right.png"));
        menu->setStyleSheet(QStringLiteral(
            "QMenu { background:#FFFFFF; border:1px solid #CBDEE4; border-radius:10px;"
            "  padding:5px; color:#1C2B33; }"
            "QMenu::item { padding:6px 26px 6px 54px; min-height:16px; border-radius:6px;"
            "  background:transparent; color:#1C2B33; }"
            "QMenu::item:selected { background:#E2F1F5; color:__ACC_D__; }"
            "QMenu::item:checked { background:#D8EEF3; color:__ACC_D__; font-weight:600; }"
            "QMenu::item:checked:selected { background:#C9E7EF; }"
            "QMenu::item:disabled { color:#9DB2BA; background:transparent; }"
            "QMenu::separator { height:1px; background:#DFEBEE; margin:4px 12px; }"
            "QMenu::icon { left:28px; }"
            "QMenu::indicator { width:14px; height:14px; left:10px; }"
            "QMenu::indicator:checked { border-image:url(%1) 0 0 0 0 stretch stretch; }"
            "QMenu::right-arrow { image:url(%2); width:12px; height:12px; right:10px; }")
                                .arg(check, arrow));
    }
}

namespace {

// 强调色预设与运行时状态：setAccent 重建调色板与 QSS，全部窗口即时生效。
struct AccentTheme {
    const char* name;
    const char* label;
    quint32 rgb;
};
const AccentTheme kAccents[] = {
    {"teal", "蓝青（默认）", 0x1488A6},
    {"indigo", "靛蓝", 0x5B5BD6},
    {"violet", "紫罗兰", 0x8B5CF6},
    {"green", "松绿", 0x2F9E6E},
    {"graphite", "石墨", 0x5A6472},
};
QString g_accentName = QStringLiteral("teal");

const AccentTheme* accentFor(const QString& name)
{
    for (const AccentTheme& a : kAccents)
        if (name == QLatin1String(a.name))
            return &a;
    return &kAccents[0];
}

} // namespace

void apply(QApplication& app)
{
    if (QStyle* fusion = QStyleFactory::create(QStringLiteral("Fusion")))
        app.setStyle(fusion);

    QFont font;
    font.setFamilies({QStringLiteral("Microsoft YaHei UI"),
                      QStringLiteral("PingFang SC"),
                      QStringLiteral("Noto Sans CJK SC"),
                      QStringLiteral("sans-serif")});
    font.setPointSizeF(9.0);
    app.setFont(font);

    setAccent(app, g_accentName);
}

void setAccent(QApplication& app, const QString& name)
{
    const AccentTheme* theme = accentFor(name);
    g_accentName = QLatin1String(theme->name);
    const QColor accent(theme->rgb);

    QPalette pal;
    const QColor window(0xED, 0xF5, 0xF7);
    const QColor base(0xFF, 0xFF, 0xFF);
    const QColor text(0x1C, 0x2B, 0x33);
    pal.setColor(QPalette::Window, window);
    pal.setColor(QPalette::WindowText, text);
    pal.setColor(QPalette::Base, base);
    pal.setColor(QPalette::AlternateBase, QColor(0xF0, 0xF7, 0xF9));
    pal.setColor(QPalette::ToolTipBase, QColor(0x1D, 0x2E, 0x36));
    pal.setColor(QPalette::ToolTipText, QColor(0xEF, 0xF6, 0xF8));
    pal.setColor(QPalette::Text, text);
    pal.setColor(QPalette::Button, base);
    pal.setColor(QPalette::ButtonText, text);
    pal.setColor(QPalette::BrightText, Qt::white);
    pal.setColor(QPalette::Highlight, accent);
    pal.setColor(QPalette::HighlightedText, Qt::white);
    pal.setColor(QPalette::PlaceholderText, QColor(0x8A, 0x9F, 0xA8));
    pal.setColor(QPalette::Mid, QColor(0xC9, 0xDC, 0xE2));
    pal.setColor(QPalette::Midlight, QColor(0xE2, 0xEC, 0xEF));
    pal.setColor(QPalette::Dark, QColor(0xAC, 0xC6, 0xCF));
    pal.setColor(QPalette::Light, Qt::white);
    pal.setColor(QPalette::Shadow, QColor(0x9E, 0xB8, 0xC0));
    pal.setColor(QPalette::Link, accent);
    pal.setColor(QPalette::LinkVisited, QColor(0x0E, 0x6E, 0x8C));
    pal.setColor(QPalette::Disabled, QPalette::Text, QColor(0x9D, 0xB2, 0xBA));
    pal.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(0x9D, 0xB2, 0xBA));
    pal.setColor(QPalette::Disabled, QPalette::WindowText, QColor(0x9D, 0xB2, 0xBA));
    pal.setColor(QPalette::Disabled, QPalette::Base, QColor(0xED, 0xF3, 0xF5));
    pal.setColor(QPalette::Disabled, QPalette::Button, QColor(0xED, 0xF3, 0xF5));
    app.setPalette(pal);

    // 下拉箭头/对勾小图：代码绘制落临时目录供 QSS url() 引用，
    // 避免往仓库塞二进制图；与 lineIcon 同一套线性字形。
    const QString assetDir = QDir(QStandardPaths::writableLocation(
                                      QStandardPaths::TempLocation))
                                 .filePath(QStringLiteral("snaptrans-ui"));
    QDir().mkpath(assetDir);
    auto asset = [&assetDir](const QString& file, const QString& glyph,
                             const QColor& color) {
        const QString path = QDir(assetDir).filePath(file);
        renderLineIcon(glyph, color, 28).save(path, "PNG");
        return path; // QSS url() 用本地路径，file:// 形式 Qt 不加载
    };
    QString qss = QString::fromUtf8(kStyleSheet);
    // 强调色占位符：hover/pressed 由基础色加深派生，保证任何预设下对比关系一致
    qss.replace(QStringLiteral("__ACC_D__"), accent.darker(135).name());
    qss.replace(QStringLiteral("__ACC_P__"), accent.darker(155).name());
    qss.replace(QStringLiteral("__ACC_H__"), accent.darker(112).name());
    qss.replace(QStringLiteral("__ACC__"), accent.name());
    qss.replace(QStringLiteral("__CHEVRON_UP__"),
                asset(QStringLiteral("chevron-up.png"),
                      QStringLiteral("chevron-up"), accent));
    qss.replace(QStringLiteral("__CHEVRON_DISABLED__"),
                asset(QStringLiteral("chevron-down-disabled.png"),
                      QStringLiteral("chevron-down"), QColor(0xB9, 0xCE, 0xD6)));
    qss.replace(QStringLiteral("__CHEVRON_RIGHT__"),
                asset(QStringLiteral("chevron-right.png"),
                      QStringLiteral("chevron-right"), QColor(0x54, 0x6E, 0x79)));
    qss.replace(QStringLiteral("__CHEVRON__"),
                asset(QStringLiteral("chevron-down.png"),
                      QStringLiteral("chevron-down"), QColor(0x54, 0x6E, 0x79)));
    qss.replace(QStringLiteral("__CHECK__"),
                asset(QStringLiteral("check.png"), QStringLiteral("check"), accent));
    // 深色菜单变体（styleMenu dark 引用同一目录）
    asset(QStringLiteral("check-light.png"), QStringLiteral("check"),
          QColor(0x7F, 0xD4, 0xF2));
    asset(QStringLiteral("chevron-right-light.png"),
          QStringLiteral("chevron-right"), QColor(0xC7, 0xD2, 0xDE));
    app.setStyleSheet(qss);

    // 全应用下拉/菜单统一抛光（只装一次）
    if (!app.property("snapDropdownPolisher").toBool()) {
        app.setProperty("snapDropdownPolisher", true);
        app.installEventFilter(new DropdownPolisher(&app));
    }
}

QString accentName()
{
    return g_accentName;
}

namespace {

// 在 24x24 视图框内以描边绘制线性图标；pen 已由调用方设置。
void drawLineGlyph(QPainter& p, const QString& name)
{
    auto line = [&p](qreal x1, qreal y1, qreal x2, qreal y2) {
        p.drawLine(QPointF(x1, y1), QPointF(x2, y2));
    };
    auto rect = [&p](qreal x, qreal y, qreal w, qreal h, qreal r = 2) {
        p.drawRoundedRect(QRectF(x, y, w, h), r, r);
    };
    if (name == QLatin1String("camera")) {
        rect(3, 7, 18, 13, 2.5);
        line(8.5, 7, 10, 4.5); line(10, 4.5, 14, 4.5); line(14, 4.5, 15.5, 7);
        p.drawEllipse(QPointF(12, 13.5), 3.4, 3.4);
    } else if (name == QLatin1String("text")) {
        line(5, 5, 19, 5); line(12, 5, 12, 19); line(8.5, 19, 15.5, 19);
    } else if (name == QLatin1String("scan")) {
        line(4, 8, 4, 5); line(4, 5, 7, 5);
        line(17, 5, 20, 5); line(20, 5, 20, 8);
        line(20, 16, 20, 19); line(20, 19, 17, 19);
        line(7, 19, 4, 19); line(4, 19, 4, 16);
        line(7, 10, 17, 10); line(7, 14, 14, 14);
    } else if (name == QLatin1String("pin")) {
        line(12, 3, 12, 13);
        QPainterPath path;
        path.moveTo(7, 13); path.lineTo(17, 13); path.lineTo(14.5, 7.5);
        path.lineTo(9.5, 7.5); path.closeSubpath();
        p.drawPath(path);
        line(12, 13, 12, 21);
    } else if (name == QLatin1String("settings")) {
        p.drawEllipse(QPointF(12, 12), 3.2, 3.2);
        for (int i = 0; i < 8; ++i) {
            const qreal a = i * 3.14159265 / 4.0;
            line(12 + 5.6 * std::cos(a), 12 + 5.6 * std::sin(a),
                 12 + 8.4 * std::cos(a), 12 + 8.4 * std::sin(a));
        }
    } else if (name == QLatin1String("folder")) {
        QPainterPath path;
        path.moveTo(3, 18); path.lineTo(3, 7); path.lineTo(9, 7);
        path.lineTo(11, 9.5); path.lineTo(21, 9.5); path.lineTo(21, 18);
        path.closeSubpath();
        p.drawPath(path);
    } else if (name == QLatin1String("refresh")) {
        p.drawArc(QRectF(4.5, 4.5, 15, 15), 40 * 16, 290 * 16);
        line(19.5, 4, 19.5, 8.5); line(19.5, 8.5, 15, 8.5);
    } else if (name == QLatin1String("close")) {
        line(6, 6, 18, 18); line(18, 6, 6, 18);
    } else if (name == QLatin1String("check")) {
        line(4.5, 12.5, 9.5, 17.5); line(9.5, 17.5, 19.5, 6.5);
    } else if (name == QLatin1String("copy")) {
        rect(9, 9, 11, 11, 2);
        QPainterPath path;
        path.moveTo(15, 9); path.lineTo(15, 6); path.quadTo(15, 4, 13, 4);
        path.lineTo(6, 4); path.quadTo(4, 4, 4, 6); path.lineTo(4, 13);
        path.quadTo(4, 15, 6, 15); path.lineTo(9, 15);
        p.drawPath(path);
    } else if (name == QLatin1String("save")) {
        QPainterPath path;
        path.moveTo(5, 20); path.lineTo(5, 4); path.lineTo(16, 4);
        path.lineTo(20, 8); path.lineTo(20, 20); path.closeSubpath();
        p.drawPath(path);
        rect(8, 14, 8, 6, 1); line(8, 4, 8, 9); line(8, 9, 15, 9);
    } else if (name == QLatin1String("translate")) {
        p.drawEllipse(QPointF(12, 12), 8.5, 8.5);
        line(3.5, 12, 20.5, 12);
        p.drawArc(QRectF(7.5, 3.5, 9, 17), 90 * 16, 180 * 16);
        p.drawArc(QRectF(7.5, 3.5, 9, 17), 270 * 16, 180 * 16);
    } else if (name == QLatin1String("image")) {
        rect(3.5, 5, 17, 14, 2);
        p.drawEllipse(QPointF(8.5, 10), 1.6, 1.6);
        QPainterPath path;
        path.moveTo(4, 18); path.lineTo(9.5, 12.5); path.lineTo(13, 15.5);
        path.lineTo(16, 13); path.lineTo(20, 17);
        p.drawPath(path);
    } else if (name == QLatin1String("clipboard")) {
        rect(6, 4.5, 12, 16, 2);
        rect(9.5, 2.8, 5, 3.6, 1.2);
        line(9.5, 11, 14.5, 11); line(9.5, 15, 13, 15);
    } else if (name == QLatin1String("eye") || name == QLatin1String("eye-off")) {
        QPainterPath path;
        path.moveTo(2.5, 12);
        path.quadTo(7, 5.5, 12, 5.5);
        path.quadTo(17, 5.5, 21.5, 12);
        path.quadTo(17, 18.5, 12, 18.5);
        path.quadTo(7, 18.5, 2.5, 12);
        p.drawPath(path);
        p.drawEllipse(QPointF(12, 12), 3, 3);
        if (name == QLatin1String("eye-off"))
            line(4, 20, 20, 4);
    } else if (name == QLatin1String("plus")) {
        line(12, 5, 12, 19); line(5, 12, 19, 12);
    } else if (name == QLatin1String("minus")) {
        line(5, 12, 19, 12);
    } else if (name == QLatin1String("chevron-down")) {
        line(5.5, 9, 12, 15.5); line(12, 15.5, 18.5, 9);
    } else if (name == QLatin1String("chevron-up")) {
        line(5.5, 15, 12, 8.5); line(12, 8.5, 18.5, 15);
    } else if (name == QLatin1String("chevron-right")) {
        line(9, 5.5, 15.5, 12); line(15.5, 12, 9, 18.5);
    } else if (name == QLatin1String("trash")) {
        line(4, 6.5, 20, 6.5); line(9.5, 6.5, 9.5, 4.5); line(9.5, 4.5, 14.5, 4.5);
        line(14.5, 4.5, 14.5, 6.5);
        QPainterPath path;
        path.moveTo(6, 6.5); path.lineTo(7, 19.5); path.quadTo(7.2, 20.5, 8.2, 20.5);
        path.lineTo(15.8, 20.5); path.quadTo(16.8, 20.5, 17, 19.5);
        path.lineTo(18, 6.5);
        p.drawPath(path);
        line(10, 10.5, 10.3, 16.5); line(14, 10.5, 13.7, 16.5);
    } else if (name == QLatin1String("power")) {
        line(12, 3.5, 12, 11);
        p.drawArc(QRectF(5, 5.5, 14, 14), 115 * 16, 310 * 16);
    } else if (name == QLatin1String("shield")) {
        QPainterPath path;
        path.moveTo(12, 3);
        path.lineTo(19, 5.5); path.lineTo(19, 11);
        path.quadTo(19, 17.5, 12, 21);
        path.quadTo(5, 17.5, 5, 11);
        path.lineTo(5, 5.5); path.closeSubpath();
        p.drawPath(path);
        line(9, 11.5, 11.2, 13.7); line(11.2, 13.7, 15.2, 9.3);
    } else if (name == QLatin1String("keyboard")) {
        rect(2.5, 6.5, 19, 11, 2);
        for (qreal x : {5.5, 9.0, 12.5, 16.0}) { line(x, 10, x + 1.2, 10); line(x, 13.5, x + 1.2, 13.5); }
        line(8.5, 16.8, 15.5, 16.8);
    } else if (name == QLatin1String("network")) {
        p.drawEllipse(QPointF(12, 5.5), 2.6, 2.6);
        p.drawEllipse(QPointF(5.5, 18), 2.6, 2.6);
        p.drawEllipse(QPointF(18.5, 18), 2.6, 2.6);
        line(10.6, 7.6, 6.9, 15.7); line(13.4, 7.6, 17.1, 15.7); line(8.1, 18, 15.9, 18);
    } else if (name == QLatin1String("history")) {
        p.drawArc(QRectF(4, 4.5, 16, 16), 55 * 16, 300 * 16);
        line(4, 4.5, 4, 9); line(4, 9, 8.5, 9);
        line(12, 8.5, 12, 12.5); line(12, 12.5, 15.5, 14.5);
    } else if (name == QLatin1String("book")) {
        QPainterPath path;
        path.moveTo(12, 6.5);
        path.quadTo(8.5, 4.2, 4.5, 4.8);
        path.lineTo(4.5, 18.5);
        path.quadTo(8.5, 17.9, 12, 20);
        path.quadTo(15.5, 17.9, 19.5, 18.5);
        path.lineTo(19.5, 4.8);
        path.quadTo(15.5, 4.2, 12, 6.5);
        path.closeSubpath();
        p.drawPath(path);
        line(12, 6.5, 12, 20);
    } else if (name == QLatin1String("dropper")) {
        line(14.5, 3.5, 20.5, 9.5); line(17.5, 6.5, 14, 10);
        QPainterPath path;
        path.moveTo(15.5, 8.5); path.lineTo(10, 14); path.lineTo(4.5, 19.5);
        path.lineTo(6, 15.5); path.lineTo(11.5, 10); path.closeSubpath();
        p.drawPath(path);
        line(12.8, 11.2, 16.8, 15.2);
    } else if (name == QLatin1String("sync")) {
        p.drawArc(QRectF(4.5, 4.5, 15, 15), 30 * 16, 230 * 16);
        line(19.8, 4.2, 19.8, 8.8); line(19.8, 8.8, 15.2, 8.8);
        p.drawArc(QRectF(4.5, 4.5, 15, 15), 210 * 16, 230 * 16);
        line(4.2, 19.8, 4.2, 15.2); line(4.2, 15.2, 8.8, 15.2);
    } else if (name == QLatin1String("qr")) {
        rect(4, 4, 7, 7, 1.5); rect(13, 4, 7, 7, 1.5); rect(4, 13, 7, 7, 1.5);
        line(7.5, 7.5, 7.5, 7.5); line(16.5, 7.5, 16.5, 7.5); line(7.5, 16.5, 7.5, 16.5);
        line(13.5, 13.5, 16.5, 13.5); line(16.5, 16.5, 20, 16.5);
        line(13.5, 20, 16.5, 20); line(20, 20, 20, 20);
    } else if (name == QLatin1String("longcapture")) {
        rect(7, 3, 10, 18, 2);
        line(7, 8.5, 17, 8.5); line(7, 15.5, 17, 15.5);
        line(12, 10.8, 12, 13.2); line(10.4, 12, 12, 13.6); line(13.6, 12, 12, 13.6);
    } else if (name == QLatin1String("backup")) {
        p.drawArc(QRectF(4.5, 4.5, 15, 15), 55 * 16, 300 * 16);
        line(12, 8, 12, 12.5); line(12, 12.5, 15, 14.5);
        line(4.5, 4.5, 4.5, 9); line(4.5, 9, 9, 9);
    }
}

bool knownLineIcon(const QString& name)
{
    static const QStringList kNames = {
        QStringLiteral("camera"), QStringLiteral("text"), QStringLiteral("scan"),
        QStringLiteral("pin"), QStringLiteral("settings"), QStringLiteral("folder"),
        QStringLiteral("refresh"), QStringLiteral("close"), QStringLiteral("check"),
        QStringLiteral("copy"), QStringLiteral("save"), QStringLiteral("translate"),
        QStringLiteral("image"), QStringLiteral("clipboard"), QStringLiteral("eye"),
        QStringLiteral("eye-off"), QStringLiteral("plus"), QStringLiteral("minus"),
        QStringLiteral("chevron-down"), QStringLiteral("chevron-up"),
        QStringLiteral("trash"), QStringLiteral("power"), QStringLiteral("shield"),
        QStringLiteral("backup"), QStringLiteral("keyboard"),
        QStringLiteral("network"), QStringLiteral("history"),
        QStringLiteral("book"), QStringLiteral("dropper"),
        QStringLiteral("sync"), QStringLiteral("qr"),
        QStringLiteral("longcapture")};
    return kNames.contains(name);
}

QPixmap renderLineIcon(const QString& name, const QColor& color, int size)
{
    const qreal dpr = 2.0; // 超采样，HiDPI 下不糊
    QPixmap pm(qRound(size * dpr), qRound(size * dpr));
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(size / 24.0, size / 24.0);
    QPen pen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    drawLineGlyph(p, name);
    p.end();
    return pm;
}

QPixmap renderFallbackAppIcon(int size)
{
    QPixmap pm(size, size);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    const qreal u = size / 64.0;
    QLinearGradient grad(0, 0, size, size);
    grad.setColorAt(0, QColor(0x2B, 0xA8, 0xC4));
    grad.setColorAt(1, QColor(0x0E, 0x6E, 0x8C));
    p.setPen(Qt::NoPen);
    p.setBrush(grad);
    p.drawRoundedRect(QRectF(2 * u, 2 * u, 60 * u, 60 * u), 14 * u, 14 * u);
    p.setBrush(Qt::white);
    p.drawRoundedRect(QRectF(14 * u, 24 * u, 36 * u, 26 * u), 5 * u, 5 * u); // 机身
    p.drawRoundedRect(QRectF(24 * u, 16 * u, 16 * u, 9 * u), 3 * u, 3 * u);  // 取景器顶
    p.setBrush(QColor(0x14, 0x88, 0xA6));
    p.drawEllipse(QPointF(32 * u, 37 * u), 8 * u, 8 * u);                   // 镜头
    p.setBrush(Qt::white);
    p.drawEllipse(QPointF(32 * u, 37 * u), 3 * u, 3 * u);
    p.end();
    return pm;
}

} // namespace

QIcon appIcon()
{
    QIcon icon;
    for (const int size : {16, 24, 32, 48, 64, 128, 256}) {
        const QString path = QStringLiteral(":/icons/app-%1.png").arg(size);
        if (QFile::exists(path))
            icon.addFile(path, QSize(size, size));
    }
    if (!icon.isNull())
        return icon;
    for (const int size : {16, 24, 32, 48, 64, 128, 256})
        icon.addPixmap(renderFallbackAppIcon(size));
    return icon;
}

QIcon lineIcon(const QString& name, const QColor& color, int size)
{
    if (!knownLineIcon(name))
        return QIcon();
    const QColor c = color.isValid() ? color : QColor(0x0E, 0x6E, 0x8C);
    QIcon icon;
    for (const int s : {16, 20, 24, 32}) {
        if (s != size)
            icon.addPixmap(renderLineIcon(name, c, s));
    }
    icon.addPixmap(renderLineIcon(name, c, size));
    return icon;
}

QPushButton* iconButton(const QString& iconName, const QString& text,
                        const QString& toolTip, QWidget* parent)
{
    auto* b = new QPushButton(text, parent);
    b->setProperty("variant", "icon");
    const QIcon icon = lineIcon(iconName);
    if (!icon.isNull()) {
        b->setIcon(icon);
        b->setIconSize(QSize(18, 18));
    }
    if (!toolTip.isEmpty())
        b->setToolTip(toolTip);
    b->setCursor(Qt::PointingHandCursor);
    return b;
}

QLabel* title(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setProperty("role", "title");
    return l;
}

QLabel* subtitle(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setProperty("role", "subtitle");
    return l;
}

QLabel* section(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setProperty("role", "section");
    return l;
}

QLabel* hint(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setProperty("role", "hint");
    l->setWordWrap(true);
    return l;
}

QLabel* badge(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setProperty("role", "badge");
    l->setAlignment(Qt::AlignCenter);
    l->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    return l;
}

QLabel* muted(const QString& text, QWidget* parent)
{
    auto* l = new QLabel(text, parent);
    l->setProperty("role", "muted");
    return l;
}

QPushButton* primaryButton(const QString& text, QWidget* parent)
{
    auto* b = new QPushButton(text, parent);
    b->setProperty("variant", "primary");
    b->setCursor(Qt::PointingHandCursor);
    return b;
}

QPushButton* ghostButton(const QString& text, QWidget* parent)
{
    auto* b = new QPushButton(text, parent);
    b->setProperty("variant", "ghost");
    return b;
}

QFrame* card(QWidget* parent)
{
    auto* f = new QFrame(parent);
    f->setObjectName(QStringLiteral("card"));
    return f;
}

void setStatus(QLabel* label, const QString& text, bool error)
{
    if (!label)
        return;
    if (label->property("role").toString() != QLatin1String("status"))
        label->setProperty("role", "status");
    label->setProperty("error", error);
    label->setText(text);
    if (QStyle* s = label->style()) {
        s->unpolish(label);
        s->polish(label);
    }
    label->update();
}

QString exportText(QWidget* parent, const QString& text, const QString& suggestedName,
                   QString* error)
{
    if (error)
        error->clear();
    if (text.trimmed().isEmpty()) {
        if (error)
            *error = QStringLiteral("没有可导出的文字");
        return {};
    }
    QString dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (dir.isEmpty())
        dir = QDir::homePath();
    QString path = QFileDialog::getSaveFileName(
        parent, QStringLiteral("导出为文本文件"), QDir(dir).filePath(suggestedName),
        QStringLiteral("文本文件 (*.txt);;所有文件 (*)"));
    if (path.isEmpty())
        return {}; // 用户取消
    if (QFileInfo(path).suffix().isEmpty())
        path += QStringLiteral(".txt");

    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error)
            *error = QStringLiteral("无法写入 %1").arg(QDir::toNativeSeparators(path));
        return {};
    }
    const QByteArray data = text.toUtf8();
    if (f.write(data) != data.size() || !f.commit()) {
        if (error)
            *error = QStringLiteral("写入失败：%1").arg(QDir::toNativeSeparators(path));
        return {};
    }
    return path;
}

} // namespace UiStyle
