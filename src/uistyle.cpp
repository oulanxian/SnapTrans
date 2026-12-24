#include "uistyle.h"

#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QEvent>
#include <QGraphicsDropShadowEffect>
#include <QGridLayout>
#include <QListView>
#include <QMenu>
#include <QStyledItemDelegate>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QUrl>
#include <QVBoxLayout>
#include <QWindow>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFile>
#include <QFrame>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QPointer>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QResizeEvent>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStyle>
#include <QStyleFactory>
#include <QTimer>

#include <cmath>
#include <initializer_list>
#include <utility>

namespace {

const char kStyleSheet[] = R"QSS(
/* SnapTrans 设计系统 v3「B 浅色现代扁平」：底 #F6F7F9、白卡发丝线 #E6E8EC、
   单一强调色（默认蓝 #2F7CF6，预设可切换，浅底/深字由强调色派生）。
   90% 中性 + 一强调色：选中态浅蓝胶囊蓝字，层级靠白卡与留白，不用渐变。
   圆角：输入 8 / 卡片 14 / 弹窗 20；间距 4/8/12/16/24；
   字号：11 辅助 / 13 正文 / 14 行标题 / 17 面板题 / 22 页题。
   输入/输出框不压矮：单行约 38px、多行文本框最小 72px。 */
QWidget[appWindow="true"] { background: #F6F7F9; }
QWidget[shellHost="true"] { background: transparent; }
QWidget#pageHost { background: transparent; }
QLabel#pageIconTile { background: __ACC__; border-radius: 12px; }

/* 无边框窗口外壳（弹窗级圆角 20）：浅灰底 + 发丝边 */
QFrame#windowShell {
    background: #F6F7F9;
    border: 1px solid #E6E8EC; border-radius: 20px;
}
QFrame#windowShell[maximized="true"] { border-radius: 0px; border: none; }
QWidget#windowBar { background: transparent; }
QLabel#windowTitle { font-size: 13px; font-weight: 700; color: #1A1E28; background: transparent; }
QLabel#windowSubtitle { font-size: 11px; color: #8A929E; background: transparent; }
QLabel#brandTile { background: __ACC__; border-radius: 8px; }
QPushButton[winRole="true"] {
    background: transparent; border: none; border-radius: 8px; padding: 0; min-height: 0;
}
QPushButton[winRole="true"]:hover { background: #E9EDF2; }
QPushButton[winRole="true"]:pressed { background: #DFE4EB; }
QPushButton#winClose:hover { background: #FBE9E7; }
QPushButton#winClose:pressed { background: #F5D5D1; }
QFrame#navHintCard {
    background: #F1F3F6;
    border: 1px solid #E6E8EC; border-radius: 12px;
}
QFrame#navHintCard QLabel { color: #6B7482; background: transparent; }

/* ---------- 文字层级 ---------- */
QLabel[role="title"] { font-size: 17px; font-weight: 700; color: #1A1E28; background: transparent; }
QLabel[role="pageTitle"] { font-size: 22px; font-weight: 700; color: #1A1E28; background: transparent; }
QLabel[role="pageDesc"] { font-size: 13px; color: #7A828F; background: transparent; }
QLabel[role="panelTitle"] { font-size: 17px; font-weight: 700; color: #1A1E28; background: transparent; }
QLabel[role="subtitle"] { font-size: 11px; color: #8A929E; background: transparent; }
QLabel[role="section"] {
    font-size: 13px; font-weight: 700; color: #1A1E28; background: transparent;
    min-height: 16px;
}
QLabel[role="formLabel"] { font-size: 13px; font-weight: 500; color: #3D4552; background: transparent; }
QLabel[role="formValue"] { font-size: 13px; color: #1A1E28; background: transparent; }
QLabel[role="formHelp"] { font-size: 11px; color: #98A1AD; background: transparent; }
QLabel[role="hint"] { font-size: 11px; color: #8A929E; background: transparent; }
QLabel[role="emptyTitle"] { font-size: 14px; font-weight: 600; color: #2A303C; background: transparent; }
QFrame#historyEmpty QLabel { background: transparent; }
QFrame#historyToolbar { background: #FFFFFF; border: 1px solid #E6E8EC; border-radius: 14px; }
QFrame#historyCard { background: #FFFFFF; border: 1px solid #E6E8EC; border-radius: 14px; }
QFrame#historyCard:hover { border-color: #CBD2DC; }
QFrame#historyCard[selected="true"] { border: 2px solid __ACC__; background: #FFFFFF; }
QLabel#historyThumb { background: #EEF0F3; border: none; border-radius: 8px; }
QScrollArea#historyScroll, QWidget#historyViewport, QWidget#historyGridHost {
    background: transparent; border: none;
}
QFrame#cardActions {
    background: rgba(26, 30, 40, 235); border: none; border-radius: 11px;
}
QFrame#historyEmpty {
    background: #FFFFFF;
    border: 1px dashed #D5DAE1; border-radius: 14px;
}
QPushButton[cardAction="true"] {
    background: rgba(255, 255, 255, 16); border: none;
    border-radius: 8px; padding: 0; min-height: 0; color: #FFFFFF;
}
QPushButton[cardAction="true"]:hover { background: rgba(255, 255, 255, 34); }
QLabel[role="muted"] { font-size: 11px; color: #98A1AD; background: transparent; }
QLabel[role="badge"] {
    font-size: 11px; font-weight: 600; color: #5F6875; background: #EEF0F3;
    border: none; border-radius: 8px; padding: 2px 8px;
}
QLabel[role="status"] { font-size: 11px; color: #7A828F; background: transparent; }
QLabel[role="status"][error="true"] { color: #D13B3B; }
QLabel[role="status"][saved="true"] { color: #1E8A52; }

/* ---------- 按钮：填充式，无描边；主操作强调色实心、次级浅灰 ---------- */
QPushButton {
    background: #EEF0F3; color: #232833; border: none; border-radius: 8px;
    padding: 6px 14px; min-height: 20px; font-size: 13px; font-weight: 500;
}
QPushButton:hover { background: #E4E8EE; color: #1A1E28; }
QPushButton:pressed { background: #D9DEE6; }
QPushButton:focus { border: 1px solid __ACC__; padding: 5px 13px; }
QPushButton[capture="true"] {
    font-weight: 600; color: #2A303C; background: #EEF0F3;
    border: 1px solid #E6E8EC; padding: 7px 16px;
}
QPushButton[capture="true"]:hover { background: __ACC_T__; color: __ACC_D__; border-color: __ACC_BOR__; }
QPushButton[listening="true"] { background: __ACC_T2__; color: __ACC_D__; border: 1px solid __ACC__; }
QPushButton[capture="true"]:focus { padding: 6px 15px; }
QPushButton:disabled { background: #F1F3F6; color: #B9C0C9; }
QPushButton[variant="primary"] {
    background: __ACC__; border: none; color: #FFFFFF; font-weight: 600;
}
QPushButton[variant="primary"]:hover { background: __ACC_H__; color: #FFFFFF; }
QPushButton[variant="primary"]:pressed { background: __ACC_P__; color: #FFFFFF; }
QPushButton[variant="primary"]:disabled { background: #E4E8EE; color: #98A1AD; }
QPushButton[variant="ghost"] { background: transparent; border: none; color: #6B7482; }
QPushButton[variant="ghost"]:hover { background: #EEF0F3; color: #1A1E28; }
QPushButton[variant="ghost"]:pressed { background: #E4E8EE; }
QPushButton[variant="ghost"]:disabled { background: transparent; color: #C3C9D2; }

/* ---------- 输入控件：浅灰填充、圆角 8，聚焦白底描强调色；框体加高不压矮 ---------- */
QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox, QPlainTextEdit, QTextEdit {
    background: #F1F3F6; color: #1A1E28; border: 1px solid transparent; border-radius: 8px;
    font-size: 13px;
    selection-background-color: __ACC__; selection-color: #FFFFFF;
}
QLineEdit, QSpinBox, QDoubleSpinBox { padding: 6px 12px; min-height: 24px; }
QSpinBox, QDoubleSpinBox { padding-right: 30px; }
QSpinBox::up-button, QDoubleSpinBox::up-button {
    subcontrol-origin: border; subcontrol-position: top right;
    width: 26px; margin: 1px 1px 0 0; border: none; background: transparent;
    border-top-right-radius: 8px;
}
QSpinBox::down-button, QDoubleSpinBox::down-button {
    subcontrol-origin: border; subcontrol-position: bottom right;
    width: 26px; margin: 0 1px 1px 0; border: none; background: transparent;
    border-bottom-right-radius: 8px;
}
QSpinBox::up-button:hover, QSpinBox::down-button:hover,
QDoubleSpinBox::up-button:hover, QDoubleSpinBox::down-button:hover { background: #E4E8EE; }
QSpinBox::up-button:pressed, QSpinBox::down-button:pressed,
QDoubleSpinBox::up-button:pressed, QDoubleSpinBox::down-button:pressed { background: #D9DEE6; }
QPlainTextEdit, QTextEdit { padding: 10px 12px; min-height: 72px; }
QLineEdit:hover, QComboBox:hover, QSpinBox:hover, QDoubleSpinBox:hover,
QPlainTextEdit:hover, QTextEdit:hover { background: #E9EDF2; }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus,
QPlainTextEdit:focus, QTextEdit:focus { background: #FFFFFF; border: 1px solid __ACC__; }
QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled,
QPlainTextEdit:disabled, QTextEdit:disabled { background: #F6F7F9; color: #B9C0C9; }
QComboBox { padding: 6px 34px 6px 12px; min-height: 24px; border-radius: 8px; }
QComboBox:on { background: #FFFFFF; border-color: __ACC__; }
QComboBox::drop-down {
    subcontrol-origin: padding; subcontrol-position: center right;
    width: 30px; border: none; background: transparent;
}
QComboBox::down-arrow { image: none; width: 0; height: 0; }
QComboBox QLineEdit { border: none; background: transparent; padding: 0; min-height: 0; }
QComboBox QAbstractItemView {
    background: #FFFFFF; border: 1px solid #E6E8EC; border-radius: 14px; padding: 6px;
    outline: 0; selection-background-color: transparent; selection-color: #1A1E28;
}
QComboBox QAbstractItemView::item { padding: 0; min-height: 34px; border: none; }

/* 开关（QCheckBox 指示器为胶囊开关）/ 单选框 */
QCheckBox { spacing: 10px; color: #232833; background: transparent; font-size: 13px; }
QCheckBox:disabled { color: #B9C0C9; }
QCheckBox::indicator {
    width: 38px; height: 22px; border: none; border-radius: 11px;
    background: transparent;
    border-image: url(__SWITCH_OFF__) 0 0 0 0 stretch stretch;
}
QCheckBox::indicator:hover { border-image: url(__SWITCH_OFF_HOVER__) 0 0 0 0 stretch stretch; }
QCheckBox::indicator:checked { border-image: url(__SWITCH_ON__) 0 0 0 0 stretch stretch; }
QCheckBox::indicator:checked:hover { border-image: url(__SWITCH_ON_HOVER__) 0 0 0 0 stretch stretch; }
QCheckBox::indicator:disabled { border-image: url(__SWITCH_OFF_DIS__) 0 0 0 0 stretch stretch; }
QCheckBox::indicator:checked:disabled { border-image: url(__SWITCH_ON_DIS__) 0 0 0 0 stretch stretch; }
QRadioButton { spacing: 8px; color: #232833; background: transparent; font-size: 13px; }
QRadioButton:disabled { color: #B9C0C9; }
QRadioButton::indicator {
    width: 16px; height: 16px; border: 1.5px solid #C3C9D2; border-radius: 9px;
    background: #FFFFFF;
}
QRadioButton::indicator:hover { border-color: __ACC__; }
QRadioButton::indicator:checked {
    background: __ACC__; border-color: __ACC__; image: url(__RADIO_DOT__);
}
QRadioButton::indicator:checked:hover { background: __ACC_H__; border-color: __ACC_H__; }
QRadioButton::indicator:disabled { background: #F1F3F6; border-color: #E6E8EC; }
QRadioButton::indicator:checked:disabled {
    background: #C3C9D2; border-color: #C3C9D2; image: url(__RADIO_DOT__);
}

/* 滑杆 / 进度 */
QSlider::groove:horizontal { height: 4px; background: #E4E8EE; border-radius: 2px; }
QSlider::sub-page:horizontal { background: __ACC__; border-radius: 2px; }
QSlider::handle:horizontal {
    width: 16px; height: 16px; margin: -6px 0; border-radius: 8px;
    background: #FFFFFF; border: 1px solid #D5DAE1;
}
QSlider::handle:horizontal:hover { border-color: __ACC__; }
QProgressBar {
    background: #EEF0F3; border: none; border-radius: 4px;
    min-height: 8px; text-align: center; color: #6B7482; font-size: 11px;
}
QProgressBar::chunk { background: __ACC__; border-radius: 4px; }

/* ---------- 桌面精灵小窗：纯白浮层（弹窗圆角 20） ---------- */
QFrame#spritePanel {
    background: #FFFFFF;
    border: 1px solid #E6E8EC; border-radius: 20px;
}
QFrame#spritePanel QLabel { background: transparent; }
QFrame#spritePanel QPlainTextEdit {
    background: #F6F7F9; border: 1px solid transparent; border-radius: 12px;
    padding: 10px 12px; min-height: 80px;
}
QFrame#spritePanel QPlainTextEdit:hover { background: #EEF0F3; }
QFrame#spritePanel QPlainTextEdit:focus { background: #FFFFFF; border: 1px solid __ACC__; }
QFrame#spritePanel QPlainTextEdit[readOnly="true"] { background: #F6F7F9; }
QFrame#spritePanel QPushButton { padding: 6px 12px; border-radius: 8px; }
QFrame#spritePanel QPushButton[variant="primary"] { padding: 6px 14px; }
QFrame#spritePanel QPushButton[variant="ghost"] { padding: 6px 10px; }
QFrame#spritePanel QPushButton[compact="true"] { padding: 5px 10px; font-size: 12px; }
QFrame#segTrack { background: #EEF0F3; border: none; border-radius: 10px; }
QFrame#segTrack QPushButton[segment="true"] {
    background: transparent; border: none; border-radius: 8px;
    color: #7A828F; padding: 7px 12px; font-weight: 600;
}
QFrame#segTrack QPushButton[segment="true"]:hover { color: #1A1E28; background: transparent; }
QFrame#segTrack QPushButton[segment="true"]:checked {
    background: transparent; border: none; color: __ACC_D__;
}
QFrame#spriteStatus { background: #F6F7F9; border: none; border-radius: 10px; }
QFrame#spriteStatus QLabel { background: transparent; }
QLabel#spriteStatusDot { color: __ACC__; font-size: 10px; }
QLabel#spriteStatusDot[error="true"] { color: #D13B3B; }
QFrame#spriteInputCard, QFrame#spriteResultCard {
    background: #F6F7F9; border: none; border-radius: 14px;
}
QFrame#spriteResultCard[accent="true"] { background: #FFFFFF; border: 1px solid __ACC_BOR__; }
QFrame#spriteInputCard QPlainTextEdit, QFrame#spriteResultCard QPlainTextEdit {
    border: none; background: transparent; min-height: 80px;
}
QFrame#spriteResultCard QPlainTextEdit[readOnly="true"] { background: transparent; }
QFrame#spritePanel QListWidget {
    background: #F6F7F9; border: none; border-radius: 12px; padding: 4px; outline: 0;
}
QFrame#spritePanel QListWidget::item { padding: 5px 8px; border-radius: 8px; color: #3D4552; }
QFrame#spritePanel QListWidget::item:hover { background: #EEF0F3; }
QFrame#spritePanel QListWidget::item:selected { background: __ACC_T__; color: __ACC_D__; }
QFrame#spritePanel QListWidget::item:disabled { color: #98A1AD; background: transparent; }

/* ---------- 设置左侧导航：白栏 + 发丝边（选中胶囊自绘浅蓝底蓝字） ---------- */
#settingsNav { background: #FFFFFF; border: 1px solid #E6E8EC; border-radius: 14px; }
#settingsNav QLabel { color: #3D4552; background: transparent; }

/* ---------- 卡片：白面 + 发丝线，圆角 14 ---------- */
QFrame#card {
    background: #FFFFFF; border: 1px solid #E6E8EC; border-radius: 14px;
}
QFrame#card[highlight="true"] { border: 1px solid __ACC_BOR__; background: #FFFFFF; }
QFrame#card QLabel { background: transparent; }
QFrame#card QPlainTextEdit {
    background: #F6F7F9; border: 1px solid transparent; border-radius: 10px;
    padding: 10px 12px; min-height: 80px;
}
QFrame#card QPlainTextEdit:focus { background: #FFFFFF; border: 1px solid __ACC__; }

/* ---------- 标签页：胶囊，选中浅蓝底蓝字 ---------- */
QTabWidget::pane { border: none; background: transparent; top: 2px; }
QTabBar { background: transparent; }
QTabBar::tab {
    background: transparent; color: #7A828F; padding: 7px 16px; margin-right: 4px;
    border: none; border-radius: 9px; min-width: 48px; font-weight: 500;
}
QTabBar::tab:hover { background: #EEF0F3; color: #1A1E28; }
QTabBar::tab:selected { background: __ACC_T__; color: __ACC_D__; font-weight: 600; }

/* ---------- 菜单 / 提示 ---------- */
QMenu {
    background: #FFFFFF; border: 1px solid #E6E8EC; border-radius: 14px;
    padding: 6px; color: #1A1E28;
}
QMenu::item {
    padding: 7px 26px 7px 54px; min-height: 18px; border-radius: 8px;
    background: transparent; color: #232833;
}
QMenu::item:selected { background: #F1F3F6; color: #1A1E28; }
QMenu::item:checked { background: __ACC_T__; color: __ACC_D__; font-weight: 600; }
QMenu::item:checked:selected { background: __ACC_T2__; }
QMenu::item:disabled { color: #B9C0C9; background: transparent; }
QMenu::separator { height: 1px; background: #EEF0F3; margin: 5px 12px; }
QMenu::icon { left: 28px; }
QMenu::indicator { width: 14px; height: 14px; left: 10px; }
QMenu::indicator:checked { border-image: url(__CHECK__) 0 0 0 0 stretch stretch; }
QMenu::right-arrow { image: url(__CHEVRON_RIGHT__); width: 12px; height: 12px; right: 10px; }
QToolTip {
    background: #1A1E28; color: #F6F7F9; border: none; border-radius: 8px;
    padding: 5px 9px; font-size: 11px;
}

/* ---------- 滚动条：细、无轨道 ---------- */
QScrollBar:vertical { background: transparent; width: 8px; margin: 4px 2px; }
QScrollBar::handle:vertical { background: #D5DAE1; border-radius: 4px; min-height: 32px; }
QScrollBar::handle:vertical:hover { background: #B9C0C9; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
QScrollBar:horizontal { background: transparent; height: 8px; margin: 2px; }
QScrollBar::handle:horizontal { background: #D5DAE1; border-radius: 4px; min-width: 32px; }
QScrollBar::handle:horizontal:hover { background: #B9C0C9; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }
QPushButton[variant="icon"] {
    background: transparent; border: none; border-radius: 8px;
    padding: 5px 8px; color: #7A828F;
}
QPushButton[variant="icon"]:hover { background: #EEF0F3; color: #1A1E28; }
QPushButton[variant="icon"]:pressed { background: #E4E8EE; }
QPushButton[variant="icon"]:disabled { color: #C3C9D2; background: transparent; }
/* ---------- 表格：白面发丝线，无网格线，行分隔发丝线，选中浅蓝 ---------- */
QTableWidget {
    background: #FFFFFF; border: 1px solid #E6E8EC; border-radius: 14px;
    gridline-color: transparent; selection-background-color: __ACC_T__;
    selection-color: #1A1E28; outline: 0;
}
QTableWidget::item { padding: 7px 10px; border-bottom: 1px solid #F1F3F6; }
QTableWidget::item:selected { background: __ACC_T__; color: #1A1E28; }
QHeaderView::section {
    background: #F6F7F9; color: #7A828F; border: none;
    border-bottom: 1px solid #E6E8EC; padding: 7px 10px;
    font-size: 11px; font-weight: 700;
}
QTableCornerButton::section { background: #F6F7F9; border: none; }
)QSS";

} // namespace

namespace UiStyle {
namespace {

// 前置声明：apply() 生成 QSS 箭头/对勾小图时复用线性图标渲染（定义在下方）。
QPixmap renderLineIcon(const QString& name, const QColor& color, int size);
void drawLineGlyph(QPainter& p, const QString& name);

// 当前强调色（setAccent 同步更新），自绘控件与派生浅色底共用。
QColor g_accentColor(0x2F, 0x7C, 0xF6);

// 颜色混合：t=0 取 a，t=1 取 b。
QColor mixColor(const QColor& a, const QColor& b, qreal t)
{
    t = qBound(0.0, t, 1.0);
    return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t,
                            a.greenF() + (b.greenF() - a.greenF()) * t,
                            a.blueF() + (b.blueF() - a.blueF()) * t);
}

// 强调色的浅色派生：tint 为底、ink 为浅底上的强调色文字。
QColor accentTint(qreal amount)
{
    return mixColor(QColor(Qt::white), accentColor(), amount);
}

QColor accentInk()
{
    return accentColor().darker(135);
}

// 下拉列表行渲染：34px 行高、圆角底、图标+文字左对齐、当前项浅蓝底蓝字+右侧对勾、
// 悬停浅底、禁用灰。QSS 画不出右侧对勾与逐行圆角，故用 delegate。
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
        s.setHeight(34);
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
            bg = accentTint(0.10); // 当前项浅蓝底（默认 #EAF2FE）
        else if (hovered || selected)
            bg = QColor(0xF1, 0xF3, 0xF6);
        if (bg.isValid()) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(bg);
            painter->drawRoundedRect(r, 8, 8);
        }

        const QColor textColor = !enabled ? QColor(0xB9, 0xC0, 0xC9)
                                 : current ? accentInk()
                                           : QColor(0x23, 0x28, 0x33);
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
            QPen pen(accentColor(), 2.4, Qt::SolidLine,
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
    const QColor color = !combo->isEnabled() ? QColor(0xC3, 0xC9, 0xD2)
                         : open              ? accentColor()
                                             : QColor(0x7A, 0x82, 0x8F);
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
        "QListView#snapComboView { background:#FFFFFF; border:1px solid #E6E8EC;"
        "  border-radius:14px; padding:6px; outline:0; }"
        "QListView#snapComboView::item { border:none; padding:0; }"
        "QListView#snapComboView QScrollBar:vertical { background:transparent;"
        "  width:8px; margin:4px 2px; }"
        "QListView#snapComboView QScrollBar::handle:vertical { background:#D5DAE1;"
        "  border-radius:4px; min-height:32px; }"
        "QListView#snapComboView QScrollBar::handle:vertical:hover { background:#B9C0C9; }"
        "QListView#snapComboView QScrollBar::add-line:vertical,"
        "QListView#snapComboView QScrollBar::sub-line:vertical { height:0; }"
        "QListView#snapComboView QScrollBar::add-page:vertical,"
        "QListView#snapComboView QScrollBar::sub-page:vertical { background:transparent; }"));
    auto* shadow = new QGraphicsDropShadowEffect(view);
    shadow->setBlurRadius(24);
    shadow->setOffset(0, 6);
    shadow->setColor(QColor(26, 30, 40, 46));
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
        p.setBrush(accentColor());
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
    menu->setProperty("snapMenuDark", dark);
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
    shadow->setColor(dark ? QColor(0, 0, 0, 140) : QColor(26, 30, 40, 40));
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
            "QMenu { background:#1D2128; border:1px solid #333842; border-radius:14px;"
            "  padding:6px; color:#E8EAED; }"
            "QMenu::item { padding:6px 26px 6px 54px; min-height:16px; border-radius:6px;"
            "  background:transparent; color:#E8EAED; }"
            "QMenu::item:selected { background:#2A2F38; color:#FFFFFF; }"
            "QMenu::item:checked { background:#2A2F38; color:#FFFFFF; font-weight:600; }"
            "QMenu::item:checked:selected { background:#333842; }"
            "QMenu::item:disabled { color:#7A8089; background:transparent; }"
            "QMenu::separator { height:1px; background:#333842; margin:4px 12px; }"
            "QMenu::icon { left:28px; }"
            "QMenu::indicator { width:14px; height:14px; left:10px; }"
            "QMenu::indicator:checked { border-image:url(%1) 0 0 0 0 stretch stretch; }"
            "QMenu::right-arrow { image:url(%2); width:12px; height:12px; right:10px; }")
                                .arg(check, arrow));
    } else {
        // 浅色菜单同样写显式样式（选中浅蓝底蓝字，随强调色预设）：半透明底下全局 QSS 的背景不填充，
        // 只靠全局样式会透出底下窗口（贴图/托盘菜单实测）。
        const QString dir = QDir(QStandardPaths::writableLocation(
                                     QStandardPaths::TempLocation))
                                .filePath(QStringLiteral("snaptrans-ui"));
        const QString check = QDir(dir).filePath(QStringLiteral("check.png"));
        const QString arrow = QDir(dir).filePath(QStringLiteral("chevron-right.png"));
        menu->setStyleSheet(QStringLiteral(
            "QMenu { background:#FFFFFF; border:1px solid #E6E8EC; border-radius:14px;"
            "  padding:6px; color:#1A1E28; }"
            "QMenu::item { padding:7px 26px 7px 54px; min-height:18px; border-radius:8px;"
            "  background:transparent; color:#232833; }"
            "QMenu::item:selected { background:#F1F3F6; color:#1A1E28; }"
            "QMenu::item:checked { background:%3; color:%4; font-weight:600; }"
            "QMenu::item:checked:selected { background:%5; }"
            "QMenu::item:disabled { color:#B9C0C9; background:transparent; }"
            "QMenu::separator { height:1px; background:#EEF0F3; margin:5px 12px; }"
            "QMenu::icon { left:28px; }"
            "QMenu::indicator { width:14px; height:14px; left:10px; }"
            "QMenu::indicator:checked { border-image:url(%1) 0 0 0 0 stretch stretch; }"
            "QMenu::right-arrow { image:url(%2); width:12px; height:12px; right:10px; }")
                                .arg(check, arrow, accentTint(0.10).name(),
                                     accentInk().name(), accentTint(0.16).name()));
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
    {"teal", "蓝色（默认）", 0x2F7CF6}, // 键名 teal 为旧配置兼容，色值即 B 强调蓝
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

// 小尺寸指示器位图（4x 超采样后缩小，避免 14px 下锯齿）：
// 复选框白色对勾、单选框白色圆点；QSS 的 image 按位图实际尺寸居中绘制。
QPixmap renderCheckMark(const QColor& color, int px)
{
    const int ss = 4;
    QImage img(px * ss, px * ss, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    {
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(px * ss / 24.0, px * ss / 24.0);
        QPen pen(color, 3.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        drawLineGlyph(p, QStringLiteral("check"));
    }
    return QPixmap::fromImage(
        img.scaled(px, px, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
}

QPixmap renderRadioDot(const QColor& color, int px)
{
    const int ss = 4;
    QImage img(px * ss, px * ss, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    {
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawEllipse(QRectF(0.5, 0.5, px * ss - 1.0, px * ss - 1.0));
    }
    return QPixmap::fromImage(
        img.scaled(px, px, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
}

// 胶囊开关位图（38x22 的 2x 超采样）：轨道 + 白色滑块，QSS border-image 拉伸贴合。
// on=false 滑块靠左（中性灰轨），on=true 靠右（强调色轨，随预设重生成）。
QPixmap renderSwitch(const QColor& track, bool on)
{
    QImage img(76, 44, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(track);
    p.drawRoundedRect(QRectF(0, 0, 76, 44), 22, 22);
    p.setBrush(QColor(26, 30, 40, 36)); // 滑块柔和投影
    p.drawEllipse(QPointF(on ? 54 : 22, 23.5), 17, 17);
    p.setBrush(Qt::white);
    p.drawEllipse(QPointF(on ? 54 : 22, 22), 17, 17);
    p.end();
    return QPixmap::fromImage(img);
}

} // namespace

void apply(QApplication& app)
{
    if (QStyle* fusion = QStyleFactory::create(QStringLiteral("Fusion")))
        app.setStyle(fusion);

    QFont font;
    font.setFamilies({QStringLiteral("Segoe UI Variable Text"),
                      QStringLiteral("Microsoft YaHei UI"),
                      QStringLiteral("PingFang SC"),
                      QStringLiteral("Noto Sans CJK SC"),
                      QStringLiteral("sans-serif")});
    font.setPointSizeF(9.5);
    app.setFont(font);

    setAccent(app, g_accentName);
}

void setAccent(QApplication& app, const QString& name)
{
    const AccentTheme* theme = accentFor(name);
    g_accentName = QLatin1String(theme->name);
    const QColor accent(theme->rgb);
    g_accentColor = accent;

    QPalette pal;
    const QColor window(0xF6, 0xF7, 0xF9);
    const QColor base(0xFF, 0xFF, 0xFF);
    const QColor text(0x1A, 0x1E, 0x28);
    pal.setColor(QPalette::Window, window);
    pal.setColor(QPalette::WindowText, text);
    pal.setColor(QPalette::Base, base);
    pal.setColor(QPalette::AlternateBase, QColor(0xF1, 0xF3, 0xF6));
    pal.setColor(QPalette::ToolTipBase, QColor(0x1A, 0x1E, 0x28));
    pal.setColor(QPalette::ToolTipText, QColor(0xF6, 0xF7, 0xF9));
    pal.setColor(QPalette::Text, text);
    pal.setColor(QPalette::Button, base);
    pal.setColor(QPalette::ButtonText, text);
    pal.setColor(QPalette::BrightText, Qt::white);
    pal.setColor(QPalette::Highlight, accent);
    pal.setColor(QPalette::HighlightedText, Qt::white);
    pal.setColor(QPalette::PlaceholderText, QColor(0x98, 0xA1, 0xAD));
    pal.setColor(QPalette::Mid, QColor(0xD5, 0xDA, 0xE1));
    pal.setColor(QPalette::Midlight, QColor(0xE6, 0xE8, 0xEC));
    pal.setColor(QPalette::Dark, QColor(0xB9, 0xC0, 0xC9));
    pal.setColor(QPalette::Light, Qt::white);
    pal.setColor(QPalette::Shadow, QColor(0x8A, 0x92, 0x9E));
    pal.setColor(QPalette::Link, accent);
    pal.setColor(QPalette::LinkVisited, accent.darker(135));
    pal.setColor(QPalette::Disabled, QPalette::Text, QColor(0xB9, 0xC0, 0xC9));
    pal.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(0xB9, 0xC0, 0xC9));
    pal.setColor(QPalette::Disabled, QPalette::WindowText, QColor(0xB9, 0xC0, 0xC9));
    pal.setColor(QPalette::Disabled, QPalette::Base, QColor(0xF1, 0xF3, 0xF6));
    pal.setColor(QPalette::Disabled, QPalette::Button, QColor(0xF1, 0xF3, 0xF6));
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
    auto pngAsset = [&assetDir](const QString& file, const QPixmap& pm) {
        const QString path = QDir(assetDir).filePath(file);
        pm.save(path, "PNG");
        return path;
    };
    // 浅色底派生：悬停/按下/标签底/描边/选中文字全部从强调色混合白色得到
    const QString accTint = accentTint(0.10).name(); // 默认蓝下即 #EAF2FE
    const QString accTint2 = accentTint(0.16).name();
    const QString accBorder = accentTint(0.34).name();
    QString qss = QString::fromUtf8(kStyleSheet);
    // 强调色占位符：hover/pressed 由基础色加深派生，保证任何预设下对比关系一致
    qss.replace(QStringLiteral("__ACC_DIS__"), accentTint(0.42).name());
    qss.replace(QStringLiteral("__ACC_D__"), accentInk().name());
    qss.replace(QStringLiteral("__ACC_P__"), accent.darker(155).name());
    qss.replace(QStringLiteral("__ACC_H__"), accent.darker(112).name());
    qss.replace(QStringLiteral("__ACC_BOR__"), accBorder);
    qss.replace(QStringLiteral("__ACC_T2__"), accTint2);
    qss.replace(QStringLiteral("__ACC_T__"), accTint);
    qss.replace(QStringLiteral("__ACC_T0__"), accentTint(0.045).name());
    qss.replace(QStringLiteral("__ACC__"), accent.name());
    qss.replace(QStringLiteral("__CHEVRON_UP__"),
                asset(QStringLiteral("chevron-up.png"),
                      QStringLiteral("chevron-up"), accent));
    qss.replace(QStringLiteral("__CHEVRON_DISABLED__"),
                asset(QStringLiteral("chevron-down-disabled.png"),
                      QStringLiteral("chevron-down"), QColor(0xC3, 0xC9, 0xD2)));
    qss.replace(QStringLiteral("__CHEVRON_RIGHT__"),
                asset(QStringLiteral("chevron-right.png"),
                      QStringLiteral("chevron-right"), QColor(0x7A, 0x82, 0x8F)));
    qss.replace(QStringLiteral("__CHEVRON__"),
                asset(QStringLiteral("chevron-down.png"),
                      QStringLiteral("chevron-down"), QColor(0x7A, 0x82, 0x8F)));
    qss.replace(QStringLiteral("__CHECK__"),
                asset(QStringLiteral("check.png"), QStringLiteral("check"), accent));
    qss.replace(QStringLiteral("__CHECK_W__"),
                pngAsset(QStringLiteral("check-white.png"),
                         renderCheckMark(Qt::white, 14)));
    qss.replace(QStringLiteral("__RADIO_DOT__"),
                pngAsset(QStringLiteral("radio-dot-white.png"),
                         renderRadioDot(Qt::white, 6)));
    // 胶囊开关六态：关/关悬停/开/开悬停/关禁用/开禁用（开态随强调色预设）
    qss.replace(QStringLiteral("__SWITCH_OFF_HOVER__"),
                pngAsset(QStringLiteral("switch-off-hover.png"),
                         renderSwitch(QColor(0xC3, 0xC9, 0xD2), false)));
    qss.replace(QStringLiteral("__SWITCH_OFF_DIS__"),
                pngAsset(QStringLiteral("switch-off-disabled.png"),
                         renderSwitch(QColor(0xE6, 0xE8, 0xEC), false)));
    qss.replace(QStringLiteral("__SWITCH_OFF__"),
                pngAsset(QStringLiteral("switch-off.png"),
                         renderSwitch(QColor(0xD5, 0xDA, 0xE1), false)));
    qss.replace(QStringLiteral("__SWITCH_ON_HOVER__"),
                pngAsset(QStringLiteral("switch-on-hover.png"),
                         renderSwitch(accent.darker(112), true)));
    qss.replace(QStringLiteral("__SWITCH_ON_DIS__"),
                pngAsset(QStringLiteral("switch-on-disabled.png"),
                         renderSwitch(accentTint(0.45), true)));
    qss.replace(QStringLiteral("__SWITCH_ON__"),
                pngAsset(QStringLiteral("switch-on.png"),
                         renderSwitch(accent, true)));
    // 深色菜单变体（styleMenu dark 引用同一目录）
    asset(QStringLiteral("check-light.png"), QStringLiteral("check"),
          QColor(0x7F, 0xD4, 0xF2));
    asset(QStringLiteral("chevron-right-light.png"),
          QStringLiteral("chevron-right"), QColor(0xC7, 0xD2, 0xDE));
    app.setStyleSheet(qss);

    // 已驻留的浅色菜单（托盘/右键菜单）同步换成新强调色
    for (QWidget* w : QApplication::allWidgets()) {
        if (auto* menu = qobject_cast<QMenu*>(w);
            menu && menu->property("snapMenuStyled").toBool()
            && !menu->property("snapMenuDark").toBool())
            styleMenu(menu, false);
    }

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

QColor accentColor()
{
    return g_accentColor;
}

namespace {

// 在 24x24 视图框内绘制线性图标；pen 已由调用方设置（2.0 线宽）。
// 2026-12-24 图标定版：与截图工具栏同一套字形语言（24 网格 / 2.0 /
// 圆角端点）；取色=放大镜+色点、长截图=拉伸选区框、贴图=双卡错叠+图钉、
// 翻译=双语言方块。accent 仅作一处点缀/实心后块。
void drawLineGlyph(QPainter& p, const QString& name)
{
    const QColor ink = p.pen().color();
    const QColor accent = accentColor();
    auto penFor = [](const QColor& c, qreal w) {
        return QPen(c, w, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    };
    auto line = [&](std::initializer_list<QPointF> pts, const QColor& c = QColor(), qreal w = 2.0) {
        p.save();
        p.setPen(penFor(c.isValid() ? c : ink, w));
        p.setBrush(Qt::NoBrush);
        QPainterPath path;
        bool first = true;
        for (const QPointF& pt : pts) {
            if (first) { path.moveTo(pt); first = false; }
            else path.lineTo(pt);
        }
        p.drawPath(path);
        p.restore();
    };
    auto poly = [&](std::initializer_list<QPointF> pts, bool fill = false, const QColor& c = QColor()) {
        p.save();
        QPainterPath path;
        bool first = true;
        for (const QPointF& pt : pts) {
            if (first) { path.moveTo(pt); first = false; }
            else path.lineTo(pt);
        }
        path.closeSubpath();
        if (fill) {
            p.setPen(Qt::NoPen);
            p.setBrush(c.isValid() ? c : ink);
        } else {
            p.setPen(penFor(c.isValid() ? c : ink, 2.0));
            p.setBrush(Qt::NoBrush);
        }
        p.drawPath(path);
        p.restore();
    };
    auto rrect = [&](const QRectF& r, qreal rad, bool fill = false, const QColor& c = QColor()) {
        p.save();
        if (fill) {
            p.setPen(Qt::NoPen);
            p.setBrush(c.isValid() ? c : ink);
        } else {
            p.setPen(penFor(c.isValid() ? c : ink, 2.0));
            p.setBrush(Qt::NoBrush);
        }
        p.drawRoundedRect(r, rad, rad);
        p.restore();
    };
    auto ell = [&](const QRectF& r, bool fill = false, const QColor& c = QColor(), qreal w = 2.0) {
        p.save();
        if (fill) {
            p.setPen(Qt::NoPen);
            p.setBrush(c.isValid() ? c : ink);
        } else {
            p.setPen(penFor(c.isValid() ? c : ink, w));
            p.setBrush(Qt::NoBrush);
        }
        p.drawEllipse(r);
        p.restore();
    };
    auto dot = [&](const QPointF& c, qreal r, const QColor& col = QColor()) {
        ell(QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r), true, col.isValid() ? col : ink);
    };
    auto arc = [&](const QRectF& r, int startDeg, int spanDeg, const QColor& c = QColor(), qreal w = 2.0) {
        p.save();
        p.setPen(penFor(c.isValid() ? c : ink, w));
        p.setBrush(Qt::NoBrush);
        p.drawArc(r, startDeg * 16, spanDeg * 16);
        p.restore();
    };

    if (name == QLatin1String("camera")) {
        rrect(QRectF(3, 7, 18, 12), 2.5);
        line({{8.5, 7}, {10, 4.5}, {14, 4.5}, {15.5, 7}});
        ell(QRectF(8.8, 9.8, 6.4, 6.4));
    } else if (name == QLatin1String("text")) {
        line({{5, 5.5}, {19, 5.5}}, QColor(), 2.3);
        line({{12, 5.5}, {12, 19}}, QColor(), 2.3);
    } else if (name == QLatin1String("scan") || name == QLatin1String("ocr")) {
        line({{8, 3.5}, {5, 3.5}, {3.5, 5}, {3.5, 8}});
        line({{16, 3.5}, {19, 3.5}, {20.5, 5}, {20.5, 8}});
        line({{20.5, 16}, {20.5, 19}, {19, 20.5}, {16, 20.5}});
        line({{8, 20.5}, {5, 20.5}, {3.5, 19}, {3.5, 16}});
        line({{7.5, 8.5}, {16.5, 8.5}});
        line({{7.5, 12}, {16.5, 12}}, accent, 2.2);
        line({{7.5, 15.5}, {13, 15.5}});
    } else if (name == QLatin1String("pin")) {
        // 贴图定版方案2：双卡错叠 + 右上图钉点
        rrect(QRectF(3.5, 8, 13, 12.5), 2.5);
        rrect(QRectF(7.5, 4.5, 13, 12.5), 2.5);
        line({{10.5, 13.5}, {14, 10.5}, {17.5, 13.5}});
        dot(QPointF(18.5, 6), 2.5, accent);
    } else if (name == QLatin1String("settings")) {
        // 滑杆式设置：三轨 + 实心滑块点
        for (const auto& [y, x] : {std::pair<qreal, qreal>{7, 15}, {12, 8}, {17, 14}}) {
            line({{4, y}, {20, y}});
            dot(QPointF(x, y), 2.7);
        }
    } else if (name == QLatin1String("folder")) {
        line({{3.5, 18.5}, {3.5, 6}, {9.5, 6}, {12, 8.5}, {20.5, 8.5}, {20.5, 18.5}, {3.5, 18.5}});
    } else if (name == QLatin1String("refresh")) {
        arc(QRectF(5, 5, 14, 14), -200, 230);
        line({{18.8, 4.5}, {19, 9}, {14.8, 8}});
    } else if (name == QLatin1String("close")) {
        line({{6, 6}, {18, 18}}, QColor(), 2.3);
        line({{18, 6}, {6, 18}}, QColor(), 2.3);
    } else if (name == QLatin1String("check")) {
        line({{5, 12.5}, {10, 17.5}, {19, 6.5}}, QColor(), 2.4);
    } else if (name == QLatin1String("copy")) {
        rrect(QRectF(9, 3.5, 11.5, 11.5), 2.5);
        rrect(QRectF(3.5, 9, 11.5, 11.5), 2.5);
    } else if (name == QLatin1String("save") || name == QLatin1String("download")) {
        line({{12, 3.5}, {12, 14}});
        line({{7, 9.5}, {12, 14.5}, {17, 9.5}});
        line({{4, 15.5}, {4, 18.5}, {20, 18.5}, {20, 15.5}});
    } else if (name == QLatin1String("translate")) {
        // 翻译定版方案3：双语言方块错叠 A / 文
        rrect(QRectF(3, 3.5, 11, 11), 3);
        line({{6, 11.5}, {8.5, 6.5}, {11, 11.5}});
        line({{6.9, 10}, {10.1, 10}});
        rrect(QRectF(10, 10, 11, 11), 3, true, accent);
        const QColor white(Qt::white);
        line({{13, 13.8}, {18, 13.8}}, white, 1.9);
        line({{15.5, 13.8}, {15.5, 16.6}}, white, 1.9);
        line({{13.3, 19.3}, {15.5, 17}, {17.7, 19.3}}, white, 1.9);
    } else if (name == QLatin1String("globe")) {
        ell(QRectF(3.5, 3.5, 17, 17));
        ell(QRectF(8, 3.5, 8, 17));
        line({{3.8, 12}, {20.2, 12}});
    } else if (name == QLatin1String("image")) {
        rrect(QRectF(3.5, 5, 17, 14), 2);
        dot(QPointF(8.5, 9.5), 1.6, accent);
        line({{4.5, 17.5}, {10, 12}, {13.5, 15.5}, {16, 13}, {19.5, 17.5}});
    } else if (name == QLatin1String("clipboard")) {
        rrect(QRectF(5.5, 4.5, 13, 16), 2);
        rrect(QRectF(9, 2.8, 6, 4.2), 1.8);
        line({{9, 12}, {15, 12}});
        line({{9, 16}, {13.5, 16}});
    } else if (name == QLatin1String("eye") || name == QLatin1String("eye-off")) {
        ell(QRectF(3, 7, 18, 10));
        ell(QRectF(9, 9, 6, 6));
        if (name == QLatin1String("eye-off"))
            line({{4, 20}, {20, 4}});
    } else if (name == QLatin1String("plus")) {
        line({{12, 5}, {12, 19}});
        line({{5, 12}, {19, 12}});
    } else if (name == QLatin1String("minus")) {
        line({{5, 12}, {19, 12}});
    } else if (name == QLatin1String("chevron-down") || name == QLatin1String("chevron")) {
        line({{6, 9.5}, {12, 15.5}, {18, 9.5}}, QColor(), 2.3);
    } else if (name == QLatin1String("chevron-up")) {
        line({{6, 14.5}, {12, 8.5}, {18, 14.5}}, QColor(), 2.3);
    } else if (name == QLatin1String("chevron-right")) {
        line({{9.5, 6}, {15.5, 12}, {9.5, 18}}, QColor(), 2.3);
    } else if (name == QLatin1String("trash")) {
        line({{4, 6.5}, {20, 6.5}});
        line({{9.5, 6.5}, {10, 3.8}, {14, 3.8}, {14.5, 6.5}});
        line({{6, 6.5}, {7, 20}, {17, 20}, {18, 6.5}});
        line({{10, 10}, {10.4, 16.5}});
        line({{14, 10}, {13.6, 16.5}});
    } else if (name == QLatin1String("power")) {
        arc(QRectF(6, 6.5, 12, 13), 120, 300);
        line({{12, 3.5}, {12, 11}});
    } else if (name == QLatin1String("shield")) {
        poly({{12, 3.5}, {19, 6}, {19, 12}, {12, 20.5}, {5, 12}, {5, 6}});
        line({{9, 11.8}, {11.2, 14}, {15.2, 9.5}}, accent);
    } else if (name == QLatin1String("keyboard")) {
        rrect(QRectF(2.8, 6.5, 18.4, 11), 2);
        for (qreal x : {6.0, 9.5, 13.0, 16.5})
            dot(QPointF(x, 10.5), 1.1);
        line({{7.5, 14.5}, {16.5, 14.5}});
    } else if (name == QLatin1String("network")) {
        arc(QRectF(7.5, 9.5, 9, 9), 30, 120);
        arc(QRectF(4, 6, 16, 16), 30, 120);
        dot(QPointF(12, 16.5), 1.8, accent);
    } else if (name == QLatin1String("history") || name == QLatin1String("backup")) {
        arc(QRectF(4.5, 4.5, 16, 16), 30, 300);
        line({{4.6, 10}, {4.4, 4.6}, {9.8, 4.8}});
        line({{12.5, 8}, {12.5, 12.5}, {15.8, 14.5}});
    } else if (name == QLatin1String("book")) {
        line({{12, 6}, {12, 19.5}});
        line({{12, 6}, {8, 4.8}, {4.5, 5.5}, {4.5, 19}, {8, 18.2}, {12, 19.5}});
        line({{12, 6}, {16, 4.8}, {19.5, 5.5}, {19.5, 19}, {16, 18.2}, {12, 19.5}});
    } else if (name == QLatin1String("dropper")) {
        // 取色定版方案2：放大镜 + 中心色点
        ell(QRectF(3.5, 3.5, 14, 14), false, QColor(), 2.2);
        line({{15.5, 15.5}, {21, 21}}, QColor(), 2.8);
        dot(QPointF(10.5, 10.5), 3.4, accent);
    } else if (name == QLatin1String("sync")) {
        arc(QRectF(5, 5, 14, 14), -200, 230);
        line({{18.8, 4.5}, {19, 9}, {14.8, 8}});
        arc(QRectF(5, 5, 14, 14), -20, 230);
        line({{5.2, 19.5}, {5, 15}, {9.2, 16}});
    } else if (name == QLatin1String("qr")) {
        for (const QPointF& o : {QPointF(3.8, 3.8), QPointF(13.4, 3.8), QPointF(3.8, 13.4)}) {
            rrect(QRectF(o.x(), o.y(), 6.8, 6.8), 1.6);
            dot(QPointF(o.x() + 3.4, o.y() + 3.4), 1.7);
        }
        dot(QPointF(14.8, 14.8), 1.5, accent);
        dot(QPointF(19, 14.8), 1.5);
        dot(QPointF(14.8, 19), 1.5);
        dot(QPointF(19, 19), 1.5, accent);
    } else if (name == QLatin1String("longcapture")) {
        // 长截图定版方案3：纵向拉伸选区框（虚线侧边）+ 上下箭头
        for (qreal y : {5.0, 9.5, 14.0}) {
            line({{6, y}, {6, y + 2.6}});
            line({{18, y}, {18, y + 2.6}});
        }
        line({{6, 4.2}, {18, 4.2}});
        line({{6, 19.8}, {18, 19.8}});
        line({{12, 8}, {12, 16}}, accent, 2.2);
        line({{9.6, 10.2}, {12, 7.8}, {14.4, 10.2}}, accent, 2.2);
        line({{9.6, 13.8}, {12, 16.2}, {14.4, 13.8}}, accent, 2.2);
    } else if (name == QLatin1String("ratio")) {
        rrect(QRectF(4, 4, 16, 16), 2.5);
        line({{4, 20}, {20, 4}}, accent);
        dot(QPointF(20, 4), 1.8, accent);
    } else if (name == QLatin1String("print")) {
        line({{7, 8}, {7, 3.5}, {17, 3.5}, {17, 8}});
        rrect(QRectF(3.5, 8, 17, 8), 2);
        rrect(QRectF(7, 13.5, 10, 7), 1);
        dot(QPointF(17.3, 11), 1.1, accent);
    } else if (name == QLatin1String("record")) {
        rrect(QRectF(3.5, 5.5, 17, 13), 3);
        dot(QPointF(12, 12), 3.6, accent);
    } else if (name == QLatin1String("win-max")) {
        rrect(QRectF(5, 5, 14, 14), 2);
    } else if (name == QLatin1String("win-restore")) {
        rrect(QRectF(5, 8, 11, 11), 2);
        line({{8.5, 8}, {8.5, 6.5}, {9.5, 5.5}, {17.5, 5.5}, {18.5, 6.5}, {18.5, 14.5}, {17.5, 15.5}, {16, 15.5}});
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
        QStringLiteral("chevron-right"),
        QStringLiteral("trash"), QStringLiteral("power"), QStringLiteral("shield"),
        QStringLiteral("backup"), QStringLiteral("keyboard"),
        QStringLiteral("network"), QStringLiteral("history"),
        QStringLiteral("book"), QStringLiteral("dropper"),
        QStringLiteral("sync"), QStringLiteral("qr"), QStringLiteral("globe"),
        QStringLiteral("download"), QStringLiteral("chevron"), QStringLiteral("ocr"),
        QStringLiteral("longcapture"), QStringLiteral("ratio"),
        QStringLiteral("print"), QStringLiteral("record"), QStringLiteral("win-max"),
        QStringLiteral("win-restore")};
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
    QPen pen(color, 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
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
    p.setPen(Qt::NoPen);
    p.setBrush(accentColor());
    p.drawRoundedRect(QRectF(2 * u, 2 * u, 60 * u, 60 * u), 14 * u, 14 * u);
    p.setBrush(Qt::white);
    p.drawRoundedRect(QRectF(14 * u, 24 * u, 36 * u, 26 * u), 5 * u, 5 * u); // 机身
    p.drawRoundedRect(QRectF(24 * u, 16 * u, 16 * u, 9 * u), 3 * u, 3 * u);  // 取景器顶
    p.setBrush(QColor(0x1A, 0x1E, 0x28));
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
    const QColor c = color.isValid() ? color : QColor(0x2A, 0x30, 0x3C);
    QIcon icon;
    // 四态齐全：普通/悬停(Active)/选中(Selected)同图，禁用单独降透明度，
    // 不让 Qt 自动灰化糊掉线条（与截图工具栏 makeIcon 一致）。
    for (const int s : {16, 20, 24, 32, 40}) {
        const QPixmap pm = renderLineIcon(name, c, s);
        icon.addPixmap(pm, QIcon::Normal, QIcon::Off);
        icon.addPixmap(pm, QIcon::Normal, QIcon::On);
        icon.addPixmap(pm, QIcon::Active, QIcon::Off);
        icon.addPixmap(pm, QIcon::Active, QIcon::On);
        icon.addPixmap(pm, QIcon::Selected, QIcon::Off);
        icon.addPixmap(pm, QIcon::Selected, QIcon::On);
        QPixmap dim = pm;
        QPainter dp(&dim);
        dp.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        dp.fillRect(dim.rect(), QColor(0, 0, 0, 90));
        dp.end();
        icon.addPixmap(dim, QIcon::Disabled, QIcon::Off);
        icon.addPixmap(dim, QIcon::Disabled, QIcon::On);
    }
    if (size != 16 && size != 20 && size != 24 && size != 32 && size != 40)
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

// ============================================================ FormGrid

FormGrid::FormGrid(QWidget* parent)
    : QWidget(parent)
{
    m_grid = new QGridLayout(this);
    m_grid->setContentsMargins(0, 0, 0, 0);
    m_grid->setHorizontalSpacing(16);
    m_grid->setVerticalSpacing(8);
    m_grid->setColumnMinimumWidth(0, m_labelWidth);
    m_grid->setColumnStretch(1, 1);
}

void FormGrid::setLabelWidth(int width)
{
    m_labelWidth = qMax(40, width);
    m_grid->setColumnMinimumWidth(0, m_labelWidth);
    for (int i = 0; i < m_grid->count(); ++i) {
        QLayoutItem* item = m_grid->itemAt(i);
        if (item && item->widget()
            && item->widget()->property("role").toString() == QLatin1String("formLabel"))
            item->widget()->setFixedWidth(m_labelWidth);
    }
}

void FormGrid::addRow(const QString& label, QWidget* field, const QString& help)
{
    auto* l = new QLabel(label, this);
    l->setProperty("role", "formLabel");
    l->setFixedWidth(m_labelWidth);
    l->setWordWrap(true); // 长标签换行不截断
    l->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_grid->addWidget(l, m_row, 0, 1, 1, Qt::AlignLeft | Qt::AlignVCenter);
    if (field) {
        field->setParent(this);
        m_grid->addWidget(field, m_row, 1, Qt::AlignVCenter);
    }
    ++m_row;
    if (!help.isEmpty()) {
        auto* h = new QLabel(help, this);
        h->setProperty("role", "formHelp");
        h->setWordWrap(true);
        h->setTextInteractionFlags(Qt::NoTextInteraction);
        m_grid->addWidget(h, m_row, 1);
        ++m_row;
    }
}

void FormGrid::addRow(const QString& label, QLayout* field, const QString& help)
{
    auto* l = new QLabel(label, this);
    l->setProperty("role", "formLabel");
    l->setFixedWidth(m_labelWidth);
    l->setWordWrap(true); // 长标签换行不截断
    l->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_grid->addWidget(l, m_row, 0, 1, 1, Qt::AlignLeft | Qt::AlignVCenter);
    if (field)
        m_grid->addLayout(field, m_row, 1);
    ++m_row;
    if (!help.isEmpty()) {
        auto* h = new QLabel(help, this);
        h->setProperty("role", "formHelp");
        h->setWordWrap(true);
        m_grid->addWidget(h, m_row, 1);
        ++m_row;
    }
}

void fadeInWidget(QWidget* w, int duration)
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

// ============================================================ WindowShell

namespace {

// 无边框窗口边缘缩放热区：透明覆盖在壳层四边/四角，悬停显示对应缩放光标，
// 按下交给系统原生缩放（保留 Windows 贴靠/流畅缩放，无需逐帧手算）。
class ResizeHandle : public QWidget
{
public:
    ResizeHandle(Qt::Edges edges, QWidget* host, QWidget* parent)
        : QWidget(parent), m_edges(edges), m_host(host)
    {
        setAttribute(Qt::WA_NoSystemBackground);
        setAttribute(Qt::WA_TranslucentBackground);
        if (edges == (Qt::LeftEdge | Qt::TopEdge)
            || edges == (Qt::RightEdge | Qt::BottomEdge))
            setCursor(Qt::SizeFDiagCursor);
        else if (edges == (Qt::RightEdge | Qt::TopEdge)
                 || edges == (Qt::LeftEdge | Qt::BottomEdge))
            setCursor(Qt::SizeBDiagCursor);
        else if (edges & (Qt::LeftEdge | Qt::RightEdge))
            setCursor(Qt::SizeHorCursor);
        else
            setCursor(Qt::SizeVerCursor);
    }

protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) {
            if (QWindow* wh = m_host->windowHandle();
                wh && wh->startSystemResize(m_edges)) {
                event->accept();
                return;
            }
        }
        QWidget::mousePressEvent(event);
    }

private:
    Qt::Edges m_edges;
    QWidget* m_host;
};

QPushButton* makeWindowButton(const QString& glyph, const QString& tip,
                              const QString& objectName, QWidget* parent)
{
    auto* btn = new QPushButton(parent);
    btn->setObjectName(objectName);
    btn->setProperty("winRole", "true");
    btn->setFixedSize(34, 28);
    btn->setIcon(QIcon(renderLineIcon(glyph, QColor(0x7A, 0x82, 0x8F), 14)));
    btn->setIconSize(QSize(14, 14));
    btn->setToolTip(tip);
    btn->setCursor(Qt::PointingHandCursor);
    btn->setFocusPolicy(Qt::NoFocus);
    return btn;
}

} // namespace

WindowShell::WindowShell(QWidget* host, const QString& title,
                         const QString& subtitle, bool maximizable)
    : QFrame(host), m_host(host), m_maximizable(maximizable)
{
    setObjectName(QStringLiteral("windowShell"));
    setAttribute(Qt::WA_StyledBackground, true);
    host->setWindowFlags(host->windowFlags() | Qt::FramelessWindowHint);
    host->setAttribute(Qt::WA_TranslucentBackground);
    host->setProperty("shellHost", true);
    m_hostLayout = new QVBoxLayout(host);
    m_hostLayout->setContentsMargins(18, 18, 18, 18);
    m_hostLayout->setSpacing(0);
    m_hostLayout->addWidget(this);

    auto* shadow = new QGraphicsDropShadowEffect(this);
    shadow->setBlurRadius(46);
    shadow->setOffset(0, 12);
    shadow->setColor(QColor(26, 30, 40, 48));
    setGraphicsEffect(shadow);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ---------------- 自定义标题栏 ----------------
    m_bar = new QWidget(this);
    m_bar->setObjectName(QStringLiteral("windowBar"));
    m_bar->setFixedHeight(50);
    m_bar->installEventFilter(this);
    m_barLayout = new QHBoxLayout(m_bar);
    m_barLayout->setContentsMargins(14, 0, 10, 0);
    m_barLayout->setSpacing(9);

    auto* brand = new QLabel(m_bar);
    brand->setObjectName(QStringLiteral("brandTile"));
    brand->setFixedSize(26, 26);
    brand->setAlignment(Qt::AlignCenter);
    brand->setPixmap(renderLineIcon(QStringLiteral("scan"), QColor(Qt::white), 15));
    brand->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_barLayout->addWidget(brand, 0, Qt::AlignVCenter);

    m_title = new QLabel(title, m_bar);
    m_title->setObjectName(QStringLiteral("windowTitle"));
    m_title->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_barLayout->addWidget(m_title, 0, Qt::AlignVCenter);

    m_subtitle = new QLabel(m_bar);
    m_subtitle->setObjectName(QStringLiteral("windowSubtitle"));
    m_subtitle->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_subtitle->setVisible(!subtitle.isEmpty());
    m_subtitle->setText(subtitle);
    m_barLayout->addWidget(m_subtitle, 0, Qt::AlignVCenter);
    m_barLayout->addStretch(1);

    auto* minBtn = makeWindowButton(QStringLiteral("minus"), QStringLiteral("最小化"),
                                    QStringLiteral("winMin"), m_bar);
    connect(minBtn, &QPushButton::clicked, this, &WindowShell::minimizeWindow);
    m_barLayout->addWidget(minBtn, 0, Qt::AlignVCenter);
    if (m_maximizable) {
        m_maxBtn = makeWindowButton(QStringLiteral("win-max"), QStringLiteral("最大化"),
                                    QStringLiteral("winMax"), m_bar);
        connect(m_maxBtn, &QPushButton::clicked, this, &WindowShell::toggleMaximized);
        m_barLayout->addWidget(m_maxBtn, 0, Qt::AlignVCenter);
    }
    auto* closeBtn = makeWindowButton(QStringLiteral("close"), QStringLiteral("关闭"),
                                      QStringLiteral("winClose"), m_bar);
    closeBtn->setIcon(QIcon(renderLineIcon(QStringLiteral("close"),
                                           QColor(0x7A, 0x82, 0x8F), 14)));
    connect(closeBtn, &QPushButton::clicked, this, &WindowShell::closeWindow);
    m_barLayout->addWidget(closeBtn, 0, Qt::AlignVCenter);
    root->addWidget(m_bar);

    m_body = new QVBoxLayout;
    m_body->setContentsMargins(0, 0, 0, 0);
    m_body->setSpacing(0);
    root->addLayout(m_body, 1);

    // 八向缩放热区（四边 + 四角），覆盖在壳层边缘上，最大化时隐藏
    const struct { Qt::Edges edges; } kEdges[] = {
        {Qt::TopEdge}, {Qt::BottomEdge}, {Qt::LeftEdge}, {Qt::RightEdge},
        {Qt::LeftEdge | Qt::TopEdge}, {Qt::RightEdge | Qt::TopEdge},
        {Qt::LeftEdge | Qt::BottomEdge}, {Qt::RightEdge | Qt::BottomEdge},
    };
    for (const auto& e : kEdges) {
        auto* h = new ResizeHandle(e.edges, host, this);
        h->setToolTip(QString());
        h->raise();
        m_resizeHandles.append(h);
    }

    host->installEventFilter(this);
    applyWindowState();
}

void WindowShell::setSubtitle(const QString& subtitle)
{
    if (!m_subtitle)
        return;
    m_subtitle->setText(subtitle);
    m_subtitle->setVisible(!subtitle.isEmpty());
}

void WindowShell::addHeaderWidget(QWidget* widget)
{
    if (!widget || !m_barLayout)
        return;
    m_barLayout->insertWidget(m_barLayout->count() - (m_maxBtn ? 3 : 2), widget, 0,
                              Qt::AlignVCenter);
}

void WindowShell::minimizeWindow()
{
    if (m_host)
        m_host->showMinimized();
}

void WindowShell::toggleMaximized()
{
    if (!m_host || !m_maximizable)
        return;
    if (m_host->isMaximized() || m_host->isFullScreen())
        m_host->showNormal();
    else
        m_host->showMaximized();
}

void WindowShell::closeWindow()
{
    if (m_host)
        m_host->close();
}

void WindowShell::layoutResizeHandles()
{
    const int w = width();
    const int h = height();
    if (w < 40 || h < 40)
        return;
    const int e = 6;   // 边热区厚度
    const int c = 14;  // 角热区边长
    const QRect rects[] = {
        QRect(e, 0, w - 2 * e, e),
        QRect(e, h - e, w - 2 * e, e),
        QRect(0, c, e, h - 2 * c),
        QRect(w - e, c, e, h - 2 * c),
        QRect(0, 0, c, c),
        QRect(w - c, 0, c, c),
        QRect(0, h - c, c, c),
        QRect(w - c, h - c, c, c),
    };
    for (int i = 0; i < m_resizeHandles.size() && i < 8; ++i) {
        m_resizeHandles[i]->setGeometry(rects[i]);
        m_resizeHandles[i]->raise();
    }
}

void WindowShell::resizeEvent(QResizeEvent* event)
{
    QFrame::resizeEvent(event);
    layoutResizeHandles();
}

void WindowShell::applyWindowState()
{
    const bool maxed = m_host
        && (m_host->isMaximized() || m_host->isFullScreen());
    if (m_hostLayout)
        m_hostLayout->setContentsMargins(maxed ? 0 : 18, maxed ? 0 : 18,
                                         maxed ? 0 : 18, maxed ? 0 : 18);
    setProperty("maximized", maxed);
    if (auto* shadow = qobject_cast<QGraphicsDropShadowEffect*>(graphicsEffect()))
        shadow->setEnabled(!maxed);
    if (m_maxBtn) {
        m_maxBtn->setIcon(QIcon(renderLineIcon(maxed ? QStringLiteral("win-restore")
                                                     : QStringLiteral("win-max"),
                                               QColor(0x7A, 0x82, 0x8F), 14)));
        m_maxBtn->setToolTip(maxed ? QStringLiteral("还原") : QStringLiteral("最大化"));
    }
    for (QWidget* h : m_resizeHandles)
        h->setVisible(!maxed);
    if (QStyle* s = style()) {
        s->unpolish(this);
        s->polish(this);
    }
    update();
}

bool WindowShell::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == m_host && event->type() == QEvent::WindowStateChange)
        applyWindowState();
    else if (watched == m_host && event->type() == QEvent::Show
             && !m_host->isMaximized()) {
        // 窗口入场：淡入 + 上浮 10px（180ms OutCubic），克制不抢戏
        const QPoint target = m_host->pos();
        m_host->move(target + QPoint(0, 10));
        m_host->setWindowOpacity(0.0);
        auto* fade = new QPropertyAnimation(m_host, "windowOpacity", m_host);
        fade->setDuration(180);
        fade->setStartValue(0.0);
        fade->setEndValue(1.0);
        fade->setEasingCurve(QEasingCurve::OutCubic);
        fade->start(QAbstractAnimation::DeleteWhenStopped);
        auto* rise = new QPropertyAnimation(m_host, "pos", m_host);
        rise->setDuration(220);
        rise->setStartValue(target + QPoint(0, 10));
        rise->setEndValue(target);
        rise->setEasingCurve(QEasingCurve::OutCubic);
        rise->start(QAbstractAnimation::DeleteWhenStopped);
    }
    else if (watched == m_bar) {
        if (event->type() == QEvent::MouseButtonPress) {
            auto* me = static_cast<QMouseEvent*>(event);
            if (me->button() == Qt::LeftButton && m_host) {
                if (QWindow* wh = m_host->windowHandle(); wh && wh->startSystemMove()) {
                    event->accept();
                    return true;
                }
            }
        } else if (event->type() == QEvent::MouseButtonDblClick && m_maximizable) {
            if (static_cast<QMouseEvent*>(event)->button() == Qt::LeftButton) {
                toggleMaximized();
                return true;
            }
        }
    }
    return QFrame::eventFilter(watched, event);
}

} // namespace UiStyle
