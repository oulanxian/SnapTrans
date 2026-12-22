#include "uistyle.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFrame>
#include <QLabel>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QPushButton>
#include <QSaveFile>
#include <QStandardPaths>
#include <QStyle>
#include <QStyleFactory>

namespace {

const char kStyleSheet[] = R"QSS(
/* ---------- 窗口与文字 ---------- */
QWidget[appWindow="true"] { background: #F4F6FA; }

QLabel[role="title"] { font-size: 19px; font-weight: 700; color: #17202E; background: transparent; }
QLabel[role="panelTitle"] { font-size: 16px; font-weight: 700; color: #17202E; background: transparent; }
QLabel[role="subtitle"] { font-size: 12px; color: #7A8496; background: transparent; }
QLabel[role="section"] { font-size: 13px; font-weight: 600; color: #3A4352; background: transparent; }
QLabel[role="hint"] { font-size: 12px; color: #7A8496; background: transparent; }
QLabel[role="muted"] { font-size: 12px; color: #8A94A6; background: transparent; }
QLabel[role="badge"] {
    font-size: 11px; color: #1B5FD1; background: #E8F2FF;
    border: 1px solid #CFE2FF; border-radius: 10px; padding: 2px 9px;
}
QLabel[role="status"] { font-size: 12px; color: #6B7688; background: transparent; }
QLabel[role="status"][error="true"] { color: #D64545; }

/* ---------- 按钮 ---------- */
QPushButton {
    background: #FFFFFF; color: #1F2430; border: 1px solid #D3DBE7; border-radius: 6px;
    padding: 5px 14px; min-height: 20px;
}
QPushButton:hover { background: #F2F7FF; border-color: #9CC2FF; color: #1B5FD1; }
QPushButton:pressed { background: #E3EFFF; border-color: #76ABFF; }
QPushButton:focus { border-color: #2D88FF; }
QPushButton[capture="true"] { font-weight: 600; color: #2456A6; background: #F8FAFD; }
QPushButton[capture="true"]:hover { background: #EFF5FF; }
QPushButton[listening="true"] { background: #EAF3FF; border-color: #2D88FF; color: #1B5FD1; }
QPushButton:disabled { background: #F5F7FA; border-color: #E4E9F1; color: #A8B1C0; }
QPushButton[variant="primary"] {
    background: #2D88FF; border-color: #2D88FF; color: #FFFFFF; font-weight: 600;
}
QPushButton[variant="primary"]:hover { background: #1E74E8; border-color: #1E74E8; color: #FFFFFF; }
QPushButton[variant="primary"]:pressed { background: #175FC4; border-color: #175FC4; color: #FFFFFF; }
QPushButton[variant="primary"]:disabled {
    background: #BBD6FB; border-color: #BBD6FB; color: #FFFFFF;
}
QPushButton[variant="ghost"] { background: transparent; border-color: transparent; color: #5B6474; }
QPushButton[variant="ghost"]:hover { background: #E9EEF6; border-color: transparent; color: #1F2430; }
QPushButton[variant="ghost"]:pressed { background: #DDE5F0; }
QPushButton[variant="ghost"]:disabled { background: transparent; border-color: transparent; color: #B3BBC8; }

/* ---------- 输入控件 ---------- */
QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox, QPlainTextEdit, QTextEdit {
    background: #FFFFFF; color: #1F2430; border: 1px solid #D3DBE7; border-radius: 6px;
    selection-background-color: #2D88FF; selection-color: #FFFFFF;
}
QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox { padding: 4px 8px; min-height: 20px; }
QPlainTextEdit, QTextEdit { padding: 6px; }
QLineEdit:hover, QComboBox:hover, QSpinBox:hover, QDoubleSpinBox:hover,
QPlainTextEdit:hover, QTextEdit:hover { border-color: #AFC7E8; }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus,
QPlainTextEdit:focus, QTextEdit:focus { border: 1px solid #2D88FF; }
QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled,
QPlainTextEdit:disabled, QTextEdit:disabled {
    background: #F4F6FA; color: #A0A9B8; border-color: #E4E9F1;
}
QComboBox QAbstractItemView {
    background: #FFFFFF; border: 1px solid #D3DBE7; padding: 4px;
    outline: 0; selection-background-color: #EAF3FF; selection-color: #1B5FD1;
}
QComboBox QAbstractItemView::item { padding: 5px 8px; min-height: 22px; }
QCheckBox { spacing: 7px; color: #2B3342; background: transparent; }

/* ---------- 桌面精灵小窗 ---------- */
QFrame#spritePanel { background: #F4F6FA; border: 1px solid #D6E0EE; border-radius: 16px; }
QFrame#spritePanel QLabel[role="section"] { font-size: 12px; font-weight: 600; }
QFrame#spritePanel QPlainTextEdit {
    background: #FFFFFF; border: 1px solid #E1E7F0; border-radius: 8px; padding: 7px;
}
QFrame#spritePanel QPlainTextEdit:focus { border: 1px solid #2D88FF; }
QFrame#spritePanel QPushButton { padding: 4px 11px; }
QFrame#spritePanel QPushButton[variant="primary"] { padding: 4px 13px; }
QFrame#spritePanel QPushButton[variant="ghost"] { padding: 4px 9px; }
QFrame#spritePanel QPushButton[segment="true"] {
    background: #E7EDF6; border: 1px solid transparent; color: #5B6474;
    padding: 5px 10px; font-weight: 600;
}
QFrame#spritePanel QPushButton[segment="true"]:hover { background: #DCE6F3; color: #1F2430; }
QFrame#spritePanel QPushButton[segment="true"]:checked {
    background: #FFFFFF; border: 1px solid #9CC2FF; color: #1B5FD1;
}

/* ---------- 卡片与文本区 ---------- */
QFrame#card { background: #FFFFFF; border: 1px solid #E1E7F0; border-radius: 10px; }
QFrame#card QLabel { background: transparent; }
QFrame#card QPlainTextEdit {
    background: #FBFCFE; border: 1px solid #E6EBF2; border-radius: 8px; padding: 8px;
}
QFrame#card QPlainTextEdit:focus { background: #FFFFFF; border: 1px solid #2D88FF; }

/* ---------- 标签页 ---------- */
QTabWidget::pane { border: none; background: transparent; top: 2px; }
QTabBar { background: transparent; }
QTabBar::tab {
    background: transparent; color: #5B6474; padding: 8px 18px; margin-right: 6px;
    border: 1px solid transparent; border-radius: 8px; min-width: 48px;
}
QTabBar::tab:hover { background: #E9EEF6; color: #1F2430; }
QTabBar::tab:selected {
    background: #FFFFFF; color: #2D88FF; font-weight: 600; border: 1px solid #DCE5F2;
}

/* ---------- 菜单 / 提示 ---------- */
QMenu { background: #FFFFFF; border: 1px solid #D8DFEA; border-radius: 8px; padding: 5px; }
QMenu::item { padding: 6px 26px 6px 28px; border-radius: 5px; background: transparent; color: #1F2430; }
QMenu::item:selected { background: #EAF3FF; color: #1B5FD1; }
QMenu::item:disabled { color: #A8B1C0; }
QMenu::separator { height: 1px; background: #E7ECF3; margin: 4px 8px; }
QMenu::icon { padding-left: 9px; }
QToolTip { background: #23252D; color: #F2F4F8; border: none; padding: 5px 8px; }

/* ---------- 滚动条 ---------- */
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: #C7D0DD; border-radius: 4px; min-height: 28px; }
QScrollBar::handle:vertical:hover { background: #A9B6C8; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle:horizontal { background: #C7D0DD; border-radius: 4px; min-width: 28px; }
QScrollBar::handle:horizontal:hover { background: #A9B6C8; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: transparent; }
)QSS";

} // namespace

namespace UiStyle {

void apply(QApplication& app)
{
    if (QStyle* fusion = QStyleFactory::create(QStringLiteral("Fusion")))
        app.setStyle(fusion);

    QFont font(QStringLiteral("Microsoft YaHei UI"));
    font.setPointSizeF(9.5);
    app.setFont(font);

    QPalette pal;
    const QColor window(0xF4, 0xF6, 0xFA);
    const QColor base(0xFF, 0xFF, 0xFF);
    const QColor text(0x1F, 0x24, 0x30);
    const QColor accent(0x2D, 0x88, 0xFF);
    pal.setColor(QPalette::Window, window);
    pal.setColor(QPalette::WindowText, text);
    pal.setColor(QPalette::Base, base);
    pal.setColor(QPalette::AlternateBase, QColor(0xF5, 0xF8, 0xFC));
    pal.setColor(QPalette::ToolTipBase, QColor(0x23, 0x25, 0x2D));
    pal.setColor(QPalette::ToolTipText, QColor(0xF2, 0xF4, 0xF8));
    pal.setColor(QPalette::Text, text);
    pal.setColor(QPalette::Button, base);
    pal.setColor(QPalette::ButtonText, text);
    pal.setColor(QPalette::BrightText, Qt::white);
    pal.setColor(QPalette::Highlight, accent);
    pal.setColor(QPalette::HighlightedText, Qt::white);
    pal.setColor(QPalette::PlaceholderText, QColor(0x98, 0xA2, 0xB3));
    pal.setColor(QPalette::Mid, QColor(0xD3, 0xDB, 0xE7));
    pal.setColor(QPalette::Midlight, QColor(0xE6, 0xEB, 0xF2));
    pal.setColor(QPalette::Dark, QColor(0xB8, 0xC2, 0xD0));
    pal.setColor(QPalette::Light, Qt::white);
    pal.setColor(QPalette::Shadow, QColor(0xAA, 0xB4, 0xC4));
    pal.setColor(QPalette::Link, accent);
    pal.setColor(QPalette::LinkVisited, QColor(0x6A, 0x5A, 0xCD));
    pal.setColor(QPalette::Disabled, QPalette::Text, QColor(0xA8, 0xB1, 0xC0));
    pal.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(0xA8, 0xB1, 0xC0));
    pal.setColor(QPalette::Disabled, QPalette::WindowText, QColor(0xA8, 0xB1, 0xC0));
    pal.setColor(QPalette::Disabled, QPalette::Base, QColor(0xF5, 0xF7, 0xFA));
    pal.setColor(QPalette::Disabled, QPalette::Button, QColor(0xF5, 0xF7, 0xFA));
    app.setPalette(pal);

    app.setStyleSheet(QString::fromUtf8(kStyleSheet));
}

QIcon appIcon()
{
    QPixmap pm(64, 64);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(45, 136, 255));
    p.drawRoundedRect(2, 2, 60, 60, 14, 14);
    p.setBrush(Qt::white);
    p.drawRoundedRect(14, 24, 36, 26, 5, 5);   // 机身
    p.drawRoundedRect(24, 16, 16, 9, 3, 3);    // 取景器顶
    p.setBrush(QColor(45, 136, 255));
    p.drawEllipse(QPoint(32, 37), 8, 8);       // 镜头
    p.setBrush(Qt::white);
    p.drawEllipse(QPoint(32, 37), 3, 3);
    p.end();
    return QIcon(pm);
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
